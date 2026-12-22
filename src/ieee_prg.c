/*
 * ieee_prg.c - minimal IEEE/CBM-bus intercept for loading a PRG without a disk
 *
 * Replaces upstream ieee.c (a full host-filesystem DOS built on dirent/stat)
 * with just what the bare-metal port needs: when a PRG was chosen from the
 * menu, the KERNAL's  LOAD":*",8,1  is answered from that file, exactly as
 * upstream's "-prg" option does. Everything else gets "file not found" so the
 * KERNAL falls through to the (emulated) SD card.
 *
 * The data path is entirely in RAM (fileio.c slurps the PRG on open), and
 * MACPTR/XMACPTR move whole blocks, so a PRG loads in a few milliseconds.
 *
 * Derived from the X16 emulator's ieee.c (2-clause BSD, Michael Steil et al.)
 * License: 2-clause BSD
 */
#include <string.h>
#include <stdio.h>
#include "SDL.h"
#include "memory.h"
#include "ieee.h"
#include "glue.h"


extern SDL_RWops *prg_file;

int ieee_unit = 8;

static bool listening, talking, opening;
static int  channel;
static bool prg_consumed;

typedef struct {
	uint8_t     name[48];
	SDL_RWops  *f;       /* borrowed: prg_file is owned by the machine */
	bool        read;
} chan_t;
static chan_t channels[16];
static int namelen;

static uint8_t error_text[40];
static int     error_len, error_pos;

static void set_error(int code, const char *msg)
{
	error_len = snprintf((char *)error_text, sizeof(error_text), "%02d,%s,00,00\r", code, msg);
	error_pos = 0;
}
static void clear_error(void) { set_error(0, "OK"); }

static void set_activity(bool active) { activity_led = active ? 255 : 0; }

void ieee_init(void)
{
	listening = talking = opening = false;
	channel = 0;
	prg_consumed = false;
	memset(channels, 0, sizeof(channels));
	clear_error();
}

static void copen(int ch)
{
	channels[ch].read = true;
	channels[ch].f = NULL;
	if (ch == 15) {
		return;
	}
	if (!strcmp((char *)channels[ch].name, ":*") && prg_file && !prg_consumed) {
		SDL_RWseek(prg_file, 0, RW_SEEK_SET);
		channels[ch].f = prg_file;
		prg_consumed = true;
		clear_error();
	} else {
		set_error(62, "FILE NOT FOUND");
	}
}

static void cclose(int ch)
{
	channels[ch].name[0] = 0;
	channels[ch].f = NULL;     /* prg_file stays open; the machine owns it */
}

int SECOND(uint8_t a)
{
	int ret = -1;
	if (listening) {
		channel = a & 0xf;
		opening = false;
		if (channel == 15) {
			ret = 0;
		}
		switch (a & 0xf0) {
			case 0xe0: cclose(channel); break;
			case 0xf0: opening = true; namelen = 0; break;
			default: break;
		}
	} else {
		ret = -2;
	}
	return ret;
}

int TKSA(uint8_t a)
{
	if (talking) {
		channel = a & 0xf;
		return -1;
	}
	return -2;
}

int ACPTR(uint8_t *a)
{
	if (!talking) {
		return -2;
	}
	int ret = 0;
	if (channel == 15) {
		*a = error_text[error_pos++];
		if (error_pos >= error_len) {
			clear_error();
			ret = 0x40;
		}
	} else if (channels[channel].read && channels[channel].f) {
		SDL_RWops *f = channels[channel].f;
		if (SDL_RWread(f, a, 1, 1) != 1) {
			ret = 0x42;
			*a = 0;
		} else if (SDL_RWtell(f) == SDL_RWsize(f)) {
			ret = 0x40;               /* EOI on the last byte */
			channels[channel].read = false;
			cclose(channel);
		}
	} else {
		ret = 0x42;
	}
	return ret;
}

int CIOUT(uint8_t a)
{
	if (!listening) {
		return -2;
	}
	if (opening && namelen < (int)sizeof(channels[channel].name) - 1) {
		channels[channel].name[namelen++] = a;
	}
	return opening ? 0 : 2;          /* nothing is writable */
}

