/* settings.h - persistent configuration (x16.cfg on the SD card) */
#ifndef X16METAL_SETTINGS_H
#define X16METAL_SETTINGS_H

#define DISK_CARD  "@card"        /* TSettings::disk: the Pi's own SD card */
#define PADMAPS    8
#define HDMI_MARK  "SD:/x16/hdmi.txt"     /* a new HDMI mode waits to be confirmed: see THdmiMark */

struct TPadMap {
	unsigned      id;         /* USB vendor << 16 | product, 0 = free          */
	unsigned char btn[8];     /* raw button bit for B Y Select Start A X L R; 255 = none */
};

struct TSettings {
	int      lang;            /* 0 = Spanish, 1 = English                      */
	/* disks */
	char     disk[200];       /* last disk image, DISK_CARD, or "" = none      */
	char     prg_dir[200];    /* last PRG folder                               */
	char     img_dir[200];    /* last image folder                             */
	char     cart[200];       /* cartridge (.crt), "" = none                   */
	int      fast_load;       /* warp while the drive LED is on                */
	int      run_prg;         /* RUN after loading a PRG                       */
	int      cache_mb;        /* disk image RAM cache budget                   */
	/* machine */
	int      ram_banks;       /* 64 (512 KB) ... 256 (2 MB)                    */
	int      keymap;          /* KERNAL keymap number                          */
	int      k400_fn;         /* Logitech K400 Plus: F1-F12 without Fn         */
	int      cpu816;          /* 65C816 instead of 65C02                       */
	int      midline;         /* raster effects in the middle of a line        */
	int      ym_irq;          /* IRQ line of the YM2151                        */
	/* picture and sound */
	int      video_mode;      /* 640x480@60 either way: 0 = 4:3, 1 = 16:9 (AVI InfoFrame aspect bits) */
	int      hdmi_mode;       /* 0 = 640x480, see g_hdmi_modes                 */
	int      sharp;           /* how the GPU scales: 0 = sharp, 1 = soft, 2 = very soft */
	int      fb_fast;         /* write combining in the frame buffer; only here, in case of trouble */
	int      int_scale;       /* whole scale factor, with a black frame        */
	int      sync_video;      /* one X16 frame per refresh of the display (0.8 % faster), or exact speed */
	int      scanlines;       /* 0 = none, 1 = soft, 2 = strong                */
	int      hdmi_audio;      /* 0 = 3.5 mm jack (PWM)                         */
	int      volume;          /* 0..100                                        */
	/* pads */
	int      pad_port[4];     /* X16 port (1-4) of each USB pad, 0 = none      */
	TPadMap  padmap[PADMAPS];
	/* network and time */
	int      net_mode;        /* 0 = off, 1 = automatic, 2 = WiFi, 3 = cable   */
	char     hostname[33];
	int      time_net;        /* the X16's clock from the network              */
	int      tz;              /* minutes east of UTC                           */
	int      dst;             /* summer time: 0 = no, 1 = Europe, 2 = always, 3 = USA */
	char     ntp[64];
	int      web;             /* 0 = off, 1 = full, 2 = read only              */
	char     web_password[33];
	int      web_protect;     /* the files of the system cannot be changed     */
	int      web_config;      /* settings from the web page                    */
	int      web_edit;        /* text editor                                   */
	int      web_log;         /* the log and the speed test                    */
	int      tcp_win;         /* TCP receive window in segments (10 = Circle's), 10..44 */
	/* expansion cards */
	int      midi_addr;       /* MIDI card: I/O address, 0 = not fitted        */
	int      midi_out;        /* 0 = built-in synthesizer, 1 = USB, 2 = GPIO14 */
	int      midi_volume;     /* synthesizer, 0..100                           */
	char     sf2[200];        /* its sound font                                */
	int      ser_addr;        /* serial / network card: I/O address, 0 = none  */
	/* system */
	int      therm_limit;     /* SoC temperature (C) above which the CPU slows down; 0 = off */
	int      clock_mode;      /* ARM clock: 0 = automatic, 1 = minimum, 2 = maximum */
	int      upd_boot;        /* look for a new version once the network is up */
	int      therm_log;       /* temperature, clock and load to SD:/x16/temp.csv */
};

void SettingsDefaults(TSettings *s);
void SettingsLoad(TSettings *s, const char *path);
bool SettingsSave(const TSettings *s, const char *path);
#define HDMI_MODES 7
struct THdmiMode { const char *value, *es, *en; };     /* value: as in configtxt.h */
extern const THdmiMode g_hdmi_modes[HDMI_MODES];
/* make SD:/config.txt say the chosen HDMI mode and scaling_kernel and, for HDMI audio,
 * hdmi_drive=2 / hdmi_force_edid_audio=1; true if the file had to change (reboot needed) */
bool SettingsApplyBootConfig(const TSettings *s);
extern const char *const g_keymaps[28];

/* what was there before a change of the HDMI mode or of the equal pixels, and how many starts tried it */
struct THdmiMark { int mode, tries, int_scale; };
bool HdmiMarkRead(THdmiMark *m);          /* false = nothing to confirm */
void HdmiMarkWrite(const THdmiMark *m);

#endif
