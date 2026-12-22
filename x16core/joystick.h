#pragma once
#ifndef JOYSTICK_H
#define JOYSTICK_H

#include <stdint.h>
#include <stdbool.h>

#define JOY_LATCH_MASK 0x04
#define JOY_CLK_MASK 0x08

#define NUM_JOYSTICKS 4

extern uint8_t Joystick_data;
extern bool Joystick_slots_enabled[NUM_JOYSTICKS];

bool joystick_init(void); //initialize SDL controllers
void joystick_add(int index);
void joystick_remove(int index);

void joystick_button_down(int instance_id, uint8_t button);
void joystick_button_up(int instance_id, uint8_t button);

/* x16metal: report a pad's state. 'pressed' uses the SNES bit layout below. */
#define JOY_BTN_A      (1 << 0)
#define JOY_BTN_X      (1 << 1)
#define JOY_BTN_SELECT (1 << 2)
#define JOY_BTN_START  (1 << 3)
#define JOY_BTN_UP     (1 << 4)
#define JOY_BTN_DOWN   (1 << 5)
#define JOY_BTN_LEFT   (1 << 6)
#define JOY_BTN_RIGHT  (1 << 7)
#define JOY_BTN_B      (1 << 8)
#define JOY_BTN_Y      (1 << 9)
#define JOY_BTN_L      (1 << 10)
#define JOY_BTN_R      (1 << 11)
void joystick_set_pad(int slot, bool connected, uint16_t pressed);

void joystick_set_latch(bool value);
void joystick_set_clock(bool value);

#endif
