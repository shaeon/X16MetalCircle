/*
 * midicard.c - see midicard.h. Replaces the upstream emulator's midi.c (same entry points).
 *
 * The parsing of the MIDI stream follows it (BSD 2-clause, (c) 2024 MooingLemur).
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#include "midicard.h"
#include "uart16550.h"
#include "glue.h"
#include "midi.h"
#include "audio.h"
#include "platform.h"
#include "sound_model.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define TSF_IMPLEMENTATION
#define TSF_STATIC
#define TSF_NO_STDIO
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "tsf/tsf.h"
#pragma GCC diagnostic pop

#define MAX_VOICES 64
#define BLOCK      64            /* samples made at a time: 1.3 ms */

bool fs_midi_in_connect = false;

static uart16550_t g_uart[2];
static volatile unsigned g_addr;
static volatile int      g_out;
static volatile unsigned g_vol = 80;
static tsf *g_synth;                                     /* sound core */
static tsf *volatile g_new_synth, *volatile g_old_synth; /* on its way in / out */
static volatile bool g_have;
static volatile unsigned g_voices;

/* ---- rings between the cores ---------------------------------------------------- */

typedef struct { uint8_t b[1024]; volatile uint32_t head, tail; } ring_t;
static ring_t g_to_pi, g_from_pi;

static bool ring_put(ring_t *r, uint8_t v)
{
	uint32_t h = r->head;
	if (h - __atomic_load_n(&r->tail, __ATOMIC_ACQUIRE) >= sizeof r->b) {
		return false;
	}
	r->b[h % sizeof r->b] = v;
	__atomic_store_n(&r->head, h + 1, __ATOMIC_RELEASE);
	return true;
}
static int ring_get(ring_t *r)
{
	uint32_t t = r->tail;
	if (t == __atomic_load_n(&r->head, __ATOMIC_ACQUIRE)) {
		return -1;
	}
	uint8_t v = r->b[t % sizeof r->b];
	__atomic_store_n(&r->tail, t + 1, __ATOMIC_RELEASE);
	return v;
}

unsigned midicard_take(uint8_t *out, unsigned max)
{
	unsigned n = 0;
	int c;
	while (n < max && (c = ring_get(&g_to_pi)) >= 0) {
		out[n++] = (uint8_t)c;
	}
	return n;
}
void midicard_put(uint8_t byte) { ring_put(&g_from_pi, byte); }

/* ---- the synthesizer --------------------------------------------------------------- */

static void synth_reset(tsf *s)
{
	tsf_reset(s);
	for (int c = 0; c < 16; c++) {
		tsf_channel_midi_control(s, c, 121, 0);          /* all controllers */
		tsf_channel_midi_control(s, c, 7, 100);
		tsf_channel_set_pitchwheel(s, c, 8192);
		tsf_channel_set_presetnumber(s, c, 0, c == 9);
	}
}

bool midicard_sounds(const void *sf2, unsigned size)
{
	tsf *s = tsf_load_memory(sf2, (int)size);
	if (!s) {
		return false;
	}
	tsf_set_output(s, TSF_STEREO_INTERLEAVED, AUDIO_SAMPLERATE, 0.0f);
	tsf_set_max_voices(s, MAX_VOICES);                       /* no malloc while it plays */
	synth_reset(s);
	tsf *left = __atomic_exchange_n(&g_new_synth, s, __ATOMIC_ACQ_REL);
	if (left) {
		tsf_close(left);
	}
	left = __atomic_exchange_n(&g_old_synth, NULL, __ATOMIC_ACQ_REL);
	if (left) {
		tsf_close(left);
	}
	g_have = true;
	return true;
}
bool midicard_has_sounds(void) { return g_have; }
unsigned midicard_voices(void) { return g_voices; }
void midicard_volume(unsigned pct) { g_vol = pct; }

void midicard_configure(unsigned address, int out, unsigned volume)
{
	g_addr = address;
	g_out = out;
	g_vol = volume;
}

typedef struct { uint8_t status, first, sysex[64]; unsigned need, n; bool in_sysex; } parser_t;
static parser_t g_parser[2];

static void message(uint8_t status, uint8_t a, uint8_t b)
{
	tsf *s = g_synth;
	int c = status & 15;
	switch (status & 0xF0) {
	case 0x80: tsf_channel_note_off(s, c, a); break;
	case 0x90:
		if (b) tsf_channel_note_on(s, c, a, b / 127.0f);
		else tsf_channel_note_off(s, c, a);
		break;
	case 0xB0: tsf_channel_midi_control(s, c, a, b); break;
	case 0xC0: tsf_channel_set_presetnumber(s, c, a, c == 9); break;
	case 0xE0: tsf_channel_set_pitchwheel(s, c, a | b << 7); break;
	default: break;                                          /* pressure: the synthesizer has none */
	}
}

static float g_master = 1.0f;

static void sysex(const uint8_t *d, unsigned n)
{
	if (n == 6 && d[0] == 0x7F && d[2] == 4 && d[3] == 1) {  /* master volume */
		g_master = (d[4] | d[5] << 7) / 16383.0f;
	} else if (n == 4 && d[0] == 0x7E && d[2] == 9) {        /* General MIDI on */
		g_master = 1.0f;
		synth_reset(g_synth);
	}
}

