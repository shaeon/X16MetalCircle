#include "settings.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

void SettingsDefaults(TSettings *s)
{
	memset(s, 0, sizeof *s);
	strcpy(s->img_dir, "SD:/x16");
	strcpy(s->prg_dir, "SD:/x16");
	s->fast_load = true;
	s->run_prg = true;
	s->hdmi_audio = false;
	s->video_mode = 0;
	s->ram_banks = 64;
	s->keymap = 0;
	s->cache_mb = 256;
	s->therm_limit = 75;
	s->clock_mode = 0;
	s->therm_log = true;
	s->sync_video = true;
}

void SettingsLoad(TSettings *s, const char *path)
{
	FILE *f = fopen(path, "r");
	if (!f) {
		return;
	}
	char line[300];
	while (fgets(line, sizeof line, f)) {
		char *nl = strpbrk(line, "\r\n");
		if (nl) *nl = 0;
		char *eq = strchr(line, '=');
		if (!eq) continue;
		*eq++ = 0;
		if (!strcmp(line, "disk")) strncpy(s->disk, eq, sizeof s->disk - 1);
		else if (!strcmp(line, "prg_dir")) strncpy(s->prg_dir, eq, sizeof s->prg_dir - 1);
		else if (!strcmp(line, "img_dir")) strncpy(s->img_dir, eq, sizeof s->img_dir - 1);
		else if (!strcmp(line, "fast_load")) s->fast_load = atoi(eq) != 0;
		else if (!strcmp(line, "run_prg")) s->run_prg = atoi(eq) != 0;
		else if (!strcmp(line, "hdmi_audio")) s->hdmi_audio = atoi(eq) != 0;
		else if (!strcmp(line, "video_mode")) s->video_mode = (unsigned) atoi(eq) ? 1 : 0;
		else if (!strcmp(line, "ram_banks")) s->ram_banks = (unsigned) atoi(eq);
		else if (!strcmp(line, "keymap")) s->keymap = (unsigned) atoi(eq);
		else if (!strcmp(line, "cache_mb")) s->cache_mb = (unsigned) atoi(eq);
		else if (!strcmp(line, "clock_mode")) s->clock_mode = (unsigned) atoi(eq);
		else if (!strcmp(line, "sync_video")) s->sync_video = atoi(eq) != 0;
		else if (!strcmp(line, "therm_log")) s->therm_log = atoi(eq) != 0;
		else if (!strcmp(line, "therm_limit")) s->therm_limit = (unsigned) atoi(eq);
	}
	fclose(f);
	if (s->ram_banks < 1 || s->ram_banks > 256) s->ram_banks = 64;
	if (s->cache_mb < 8 || s->cache_mb > 600) s->cache_mb = 256;
	if (s->therm_limit != 0 && (s->therm_limit < 50 || s->therm_limit > 84)) s->therm_limit = 75;
	if (s->clock_mode > 2) s->clock_mode = 0;
}

void SettingsSave(const TSettings *s, const char *path)
{
	FILE *f = fopen(path, "w");
	if (!f) {
		return;
	}
	fprintf(f, "disk=%s\nprg_dir=%s\nimg_dir=%s\nfast_load=%d\nrun_prg=%d\nhdmi_audio=%d\nvideo_mode=%u\n"
	           "ram_banks=%u\nkeymap=%u\ncache_mb=%u\ntherm_limit=%u\nclock_mode=%u\ntherm_log=%d\nsync_video=%d\n",
	        s->disk, s->prg_dir, s->img_dir, s->fast_load, s->run_prg, s->hdmi_audio, s->video_mode,
	        s->ram_banks, s->keymap, s->cache_mb, s->therm_limit, s->clock_mode, s->therm_log, s->sync_video);
	fclose(f);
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
