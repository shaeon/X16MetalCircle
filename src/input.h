/* input.h - USB keyboard, mouse and gamepads -> machine core / menu */
#ifndef X16METAL_INPUT_H
#define X16METAL_INPUT_H

#include <circle/usb/usbhcidevice.h>
#include <circle/usb/usbkeyboard.h>
#include <circle/usb/usbgamepad.h>
#include <circle/input/mouse.h>

/* menu navigation events produced by keyboard / pad */
enum TNavKey {
	NavNone = 0, NavUp, NavDown, NavLeft, NavRight, NavEnter, NavBack, NavPageUp, NavPageDown, NavMenu
};

class CX16Input
{
public:
	CX16Input(CUSBHCIDevice *pUSB);
	void Poll(void);                       /* core 0: hot-plug scan          */
	TNavKey GetNav(void);                  /* pop a menu event               */
	void SetMenuMode(boolean on);          /* in menu mode input goes to menu */
	boolean MenuToggleRequested(void);

private:
	static void KeyHandler(unsigned char mods, const unsigned char keys[6]);
	static void MouseHandler(unsigned buttons, int dx, int dy, int wheel);
	static void PadHandler(unsigned idx, const TGamePadState *state);
	void PushNav(TNavKey k);
	static CX16Input *s_pThis;

	CUSBHCIDevice *m_pUSB;
	CUSBKeyboardDevice *m_pKeyboard;
	CMouseDevice *m_pMouse;
	CUSBGamePadDevice *m_pPad[2];
	volatile boolean m_bMenu;
	volatile boolean m_bToggle;
	unsigned char m_PrevMods, m_PrevKeys[6];
	unsigned m_PrevPad[2];
	bool m_PadChord[2];
	volatile unsigned char m_Nav[16];
	volatile unsigned m_nHead, m_nTail;
};

#endif
