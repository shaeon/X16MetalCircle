/*
 * kernel.cpp - start-up sequence and the core 0 service loop.
 *
 *   1. console/log on the UART, SD card + FatFs, settings, ROM
 *   2. frame buffer, machine_init
 *   3. start cores 1-3 (machine, 2 VERA renderers)
 *   4. USB and audio are started after the machine is already running, so the
 *      X16 boots while the (slow) USB enumeration is still going on
 *   5. loop: SD service for the disk cache, page flips, menu
 *
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#include "kernel.h"
#include <circle/machineinfo.h>
#include <circle/startup.h>
#include "hosttime.h"
#include "net/modem.h"
#include "net/webserver.h"
#include "net/logring.h"
#include "net/netstats.h"
#include "lang.h"
#include "pi5sound.h"
#include <string.h>
#include <stdio.h>

extern "C" {
#include "machine.h"
#include "fbmem.h"
#include "framesync.h"
#include "audio.h"
#include "platform.h"
#include "idle.h"
#include "hdmi_aspect.h"
#include "midicard.h"
#include "serialcard.h"
size_t plat_reserve_big(size_t bytes);
}
void PlatSetFileSystem(FATFS *fs);        /* platform_circle.cpp */

#define CFG_DIR   "SD:/x16"
#define CFG_FILE  "SD:/x16/x16.cfg"
#define ROM_FILE  "SD:/x16/rom.bin"
#define NVRAM_FILE "SD:/x16/nvram.bin"
#define LOG_FILE  "SD:/x16/temp.csv"
#define ROM_SIZE  (512 * 1024)

extern "C" {
extern const unsigned char x16_rom_start[];   /* roms.S */
extern const unsigned char x16_rom_end[];
}

void CX16Cores::Run(unsigned nCore)
{
#if RASPPI < 5
	fbmem_core();
#endif
	x16_core_selftest(nCore);       /* is WFE sleeping safe? waits for core 0's verdict */
	switch (nCore) {
	case 1: machine_run(); break;
	case 2: render_core_run(0, 2); break;
	case 3: render_core_run(1, 2); break;
	default: break;
	}
	for (;;) {
		asm volatile("wfe");
	}
}

CKernel::CKernel(void)
:	CStdlibApp("X16MetalCircle"),
	m_Timer(&mInterrupt),
	m_pSerial(0),
	m_Logger(LogNotice, &m_Timer),
	m_USB(&mInterrupt, &m_Timer, TRUE),
	m_Net(&m_Settings),
	m_EMMC(&mInterrupt, &m_Timer, &mActLED),
	m_Console(&mNullDevice, &m_LogOut),
	m_Throttle(CPUSpeedLow),              /* the governor raises it when needed */
	m_pDisplay(0),
	m_pInput(0), m_pMenu(0), m_pCores(0), m_pPWM(0), m_pHDMI(0),
	m_nMHz(0), m_bResting(false), m_bUpdating(false), m_bUpdateAsked(false), m_nBootMode(0), m_nTemp(0), m_nLate(0), m_nUnder(0), m_nOver(0), m_nGlitchLines(0), m_nTickLoad(0), m_nTickTherm(0), m_nTickLog(0), m_nLogRows(0), m_nLogDrawn(0),
	m_nNVRAMAge(0), m_nSeconds(0), m_bTimeKnown(false), m_nSerialBaud(0), m_pRom(0), m_nRomSize(0)
{
	mActLED.Blink(2);
	SettingsDefaults(&m_Settings);
	m_nLoad[0] = m_nLoad[1] = m_nLoad[2] = 0;
	m_LogText[0] = 0;
}

void CKernel::Fatal(const char *msg)
{
	m_Logger.Write("X16MetalCircle", LogError, "%s", msg);
	mActLED.Blink(20, 100, 100);
}

