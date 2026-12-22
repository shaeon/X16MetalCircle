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
 * License: GPL-3.0-or-later (part of x16metal)
 */
#include "kernel.h"
#include <circle/startup.h>
#include <string.h>
#include <stdio.h>

extern "C" {
#include "machine.h"
#include "platform.h"
#include "idle.h"
#include "hdmi_aspect.h"
size_t plat_reserve_big(size_t bytes);
}

#define CFG_DIR   "SD:/x16"
#define CFG_FILE  "SD:/x16/x16.cfg"
#define ROM_FILE  "SD:/x16/rom.bin"
#define ROM_SIZE  (512 * 1024)

extern "C" {
extern const unsigned char x16_rom_start[];   /* roms.S */
extern const unsigned char x16_rom_end[];
}

void CX16Cores::Run(unsigned nCore)
{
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
:	CStdlibApp("x16metal"),
	m_Timer(&mInterrupt),
	m_Logger(LogNotice, &m_Timer),
	m_USB(&mInterrupt, &m_Timer, TRUE),
	m_EMMC(&mInterrupt, &m_Timer, &mActLED),
	m_Console(&mNullDevice, &m_Serial),
	m_Throttle(CPUSpeedMaximum),
	m_pDisplay(0),
	m_pInput(0), m_pMenu(0), m_pCores(0), m_pPWM(0), m_pHDMI(0), m_pRom(0), m_nRomSize(0)
{
	mActLED.Blink(2);
	SettingsDefaults(&m_Settings);
}

void CKernel::Fatal(const char *msg)
{
	m_Logger.Write("x16metal", LogError, "%s", msg);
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
			m_Logger.Write("x16metal", LogNotice, "ROM: %s (%u KB)", ROM_FILE, m_nRomSize / 1024);
			return true;
		}
	}
	unsigned n = (unsigned) (x16_rom_end - x16_rom_start);
	if (n >= 16384) {
		memcpy(m_pRom, x16_rom_start, n > ROM_SIZE ? ROM_SIZE : n);
		m_nRomSize = n;
		m_Logger.Write("x16metal", LogNotice, "ROM: built-in (%u KB)", n / 1024);
		return true;
	}
	return false;
}

bool CKernel::Initialize(void)
{
	if (!CStdlibApp::Initialize())       return false;      /* interrupts */
	if (!m_Serial.Initialize(115200))    return false;
	if (!m_Logger.Initialize(&m_Serial)) return false;
	if (!m_Timer.Initialize())           return false;
	if (!m_EMMC.Initialize())            return false;
	if (f_mount(&m_FileSystem, "SD:", 1) != FR_OK) {
		m_Logger.Write("x16metal", LogError, "cannot mount the SD card");
		return false;
	}
	if (!m_Console.Initialize())         return false;
	CGlueStdioInit(m_Console);

	f_mkdir(CFG_DIR);
	SettingsLoad(&m_Settings, CFG_FILE);
	return true;
}

