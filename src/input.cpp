/*
 * input.cpp - USB HID usage codes are identical to the SDL scancodes that the
 * emulator's keyboard.c expects, so keys pass straight through.
 *
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#include "input.h"
#include <circle/devicenameservice.h>
#include <circle/synchronize.h>
#include <circle/koptions.h>
#include <circle/timer.h>
#include <string.h>
extern "C" {
#include "machine.h"
#include "joystick.h"
}

CX16Input *CX16Input::s_pThis = 0;

#define HID_F12 0x45

CX16Input::CX16Input(CUSBHCIDevice *pUSB, TSettings *pSettings)
:	m_pUSB(pUSB), m_pKeyboard(0), m_pMouse(0), m_pSet(pSettings), m_bText(FALSE), m_bCapture(FALSE),
	m_nTextHead(0), m_nTextTail(0), m_bMenu(FALSE), m_bToggle(FALSE),
	m_PrevMods(0), m_nHead(0), m_nTail(0)
{
	s_pThis = this;
	for (int i = 0; i < PADS; i++) {
		m_pPad[i] = 0;
		m_nPadId[i] = m_nPadRaw[i] = m_nPadX16[i] = m_PrevPad[i] = 0;
		m_PadChord[i] = false;
	}
	for (int i = 0; i < 6; i++) m_PrevKeys[i] = 0;
	SetLayout(pSettings->keymap);
	m_K400.Set(pSettings->k400_fn != 0);
}

/* Circle has seven layouts, chosen when a CKeyMap is made from the option in cmdline.txt */
void CX16Input::SetLayout(int keymap)
{
	static const struct { const char *x16, *circle; } MAP[] = {
		{ "en-gb", "UK" }, { "de", "DE" }, { "it", "IT" }, { "es", "ES" }, { "fr", "FR" }, { "en-us-dvo", "DV" },
		{ "de-ch", "DE" }, { "fr-be", "FR" }
	};
	const char *want = "US";
	for (unsigned i = 0; i < sizeof MAP / sizeof MAP[0]; i++) {
		if (!strcmp(g_keymaps[keymap], MAP[i].x16)) want = MAP[i].circle;
	}
	strcpy(const_cast<char *>(CKernelOptions::Get()->GetKeyMap()), want);
	m_KeyMap = CKeyMap();
}

int CX16Input::GetChar(void)
{
	if (m_nTextTail == m_nTextHead) {
		return 0;
	}
	int c = m_Text[m_nTextTail % sizeof m_Text];
	m_nTextTail++;
	return c;
}

void CX16Input::ReleaseKeys(void)
{
	for (int b = 0; b < 8; b++) {
		if (m_PrevMods & (1 << b)) machine_post_key(false, (uint16_t) (0xE0 + b));
	}
	for (int i = 0; i < 6; i++) {
		if (m_PrevKeys[i] > 1) machine_post_key(false, m_PrevKeys[i]);
	}
}

/* A PS/2 keyboard repeats the last key pressed by itself, and the X16 counts on it. A USB one
 * does not: it is done here. */
void CX16Input::RepeatKey(void)
{
	EnterCritical();
	if (m_nRepeatKey) {
		unsigned delay, period, now = CTimer::GetClockTicks();
		machine_key_repeat_times(&delay, &period);
		unsigned wait = m_nRepeatWait ? m_nRepeatWait : delay;
		if (now - m_nRepeatFrom >= wait) {
			machine_post_key_repeat(m_nRepeatKey);
			m_nRepeatFrom += wait;
			if (now - m_nRepeatFrom >= period) m_nRepeatFrom = now;       /* (late: no burst) */
			m_nRepeatWait = period;
		}
	}
	LeaveCritical();
}

