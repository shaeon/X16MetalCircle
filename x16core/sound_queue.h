/*
 * sound_queue.h - what the sound core has to do, in order: the time that goes by and the writes to
 * the chips. The machine core fills it (sound_model.c), and the core of the last renderer empties it
 * whenever it can, also while it draws or waits for the screen: the sound does not wait for the
 * picture.
 *
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#ifndef X16METAL_SOUND_QUEUE_H
#define X16METAL_SOUND_QUEUE_H
#include <stdint.h>
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif

enum { SQ_STEP, SQ_RENDER, SQ_PSG, SQ_PCM_CTRL, SQ_PCM_RATE, SQ_PCM_FIFO, SQ_YM, SQ_MIDI, SQ_MIDI_RESET, SQ_RESET, SQ_FRAME };

#define SQ_SIZE 32768u                    /* a power of two: about 150 ms with the PCM at its fastest */

typedef struct {
	uint32_t ev[SQ_SIZE];
	uint32_t head __attribute__((aligned(64)));   /* machine core */
	uint32_t tail __attribute__((aligned(64)));   /* sound core   */
} sound_queue_t;
extern sound_queue_t g_sound_queue;

/* machine core */
void sound_queue_enable(bool on);         /* without a sound core, nothing is queued */
void sound_push(unsigned what, uint32_t data);

/* sound core: does everything that is waiting */
void sound_pump_all(void);
static inline void sound_pump(void)
{
	if (__atomic_load_n(&g_sound_queue.head, __ATOMIC_ACQUIRE) != g_sound_queue.tail) {
		sound_pump_all();
	}
}

#ifdef __cplusplus
}
#endif
#endif
