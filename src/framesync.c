/*
 * framesync.c - see framesync.h
 *
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#include "framesync.h"

/* written by core 0, read by the machine core: sequence lock */
static uint32_t g_seq;
static uint64_t g_epoch_ns;
static uint32_t g_period;

static uint32_t g_frac;           /* machine: ns not yet in the deadline */

static void publish(uint64_t epoch_ns, uint32_t period)
{
	__atomic_fetch_add(&g_seq, 1, __ATOMIC_ACQ_REL);
	__atomic_store_n(&g_epoch_ns, epoch_ns, __ATOMIC_RELAXED);
	__atomic_store_n(&g_period, period, __ATOMIC_RELAXED);
	__atomic_fetch_add(&g_seq, 1, __ATOMIC_ACQ_REL);
}

static uint32_t snapshot(uint64_t *epoch_ns)
{
	for (;;) {
		uint32_t s = __atomic_load_n(&g_seq, __ATOMIC_ACQUIRE);
		uint64_t e = __atomic_load_n(&g_epoch_ns, __ATOMIC_RELAXED);
		uint32_t p = __atomic_load_n(&g_period, __ATOMIC_RELAXED);
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		if (!(s & 1) && s == __atomic_load_n(&g_seq, __ATOMIC_RELAXED)) {
			*epoch_ns = e;
			return p;
		}
	}
}

/* t - nearest refresh, in ns (-period/2 .. period/2) */
static int64_t phase(uint64_t t_ns, uint64_t epoch, uint32_t period)
{
	int64_t d = (int64_t)(t_ns - epoch) % (int64_t)period;
	if (d < 0) {
		d += period;
	}
	return d > period / 2 ? d - period : d;
}

bool framesync_set(uint64_t vsync_us, uint32_t period_ns)
{
	/* 59.2 - 60.8 Hz: at most 2 % away from the real machine */
	bool ok = period_ns >= 16447000u && period_ns <= 16892000u;
	publish(vsync_us * 1000, ok ? period_ns : 0);
	return ok;
}

bool framesync_on(void)
{
	return __atomic_load_n(&g_period, __ATOMIC_RELAXED) != 0;
}

uint32_t framesync_period_ns(void)
{
	uint32_t p = __atomic_load_n(&g_period, __ATOMIC_RELAXED);
	return p ? p : FS_FREE_NS;
}

bool framesync_seen(uint64_t us)
{
	uint64_t epoch;
	uint32_t p = snapshot(&epoch);
	if (!p) {
		return true;
	}
	int64_t err = phase(us * 1000, epoch, p);
	if (err > 2000000 || err < -2000000) {
		return false;
	}
	/* move the epoch to the refresh just seen, half way to the measurement, and
	 * blame a part of the error on the period */
	uint64_t t = us * 1000 - err;
	int64_t n = (int64_t)(t - epoch + p / 2) / p;
	int64_t dp = n > 0 ? err / n / 2 : 0;
	publish(t + err / 2, (uint32_t)(p + dp));
	return true;
}

uint64_t framesync_next(uint64_t now_us, int offset_us)
{
	uint64_t epoch;
	uint32_t p = snapshot(&epoch);
	if (!p) {
		return now_us;
	}
	int64_t d = (int64_t)((now_us - (int64_t)offset_us) * 1000 - epoch) % (int64_t)p;
	if (d < 0) {
		d += p;
	}
	return now_us + (uint64_t)(p - d + 999) / 1000;
}

uint64_t framesync_deadline(uint64_t deadline_us)
{
	uint64_t epoch;
	uint32_t p = snapshot(&epoch);
	uint64_t ns = g_frac + (uint64_t)(p ? p : FS_FREE_NS);
	if (p) {
		/* pull the phase in by at most 0.3 ms per frame: nobody hears or sees it */
		int64_t err = phase(deadline_us * 1000 + ns - FS_START_US * 1000, epoch, p);
		if (err > 300000) {
			err = 300000;
		} else if (err < -300000) {
			err = -300000;
		}
		ns -= err;
	}
	g_frac = (uint32_t)(ns % 1000);
	return deadline_us + ns / 1000;
}
