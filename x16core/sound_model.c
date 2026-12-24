/*
 * sound_model.c - see sound_model.h. What the machine core knows about the sound, without making
 * a single sample. Same names as in the x16-emulator, so memory.c and video.c do not notice.
 *
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#include "sound_model.h"
#include "sound_queue.h"
#include "audio.h"
#include "glue.h"
#include "vera_pcm.h"
#include "vera_psg.h"

/* ---- time ------------------------------------------------------------------- */

#define FRAC 24
#define STEP_CLOCKS 512u                  /* the PCM IRQ and the timers are at most 64 us late */

static uint32_t pending, vera_frac, ym_frac;

/* the sound core goes behind: the time, in pieces of a quarter of a millisecond or up to a write */
#define QUEUE_CLOCKS 2048u
static uint32_t queued;

static inline void
flush_time(void)
{
	if (queued) {
		sound_push(SQ_STEP, queued);
		queued = 0;
	}
}

static void
tell(unsigned what, uint32_t data)
{
	flush_time();
	sound_push(what, data);
}

void sound_journal_ym(uint8_t reg, uint8_t value) { tell(SQ_YM, (uint32_t)reg << 8 | value); }
void sound_journal_midi(unsigned uart, uint8_t byte) { tell(SQ_MIDI, uart << 8 | byte); }
void sound_journal_midi_reset(void) { tell(SQ_MIDI_RESET, 0); }
void sound_journal_frame(void) { tell(SQ_FRAME, 0); }

static void pcm_advance(uint32_t samples);

static void
model_render(void)
{
	static uint8_t mhz;
	static uint32_t k_vera, k_ym;
	if (mhz != MHZ) {                 /* (the same numbers as in audio.c: both count the same samples) */
		mhz = MHZ;
		k_vera = (uint32_t)((25000000ULL << FRAC) / 512 / MHZ / 1000000);
		k_ym = (uint32_t)((3579545ULL << FRAC) / 64 / MHZ / 1000000);
	}
	if (!pending) {
		return;
	}
	const uint64_t v = vera_frac + (uint64_t)pending * k_vera, y = ym_frac + (uint64_t)pending * k_ym;
	pending = 0;
	vera_frac = (uint32_t)v & ((1u << FRAC) - 1);
	ym_frac = (uint32_t)y & ((1u << FRAC) - 1);
	if (v >> FRAC) {
		pcm_advance((uint32_t)(v >> FRAC));
	}
	if (y >> FRAC) {
		ym_model_step((uint32_t)(y >> FRAC));
	}
}

void
audio_render(void)
{
	model_render();
	tell(SQ_RENDER, 0);
}

void
audio_step(int cpu_clocks)
{
	pending += (uint32_t)cpu_clocks;
	if (pending >= STEP_CLOCKS) {
		model_render();
	}
	queued += (uint32_t)cpu_clocks;
	if (queued >= QUEUE_CLOCKS) {
		flush_time();
	}
}

unsigned
audio_next_event(void)
{
	return pending < STEP_CLOCKS ? STEP_CLOCKS - pending : 1;
}

/* ---- PSG: nothing can be read ------------------------------------------------- */

void psg_reset(void) {}                   /* (with the PCM) */
void psg_writereg(uint8_t reg, uint8_t val) { tell(SQ_PSG, (uint32_t)reg << 8 | val); }

/* ---- PCM: how many bytes are left in the FIFO ----------------------------------- */

#define FIFO_SIZE 4095u

static uint32_t fifo_cnt;
static uint8_t  ctrl, rate, phase;

static void
pcm_take(void)                            /* one sample of the program: as pcm_render() does */
{
	const uint32_t bytes = "\1\2\2\4"[(ctrl >> 4) & 3];
	fifo_cnt = fifo_cnt < bytes ? 0 : fifo_cnt - bytes;
}

static void
pcm_advance(uint32_t samples)
{
	if (!rate) {
		return;
	}
	if (rate <= 128) {
		uint32_t n = ((phase & 0x7fu) + samples * rate) >> 7;
		phase = (uint8_t)(phase + samples * rate);
		while (n-- && fifo_cnt) {
			pcm_take();
		}
	} else {
		while (samples--) {
			const uint8_t old = phase;
			phase = (uint8_t)(phase + rate);
			if ((old ^ phase) & 0x80) {
				pcm_take();
			}
		}
	}
}

void pcm_reset(void) { fifo_cnt = 0; ctrl = rate = phase = 0; tell(SQ_RESET, 0); }
void pcm_write_ctrl(uint8_t val)
{
	if (val & 0x80) {
		fifo_cnt = 0;
	}
	ctrl = val & 0x3f;
	tell(SQ_PCM_CTRL, val);
}
uint8_t pcm_read_ctrl(void) { return ctrl | (fifo_cnt == FIFO_SIZE ? 0x80 : 0) | (fifo_cnt == 0 ? 0x40 : 0); }
void    pcm_write_rate(uint8_t val) { rate = val; tell(SQ_PCM_RATE, val); }
uint8_t pcm_read_rate(void) { return rate; }
void    pcm_write_fifo(uint8_t val) { if (fifo_cnt < FIFO_SIZE) fifo_cnt++; tell(SQ_PCM_FIFO, val); }
bool    pcm_is_fifo_almost_empty(void) { return fifo_cnt < 1024; }
