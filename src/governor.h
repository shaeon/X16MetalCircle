/*
 * governor.h - picks the lowest ARM clock that runs the emulation comfortably.
 *
 * Pure logic (no Circle), so that tests/host/test_governor.c can check it.
 * Heat grows with the clock and with the square of the core voltage, which the
 * firmware raises with the clock: running slow and busy is cooler than running
 * fast and sleeping.
 *
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#ifndef X16METAL_GOVERNOR_H
#define X16METAL_GOVERNOR_H

#ifdef __cplusplus
extern "C" {
#endif

enum { GOV_AUTO = 0, GOV_MIN = 1, GOV_MAX = 2 };

typedef struct {
	unsigned min, max;      /* MHz, from the firmware                         */
	unsigned cur;           /* MHz asked for now                              */
	unsigned cap;           /* MHz, lowered while the SoC is too hot          */
	unsigned peak;          /* highest need (MHz at 100 %) seen since 'quiet' */
	unsigned quiet;         /* calls in a row without raising the clock       */
} governor_t;

#define GOV_SHORT      10u  /* and at the BASIC prompt, where nothing is about to happen */
#define GOV_STEP       100u /* MHz */
#define GOV_TARGET     70u  /* % of load aimed at                             */
#define GOV_HIGH       80u  /* % of load that raises the clock                */
#define GOV_QUIET      100u /* calls (20 s) before lowering it: longer than the
                             * black screens between the scenes of a demo      */

/* the X16 waits at the BASIC prompt: come down after GOV_SHORT calls instead of GOV_QUIET */
void governor_relax(governor_t *g);
void governor_init(governor_t *g, unsigned min_mhz, unsigned max_mhz);
/* every 200 ms: load % of the busiest core, frames that ended late, warp on.
 * Returns the clock to use (MHz). */
unsigned governor_update(governor_t *g, unsigned mode, unsigned load, unsigned late, int warp);
/* every 2 s: temperature and limit in C (limit 0 = no limit) */
void governor_temperature(governor_t *g, unsigned temp, unsigned limit);

#ifdef __cplusplus
}
#endif

#endif