int UNTLK(void)
{
	if (talking) {
		talking = false;
		set_activity(false);
		return -1;
	}
	return -2;
}

int UNLSN(void)
{
	if (listening) {
		listening = false;
		set_activity(false);
		if (opening) {
			channels[channel].name[namelen] = 0;
			opening = false;
			copen(channel);
		}
		return -1;
	}
	return -2;
}

int LISTEN(uint8_t a)
{
	if ((a & 0x1f) == ieee_unit) {
		listening = true;
		set_activity(true);
		return -1;
	}
	return -2;
}

int TALK(uint8_t a)
{
	if ((a & 0x1f) == ieee_unit) {
		talking = true;
		set_activity(true);
		return -1;
	}
	return -2;
}

/* Block read into 65C02 memory. The source is a RAM-resident file, so this is
 * a tight loop with the EOF condition known up front (same semantics as upstream). */
int MACPTR(uint16_t addr, uint16_t *c, uint8_t stream_mode)
{
	if (!talking) {
		return -2;
	}
	int ret = 0;
	int count = *c ?: 256;
	uint8_t ram_bank = read6502(0, 0);
	int i = 0;

	if (channel != 15 && channels[channel].read && channels[channel].f) {
		SDL_RWops *f = channels[channel].f;
		Sint64 curpos = SDL_RWtell(f);
		Sint64 endpos = SDL_RWsize(f);
		do {
			uint8_t byte = 0;
			if (SDL_RWread(f, &byte, 1, 1) != 1) {
				ret = 0x42;
			} else {
				curpos++;
				if (curpos == endpos) {
					ret = 0x40;
					channels[channel].read = false;
					cclose(channel);
				}
				write6502(addr, 0, byte);
				i++;
				if (!stream_mode) {
					addr++;
					if (addr == 0xc000) {
						addr = 0xa000;
						ram_bank++;
						write6502(0, 0, ram_bank);
					}
				}
			}
			if (ret > 0) {
				break;
			}
		} while (i < count);
	} else {
		ret = -3;
	}
	*c = i;
	return ret;
}

int MCIOUT(uint16_t addr, uint16_t *c, uint8_t stream_mode)
{
	(void)addr; (void)c; (void)stream_mode;
	return listening ? -3 : -2;
}

int XMACPTR(uint8_t stream_mode)
{
	if (!talking) {
		return -2;
	}
	int ret = 0;
	int count = read6502(X16_REG_R2L, 0) | (read6502(X16_REG_R2H, 0) << 8);
	uint16_t destaddr = read6502(X16_REG_R0L, 0) | (read6502(X16_REG_R0H, 0) << 8);
	uint8_t destbnk = read6502(X16_REG_R1L, 0);

	if (count == 0) {
		count = 65536;
	}
	if (destbnk == 0) {
		uint16_t cnt = count;
		int s = MACPTR(destaddr, &cnt, stream_mode);
		if (s < 0) {
			return s;
		}
		write6502(X16_REG_R2L, 0, cnt & 0xff);
		write6502(X16_REG_R2H, 0, cnt >> 8);
		return s;
	}

	int i = 0;
	if (channel != 15 && channels[channel].read && channels[channel].f) {
		SDL_RWops *f = channels[channel].f;
		Sint64 curpos = SDL_RWtell(f);
		Sint64 endpos = SDL_RWsize(f);
		do {
			uint8_t byte = 0;
			if (SDL_RWread(f, &byte, 1, 1) != 1) {
				ret = 0x42;
			} else {
				curpos++;
				if (curpos == endpos) {
					ret = 0x40;
					channels[channel].read = false;
					cclose(channel);
				}
				write6502(destaddr, destbnk, byte);
				i++;
				destaddr++;
				if (destaddr == 0) {
					destbnk++;
					if (destbnk == 0) {
						break;
					}
				}
			}
			if (ret > 0) {
				break;
			}
		} while (i < count);
	} else {
		ret = -3;
	}
	write6502(X16_REG_R2L, 0, i & 0xff);
	write6502(X16_REG_R2H, 0, i >> 8);
	return ret;
}

int XMCIOUT(uint8_t stream_mode)
{
	(void)stream_mode;
	return listening ? -3 : -2;
}
