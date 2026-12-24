/*
 * fbmem.h - the memory of the frame buffer as "write combining".
 *
 * Circle maps all the memory of the GPU as device memory: each store is a transfer of its own and
 * the core waits for it. The frame buffer is ordinary RAM that only has to be uncached, so its
 * pages are changed to "normal, non-cacheable": the stores are joined in bursts, and copying a
 * frame costs a core much less.
 *
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#ifndef X16METAL_FBMEM_H
#define X16METAL_FBMEM_H

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

/* core 0, before the others use the frame buffer; false: it stays as it was */
bool fbmem_combine(void *base, size_t bytes);
/* each core, before it touches the frame buffer (without it, it is device memory for that core) */
void fbmem_core(void);


#if defined(RASPPI) && RASPPI >= 5
/* On the Pi 5 the pages are ordinary cached memory that the display controller reads: what was
 * written has to leave the caches */
static inline void fb_publish(const void *p, size_t n)
{
	for (uintptr_t a = (uintptr_t)p & ~63ul; a < (uintptr_t)p + n; a += 64) {
		__asm__ volatile("dc cvac, %0" : : "r"(a) : "memory");
	}
}
#else
static inline void fb_publish(const void *p, size_t n) { (void)p; (void)n; }
#endif

/* The widest stores that are safe in device memory too, in case it could not be changed. dst, src and n are multiples of 8. */
static inline void fb_copy(uint8_t *dst, const uint8_t *src, unsigned n)
{
#if defined(__aarch64__)
	for (; n >= 64; n -= 64) {
		__asm__ volatile(
			"ldp x2, x3, [%1], #16\n\tldp x4, x5, [%1], #16\n\t"
			"ldp x6, x7, [%1], #16\n\tldp x8, x9, [%1], #16\n\t"
			"stp x2, x3, [%0], #16\n\tstp x4, x5, [%0], #16\n\t"
			"stp x6, x7, [%0], #16\n\tstp x8, x9, [%0], #16"
			: "+r"(dst), "+r"(src) : : "x2", "x3", "x4", "x5", "x6", "x7", "x8", "x9", "memory");
	}
#else
	memcpy(dst, src, n);
#endif
}


#ifdef __cplusplus
}
#endif
#endif
