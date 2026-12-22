/* menu.h - the in-emulator menu: disk image / PRG browser, settings, reset */
#ifndef X16METAL_MENU_H
#define X16METAL_MENU_H

#include "display.h"
#include "input.h"
#include "settings.h"

class CX16Menu
{
public:
	CX16Menu(CX16Display *pDisplay, CX16Input *pInput, TSettings *pSettings, const char *cfgPath);
	void Open(void);
	void Close(void);
	boolean IsOpen(void) const { return m_bOpen; }
	/* core 0: handle pending navigation; returns TRUE when a reboot was asked */
	boolean Step(void);
	/* core 0: temperature / clock shown on the main screen */
	void SetThermalInfo(unsigned tempC, unsigned mhz, bool throttled, const unsigned load[3]);

private:
	enum TScreen { ScrMain, ScrBrowse, ScrSettings };
	enum TBrowse { BrowseImage, BrowsePrg };
	struct TEntry { char name[64]; bool dir; unsigned long size; };

	void Draw(void);
	void DrawHeader(const char *title);
	void DrawMain(void);
	void DrawBrowser(void);
	void DrawSettings(void);
	void Status(const char *msg);

	void Activate(void);
	void ActivateBrowse(void);
	void StartBrowse(TBrowse what);
	void ReadDir(void);
	void GoUp(void);

	CX16Display *m_pDisplay;
	CX16Input *m_pInput;
	TSettings *m_pSet;
	const char *m_pCfg;
	boolean m_bOpen, m_bDirty, m_bReboot, m_bPending;
	unsigned m_nTemp, m_nMhz;
	bool m_bThrottled;
	unsigned m_nLoad[3];
	int m_nAspectOk;              /* result of the last HdmiAspectApply(), -1 = not tried */
	TScreen m_Screen;
	int m_nSel, m_nTop;
	char m_Status[80];

	TBrowse m_Browse;
	char m_Dir[200];
	TEntry *m_pEntries;
	int m_nEntries;
};

#endif
