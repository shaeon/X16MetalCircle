/*
 * imgcache.h - RAM cache + read-ahead for the emulated SD card image
 *
 * The X16's SD card emulation reads 512-byte sectors. Going to the real SD
 * card for each one would stall the 65C02 emulation, so the image lives in a
 * chunk cache in RAM:
 *
 *  - 64 KiB chunks, loaded on demand (one big multi-block read each).
 *  - If the image fits in the budget the whole thing is eventually resident:
 *    after a demand miss the service thread keeps prefetching sequentially
 *    from the last access, wrapping around, until everything is loaded.
 *  - Larger images use a clock-replacement cache.
 *  - Writes go to RAM and are written back by the service thread per dirty
 *    sector run (never the whole chunk).
 *
 * Threading: the machine core calls imgcache_read/write; ONE other thread
 * (Pi core 0) calls imgcache_service() in a loop and owns all SD card I/O.
 * For single-threaded use (host tests) call imgcache_set_inline_service().
 *
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#ifndef X16METAL_IMGCACHE_H
#define X16METAL_IMGCACHE_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "platform.h"

#ifdef __cplusplus
extern "C" {
#endif

#define IMGC_CHUNK_SHIFT 16
#define IMGC_CHUNK_SIZE  (1u << IMGC_CHUNK_SHIFT)

typedef struct imgcache imgcache_t;

/* budget_bytes: RAM to use for the cache (rounded down to whole chunks) */
imgcache_t *imgcache_create(plat_file *f, size_t budget_bytes);
void        imgcache_destroy(imgcache_t *c);   /* flushes first */

uint64_t imgcache_size(const imgcache_t *c);
bool     imgcache_fully_resident(const imgcache_t *c);
/* percentage of chunks resident (0..100), for the UI */
unsigned imgcache_loaded_percent(const imgcache_t *c);

/* machine-core side. Return number of bytes transferred (n, or less at EOF). */
size_t imgcache_read(imgcache_t *c, uint64_t off, void *buf, size_t n);
size_t imgcache_write(imgcache_t *c, uint64_t off, const void *buf, size_t n);

/* service-thread side: perform pending work. Returns true if it did I/O
 * (so the caller may skip idling). */
bool imgcache_service(imgcache_t *c);

/* write back everything dirty (service thread or while the machine is paused) */
void imgcache_flush(imgcache_t *c);

/* the owner of the card changed this part of it: update the copy in RAM, if any (service thread) */
void imgcache_changed(imgcache_t *c, uint64_t off, const void *buf, size_t n);

/* if set, imgcache_read() drives the service itself while it waits */
void imgcache_set_inline_service(imgcache_t *c, bool on);
/* stop background prefetching (e.g. while the menu uses the SD card) */
void imgcache_set_prefetch(imgcache_t *c, bool on);

#ifdef __cplusplus
}
#endif
#endif
