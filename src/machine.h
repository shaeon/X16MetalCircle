/*
 * machine.h - the emulated Commander X16 (runs on its own core) and its
 * thread-safe control interface (used by the UI core).
 *
 * License: GPL-3.0-or-later (part of x16metal); built on the x16-emulator
 * (BSD 2-clause, (c) Michael Steil and contributors).
 */
#ifndef X16METAL_MACHINE_H
#define X16METAL_MACHINE_H

#include <stdint.h>
#include <stdbool.h>
#include "vera_journal.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
	const uint8_t *rom;      /* 512 KiB X16 ROM image                          */
	unsigned       rom_size;
	unsigned       ram_banks;/* 64 = 512 KiB ... 256 = 2 MiB                   */
	unsigned       mhz;      /* 8 (default)                                    */
	unsigned       renderers;/* VERA renderer replicas (0..2)                  */
	bool           fast_load;/* warp while the disk activity LED is on         */
	unsigned       keymap;   /* KERNAL keymap index                            */
	unsigned       audio_rate;   /* host sample rate (0 = 48000)               */
	unsigned       audio_buffers;/* audio ring size in buffers (0 = 8)         */
} machine_config_t;

/* One-time setup (before any core runs the machine). */
void machine_init(const machine_config_t *cfg);
/* The ring all renderer replicas consume. */
vj_ring_t *machine_journal(void);

/* Machine core entry point: runs until machine_request_quit(). */
void machine_run(void);
/* Renderer replica entry point (core 2/3): index 0..renderers-1. */
void render_core_run(unsigned index, unsigned count);

/* ---- control, callable from any core (queued, applied between frames) ---- */
void machine_post_key(bool down, uint16_t hid_scancode);
void machine_post_mouse(int dx, int dy, uint8_t buttons, int wheel);
void machine_post_pad(unsigned slot, bool connected, uint16_t pressed_mask);
void machine_request_reset(void);
void machine_request_pause(bool paused);
bool machine_is_paused(void);
/* path of an image on the FAT volume; NULL or "" detaches */
void machine_request_disk(const char *path);
/* load a PRG (and RUN it) after a reset */
void machine_request_prg(const char *path, bool run);
void machine_request_quit(void);
void machine_set_fast_load(bool on);
void machine_set_cache_mb(unsigned mb);  /* disk image RAM cache budget */
void machine_set_mhz(unsigned mhz);   /* takes effect with the next reset */

/* status for the UI */
bool     machine_disk_attached(void);
bool     machine_activity(void);      /* disk activity LED                  */
bool     machine_warping(void);
unsigned machine_disk_cache_percent(void);
uint64_t machine_frames(void);
uint64_t machine_journal_stalls(void);
uint16_t machine_pc(void);
/* work of the machine core since the last call: busy time, frames and late frames */
void machine_take_work(uint32_t *us, uint32_t *frames, uint32_t *late);
/* time that renderer core 0/1 spent waiting since the last call (us) */
uint32_t render_core_take_idle(unsigned index);
unsigned machine_load_pct(void);    /* % of real time the machine core is busy (100 = too slow) */
bool     machine_has_renderers(void);

/* Called by core 0 forever: SD card I/O for the disk cache (see imgcache). */
bool machine_service_io(void);

#ifdef __cplusplus
}
#endif
#endif
