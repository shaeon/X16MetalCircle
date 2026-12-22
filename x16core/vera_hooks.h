/*
 * vera_hooks.h - role selection and journal hooks for video.c
 *
 * video.c is compiled twice (see tools/port_video.py):
 *   VERA_ROLE_MAIN   : x16core/video.c         (machine core, records the journal)
 *   VERA_ROLE_RENDER : x16core/video_render.c  (renderer replica, replays it)
 */
#ifndef X16METAL_VERA_HOOKS_H
#define X16METAL_VERA_HOOKS_H

#include <stdint.h>
#include <stdbool.h>

#if defined(VERA_ROLE_RENDER)

#include "vera_rename.h"
#define VERA_HOOK_WRITE(reg, val) ((void)0)
#define VERA_HOOK_READ(reg)       ((void)0)

#else

#ifndef VERA_ROLE_MAIN
#define VERA_ROLE_MAIN 1
#endif
void vera_main_hook_write(uint8_t reg, uint8_t value);
void vera_main_hook_read(uint8_t reg);
#define VERA_HOOK_WRITE(reg, val) vera_main_hook_write((reg), (val))
/* only reads with side effects on VERA state matter: DATA0/DATA1 (auto
 * increment, FX cache/accumulator) and the DCSEL 6 multiplier registers */
#define VERA_HOOK_READ(reg) do { uint8_t r_ = (reg); \
		if (r_ == 3 || r_ == 4 || (r_ >= 9 && r_ <= 12)) vera_main_hook_read(r_); } while (0)

#endif

/* Deterministic power-on VRAM pattern (upstream used rand()): the machine core
 * and every replica must start from bit-identical VRAM. */
static inline void vera_fill_power_on_vram(uint8_t *vram, unsigned n)
{
	uint32_t s = 0x1234567u;
	for (unsigned i = 0; i < n; i++) {
		s ^= s << 13;
		s ^= s >> 17;
		s ^= s << 5;
		vram[i] = (uint8_t)(s >> 8);
	}
}

#endif