CStdlibApp::TShutdownMode CKernel::Run(void)
{
	/* make config.txt match the chosen video mode / audio output; if it had to change,
	 * reboot once so the firmware picks it up (a second pass finds nothing to change) */
	if (SettingsApplyBootConfig(&m_Settings)) {
		m_Logger.Write("x16metal", LogNotice, "config.txt updated, rebooting");
		return ShutdownReboot;
	}
	m_pDisplay = new CX16Display(2);
	if (!m_pDisplay->Initialize()) {
		Fatal("frame buffer init failed");
		return ShutdownHalt;
	}
	CX16Display *d = m_pDisplay;
	/* 640x480@60 is VIC 1; tell the monitor whether to show it as 4:3 or 16:9 */
	m_Logger.Write("x16metal", LogNotice, "AVI InfoFrame aspect %s: %s", m_Settings.video_mode ? "16:9" : "4:3",
	               HdmiAspectApply(m_Settings.video_mode) ? "set" : "not available");

	if (!LoadRom()) {
		d->Clear(0xFF300000);
		d->Text(24, 24, "No X16 ROM found.", 0xFFFFFFFF, 0xFF300000, 2);
		d->Text(24, 64, "Copy rom.bin (the Commander X16 ROM, 512 KB) to", 0xFFFFFFFF, 0xFF300000);
		d->Text(24, 80, "x16/rom.bin on the SD card, then power cycle.", 0xFFFFFFFF, 0xFF300000);
		d->Present();
		for (;;) {
			CTimer::SimpleMsDelay(1000);
		}
	}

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
	cfg.audio_buffers = 8;
	machine_init(&cfg);
	{
		size_t got = plat_reserve_big((size_t) m_Settings.cache_mb << 20);
		machine_set_cache_mb((unsigned) (got >> 20));
		m_Logger.Write("x16metal", LogNotice, "disk cache arena: %u MB", (unsigned) (got >> 20));
	}

	if (m_Settings.disk[0]) {
		machine_request_disk(m_Settings.disk);
	}

	m_pCores = new CX16Cores(CMemorySystem::Get());
	if (!m_pCores->Initialize()) {
		Fatal("cannot start the other CPU cores");
		return ShutdownHalt;
	}

	x16_idle_verdict();              /* decides whether idle cores may sleep in WFE */
	m_Logger.Write("x16metal", LogNotice, "idle mode: %s", x16_wfe_ok ? "WFE sleep" : "spin");

	/* the X16 is running now; bring up USB and sound without delaying it */
	if (!m_USB.Initialize()) {
		m_Logger.Write("x16metal", LogWarning, "USB init failed");
	}
	m_pInput = new CX16Input(&m_USB);
	m_pMenu = new CX16Menu(d, m_pInput, &m_Settings, CFG_FILE);

	bool pwm = !m_Settings.hdmi_audio;
	if (m_Settings.hdmi_audio) {
		m_pHDMI = new CX16HDMISound(&mInterrupt);
		if (m_pHDMI->Start()) {
			m_Logger.Write("x16metal", LogNotice, "HDMI audio started");
		} else {
			m_Logger.Write("x16metal", LogWarning, "HDMI audio failed to start, using the 3.5 mm jack");
			pwm = true;                  /* audio rate differs; the jack still works at 48000 Hz */
		}
	}
	if (pwm) {
		m_pPWM = new CX16PWMSound(&mInterrupt, X16_PWM_RATE);
		m_pPWM->Start();
	}

	bool throttled = false;
	unsigned tickAspect = CTimer::Get()->GetTicks(), tickTherm = tickAspect;
	for (;;) {
		bool did = machine_service_io();
		unsigned now = CTimer::Get()->GetTicks();            /* 100 ticks per second */
		if (now - tickAspect >= 100) {                       /* once a second: keep the aspect bits in the InfoFrame */
			tickAspect = now;
			HdmiAspectApply(m_Settings.video_mode);
		}
		if (now - tickTherm >= 200) {                        /* every 2 s: temperature guard */
			tickTherm = now;
			unsigned lim = m_Settings.therm_limit;
			unsigned t = m_Throttle.GetTemperature();
			if (!lim && throttled) {
				m_Throttle.SetSpeed(CPUSpeedMaximum, FALSE);
				throttled = false;
			} else if (lim && t) {
				if (!throttled && t >= lim) {
					m_Throttle.SetSpeed(CPUSpeedLow, FALSE);
					throttled = true;
					m_Logger.Write("x16metal", LogWarning, "SoC at %u C: CPU slowed down", t);
				} else if (throttled && t + 5 <= lim) {
					m_Throttle.SetSpeed(CPUSpeedMaximum, FALSE);
					throttled = false;
					m_Logger.Write("x16metal", LogNotice, "SoC at %u C: full speed again", t);
				}
			}
			m_pMenu->SetThermalInfo(t, m_Throttle.GetClockRate() / 1000000, throttled);
		}
		d->Poll();
		m_pInput->Poll();
		if (m_pInput->MenuToggleRequested()) {
			if (m_pMenu->IsOpen()) {
				m_pMenu->Close();
			} else {
				m_pMenu->Open();
			}
		}
		if (m_pMenu->Step()) {
			return ShutdownReboot;
		}
		if (!did) {
			if (x16_wfe_ok) {
				asm volatile("wfe");     /* interrupts, the event stream or SEV wake us */
			} else {
				CTimer::SimpleusDelay(200);
			}
		}
	}
}
