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
#include <stdbool.h>
bool audio_is_quiet(void);   /* [x16metal] a quarter of a second of exact silence */
void audio_render();

void audio_usage(void);
