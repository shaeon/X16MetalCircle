/*
 * vera_journal.h - lock-free VERA bus journal (1 producer, N consumers)
 *
 * The machine core (CPU + VIAs + VERA state machine) records every VERA bus
 * event here. Each renderer core owns a *replica* of VERA (video.c compiled a
 * second time, see x16core/video_render.c) and replays the same event stream
 * into it, rendering only its own share of the scanlines. Because VERA's
 * output is a pure function of the ordered stream
 *
 *      STEP(n clocks) | WRITE(reg,val) | READ(reg) | VRAMWRITE(addr,val) | RESET
 *
 * the replicas reproduce the machine core's video state exactly, including
 * mid-frame raster effects, without any shared mutable state and without
 * locks. Rendering (the expensive part) therefore runs on other cores.
 *
 * Entry: two 32-bit words, 8 bytes.
 *
 * Memory ordering: the producer publishes with a release store of 'head';
 * consumers read it with an acquire load, and publish 'tail' the same way.
 * Works on ARMv7/ARMv8 (cache-coherent SMP) and on x86 for the host tests.
 *
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#ifndef X16METAL_VERA_JOURNAL_H
#define X16METAL_VERA_JOURNAL_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
	VJ_NONE  = 0,
	VJ_STEP  = 1,  /* x = clocks stepped                                    */
	VJ_WRITE = 2,  /* w: reg (bits 4-9), value (bits 12-19); before it, x clocks
	                * stepped and VJ_READS(w) reads of DATA0 (or DATA1: bit 31) */
	VJ_READ  = 3,  /* w: reg, x = how many times (DATA0/DATA1/DC regs)       */
	VJ_VRAM  = 4,  /* w: value (bits 12-19), x = vram address (direct write) */
	VJ_RESET = 5,  /* x = MHZ                                                */
	VJ_WARP  = 6,  /* x = warp_mode (0/1)                                    */
	VJ_QUIT  = 7,  /* consumers return                                       */
	VJ_DROP  = 8,  /* the next frame is not drawn (the renderers are behind)  */
	/* for the sound core only */
	VJ_YM    = 9,  /* w: register (bits 4-11), value (bits 12-19)             */
	VJ_MIDI  = 10  /* w: UART (bits 4-9), byte (bits 12-19); UART 63 = reset  */
};

typedef struct {
	uint32_t w;    /* bits 0-3: type                                          */
	uint32_t x;
} vj_event_t;

#define VJ_CONSUMERS_MAX 4
/* 512 KB: some seven of the busiest frames, and it stays in the shared cache (8 MB did not) */
#define VJ_LOG2_SIZE     16
#define VJ_SIZE          (1u << VJ_LOG2_SIZE)
#define VJ_MASK          (VJ_SIZE - 1u)

/* cache-line padding keeps producer and consumer counters apart */
typedef struct {
	vj_event_t ev[VJ_SIZE];
	uint32_t   num_consumers;
	char       pad0[64];
	volatile uint32_t head;                 /* producer-owned, published    */
	char       pad1[64];
	volatile uint32_t tail[VJ_CONSUMERS_MAX][16]; /* one cache line each     */
} vj_ring_t;

/* producer-local state (only the machine core touches it) */
typedef struct {
	vj_ring_t *r;
	uint32_t   head;      /* private, same value as published head           */
	uint32_t   min_tail;  /* cached minimum of consumer tails                */
	uint64_t   stalls;
	uint32_t   pend;      /* clocks stepped, not in the ring yet            */
	uint32_t   rd_reg, rd_n; /* reads of a register, not in the ring yet    */
} vj_producer_t;

/* consumer-local state */
typedef struct {
	vj_ring_t *r;
	unsigned   id;
	uint32_t   tail;       /* private                                        */
	uint32_t   head_cache; /* last observed producer head                    */
	uint32_t   unpublished;
} vj_consumer_t;

static inline void vj_ring_init(vj_ring_t *r, unsigned nconsumers)
{
	r->num_consumers = nconsumers;
	r->head = 0;
	for (unsigned i = 0; i < VJ_CONSUMERS_MAX; i++) {
		r->tail[i][0] = 0;
	}
}

static inline void vj_producer_init(vj_producer_t *p, vj_ring_t *r)
{
	p->r = r;
	p->head = r->head;
	p->min_tail = 0;
	p->stalls = 0;
	p->pend = 0;
	p->rd_reg = p->rd_n = 0;
}

static inline uint32_t vj_min_tail(vj_ring_t *r)
{
	uint32_t head = r->head;
	uint32_t best = head;          /* distance 0 = most advanced possible    */
	uint32_t best_dist = 0;
	for (unsigned i = 0; i < r->num_consumers; i++) {
		uint32_t t = __atomic_load_n(&r->tail[i][0], __ATOMIC_ACQUIRE);
		uint32_t dist = head - t;   /* modular distance behind the producer  */
		if (dist >= best_dist) {
			best_dist = dist;
			best = t;
		}
	}
	return best;
}

/* Push one event; spins while the ring is full (a slow renderer then slows
 * the machine down instead of losing events). Publishes immediately so the
 * renderers never sit idle waiting for a batch. */
static inline void vj_publish(vj_producer_t *p)
{
	__atomic_store_n(&p->r->head, p->head, __ATOMIC_RELEASE);
}