bool CKernel::LoadRom(void)
{
	m_pRom = (uint8_t *) calloc(1, ROM_SIZE);
	if (!m_pRom) {
		return false;
	}
	FILE *f = fopen(ROM_FILE, "rb");
	if (f) {
		m_nRomSize = (unsigned) fread(m_pRom, 1, ROM_SIZE, f);
		fclose(f);
		if (m_nRomSize >= 16384) {
			m_Logger.Write("X16MetalCircle", LogNotice, "ROM: %s (%u KB)", ROM_FILE, m_nRomSize / 1024);
			return true;
		}
	}
	unsigned n = (unsigned) (x16_rom_end - x16_rom_start);
	if (n >= 16384) {
		memcpy(m_pRom, x16_rom_start, n > ROM_SIZE ? ROM_SIZE : n);
		m_nRomSize = n;
		m_Logger.Write("X16MetalCircle", LogNotice, "ROM: built-in (%u KB)", n / 1024);
		return true;
	}
	return false;
}

bool CKernel::Initialize(void)
{
	if (!CStdlibApp::Initialize())       return false;      /* interrupts */
	if (!m_Logger.Initialize(&m_LogOut)) return false;
	if (!m_Timer.Initialize())           return false;
	bool sd = m_EMMC.Initialize() && f_mount(&m_FileSystem, "SD:", 1) == FR_OK;
	if (sd) {
		PlatSetFileSystem(&m_FileSystem);
		f_mkdir(CFG_DIR);
		SettingsLoad(&m_Settings, CFG_FILE);
	}
	/* the serial port on GPIO14: the log, or MIDI */
	if (m_Settings.midi_addr && m_Settings.midi_out == MIDI_TO_GPIO14) {
#if RASPPI >= 5
		m_pSerial = new CSerialDevice(&mInterrupt, FALSE, 0);     /* (without a number, the debug connector) */
#else
		m_pSerial = new CSerialDevice(&mInterrupt);
#endif
		if (!m_pSerial->Initialize(31250)) return false;
		m_LogOut.SetTarget(&mNullDevice);
	} else {
		m_pSerial = new CSerialDevice;
		if (!m_pSerial->Initialize(115200)) return false;
		m_LogOut.SetTarget(m_pSerial);
	}
	if (!sd) {
		m_Logger.Write("X16MetalCircle", LogError, "cannot mount the SD card");
#if RASPPI >= 5
		CX16Display *d = new CX16Display(2);              /* say so, at least */
		if (d->Initialize()) {
			d->SetPicture(FALSE, FALSE, FALSE);
			d->Clear(0xFF300000);
			d->Text(24, 24, "X16MetalCircle " X16METAL_VERSION, 0xFFFFFFFF, 0xFF300000, 2);
			d->Text(24, 64, "The SD card cannot be read / No se puede leer la tarjeta SD", 0xFFFFFFFF, 0xFF300000);
			d->Present();
		}
#endif
		return false;
	}
	if (!m_Console.Initialize())         return false;
	CGlueStdioInit(m_Console);
	return true;
}

/* ---- clock and heat ---------------------------------------------------------- */

void CKernel::SetClock(unsigned nMHz)
{
	CBcmPropertyTags Tags;
	TPropertyTagSetClockRate Tag;
	Tag.nClockId = CLOCK_ID_ARM;
	Tag.nRate = nMHz * 1000000;
	Tag.nSkipSettingTurbo = 0;
	Tags.GetTag(PROPTAG_SET_CLOCK_RATE, &Tag, sizeof Tag, 12);
	m_nMHz = m_Throttle.GetClockRate() / 1000000;
}