void CX16Input::SetMenuMode(boolean on)
{
	EnterCritical();
	if (on && !m_bMenu) {                    /* whatever is held down: the X16 will not see it released */
		ReleaseKeys();
	}
	m_nRepeatKey = 0;
	m_bMenu = on;
	m_bText = m_bCapture = FALSE;
	m_nTail = m_nHead;
	LeaveCritical();
}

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
		m_K400.Detach();
		if (kb) {
			kb->RegisterRemovedHandler(KeyboardRemoved);
			kb->RegisterKeyStatusHandlerRaw(KeyHandler, FALSE);
			m_K400.Attach(kb);
		}
	}
	m_K400.Poll();
	RepeatKey();
	CMouseDevice *ms = (CMouseDevice *) CDeviceNameService::Get()->GetDevice("mouse", 1, FALSE);
	if (ms != m_pMouse) {
		m_pMouse = ms;
		if (ms) {
			ms->RegisterStatusHandler(MouseHandler);
		}
	}
	for (unsigned i = 0; i < PADS; i++) {
		CUSBGamePadDevice *pad = (CUSBGamePadDevice *) CDeviceNameService::Get()->GetDevice("upad", i + 1, FALSE);
		if (pad != m_pPad[i]) {
			/* announce it right away: it counts as connected even before it is touched */
			EnterCritical();
			int port = m_pSet->pad_port[i];
			if (port) {
				machine_post_pad((unsigned) port - 1, pad != 0, 0);
			}
			m_pPad[i] = pad;
			m_nPadRaw[i] = m_nPadX16[i] = 0;
			LeaveCritical();
			if (pad) {
				const TUSBDeviceDescriptor *d = pad->GetDevice()->GetDeviceDescriptor();
				m_nPadId[i] = d ? (unsigned) d->idVendor << 16 | d->idProduct : 0;
				pad->RegisterStatusHandler(PadHandler);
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
	case 0x2B: return NavNextTab;               /* Tab */
	case 0x4C: return NavDelete;
	}
	return NavNone;
}

void CX16Input::KeyboardRemoved(CDevice *, void *)
{
	CX16Input *t = s_pThis;
	t->m_K400.Detach();
	EnterCritical();                          /* nothing stays held down */
	if (!t->m_bMenu) t->ReleaseKeys();
	t->m_nRepeatKey = 0;
	t->m_PrevMods = 0;
	memset(t->m_PrevKeys, 0, sizeof t->m_PrevKeys);
	LeaveCritical();
	t->m_pKeyboard = 0;                 /* (another one may get the same address) */
}

void CX16Input::KeyHandler(unsigned char mods, const unsigned char keys[6])
{
	CX16Input *t = s_pThis;
	t->m_K400.KeyReport();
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
		if (!still && k == t->m_nRepeatKey) t->m_nRepeatKey = 0;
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
		} else if (t->m_bMenu && t->m_bText) {
			int c = 0;
			if (k == 0x28 || k == 0x58) c = 13;
			else if (k == 0x29) c = 27;
			else if (k == 0x2A) c = 8;
			else {
				char buf[2];
				u16 code = t->m_KeyMap.Translate(k, mods);
				const char *str = code >= ActionSwitchCapsLock ? 0 : t->m_KeyMap.GetString(code, mods, buf);
				if (str && str[0] && !str[1] && (unsigned char) str[0] >= 32) c = (unsigned char) str[0];
			}
			if (c && t->m_nTextHead - t->m_nTextTail < sizeof t->m_Text) {
				t->m_Text[t->m_nTextHead % sizeof t->m_Text] = (unsigned char) c;
				t->m_nTextHead++;
			}
		} else if (t->m_bMenu) {
			TNavKey n = hid_to_nav(k);
			if (n == NavNextTab && (mods & 0x22)) n = NavPrevTab;
			if (n) t->PushNav(n);
		} else {
			machine_post_key(true, k);
			t->m_nRepeatKey = k;
			t->m_nRepeatFrom = CTimer::GetClockTicks();
			t->m_nRepeatWait = 0;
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
 * A pad with its own assignment (menu, Pads) uses that. Otherwise, pads known to Circle use
 * the named buttons, and generic HID joysticks the usual order 1..8 = A B X Y L R Select Start.
 * The directions come from the D-pad buttons, the hat switch or the first stick. */
unsigned CX16Input::MapPad(unsigned slot, const TGamePadState *s) const
{
	static const unsigned MAPPED[8] = { JOY_BTN_B, JOY_BTN_Y, JOY_BTN_SELECT, JOY_BTN_START,
	                                    JOY_BTN_A, JOY_BTN_X, JOY_BTN_L, JOY_BTN_R };
	unsigned b = s->buttons, x = 0;
	bool known = m_pPad[slot] && (m_pPad[slot]->GetProperties() & GamePadPropertyIsKnown);
	const TPadMap *map = 0;
	for (int i = 0; i < PADMAPS; i++) {
		if (m_pSet->padmap[i].id && m_pSet->padmap[i].id == m_nPadId[slot]) map = &m_pSet->padmap[i];
	}
	if (map) {
		for (int i = 0; i < 8; i++) {
			if (map->btn[i] < 32 && (b & (1u << map->btn[i]))) x |= MAPPED[i];
		}
	} else if (known) {
		if (b & GamePadButtonA) x |= JOY_BTN_A;
		if (b & GamePadButtonB) x |= JOY_BTN_B;
		if (b & GamePadButtonX) x |= JOY_BTN_X;
		if (b & GamePadButtonY) x |= JOY_BTN_Y;
		if (b & GamePadButtonLB) x |= JOY_BTN_L;
		if (b & GamePadButtonRB) x |= JOY_BTN_R;
		if (b & GamePadButtonSelect) x |= JOY_BTN_SELECT;
		if (b & GamePadButtonStart) x |= JOY_BTN_START;
	} else {
		static const unsigned order[8] = { JOY_BTN_A, JOY_BTN_B, JOY_BTN_X, JOY_BTN_Y,
		                                   JOY_BTN_L, JOY_BTN_R, JOY_BTN_SELECT, JOY_BTN_START };
		for (int i = 0; i < 8; i++) {
			if (b & (1u << i)) x |= order[i];
		}
	}
	if (known) {
		if (b & GamePadButtonUp) x |= JOY_BTN_UP;
		if (b & GamePadButtonDown) x |= JOY_BTN_DOWN;
		if (b & GamePadButtonLeft) x |= JOY_BTN_LEFT;
		if (b & GamePadButtonRight) x |= JOY_BTN_RIGHT;
	}
	/* hat switch: 0..7 clockwise from north, anything else = centred */
	if (s->nhats > 0 && s->hats[0] >= 0 && s->hats[0] < 8) {
		static const unsigned hat[8] = { JOY_BTN_UP, JOY_BTN_UP | JOY_BTN_RIGHT, JOY_BTN_RIGHT, JOY_BTN_DOWN | JOY_BTN_RIGHT,
		                                 JOY_BTN_DOWN, JOY_BTN_DOWN | JOY_BTN_LEFT, JOY_BTN_LEFT, JOY_BTN_LEFT | JOY_BTN_UP };
		x |= hat[s->hats[0]];
	}
	int nx = GamePadAxisLeftX, ny = GamePadAxisLeftY;
	if (!known && m_nPadId[slot] == 0x00790011 && s->naxes >= 5) {
		/* DragonRise NES/SNES pads: five axes, and the D-pad is the last two (the first is always 1) */
		nx = 3;
		ny = 4;
	}
	int ax = axis_dir(s, nx), ay = axis_dir(s, ny);
	if (ax < 0) x |= JOY_BTN_LEFT;
	if (ax > 0) x |= JOY_BTN_RIGHT;
	if (ay < 0) x |= JOY_BTN_UP;
	if (ay > 0) x |= JOY_BTN_DOWN;
	return x;
}

void CX16Input::PadHandler(unsigned idx, const TGamePadState *s)
{
	CX16Input *t = s_pThis;
	if (idx >= PADS || !t->m_pPad[idx]) return;
	unsigned slot = idx;
	unsigned x = t->MapPad(slot, s);
	t->m_nPadRaw[slot] = s->buttons;
	t->m_nPadX16[slot] = x;

	/* Start+Select (or Guide) opens the menu */
	bool known = t->m_pPad[slot]->GetProperties() & GamePadPropertyIsKnown;
	bool chord = ((x & JOY_BTN_START) && (x & JOY_BTN_SELECT)) || (known && (s->buttons & GamePadButtonGuide));
	if (chord) {
		if (!t->m_PadChord[slot]) {
			t->m_bToggle = TRUE;
			if (!t->m_bMenu && t->m_pSet->pad_port[slot]) {      /* the X16 must not see them held */
				machine_post_pad((unsigned) t->m_pSet->pad_port[slot] - 1, true, 0);
			}
		}
		t->m_PadChord[slot] = true;
		return;
	}
	t->m_PadChord[slot] = false;

	if (t->m_bMenu) {
		unsigned fresh = x & ~t->m_PrevPad[slot];
		t->m_PrevPad[slot] = x;
		if (t->m_bCapture) return;
		if (fresh & JOY_BTN_UP) t->PushNav(NavUp);
		if (fresh & JOY_BTN_DOWN) t->PushNav(NavDown);
		if (fresh & JOY_BTN_LEFT) t->PushNav(NavLeft);
		if (fresh & JOY_BTN_RIGHT) t->PushNav(NavRight);
		if (fresh & (JOY_BTN_A | JOY_BTN_START)) t->PushNav(NavEnter);
		if (fresh & JOY_BTN_B) t->PushNav(NavBack);
		if (fresh & JOY_BTN_L) t->PushNav(NavPrevTab);
		if (fresh & JOY_BTN_R) t->PushNav(NavNextTab);
		return;
	}
	t->m_PrevPad[slot] = x;
	if (t->m_pSet->pad_port[slot]) {
		machine_post_pad((unsigned) t->m_pSet->pad_port[slot] - 1, true, (uint16_t) x);
	}
}