/* Publishing is batched: the shared 'head' cache line bounces between cores on
 * every store, so events are published every 8th push, on every STEP, when the
 * ring is full, and on demand (vj_publish). */
static inline void vj_push_raw(vj_producer_t *p, uint32_t w, uint32_t x)
{
	vj_ring_t *r = p->r;
	if (p->head - p->min_tail >= VJ_SIZE - 1) {
		vj_publish(p);
		for (;;) {
			p->min_tail = vj_min_tail(r);
			if (p->head - p->min_tail < VJ_SIZE - 1) {
				break;
			}
			p->stalls++;
#if defined(__aarch64__)
			__asm__ volatile("yield");
#elif defined(__arm__)
			__asm__ volatile("yield");
#elif defined(__x86_64__) || defined(__i386__)
			__asm__ volatile("pause");
#endif
		}
	}
	r->ev[p->head & VJ_MASK].w = w;
	r->ev[p->head & VJ_MASK].x = x;
	p->head++;
	if ((p->head & 7u) == 0) {
		vj_publish(p);
	}
}

/* Consecutive STEPs are merged into one event (nothing happens between them, so
 * the replicas end up in the same state). Kept below one scan line, because
 * video_step() finishes at most one line per call: 200 clocks at 8 MHz = 625 of
 * the 794/800 pixel clocks of a line. */
#define VJ_STEP_MAX 200u
static inline void vj_flush_step(vj_producer_t *p)
{
	if (p->pend) { uint32_t c = p->pend; p->pend = 0; vj_push_raw(p, VJ_STEP, c); }
}
/* A read changes VERA's address and cache, but nothing that is on the screen: it can
 * move after a STEP, never after a write or a read of another register. A program that
 * copies video memory does 4 reads and a write for every 4 pixels, and all of it, with
 * the clocks in between, travels in one event. */
#define VJ_READS_MAX 1023u
static inline void vj_flush_reads(vj_producer_t *p)
{
	if (p->rd_n) { uint32_t n = p->rd_n; p->rd_n = 0; vj_push_raw(p, VJ_READ | p->rd_reg << 4, n); }
}
static inline void vj_push(vj_producer_t *p, uint32_t w, uint32_t x)
{
	vj_flush_reads(p);
	vj_flush_step(p);
	vj_push_raw(p, w, x);
}
static inline void vj_push_step(vj_producer_t *p, uint32_t clocks)
{
	if (p->pend + clocks > VJ_STEP_MAX) vj_flush_step(p);
	p->pend += clocks;
	if (p->pend >= VJ_STEP_MAX - 24u) { vj_flush_step(p); vj_publish(p); }
}
static inline void vj_push_write(vj_producer_t *p, uint8_t reg, uint8_t value)
{
	uint32_t w = VJ_WRITE | ((uint32_t)(reg & 0x3f) << 4) | ((uint32_t)value << 12);
	if (p->rd_n) {
		if (p->rd_reg == 3 || p->rd_reg == 4) {
			w |= p->rd_n << 20 | (p->rd_reg - 3) << 31;
			p->rd_n = 0;
		} else {
			vj_flush_reads(p);
		}
	}
	uint32_t c = p->pend;
	p->pend = 0;
	vj_push_raw(p, w, c);
}
static inline void vj_push_read(vj_producer_t *p, uint8_t reg)
{
	if (p->rd_reg != (reg & 0x3fu) || p->rd_n >= VJ_READS_MAX) {
		vj_flush_reads(p);
		p->rd_reg = reg & 0x3f;
	}
	p->rd_n++;
}
static inline void vj_push_vram(vj_producer_t *p, uint32_t addr, uint8_t value)
{
	vj_push(p, VJ_VRAM | ((uint32_t)value << 12), addr);
}

static inline void vj_consumer_init(vj_consumer_t *c, vj_ring_t *r, unsigned id)
{
	c->r = r;
	c->id = id;
	c->tail = __atomic_load_n(&r->tail[id][0], __ATOMIC_ACQUIRE);
	c->head_cache = c->tail;
	c->unpublished = 0;
}

/* Returns true and fills *ev if an event was available. */
static inline bool vj_pop(vj_consumer_t *c, vj_event_t *ev)
{
	if (c->tail == c->head_cache) {
		c->head_cache = __atomic_load_n(&c->r->head, __ATOMIC_ACQUIRE);
		if (c->tail == c->head_cache) {
			/* idle: make our progress visible so the producer can proceed */
			if (c->unpublished) {
				__atomic_store_n(&c->r->tail[c->id][0], c->tail, __ATOMIC_RELEASE);
				c->unpublished = 0;
			}
			return false;
		}
	}
	*ev = c->r->ev[c->tail & VJ_MASK];
	c->tail++;
	if (++c->unpublished >= 256) {
		__atomic_store_n(&c->r->tail[c->id][0], c->tail, __ATOMIC_RELEASE);
		c->unpublished = 0;
	}
	return true;
}

#define VJ_TYPE(w)  ((w) & 0xf)
#define VJ_REG(w)   (((w) >> 4) & 0x3f)
#define VJ_VAL(w)   (((w) >> 12) & 0xff)
#define VJ_READS(w) (((w) >> 20) & VJ_READS_MAX)     /* of a VJ_WRITE */
#define VJ_READS_REG(w) (3u + ((w) >> 31))

#ifdef __cplusplus
}
#endif

#endif
