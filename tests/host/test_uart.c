/* test_uart.c - the 16550 of the expansion cards */
#include "uart16550.h"
#include <stdio.h>
#include <string.h>
bool g_extras;
static uint8_t out[100], in[100];
static int nout, nin, pin, bad;
static void snd(void *c, uint8_t b) { (void)c; out[nout++] = b; }
static int rcv(void *c) { (void)c; return pin < nin ? in[pin++] : -1; }
static uart16550_t u = { .send = snd, .receive = rcv, .osc_hz = 14745600 };
static void ok(const char *t, int c) { printf("uart: %-60s %s\n", t, c ? "ok" : "FAIL"); bad += !c; }
static uint8_t r(int a) { return uart_read(&u, (uint8_t)a, false); }
static void w(int a, int v) { uart_write(&u, (uint8_t)a, (uint8_t)v, 8); }
static void run(int clocks) { while (clocks > 0) { uart_step(&u, 24); clocks -= 24; } }
static void setup(int fcr, int mcr) { uart_reset(&u, 8); w(3, 0x80); w(0, 8); w(1, 0); w(3, 3); w(2, fcr); w(4, mcr); nout = nin = pin = 0; }
int main(void)
{
	/* 115200 baud, 8 MHz: a character is 694 clocks */
	setup(0, 3);
	ok("scratch register", (w(7, 0x5A), r(7) == 0x5A));
	ok("empty after a reset", r(5) == 0x60);
	w(0, 'A');
	ok("a byte takes its time", (run(600), nout == 0) && (run(150), nout == 1 && out[0] == 'A'));
	setup(1, 3);
	for (int i = 0; i < 16; i++) w(0, i);
	w(0, 99);
	ok("16 bytes go out, in order", (run(17 * 700), nout == 16 || nout == 17) && out[0] == 0 && out[15] == 15);
	setup(1, 3); w(1, 2); w(4, 11);
	ok("interrupt: nothing to send", uart_irq(&u) && (r(2) & 15) == 2 && !uart_irq(&u));
	w(0, 1); run(800);
	ok("and again when the last one has left the FIFO", uart_irq(&u));
	setup(0x81, 11); w(1, 1); u.flow = true; nin = 10; for (int i = 0; i < 10; i++) in[i] = (uint8_t)(i + 1);
	run(4 * 694); ok("level 8: no interrupt with a few", !uart_irq(&u) && (r(5) & 1));
	run(6 * 694); ok("level 8: interrupt", uart_irq(&u) && (r(2) & 15) == 4);
	run(4 * 694); for (int i = 0; i < 8; i++) r(0);
	ok("the rest below the level", !uart_irq(&u)); run(5 * 694);
	ok("until it has waited too long", uart_irq(&u) && (r(2) & 15) == 12 && r(0) == 9 && r(0) == 10 && !uart_irq(&u));
	setup(1, 1); nin = 5; run(5000); ok("RTS off: the other side waits", pin == 0);
	w(4, 3); run(5000); ok("RTS on: it sends", pin == 5);
	setup(0x41, 0x23); nin = 50; run(60000); ok("automatic RTS: stops at the level, nothing lost", pin == 4 && !(r(5) & 2));
	setup(1, 3); u.flow = false; nin = 30; run(30 * 800); ok("without flow control: overrun", (r(5) & 2) && !(r(5) & 2));
	setup(1, 0x13); w(0, 0x77); run(1500); ok("loop back", nout == 0 && r(0) == 0x77 && (r(6) & 0xF0) == 0x30);
	setup(1, 3); r(6); uart_inputs(&u, true, true, false, true); ok("lines and their changes", r(6) == 0xBB && r(6) == 0xB0);
	return bad != 0;
}
