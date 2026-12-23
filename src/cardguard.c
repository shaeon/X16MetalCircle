/*
 * cardguard.c - see cardguard.h
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#include "cardguard.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MAX_EXTRA 8
#define MAX_DEPTH 4

typedef struct { uint32_t lba, n; } range_t;                 /* whole sectors         */
typedef struct { uint32_t lba; uint32_t mask[4]; } words_t;  /* 32-bit words, bit = keep */

struct cardguard {
	cg_read_fn read;
	void      *ctx;
	uint32_t   end;                                      /* of the last partition */
	uint32_t   fat, fat_size, nfats, data, spc, root, clusters;
	range_t   *full, *hide;
	unsigned   nfull, nhide, afull, ahide;
	words_t   *words;
	unsigned   nwords, awords;
	uint32_t   buf_lba;                                  /* FAT sector in buf     */
	uint8_t    buf[512];
	bool       failed, nomem;
	const char *const *extra;
	unsigned   nextra;
	range_t   *file[MAX_EXTRA];                          /* extents of the extras */
	unsigned   nfile[MAX_EXTRA];
	uint32_t   size[MAX_EXTRA];
};

static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint32_t le16(const uint8_t *p) { return p[0] | p[1] << 8; }

static void *grow(cardguard_t *g, void *p, unsigned n, unsigned *cap, size_t each)
{
	if (n < *cap) {
		return p;
	}
	unsigned c = *cap ? *cap * 2 : 64;
	void *q = realloc(p, c * each);
	if (!q) {
		g->nomem = true;
		return p;
	}
	*cap = c;
	return q;
}

static void add_range(cardguard_t *g, range_t **list, unsigned *n, unsigned *cap, uint32_t lba, uint32_t count)
{
	if (*n && (*list)[*n - 1].lba + (*list)[*n - 1].n == lba) {
		(*list)[*n - 1].n += count;
		return;
	}
	*list = grow(g, *list, *n, cap, sizeof(range_t));
	if (!g->nomem) {
		(*list)[*n].lba = lba;
		(*list)[(*n)++].n = count;
	}
}

static void add_words(cardguard_t *g, uint32_t lba, unsigned first, unsigned count)
{
	if (!g->nwords || g->words[g->nwords - 1].lba != lba) {
		g->words = grow(g, g->words, g->nwords, &g->awords, sizeof(words_t));
		if (g->nomem) {
			return;
		}
		memset(&g->words[g->nwords], 0, sizeof(words_t));
		g->words[g->nwords++].lba = lba;
	}
	words_t *w = &g->words[g->nwords - 1];
	for (unsigned i = first; i < first + count; i++) {
		w->mask[i >> 5] |= 1u << (i & 31);
	}
}

static uint32_t cluster_lba(const cardguard_t *g, uint32_t c) { return g->data + (c - 2) * g->spc; }

static uint32_t next_cluster(cardguard_t *g, uint32_t c)     /* 0 = the end */
{
	uint32_t lba = g->fat + c / 128;
	if (g->buf_lba != lba) {
		if (!g->read(g->ctx, lba, g->buf)) {
			g->failed = true;
			return 0;
		}
		g->buf_lba = lba;
	}
	uint32_t n = le32(g->buf + (c % 128) * 4) & 0x0fffffff;
	return n >= 2 && n < g->clusters + 2 ? n : 0;
}

/* what to do with a file or folder */
enum { DATA = 1, HIDE = 2, GROWS = 4 };

static void protect_chain(cardguard_t *g, uint32_t c, int what, int extra)
{
	unsigned cap = 0;
	for (uint32_t steps = 0; c >= 2 && c < g->clusters + 2 && steps <= g->clusters && !g->failed && !g->nomem; steps++) {
		uint32_t next = next_cluster(g, c), lba = cluster_lba(g, c);
		if (what & DATA) {
			add_range(g, &g->full, &g->nfull, &g->afull, lba, g->spc);
		}
		if (what & HIDE) {
			add_range(g, &g->hide, &g->nhide, &g->ahide, lba, g->spc);
		}
		if (extra >= 0) {
			add_range(g, &g->file[extra], &g->nfile[extra], &cap, lba, g->spc);
		}
		if (next || !(what & GROWS)) {               /* a folder may get another cluster at its end */
			for (uint32_t f = 0; f < g->nfats; f++) {
				add_words(g, g->fat + f * g->fat_size + c / 128, c % 128, 1);
			}
		}
		c = next;
	}
}

