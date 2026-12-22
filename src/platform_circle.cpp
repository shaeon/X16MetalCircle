/*
 * platform_circle.cpp - platform.h on Circle: time, FatFs file access, big
 * memory, and the shared frame pages that the renderer cores write into.
 *
 * FatFs is not re-entrant across cores, so every plat_f* call must come from
 * Pi core 0 (the machine core never calls them: see machine.c).
 *
 * License: GPL-3.0-or-later (part of x16metal)
 */
#include <circle/timer.h>
#include <circle/logger.h>
#include <circle/util.h>
#include <circle/synchronize.h>
#include <fatfs/ff.h>
#include <stdlib.h>
#include <stdarg.h>
#include <stdio.h>

extern "C" {
#include "platform.h"
size_t plat_reserve_big(size_t bytes);
}
#include "display.h"

struct plat_file {
	FIL    fp;
	DWORD *tbl;       /* fast-seek cluster link map (big files) */
	bool   writable;
};

extern "C" {

uint64_t plat_micros(void) { return CTimer::GetClockTicks64(); }

void plat_relax(void) { asm volatile("yield"); }

void plat_log(const char *fmt, ...)
{
	char buf[256];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof buf, fmt, ap);
	va_end(ap);
	CLogger::Get()->Write("x16", LogNotice, "%s", buf);
}

plat_file *plat_fopen(const char *path, bool writable)
{
	plat_file *f = (plat_file *)calloc(1, sizeof *f);
	if (!f) {
		return NULL;
	}
	if (f_open(&f->fp, path, writable ? (FA_READ | FA_WRITE) : FA_READ) != FR_OK) {
		free(f);
		return NULL;
	}
	f->writable = writable;
	/* Fast seek: needed so that random access into a multi-GB image does not
	 * walk the FAT chain every time. Try growing link-map sizes. */
	if (f_size(&f->fp) > (1u << 20)) {
		for (unsigned n = 256; n <= 65536 && !f->tbl; n *= 4) {
			DWORD *t = (DWORD *)malloc(n * sizeof(DWORD));
			if (!t) {
				break;
			}
			t[0] = n;
			f->fp.cltbl = t;
			FRESULT r = f_lseek(&f->fp, CREATE_LINKMAP);
			if (r == FR_OK) {
				f->tbl = t;
			} else {
				f->fp.cltbl = NULL;
				free(t);
				if (r != FR_NOT_ENOUGH_CORE) {
					break;
				}
			}
		}
	}
	return f;
}

uint64_t plat_fsize(plat_file *f) { return f_size(&f->fp); }

size_t plat_fread_at(plat_file *f, uint64_t off, void *buf, size_t n)
{
	if (f_lseek(&f->fp, (FSIZE_t)off) != FR_OK) {
		return 0;
	}
	UINT got = 0;
	if (f_read(&f->fp, buf, (UINT)n, &got) != FR_OK) {
		return 0;
	}
	return got;
}

size_t plat_fwrite_at(plat_file *f, uint64_t off, const void *buf, size_t n)
{
	if (!f->writable || f_lseek(&f->fp, (FSIZE_t)off) != FR_OK) {
		return 0;
	}
	UINT put = 0;
	if (f_write(&f->fp, buf, (UINT)n, &put) != FR_OK) {
		return 0;
	}
	f_sync(&f->fp);
	return put;
}

void plat_fclose(plat_file *f)
{
	if (!f) {
		return;
	}
	f_close(&f->fp);
	free(f->tbl);
	free(f);
}

bool plat_fsave(const char *path, const void *data, size_t n)
{
	char tmp[300];
	FIL f;
	UINT put = 0;
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	if (f_open(&f, tmp, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK) {
		return false;
	}
	bool ok = f_write(&f, data, (UINT)n, &put) == FR_OK && put == n;
	ok = f_close(&f) == FR_OK && ok;
	if (ok) {
		f_unlink(path);
		ok = f_rename(tmp, path) == FR_OK;
	} else {
		f_unlink(tmp);
	}
	return ok;
}

/* The disk cache lives in ONE arena reserved at boot and reused for every
 * image: Circle's heap does not hand big freed blocks back, so allocating a
 * fresh 256 MB block per image would exhaust RAM after a few swaps. */
static void  *g_arena;
static size_t g_arena_size;
static bool   g_arena_busy;

size_t plat_reserve_big(size_t bytes)
{
	while (bytes >= (8u << 20) && !(g_arena = malloc(bytes))) {
		bytes /= 2;
	}
	g_arena_size = g_arena ? bytes : 0;
	return g_arena_size;
}

void *plat_alloc_big(size_t bytes)
{
	if (g_arena && !g_arena_busy && bytes <= g_arena_size) {
		g_arena_busy = true;
		return g_arena;
	}
	return NULL;
}

void plat_free_big(void *p)
{
	if (p == g_arena) {
		g_arena_busy = false;
	}
}

/* ---- frame pages (see display.cpp) ---- */
uint8_t *plat_frame_acquire(unsigned seq, unsigned *pitch)
{
	return CX16Display::Get()->AcquirePage(seq, pitch);
}
void plat_frame_release(unsigned renderer, unsigned seq)
{
	CX16Display::Get()->ReleasePage(renderer, seq);
}

} /* extern "C" */
