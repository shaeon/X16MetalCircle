/*
 * imgcache.c - see imgcache.h
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#include "imgcache.h"
#include <stdlib.h>
#include <string.h>

#define NONE32      0xffffffffu
#define SECTORS_PER_CHUNK (IMGC_CHUNK_SIZE / 512)   /* 128 */

enum { CH_ABSENT = 0, CH_PRESENT = 1 };

struct imgcache {
	plat_file *f;
	uint64_t   size;
	uint32_t   nchunks;
	uint32_t   nslots;
	bool       resident_all;
	uint8_t   *mem;                 /* nslots * CHUNK                       */

	/* per chunk */
	volatile uint8_t  *state;       /* CH_ABSENT / CH_PRESENT                */
	uint32_t          *slot;        /* chunk -> slot (or NONE32)             */
	volatile uint8_t  *has_dirty;   /* chunk has any dirty bit               */
	/* per slot */
	uint32_t          *dirty;       /* 4 x u32: bitmap of its dirty sectors  */
	uint32_t          *slot_chunk;  /* slot -> chunk (or NONE32)             */
	uint8_t           *slot_ref;    /* clock reference bit                   */
	uint32_t           clock_hand;
	uint32_t           free_slots_used;

	/* machine <-> service handshake */
	volatile uint32_t req_chunk;    /* chunk the machine is waiting for      */
	volatile uint32_t busy_chunk;   /* chunk the machine is copying from     */
	volatile uint32_t last_chunk;   /* last chunk touched (prefetch origin)  */
	uint32_t           prefetch_next;
	uint32_t           loaded_count;
	volatile bool      prefetch_on;
	bool               inline_service;
	volatile uint32_t  dirty_chunks;
	volatile uint32_t  last_write_ms, first_write_ms;
};

static inline void relax(void) { plat_relax(); }

imgcache_t *imgcache_create(plat_file *f, size_t budget_bytes)
{
	imgcache_t *c = calloc(1, sizeof(*c));
	if (!c) {
		return NULL;
	}
	c->f = f;
	c->size = plat_fsize(f);
	c->nchunks = (uint32_t)((c->size + IMGC_CHUNK_SIZE - 1) >> IMGC_CHUNK_SHIFT);
	if (c->nchunks == 0) {
		c->nchunks = 1;
	}
	size_t max_slots = budget_bytes >> IMGC_CHUNK_SHIFT;
	if (max_slots < 4) {
		max_slots = 4;
	}
	c->nslots = c->nchunks < max_slots ? c->nchunks : (uint32_t)max_slots;
	c->resident_all = (c->nslots == c->nchunks);

	c->mem = plat_alloc_big((size_t)c->nslots << IMGC_CHUNK_SHIFT);
	while (!c->mem && c->nslots > 4) {     /* shrink until it fits */
		c->nslots -= c->nslots / 8 + 1;
		c->resident_all = false;
		c->mem = plat_alloc_big((size_t)c->nslots << IMGC_CHUNK_SHIFT);
	}
	c->state     = calloc(c->nchunks, 1);
	c->slot      = malloc(sizeof(uint32_t) * c->nchunks);
	c->dirty     = calloc(c->nslots, 4 * sizeof(uint32_t));
	c->has_dirty = calloc(c->nchunks, 1);
	c->slot_chunk = malloc(sizeof(uint32_t) * c->nslots);
	c->slot_ref   = calloc(c->nslots, 1);
	if (!c->mem || !c->state || !c->slot || !c->dirty || !c->has_dirty || !c->slot_chunk || !c->slot_ref) {
		free((void *)c->state); free(c->slot); free(c->dirty); free((void *)c->has_dirty);
		free(c->slot_chunk); free(c->slot_ref);
		if (c->mem) {
			plat_free_big(c->mem);
		}
		free(c);
		return NULL;
	}
	for (uint32_t i = 0; i < c->nchunks; i++) {
		c->slot[i] = c->resident_all ? i : NONE32;
	}
	for (uint32_t i = 0; i < c->nslots; i++) {
		c->slot_chunk[i] = c->resident_all ? i : NONE32;
	}
	c->req_chunk = NONE32;
	c->busy_chunk = NONE32;
	c->prefetch_on = true;
	return c;
}

