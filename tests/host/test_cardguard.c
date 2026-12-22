/* test_cardguard.c - the protection of the Pi's card, against a FAT32 image made by mkfs.fat / mtools */
#include "cardguard.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
static FILE *f;
static bool rd(void *c, uint32_t lba, void *b) { (void)c; fseek(f, (long)lba * 512, SEEK_SET); return fread(b, 1, 512, f) == 512; }
/* usage: test_cardguard image: the X16 "attacks" it (every protected thing is overwritten and
 * every FAT and directory sector is wiped); what is left is written back for fsck and mtools */
int main(int argc, char **argv)
{
	static const char *const extra[] = { "x16/rom.bin", "x16/x16.cfg", "x16/no.such", "x16/Carpeta con nombre largo/juego.nvram", NULL };
	int err, bad = 0;
	f = fopen(argv[argc - 1], "r+b");
	cardguard_t *g = cardguard_create(rd, NULL, extra, &err);
	if (!g) { printf("FAIL: error %d\n", err); return 1; }
	uint8_t v[512];
	rd(NULL, 2048, v);
	uint32_t fat = 2048 + (v[14] | v[15] << 8), data = fat + 2u * (v[36] | v[37] << 8 | v[38] << 16);
	uint32_t end = (uint32_t)(cardguard_card_bytes(g) / 512), refused = 0, merged = 0, hidden = 0;
	for (uint32_t l = 0; l < end; l++) {
		uint8_t old[512], now[512];
		hidden += cardguard_hidden(g, l);
		if (!cardguard_may_write(g, l)) { refused++; continue; }
		rd(NULL, l, old);
		int with = l >= fat && l < data ? 0xFF : 0xE5;     /* chains cut everywhere, entries deleted */
		memset(now, with, 512);
		cardguard_merge(g, l, now, old);
		uint8_t zero[512]; memset(zero, with, 512);
		merged += memcmp(now, zero, 512) != 0;
		fseek(f, (long)l * 512, SEEK_SET);
		fwrite(now, 1, 512, f);
	}
	uint8_t b[512];
	if (cardguard_size(g, 1) != 4096 || !cardguard_sector(g, 1, 7) || cardguard_sector(g, 2, 0) || !cardguard_sector(g, 3, 0)) bad = 1;
	rd(NULL, cardguard_sector(g, 1, 7), b);
	if (b[0] != 'c') bad = 1;
	printf("%u sectors: %u refused, %u with protected words, %u hidden; in-place data %s\n", end, refused, merged, hidden, bad ? "WRONG" : "ok");
	cardguard_free(g);
	fclose(f);
	return bad;
}
