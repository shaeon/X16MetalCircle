/*
 * render_core.c - VERA renderer replica loop (Pi cores 2 and 3).
 *
 * Replays the machine core's journal on a private copy of the VERA and renders
 * its share of the display lines (bands of 4 lines, interleaved), then copies
 * those bands into the shared output page.  See machine.c / video_render.c.
 *
 * License: GPL-3.0-or-later (part of x16metal)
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

/* 1:1 copy of the lines this renderer owns. */
static void copy_bands_1to1(const uint8_t *src, uint8_t *dst, unsigned pitch,
                            unsigned index, unsigned count)
{
	for (unsigned y0 = index * BAND; y0 < H; y0 += BAND * count) {
		for (unsigned y = y0; y < y0 + BAND && y < H; y++) {
			memcpy(dst + (size_t)y * pitch, src + (size_t)y * W * 4, W * 4);
		}
	}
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
			x16_wait(&idle);       /* nothing to replay: sleep instead of spinning */
			continue;
		}
		idle = 0;
		switch (VJ_TYPE(ev.w)) {
		case VJ_STEP:
			if (v->step((float)mhz, (float)ev.x, false)) {
				if (v->frame_was_rendered()) {
					unsigned pitch = 0;
					uint8_t *dst = plat_frame_acquire(seq, &pitch);
					if (dst) {
						copy_bands_1to1(v->framebuffer(), dst, pitch, index, count);
					}
					plat_frame_release(index, seq);
					seq++;
				}
			}
			break;
		case VJ_WRITE:
			v->write((uint8_t)VJ_REG(ev.w), (uint8_t)VJ_VAL(ev.w));
			break;
		case VJ_READ:
			(void)v->read((uint8_t)VJ_REG(ev.w), false);
			break;
		case VJ_RESET:
			mhz = (uint8_t)ev.x;
			v->set_mhz(mhz);
			v->reset();
			break;
		case VJ_WARP:
			v->set_warp(ev.x != 0);
			break;
		case VJ_QUIT:
			return;
		default:
			break;
		}
	}
}