/* called on core 0 a hundred times per second (nTicks: 1/100 s) */
void CKernel::ClockAndHeat(unsigned nTicks)
{
	/* with the menu open the X16 is stopped: the minimum clock is enough. On leaving, back
	 * to what the program needed */
	bool bRest = machine_is_paused();
	bool bUpdating = m_Update.IsRunning();
	if (bRest != m_bResting || (bRest && bUpdating != m_bUpdating)) {
		m_bResting = bRest;
		m_bUpdating = bUpdating;
		SetClock(!bRest ? m_Governor.cur : bUpdating ? m_Governor.cap : m_Governor.min);
		m_pMenu->Info.mhz = m_nMHz;
	}
	unsigned nElapsed = nTicks - m_nTickLoad;
	bool bHurry = m_Settings.clock_mode == GOV_AUTO && m_Governor.cur < m_Governor.cap && nElapsed >= 2 && machine_is_late();
	if (nElapsed >= 20 || bHurry) {                         /* every 200 ms, or as soon as a frame is late: load and clock */
		m_nTickLoad = nTicks;
		uint32_t us, frames, late;
		machine_take_work(&us, &frames, &late);
		uint32_t idle[2] = { render_core_take_idle(0), render_core_take_idle(1) };
		if (!machine_is_paused()) {                         /* menu open: keep the last figures */
			bool warp = machine_warping();
			if (frames) {
				m_nLoad[0] = us / frames * 100 / 16800;
			}
			for (unsigned i = 0; i < 2; i++) {
				unsigned pct = idle[i] / (nElapsed * 100);  /* % of the interval */
				m_nLoad[i + 1] = pct >= 100 ? 0 : 100 - pct;
			}
			m_nLate += late;
			CNetStats::s_Frames.nLate += late;
			uint32_t under, over;
			audio_glitches(&under, &over);
			m_nUnder += under;
			m_nOver += over;
			if ((under || over) && !warp && frames && m_nGlitchLines < 200) {      /* when, exactly */
				size_t n = strlen(m_LogText);
				if (n < sizeof m_LogText - 1000) {
					m_nGlitchLines++;
					snprintf(m_LogText + n, sizeof m_LogText - n, "# %u.%u s: sound gaps %u, skips %u; late %u; %u MHz, machine %u %%, render %u %% %u %%\n",
					         nTicks / 100, nTicks / 10 % 10, (unsigned) under, (unsigned) over, (unsigned) late, m_nMHz,
					         m_nLoad[0], m_nLoad[1], m_nLoad[2]);
				}
			}
			unsigned load = m_nLoad[0];
			for (unsigned i = 1; i < 3; i++) {
				if (m_nLoad[i] > load) load = m_nLoad[i];
			}
			if (!late && !warp && machine_at_prompt()) {
				governor_relax(&m_Governor);
			}
			unsigned before = m_Governor.cur;
			unsigned f = governor_update(&m_Governor, m_Settings.clock_mode, load, late, warp);
			if (f != before) {
				SetClock(f);
			}
		} else {
			uint32_t under, over;
			audio_glitches(&under, &over);                  /* with the menu open there is no sound */
		}
	}
	if (nTicks - m_nTickTherm >= 200) {                     /* every 2 s: temperature */
		m_nTickTherm = nTicks;
		m_nTemp = m_Throttle.GetTemperature();
		if (m_nTemp) {
			unsigned cap = m_Governor.cap;
			governor_temperature(&m_Governor, m_nTemp, m_Settings.therm_limit);
			if (m_Governor.cap != cap) {
				m_Logger.Write("X16MetalCircle", LogNotice, "SoC at %u C: clock limit %u MHz", m_nTemp, m_Governor.cap);
			}
		}
		TMenuInfo *i = &m_pMenu->Info;
		i->temp = m_nTemp;
		i->mhz = m_nMHz;
		i->minMHz = m_Governor.min;
		i->maxMHz = m_Governor.max;
		i->hot = m_Governor.cap < m_Governor.max;
		i->refresh_us = framesync_on() ? (unsigned) (framesync_period_ns() / 1000) : 0;
		memcpy(i->load, m_nLoad, sizeof i->load);
	}
	if (m_Settings.therm_log && nTicks - m_nTickLog >= 1000) {  /* every 10 s: a line of the log */
		m_nTickLog = nTicks;
		LogHeat(nTicks / 100);
	}
}

