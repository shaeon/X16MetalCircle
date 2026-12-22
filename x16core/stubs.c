/*
 * stubs.c - features of the desktop emulator that are not part of the
 * bare-metal port: WAV recording. (The MIDI card is src/midicard.c.)
 * (Provides the symbols the retained core files still reference.)
 *
 * License: 2-clause BSD (same as the X16 emulator)
 */
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include "wav_recorder.h"

void wav_recorder_shutdown(void) {}
void wav_recorder_process(const int16_t *samples, const int num_samples) { (void)samples; (void)num_samples; }
void wav_recorder_set(wav_recorder_command_t command) { (void)command; }
uint8_t wav_recorder_get_state(void) { return 0; }
void wav_recorder_set_path(const char *path) { (void)path; }
