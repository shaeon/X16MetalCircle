/*
 * fileio.c - replacement for upstream files.c + the SDL RWops/time shims
 *
 *   IMAGE file : the emulated SD card image, served by imgcache (RAM cache,
 *                background read-ahead, write-back).
 *   MEM file   : any other file (PRG, ROM, cart, nvram) is read completely
 *                into RAM on open (they are small) and written back on close.
 *                That makes PRG loading effectively instantaneous and lets the
 *                IEEE LOAD path run without touching the SD card at all.
 *
 * License: GPL-3.0-or-later (part of x16metal)
 */
#include <stdlib.h>
#include <string.h>
#include "SDL.h"
#include "files.h"
#include "fileio.h"
#include "platform.h"

#define MEMFILE_MAX (64u << 20)

struct x16file {
	enum { K_IMAGE, K_MEM } kind;
	imgcache_t *ic;
	uint8_t *data;
	size_t   size, cap;
	uint64_t pos;
	bool     writable, dirty;
	char    *path;
};

static char       *g_image_path;
static imgcache_t *g_image_cache;

void fileio_register_image(const char *path, imgcache_t *cache)
{
	free(g_image_path);
	g_image_path = path ? strdup(path) : NULL;
	g_image_cache = cache;
}
void fileio_unregister_image(void) { fileio_register_image(NULL, NULL); }

/* One pre-read file handed over by the UI core, so the machine core never
 * has to touch the SD card for it (FatFs is not re-entrant across cores). */
static char    *g_stage_path;
static uint8_t *g_stage_data;
static size_t   g_stage_size;

void fileio_stage_mem(const char *path, uint8_t *data, size_t size)
{
	free(g_stage_path);
	free(g_stage_data);
	g_stage_path = path ? strdup(path) : NULL;
	g_stage_data = data;
	g_stage_size = size;
}

bool file_is_compressed_type(char const *path) { (void)path; return false; }

const char *file_find_extension(const char *path, const char *mark)
{
	if (!path) {
		return NULL;
	}
	if (!mark) {
		mark = path + strlen(path);
	}
	while (mark > path) {
		if (*mark == '.') {
			return mark;
		}
		--mark;
	}
	return NULL;
}

void files_shutdown(void) {}

struct x16file *x16open(const char *path, const char *attribs)
{
	if (!path) {
		return NULL;
	}
	struct x16file *f = calloc(1, sizeof(*f));
	if (!f) {
		return NULL;
	}
	bool wants_write = strchr(attribs, 'w') || strchr(attribs, '+') || strchr(attribs, 'a');
	bool truncate = strchr(attribs, 'w') != NULL;

	if (g_image_path && g_image_cache && strcmp(path, g_image_path) == 0) {
		f->kind = K_IMAGE;
		f->ic = g_image_cache;
		f->writable = wants_write;
		return f;
	}

	f->kind = K_MEM;
	f->path = strdup(path);
	f->writable = wants_write;
	if (g_stage_path && g_stage_data && !wants_write && strcmp(path, g_stage_path) == 0) {
		f->data = g_stage_data;
		f->size = g_stage_size;
		f->cap = g_stage_size;
		g_stage_data = NULL;          /* ownership moves to the file */
		return f;
	}
	if (!truncate) {
		plat_file *pf = plat_fopen(path, false);
		if (!pf) {
			if (!wants_write || strchr(attribs, 'r')) {
				free(f->path);
				free(f);
				return NULL;
			}
		} else {
			uint64_t sz = plat_fsize(pf);
			if (sz > MEMFILE_MAX) {
				plat_fclose(pf);
				free(f->path);
				free(f);
				return NULL;
			}
			f->cap = (size_t)sz + 1;
			f->data = malloc(f->cap);
			if (!f->data) {
				plat_fclose(pf);
				free(f->path);
				free(f);
				return NULL;
			}
			f->size = plat_fread_at(pf, 0, f->data, (size_t)sz);
			plat_fclose(pf);
		}
	} else {
		f->dirty = true;               /* "wb" creates/truncates */
	}
	if (strchr(attribs, 'a')) {
		f->pos = f->size;
	}
	return f;
}

void x16close(struct x16file *f)
{
	if (!f) {
		return;
	}
	if (f->kind == K_MEM) {
		if (f->writable && f->dirty) {
			plat_file *pf = plat_fopen(f->path, true);
			if (pf) {
				plat_fwrite_at(pf, 0, f->data, f->size);
				plat_fclose(pf);
			}
		}
		free(f->data);
		free(f->path);
	}
	free(f);
}

int64_t x16size(struct x16file *f)
{
	return f->kind == K_IMAGE ? (int64_t)imgcache_size(f->ic) : (int64_t)f->size;
}

