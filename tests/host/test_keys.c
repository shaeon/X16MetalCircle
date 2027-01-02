/* The keyboard command $F3 (how a held key repeats), as the KERNAL sends it to the SMC,
 * and the keyboard buffer. Checks i2c.c, smc.c and machine_key_repeat_times(). */
#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include "i2c.h"
#include "smc.h"
#include "machine.h"

extern uint8_t activity_led;
static int fails;
static void chk(const char *what, bool ok) { printf("%s: %s\n", ok ? "PASS" : "FAIL", what); fails += !ok; }

static void line(int clk, int data) { i2c_port.clk_in = clk; i2c_port.data_in = data; i2c_step(); }
static void start(void) { line(1, 1); line(1, 0); line(0, 0); }
static void stop(void)  { line(0, 0); line(1, 0); line(1, 1); }
static void byte(uint8_t v)
{
	for (int i = 7; i >= 0; i--) { int b = v >> i & 1; line(0, b); line(1, b); line(0, b); }
	line(0, 1); line(1, 1); line(0, 1);              /* the answer */
}
static void times(unsigned d, unsigned p, const char *what)
{
	unsigned a, b;
	machine_key_repeat_times(&a, &b);
	chk(what, a == d && b >= p - 1 && b <= p + 1);
}

int main(void)
{
	i2c_reset_state();
	times(500000, 91667, "as it starts: 500 ms, 10.9 per second");
	start(); byte(0x84); byte(0x1a); byte(0xf3); byte(0x00); stop();
	times(250000, 33333, "$F3 $00: 250 ms, 30 per second");
	start(); byte(0x84); byte(0x1a); byte(0xf3); byte(0x7f); stop();
	times(1000000, 500000, "$F3 $7F: 1 s, 2 per second");
	start(); byte(0x84); byte(0x1a); byte(0xed); byte(0x02); stop();
	times(1000000, 500000, "another command changes nothing");
	start(); byte(0x84); byte(0x1a); byte(0xf3); stop();          /* cut short */
	start(); byte(0x84); byte(0x1a); byte(0xf3); byte(0x2b); stop();
	times(500000, 91667, "after one cut short, the next one is understood");
	start(); byte(0x84); byte(0x05); byte(0xff); stop();
	chk("the other commands still work (activity LED)", activity_led == 255);
	chk("empty keyboard buffer", i2c_kbd_buffer_empty());
	i2c_kbd_buffer_add(31);
	chk("buffer with a key", !i2c_kbd_buffer_empty());
	chk("the key is read", i2c_kbd_buffer_next() == 31 && i2c_kbd_buffer_empty());
	start(); byte(0x84); byte(0x1a); byte(0xf3); byte(0x00); stop();
	i2c_reset_state();
	times(500000, 91667, "a reset brings back the normal rate");
	return fails != 0;
}
