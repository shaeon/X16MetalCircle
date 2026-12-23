/* menu.h - the in-emulator menu: pages of settings, file browser, pads, network */
#ifndef X16METAL_MENU_H
#define X16METAL_MENU_H

#include "display.h"
#include "input.h"
#include "settings.h"

/* what the menu shows about the Pi (kept up to date by the kernel) */
struct TMenuInfo {
	const char *version;
	unsigned temp, mhz, minMHz, maxMHz;
	bool     hot;
	unsigned load[3];         /* %: machine core, renderers */
	unsigned refresh_us;
	int      boot_mode;       /* HDMI mode the Pi started with */
};

class CX16Menu
{
public:
	CX16Menu(CX16Display *pDisplay, CX16Input *pInput, TSettings *pSettings, const char *cfgPath);
	void Open(void);
	void Close(void);
	boolean IsOpen(void) const { return m_bOpen; }
	/* core 0: handle pending navigation; returns TRUE when a reboot was asked */
	boolean Step(void);
	/* a file of the card, as if chosen in the menu: disk image, program or cartridge */
	bool OpenFile(const char *path);
	void Eject(void);
	TMenuInfo Info;

	/* after a change of the HDMI mode: 15 seconds to press a key, or the old one comes back */
	void ConfirmDisplay(int nOldMode, int nOldIntScale);
	void MarkDisplay(void);           /* another HDMI mode: the next start asks whether it can be seen */
	/* an update was left half done: offer to finish it */
	void UpdateUnfinished(void);
	bool PowerOff(void) const { return m_bPowerOff; }       /* (when Step() returns TRUE) */

	/* the settings, for the web page: pages, their options and the values of each */
	struct TOption { int id; char label[60]; bool reboot, off; int current, count; };
	static const char *PageTitle(int page);
	int  PageOptions(int page, TOption *pList, int max);     /* PgDisks... */
	bool OptionName(int id, int i, char *name, size_t size);
	/* "id=index&id=index...", as if changed in the menu, and saved */
	void ApplyOptions(const char *list);
	bool NeedsReset(void) const { return m_bNeedReset; }
	bool NeedsReboot(void) const;
	void ResetDone(void) { m_bNeedReset = false; }
	void Leave(bool off) { if (!m_bOpen) Open(); else Save(); m_bPowerOff = off; m_bReboot = TRUE; }      /* restart or turn off the Pi */

	enum TPage { PgHome, PgDisks, PgMachine, PgPicture, PgPads, PgNet, PgCards, PgSystem, PgCount };

private:
	enum TScreen { ScrPage, ScrBrowse, ScrText, ScrPadTest, ScrPadMap, ScrDate, ScrWiFi, ScrAbout, ScrConfirm, ScrUpdate };
	enum TBrowse { BrowseImage, BrowsePrg, BrowseCart, BrowseSF2 };
	enum TKind { KInfo, KAction, KValue, KOff, KSep };      /* KOff: of no use now, in grey */
	struct TRow { int id; TKind kind; char label[60]; char value[80]; const char *help; };
	struct TEntry { char name[128]; bool dir, special; unsigned long long size; };
	struct TWiFiRow { char ssid[33]; int rssi; bool open, saved, seen, other; };
	enum { MAX_ROWS = 20, ROWS = 18, MAX_ENTRIES = 1024, MAX_WIFI = 24 };

