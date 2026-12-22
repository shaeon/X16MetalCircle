#!/usr/bin/env python3
"""
port_audio.py - derive x16core/audio.c and audio.h from upstream.

Keeps upstream's mixing/resampling/limiter code untouched. Replaces the SDL
audio device with a pull interface:

    audio_init(sample_rate, num_buffers)   - allocate the ring, init the YM2151
    audio_pull(dst, frames)                - called by the platform's sound
                                             IRQ/DMA handler to fetch samples
"""
import re, sys

src = open(sys.argv[1]).read()

def cut_function(text, name):
    m = re.search(r'(?m)^(?:(?:static\s+)?(?:void|bool|int|uint\d+_t)\s*\n)?' + re.escape(name) + r'\s*\(', text)
    if not m:
        sys.exit("port_audio: function not found: " + name)
    end = text.find("\n}\n", m.start())
    return text[:m.start()] + "@@" + name + "@@\n" + text[end + 3:]

def replace_once(text, old, new):
    if text.count(old) != 1:
        sys.exit("port_audio: expected exactly one match for:\n" + old[:120])
    return text.replace(old, new)

# upstream callback: keep the ring-copy logic, drop the fixed-size check
src = replace_once(src,
"""	if (audio_dev == 0) {
		return;
	}

	int expected = SAMPLES_PER_BUFFER * SAMPLE_BYTES;
	if (len != expected) {
		printf("Audio buffer size mismatch! (expected: %d, got: %d)\\n", expected, len);
		return;
	}

	uint32_t spos = 0;""",
"""	if (audio_dev == 0) {
		memset(stream, 0, len);
		return;
	}

	uint32_t spos = 0;""")

src = cut_function(src, "audio_init")
src = replace_once(src, "@@audio_init@@\n", r'''void
audio_init(unsigned sample_rate, int num_audio_buffers)
{
	if (audio_dev > 0) {
		audio_close();
	}

	int num_bufs = num_audio_buffers;
	if (num_bufs < 3) {
		num_bufs = 3;
	}
	if (num_bufs > 1024) {
		num_bufs = 1024;
	}
	buffer_size = SAMPLES_PER_BUFFER * num_bufs * 2;

	buffer = malloc(buffer_size * sizeof(int16_t));
	rdidx = 0;
	wridx = 0;
	buffer_written = 0;

	// Init YM2151 emulation. 3.579545 MHz clock
	YM_Create(3579545);
	YM_init(3579545/64, 60);

	host_sample_rate = sample_rate;
	vera_samps_per_host_samps = ((25000000ULL << SAMP_POS_FRAC_BITS) / 512 / host_sample_rate);
	ym_samps_per_host_samps = ((3579545ULL << SAMP_POS_FRAC_BITS) / 64 / host_sample_rate);
	fs_samps_per_host_samps = vera_samps_per_host_samps;
	vera_samp_pos_rd = 0;
	vera_samp_pos_wr = 0;
	vera_samp_pos_hd = 0;
	ym_samp_pos_rd = 0;
	ym_samp_pos_wr = 0;
	ym_samp_pos_hd = 0;
	fs_samp_pos_rd = 0;
	fs_samp_pos_wr = 0;
	fs_samp_pos_hd = 0;
	limiter_amp = (1 << 16);

	psg_buf[0] = psg_buf[1] = 0;
	pcm_buf[0] = pcm_buf[1] = 0;
	ym_buf[0] = ym_buf[1] = 0;
	fs_buf[0] = fs_buf[1] = 0;

	audio_dev = 1; // "device open"
}

/* Called from the platform's sound IRQ/DMA handler (core 0) while the machine
 * core (core 1) renders into the ring: both sides take the audio lock. */
void
audio_pull(int16_t *dst, unsigned frames)
{
	SDL_LockAudioDevice(audio_dev);
	audio_callback(NULL, (Uint8 *)dst, (int)(frames * SAMPLE_BYTES));
	SDL_UnlockAudioDevice(audio_dev);
}
''')

src = replace_once(src,
"""	SDL_CloseAudioDevice(audio_dev);
	audio_dev = 0;
""", "	audio_dev = 0;\n")

src = cut_function(src, "audio_usage")
src = replace_once(src, "@@audio_usage@@\n", "void\naudio_usage(void)\n{\n}\n")

# upstream calls wav_recorder_process() inside the lock; harmless stub, keep.
open(sys.argv[2], "w").write(src)

h = open(sys.argv[1].replace("audio.c.orig", "audio.h.orig")).read()
h = replace_once(h, "void audio_init(const char *dev_name, int num_audio_buffers);",
                    "void audio_init(unsigned sample_rate, int num_audio_buffers);\nvoid audio_pull(int16_t *dst, unsigned frames);")
open(sys.argv[2].replace("audio.c", "audio.h"), "w").write(h)
print("ok")
