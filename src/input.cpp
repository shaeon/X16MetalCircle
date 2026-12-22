/*
 * input.cpp - USB HID usage codes are identical to the SDL scancodes that the
 * emulator's keyboard.c expects, so keys pass straight through.
 *
 * License: GPL-3.0-or-later (part of x16metal)
 */
#include "input.h"
#include <circle/devicenameservice.h>
#include <circle/synchronize.h>
extern "C" {
#include "machine.h"
#include "joystick.h"
}

CX16Input *CX16Input::s_pThis = 0;

#define HID_F12 0x45

CX16Input::CX16Input(CUSBHCIDevice *pUSB)
:	m_pUSB(pUSB), m_pKeyboard(0), m_pMouse(0), m_bMenu(FALSE), m_bToggle(FALSE),
	m_PrevMods(0), m_nHead(0), m_nTail(0)
{
	s_pThis = this;
	m_pPad[0] = m_pPad[1] = 0;
	m_PrevPad[0] = m_PrevPad[1] = 0;
	m_PadChord[0] = m_PadChord[1] = false;
	for (int i = 0; i < 6; i++) m_PrevKeys[i] = 0;
}

void CX16Input::SetMenuMode(boolean on) { m_bMenu = on; }

boolean CX16Input::MenuToggleRequested(void)
{
	boolean t = m_bToggle;
	m_bToggle = FALSE;
	return t;
}

void CX16Input::PushNav(TNavKey k)
{
	unsigned h = m_nHead;
	if (h - m_nTail < 16) {
		m_Nav[h % 16] = (unsigned char) k;
		m_nHead = h + 1;
	}
}

TNavKey CX16Input::GetNav(void)
{
	if (m_nTail == m_nHead) {
		return NavNone;
	}
	TNavKey k = (TNavKey) m_Nav[m_nTail % 16];
	m_nTail++;
	return k;
}

void CX16Input::Poll(void)
{
#if !defined(X16_QEMU) || RASPPI != 4
	m_pUSB->UpdatePlugAndPlay();
#endif

	CUSBKeyboardDevice *kb = (CUSBKeyboardDevice *) CDeviceNameService::Get()->GetDevice("ukbd", 1, FALSE);
	if (kb != m_pKeyboard) {
		m_pKeyboard = kb;
		if (kb) {
			kb->RegisterKeyStatusHandlerRaw(KeyHandler, FALSE);
		}
	}
	CMouseDevice *ms = (CMouseDevice *) CDeviceNameService::Get()->GetDevice("mouse", 1, FALSE);
	if (ms != m_pMouse) {
		m_pMouse = ms;
		if (ms) {
			ms->RegisterStatusHandler(MouseHandler);
		}
	}
	for (unsigned i = 0; i < 2; i++) {
		CUSBGamePadDevice *pad = (CUSBGamePadDevice *) CDeviceNameService::Get()->GetDevice("upad", i + 1, FALSE);
		if (pad != m_pPad[i]) {
			if (m_pPad[i]) {
				EnterCritical();
				machine_post_pad(i, false, 0);
				LeaveCritical();
			}
			m_pPad[i] = pad;
			if (pad) {
				pad->RegisterStatusHandler(PadHandler);
				/* announce the pad right away: it counts as connected even before it is touched */
				EnterCritical();
				machine_post_pad(i, true, 0);
				LeaveCritical();
			}
		}
	}
}

static TNavKey hid_to_nav(unsigned char k)
{
	switch (k) {
	case 0x52: return NavUp;
	case 0x51: return NavDown;
	case 0x50: return NavLeft;
	case 0x4F: return NavRight;
	case 0x28: case 0x58: return NavEnter;
	case 0x29: case 0x2A: return NavBack;
	case 0x4B: return NavPageUp;
	case 0x4E: return NavPageDown;
	}
	return NavNone;
}

void CX16Input::KeyHandler(unsigned char mods, const unsigned char keys[6])
{
	CX16Input *t = s_pThis;
	/* modifiers: bit n -> HID usage 0xE0 + n */
	for (int b = 0; b < 8; b++) {
		bool now = mods & (1 << b), was = t->m_PrevMods & (1 << b);
		if (now != was && !t->m_bMenu) {
			machine_post_key(now, (uint16_t) (0xE0 + b));
		}
	}
	for (int i = 0; i < 6; i++) {            /* released keys */
		unsigned char k = t->m_PrevKeys[i];
		if (!k) continue;
		bool still = false;
		for (int j = 0; j < 6; j++) still |= keys[j] == k;
		if (!still && !t->m_bMenu) machine_post_key(false, k);
	}
	for (int i = 0; i < 6; i++) {            /* newly pressed keys */
		unsigned char k = keys[i];
		if (!k || k == 1) continue;           /* 1 = rollover error */
		bool was = false;
		for (int j = 0; j < 6; j++) was |= t->m_PrevKeys[j] == k;
		if (was) continue;
		if (k == HID_F12) {
			t->m_bToggle = TRUE;
		} else if (t->m_bMenu) {
			TNavKey n = hid_to_nav(k);
			if (n) t->PushNav(n);
		} else {
			machine_post_key(true, k);
		}
	}
	t->m_PrevMods = mods;
	for (int i = 0; i < 6; i++) t->m_PrevKeys[i] = keys[i];
}

