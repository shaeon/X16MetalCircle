/*
 * menu.cpp - text menu drawn on the 4th frame-buffer page (core 0).
 *
 * The emulated machine is paused while the menu is open.  File choices call
 * machine_request_disk() / machine_request_prg(); both run their SD card work
 * on this core (see machine.c).
 *
 * License: GPL-3.0-or-later (part of x16metal)
 */
#include "menu.h"
#include "hdmi_aspect.h"
#include <fatfs/ff.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <strings.h>
extern "C" {
#include "machine.h"
}

#define MAX_ENTRIES 1024
#define ROWS 19

static const u32 C_BG = 0xFF101830, C_FG = 0xFFE0E0E0, C_SEL = 0xFF3060C0, C_HI = 0xFFFFD040,
                 C_DIM = 0xFF8090A0, C_TITLE = 0xFF204080;

static const char *MAIN_ITEMS[] = {
	"Resume", "Load disk image (.IMG)...", "Load PRG file...", "Eject disk image",
	"Reset X16", "Settings", "Apply settings and reboot Pi"
};
enum { M_RESUME, M_IMG, M_PRG, M_EJECT, M_RESET, M_SETTINGS, M_REBOOT, M_COUNT };

enum { S_FAST, S_RUN, S_AUDIO, S_VIDEO, S_SYNC, S_RAM, S_KEYMAP, S_CACHE, S_CLOCK, S_THERM, S_LOG, S_REBOOT, S_BACK, S_COUNT };

CX16Menu::CX16Menu(CX16Display *d, CX16Input *i, TSettings *s, const char *cfg)
:	m_pDisplay(d), m_pInput(i), m_pSet(s), m_pCfg(cfg),
	m_bOpen(FALSE), m_bDirty(FALSE), m_bReboot(FALSE), m_bPending(FALSE), m_nTemp(0), m_nMhz(0), m_bThrottled(false), m_nAspectOk(-1), m_Screen(ScrMain), m_nSel(0), m_nTop(0),
	m_Browse(BrowseImage), m_pEntries(0), m_nEntries(0)
{
	m_Status[0] = 0;
	m_nLoad[0] = m_nLoad[1] = m_nLoad[2] = 0;
	m_Dir[0] = 0;
}

void CX16Menu::Open(void)
{
	machine_request_pause(true);
	while (!machine_is_paused()) {          /* the machine acknowledges at a frame boundary */
		machine_service_io();               /* it may be waiting for data from the SD card */
		m_pDisplay->Poll();                 /* keep frames flowing so the renderers cannot block it */
		asm volatile("yield");
	}
	m_bOpen = TRUE;
	m_Screen = ScrMain;
	m_nSel = 0;
	m_pInput->SetMenuMode(TRUE);
	m_pDisplay->ShowMenu(TRUE);
	m_bDirty = TRUE;
}

void CX16Menu::Close(void)
{
	m_bOpen = FALSE;
	m_pInput->SetMenuMode(FALSE);
	free(m_pEntries);
	m_pEntries = 0;
	m_pDisplay->ShowMenu(FALSE);
	machine_request_pause(false);
}

void CX16Menu::Status(const char *msg)
{
	strncpy(m_Status, msg, sizeof m_Status - 1);
	m_Status[sizeof m_Status - 1] = 0;
	m_bDirty = TRUE;
}

/* ------------------------------------------------------------------ */

static bool has_ext(const char *name, const char *ext)
{
	size_t n = strlen(name), e = strlen(ext);
	return n > e && strcasecmp(name + n - e, ext) == 0;
}

