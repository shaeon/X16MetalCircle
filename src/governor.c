/*
 * governor.c - see governor.h
 *
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#include "governor.h"

void governor_init(governor_t *g, unsigned min_mhz, unsigned max_mhz)
{
	g->min = min_mhz;
	g->max = max_mhz < min_mhz ? min_mhz : max_mhz;
	g->cur = g->min;
	g->cap = g->max;
	g->peak = 0;
	g->quiet = 0;
}

void governor_relax(governor_t *g)
{
	if (g->quiet < GOV_QUIET - GOV_SHORT) {
		g->quiet = GOV_QUIET - GOV_SHORT;
		g->peak = 0;
	}
}

/* lowest step that is at least 'mhz' */
static unsigned round_up(const governor_t *g, unsigned mhz)
{
	unsigned f = g->min;
	while (f < mhz && f < g->max) {
		f += GOV_STEP;
	}
	return f > g->max ? g->max : f;
}

unsigned governor_update(governor_t *g, unsigned mode, unsigned load, unsigned late, int warp)
{
	unsigned want = g->cur;
	if (mode != GOV_AUTO) {
		want = mode == GOV_MIN ? g->min : g->max;
		g->quiet = g->peak = 0;
	} else if (warp) {
		want = g->max;                                  /* loading: as fast as possible */
		g->quiet = g->peak = 0;
	} else {
		unsigned need = g->cur * load / 100;            /* MHz at 100 % load */
		if (need > g->peak) {
			g->peak = need;
		}
		if (late || load >= GOV_HIGH) {
			want = round_up(g, need * 100 / GOV_TARGET);
			if (late) {
				want = g->max;          /* a frame was missed: how much is needed is unknown */
			} else if (want < g->cur + GOV_STEP) {
				want = g->cur + GOV_STEP;
			}
			g->quiet = g->peak = 0;
		} else if (++g->quiet >= GOV_QUIET) {
			unsigned f = round_up(g, g->peak * 100 / GOV_TARGET);
			if (f < g->cur) {
				want = f;
			}
			g->quiet = g->peak = 0;
		}
	}
	if (want > g->cap) {
		want = g->cap;
	}
	if (want > g->max) {
		want = g->max;
	}
	if (want < g->min) {
		want = g->min;
	}
	return g->cur = want;
}

void governor_temperature(governor_t *g, unsigned temp, unsigned limit)
{
	if (!limit) {
		g->cap = g->max;
	} else if (temp >= limit) {
		unsigned from = g->cap < g->cur ? g->cap : g->cur;
		g->cap = from >= g->min + GOV_STEP ? from - GOV_STEP : g->min;
	} else if (temp + 5 <= limit && g->cap < g->max) {
		g->cap = g->cap + GOV_STEP < g->max ? g->cap + GOV_STEP : g->max;
	}
}
