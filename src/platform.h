/*
 * platform.h - what the machine core needs from the platform
 *
 * Implemented by src/platform_circle.cpp on the Raspberry Pi (Circle) and by
 * tests/host/platform_host.c for the x86 test harness. Everything here is
 * plain C so the core stays portable.
 *
 * License: GPL-3.0-or-later (part of x16metal)
 */
#ifndef X16METAL_PLATFORM_H
#define X16METAL_PLATFORM_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- time ---- */
uint64_t plat_micros(void);          /* monotonic microseconds                */
void     plat_relax(void);           /* spin-wait hint (yield / pause)        */

/* ---- logging ---- */
void plat_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* ---- file system (the Pi's FAT volume; paths like "SD:/x16/disk.img") ---- */
typedef struct plat_file plat_file;
plat_file *plat_fopen(const char *path, bool writable);
uint64_t   plat_fsize(plat_file *f);
size_t     plat_fread_at(plat_file *f, uint64_t offset, void *buf, size_t n);
size_t     plat_fwrite_at(plat_file *f, uint64_t offset, const void *buf, size_t n);
void       plat_fclose(plat_file *f);
/* write a whole file: to a temporary one first, so that a power cut never leaves half of it */
bool       plat_fsave(const char *path, const void *data, size_t n);

/* ---- memory for the disk image cache (large, cacheable) ---- */
void *plat_alloc_big(size_t bytes);  /* returns NULL on failure               */
void  plat_free_big(void *p);       /* release what plat_alloc_big returned  */

/* ---- frame sink for renderer cores (implemented by the display code) ---- */
/* Returns the base of the 640x480 XRGB8888 back page for the next frame, plus
 * its pitch in bytes. Called by every renderer once per frame, with the same
 * 'frame_seq' for all of them. May block briefly until the page is free. */
uint8_t *plat_frame_acquire(unsigned frame_seq, unsigned *pitch);
/* A renderer finished writing its share of frame 'frame_seq'. */
void     plat_frame_release(unsigned renderer_index, unsigned frame_seq);

#ifdef __cplusplus
}
#endif
#endif
