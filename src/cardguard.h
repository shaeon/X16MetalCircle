/*
 * cardguard.h - which sectors of the Pi's own SD card the X16 may write
 *
 * When the X16 gets the Pi's card as its disk (menu: Disk -> the Pi's card) it sees all of
 * it, from sector 0, and may use it like its own. These it cannot change:
 *   - the partition table and the boot sectors;
 *   - what the Pi needs to start (kernel*.img, config.txt, start*.elf, *.dtb, firmware/...)
 *     and the emulator's own files (x16/rom.bin, x16.cfg...): their data, their entries in
 *     the directory and in the FAT.
 * A whole protected sector refuses the write (the X16 gets an error). Directory and FAT
 * sectors are shared with other files: a write is refused if it changes one of the protected
 * 32-bit words in them. wpa_supplicant.conf (WiFi passwords) reads as zeros.
 *
 * Plain C on a "read sector" function: tested on the PC (tests/host/test_cardguard.c).
 *
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#ifndef X16METAL_CARDGUARD_H
#define X16METAL_CARDGUARD_H
#include <stdint.h>
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct cardguard cardguard_t;
typedef bool (*cg_read_fn)(void *ctx, uint32_t lba, void *sector);

enum { CG_OK = 0, CG_NO_FAT32, CG_READ_ERROR, CG_NO_MEMORY };

/* extra: paths from the root ("x16/rom.bin"), NULL terminated, to protect as well; those that
 * do not exist are ignored. */
cardguard_t *cardguard_create(cg_read_fn read, void *ctx, const char *const *extra, int *error);
void         cardguard_free(cardguard_t *g);

uint64_t cardguard_card_bytes(const cardguard_t *g);            /* up to the end of the last partition */
bool     cardguard_may_write(const cardguard_t *g, uint32_t lba);
bool     cardguard_hidden(const cardguard_t *g, uint32_t lba);  /* reads as zeros */
/* put the protected words of 'old' back into 'data' (both 512 bytes); true if any was different */
bool     cardguard_merge(const cardguard_t *g, uint32_t lba, uint8_t *data, const uint8_t *old);
/* where a protected file is: sector number n of extra[i]; 0 = past its end or no such file */
uint32_t cardguard_sector(const cardguard_t *g, unsigned i, uint32_t n);
uint32_t cardguard_size(const cardguard_t *g, unsigned i);      /* bytes */

#ifdef __cplusplus
}
#endif
#endif
