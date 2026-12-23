/*
 * serialcard.h - the X16's serial and network card (TexElec): two UARTs with a 14.7456 MHz
 * crystal. Behind the first one there is a WiFi modem; here it is net/modem.cpp. The second
 * one is an RS-232 port; here, a USB serial adapter if there is one.
 *
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#ifndef X16METAL_SERIALCARD_H
#define X16METAL_SERIALCARD_H
#include <stdint.h>
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif

/* ---- machine core ---- */
extern bool     has_serial_card;
extern uint16_t serial_card_addr;
void    serialcard_reset(void);
void    serialcard_step(uint32_t clocks);
uint8_t serialcard_read(uint8_t reg, bool debug);
void    serialcard_write(uint8_t reg, uint8_t value);
bool    serialcard_irq(void);

/* ---- core 0; port 0 = modem, 1 = RS-232 ---- */
void     serialcard_configure(unsigned address);         /* 0 = no card; with the next reset  */
int      serialcard_get(unsigned port);                  /* a byte from the X16, -1 = none    */
bool     serialcard_put(unsigned port, uint8_t byte);    /* one for it; false = no room       */
unsigned serialcard_room(unsigned port);
void     serialcard_lines(unsigned port, bool dcd, bool ri);
unsigned serialcard_baud(unsigned port);                 /* as the X16 has set it, 0 = not yet */
bool     serialcard_dtr(unsigned port);
unsigned serialcard_resets(void);                        /* counts the resets of the X16      */

#ifdef __cplusplus
}
#endif
#endif