void imgcache_destroy(imgcache_t *c)
{
	if (!c) {
		return;
	}
	imgcache_flush(c);
	free((void *)c->state); free(c->slot); free(c->dirty); free((void *)c->has_dirty);
	free(c->slot_chunk); free(c->slot_ref);
	plat_free_big(c->mem);
	free(c);
}

uint64_t imgcache_size(const imgcache_t *c) { return c->size; }
bool imgcache_fully_resident(const imgcache_t *c) { return c->resident_all && c->loaded_count == c->nchunks; }
unsigned imgcache_loaded_percent(const imgcache_t *c)
{
	if (!c->resident_all) {
		return 100;
	}
	return (unsigned)(((uint64_t)c->loaded_count * 100) / c->nchunks);
}
void imgcache_set_inline_service(imgcache_t *c, bool on) { c->inline_service = on; }
void imgcache_set_prefetch(imgcache_t *c, bool on) { c->prefetch_on = on; }

/* ------------------------------------------------------------------ */
/* service thread                                                      */
/* ------------------------------------------------------------------ */

static uint32_t pick_slot(imgcache_t *c)
{
	if (c->resident_all) {
		return NONE32;                     /* fixed mapping */
	}
	if (c->free_slots_used < c->nslots) {
		return c->free_slots_used++;
	}
	/* clock replacement; never evict the chunk the machine is reading,
	 * and dirty chunks are written back first */
	for (uint32_t tries = 0; tries < c->nslots * 3; tries++) {
		uint32_t s = c->clock_hand;
		c->clock_hand = (c->clock_hand + 1) % c->nslots;
		uint32_t ch = c->slot_chunk[s];
		if (ch == c->busy_chunk || ch == c->req_chunk) {
			continue;
		}
		if (c->slot_ref[s]) {
			c->slot_ref[s] = 0;
			continue;
		}
		return s;
	}
	return c->clock_hand;
}

static void write_back_chunk(imgcache_t *c, uint32_t ch)
{
	if (!c->has_dirty[ch]) {
		return;
	}
	uint32_t *bits = &c->dirty[(size_t)c->slot[ch] * 4];
	uint8_t *base = c->mem + ((size_t)c->slot[ch] << IMGC_CHUNK_SHIFT);
	uint64_t chunk_off = (uint64_t)ch << IMGC_CHUNK_SHIFT;
	/* clear flag first: a concurrent machine write re-sets it, and its bits
	 * are re-sampled on the next pass */
	c->has_dirty[ch] = 0;
	uint32_t snap[4];
	for (int i = 0; i < 4; i++) {
		snap[i] = __atomic_exchange_n(&bits[i], 0, __ATOMIC_ACQ_REL);
	}
	unsigned s = 0;
	while (s < SECTORS_PER_CHUNK) {
		if (!(snap[s >> 5] & (1u << (s & 31)))) {
			s++;
			continue;
		}
		unsigned e = s;
		while (e < SECTORS_PER_CHUNK && (snap[e >> 5] & (1u << (e & 31)))) {
			e++;
		}
		uint64_t off = chunk_off + ((uint64_t)s << 9);
		size_t len = (size_t)(e - s) << 9;
		if (off + len > c->size) {
			len = (size_t)(c->size - off);
		}
		plat_fwrite_at(c->f, off, base + ((size_t)s << 9), len);
		s = e;
	}
	if (c->dirty_chunks) {
		__atomic_fetch_sub(&c->dirty_chunks, 1, __ATOMIC_RELAXED);
	}
}

