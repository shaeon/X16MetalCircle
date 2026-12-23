/*
 * settings.cpp - x16.cfg (key=value lines) and the few lines of config.txt that we manage.
 *
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#include "settings.h"
#include "platform.h"
#include "configtxt.h"
#include <fatfs/ff.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stddef.h>

/* The file is padded to a fixed size: it can then be written over in place while the
 * X16 has the card (see rawcard.h), without touching the FAT. */
#define CFG_SIZE 4096

const char *const g_keymaps[28] = {
	"en-us", "en-us-int", "en-gb", "sv", "de", "da", "it", "pl", "nb", "hu", "es", "fi", "pt-br", "cz",
	"jp", "fr", "de-ch", "en-us-dvo", "et", "fr-be", "fr-ca", "is", "pt", "hr", "sk", "sl", "lv", "lt"
};

struct TKey {
	const char *name;
	size_t      off;
	int         size;         /* of a string; 0 = a number */
	int         min, max, def;
	const char *sdef;
};
#define NUM(n, lo, hi, d)  { #n, offsetof(TSettings, n), 0, lo, hi, d, 0 }
#define STR(n, d)          { #n, offsetof(TSettings, n), (int) sizeof(((TSettings *) 0)->n), 0, 0, 0, d }
#define PORT(i)            { "pad_port" #i, offsetof(TSettings, pad_port[i - 1]), 0, 0, 4, i, 0 }

static const TKey KEYS[] = {
	NUM(lang, 0, 1, 1),
	STR(disk, ""), STR(prg_dir, "SD:/x16"), STR(img_dir, "SD:/x16"), STR(cart, ""),
	NUM(fast_load, 0, 1, 1), NUM(run_prg, 0, 1, 1), NUM(cache_mb, 8, 600, 256),
	NUM(ram_banks, 1, 256, 64), NUM(keymap, 0, 27, 0), NUM(k400_fn, 0, 1, 0), NUM(cpu816, 0, 1, 0),
	NUM(midline, 0, 1, 0), NUM(ym_irq, 0, 1, 0),
	NUM(video_mode, 0, 1, 0), NUM(hdmi_mode, 0, HDMI_MODES - 1, 0), NUM(sharp, 0, 2, 0), NUM(int_scale, 0, 1, 0), NUM(fb_fast, 0, 1, 1),
	NUM(sync_video, 0, 1, 1), NUM(scanlines, 0, 2, 0),
	NUM(hdmi_audio, 0, 1, 1), NUM(volume, 0, 100, 100),
	PORT(1), PORT(2), PORT(3), PORT(4),
	NUM(net_mode, 0, 3, 1), STR(hostname, "x16metalcircle"), NUM(time_net, 0, 1, 1), NUM(tz, -720, 840, 60),
	NUM(dst, 0, 3, 1), STR(ntp, "pool.ntp.org"), NUM(web, 0, 2, 1), STR(web_password, ""),
	NUM(web_protect, 0, 1, 1), NUM(web_config, 0, 1, 1), NUM(web_edit, 0, 1, 1), NUM(web_log, 0, 1, 0), NUM(tcp_win, 10, 44, 10),
	NUM(midi_addr, 0, 0x9ff0, 0x9f60), NUM(midi_out, 0, 2, 0), NUM(midi_volume, 0, 100, 70), STR(sf2, "SD:/x16/gm.sf2"),
	NUM(ser_addr, 0, 0x9ff0, 0x9fe0),
	NUM(therm_limit, 0, 84, 80), NUM(clock_mode, 0, 2, 0), NUM(therm_log, 0, 1, 0), NUM(upd_boot, 0, 1, 0),
};
#define NKEYS (sizeof KEYS / sizeof KEYS[0])

static int *num(TSettings *s, const TKey *k) { return (int *) ((char *) s + k->off); }
static char *str(TSettings *s, const TKey *k) { return (char *) s + k->off; }

void SettingsDefaults(TSettings *s)
{
	memset(s, 0, sizeof *s);
	for (const TKey *k = KEYS; k < KEYS + NKEYS; k++) {
		if (k->size) {
			strcpy(str(s, k), k->sdef);
		} else {
			*num(s, k) = k->def;
		}
	}
}

static void parse_padmap(TSettings *s, const char *name, const char *val)
{
	unsigned id = (unsigned) strtoul(name, 0, 16);
	for (int i = 0; id && i < PADMAPS; i++) {
		if (s->padmap[i].id == 0) {
			s->padmap[i].id = id;
			for (int b = 0; b < 8; b++) {
				char *end;
				long v = strtol(val, &end, 10);
				s->padmap[i].btn[b] = end != val && v >= 0 && v < 32 ? (unsigned char) v : 255;
				val = *end == ',' ? end + 1 : end;
			}
			return;
		}
	}
}

void SettingsLoad(TSettings *s, const char *path)
{
	static char text[CFG_SIZE * 2];
	plat_file *f = plat_fopen(path, false);
	if (!f) {
		return;
	}
	size_t n = plat_fread_at(f, 0, text, sizeof text - 1);
	plat_fclose(f);
	text[n] = 0;
	for (char *line = text; line && *line;) {
		char *next = strpbrk(line, "\r\n");
		if (next) *next++ = 0;
		char *eq = strchr(line, '=');
		if (eq) {
			*eq++ = 0;
			if (!strncmp(line, "padmap_", 7)) {
				parse_padmap(s, line + 7, eq);
			}
			for (const TKey *k = KEYS; k < KEYS + NKEYS; k++) {
				if (strcmp(line, k->name)) continue;
				if (k->size) {
					strncpy(str(s, k), eq, (size_t) k->size - 1);
					str(s, k)[k->size - 1] = 0;
				} else {
					int v = (int) strtol(eq, 0, 0);
					*num(s, k) = v < k->min || v > k->max ? k->def : v;
				}
			}
		}
		line = next;
	}
	if (s->therm_limit && s->therm_limit < 50) s->therm_limit = 80;
	if (!strcmp(s->hostname, "x16metal")) strcpy(s->hostname, "x16metalcircle");      /* the old name as shipped */
	s->midi_addr &= 0xfff0;
	s->ser_addr &= 0xfff0;
}

