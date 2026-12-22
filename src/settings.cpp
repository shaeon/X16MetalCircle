/*
 * settings.cpp - x16.cfg (key=value lines) and the few lines of config.txt that we manage.
 *
 * License: GPL-3.0-or-later (part of x16metal)
 */
#include "settings.h"
#include "platform.h"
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
	NUM(lang, 0, 1, 0),
	STR(disk, ""), STR(prg_dir, "SD:/x16"), STR(img_dir, "SD:/x16"), STR(cart, ""),
	NUM(fast_load, 0, 1, 1), NUM(run_prg, 0, 1, 1), NUM(cache_mb, 8, 600, 256),
	NUM(ram_banks, 1, 256, 64), NUM(keymap, 0, 27, 0), NUM(cpu816, 0, 1, 0),
	NUM(midline, 0, 1, 0), NUM(ym_irq, 0, 1, 0),
	NUM(video_mode, 0, 1, 0), NUM(sync_video, 0, 1, 1), NUM(scanlines, 0, 2, 0),
	NUM(hdmi_audio, 0, 1, 0), NUM(volume, 0, 100, 100),
	PORT(1), PORT(2), PORT(3), PORT(4),
	NUM(net_mode, 0, 3, 1), STR(hostname, "x16metal"), NUM(time_net, 0, 1, 1), NUM(tz, -720, 840, 60),
	NUM(dst, 0, 3, 1), STR(ntp, "pool.ntp.org"), NUM(web, 0, 2, 1), STR(web_password, ""),
	NUM(midi_addr, 0, 0x9ff0, 0x9f60), NUM(midi_out, 0, 2, 0), NUM(midi_volume, 0, 100, 80), STR(sf2, "SD:/x16/gm.sf2"),
	NUM(ser_addr, 0, 0x9ff0, 0x9fe0),
	NUM(therm_limit, 0, 84, 75), NUM(clock_mode, 0, 2, 0), NUM(therm_log, 0, 1, 1),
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
	if (s->therm_limit && s->therm_limit < 50) s->therm_limit = 75;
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
	if (n > CFG_SIZE) {
		return false;
	}
	memset(text + n, '\n', CFG_SIZE - n);
	return plat_fsave(path, text, CFG_SIZE);
}

/* ---- boot config (config.txt on the SD card root) ----------------------- */
static bool starts_with(const char *line, const char *key)
{
	return strncmp(line, key, strlen(key)) == 0;
}

bool SettingsApplyBootConfig(const TSettings *s)
{
	const char *path = "SD:/config.txt";
	static char in[8192], out[8704];
	size_t n = 0;
	FILE *f = fopen(path, "rb");
	if (f) {
		n = fread(in, 1, sizeof in - 1, f);
		fclose(f);
	}
	in[n] = 0;

	/* already correct? (must be idempotent, or the boot-time check would reboot forever) */
	{
		char want_mode[16];
		snprintf(want_mode, sizeof want_mode, "hdmi_mode=1");        /* 640x480@60 = CEA VIC 1 */
		int groups_ok = 0, modes_ok = 0, bad = 0, drive = 0, edid = 0;
		for (char *p = in; *p;) {
			char *e = strchr(p, '\n');
			size_t len = e ? (size_t) (e - p) + 1 : strlen(p);
			size_t tl = len;
			while (tl && (p[tl - 1] == '\n' || p[tl - 1] == '\r' || p[tl - 1] == ' ')) tl--;
			if (starts_with(p, "hdmi_group")) {
				if (tl == strlen("hdmi_group=1") && !strncmp(p, "hdmi_group=1", tl)) groups_ok++; else bad++;
			} else if (starts_with(p, "hdmi_mode")) {
				if (tl == strlen(want_mode) && !strncmp(p, want_mode, tl)) modes_ok++; else bad++;
			} else if (starts_with(p, "hdmi_drive=2")) {
				drive = 1;
			} else if (starts_with(p, "hdmi_force_edid_audio=1")) {
				edid = 1;
			}
			p += len;
		}
		if (groups_ok == 1 && modes_ok == 1 && !bad && (!s->hdmi_audio || (drive && edid))) {
			return false;
		}
	}

	/* keep every line except the ones we manage */
	size_t o = 0;
	bool has_drive = false, has_edid = false;
	for (char *p = in; *p;) {
		char *e = strchr(p, '\n');
		size_t len = e ? (size_t) (e - p) + 1 : strlen(p);
		bool drop = starts_with(p, "hdmi_group") || starts_with(p, "hdmi_mode");
		if (starts_with(p, "hdmi_drive")) has_drive = true;
		if (starts_with(p, "hdmi_force_edid_audio")) has_edid = true;
		if (!drop && o + len < sizeof out - 160) {
			memcpy(out + o, p, len);
			o += len;
		}
		p += len;
	}
	if (o && out[o - 1] != '\n') out[o++] = '\n';
	/* 640x480@60 = CEA group 1 mode 1 (VIC 1) */
	o += (size_t) snprintf(out + o, sizeof out - o, "hdmi_group=1\nhdmi_mode=1\n");
	if (s->hdmi_audio) {
		/* HDMI audio needs a real HDMI signal (not DVI) */
		if (!has_drive) o += (size_t) snprintf(out + o, sizeof out - o, "hdmi_drive=2\n");
		if (!has_edid) o += (size_t) snprintf(out + o, sizeof out - o, "hdmi_force_edid_audio=1\n");
	}
	f = fopen("SD:/config.bak", "wb");           /* one backup of the user's original */
	if (f) {
		fwrite(in, 1, n, f);
		fclose(f);
	}
	f = fopen(path, "wb");
	if (!f) {
		return false;
	}
	fwrite(out, 1, o, f);
	fclose(f);
	return true;
}

bool SettingsApplyKeymap(const TSettings *s)
{
	static const struct { const char *x16, *circle; } MAP[] = {
		{ "en-gb", "UK" }, { "de", "DE" }, { "it", "IT" }, { "es", "ES" }, { "fr", "FR" }, { "en-us-dvo", "DV" },
		{ "de-ch", "DE" }, { "fr-be", "FR" }
	};
	const char *want = "US", *path = "SD:/cmdline.txt";
	for (unsigned i = 0; i < sizeof MAP / sizeof MAP[0]; i++) {
		if (!strcmp(g_keymaps[s->keymap], MAP[i].x16)) want = MAP[i].circle;
	}
	char in[512] = "", out[560] = "";
	plat_file *f = plat_fopen(path, false);
	if (f) {
		in[plat_fread_at(f, 0, in, sizeof in - 1)] = 0;
		plat_fclose(f);
	}
	bool same = false;
	for (char *w = strtok(in, " \r\n\t"); w; w = strtok(0, " \r\n\t")) {
		if (!strncmp(w, "keymap=", 7)) {
			same = !strcmp(w + 7, want);
			continue;
		}
		strcat(strcat(out, w), " ");
	}
	if (same) {
		return false;
	}
	strcat(strcat(strcat(out, "keymap="), want), "\n");
	return plat_fsave(path, out, strlen(out));
}