int x16seek(struct x16file *f, int64_t pos, int origin)
{
	int64_t base = 0;
	if (origin == XSEEK_CUR) {
		base = (int64_t)f->pos;
	} else if (origin == XSEEK_END) {
		base = x16size(f);
	}
	if (base + pos < 0) {
		return -1;
	}
	f->pos = (uint64_t)(base + pos);
	return 0;
}

int64_t x16tell(struct x16file *f) { return (int64_t)f->pos; }

uint64_t x16read(struct x16file *f, uint8_t *data, uint64_t data_size, uint64_t data_count)
{
	if (!f || data_size == 0) {
		return 0;
	}
	uint64_t want = data_size * data_count, got;
	if (f->kind == K_IMAGE) {
		got = imgcache_read(f->ic, f->pos, data, (size_t)want);
	} else if (f->pos >= f->size) {
		got = 0;
	} else {
		got = want;
		if (f->pos + got > f->size) {
			got = f->size - f->pos;
		}
		memcpy(data, f->data + f->pos, (size_t)got);
	}
	f->pos += got;
	return got / data_size;
}

uint64_t x16write(struct x16file *f, const uint8_t *data, uint64_t data_size, uint64_t data_count)
{
	if (!f || !f->writable || data_size == 0) {
		return 0;
	}
	uint64_t len = data_size * data_count;
	if (f->kind == K_IMAGE) {
		uint64_t w = imgcache_write(f->ic, f->pos, data, (size_t)len);
		f->pos += w;
		return w / data_size;
	}
	if (f->pos + len > MEMFILE_MAX) {
		return 0;
	}
	if (f->pos + len > f->cap) {
		size_t ncap = (size_t)(f->pos + len) * 2 + 4096;
		uint8_t *nd = realloc(f->data, ncap);
		if (!nd) {
			return 0;
		}
		f->data = nd;
		f->cap = ncap;
	}
	if (f->pos > f->size) {
		memset(f->data + f->size, 0, (size_t)(f->pos - f->size));
	}
	memcpy(f->data + f->pos, data, (size_t)len);
	f->pos += len;
	if (f->pos > f->size) {
		f->size = (size_t)f->pos;
	}
	f->dirty = true;
	return data_count;
}

int x16write8(struct x16file *f, uint8_t val) { return (int)x16write(f, &val, 1, 1); }
uint8_t x16read8(struct x16file *f) { uint8_t v = 0; x16read(f, &v, 1, 1); return v; }

/* ---------------- SDL shims on top of the above ---------------- */

SDL_RWops *SDL_RWFromFile(const char *file, const char *mode)
{
	struct x16file *f = x16open(file, mode);
	if (!f) {
		return NULL;
	}
	SDL_RWops *r = malloc(sizeof(*r));
	if (!r) {
		x16close(f);
		return NULL;
	}
	r->f = f;
	return r;
}
size_t SDL_RWread(SDL_RWops *c, void *p, size_t size, size_t n) { return (size_t)x16read(c->f, p, size, n); }
size_t SDL_RWwrite(SDL_RWops *c, const void *p, size_t size, size_t n) { return (size_t)x16write(c->f, p, size, n); }
Sint64 SDL_RWseek(SDL_RWops *c, Sint64 off, int whence)
{
	int o = whence == RW_SEEK_SET ? XSEEK_SET : whence == RW_SEEK_END ? XSEEK_END : XSEEK_CUR;
	if (x16seek(c->f, off, o) != 0) {
		return -1;
	}
	return x16tell(c->f);
}
Sint64 SDL_RWtell(SDL_RWops *c) { return x16tell(c->f); }
Sint64 SDL_RWsize(SDL_RWops *c) { return x16size(c->f); }
int SDL_RWclose(SDL_RWops *c) { x16close(c->f); free(c); return 0; }
size_t SDL_WriteU8(SDL_RWops *c, Uint8 v) { return (size_t)x16write(c->f, &v, 1, 1); }

Uint32 SDL_GetTicks(void) { return (Uint32)(plat_micros() / 1000); }
Uint64 SDL_GetPerformanceCounter(void) { return plat_micros(); }
Uint64 SDL_GetPerformanceFrequency(void) { return 1000000; }

static volatile char audio_lock_flag;
void SDL_LockAudioDevice(SDL_AudioDeviceID dev)
{
	(void)dev;
	while (__atomic_test_and_set(&audio_lock_flag, __ATOMIC_ACQUIRE)) {
		plat_relax();
	}
}
void SDL_UnlockAudioDevice(SDL_AudioDeviceID dev)
{
	(void)dev;
	__atomic_clear(&audio_lock_flag, __ATOMIC_RELEASE);
}