void CX16Menu::ReadDir(void)
{
	free(m_pEntries);
	m_pEntries = (TEntry *) calloc(MAX_ENTRIES, sizeof(TEntry));
	m_nEntries = 0;
	if (!m_pEntries) {
		return;
	}
	if (m_Dir[strlen(m_Dir) - 1] != ':' && strlen(m_Dir) > 4) {
		/* not the drive root: offer ".." */
		strcpy(m_pEntries[m_nEntries].name, "..");
		m_pEntries[m_nEntries++].dir = true;
	}
	DIR dir;
	FILINFO fi;
	if (f_opendir(&dir, m_Dir) != FR_OK) {
		Status("Cannot open folder");
		return;
	}
	int first_file = m_nEntries;
	while (f_readdir(&dir, &fi) == FR_OK && fi.fname[0] && m_nEntries < MAX_ENTRIES) {
		if (fi.fattrib & (AM_HID | AM_SYS)) continue;
		bool dir_ = fi.fattrib & AM_DIR;
		if (!dir_) {
			if (m_Browse == BrowseImage ? !(has_ext(fi.fname, ".img") || has_ext(fi.fname, ".iso")
			                                || has_ext(fi.fname, ".sdcard") || has_ext(fi.fname, ".bin"))
			                            : !has_ext(fi.fname, ".prg")) {
				continue;
			}
		}
		TEntry *e = &m_pEntries[m_nEntries++];
		strncpy(e->name, fi.fname, sizeof e->name - 1);
		e->dir = dir_;
		e->size = (unsigned long) fi.fsize;
	}
	f_closedir(&dir);
	/* directories first, then names, case-insensitive (simple insertion sort; <=1024 entries) */
	for (int i = first_file + 1; i < m_nEntries; i++) {
		TEntry t = m_pEntries[i];
		int j = i - 1;
		while (j >= first_file &&
		       ((m_pEntries[j].dir < t.dir) ||
		        (m_pEntries[j].dir == t.dir && strcasecmp(m_pEntries[j].name, t.name) > 0))) {
			m_pEntries[j + 1] = m_pEntries[j];
			j--;
		}
		m_pEntries[j + 1] = t;
	}
	m_nSel = 0;
	m_nTop = 0;
}

void CX16Menu::StartBrowse(TBrowse what)
{
	m_Browse = what;
	strncpy(m_Dir, what == BrowseImage ? m_pSet->img_dir : m_pSet->prg_dir, sizeof m_Dir - 1);
	if (!m_Dir[0]) strcpy(m_Dir, "SD:/");
	m_Screen = ScrBrowse;
	ReadDir();
	if (m_nEntries == 0) {                    /* folder gone: fall back to the root */
		strcpy(m_Dir, "SD:/");
		ReadDir();
	}
	m_bDirty = TRUE;
}

void CX16Menu::GoUp(void)
{
	char *slash = strrchr(m_Dir, '/');
	if (slash && slash > m_Dir + 3) {
		*slash = 0;
	} else {
		strcpy(m_Dir, "SD:/");
	}
	ReadDir();
}

void CX16Menu::ActivateBrowse(void)
{
	if (m_nSel < 0 || m_nSel >= m_nEntries) return;
	TEntry *e = &m_pEntries[m_nSel];
	if (e->dir) {
		if (!strcmp(e->name, "..")) {
			GoUp();
		} else {
			size_t n = strlen(m_Dir);
			if (n && m_Dir[n - 1] != '/') strncat(m_Dir, "/", sizeof m_Dir - n - 1);
			strncat(m_Dir, e->name, sizeof m_Dir - strlen(m_Dir) - 1);
			ReadDir();
		}
		m_bDirty = TRUE;
		return;
	}
	char path[300];
	size_t n = strlen(m_Dir);
	snprintf(path, sizeof path, "%s%s%s", m_Dir, (n && m_Dir[n - 1] == '/') ? "" : "/", e->name);
	if (m_Browse == BrowseImage) {
		strncpy(m_pSet->img_dir, m_Dir, sizeof m_pSet->img_dir - 1);
		strncpy(m_pSet->disk, path, sizeof m_pSet->disk - 1);
		SettingsSave(m_pSet, m_pCfg);
		machine_request_disk(path);      /* resets the X16 on the new card */
	} else {
		strncpy(m_pSet->prg_dir, m_Dir, sizeof m_pSet->prg_dir - 1);
		SettingsSave(m_pSet, m_pCfg);
		machine_request_prg(path, m_pSet->run_prg);
	}
	Close();
}