/* SD:/x16/temp.csv: a line every 10 s, kept in memory and written in quiet moments */
void CKernel::LogHeat(unsigned nSeconds)
{
	CBcmPropertyTags Tags;
	TPropertyTagSimple Throttled;
	Throttled.nValue = 0xFFFF;
	if (!Tags.GetTag(PROPTAG_GET_THROTTLED, &Throttled, sizeof Throttled, 4)) {
		Throttled.nValue = 0;
	}
	uint32_t under = m_nUnder, over = m_nOver;
	m_nUnder = m_nOver = 0;
	size_t n = strlen(m_LogText);
	if (n > sizeof m_LogText - 200) {
		return;                           /* full: the X16 has had the card for a long time */
	}
	snprintf(m_LogText + n, sizeof m_LogText - n, "%u;%u;%u;%u;%u;%u;%u;%u;%s;%s;0x%X;%u;%u;%u;%u;%u;%u;%u;%u;%s;%d%s;%u;%u\n",
	         nSeconds, m_nTemp, m_nMHz, m_nLoad[0], m_nLoad[1], m_nLoad[2], m_nLate, m_pDisplay->Completed(),
	         machine_is_paused() ? "menu" : machine_warping() ? "warp" : "run",
	         m_Settings.clock_mode == GOV_AUTO ? "auto" : m_Settings.clock_mode == GOV_MIN ? "min" : "max",
	         (unsigned) Throttled.nValue, m_pDisplay->Repeated(), (unsigned) (framesync_period_ns() / 1000),
	         (unsigned) under, (unsigned) over, machine_take_dropped(), m_nPasses, m_nPassMax / 1000, m_nPassSlow / 1000,
	         !m_Net.IsRunning() ? "no" : m_Net.IsWiFi() ? "wifi" : "cable", m_nBootMode, m_Settings.int_scale ? "i" : "", (unsigned) render_core_take_copy(0), (unsigned) render_core_take_copy(1));
	m_nLate = 0;
	m_nPasses = m_nPassMax = m_nPassSlow = 0;
	/* Writing holds up this core, which also flips the pages: after a minute, wait
	 * for a moment when the picture hardly moves (10 minutes at most). */
	unsigned drawn = m_pDisplay->Completed() - m_nLogDrawn;
	m_nLogDrawn += drawn;
	if (plat_card_lent() || ++m_nLogRows < 6 || (drawn > 150 && !machine_is_paused() && m_nLogRows < 60)) {
		return;
	}
	m_nLogRows = 0;
	FIL File;
	UINT nWritten;
	if (f_open(&File, LOG_FILE, FA_WRITE | FA_OPEN_APPEND) == FR_OK) {
		if (f_size(&File) < 1024 * 1024) {
			f_write(&File, m_LogText, strlen(m_LogText), &nWritten);
		}
		f_close(&File);
	}
	m_LogText[0] = 0;
}

/* what the web page asked for (net/webserver.h), done here as the menu would */
void CKernel::WebRequest(void)
{
	CString Request;
	if (!WebTakeRequest(&Request)) {
		return;
	}
	if (m_Update.IsBusy()) {
		WebRequestDone(L("Se está actualizando: espera a que termine", "An update is being installed: wait until it ends"));
		return;
	}
	const char *r = Request;
	bool ok = true, leave = false;
	if (!strncmp(r, "!open=", 6)) {
		ok = m_pMenu->OpenFile(r + 6);
	} else if (!strcmp(r, "!eject")) {
		m_pMenu->Eject();
	} else if (!strcmp(r, "!reset")) {
		m_pMenu->ResetDone();
		machine_request_reset();
	} else if (!strcmp(r, "!reboot") || !strcmp(r, "!poweroff")) {
		leave = true;
	} else if (r[0] != '!') {
		m_pMenu->ApplyOptions(r);
	}
	WebRequestDone(ok ? "" : L("No se ha podido abrir", "It could not be opened"));
	if (leave) {                              /* the page's answer goes out first */
		unsigned start = CTimer::Get()->GetTicks();
		while (CTimer::Get()->GetTicks() - start < 100) {
			machine_service_io();
			m_pDisplay->Poll();
			m_Scheduler.Yield();
		}
		m_pMenu->Leave(!strcmp(r, "!poweroff"));
	}
}

/* the RS-232 port of the X16's serial card: a USB serial adapter, if there is one */
void CKernel::PollSerial(void)
{
	CUSBSerialDevice *p = (CUSBSerialDevice *) CDeviceNameService::Get()->GetDevice("utty1", FALSE);
	if (!p) {
		m_nSerialBaud = 0;
		while (serialcard_get(1) >= 0) { }
		return;
	}
	unsigned baud = serialcard_baud(1);
	if (!baud) {
		return;
	}
	if (baud != m_nSerialBaud) {
		m_nSerialBaud = baud;
		p->SetBaudRate(baud);
	}
	u8 b[64];
	unsigned n = 0;
	int c;
	while (n < sizeof b && (c = serialcard_get(1)) >= 0) b[n++] = (u8) c;
	if (n) p->Write(b, n);
	int k = serialcard_room(1) > sizeof b ? p->Read(b, sizeof b) : 0;
	for (int i = 0; i < k; i++) serialcard_put(1, b[i]);
}

