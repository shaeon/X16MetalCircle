/*
 * joystick.c - SNES-style joypad shift register emulation (no SDL)
 *
 * Same latch/clock semantics as upstream's joystick.c; the platform layer
 * calls joystick_set_pad() with the current button state of each pad.
 * License: 2-clause BSD
 */
#include "joystick.h"
#include <string.h>

bool Joystick_slots_enabled[NUM_JOYSTICKS] = {true, true, true, true};
uint8_t Joystick_data = 0;

static bool     Joystick_latch = false;
static bool     connected[NUM_JOYSTICKS];
static uint16_t button_mask[NUM_JOYSTICKS] = {0xffff, 0xffff, 0xffff, 0xffff}; /* 0 = pressed */
static uint16_t shift_mask[NUM_JOYSTICKS];

bool joystick_init(void) { return true; }
void joystick_add(int index) { (void)index; }
void joystick_remove(int instance_id) { (void)instance_id; }
void joystick_button_down(int instance_id, uint8_t button) { (void)instance_id; (void)button; }
void joystick_button_up(int instance_id, uint8_t button) { (void)instance_id; (void)button; }

/* pressed: JOY_BTN_* bits, active high. */
void joystick_set_pad(int slot, bool is_connected, uint16_t pressed)
{
	if (slot < 0 || slot >= NUM_JOYSTICKS) {
		return;
	}
	connected[slot] = is_connected;
	button_mask[slot] = (uint16_t)~pressed;
}

static void do_shift(void)
{
	for (int i = 0; i < NUM_JOYSTICKS; ++i) {
		if (connected[i] && Joystick_slots_enabled[i]) {
			Joystick_data |= ((shift_mask[i] & 1) ? (0x80 >> i) : 0);
			shift_mask[i] >>= 1;
		} else {
			Joystick_data |= 0x80 >> i;
		}
	}
}

void joystick_set_latch(bool value)
{
	Joystick_latch = value;
	if (value) {
		for (int i = 0; i < NUM_JOYSTICKS; ++i) {
			shift_mask[i] = button_mask[i] | 0xF000;
		}
		do_shift();
	}
}

void joystick_set_clock(bool value)
{
	if (!Joystick_latch && value) {
		Joystick_data = 0;
		do_shift();
	}
}