static void load_chunk(imgcache_t *c, uint32_t ch)
{
	if (c->state[ch] == CH_PRESENT) {
		return;
	}
	uint32_t s;
	if (c->resident_all) {
		s = ch;
	} else {
		s = pick_slot(c);
		uint32_t old = c->slot_chunk[s];
		if (old != NONE32 && c->state[old] == CH_PRESENT) {
			write_back_chunk(c, old);
			__atomic_store_n(&c->state[old], CH_ABSENT, __ATOMIC_SEQ_CST);
			if (c->busy_chunk == old) {            /* raced with a reader: retry later */
				__atomic_store_n(&c->state[old], CH_PRESENT, __ATOMIC_SEQ_CST);
				return;
			}
			c->slot[old] = NONE32;
			c->loaded_count--;
		}
		c->slot_chunk[s] = ch;
		c->slot[ch] = s;
	}
	uint64_t off = (uint64_t)ch << IMGC_CHUNK_SHIFT;
	size_t len = IMGC_CHUNK_SIZE;
	if (off + len > c->size) {
		len = (size_t)(c->size - off);
	}
	uint8_t *dst = c->mem + ((size_t)s << IMGC_CHUNK_SHIFT);
	size_t got = plat_fread_at(c->f, off, dst, len);
	if (got < IMGC_CHUNK_SIZE) {
		memset(dst + got, 0, IMGC_CHUNK_SIZE - got);
	}
	c->loaded_count++;
	__atomic_store_n(&c->state[ch], CH_PRESENT, __ATOMIC_RELEASE);
}

bool imgcache_service(imgcache_t *c)
{
	bool did = false;

	/* 1. demand miss: highest priority */
	uint32_t want = __atomic_load_n(&c->req_chunk, __ATOMIC_ACQUIRE);
	if (want != NONE32) {
		load_chunk(c, want);
		c->prefetch_next = want + 1;
		__atomic_store_n(&c->req_chunk, NONE32, __ATOMIC_RELEASE);
		did = true;
	}

	/* 2. what was written goes to the card once the machine stops writing for a moment (or
	 * after a second of writing without a break), before anything that can wait */
	if (!did && c->dirty_chunks) {
		uint32_t now = (uint32_t)(plat_micros() / 1000);
		if (now - c->last_write_ms < 200 && now - c->first_write_ms < 1000) {
			return false;
		}
		for (uint32_t s = 0; s < c->nslots; s++) {
			uint32_t ch = c->slot_chunk[s];
			if (ch != NONE32 && c->has_dirty[ch] && c->state[ch] == CH_PRESENT) {
				write_back_chunk(c, ch);
				did = true;
				break;
			}
		}
	}

	/* 3. keep loading ahead of the last access (whole image if it fits) */
	if (!did && c->prefetch_on) {
		uint32_t limit = c->resident_all ? c->nchunks : c->nslots / 2;
		if (c->resident_all ? (c->loaded_count < c->nchunks) : false) {
			uint32_t n = c->prefetch_next % c->nchunks;
			for (uint32_t i = 0; i < c->nchunks; i++) {
				uint32_t ch = (n + i) % c->nchunks;
				if (c->state[ch] != CH_PRESENT) {
					load_chunk(c, ch);
					c->prefetch_next = ch + 1;
					did = true;
					break;
				}
			}
		} else if (!c->resident_all) {
			/* read-ahead window of a few chunks after the last access */
			uint32_t last = c->last_chunk;
			for (uint32_t i = 1; i <= 4 && i < limit; i++) {
				uint32_t ch = last + i;
				if (ch < c->nchunks && c->state[ch] != CH_PRESENT) {
					load_chunk(c, ch);
					did = true;
					break;
				}
			}
		}
	}

	return did;
}

void imgcache_flush(imgcache_t *c)
{
	for (uint32_t s = 0; s < c->nslots; s++) {
		uint32_t ch = c->slot_chunk[s];
		if (ch != NONE32 && c->has_dirty[ch] && c->state[ch] == CH_PRESENT) {
			write_back_chunk(c, ch);
		}
	}
}

void imgcache_changed(imgcache_t *c, uint64_t off, const void *buf, size_t n)
{
	uint32_t ch = (uint32_t)(off >> IMGC_CHUNK_SHIFT);
	if (ch < c->nchunks && c->state[ch] == CH_PRESENT) {
		memcpy(c->mem + ((size_t)c->slot[ch] << IMGC_CHUNK_SHIFT) + (off & (IMGC_CHUNK_SIZE - 1)), buf, n);
	}
}

