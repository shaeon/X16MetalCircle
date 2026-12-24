/*
 * platform_circle.cpp - platform.h on Circle: time, FatFs file access, big
 * memory, and the shared frame pages that the renderer cores write into.
 *
 * FatFs is not re-entrant across cores, so every plat_f* call must come from
 * Pi core 0 (the machine core never calls them: see machine.c).
 *
 * License: GPL-3.0-or-later (part of X16MetalCircle)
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
#include "cardguard.h"
#include <fatfs/diskio.h>
size_t plat_reserve_big(size_t bytes);
}
#include "display.h"
#include "settings.h"
#include <circle/device.h>
#include <circle/devicenameservice.h>
#include <string.h>
#include <strings.h>

struct plat_file {
	FIL    fp;
	DWORD *tbl;       /* fast-seek cluster link map (big files) */
	bool   writable;
	cardguard_t *guard;   /* this "file" is the Pi's whole card (see cardguard.h) */
};

/* ---- the Pi's own card as the X16's disk ------------------------------------------- */

static plat_file *g_lent;             /* the X16 has the card: FatFs may only read it */
static int        g_card_error;
static char       g_cart_file[200];
static void     (*g_changed)(uint64_t off, const void *data, size_t n);
static void     (*g_flush)(void);
/* files of the emulator that the X16 must not touch; the ones written with plat_fsave() while
 * it has the card are written over, at their place */
static const char *g_own[] = { "x16/rom.bin", "x16/x16.cfg", "x16/nvram.bin", g_cart_file, NULL };

static CDevice *card(void) { return CDeviceNameService::Get()->GetDevice("emmc1", TRUE); }

static bool read_sector(void *, uint32_t lba, void *buf)
{
	static u8 sector[512] __attribute__((aligned(16)));
	CDevice *d = card();
	if (!d) {
		return false;
	}
	d->Seek((u64) lba * 512);
	if (d->Read(sector, 512) != 512) {
		return false;
	}
	memcpy(buf, sector, 512);
	return true;
}

static size_t raw_read(plat_file *f, uint64_t off, void *buf, size_t n)
{
	CDevice *d = card();
	n &= ~(size_t) 511;
	if (!d) {
		return 0;
	}
	d->Seek(off);
	if (d->Read(buf, n) != (int) n) {
		return 0;
	}
	for (size_t i = 0; i < n; i += 512) {
		if (cardguard_hidden(f->guard, (uint32_t) ((off + i) / 512))) {
			memset((u8 *) buf + i, 0, 512);
		}
	}
	return n;
}

static size_t raw_write(uint64_t off, const void *buf, size_t n)
{
	CDevice *d = card();
	if (!d) {
		return 0;
	}
	d->Seek(off);
	return d->Write(buf, n) == (int) n ? n : 0;
}

extern "C" DRESULT __real_disk_write(BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count);
extern "C" DSTATUS __real_disk_status(BYTE pdrv);
extern "C" DRESULT __wrap_disk_write(BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count)
{
	return g_lent && pdrv == 0 ? RES_WRPRT : __real_disk_write(pdrv, buff, sector, count);
}
extern "C" DSTATUS __wrap_disk_status(BYTE pdrv)
{
	return __real_disk_status(pdrv) | (g_lent && pdrv == 0 ? STA_PROTECT : 0);
}

static FATFS *g_fs;
void PlatSetFileSystem(FATFS *fs) { g_fs = fs; }

