/* settings.h - persistent configuration (x16.cfg on the SD card) */
#ifndef X16METAL_SETTINGS_H
#define X16METAL_SETTINGS_H

struct TSettings {
	char     disk[200];     /* last disk image ("" = none)                    */
	char     prg_dir[200];  /* last PRG folder                                */
	char     img_dir[200];  /* last image folder                              */
	bool     fast_load;     /* warp while the drive LED is on                 */
	bool     run_prg;       /* RUN after loading a PRG                        */
	bool     hdmi_audio;    /* false = 3.5 mm jack (PWM)                      */
	unsigned video_mode;    /* 640x480@60 either way: 0 = 4:3, 1 = 16:9 (AVI InfoFrame aspect bits) */
	unsigned ram_banks;     /* 64 (512 KB) ... 256 (2 MB)                     */
	unsigned keymap;        /* KERNAL keymap number                           */
	unsigned cache_mb;      /* disk image RAM cache budget                    */
	unsigned therm_limit;   /* SoC temperature (C) above which the CPU slows down; 0 = off */
	unsigned clock_mode;    /* ARM clock: 0 = automatic, 1 = minimum, 2 = maximum */
	bool     sync_video;    /* one X16 frame per refresh of the display (0.8 % faster), or exact speed */
	bool     therm_log;     /* temperature, clock and load to SD:/x16/temp.csv */
};

void SettingsDefaults(TSettings *s);
void SettingsLoad(TSettings *s, const char *path);
void SettingsSave(const TSettings *s, const char *path);
/* make SD:/config.txt say hdmi_group=1 / hdmi_mode=1 (640x480@60, VIC 1) and, for HDMI audio,
 * hdmi_drive=2 / hdmi_force_edid_audio=1; true if the file had to change (reboot needed) */
bool SettingsApplyBootConfig(const TSettings *s);

#endif