void CX16Menu::Activate(void)
{
	if (m_Screen == ScrMain) {
		switch (m_nSel) {
		case M_RESUME: Close(); break;
		case M_IMG: StartBrowse(BrowseImage); break;
		case M_PRG: StartBrowse(BrowsePrg); break;
		case M_EJECT:
			m_pSet->disk[0] = 0;
			SettingsSave(m_pSet, m_pCfg);
			machine_request_disk("");
			Status("Disk image ejected");
			break;
		case M_RESET: machine_request_reset(); Close(); break;
		case M_SETTINGS: m_Screen = ScrSettings; m_nSel = 0; m_bDirty = TRUE; break;
		case M_REBOOT:
			SettingsApplyBootConfig(m_pSet);        /* HDMI mode / audio lines in config.txt */
			SettingsSave(m_pSet, m_pCfg);
			m_bReboot = TRUE;
			break;
		}
	} else if (m_Screen == ScrSettings) {
		switch (m_nSel) {
		case S_FAST: m_pSet->fast_load = !m_pSet->fast_load; machine_set_fast_load(m_pSet->fast_load); break;
		case S_RUN: m_pSet->run_prg = !m_pSet->run_prg; break;
		case S_AUDIO: m_pSet->hdmi_audio = !m_pSet->hdmi_audio; m_bPending = TRUE; break;
		case S_VIDEO:                          /* same 640x480 picture; only the InfoFrame flag changes, no reboot */
			m_pSet->video_mode = m_pSet->video_mode ? 0 : 1;
			m_nAspectOk = HdmiAspectApply(m_pSet->video_mode);
			break;
		case S_RAM: m_pSet->ram_banks = m_pSet->ram_banks >= 256 ? 64 : m_pSet->ram_banks * 2; m_bPending = TRUE; break;
		case S_KEYMAP: m_pSet->keymap = (m_pSet->keymap + 1) % 28; m_bPending = TRUE; break;
		case S_CACHE: m_pSet->cache_mb = m_pSet->cache_mb >= 512 ? 64 : m_pSet->cache_mb * 2; m_bPending = TRUE; break;
		case S_CLOCK: m_pSet->clock_mode = (m_pSet->clock_mode + 1) % 3; break;
		case S_SYNC:
			m_pSet->sync_video = !m_pSet->sync_video;
			if (m_pSet->sync_video) m_pDisplay->SyncToDisplay(); else m_pDisplay->SyncOff();
			break;
		case S_LOG: m_pSet->therm_log = !m_pSet->therm_log; break;
		case S_THERM:
			m_pSet->therm_limit = m_pSet->therm_limit == 0 ? 65 : m_pSet->therm_limit >= 80 ? 0 : m_pSet->therm_limit + 5;
			break;
		case S_REBOOT:
			SettingsApplyBootConfig(m_pSet);
			SettingsSave(m_pSet, m_pCfg);
			m_bReboot = TRUE;
			break;
		case S_BACK: SettingsSave(m_pSet, m_pCfg); m_Screen = ScrMain; m_nSel = M_SETTINGS; break;
		}
		m_bDirty = TRUE;
	} else {
		ActivateBrowse();
	}
}

void CX16Menu::SetThermalInfo(unsigned tempC, unsigned mhz, bool throttled, const unsigned load[3])
{
	m_nTemp = tempC;
	m_nMhz = mhz;
	m_bThrottled = throttled;
	for (int i = 0; i < 3; i++) m_nLoad[i] = load[i];
}