/* ------------------------------------------------------------------ */
/* machine side                                                        */
/* ------------------------------------------------------------------ */

/* make chunk 'ch' present and mark it busy; returns pointer to its data */
static uint8_t *acquire_chunk(imgcache_t *c, uint32_t ch)
{
	for (;;) {
		if (__atomic_load_n(&c->state[ch], __ATOMIC_ACQUIRE) == CH_PRESENT) {
			__atomic_store_n(&c->busy_chunk, ch, __ATOMIC_SEQ_CST);
			if (__atomic_load_n(&c->state[ch], __ATOMIC_SEQ_CST) == CH_PRESENT) {
				c->slot_ref[c->slot[ch]] = 1;
				return c->mem + ((size_t)c->slot[ch] << IMGC_CHUNK_SHIFT);
			}
			__atomic_store_n(&c->busy_chunk, NONE32, __ATOMIC_RELEASE);
		}
		/* miss */
		__atomic_store_n(&c->req_chunk, ch, __ATOMIC_RELEASE);
		while (__atomic_load_n(&c->req_chunk, __ATOMIC_ACQUIRE) != NONE32) {
			if (c->inline_service) {
				imgcache_service(c);
			} else {
				relax();
			}
		}
	}
}

static inline void release_chunk(imgcache_t *c)
{
	__atomic_store_n(&c->busy_chunk, NONE32, __ATOMIC_RELEASE);
}

size_t imgcache_read(imgcache_t *c, uint64_t off, void *buf, size_t n)
{
	if (off >= c->size) {
		return 0;
	}
	if (off + n > c->size) {
		n = (size_t)(c->size - off);
	}
	size_t done = 0;
	while (done < n) {
		uint32_t ch = (uint32_t)((off + done) >> IMGC_CHUNK_SHIFT);
		size_t in = (size_t)((off + done) & (IMGC_CHUNK_SIZE - 1));
		size_t take = IMGC_CHUNK_SIZE - in;
		if (take > n - done) {
			take = n - done;
		}
		uint8_t *p = acquire_chunk(c, ch);
		memcpy((uint8_t *)buf + done, p + in, take);
		release_chunk(c);
		c->last_chunk = ch;
		done += take;
	}
	return done;
}

size_t imgcache_write(imgcache_t *c, uint64_t off, const void *buf, size_t n)
{
	if (off >= c->size) {
		return 0;                          /* image size is fixed */
	}
	if (off + n > c->size) {
		n = (size_t)(c->size - off);
	}
	size_t done = 0;
	while (done < n) {
		uint32_t ch = (uint32_t)((off + done) >> IMGC_CHUNK_SHIFT);
		size_t in = (size_t)((off + done) & (IMGC_CHUNK_SIZE - 1));
		size_t take = IMGC_CHUNK_SIZE - in;
		if (take > n - done) {
			take = n - done;
		}
		uint8_t *p = acquire_chunk(c, ch);
		memcpy(p + in, (const uint8_t *)buf + done, take);
		/* mark touched sectors dirty */
		uint32_t s0 = (uint32_t)(in >> 9), s1 = (uint32_t)((in + take - 1) >> 9);
		uint32_t *bits = &c->dirty[(size_t)c->slot[ch] * 4];
		for (uint32_t s = s0; s <= s1; s++) {
			__atomic_fetch_or(&bits[s >> 5], 1u << (s & 31), __ATOMIC_ACQ_REL);
		}
		c->last_write_ms = (uint32_t)(plat_micros() / 1000);
		if (!c->dirty_chunks) {
			c->first_write_ms = c->last_write_ms;
		}
		if (!c->has_dirty[ch]) {
			c->has_dirty[ch] = 1;
			__atomic_fetch_add(&c->dirty_chunks, 1, __ATOMIC_RELAXED);
		}
		release_chunk(c);
		c->last_chunk = ch;
		done += take;
	}
	return done;
}
