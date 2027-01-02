/* input.h - USB keyboard, mouse and gamepads -> machine core / menu */
#ifndef X16METAL_INPUT_H
#define X16METAL_INPUT_H

#include <circle/usb/usbhcidevice.h>
#include <circle/usb/usbkeyboard.h>
#include <circle/usb/usbgamepad.h>
#include <circle/input/mouse.h>
#include <circle/input/keymap.h>
#include "settings.h"
#include "logitech.h"

/* menu navigation events produced by keyboard / pad */
enum TNavKey {
	NavNone = 0, NavUp, NavDown, NavLeft, NavRight, NavEnter, NavBack, NavPageUp, NavPageDown,
	NavPrevTab, NavNextTab, NavDelete
};

class CX16Input
{
public:
	enum { PADS = 4 };
	CX16Input(CUSBHCIDevice *pUSB, TSettings *pSettings);
	void Poll(void);                       /* core 0: hot-plug scan          */
	TNavKey GetNav(void);                  /* pop a menu event               */
	boolean NavWaiting(void) const { return m_nTail != m_nHead; }
	void SetMenuMode(boolean on);          /* in menu mode input goes to menu */
	boolean MenuToggleRequested(void);
	/* text entry: typed characters (Latin-1), 8 = backspace, 13 = enter, 27 = escape, 0 = nothing */
	void SetTextMode(boolean on) { m_nTextTail = m_nTextHead; m_bText = on; }
	int  GetChar(void);
	void SetK400(bool fn) { m_K400.Set(fn); }   /* Logitech K400 Plus: F1-F12 without Fn */
	void SetLayout(int keymap);            /* of what is typed: the nearest to this KERNAL layout */
	/* pads, for the menu: raw and translated state, whatever the menu does with them */
	bool     PadPresent(unsigned i) const { return i < PADS && m_pPad[i] != 0; }
	unsigned PadId(unsigned i) const { return m_nPadId[i]; }        /* USB vendor << 16 | product */
	unsigned PadRaw(unsigned i) const { return m_nPadRaw[i]; }
	unsigned PadX16(unsigned i) const { return m_nPadX16[i]; }
	void     SetPadCapture(boolean on) { m_bCapture = on; }         /* the menu does not follow the pads */

private:
	static void KeyHandler(unsigned char mods, const unsigned char keys[6]);
	static void KeyboardRemoved(CDevice *pDevice, void *pContext);
	static void MouseHandler(unsigned buttons, int dx, int dy, int wheel);
	static void PadHandler(unsigned idx, const TGamePadState *state);
	void PushNav(TNavKey k);
	void ReleaseKeys(void);
	void RepeatKey(void);
	unsigned MapPad(unsigned slot, const TGamePadState *s) const;
	static CX16Input *s_pThis;

	CUSBHCIDevice *m_pUSB;
	CUSBKeyboardDevice *m_pKeyboard;
	CLogitechFn m_K400;
	CMouseDevice *m_pMouse;
	TSettings *m_pSet;
	CKeyMap m_KeyMap;
	CUSBGamePadDevice *m_pPad[PADS];
	volatile unsigned m_nPadId[PADS], m_nPadRaw[PADS], m_nPadX16[PADS];
	volatile boolean m_bText, m_bCapture;
	volatile unsigned char m_Text[32];
	volatile unsigned m_nTextHead, m_nTextTail;
	volatile boolean m_bMenu;
	volatile boolean m_bToggle;
	unsigned char m_PrevMods, m_PrevKeys[6];
	volatile unsigned char m_nRepeatKey;   /* the last key pressed, while it is held (0 = none) */
	unsigned m_nRepeatFrom, m_nRepeatWait; /* microseconds */
	unsigned m_PrevPad[PADS];
	bool m_PadChord[PADS];
	volatile unsigned char m_Nav[16];
	volatile unsigned m_nHead, m_nTail;
};

#endif
