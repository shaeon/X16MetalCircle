/* test_cpu.c - fast6502() against step6502(): random programs on random memory, compared clock by clock */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cpu_unity.c"
/* what the memory map wants from the rest of the machine: none of it is here */
uint8_t *CART; bool debugger_enabled, disable_emu_cmd_keys, has_midi_card, has_serial_card, has_via2, is_gen2, log_keyboard, log_video, save_on_exit;
uint8_t keymap; uint16_t num_banks = 1, num_ram_banks = 4;
echo_mode_t echo_mode; gif_recorder_state_t record_gif; uint16_t midi_card_addr, serial_card_addr;
static uint32_t S; static uint32_t R(void) { S ^= S << 13; S ^= S >> 17; S ^= S << 5; return S; }
/* the cartridge: bank 32 is RAM and bank 33 is ROM */
uint8_t cartridge_read(uint16_t a, uint8_t b) { return CART[((uint32_t)(b - 32) << 14) + a - 0xc000]; }
void cartridge_write(uint16_t a, uint8_t b, uint8_t v) { if (b == 32) CART[a - 0xc000] = v; }
static uint32_t ports;                    /* what goes through the data ports of the VERA, and in which order */
uint8_t video_read(uint8_t r, bool d) { ports = ports * 31 + r; return (uint8_t)(ports >> 7); }
bool video_data_is_timed(uint8_t p) { return (ports ^ p) % 5 == 0; }
void video_write(uint8_t r, uint8_t v) { ports = ports * 37 + r * 256 + v; }
/* what the registers of the emulator itself keep */
#define HOST() (clock_snap = clock_base = 0, addr_ym = 0, echo_mode = 0, record_gif = 0, keymap = 0, log_video = log_keyboard = save_on_exit = debugger_enabled = disable_emu_cmd_keys = false)
int main(int argc, char **argv)
{
	int runs = argc > 1 ? atoi(argv[1]) : 3000, bad = 0; unsigned long long fast = 0, all = 0;
	memory_init();
	warn_rockwell = false;
	static uint8_t ram0[0xa000], bram0[256 * 8192], ram1[0xa000], cart0[16384], cart1[16384];
	uint8_t *bram1 = malloc(sizeof bram0);
	HOST();
	S = 12345; CART = malloc(224 * 16384); for (int i = 0; i < 224 * 16384; i++) CART[i] = (uint8_t)(R() >> 9);
	for (int r = 1; r <= runs && bad < 5; r++) {
		S = (uint32_t)r * 2654435761u | 1;
		for (int i = 0; i < 0x9f00; i++) RAM[i] = (uint8_t)(R() >> 9);
		for (int i = 0; i < 0x60; i++) RAM[2 + (R() & 0xfe)] = (uint8_t)(R() % 0x9f);      /* pointers that stay in memory, mostly */
		if (r % 4 == 0) for (int i = 0; i < 600; i++) { int a = 0x200 + R() % 0x9c00; RAM[a] = R() & 1 ? 0x8d : 0xad; RAM[a + 1] = 0x23 + (R() & 1); RAM[a + 2] = 0x9f; }
		if (r % 7 == 1) for (int i = 0; i < 4 * 8192; i++) BRAM[i] = (uint8_t)(R() >> 9);
		if (r == 1) for (int i = 0; i < (int)sizeof ROM; i++) ROM[i] = (uint8_t)(R() >> 9);
		ram_bank = R() % 6; RAM[0] = ram_bank; rom_bank = r % 3 ? R() % 34 : 32 + (R() & 1); RAM[1] = rom_bank;
		reset6502(false);
		regs.pc = r % 5 == 0 ? 0xa000 + R() % 0x1ff0 : r % 5 == 1 ? 0xc000 + R() % 0x3000 : 0x200 + R() % 0x9c00;
		regs.a = R(); regs.xl = R(); regs.yl = R(); regs.sp = 0x100 | (R() & 255); regs.status = (R() & 0xf7) | 0x30; if (r % 9 == 0) regs.status |= 8;
		clockticks6502 = R() % 3 ? R() : 0xfffffff0u; ports = 1;
		memcpy(ram0, RAM, sizeof ram0); memcpy(bram0, BRAM, 4 * 8192); memcpy(cart0, CART, sizeof cart0);
		const struct regs r0 = regs; const uint32_t c0 = clockticks6502; const uint8_t rb = rom_bank, mb = ram_bank;
		unsigned n = 0, k = 0;
		while (n < 400 && !waiting) { k = fast6502(clockticks6502 + 1 + R() % 40); fast += k; if (!k) { step6502(); k = 1; } n += k; }
		const struct regs r1 = regs; const uint32_t c1 = clockticks6502, p1 = ports; const uint8_t w1 = waiting, rb1 = rom_bank, mb1 = ram_bank;
		memcpy(ram1, RAM, sizeof ram1); memcpy(bram1, BRAM, 4 * 8192); memcpy(cart1, CART, sizeof cart1);
		memcpy(RAM, ram0, sizeof ram0); memcpy(BRAM, bram0, 4 * 8192); memcpy(CART, cart0, sizeof cart0); regs = r0; clockticks6502 = c0; rom_bank = rb; ram_bank = mb; HOST(); waiting = 0; ports = 1;
		for (unsigned i = 0; i < n; i++) step6502();
		all += n;
		if (r1.pc != regs.pc || r1.a != regs.a || r1.xl != regs.xl || r1.yl != regs.yl || r1.sp != regs.sp || r1.status != regs.status || c1 != clockticks6502
		    || p1 != ports || w1 != waiting || rb1 != rom_bank || mb1 != ram_bank || memcmp(ram1, RAM, sizeof ram1) || memcmp(bram1, BRAM, 4 * 8192) || memcmp(cart1, CART, sizeof cart1)) {
			printf("run %d, %u instructions: pc %04x/%04x a %02x/%02x x %02x/%02x y %02x/%02x s %03x/%03x p %02x/%02x clock %u/%u ports %d ram %d\n", r, n, r1.pc, regs.pc, r1.a, regs.a,
			       r1.xl, regs.xl, r1.yl, regs.yl, r1.sp, regs.sp, r1.status, regs.status, c1 - c0, clockticks6502 - c0, p1 == ports, !memcmp(ram1, RAM, sizeof ram1));
			bad++;
		}
		waiting = 0; HOST();
	}
	printf("%s: 65C02 fast path (%llu instructions, %.0f %% of them fast)\n", bad ? "FAIL" : "PASS", all, 100.0 * fast / all);
	return bad != 0;
}