	/* building a page */
	void BuildPage(void);
	void Info_(const char *label, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
	void Action(int id, const char *label, const char *help, const char *fmt = 0, ...) __attribute__((format(printf, 5, 6)));
	void Value(int id, const char *label, const char *help, const char *fmt, ...) __attribute__((format(printf, 5, 6)));
	void AddRow(int id, TKind kind, const char *label, const char *help, const char *fmt, va_list ap);
	void Off(int id, const char *label, const char *value);
	bool Selectable(int i) const { return i >= 0 && i < m_nRows && (m_Rows[i].kind == KAction || m_Rows[i].kind == KValue); }
	int  FirstRow(void) const { int i = 0; while (i < m_nRows && !Selectable(i)) i++; return i; }
	void Change(int id, int dir);     /* left / right / enter on a value */
	int  OptionCount(int id) const;
	int  OptionGet(int id) const;     /* index of the present value, -1 = another one */
	void OptionSet(int id, int i);
	void Activate(int id);            /* enter on an action             */
	void Save(void);
	bool Pending(int id) const;       /* changed, and waits for the restart of the Pi */
	void Cards(void);                 /* the expansion cards, as set */

	void GoPage(int page);
	void NavPage(TNavKey k);
	void NavList(TNavKey k, int count);

	void Draw(void);
	void DrawFrame(const char *title = 0);        /* without one: date and time */
	void DrawRow(int r, bool sel, const char *label, const char *value, u32 colour, int valueX = 296);
	void Footer(const char *keys, const char *help);
	void DrawPage(void);
	void DrawBrowser(void);
	void DrawText(void);
	void DrawPadTest(void);
	void DrawPadMap(void);
	void DrawDate(void);
	void DrawWiFi(void);
	void DrawAbout(void);
	void DrawConfirm(void);
	void DrawUpdate(void);
	/* the update: what it shows now, the answers to choose from and what they do */
	enum TUpdStep { UpdRun, UpdConfirm, UpdList, UpdPartial };
	int  UpdateAnswers(const char *answer[], int max);
	void OpenUpdate(TUpdStep step);
	void NavUpdate(TNavKey k);
	void StepUpdate(void);
	void Status(const char *fmt, ...) __attribute__((format(printf, 2, 3)));

	void StartBrowse(TBrowse what);
	void Back(void);                  /* from a screen to its page */
	static int CompareEntries(const void *a, const void *b);
	void ReadDir(void);
	void GoUp(void);
	void ActivateBrowse(void);
	void UseCard(void);

	void AskText(const char *title, const char *text, unsigned max, int purpose);
	void StepText(void);
	void TextDone(void);
	void StepPadMap(void);
	void OpenWiFi(void);
	void WiFiConnect(const char *ssid, const char *psk, bool hidden);
	void WiFiForget(const char *ssid);

	CX16Display *m_pDisplay;
	CX16Input *m_pInput;
	TSettings *m_pSet;
	const char *m_pCfg;
	boolean m_bOpen, m_bDirty, m_bReboot;
	bool m_bNeedReset;            /* a change waits for the X16's reset */
	bool m_bNeedReboot;           /* a new network or name waits for the Pi's restart (for the options, see Pending()) */
	TSettings m_Boot, m_Saved;    /* the settings the Pi started with, and those on the card */
	unsigned m_nLastNav;
	bool m_bMarked;               /* HDMI_MARK was written for a change made now */
	TScreen m_Screen;
	int m_Page;
	bool m_bTabs;                 /* the cursor is on the names of the pages */
	bool m_bPowerOff, m_bReverted;
	int m_nOldMode, m_nOldInt, m_nConfirmLeft;
	unsigned m_nConfirmStart;
	int m_nSel, m_nTop;
	int m_PageSel[PgCount];
	unsigned m_nLastTick;
	char m_Status[160];

	TRow m_Rows[MAX_ROWS];
	int m_nRows;

	TBrowse m_Browse;
	char m_Dir[200];
	TEntry *m_pEntries;
	int m_nEntries;

	char m_Text[200], m_TextTitle[80];
	unsigned m_nTextMax;
	int m_nTextFor;
	TScreen m_TextBack;

	int m_nPadSel;                /* pad being assigned */
	int m_nPadStep;               /* button being asked for */
	unsigned m_nPadHeld;
	TPadMap m_NewMap;

	TUpdStep m_UpdStep;
	char m_UpdList[12][24];       /* (CUpdate::MAX_PACKAGES, VERSION_LEN) */
	int m_nUpdList;
	char m_UpdTarget[24];
	unsigned m_nUpdDone;          /* when it ended, to restart soon after */

	int m_Date[5];                /* day, month, year, hour, minute */

	TWiFiRow *m_pWiFi;
	int m_nWiFi;
	char m_WiFiSSID[33];
	bool m_bWiFiHidden;
};

#endif
