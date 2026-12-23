/*
 * serialcard.c - see serialcard.h
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#include "serialcard.h"
#include "uart16550.h"
#include "glue.h"
#include <string.h>

#define CRYSTAL 14745600
#define N       8192u

bool     has_serial_card;
uint16_t serial_card_addr;

typedef struct { uint8_t b[N]; volatile uint32_t head, tail; } ring_t;
typedef struct {
	uart16550_t u;
	ring_t      out, in;                     /* from the X16, to the X16 */
	volatile bool dcd, ri, dtr;
	volatile unsigned baud;
} port_t;

static port_t g_port[2];
static volatile unsigned g_addr, g_resets;

static unsigned used(const ring_t *r)
{
	return __atomic_load_n(&r->head, __ATOMIC_ACQUIRE) - __atomic_load_n(&r->tail, __ATOMIC_ACQUIRE);
}
static bool put(ring_t *r, uint8_t v)
{
	uint32_t h = r->head;
	if (h - __atomic_load_n(&r->tail, __ATOMIC_ACQUIRE) >= N) {
		return false;
	}
	r->b[h % N] = v;
	__atomic_store_n(&r->head, h + 1, __ATOMIC_RELEASE);
	return true;
}
static int get(ring_t *r)
{
	uint32_t t = r->tail;
	if (t == __atomic_load_n(&r->head, __ATOMIC_ACQUIRE)) {
		return -1;
	}
	uint8_t v = r->b[t % N];
	__atomic_store_n(&r->tail, t + 1, __ATOMIC_RELEASE);
	return v;
}

/* ---- core 0 ---- */
void     serialcard_configure(unsigned address) { g_addr = address; }
int      serialcard_get(unsigned p) { return get(&g_port[p].out); }
bool     serialcard_put(unsigned p, uint8_t v) { return put(&g_port[p].in, v); }
unsigned serialcard_room(unsigned p) { return N - used(&g_port[p].in); }
unsigned serialcard_baud(unsigned p) { return g_port[p].baud; }
bool     serialcard_dtr(unsigned p) { return g_port[p].dtr; }
unsigned serialcard_resets(void) { return g_resets; }
void     serialcard_lines(unsigned p, bool dcd, bool ri)
{
	g_port[p].dcd = dcd;
	g_port[p].ri = ri;
}

/* ---- machine core ---- */
static void to_pi(void *ctx, uint8_t b) { put(&((port_t *)ctx)->out, b); }
static int  from_pi(void *ctx) { return get(&((port_t *)ctx)->in); }

void serialcard_reset(void)
{
	serial_card_addr = (uint16_t)g_addr;
	has_serial_card = g_addr != 0;
	for (int i = 0; i < 2; i++) {
		port_t *p = &g_port[i];
		p->u.send = to_pi;
		p->u.receive = from_pi;
		p->u.ctx = p;
		p->u.osc_hz = CRYSTAL;
		p->u.flow = true;
		p->u.cts = p->u.dsr = true;
		p->u.ri = p->u.dcd = false;
		p->baud = 0;
		p->dtr = false;
		__atomic_store_n(&p->in.tail, __atomic_load_n(&p->in.head, __ATOMIC_ACQUIRE), __ATOMIC_RELEASE);
		uart_reset(&p->u, MHZ);
	}
	g_resets++;
}

void serialcard_step(uint32_t clocks)
{
	for (int i = 0; i < 2; i++) {
		port_t *p = &g_port[i];
		if (!p->u.char_clocks) {
			continue;                        /* nobody has set it up */
		}
		bool room = used(&p->out) < N - 64;
		if (p->u.dcd != p->dcd || p->u.ri != p->ri || p->u.cts != room) {
			uart_inputs(&p->u, room, true, p->ri, p->dcd);
		}
		uart_step(&p->u, clocks);
	}
}

uint8_t serialcard_read(uint8_t reg, bool debug) { return uart_read(&g_port[(reg >> 3) & 1].u, reg, debug); }

void serialcard_write(uint8_t reg, uint8_t v)
{
	port_t *p = &g_port[(reg >> 3) & 1];
	uart_write(&p->u, reg, v, MHZ);
	p->dtr = p->u.mcr & 1;
	unsigned div = p->u.dll | p->u.dlm << 8;
	p->baud = div ? CRYSTAL / 16 / div : 0;
}

bool serialcard_irq(void) { return uart_irq(&g_port[0].u) || uart_irq(&g_port[1].u); }
