/*
 * sound_model.h - who does what with the sound.
 *
 * The samples are made on the core of the last renderer (snd_*, in audio.c, vera_psg.c, vera_pcm.c,
 * ymglue.cpp and midicard.c), which gets every register write and the time that goes by from the
 * sound queue (sound_queue.h). The machine core only keeps what a program can ask for, in sound_model.c: how full
 * the PCM FIFO is, and the timers, the IRQ and the busy flag of the YM2151.
 *
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#ifndef X16METAL_SOUND_MODEL_H
#define X16METAL_SOUND_MODEL_H
#include <stdint.h>
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif

/* machine core -> sound queue */
void sound_journal_frame(void);                         /* the end of a frame, not in warp */
void sound_journal_ym(uint8_t reg, uint8_t value);      /* a write that the chip accepted */
void sound_journal_midi(unsigned uart, uint8_t byte);   /* for the synthesizer            */
void sound_journal_midi_reset(void);

/* sound core */
void snd_step(int cpu_clocks);
void snd_render(void);
void snd_psg_reset(void);
void snd_psg_writereg(uint8_t reg, uint8_t val);
void snd_psg_render(int16_t *buf, unsigned num_samples);
void snd_pcm_reset(void);
void snd_pcm_write_ctrl(uint8_t val);
void snd_pcm_write_rate(uint8_t val);
void snd_pcm_write_fifo(uint8_t val);
void snd_pcm_render(int16_t *buf, unsigned num_samples);
void snd_ym_write(uint8_t reg, uint8_t val);
void snd_midi_byte(unsigned uart, uint8_t byte);
void snd_midi_reset(void);

/* machine core: the timers of the YM2151 (ymglue.cpp) */
void ym_model_step(uint32_t samples);

#ifdef __cplusplus
}
#endif
#endif
