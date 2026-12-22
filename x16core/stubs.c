/*
 * stubs.c - features of the desktop emulator that are not part of the
 * bare-metal port: WAV recording, the serial MIDI card / FluidSynth synth.
 * (Provides the symbols the retained core files still reference.)
 *
 * License: 2-clause BSD (same as the X16 emulator)
 */
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include "wav_recorder.h"
#include "midi.h"

void wav_recorder_shutdown(void) {}
void wav_recorder_process(const int16_t *samples, const int num_samples) { (void)samples; (void)num_samples; }
void wav_recorder_set(wav_recorder_command_t command) { (void)command; }
uint8_t wav_recorder_get_state(void) { return 0; }
void wav_recorder_set_path(const char *path) { (void)path; }

bool fs_midi_in_connect = false;
void midi_init(void) {}
void midi_serial_init(void) {}
void midi_serial_step(int clocks) { (void)clocks; }
uint8_t midi_serial_read(uint8_t reg, bool debugOn) { (void)reg; (void)debugOn; return 0x9f; }
void midi_serial_write(uint8_t reg, uint8_t val) { (void)reg; (void)val; }
void midi_load_sf2(uint8_t *filename) { (void)filename; }
void midi_synth_render(int16_t *buf, int len) { memset(buf, 0, (size_t)len * 2 * sizeof(int16_t)); }
bool midi_serial_irq(void) { return false; }
