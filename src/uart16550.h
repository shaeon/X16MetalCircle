/*
 * uart16550.h - the 16550 UARTs of the X16's expansion cards (MIDI card, serial/network card)
 *
 * Both cards have two of them, 8 registers each. Timing at character level: a byte takes as
 * long as the divisor says, in CPU clocks. What is on the other side is a pair of functions.
 * The behaviour of the registers follows the X16 emulator's midi.c (BSD 2-clause, (c) 2024
 * MooingLemur) and the TL16C550C data sheet.
 *
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#ifndef X16METAL_UART16550_H
#define X16METAL_UART16550_H
#include <stdint.h>
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct uart16550 uart16550_t;
struct uart16550 {
	/* the other side */
	void   (*send)(void *ctx, uint8_t byte);         /* a byte went out                       */
	int    (*receive)(void *ctx);                    /* the next byte that comes in, -1 = none */
	void    *ctx;
	uint32_t osc_hz;                                 /* crystal: 16 clocks per bit at divisor 1 */
	bool     cts, dsr, ri, dcd;                      /* inputs (true = active), see uart_inputs() */
	bool     flow;                                   /* the other side waits while RTS is off  */

	uint8_t  ier, iir, fcr, lcr, mcr, scr, msr_delta;
	uint8_t  dll, dlm;
	uint8_t  rx[16], tx[16];
	uint8_t  rx_n, tx_n, tsr;
	bool     sending, overrun, thre;
	int32_t  tx_left, rx_left;                       /* clocks                                 */
	int32_t  char_clocks;                            /* one character                          */
	int32_t  timeout;                                /* clocks until "data waiting too long"   */
	int32_t  poll;
};

extern bool g_extras;    /* machine.c: from the first write to a card on, it needs its steps */

void    uart_reset(uart16550_t *u, unsigned cpu_mhz);
uint8_t uart_read(uart16550_t *u, uint8_t reg, bool debug);
void    uart_write(uart16550_t *u, uint8_t reg, uint8_t value, unsigned cpu_mhz);
void    uart_step(uart16550_t *u, uint32_t clocks);
void    uart_inputs(uart16550_t *u, bool cts, bool dsr, bool ri, bool dcd);
static inline bool uart_irq(const uart16550_t *u) { return !(u->iir & 1) && (u->mcr & 8); }   /* OUT2 lets it out */

#ifdef __cplusplus
}
#endif
#endif