static void to_synth(parser_t *p, uint8_t b)
{
	if (b >= 0xF8) {
		if (b == 0xFF) {
			synth_reset(g_synth);
			p->status = 0;
		}
		return;
	}
	if (b & 0x80) {
		if (p->in_sysex) {
			p->in_sysex = false;
			if (p->n <= sizeof p->sysex) {
				sysex(p->sysex, p->n);
			}
		}
		p->n = 0;
		p->status = b < 0xF0 ? b : 0;
		p->in_sysex = b == 0xF0;
		return;
	}
	if (p->in_sysex) {
		if (p->n < sizeof p->sysex) {
			p->sysex[p->n] = b;
		}
		p->n++;
		return;
	}
	if (!p->status) {
		return;
	}
	if ((p->status & 0xE0) == 0xC0) {                        /* one data byte */
		message(p->status, b, 0);
	} else if (p->n == 0) {
		p->first = b;
		p->n = 1;
	} else {
		p->n = 0;
		message(p->status, p->first, b);
	}
}

/* ---- the card -------------------------------------------------------------------------- */

static void uart_out(void *ctx, uint8_t b)
{
	/* the first UART has the MIDI sockets, the second one a wavetable board */
	if (ctx || g_out == MIDI_TO_SYNTH) {
		if (g_have) {
			sound_journal_midi((unsigned)(uintptr_t)ctx, b);
		}
	} else {
		ring_put(&g_to_pi, b);
	}
}
static int uart_in(void *ctx) { return (uintptr_t)ctx == 0 ? ring_get(&g_from_pi) : -1; }

static void swap_synth(void)
{
	tsf *s = g_new_synth ? __atomic_exchange_n(&g_new_synth, NULL, __ATOMIC_ACQ_REL) : NULL;
	if (s) {
		tsf *old = __atomic_exchange_n(&g_old_synth, g_synth, __ATOMIC_ACQ_REL);
		g_synth = s;
		(void)old;                                       /* (core 0 frees them one behind) */
	}
}

/* sound core: what the UARTs sent, in its place in time */
void snd_midi_byte(unsigned uart, uint8_t b)
{
	if (g_synth) {
		to_synth(&g_parser[uart & 1], b);
	}
}

void snd_midi_reset(void)
{
	memset(g_parser, 0, sizeof g_parser);
	swap_synth();
	if (g_synth) {
		tsf_note_off_all(g_synth);
		synth_reset(g_synth);
	}
	g_master = 1.0f;
}

void midi_init(void) {}
void midi_load_sf2(uint8_t *filename) { (void)filename; }

void midi_serial_init(void)                                      /* the X16's reset */
{
	midi_card_addr = (uint16_t)g_addr;
	has_midi_card = g_addr != 0;
	for (unsigned i = 0; i < 2; i++) {
		g_uart[i].send = uart_out;
		g_uart[i].receive = uart_in;
		g_uart[i].ctx = (void *)(uintptr_t)i;
		g_uart[i].osc_hz = 16000000;
		g_uart[i].cts = g_uart[i].dsr = g_uart[i].dcd = g_uart[i].ri = false;
		uart_reset(&g_uart[i], MHZ);
	}
	sound_journal_midi_reset();
	if (g_out != MIDI_TO_SYNTH && has_midi_card) {
		for (unsigned c = 0; c < 16; c++) {              /* whatever is out there: all notes off */
			ring_put(&g_to_pi, (uint8_t)(0xB0 | c));
			ring_put(&g_to_pi, 123);
			ring_put(&g_to_pi, 0);
		}
	}
}

void midi_serial_step(int clocks)
{
	if (has_midi_card) {
		uart_step(&g_uart[0], (uint32_t)clocks);
		uart_step(&g_uart[1], (uint32_t)clocks);
	}
}

uint8_t midi_serial_read(uint8_t reg, bool debug) { return uart_read(&g_uart[(reg >> 3) & 1], reg, debug); }

void midi_serial_write(uint8_t reg, uint8_t v)
{
	unsigned i = (reg >> 3) & 1;
	uart_write(&g_uart[i], reg, v, MHZ);
	if ((reg & 7) == 4) {                                    /* on this card, DTR of one is RI of the other */
		uart16550_t *o = &g_uart[i ^ 1];
		uart_inputs(o, o->cts, o->dsr, (g_uart[i].mcr & 1) != 0, o->dcd);
	}
}

bool midi_serial_irq(void) { return uart_irq(&g_uart[0]) || uart_irq(&g_uart[1]); }

/* Called with a few samples at a time (each access to a sound register renders what is due):
 * the synthesizer makes blocks and they are handed out from there. */
void midi_synth_render(int16_t *buf, int len)
{
	static int16_t block[BLOCK * 2];
	static int left;                                         /* samples of the block not used yet */
	if (g_new_synth) {
		swap_synth();
	}
	if (!g_synth || (!left && !tsf_active_voice_count(g_synth))) {
		memset(buf, 0, (size_t)len * 4);
		g_voices = 0;
		return;
	}
	while (len > 0) {
		if (!left) {
			float f[BLOCK * 2];
			float gain = g_master * (float)(g_vol * g_vol) * 0.8192f;   /* 0..8192: the mixer multiplies it by 4 */
			tsf_render_float(g_synth, f, BLOCK, 0);
			for (int i = 0; i < BLOCK * 2; i++) {
				float v = f[i] * gain;
				block[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
			}
			left = BLOCK;
			g_voices = (unsigned)tsf_active_voice_count(g_synth);
		}
		int n = len < left ? len : left;
		memcpy(buf, block + (BLOCK - left) * 2, (size_t)n * 4);
		buf += n * 2;
		len -= n;
		left -= n;
	}
}
