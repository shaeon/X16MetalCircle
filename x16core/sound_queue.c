/*
 * sound_queue.c - see sound_queue.h
 *
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#include "sound_queue.h"
#include "sound_model.h"
#include "audio.h"
#include "framesync.h"
#include "idle.h"

sound_queue_t g_sound_queue;
static bool g_on;

void sound_queue_enable(bool on) { g_on = on; }

void sound_push(unsigned what, uint32_t data)
{
	sound_queue_t *q = &g_sound_queue;
	if (!g_on) {
		return;
	}
	const uint32_t h = q->head;
	unsigned spins = 0;
	while (h - __atomic_load_n(&q->tail, __ATOMIC_ACQUIRE) >= SQ_SIZE) {
		x16_wait(&spins);
	}
	q->ev[h % SQ_SIZE] = what << 28 | data;
	__atomic_store_n(&q->head, h + 1, __ATOMIC_RELEASE);
}

void sound_pump_all(void)
{
	sound_queue_t *q = &g_sound_queue;
	uint32_t t = q->tail;
	const uint32_t h = __atomic_load_n(&q->head, __ATOMIC_ACQUIRE);
	while (t != h) {
		const uint32_t e = q->ev[t % SQ_SIZE], d = e & 0x0FFFFFFF;
		switch (e >> 28) {
		case SQ_STEP: snd_step((int)d); break;
		case SQ_RENDER: snd_render(); break;
		case SQ_PSG: snd_psg_writereg((uint8_t)(d >> 8), (uint8_t)d); break;
		case SQ_PCM_CTRL: snd_pcm_write_ctrl((uint8_t)d); break;
		case SQ_PCM_RATE: snd_pcm_write_rate((uint8_t)d); break;
		case SQ_PCM_FIFO: snd_pcm_write_fifo((uint8_t)d); break;
		case SQ_YM: snd_render(); snd_ym_write((uint8_t)(d >> 8), (uint8_t)d); break;    /* up to now with the old value */
		case SQ_MIDI: snd_midi_byte(d >> 8, (uint8_t)d); break;
		case SQ_MIDI_RESET: snd_midi_reset(); break;
		case SQ_RESET: snd_render(); snd_psg_reset(); snd_pcm_reset(); break;
		case SQ_FRAME:                    /* a frame of the X16, at its normal speed */
			audio_set_speed((uint32_t)((uint64_t)FS_FREE_NS * 100000 / framesync_period_ns()));
			audio_servo();
			break;
		}
		if ((++t & 63) == 0) {
			__atomic_store_n(&q->tail, t, __ATOMIC_RELEASE);
		}
	}
	__atomic_store_n(&q->tail, t, __ATOMIC_RELEASE);
}
