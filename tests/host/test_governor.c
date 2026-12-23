/* test_governor.c - the clock governor against a simulated machine */
#include <stdio.h>
#include "governor.h"
static int bad;
static void check(const char *what, int ok) { printf("governor: %-46s %s\n", what, ok ? "ok" : "FAIL"); bad |= !ok; }
/* n calls with a program that needs 'need' MHz at 100 % */
static unsigned run(governor_t *g, unsigned need, int n, unsigned mode, int warp)
{
	unsigned f = g->cur;
	while (n--) {
		unsigned load = need * 100 / f;
		f = governor_update(g, mode, load > 100 ? 100 : load, load > 100, warp);
	}
	return f;
}
int main(void)
{
	governor_t g;
	governor_init(&g, 600, 1200);
	check("starts at the minimum", g.cur == 600);
	check("light program stays at the minimum", run(&g, 300, 100, GOV_AUTO, 0) == 600);
	unsigned f = run(&g, 700, 10, GOV_AUTO, 0);
	check("heavy program: enough clock within 2 s", f >= 800 && f <= 1200);
	f = run(&g, 700, 260, GOV_AUTO, 0);
	check("and settles without oscillating", f == 1000 && run(&g, 700, 1, GOV_AUTO, 0) == f && run(&g, 700, 277, GOV_AUTO, 0) == f);
	check("a 10 s pause does not lower it", run(&g, 200, 50, GOV_AUTO, 0) == f);
	run(&g, 700, 5, GOV_AUTO, 0);
	check("back to the minimum when it ends", run(&g, 200, 220, GOV_AUTO, 0) == 600);
	check("warp uses the maximum", run(&g, 200, 1, GOV_AUTO, 1) == 1200);
	check("fixed minimum", run(&g, 1100, 5, GOV_MIN, 0) == 600);
	check("fixed maximum", run(&g, 100, 5, GOV_MAX, 0) == 1200);
	for (int i = 0; i < 3; i++) { governor_temperature(&g, 76, 75); run(&g, 100, 10, GOV_MAX, 0); }
	check("too hot: one step down each time", g.cur == 900);
	for (int i = 0; i < 20; i++) governor_temperature(&g, 80, 75);
	check("never below the minimum", run(&g, 1100, 5, GOV_AUTO, 0) == 600);
	governor_temperature(&g, 72, 75);
	check("no change inside the 5 C margin", g.cap == 600);
	for (int i = 0; i < 10; i++) governor_temperature(&g, 65, 75);
	check("cool again: limit removed", g.cap == 1200);
	governor_init(&g, 600, 1400);
	run(&g, 1500, 1, GOV_AUTO, 0);
	unsigned top = g.cur;
	for (int i = 0; i < 12; i++) { governor_relax(&g); run(&g, 200, 1, GOV_AUTO, 0); }
	check("at the BASIC prompt it comes down in 2 s", top == 1400 && g.cur == 600);
	governor_init(&g, 600, 1500);
	check("Pi 4 range", run(&g, 1400, 20, GOV_AUTO, 0) == 1500);
	return bad;
}