bool SettingsSave(const TSettings *cs, const char *path)
{
	static char text[CFG_SIZE + 1];
	TSettings *s = const_cast<TSettings *>(cs);
	size_t n = 0;
	for (const TKey *k = KEYS; k < KEYS + NKEYS && n < CFG_SIZE; k++) {
		if (k->size) {
			n += (size_t) snprintf(text + n, sizeof text - n, "%s=%s\n", k->name, str(s, k));
		} else {
			n += (size_t) snprintf(text + n, sizeof text - n, k->max > 0x8000 ? "%s=0x%X\n" : "%s=%d\n", k->name, *num(s, k));
		}
	}
	for (int i = 0; i < PADMAPS && n < CFG_SIZE; i++) {
		const TPadMap *m = &s->padmap[i];
		if (m->id) {
			n += (size_t) snprintf(text + n, sizeof text - n, "padmap_%08X=%d,%d,%d,%d,%d,%d,%d,%d\n", m->id, m->btn[0], m->btn[1],
			                       m->btn[2], m->btn[3], m->btn[4], m->btn[5], m->btn[6], m->btn[7]);
		}
	}
	if (n >= CFG_SIZE) {
		return false;
	}
	/* always the same size, to be written at its place while the X16 has the card: the rest is
	 * one line of spaces */
	static const char PAD[] = "# (the spaces after this keep the file at 4 KB)";
	memset(text + n, ' ', CFG_SIZE - n);
	if (n + sizeof PAD < CFG_SIZE) memcpy(text + n, PAD, sizeof PAD - 1);
	text[CFG_SIZE - 1] = '\n';
	return plat_fsave(path, text, CFG_SIZE);
}

bool HdmiMarkRead(THdmiMark *m)
{
	FILE *f = fopen(HDMI_MARK, "rb");
	if (!f) {
		return false;
	}
	m->mode = m->tries = m->int_scale = 0;    /* (1.0 wrote only the first) */
	if (fscanf(f, "%d %d %d", &m->mode, &m->tries, &m->int_scale) < 1 || m->mode < 0 || m->mode >= HDMI_MODES) m->mode = 0;
	fclose(f);
	return true;
}

void HdmiMarkWrite(const THdmiMark *m)
{
	if (FILE *f = fopen(HDMI_MARK, "wb")) {
		fprintf(f, "%d %d %d\n", m->mode, m->tries, m->int_scale);
		fclose(f);
	}
}

/* ---- boot config (config.txt on the SD card root) ----------------------- */

const THdmiMode g_hdmi_modes[HDMI_MODES] = {
	{ "1", "640x480", "640x480" }, { "4", "720p", "720p" }, { "16", "1080p", "1080p" },
	{ "dmt9", "800x600", "800x600" }, { "dmt16", "1024x768", "1024x768" }, { "dmt35", "1280x1024", "1280x1024" },
	{ "auto", "automático (el de la pantalla)", "automatic (the display's)" },
};

static char s_Config[3][CONFIG_TXT_HDMI_MAX + 512];

bool SettingsApplyBootConfig(const TSettings *s)
{
	const char *path = "SD:/config.txt";
	char *in = s_Config[0], *a = s_Config[1], *b = s_Config[2];
	size_t n = 0;
	FILE *f = fopen(path, "rb");
	if (f) {
		n = fread(in, 1, CONFIG_TXT_HDMI_MAX - 256, f);
		fclose(f);
	}
	in[n] = 0;
	if (n == 0 || n >= CONFIG_TXT_HDMI_MAX - 256) {
		return false;                        /* no file (or not one of ours): better leave it alone */
	}
	static const char *const KERNEL[3] = { "8", "6", "3" };
	bool ok = ConfigTxtSetHDMI(in, g_hdmi_modes[s->hdmi_mode].value, false, a, sizeof s_Config[0])
	       && ConfigTxtSet(a, "scaling_kernel", KERNEL[s->sharp], b, sizeof s_Config[0]);
	if (ok && s->hdmi_audio) {                   /* HDMI audio needs a real HDMI signal (not DVI) */
		ok = ConfigTxtSet(b, "hdmi_drive", "2", a, sizeof s_Config[0])
		  && ConfigTxtSet(a, "hdmi_force_edid_audio", "1", b, sizeof s_Config[0]);
	}
	/* (must settle at once, or the check at the start would restart the Pi for ever) */
	if (!ok || !strcmp(in, b)) {
		return false;
	}
	f = fopen("SD:/config.bak", "wb");           /* the one before */
	if (f) {
		fwrite(in, 1, n, f);
		fclose(f);
	}
	size_t len = strlen(b);
	f = fopen("SD:/config.tmp", "wb");
	if (!f) {
		return false;
	}
	ok = fwrite(b, 1, len, f) == len;
	ok &= fclose(f) == 0;
	if (!ok) {
		return false;
	}
	f_unlink(path);
	return f_rename("SD:/config.tmp", path) == FR_OK;
}
