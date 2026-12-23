/*
 * midicard.h - the X16's MIDI card: two UARTs, and where their MIDI goes
 *
 * The first UART has the MIDI sockets: what the X16 sends there plays on a built-in synthesizer
 * (TinySoundFont with an .sf2 file of the SD card) or leaves through USB or GPIO14 (midiio.cpp),
 * and a USB keyboard comes in. The second one has a wavetable board: always the synthesizer.
 *
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#ifndef X16METAL_MIDICARD_H
#define X16METAL_MIDICARD_H
#include <stdint.h>
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif

enum { MIDI_TO_SYNTH = 0, MIDI_TO_USB, MIDI_TO_GPIO14 };

/* any core */
void     midicard_configure(unsigned address, int out, unsigned volume);  /* address 0: no card; with the next reset */
void     midicard_volume(unsigned pct);
/* core 0: an .sf2 file in memory; parses it and hands it over (the buffer can go afterwards) */
bool     midicard_sounds(const void *sf2, unsigned size);
bool     midicard_has_sounds(void);
unsigned midicard_voices(void);              /* sounding now, for the menu */
unsigned midicard_take(uint8_t *out, unsigned max);   /* core 0: bytes for the outside */
void     midicard_put(uint8_t byte);         /* core 0: a byte from outside */

#ifdef __cplusplus
}
#endif
#endif