/* ---- names ---------------------------------------------------------------------- */

static bool starts(const char *s, const char *with) { return strncasecmp(s, with, strlen(with)) == 0; }
static bool ends(const char *s, const char *with)
{
	size_t n = strlen(s), w = strlen(with);
	return n >= w && strcasecmp(s + n - w, with) == 0;
}

static int boot_file(const char *name, bool dir)             /* in the root: 0 = free */
{
	if (dir) {
		return !strcasecmp(name, "overlays") || !strcasecmp(name, "firmware") || !strcasecmp(name, "certs")
		       || !strcasecmp(name, "update") ? DATA : 0;
	}
	if (starts(name, "wpa_supplicant.conf")) {               /* and its .bak */
		return DATA | HIDE;
	}
	return (starts(name, "kernel") && ends(name, ".img")) || !strcasecmp(name, "config.txt")
	       || !strcasecmp(name, "cmdline.txt") || !strcasecmp(name, "bootcode.bin")
	       || (starts(name, "start") && ends(name, ".elf")) || (starts(name, "fixup") && ends(name, ".dat"))
	       || starts(name, "armstub") || ends(name, ".dtb") ? DATA : 0;
}

static unsigned utf8(char *out, uint32_t c)
{
	if (c < 0x80) { out[0] = (char)c; return 1; }
	if (c < 0x800) { out[0] = (char)(0xC0 | c >> 6); out[1] = (char)(0x80 | (c & 63)); return 2; }
	out[0] = (char)(0xE0 | c >> 12); out[1] = (char)(0x80 | ((c >> 6) & 63)); out[2] = (char)(0x80 | (c & 63));
	return 3;
}

