/*
 * framesync.h - one emulated frame per refresh of the display.
 *
 * The X16 makes 59.52 frames per second and the display shows 59.94 or 60: left
 * alone, one frame is shown twice about every two seconds, a visible hiccup in
 * anything that scrolls smoothly. Core 0 measures the refresh and publishes it
 * here; the machine then paces its frames by it (0.7-0.8 % faster) and core 0
 * flips pages at a fixed moment of the refresh.
 *
 * Pure logic, checked by tests/host/test_framesync.c.
 *
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#ifndef X16METAL_FRAMESYNC_H
#define X16METAL_FRAMESYNC_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FS_FREE_NS     16800000u    /* 800*525 pixel clocks at 25 MHz: the real X16 */
#define FS_FLIP_US     1500         /* pages flip this long after the refresh       */
#define FS_START_US    1700         /* and the machine starts its frame here        */

/* writer: core 0. period_ns = 0: not synchronised. Returns false (and turns the
 * synchronisation off) if the period is not one the X16 can follow. */
bool     framesync_set(uint64_t vsync_us, uint32_t period_ns);
/* core 0: a refresh was seen at 'us'; corrects the phase. false = far from the prediction */
bool     framesync_seen(uint64_t us);
bool     framesync_on(void);
uint32_t framesync_period_ns(void);           /* what a frame lasts now             */
uint64_t framesync_next(uint64_t now_us, int offset_us);   /* next refresh + offset, > now */

/* machine: the deadline of the next frame, after 'deadline_us' */
uint64_t framesync_deadline(uint64_t deadline_us);

#ifdef __cplusplus
}
#endif

#endif
