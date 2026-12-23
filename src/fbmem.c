/*
 * fbmem.c - see fbmem.h
 *
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#include "fbmem.h"
#include <stdint.h>

/* the tables of Circle (translationtable64.cpp): 64 KB pages, a level 2 with 512 MB entries */
#define PAGE   0x10000ul
#define ADDR   0x0000FFFFFFFF0000ul
#define ATTR   3ul                        /* the first index of MAIR_EL1 that Circle leaves free; it uses 0-2 */
#define MAIR   0x44ul                     /* normal memory, non-cacheable (inner and outer) */

void fbmem_core(void)
{
	uint64_t m;
	__asm__ volatile("mrs %0, mair_el1" : "=r"(m));
	m = (m & ~(0xFFul << (ATTR * 8))) | MAIR << (ATTR * 8);
	__asm__ volatile("msr mair_el1, %0\n\tisb\n\ttlbi vmalle1\n\tdsb nsh\n\tisb" : : "r"(m) : "memory");
}

static volatile uint64_t *entry(uintptr_t at)
{
	uint64_t tcr, ttbr;
	__asm__ volatile("mrs %0, tcr_el1\n\tmrs %1, ttbr0_el1" : "=r"(tcr), "=r"(ttbr));
	if (((tcr >> 14) & 3) != 1) {             /* not with 64 KB pages */
		return 0;
	}
	const uint64_t l2 = ((volatile uint64_t *)(uintptr_t)(ttbr & ADDR))[at >> 29];
	if ((l2 & 3) != 3) {
		return 0;
	}
	return (volatile uint64_t *)(uintptr_t)(l2 & ADDR) + ((at >> 16) & 8191);
}

bool fbmem_combine(void *base, size_t bytes)
{
	const uintptr_t from = ((uintptr_t)base + PAGE - 1) & ~(PAGE - 1), to = ((uintptr_t)base + bytes) & ~(PAGE - 1);
	if (from >= to) {
		return false;
	}
	for (uintptr_t at = from; at < to; at += PAGE) {     /* all of them have to be what is expected: device memory */
		const volatile uint64_t *e = entry(at);
		if (!e || (*e & 3) != 3 || (*e & ADDR) != at || ((*e >> 2) & 7) != 1) {
			return false;
		}
	}
	fbmem_core();
	for (uintptr_t at = from; at < to; at += PAGE) {
		volatile uint64_t *e = entry(at);
		const uint64_t was = *e;
		*e = 0;                           /* a page is not changed in one go: out first */
		__asm__ volatile("dsb ishst\n\ttlbi vaae1is, %0\n\tdsb ish\n\tisb" : : "r"(at >> 12) : "memory");
		*e = (was & ~(7ul << 2)) | ATTR << 2;
		__asm__ volatile("dsb ishst\n\tisb" : : : "memory");
	}
	return true;
}