/* path: of this folder, "" for the root; all: protect everything in it */
static void scan_dir(cardguard_t *g, uint32_t cluster, const char *path, bool all, int depth)
{
	uint16_t lfn[260];
	unsigned nlfn = 0;
	struct { uint32_t lba; unsigned entry; } slot[21];           /* where the entries of this name are */
	unsigned nslot = 0;
	uint8_t sec[512];

	for (uint32_t steps = 0; cluster && steps <= g->clusters; steps++) {
		for (uint32_t s = 0; s < g->spc; s++) {
			uint32_t lba = cluster_lba(g, cluster) + s;
			if (!g->read(g->ctx, lba, sec)) {
				g->failed = true;
				return;
			}
			for (unsigned e = 0; e < 16; e++) {
				const uint8_t *d = sec + e * 32;
				if (d[0] == 0) {
					return;                          /* no more */
				}
				if (d[0] == 0xE5) {
					nslot = nlfn = 0;
					continue;
				}
				if (d[11] == 0x0F) {                     /* part of a long name */
					if (d[0] & 0x40) {
						nslot = 0;
						memset(lfn, 0, sizeof lfn);
						nlfn = (d[0] & 0x3f) * 13;
					}
					static const uint8_t POS[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
					unsigned k = ((d[0] & 0x3f) - 1u) * 13;
					for (unsigned i = 0; i < 13 && k + i < 259; i++) {
						uint16_t u = (uint16_t)le16(d + POS[i]);
						lfn[k + i] = u == 0xffff ? 0 : u;
					}
					if (nslot < 20) {
						slot[nslot].lba = lba;
						slot[nslot++].entry = e;
					}
					continue;
				}
				char name[800];
				unsigned n = 0;
				if (nlfn) {
					for (unsigned i = 0; i < 259 && lfn[i]; i++) n += utf8(name + n, lfn[i]);
				} else {
					for (int i = 0; i < 8 && d[i] != ' '; i++) name[n++] = (char)d[i];
					if (d[8] != ' ') name[n++] = '.';
					for (int i = 8; i < 11 && d[i] != ' '; i++) name[n++] = (char)d[i];
				}
				name[n] = 0;
				slot[nslot].lba = lba;
				slot[nslot].entry = e;
				unsigned nent = nslot + 1;
				nslot = nlfn = 0;
				if ((d[11] & 0x08) || !strcmp(name, ".") || !strcmp(name, "..")) {
					if (all) {
						add_words(g, lba, e * 8, 8);
					}
					continue;                        /* volume label */
				}
				bool dir = (d[11] & 0x10) != 0;
				uint32_t first = le16(d + 20) << 16 | le16(d + 26);
				char full[1024];
				size_t pl = strlen(path);
				if (pl + n + 2 > sizeof full) {
					continue;
				}
				memcpy(full, path, pl);
				if (pl) full[pl++] = '/';
				memcpy(full + pl, name, n + 1);

				int what = all ? DATA : pl == 0 ? boot_file(name, dir) : 0, extra = -1;
				bool above = false;                      /* a folder on the way to an extra */
				for (unsigned i = 0; i < g->nextra; i++) {
					size_t fl = strlen(full);
					if (!strcasecmp(g->extra[i], full)) {
						extra = (int)i;
						what |= DATA;
						g->size[i] = le32(d + 28);
					} else if (dir && !strncasecmp(g->extra[i], full, fl) && g->extra[i][fl] == '/') {
						above = true;
					}
				}
				if (!what && !above) {
					continue;
				}
				for (unsigned i = 0; i < nent; i++) {
					add_words(g, slot[i].lba, slot[i].entry * 8, 8);
				}
				protect_chain(g, first, what ? what : GROWS, extra);
				if (dir && depth < MAX_DEPTH && first >= 2) {
					scan_dir(g, first, full, what != 0, depth + 1);
				}
				if (g->failed || g->nomem) {
					return;
				}
			}
		}
		cluster = next_cluster(g, cluster);
	}
}

/* ---- building and asking ---------------------------------------------------------- */

static int cmp_range(const void *a, const void *b)
{
	uint32_t x = ((const range_t *)a)->lba, y = ((const range_t *)b)->lba;
	return x < y ? -1 : x > y;
}
static int cmp_words(const void *a, const void *b)
{
	uint32_t x = ((const words_t *)a)->lba, y = ((const words_t *)b)->lba;
	return x < y ? -1 : x > y;
}

cardguard_t *cardguard_create(cg_read_fn read, void *ctx, const char *const *extra, int *error)
{
	cardguard_t *g = calloc(1, sizeof *g);
	uint8_t s[512];
	*error = CG_NO_MEMORY;
	if (!g) {
		return NULL;
	}
	g->read = read;
	g->ctx = ctx;
	g->extra = extra;
	while (extra && extra[g->nextra] && g->nextra < MAX_EXTRA) {
		g->nextra++;
	}
	*error = CG_READ_ERROR;
	if (!read(ctx, 0, s)) {
		goto fail;
	}
	*error = CG_NO_FAT32;
	if (s[510] != 0x55 || s[511] != 0xAA) {
		goto fail;
	}
	uint32_t start = le32(s + 446 + 8);
	uint8_t type = s[446 + 4];
	for (int i = 0; i < 4; i++) {
		const uint8_t *p = s + 446 + i * 16;
		if (p[4] && le32(p + 8) + le32(p + 12) > g->end) {
			g->end = le32(p + 8) + le32(p + 12);
		}
	}
	if ((type != 0x0B && type != 0x0C) || start == 0) {
		goto fail;
	}
	if (!read(ctx, start, s)) {
		*error = CG_READ_ERROR;
		goto fail;
	}
	if (s[510] != 0x55 || s[511] != 0xAA || le16(s + 11) != 512 || le16(s + 22) != 0 || !s[13] || !s[16] || !le32(s + 36)) {
		goto fail;
	}
	uint32_t reserved = le16(s + 14);
	g->spc = s[13];
	g->nfats = s[16];
	g->fat_size = le32(s + 36);
	g->fat = start + reserved;
	g->data = g->fat + g->nfats * g->fat_size;
	g->root = le32(s + 44);
	g->clusters = (le32(s + 32) - (g->data - start)) / g->spc;
	g->buf_lba = 0;                                          /* (never a FAT sector) */

	add_range(g, &g->full, &g->nfull, &g->afull, 0, start + 1);              /* MBR ... boot sector */
	if (reserved > 2) {                                      /* the rest but FSInfo, which the X16 updates */
		add_range(g, &g->full, &g->nfull, &g->afull, start + 2, reserved - 2);
	}
	for (uint32_t f = 0; f < g->nfats; f++) {                /* the two entries that are no clusters */
		add_words(g, g->fat + f * g->fat_size, 0, 2);
	}
	protect_chain(g, g->root, GROWS, -1);
	scan_dir(g, g->root, "", false, 0);
	if (g->failed || g->nomem) {
		*error = g->nomem ? CG_NO_MEMORY : CG_READ_ERROR;
		goto fail;
	}
	qsort(g->full, g->nfull, sizeof(range_t), cmp_range);
	qsort(g->hide, g->nhide, sizeof(range_t), cmp_range);
	qsort(g->words, g->nwords, sizeof(words_t), cmp_words);
	unsigned o = 0;                                          /* one entry for each sector */
	for (unsigned i = 1; i < g->nwords; i++) {
		if (g->words[i].lba == g->words[o].lba) {
			for (int k = 0; k < 4; k++) g->words[o].mask[k] |= g->words[i].mask[k];
		} else {
			g->words[++o] = g->words[i];
		}
	}
	g->nwords = g->nwords ? o + 1 : 0;
	g->extra = NULL;                                         /* the caller's */
	*error = CG_OK;
	return g;
fail:
	cardguard_free(g);
	return NULL;
}

void cardguard_free(cardguard_t *g)
{
	if (g) {
		free(g->full);
		free(g->hide);
		free(g->words);
		for (int i = 0; i < MAX_EXTRA; i++) free(g->file[i]);
		free(g);
	}
}

uint64_t cardguard_card_bytes(const cardguard_t *g) { return (uint64_t)g->end * 512; }

static bool in_ranges(const range_t *r, unsigned n, uint32_t lba)
{
	unsigned lo = 0, hi = n;
	while (lo < hi) {                                        /* the first one that starts after lba */
		unsigned mid = (lo + hi) / 2;
		if (r[mid].lba <= lba) lo = mid + 1; else hi = mid;
	}
	return lo && lba - r[lo - 1].lba < r[lo - 1].n;
}

bool cardguard_may_write(const cardguard_t *g, uint32_t lba) { return lba < g->end && !in_ranges(g->full, g->nfull, lba); }
bool cardguard_hidden(const cardguard_t *g, uint32_t lba) { return in_ranges(g->hide, g->nhide, lba); }

bool cardguard_merge(const cardguard_t *g, uint32_t lba, uint8_t *data, const uint8_t *old)
{
	unsigned lo = 0, hi = g->nwords;
	while (lo < hi) {
		unsigned mid = (lo + hi) / 2;
		if (g->words[mid].lba < lba) lo = mid + 1; else hi = mid;
	}
	if (lo == g->nwords || g->words[lo].lba != lba) {
		return false;
	}
	bool changed = false;
	for (unsigned i = 0; i < 128; i++) {
		if (g->words[lo].mask[i >> 5] & (1u << (i & 31))) {
			changed |= memcmp(data + i * 4, old + i * 4, 4) != 0;
			memcpy(data + i * 4, old + i * 4, 4);
		}
	}
	return changed;
}

uint32_t cardguard_sector(const cardguard_t *g, unsigned i, uint32_t n)
{
	for (unsigned k = 0; i < MAX_EXTRA && k < g->nfile[i]; k++) {
		if (n < g->file[i][k].n) return g->file[i][k].lba + n;
		n -= g->file[i][k].n;
	}
	return 0;
}
uint32_t cardguard_size(const cardguard_t *g, unsigned i) { return i < MAX_EXTRA ? g->size[i] : 0; }
