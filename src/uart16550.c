/*
 * uart16550.c - see uart16550.h
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#include "uart16550.h"
#include <string.h>

enum { RBR_THR, IER, IIR_FCR, LCR, MCR, LSR, MSR, SCR };
#define FIFO(u)    ((u)->fcr & 1)
#define LOOP(u)    ((u)->mcr & 0x10)
#define AFE(u)     ((u)->mcr & 0x20)

static unsigned trigger(const uart16550_t *u)
{
	static const uint8_t level[4] = { 1, 4, 8, 14 };
	return FIFO(u) ? level[u->fcr >> 6] : 1;
}

/* the reason of the interrupt, the most urgent one */
static void update(uart16550_t *u)
{
	uint8_t r = 1;
	if ((u->ier & 4) && u->overrun) {
		r = 6;
	} else if ((u->ier & 1) && u->rx_n >= trigger(u)) {
		r = 4;
	} else if ((u->ier & 1) && FIFO(u) && u->rx_n && u->timeout <= 0) {
		r = 12;
	} else if ((u->ier & 2) && u->thre) {
		r = 2;
	} else if ((u->ier & 8) && u->msr_delta) {
		r = 0;
	}
	u->iir = r | (FIFO(u) ? 0xC0 : 0);
}

static void set_speed(uart16550_t *u, unsigned mhz)
{
	uint32_t div = u->dll | u->dlm << 8;
	unsigned bits = 2 + 5 + (u->lcr & 3) + ((u->lcr >> 2) & 1) + ((u->lcr >> 3) & 1);
	uint64_t c = (uint64_t)bits * 16 * div * mhz * 1000000 / u->osc_hz;
	u->char_clocks = div == 0 ? 0 : c < 8 ? 8 : c > 100000000 ? 100000000 : (int32_t)c;
}

void uart_reset(uart16550_t *u, unsigned mhz)
{
	u->ier = u->fcr = u->lcr = u->mcr = u->scr = u->msr_delta = 0;
	u->dll = 0;
	u->dlm = 0;
	u->rx_n = u->tx_n = 0;
	u->sending = u->overrun = false;
	u->thre = false;
	u->tx_left = u->rx_left = u->timeout = u->poll = 0;
	set_speed(u, mhz);
	update(u);
}

static uint8_t lines(const uart16550_t *u)               /* the high half of MSR */
{
	if (LOOP(u)) {                                   /* RTS -> CTS, DTR -> DSR, OUT1 -> RI, OUT2 -> DCD */
		return (u->mcr & 2 ? 0x10 : 0) | (u->mcr & 1 ? 0x20 : 0) | (u->mcr & 4 ? 0x40 : 0) | (u->mcr & 8 ? 0x80 : 0);
	}
	return (u->cts ? 0x10 : 0) | (u->dsr ? 0x20 : 0) | (u->ri ? 0x40 : 0) | (u->dcd ? 0x80 : 0);
}

static void delta(uart16550_t *u, uint8_t before)
{
	uint8_t now = lines(u), diff = (before ^ now) >> 4;
	u->msr_delta |= (diff & 0x0B) | ((before & 0x40) && !(now & 0x40) ? 4 : 0);   /* RI: only when it ends */
	update(u);
}

void uart_inputs(uart16550_t *u, bool cts, bool dsr, bool ri, bool dcd)
{
	uint8_t before = lines(u);
	u->cts = cts;
	u->dsr = dsr;
	u->ri = ri;
	u->dcd = dcd;
	delta(u, before);
}

static void got(uart16550_t *u, uint8_t b)
{
	unsigned size = FIFO(u) ? 16 : 1;
	if (u->rx_n >= size) {
		u->overrun = true;
		if (!FIFO(u)) {
			u->rx[0] = b;
		}
	} else {
		u->rx[u->rx_n++] = b;
	}
	u->timeout = u->char_clocks * 4;
}

static void start_tx(uart16550_t *u)
{
	if (!u->sending && u->tx_n && u->char_clocks && (!AFE(u) || LOOP(u) || u->cts)) {
		u->tsr = u->tx[0];
		memmove(u->tx, u->tx + 1, --u->tx_n);
		u->sending = true;
		u->tx_left += u->char_clocks;
		if (u->tx_left <= 0) {
			u->tx_left = u->char_clocks;
		}
		if (!u->tx_n) {
			u->thre = true;
		}
	}
}