void CX16Input::MouseHandler(unsigned buttons, int dx, int dy, int wheel)
{
	if (!s_pThis->m_bMenu) {
		machine_post_mouse(dx, dy, (uint8_t) (buttons & 7), wheel);
	}
}

/* axis position as -1 / 0 / +1 (dead zone 25 % around the centre) */
static int axis_dir(const TGamePadState *s, int a)
{
	if (a >= s->naxes) return 0;
	int mn = s->axes[a].minimum, mx = s->axes[a].maximum, v = s->axes[a].value;
	if (mx <= mn) return 0;
	int span = mx - mn;
	if (v < mn + span / 4) return -1;
	if (v > mx - span / 4) return 1;
	return 0;
}

/* Translate any USB pad / joystick state into X16 SNES-pad bits.
 * Pads known to Circle use the named buttons; generic HID joysticks (unknown
 * mapping) use the usual button order 1..8 = A B X Y L R Select Start. The
 * directions come from the D-pad buttons, the hat switch or the first stick. */
static unsigned map_pad(const CUSBGamePadDevice *dev, const TGamePadState *s)
{
	unsigned b = s->buttons, x = 0;
	bool known = dev && (const_cast<CUSBGamePadDevice *>(dev)->GetProperties() & GamePadPropertyIsKnown);
	if (known) {
		if (b & GamePadButtonA) x |= JOY_BTN_A;
		if (b & GamePadButtonB) x |= JOY_BTN_B;
		if (b & GamePadButtonX) x |= JOY_BTN_X;
		if (b & GamePadButtonY) x |= JOY_BTN_Y;
		if (b & GamePadButtonLB) x |= JOY_BTN_L;
		if (b & GamePadButtonRB) x |= JOY_BTN_R;
		if (b & GamePadButtonSelect) x |= JOY_BTN_SELECT;
		if (b & GamePadButtonStart) x |= JOY_BTN_START;
		if (b & GamePadButtonUp) x |= JOY_BTN_UP;
		if (b & GamePadButtonDown) x |= JOY_BTN_DOWN;
		if (b & GamePadButtonLeft) x |= JOY_BTN_LEFT;
		if (b & GamePadButtonRight) x |= JOY_BTN_RIGHT;
	} else {
		static const unsigned order[8] = { JOY_BTN_A, JOY_BTN_B, JOY_BTN_X, JOY_BTN_Y,
		                                   JOY_BTN_L, JOY_BTN_R, JOY_BTN_SELECT, JOY_BTN_START };
		for (int i = 0; i < 8; i++) {
			if (b & (1u << i)) x |= order[i];
		}
	}
	/* hat switch: 0..7 clockwise from north, anything else = centred */
	for (int h = 0; h < s->nhats && h < 1; h++) {
		switch (s->hats[h]) {
		case 0: x |= JOY_BTN_UP; break;
		case 1: x |= JOY_BTN_UP | JOY_BTN_RIGHT; break;
		case 2: x |= JOY_BTN_RIGHT; break;
		case 3: x |= JOY_BTN_DOWN | JOY_BTN_RIGHT; break;
		case 4: x |= JOY_BTN_DOWN; break;
		case 5: x |= JOY_BTN_DOWN | JOY_BTN_LEFT; break;
		case 6: x |= JOY_BTN_LEFT; break;
		case 7: x |= JOY_BTN_LEFT | JOY_BTN_UP; break;
		}
	}
	int ax = axis_dir(s, GamePadAxisLeftX), ay = axis_dir(s, GamePadAxisLeftY);
	if (ax < 0) x |= JOY_BTN_LEFT;
	if (ax > 0) x |= JOY_BTN_RIGHT;
	if (ay < 0) x |= JOY_BTN_UP;
	if (ay > 0) x |= JOY_BTN_DOWN;
	return x;
}

void CX16Input::PadHandler(unsigned idx, const TGamePadState *s)
{
	CX16Input *t = s_pThis;
	if (idx > 1) return;
	unsigned slot = idx;
	unsigned x = map_pad(t->m_pPad[slot], s);

	/* Start+Select (or Guide) opens the menu */
	bool known = t->m_pPad[slot] && (t->m_pPad[slot]->GetProperties() & GamePadPropertyIsKnown);
	bool chord = ((x & JOY_BTN_START) && (x & JOY_BTN_SELECT)) || (known && (s->buttons & GamePadButtonGuide));
	if (chord) {
		if (!t->m_PadChord[slot]) t->m_bToggle = TRUE;
		t->m_PadChord[slot] = true;
		return;
	}
	t->m_PadChord[slot] = false;

	if (t->m_bMenu) {
		unsigned fresh = x & ~t->m_PrevPad[slot];
		t->m_PrevPad[slot] = x;
		if (fresh & JOY_BTN_UP) t->PushNav(NavUp);
		if (fresh & JOY_BTN_DOWN) t->PushNav(NavDown);
		if (fresh & JOY_BTN_LEFT) t->PushNav(NavLeft);
		if (fresh & JOY_BTN_RIGHT) t->PushNav(NavRight);
		if (fresh & JOY_BTN_A) t->PushNav(NavEnter);
		if (fresh & JOY_BTN_B) t->PushNav(NavBack);
		return;
	}
	t->m_PrevPad[slot] = x;
	machine_post_pad(slot, true, (uint16_t) x);
}
