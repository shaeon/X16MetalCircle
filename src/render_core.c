/*
 * render_core.c - VERA renderer replica loop (Pi cores 2 and 3).
 *
 * Replays the machine core's journal on a private copy of the VERA and renders
 * its share of the display lines (bands of 4 lines, interleaved), then copies
 * those bands into the shared output page.  See machine.c / video_render.c.
 *
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#include <stdint.h>
#include <string.h>
#include "machine.h"
#include "platform.h"
#include "idle.h"
#include "video_render.h"

#define W 640
#define H 480
#define BAND 4

/* The frame buffer is device memory (no cache, no write combining): use the widest
 * stores that are safe there. dst, src and n are multiples of 8. */
static inline void fb_copy(uint8_t *dst, const uint8_t *src, unsigned n)
{
#if defined(__aarch64__)
	for (; n >= 64; n -= 64) {
		__asm__ volatile(
			"ldp x2, x3, [%1], #16\n\tldp x4, x5, [%1], #16\n\t"
			"ldp x6, x7, [%1], #16\n\tldp x8, x9, [%1], #16\n\t"
			"stp x2, x3, [%0], #16\n\tstp x4, x5, [%0], #16\n\t"
			"stp x6, x7, [%0], #16\n\tstp x8, x9, [%0], #16"
			: "+r"(dst), "+r"(src) : : "x2", "x3", "x4", "x5", "x6", "x7", "x8", "x9", "memory");
	}
#else
	memcpy(dst, src, n);
#endif
}

/* scan lines: every second line darker, 75 % or 50 % of its brightness (4 pixels at a time) */
static void copy_dim(uint8_t *dst, const uint16_t *src, unsigned level)
{
	uint64_t line[W / 4];
	const uint8_t *in = (const uint8_t *)src;
	for (unsigned i = 0; i < W / 4; i++, in += 8) {
		uint64_t p;
		memcpy(&p, in, 8);
		line[i] = level == 1 ? p - ((p >> 2) & 0x39E739E739E739E7ull) : (p >> 1) & 0x7BEF7BEF7BEF7BEFull;
	}
	fb_copy(dst, (const uint8_t *)line, W * 2);
}

/* 1:1 copy of the lines this renderer owns (1280 bytes per line, RGB565). */
static void copy_bands_1to1(const uint16_t *src, uint8_t *dst, unsigned pitch,
                            unsigned index, unsigned count)
{
	unsigned scan = g_scanlines;
	for (unsigned y0 = index * BAND; y0 < H; y0 += BAND * count) {
		for (unsigned y = y0; y < y0 + BAND && y < H; y++) {
			if (scan && (y & 1)) {
				copy_dim(dst + (size_t)y * pitch, src + (size_t)y * W, scan);
				continue;
			}
			fb_copy(dst + (size_t)y * pitch, (const uint8_t *)(src + (size_t)y * W), W * 2);
		}
	}
}

/* time spent waiting, for the clock governor (taken and cleared by core 0) */
static uint32_t g_idle_us[2];

uint32_t render_core_take_idle(unsigned index)
{
	return __atomic_exchange_n(&g_idle_us[index & 1], 0, __ATOMIC_RELAXED);
}

static void add_idle(unsigned index, uint64_t us)
{
	__atomic_fetch_add(&g_idle_us[index & 1], (uint32_t)us, __ATOMIC_RELAXED);
}

/* the time goes on; at the end of a frame, its lines go to the screen's page */
static void step(const vr_api_t *v, unsigned index, unsigned count, uint8_t mhz, uint32_t clocks, unsigned *seq)
{
	if (!v->step((float)mhz, (float)clocks, false) || !v->frame_was_rendered()) {
		return;
	}
	unsigned pitch = 0;
	uint64_t t0 = plat_micros();
	uint8_t *dst = plat_frame_acquire(*seq, &pitch);
	add_idle(index, plat_micros() - t0);
	if (dst) {
		copy_bands_1to1(v->framebuffer(), dst, pitch, index, count);
	}
	plat_frame_release(index, *seq);
	(*seq)++;
}

void render_core_run(unsigned index, unsigned count)
{
	const vr_api_t *v = index ? &c1_vr_api : &vr_api;
	vj_ring_t *ring = machine_journal();
	if (!ring) {
		return;
	}
	v->configure(index, count, BAND);
	v->init_headless();
	v->reset();

	vj_consumer_t cons;
	vj_consumer_init(&cons, ring, index);
	unsigned seq = 0;
	uint8_t mhz = 8;
	vj_event_t ev;
	unsigned idle = 0;

	for (;;) {
		if (!vj_pop(&cons, &ev)) {
			uint64_t t0 = plat_micros();
			do {
				x16_wait(&idle);   /* nothing to replay: sleep instead of spinning */
				uint64_t t = plat_micros();
				if (t - t0 > 2000) {   /* long wait (menu open): report it as it goes */
					add_idle(index, t - t0);
					t0 = t;
				}
			} while (!vj_pop(&cons, &ev));
			add_idle(index, plat_micros() - t0);
			idle = 0;
		}
		switch (VJ_TYPE(ev.w)) {
		case VJ_STEP:
			step(v, index, count, mhz, ev.x, &seq);
			break;
		case VJ_WRITE:
			for (unsigned n = VJ_READS(ev.w); n; n--) {
				(void)v->read((uint8_t)VJ_READS_REG(ev.w), false);
			}
			if (ev.x) {
				step(v, index, count, mhz, ev.x, &seq);
			}
			v->write((uint8_t)VJ_REG(ev.w), (uint8_t)VJ_VAL(ev.w));
			break;
		case VJ_READ:
			for (unsigned n = ev.x; n; n--) {
				(void)v->read((uint8_t)VJ_REG(ev.w), false);
			}
			break;
		case VJ_RESET:
			mhz = (uint8_t)ev.x;
			v->set_mhz(mhz);
			v->set_midline(g_midline);
			v->reset();
			break;
		case VJ_WARP:
			v->set_midline(g_midline);
			v->set_warp(ev.x != 0);
			break;
		case VJ_QUIT:
			return;
		default:
			break;
		}
	}
}