/* may the other side send? */
static bool ready(const uart16550_t *u)
{
	if (!u->flow) {
		return true;
	}
	return (u->mcr & 2) && (AFE(u) ? u->rx_n < trigger(u) : true);
}

void uart_step(uart16550_t *u, uint32_t clocks)
{
	if (!u->char_clocks) {
		return;
	}
	if (u->sending || u->tx_n) {
		u->tx_left -= (int32_t)clocks;
		while (u->sending && u->tx_left <= 0) {
			u->sending = false;
			if (LOOP(u)) {
				got(u, u->tsr);
			} else {
				u->send(u->ctx, u->tsr);
			}
			start_tx(u);
		}
		if (!u->sending) {
			start_tx(u);                     /* (was waiting for CTS) */
		}
		update(u);
	}
	if (u->rx_left > 0) {
		u->rx_left -= (int32_t)clocks;
	}
	if (u->rx_left <= 0 && !LOOP(u)) {
		/* nothing on the way: look for more, not at every step */
		if ((u->poll -= (int32_t)clocks) <= 0) {
			int c = ready(u) ? u->receive(u->ctx) : -1;
			if (c >= 0) {
				got(u, (uint8_t)c);
				u->rx_left += u->char_clocks;
				if (u->rx_left <= 0) {
					u->rx_left = u->char_clocks;
				}
				update(u);
			} else {
				u->rx_left = 0;
				u->poll = 200;           /* 25 us at 8 MHz */
			}
		}
	}
	if (u->timeout > 0 && (u->timeout -= (int32_t)clocks) <= 0) {
		update(u);
	}
}

uint8_t uart_read(uart16550_t *u, uint8_t reg, bool debug)
{
	uint8_t v = 0;
	switch (reg & 7) {
	case RBR_THR:
		if (u->lcr & 0x80) {
			return u->dll;
		}
		v = u->rx[0];
		if (!debug && u->rx_n) {
			if (--u->rx_n) {
				memmove(u->rx, u->rx + 1, u->rx_n);
			}
			u->timeout = u->char_clocks * 4;
			update(u);
		}
		return v;
	case IER:
		return u->lcr & 0x80 ? u->dlm : u->ier;
	case IIR_FCR:
		v = u->iir;
		if (!debug && (v & 15) == 2) {
			u->thre = false;
			update(u);
		}
		return v;
	case LCR: return u->lcr;
	case MCR: return u->mcr;
	case LSR:
		v = (u->rx_n ? 1 : 0) | (u->overrun ? 2 : 0) | (!u->tx_n ? 0x20 : 0) | (!u->tx_n && !u->sending ? 0x40 : 0);
		if (!debug && u->overrun) {
			u->overrun = false;
			update(u);
		}
		return v;
	case MSR:
		v = lines(u) | u->msr_delta;
		if (!debug && u->msr_delta) {
			u->msr_delta = 0;
			update(u);
		}
		return v;
	default:
		return u->scr;
	}
}

void uart_write(uart16550_t *u, uint8_t reg, uint8_t v, unsigned mhz)
{
	g_extras = true;
	switch (reg & 7) {
	case RBR_THR:
		if (u->lcr & 0x80) {
			u->dll = v;
			set_speed(u, mhz);
			break;
		}
		if (u->tx_n < (FIFO(u) ? 16 : 1)) {
			u->tx[u->tx_n++] = v;
		}
		u->thre = false;
		start_tx(u);
		break;
	case IER:
		if (u->lcr & 0x80) {
			u->dlm = v;
			set_speed(u, mhz);
			break;
		}
		if (!(u->ier & 2) && (v & 2) && !u->tx_n) {
			u->thre = true;                  /* enabling it with nothing to send interrupts at once */
		}
		u->ier = v & 15;
		break;
	case IIR_FCR:
		if ((u->fcr ^ v) & 1) {
			u->rx_n = u->tx_n = 0;
		}
		if (v & 1) {
			if (v & 2) u->rx_n = 0;
			if (v & 4) {
				u->tx_n = 0;
				u->thre = true;
			}
		}
		u->fcr = v & 0xC9;
		break;
	case LCR:
		u->lcr = v;
		set_speed(u, mhz);
		break;
	case MCR: {
		uint8_t before = lines(u);
		u->mcr = v & 0x3f;
		delta(u, before);
		break;
	}
	case SCR: u->scr = v; break;
	default: break;                                  /* LSR and MSR are read only */
	}
	update(u);
}