extern "C" {

bool plat_card_lent(void) { return g_lent != NULL; }
int  plat_card_error(void) { return g_card_error; }

void plat_card_hooks(void (*changed)(uint64_t, const void *, size_t), void (*flush)(void))
{
	g_changed = changed;
	g_flush = flush;
}

void plat_card_own_file(const char *path)
{
	snprintf(g_cart_file, sizeof g_cart_file, "%s", path && !strncmp(path, "SD:/", 4) ? path + 4 : "?");
}

/* before using FatFs while the X16 may be writing: see the card as it is now */
static bool g_boot_log;
static void boot_line(BYTE mode, const char *text)
{
	FIL f;
	UINT n;
	if (f_open(&f, "SD:/x16/boot.txt", mode) == FR_OK) {
		f_write(&f, text, strlen(text), &n);
		f_close(&f);
	}
}
void plat_boot_log_start(bool fresh)
{
	g_boot_log = true;
	if (fresh) f_unlink("SD:/x16/boot.txt");
}
void plat_boot_log(const char *fmt, ...)
{
	if (!g_boot_log) {
		return;
	}
	char text[240];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(text, sizeof text - 1, fmt, ap);
	va_end(ap);
	strcat(text, "\n");
	boot_line(FA_WRITE | FA_OPEN_APPEND, text);
}
void plat_boot_log_end(void) { g_boot_log = false; }

void plat_card_refresh(void)
{
	if (g_lent && g_fs) {
		if (g_flush) {
			g_flush();
		}
		g_fs->wflag = 0;
		g_fs->winsect = (LBA_t) 0 - 1;
	}
}

bool plat_card_may_write(uint32_t lba) { return !g_lent || cardguard_may_write(g_lent->guard, lba); }
bool plat_card_allows(uint32_t lba, const uint8_t *data, const uint8_t *old)
{
	uint8_t copy[512];
	memcpy(copy, data, sizeof copy);
	return !g_lent || !cardguard_merge(g_lent->guard, lba, copy, old);
}

static plat_file *raw_open(void)
{
	static const u8 none[64] = { 0 };
	FILINFO fi;
	if (f_stat("SD:/x16/nvram.bin", &fi) != FR_OK) {      /* it cannot be created later */
		plat_fsave("SD:/x16/nvram.bin", none, sizeof none);
	}
	plat_file *f = (plat_file *) calloc(1, sizeof *f);
	if (!f) {
		return NULL;
	}
	f->guard = cardguard_create(read_sector, NULL, g_own, &g_card_error);
	if (!f->guard) {
		free(f);
		return NULL;
	}
	f->writable = true;
	g_lent = f;
	return f;
}

static void raw_close(plat_file *f)
{
	cardguard_free(f->guard);
	free(f);
	g_lent = NULL;
	if (g_fs) {                                           /* free space, folders: all may be different */
		f_mount(g_fs, "SD:", 1);
	}
}

/* write over one of our own files, without touching the directory or the FAT */
static bool save_in_place(const char *path, const void *data, size_t n)
{
	static u8 sector[512] __attribute__((aligned(16)));
	for (unsigned i = 0; g_own[i]; i++) {
		if (strncmp(path, "SD:/", 4) || strcasecmp(path + 4, g_own[i])) {
			continue;
		}
		if (cardguard_size(g_lent->guard, i) != n) {
			return false;
		}
		for (size_t o = 0; o < n; o += 512) {
			uint32_t lba = cardguard_sector(g_lent->guard, i, (uint32_t) (o / 512));
			memset(sector, 0, sizeof sector);
			memcpy(sector, (const u8 *) data + o, n - o < 512 ? n - o : 512);
			if (!lba || raw_write((u64) lba * 512, sector, 512) != 512) {
				return false;
			}
			if (g_changed) {
				g_changed((u64) lba * 512, sector, 512);
			}
		}
		return true;
	}
	return false;
}

} /* extern "C" */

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
	if (!strcmp(path, DISK_CARD)) {
		return raw_open();
	}
	plat_card_refresh();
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

uint64_t plat_fsize(plat_file *f) { return f->guard ? cardguard_card_bytes(f->guard) : f_size(&f->fp); }

size_t plat_fread_at(plat_file *f, uint64_t off, void *buf, size_t n)
{
	if (f->guard) {
		return raw_read(f, off, buf, n);
	}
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
	if (f->guard) {
		return raw_write(off, buf, n);
	}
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
	if (f->guard) {
		raw_close(f);
		return;
	}
	f_close(&f->fp);
	free(f->tbl);
	free(f);
}

bool plat_fsave(const char *path, const void *data, size_t n)
{
	if (g_lent) {
		return save_in_place(path, data, n);
	}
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
bool plat_frame_ready(unsigned seq) { return CX16Display::Get()->PageReady(seq); }

uint8_t *plat_frame_acquire(unsigned seq, unsigned *pitch)
{
	return CX16Display::Get()->AcquirePage(seq, pitch);
}
void plat_frame_release(unsigned renderer, unsigned seq)
{
	CX16Display::Get()->ReleasePage(renderer, seq);
}

} /* extern "C" */