boolean CX16Menu::Step(void)
{
	if (!m_bOpen) {
		return FALSE;
	}
	TNavKey k;
	while ((k = m_pInput->GetNav()) != NavNone) {
		int count = m_Screen == ScrMain ? M_COUNT : m_Screen == ScrSettings ? S_COUNT : m_nEntries;
		switch (k) {
		case NavUp: if (m_nSel > 0) m_nSel--; break;
		case NavDown: if (m_nSel + 1 < count) m_nSel++; break;
		case NavPageUp: m_nSel = m_nSel > ROWS ? m_nSel - ROWS : 0; break;
		case NavPageDown: m_nSel = m_nSel + ROWS < count ? m_nSel + ROWS : (count ? count - 1 : 0); break;
		case NavEnter: case NavRight: Activate(); break;
		case NavLeft: case NavBack:
			if (m_Screen == ScrBrowse && k == NavLeft) { GoUp(); }
			else if (m_Screen == ScrMain) { Close(); return m_bReboot; }
			else { if (m_Screen == ScrSettings) SettingsSave(m_pSet, m_pCfg); m_Screen = ScrMain; m_nSel = 0; }
			break;
		default: break;
		}
		if (!m_bOpen) {
			return m_bReboot;
		}
		if (m_nSel < m_nTop) m_nTop = m_nSel;
		if (m_nSel >= m_nTop + ROWS) m_nTop = m_nSel - ROWS + 1;
		m_bDirty = TRUE;
	}
	if (m_bDirty && m_bOpen) {
		Draw();
		m_bDirty = FALSE;
	}
	return m_bReboot;
}

/* ------------------------------------------------------------------ */

void CX16Menu::DrawHeader(const char *title)
{
	m_pDisplay->Clear(C_BG);
	m_pDisplay->FillRect(0, 0, CX16Display::W, 40, C_TITLE);
	m_pDisplay->Text(16, 4, "Commander X16 bare metal", C_HI, C_TITLE, 2);
	m_pDisplay->Text(16, 50, title, C_FG, C_BG);
}

void CX16Menu::Draw(void)
{
	if (m_Screen == ScrMain) DrawMain();
	else if (m_Screen == ScrBrowse) DrawBrowser();
	else DrawSettings();
	m_pDisplay->Text(16, CX16Display::H - 20, m_Status, C_HI, C_BG);
	m_pDisplay->Present();
}

void CX16Menu::DrawMain(void)
{
	DrawHeader("Menu");
	for (int i = 0; i < M_COUNT; i++) {
		u32 bg = i == m_nSel ? C_SEL : C_BG;
		m_pDisplay->FillRect(12, 90 + i * 24, 616, 22, bg);
		m_pDisplay->Text(20, 93 + i * 24, MAIN_ITEMS[i], C_FG, bg);
	}
	char line[256];
	snprintf(line, sizeof line, "Disk: %s", m_pSet->disk[0] ? m_pSet->disk : "(none)");
	m_pDisplay->Text(16, 300, line, C_DIM, C_BG);
	if (machine_disk_attached()) {
		snprintf(line, sizeof line, "Disk cache loaded: %u%%", machine_disk_cache_percent());
		m_pDisplay->Text(16, 316, line, C_DIM, C_BG);
	}
	snprintf(line, sizeof line, "X16 core load %u%%  frames %llu  shown %u  renderers %s  stalls %llu  PC $%04X",
	         machine_load_pct(), (unsigned long long) machine_frames(), m_pDisplay->Completed(),
	         machine_has_renderers() ? "on" : "OFF", (unsigned long long) machine_journal_stalls(), machine_pc());
	m_pDisplay->Text(16, 336, line, C_DIM, C_BG);
	if (m_nTemp) {
		snprintf(line, sizeof line, "SoC %u C   ARM clock %u MHz   Load: machine %u%%, video %u%% %u%%%s", m_nTemp, m_nMhz,
		         m_nLoad[0], m_nLoad[1], m_nLoad[2], m_bThrottled ? "   HOT" : "");
		m_pDisplay->Text(16, 352, line, C_DIM, C_BG);
	}
	m_pDisplay->Text(16, 380, "Up/Down: move   Enter: select   Esc: back   F12: close menu", C_DIM, C_BG);
	m_pDisplay->Text(16, 396, "Gamepad: D-pad / A / B.  Start+Select opens the menu.", C_DIM, C_BG);
}

