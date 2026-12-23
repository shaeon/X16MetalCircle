// Commander X16 Emulator
// Copyright (c) 2020 Frank van den Hoef
// All rights reserved. License: 2-clause BSD

#pragma once

#include <SDL.h>

#define AUDIO_SAMPLERATE (25000000 / 512)

void audio_init(unsigned sample_rate, int num_audio_buffers);
void audio_pull(int16_t *dst, unsigned frames);
void audio_close(void);
void audio_step(int cpu_clocks);
unsigned audio_next_event(void);             /* clocks until the timers and the PCM FIFO advance */
#include <stdbool.h>
/* [x16metal] the machine runs at 'milli_pct' / 100000 of its nominal speed (it follows the display) */
void audio_set_speed(uint32_t milli_pct);
/* once per frame: keeps the ring half full, whatever the exact sample rate of the output is */
void audio_set_volume(unsigned pct);      /* 0..100 */
void audio_servo(void);
/* chunks that ran out of samples, and samples thrown away because the ring was full */
void audio_glitches(uint32_t *underruns, uint32_t *overruns);
bool audio_is_quiet(void);   /* [x16metal] a quarter of a second of exact silence */
void audio_render();

void audio_usage(void);