/* once a second */
void CKernel::Housekeeping(void)
{
	m_nSeconds++;
	HostTimeUpdate();
	/* the X16's clock counts CPU cycles: it gains while following the display or loading fast */
	bool valid = HostTimeValid();
	if (valid && (!m_bTimeKnown || m_nSeconds % 60 == 5)) {
		uint8_t d[7];
		HostTimeGet(d);
		machine_set_rtc(d);
	}
	m_bTimeKnown = valid;
	m_Net.Process();
	if (m_Settings.upd_boot && !m_bUpdateAsked && m_Net.IsRunning()) {
		m_bUpdateAsked = true;
		m_Update.Check();                 /* a new version shows up in the menu */
	}
	static char text[LOGGER_BUFSIZE];         /* Circle keeps 16 KB of log: the web page has more */
	int n = m_Logger.Read(text, sizeof text, TRUE);
	if (n > 0) LogRing()->Append(text, (unsigned) n);
	CNetStats::s_Frames.nFrames = m_pDisplay->Completed();
#if RASPPI >= 5
	if (m_pHDMI) Pi5SoundClock(m_pDisplay->RefreshNs(), X16_HDMI_RATE);
	if (m_nSeconds == 15 && !plat_card_lent()) {     /* Circle's own log, to see what happened without a serial cable */
		static char all[32768];
		uint64_t next;
		bool lost;
		unsigned k = LogRing()->Read(0, all, sizeof all, &next, &lost);
		plat_fsave("SD:/x16/log.txt", all, k);
	}
#endif
	/* the settings that the X16 keeps itself (F9, screen mode...): two seconds after the last change */
	if (machine_take_nvram(m_NVRAM)) {
		m_nNVRAMAge = 1;
	} else if (m_nNVRAMAge && ++m_nNVRAMAge > 2) {
		m_nNVRAMAge = 0;
		plat_fsave(NVRAM_FILE, m_NVRAM, sizeof m_NVRAM);
	}
	if (m_nSeconds % 10 == 0) {
		machine_save_cart();
	}
}