void CX16Menu::DrawBrowser(void)
{
	DrawHeader(m_Browse == BrowseImage ? "Select disk image" : "Select PRG to load");
	m_pDisplay->Text(16, 76, m_Dir, C_DIM, C_BG);
	for (int r = 0; r < ROWS && m_nTop + r < m_nEntries; r++) {
		int i = m_nTop + r;
		u32 bg = i == m_nSel ? C_SEL : C_BG;
		int y = 96 + r * 18;
		m_pDisplay->FillRect(12, y, 616, 18, bg);
		char name[70];
		snprintf(name, sizeof name, "%s%s", m_pEntries[i].dir ? "[" : "", m_pEntries[i].name);
		if (m_pEntries[i].dir) strcat(name, "]");
		m_pDisplay->Text(20, y + 1, name, m_pEntries[i].dir ? C_HI : C_FG, bg);
		if (!m_pEntries[i].dir) {
			char sz[24];
			snprintf(sz, sizeof sz, "%lu K", (m_pEntries[i].size + 1023) / 1024);
			m_pDisplay->Text(540, y + 1, sz, C_DIM, bg);
		}
	}
	if (m_nEntries == 0) {
		m_pDisplay->Text(20, 100, "(no matching files here)", C_DIM, C_BG);
	}
}

void CX16Menu::DrawSettings(void)
{
	DrawHeader("Settings");
	char v[S_COUNT][80];
	snprintf(v[S_FAST], 80, "Fast loading (warp while disk busy): %s", m_pSet->fast_load ? "ON" : "off");
	snprintf(v[S_RUN], 80, "RUN program after loading a PRG:     %s", m_pSet->run_prg ? "ON" : "off");
	snprintf(v[S_AUDIO], 80, "Audio output (after reboot):         %s", m_pSet->hdmi_audio ? "HDMI" : "3.5mm jack");
	snprintf(v[S_VIDEO], 80, "Video 640x480 60Hz, aspect (now):       %s", m_pSet->video_mode ? "16:9" : "4:3");
	snprintf(v[S_RAM], 80, "Banked RAM (after reboot):           %u KB", m_pSet->ram_banks * 8);
	snprintf(v[S_KEYMAP], 80, "Keyboard layout number (reboot):    %u", m_pSet->keymap);
	snprintf(v[S_CACHE], 80, "Disk RAM cache (after reboot):       %u MB", m_pSet->cache_mb);
	if (m_pSet->therm_limit) snprintf(v[S_THERM], 80, "Temperature limit (CPU slows down):    %u C", m_pSet->therm_limit);
	else snprintf(v[S_THERM], 80, "Temperature limit (CPU slows down):    off");
	snprintf(v[S_CLOCK], 80, "ARM clock:                           %s", m_pSet->clock_mode == 0 ? "automatic" : m_pSet->clock_mode == 1 ? "minimum" : "maximum");
	snprintf(v[S_SYNC], 80, "Speed:                               %s", m_pSet->sync_video ? "follow the display (smooth)" : "exact (59.52 Hz)");
	snprintf(v[S_LOG], 80, "Temperature log (x16/temp.csv):      %s", m_pSet->therm_log ? "ON" : "off");
	snprintf(v[S_REBOOT], 80, m_bPending ? ">> REBOOT NOW to apply the changes <<" : "Reboot Pi now");
	snprintf(v[S_BACK], 80, "Back");
	for (int i = 0; i < S_COUNT; i++) {
		u32 bg = i == m_nSel ? C_SEL : C_BG;
		m_pDisplay->FillRect(12, 90 + i * 24, 616, 22, bg);
		m_pDisplay->Text(20, 93 + i * 24, v[i], C_FG, bg);
	}
	char info[96];
	snprintf(info, sizeof info, "HDMI AVI InfoFrame: VIC=1  M1M0=%s  %s", m_pSet->video_mode ? "10 (16:9)" : "01 (4:3)",
	         m_nAspectOk < 0 ? "" : m_nAspectOk ? "applied" : "NOT available (DVI mode?)");
	m_pDisplay->Text(20, 93 + S_COUNT * 24 + 6, info, C_DIM, C_BG);
}
