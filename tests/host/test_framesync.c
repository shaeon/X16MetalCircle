/* test_framesync.c - frames shown twice or lost, with and without synchronisation */
#include <stdio.h>
#include <stdlib.h>
#include "framesync.h"
static int bad;
static void check(const char *what, int ok) { printf("framesync: %-52s %s\n", what, ok ? "ok" : "FAIL"); bad |= !ok; }

/* 60 s of a display with a refresh every 'real' ns; the machine takes work% of a frame.
 * Counts refreshes that repeat a picture, after the first 2 s. */
static int repeats(double real, unsigned work, int sync, double measured, uint64_t *drift)
{
	double v0 = 1234567.0;                             /* us of the first refresh */
	srand(1);
	framesync_set((uint64_t)v0, sync ? (uint32_t)measured : 0);
	uint64_t dl = 1240000, done = 0, slot = framesync_next(1240000, FS_FLIP_US);
	int complete = 0, shown = 0, rep = 0, last = 0;
	double next_v = v0;
	uint64_t start = dl, fin = start + framesync_period_ns() / 1000 * work / 100;
	int seen = 0;
	for (uint64_t t = 1240000; t < 1240000 + 60000000ull; t += 50) {
		if (!done && t >= fin) { complete++; done = 1; }
		if (done && t >= dl) {
			start = t; dl = framesync_deadline(dl);
			fin = start + framesync_period_ns() / 1000 * work / 100 + rand() % 300; done = 0;
		}
		if (sync ? t >= slot : 1) {
			if (complete > shown) shown = sync ? shown + 1 : complete;
			if (sync) slot = framesync_next(t, FS_FLIP_US);
		}
		while (next_v <= t) {
			if (t > 3240000 && shown == last) rep++;
			last = shown;
			++seen; if (sync && (seen == 60 || seen == 120 || seen == 240 || seen == 480 || seen % 600 == 0)) framesync_seen((uint64_t)next_v + rand() % 60);
			next_v += real / 1000;
		}
	}
	uint64_t n = framesync_next(1240000 + 60000000ull, 0);
	double k = ((double)n - v0) / (real / 1000);
	*drift = (uint64_t)((k - (long)(k + 0.5) < 0 ? -(k - (long)(k + 0.5)) : k - (long)(k + 0.5)) * real / 1000);
	return rep;
}
int main(void)
{
	uint64_t d;
	int r = repeats(16666667, 60, 0, 0, &d);
	printf("framesync: free running at 60 Hz: %d repeated in 58 s\n", r);
	check("without it, frames are repeated", r > 20);
	check("60 Hz: none repeated", repeats(16666667, 60, 1, 16666667, &d) == 0);
	check("59.94 Hz: none repeated", repeats(16683350, 60, 1, 16683350, &d) == 0);
	check("busy machine (90 %)", repeats(16666667, 90, 1, 16666667, &d) == 0);
	check("measured 0.02 % wrong: corrected", repeats(16666667, 60, 1, 16670000, &d) == 0 && d < 400);
	check("75 Hz display: not followed", !framesync_set(1000, 13333333) && !framesync_on() && framesync_period_ns() == FS_FREE_NS);
	framesync_set(1000, 16666667);
	check("a refresh far from the prediction is refused", !framesync_seen(1000 + 16667 * 5 + 6000));
	check("next slot is in the future", framesync_next(50000, 1500) > 50000 && framesync_next(50000, 1500) <= 66668);
	return bad;
}