CStdlibApp::TShutdownMode CKernel::Run(void)
{
	g_lang = m_Settings.lang;
	/* The first starts with a new HDMI mode: each time that one did not get to the
	 * question (hung, or switched off for lack of picture) the next one tries another way:
	 * 1 = as chosen, 2 = without the whole factor; then back to the old mode. */
	THdmiMark mark = { 0, 0, 0 };
	bool trying = HdmiMarkRead(&mark);
	if (trying && mark.tries >= 2) {
		m_Settings.hdmi_mode = mark.mode;
		m_Settings.int_scale = mark.int_scale;
		SettingsSave(&m_Settings, CFG_FILE);
		remove(HDMI_MARK);
		trying = false;
	} else if (trying && mark.tries == 1) {
		m_Settings.int_scale = 0;
	}
	/* make config.txt match the chosen video mode / audio output; if it had to change,
	 * reboot once so the firmware picks it up (a second pass finds nothing to change) */
	if (SettingsApplyBootConfig(&m_Settings)) {
		m_Logger.Write("X16MetalCircle", LogNotice, "config.txt updated, rebooting");
		return ShutdownReboot;
	}
#if RASPPI >= 5
	if (!trying) {                                   /* the Pi 5 is new here: x16/boot.txt says how far it got */
		plat_boot_log_start(true);
		plat_boot_log("--- X16MetalCircle " X16METAL_VERSION ", %s", CMachineInfo::Get()->GetMachineName());
	}
#endif
	if (trying) {
		mark.tries++;
		HdmiMarkWrite(&mark);
		plat_boot_log_start(mark.tries == 1);
		CMachineInfo *mi = CMachineInfo::Get();
		plat_boot_log("--- X16MetalCircle " X16METAL_VERSION ", %s, try %d", mi->GetMachineName(), mark.tries);
		plat_boot_log("clocks: ARM %u, core %u, card %u MHz", mi->GetClockRate(CLOCK_ID_ARM) / 1000000,
		              mi->GetClockRate(CLOCK_ID_CORE) / 1000000, mi->GetClockRate(CLOCK_ID_EMMC) / 1000000);
	}
	plat_boot_log("mode %d, sharp %d, whole scale %d", m_Settings.hdmi_mode, m_Settings.sharp, m_Settings.int_scale);
	m_pDisplay = new CX16Display(2, m_Settings.int_scale && m_Settings.hdmi_mode, m_Settings.fb_fast != 0);
	if (!m_pDisplay->Initialize()) {
		Fatal("frame buffer init failed");
		return ShutdownHalt;
	}
	m_pDisplay->SetPicture(m_Settings.video_mode, m_Settings.sharp != 0, m_Settings.int_scale);
	plat_boot_log("display ready");
	CX16Display *d = m_pDisplay;
	m_nBootMode = m_Settings.hdmi_mode;
	/* 640x480@60 is VIC 1; tell the monitor whether to show it as 4:3 or 16:9 */
	if (m_nBootMode == 0) m_Logger.Write("X16MetalCircle", LogNotice, "AVI InfoFrame aspect %s: %s", m_Settings.video_mode ? "16:9" : "4:3",
	               HdmiAspectApply(m_Settings.video_mode) ? "set" : "not available");

	if (!LoadRom()) {
		d->Clear(0xFF300000);
		d->Text(24, 24, L("Falta la ROM del X16", "No X16 ROM found"), 0xFFFFFFFF, 0xFF300000, 2);
		d->Text(24, 64, L("Copia rom.bin (la ROM del Commander X16, 512 KB) en la carpeta", "Copy rom.bin (the Commander X16 ROM, 512 KB) to"), 0xFFFFFFFF, 0xFF300000);
		d->Text(24, 80, L("x16 de la tarjeta SD y vuelve a encender.", "x16/rom.bin on the SD card, then power cycle."), 0xFFFFFFFF, 0xFF300000);
		d->Present();
		for (;;) {
			CTimer::SimpleMsDelay(1000);
		}
	}

	plat_boot_log("ROM: %u KB", m_nRomSize / 1024);
	machine_config_t cfg;
	memset(&cfg, 0, sizeof cfg);
	cfg.rom = m_pRom;
	cfg.rom_size = m_nRomSize;
	cfg.ram_banks = m_Settings.ram_banks;
	cfg.mhz = 8;
	cfg.renderers = 2;
	cfg.fast_load = m_Settings.fast_load;
	cfg.keymap = m_Settings.keymap;
	cfg.audio_rate = m_Settings.hdmi_audio ? X16_HDMI_RATE : X16_PWM_RATE;
	cfg.audio_buffers = 16;                              /* 85 ms, kept half full by audio_servo() */
	cfg.cpu816 = m_Settings.cpu816;
	cfg.midline = m_Settings.midline;
	cfg.ym_irq = m_Settings.ym_irq;
	if (plat_file *f = plat_fopen(NVRAM_FILE, false)) {
		if (plat_fread_at(f, 0, m_NVRAM, sizeof m_NVRAM) == sizeof m_NVRAM) {
			cfg.nvram = m_NVRAM;
		}
		plat_fclose(f);
	}
	midicard_configure((unsigned) m_Settings.midi_addr, m_Settings.midi_out, (unsigned) m_Settings.midi_volume);
	serialcard_configure((unsigned) m_Settings.ser_addr);
	machine_init(&cfg);
	machine_set_scanlines((unsigned) m_Settings.scanlines);
	audio_set_volume((unsigned) m_Settings.volume);
	if (m_Settings.cart[0] && !machine_insert_cart(m_Settings.cart)) {
		m_Logger.Write("X16MetalCircle", LogWarning, "cartridge %s not loaded", m_Settings.cart);
	}
	{
		size_t got = plat_reserve_big((size_t) m_Settings.cache_mb << 20);
		machine_set_cache_mb((unsigned) (got >> 20));
		m_Logger.Write("X16MetalCircle", LogNotice, "disk cache arena: %u MB", (unsigned) (got >> 20));
	}

	if (m_Settings.disk[0]) {
		machine_request_disk(m_Settings.disk);
	}

	plat_boot_log("X16 ready, starting the cores");
	m_pCores = new CX16Cores(CMemorySystem::Get());
	if (!m_pCores->Initialize()) {
		Fatal("cannot start the other CPU cores");
		return ShutdownHalt;
	}

	x16_idle_verdict();              /* decides whether idle cores may sleep in WFE */
	m_Logger.Write("X16MetalCircle", LogNotice, "idle mode: %s", x16_wfe_ok ? "WFE sleep" : "spin");

	plat_boot_log("cores running; USB");
	/* the X16 is running now; bring up USB and sound without delaying it */
#if !defined(X16_QEMU) || RASPPI != 4                     /* QEMU has no USB in its Pi 4 */
	if (!m_USB.Initialize()) {
		m_Logger.Write("X16MetalCircle", LogWarning, "USB init failed");
	}
#endif
	plat_boot_log("USB ready");
	m_pInput = new CX16Input(&m_USB, &m_Settings);
	m_pMenu = new CX16Menu(d, m_pInput, &m_Settings, CFG_FILE);
	WebSetMenu(m_pMenu, &m_Settings);
	m_Update.Init();
	m_Exclusions.Load();
	m_pMenu->Info.boot_mode = m_nBootMode;
	HostTimeZone(m_Settings.tz, m_Settings.dst);

#ifndef X16_QEMU                                         /* QEMU emulates neither PWM nor HDMI sound */
	bool pwm = !m_Settings.hdmi_audio;
	if (m_Settings.hdmi_audio) {
		m_pHDMI = new CX16HDMISound(&mInterrupt);
		if (m_pHDMI->Start()) {
			m_Logger.Write("X16MetalCircle", LogNotice, "HDMI audio started");
		} else {
#if RASPPI >= 5
			m_Logger.Write("X16MetalCircle", LogWarning, "HDMI audio failed to start");     /* (no jack to go to) */
#else
			m_Logger.Write("X16MetalCircle", LogWarning, "HDMI audio failed to start, using the 3.5 mm jack");
			pwm = true;                  /* audio rate differs; the jack still works at 48000 Hz */
#endif
		}
	}
	if (pwm) {
		m_pPWM = new CX16PWMSound(&mInterrupt, X16_PWM_RATE);
		m_pPWM->Start();
	}
#endif

	plat_boot_log("sound ready");
	m_MIDI.Start(&m_Settings, m_Settings.midi_out == MIDI_TO_GPIO14 ? m_pSerial : 0);
	m_Net.Start();
	new CModem(&m_Settings);
	if (m_Settings.sync_video) {
		plat_boot_log("measuring the refresh");
		d->SyncToDisplay();
	}
#if RASPPI >= 5
	else {
		d->SyncToDisplay();                  /* the clock of the sound comes from it */
		d->SyncOff();
	}
	plat_boot_log("HDMI %d, refresh %u ns", Pi5OnHDMI1() ? 1 : 0, d->RefreshNs());
	if (Pi5OnHDMI1()) m_Logger.Write("X16MetalCircle", LogWarning, "the display is on HDMI 1: the sound only comes out of HDMI 0");
	Pi5SoundClock(d->RefreshNs(), X16_HDMI_RATE);
#endif
	plat_boot_log("refresh %u us; clock", (unsigned) (framesync_period_ns() / 1000));
	governor_init(&m_Governor, m_Throttle.GetMinClockRate() / 1000000, m_Throttle.GetMaxClockRate() / 1000000);
	SetClock(m_Governor.cur);
	m_nTemp = m_Throttle.GetTemperature();
	m_Logger.Write("X16MetalCircle", LogNotice, "ARM clock %u-%u MHz, now %u MHz, SoC at %u C",
	               m_Governor.min, m_Governor.max, m_nMHz, m_nTemp);
	snprintf(m_LogText, sizeof m_LogText,
	         "# X16MetalCircle " X16METAL_VERSION ", Pi %u, clock %u-%u MHz, limit %u C, a frame is copied in %u us (%u in device memory)\n"
	         "seconds;temp C;MHz;machine %%;render0 %%;render1 %%;late frames;frames drawn;state;clock mode;throttled;repeated frames;frame us;sound gaps;sound skips;not drawn;core 0 passes;longest ms;ms in slow passes;net;HDMI;copy0 us;copy1 us\n",
	         (unsigned) RASPPI, m_Governor.min, m_Governor.max, m_Settings.therm_limit, d->CopyTime(1), d->CopyTime(0));

	if (trying) {
		m_pMenu->ConfirmDisplay(mark.mode, mark.int_scale);
		plat_boot_log("asking whether it can be seen");
		plat_boot_log_end();
	} else if (m_Update.GetUnfinished()[0]) {
		m_pMenu->UpdateUnfinished();
	}
#if RASPPI >= 5
	plat_boot_log("running");
	plat_boot_log_end();
#endif
	unsigned tickPoll = CTimer::Get()->GetTicks(), tickAspect = tickPoll;
	m_nTickLoad = m_nTickTherm = m_nTickLog = tickPoll;
	u64 nPassStart = plat_micros();
	for (;;) {
		{                                    /* how long this core takes to go round: it flips the pages */
			u64 t = plat_micros();
			unsigned us = (unsigned) (t - nPassStart);
			nPassStart = t;
			m_nPasses++;
			if (us > m_nPassMax) m_nPassMax = us;
			if (us > 5000) m_nPassSlow += us;
		}
		bool did = machine_service_io();
		d->Poll();                                           /* show finished frames at once */
		m_MIDI.Poll();
		m_Scheduler.Yield();                                 /* the other tasks: network, sounds */
		unsigned now = CTimer::Get()->GetTicks();            /* 100 ticks per second */
		if (now == tickPoll) {                               /* the rest, 100 times per second is plenty */
			if (!did) {
				if (x16_wfe_ok) {
					asm volatile("wfe");     /* interrupts, the event stream or SEV wake us */
				} else {
					CTimer::SimpleusDelay(200);
				}
			}
			continue;
		}
		tickPoll = now;
		if (now - tickAspect >= 100) {                       /* once a second: keep the aspect bits in the InfoFrame */
			tickAspect = now;
			if (m_nBootMode == 0) HdmiAspectApply(m_Settings.video_mode);
			Housekeeping();
		}
		d->SyncPoll();
		ClockAndHeat(now);
		m_pInput->Poll();
		m_MIDI.PollDevices();
		PollSerial();
		if (m_pInput->MenuToggleRequested()) {
			if (m_Update.IsBusy()) {
				/* it has to end first */
			} else if (m_pMenu->IsOpen()) {
				m_pMenu->Close();
			} else {
				m_pMenu->Open();
			}
		}
		WebRequest();
		m_pMenu->Info.version = L(X16METAL_VERSION_ES, X16METAL_VERSION);
		if (m_pMenu->Step()) {
			machine_save_cart();
			if (plat_card_lent()) {               /* take the card back first */
				machine_request_disk("");
				for (unsigned i = 0; i < 200 && plat_card_lent(); i++) {
					machine_service_io();
					CTimer::SimpleMsDelay(1);
				}
			}
			machine_flush_disk();
			if (m_pMenu->PowerOff()) {
				d->ShowMenu(TRUE);
				d->Clear(0xFF101830);
				d->Text(24, 200, L("Ya puedes desenchufar la Raspberry", "You can unplug the Raspberry now"), 0xFFFFD040, 0xFF101830, 2);
				d->Text(24, 250, L("Todo está guardado. Para encenderla otra vez, desenchúfala y", "Everything is saved. To start it again, unplug it and"), 0xFFE0E0E0, 0xFF101830);
				d->Text(24, 270, L("vuelve a enchufarla.", "plug it in."), 0xFFE0E0E0, 0xFF101830);
				d->Present();
				f_mount(0, "SD:", 0);
				return ShutdownHalt;
			}
			m_pMenu->MarkDisplay();       /* (while the X16 had the card it could not be written) */
			SettingsApplyBootConfig(&m_Settings);
			return ShutdownReboot;
		}
	}
}
