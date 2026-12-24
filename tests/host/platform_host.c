/* platform_host.c - host (Linux) implementation of platform.h for tests */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <time.h>
#include <sched.h>
#include <stdatomic.h>
#include "platform.h"

struct plat_file { FILE *f; };

uint64_t plat_micros(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000u + ts.tv_nsec / 1000;
}
void plat_relax(void)
{
#if defined(__x86_64__)
	__asm__ volatile("pause");
#endif
}
void plat_log(const char *fmt, ...)
{
	va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap);
}
plat_file *plat_fopen(const char *path, bool writable)
{
	FILE *f = fopen(path, writable ? "r+b" : "rb");
	if (!f) return NULL;
	plat_file *p = malloc(sizeof *p);
	p->f = f;
	return p;
}
uint64_t plat_fsize(plat_file *f)
{
	long cur = ftell(f->f); fseek(f->f, 0, SEEK_END); long n = ftell(f->f); fseek(f->f, cur, SEEK_SET);
	return (uint64_t)n;
}
size_t plat_fread_at(plat_file *f, uint64_t off, void *buf, size_t n)
{ fseek(f->f, (long)off, SEEK_SET); return fread(buf, 1, n, f->f); }
size_t plat_fwrite_at(plat_file *f, uint64_t off, const void *buf, size_t n)
{ fseek(f->f, (long)off, SEEK_SET); size_t r = fwrite(buf, 1, n, f->f); fflush(f->f); return r; }
void plat_fclose(plat_file *f) { if (f) { fclose(f->f); free(f); } }
bool plat_fsave(const char *path, const void *data, size_t n)
{
	FILE *f = fopen(path, "wb");
	if (!f) return false;
	bool ok = fwrite(data, 1, n, f) == n;
	return fclose(f) == 0 && ok;
}
bool plat_card_lent(void) { return false; }
bool plat_card_may_write(uint32_t lba) { (void)lba; return true; }
bool plat_card_allows(uint32_t lba, const uint8_t *data, const uint8_t *old) { (void)lba; (void)data; (void)old; return true; }
void plat_card_own_file(const char *path) { (void)path; }
void plat_card_hooks(void (*c)(uint64_t, const void *, size_t), void (*f)(void)) { (void)c; (void)f; }
void *plat_alloc_big(size_t bytes) { return calloc(1, bytes); }
void plat_free_big(void *p) { free(p); }

/* 64 output pages; a frame is complete when every renderer has released it,
 * then its CRC is recorded so tests can compare runs. */
#define NPAGES 64
#define PG_W 640
#define PG_H 480
uint8_t host_pages[NPAGES][PG_W * PG_H * 2];
atomic_uint host_released[4];
atomic_uint host_slot_done[NPAGES];
unsigned host_num_renderers = 1;
uint32_t host_frame_crc[4096];
atomic_uint host_frames_complete;

static uint32_t crc32_buf(const uint8_t *p, size_t n)
{
	uint32_t c = 0xffffffffu;
	while (n--) {
		c ^= *p++;
		for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xedb88320u & -(c & 1));
	}
	return ~c;
}
bool plat_frame_ready(unsigned seq) { (void)seq; return true; }
uint8_t *plat_frame_acquire(unsigned seq, unsigned *pitch)
{
	*pitch = PG_W * 2;
	return host_pages[seq % NPAGES];
}
void plat_frame_release(unsigned idx, unsigned seq)
{
	atomic_fetch_add(&host_released[idx], 1);
	unsigned slot = seq % NPAGES;
	if (atomic_fetch_add(&host_slot_done[slot], 1) + 1 == host_num_renderers) {
		if (seq < 4096) host_frame_crc[seq] = crc32_buf(host_pages[slot], sizeof host_pages[slot]);
		atomic_store(&host_slot_done[slot], 0);
		atomic_fetch_add(&host_frames_complete, 1);
	}
}
