/*
 * idle.c - event-stream setup and the boot self-test that makes WFE sleeping safe.
 *
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#include <stdint.h>
#include "idle.h"

volatile int x16_wfe_ok = 0;

#if defined(__aarch64__)

/* event on every 0->1 change of counter bit 9: 1024 ticks = 53 us at 19.2 MHz
 * (Pi 3); bit 10 at 54 MHz (Pi 4): 2048 ticks = 38 us */
#define EVNTI   (cnt_freq() > 30000000u ? 10u : 9u)

static volatile uint32_t g_ok_mask, g_bad_mask;
static volatile uint32_t g_verdict;

static inline uint64_t cnt_now(void)
{
	uint64_t v;
	__asm__ volatile("isb\n\tmrs %0, cntvct_el0" : "=r"(v));
	return v;
}

static inline uint64_t cnt_freq(void)
{
	uint64_t f;
	__asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
	return f ? f : 19200000u;
}

void x16_evstream_enable(void)
{
	uint64_t v;
	__asm__ volatile("mrs %0, cntkctl_el1" : "=r"(v));
	v &= ~((0xFull << 4) | (1ull << 3));        /* EVNTI, EVNTDIR (0 = 0->1 transitions) */
	v |= ((uint64_t) EVNTI << 4) | (1ull << 2); /* EVNTEN */
	__asm__ volatile("msr cntkctl_el1, %0\n\tisb" :: "r"(v));
}

void x16_core_selftest(unsigned core)
{
	x16_evstream_enable();
	uint64_t t0 = cnt_now();
	__asm__ volatile("sev\n\twfe" ::: "memory");          /* consume any pending event */
	for (int i = 0; i < 8; i++) {
		__asm__ volatile("wfe" ::: "memory");             /* each needs a fresh event */
	}
	uint64_t dt = cnt_now() - t0;
	int ok = dt < cnt_freq() / 200;                       /* 8 waits in under 5 ms */
	__atomic_fetch_or(ok ? &g_ok_mask : &g_bad_mask, 1u << core, __ATOMIC_RELEASE);
	while (!__atomic_load_n(&g_verdict, __ATOMIC_ACQUIRE)) {
		__asm__ volatile("yield");                        /* barrier: no work before the verdict */
	}
}

void x16_idle_verdict(void)
{
	x16_evstream_enable();
	const uint64_t f = cnt_freq();
	const uint64_t t0 = cnt_now();
	uint64_t last_sev = 0;
	const uint32_t all = 0xEu;                            /* cores 1, 2, 3 */
	for (;;) {
		uint32_t done = __atomic_load_n(&g_ok_mask, __ATOMIC_ACQUIRE) | __atomic_load_n(&g_bad_mask, __ATOMIC_ACQUIRE);
		if ((done & all) == all) {
			break;
		}
		uint64_t dt = cnt_now() - t0;
		if (dt > f / 3) {                                 /* 330 ms: give up on the missing cores */
			break;
		}
		if (dt > f / 50 && dt - last_sev > f / 1000) {    /* after 20 ms: rescue any core stuck in WFE */
			last_sev = dt;
			__asm__ volatile("sev" ::: "memory");
		}
		__asm__ volatile("yield");
	}
	x16_wfe_ok = (__atomic_load_n(&g_ok_mask, __ATOMIC_ACQUIRE) & all) == all && !g_bad_mask;
	__atomic_store_n(&g_verdict, 1, __ATOMIC_RELEASE);
}

#else  /* host build: never sleeps */

void x16_evstream_enable(void) {}
void x16_core_selftest(unsigned core) { (void) core; }
void x16_idle_verdict(void) {}

#endif
