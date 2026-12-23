/*
 * idle.h - cheap waiting for the Pi cores (less heat than spinning).
 *
 * A core that has nothing to do sleeps in WFE instead of burning power in a
 * YIELD loop.  WFE wakes on interrupts, on SEV from another core, and on the
 * ARM generic-timer event stream, which x16_evstream_enable() turns on (a
 * wake-up about every 53 us).  The event stream is what guarantees that a
 * sleeping core never sleeps forever, so it is verified once at boot by
 * x16_core_selftest()/x16_idle_verdict(); if it does not work, x16_wfe_ok stays
 * 0 and every wait falls back to plain spinning (as before).
 *
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#ifndef X16METAL_IDLE_H
#define X16METAL_IDLE_H

#ifdef __cplusplus
extern "C" {
#endif

extern volatile int x16_wfe_ok;   /* 1 = sleeping in WFE is safe on this system  */

void x16_evstream_enable(void);   /* this core: generic-timer event stream, ~53 us */
void x16_core_selftest(unsigned core);   /* cores 1..3 at start; returns when core 0 has decided */
void x16_idle_verdict(void);      /* core 0, right after the other cores were started */

/* wake sleeping cores early (optional: the event stream bounds the delay anyway) */
static inline void x16_wake(void)
{
#if defined(__aarch64__)
	__asm__ volatile("dsb ish\n\tsev" ::: "memory");
#endif
}

/* One step of a wait loop.  *spins counts consecutive empty polls: the first few
 * only YIELD (the data usually arrives within microseconds), then the core sleeps.
 * Reset *spins to 0 whenever the wait made progress. */
static inline void x16_wait(unsigned *spins)
{
#if defined(__aarch64__)
	if (x16_wfe_ok && ++*spins > 40) {
		__asm__ volatile("wfe" ::: "memory");
	} else {
		__asm__ volatile("yield" ::: "memory");
	}
#elif defined(__arm__)
	(void) spins;
	__asm__ volatile("yield" ::: "memory");
#elif defined(__x86_64__) || defined(__i386__)
	(void) spins;
	__asm__ volatile("pause" ::: "memory");
#else
	(void) spins;
#endif
}

/* Sleep once if allowed (for waits known to be long, e.g. until the next frame). */
static inline void x16_sleep_hint(void)
{
#if defined(__aarch64__)
	if (x16_wfe_ok) {
		__asm__ volatile("wfe" ::: "memory");
		return;
	}
	__asm__ volatile("yield" ::: "memory");
#elif defined(__x86_64__) || defined(__i386__)
	__asm__ volatile("pause" ::: "memory");
#endif
}

#ifdef __cplusplus
}
#endif

#endif
