/*
 * display.cpp - frame buffer, page flipping, and a tiny text renderer for the menu.
 *
 * Renderer cores write finished lines straight into the page for their frame.
 * A page is only reused once the screen has moved on to a newer one, so the
 * picture never tears.  Page flipping and everything else that touches the
 * mailbox happens on core 0.
 *
 * License: GPL-3.0-or-later (part of x16metal)
 */
#include "display.h"
#include "idle.h"
#include <circle/synchronize.h>
#include <circle/logger.h>
#include <circle/util.h>

CX16Display *CX16Display::s_pThis = 0;

CX16Display::CX16Display(unsigned nRenderers)
:	m_nRenderers(nRenderers),
	m_nFbW(W), m_nFbH(H),
	m_pFB(0), m_pBase(0), m_nPitch(0),
	m_nComplete(0), m_nShown(0), m_bMenu(FALSE)
{
	s_pThis = this;
	for (unsigned i = 0; i < 8; i++) {
		m_nDone[i] = 0;
	}
}

boolean CX16Display::Initialize(void)
{
	m_pFB = new CBcmFrameBuffer(m_nFbW, m_nFbH, 16, m_nFbW, m_nFbH * (PAGES + 1));
	if (!m_pFB->Initialize()) {
		return FALSE;
	}
	m_pBase = (u8 *) (uintptr) m_pFB->GetBuffer();
	m_nPitch = m_pFB->GetPitch();
	if (m_nPitch < (unsigned) m_nFbW * 2) {
		return FALSE;
	}
	memset(m_pBase, 0, (size_t) m_nPitch * m_nFbH * (PAGES + 1));
	return TRUE;
}

volatile u16 *CX16Display::Row(unsigned page, int y) const
{
	return (volatile u16 *) (m_pBase + ((size_t) page * m_nFbH + y) * m_nPitch);
}

u8 *CX16Display::AcquirePage(unsigned seq, unsigned *pitch)
{
	/* page seq%3 is free once the screen shows a frame newer than seq-3 */
	unsigned spins = 0;
	while (seq >= __atomic_load_n(&m_nShown, __ATOMIC_ACQUIRE) + 2) {
		x16_wait(&spins);                 /* waiting for the screen to flip */
	}
	*pitch = m_nPitch;
	return (u8 *) Row(seq % PAGES, 0);
}

void CX16Display::ReleasePage(unsigned, unsigned seq)
{
	unsigned slot = seq & 7;
	if (__atomic_add_fetch(&m_nDone[slot], 1, __ATOMIC_ACQ_REL) == m_nRenderers) {
		__atomic_store_n(&m_nDone[slot], 0, __ATOMIC_RELAXED);
		/* frames complete strictly in order (each renderer releases in order) */
		__atomic_store_n(&m_nComplete, seq + 1, __ATOMIC_RELEASE);
		x16_wake();                       /* core 0 shows it now, not at its next wake-up */
	}
}

void CX16Display::Poll(void)
{
	if (m_bMenu) {
		return;
	}
	unsigned c = __atomic_load_n(&m_nComplete, __ATOMIC_ACQUIRE);
	if (c != m_nShown) {
		m_pFB->SetVirtualOffset(0, ((c - 1) % PAGES) * m_nFbH);
		__atomic_store_n(&m_nShown, c, __ATOMIC_RELEASE);
	}
}

void CX16Display::ShowMenu(boolean show)
{
	m_bMenu = show;
	if (show) {
		m_pFB->SetVirtualOffset(0, MENU_PAGE * m_nFbH);
	} else {
		unsigned c = m_nComplete;
		m_pFB->SetVirtualOffset(0, (c ? ((c - 1) % PAGES) : 0) * m_nFbH);
	}
}

void CX16Display::Present(void) { m_pFB->SetVirtualOffset(0, MENU_PAGE * m_nFbH); }

void CX16Display::Clear(u32 color)
{
	const u16 c = To565(color);
	for (int j = 0; j < m_nFbH; j++) {
		volatile u16 *row = Row(MENU_PAGE, j);
		for (int i = 0; i < m_nFbW; i++) row[i] = c;
	}
}

void CX16Display::FillRect(int x, int y, int w, int h, u32 color)
{
	const u16 c = To565(color);
	for (int j = y; j < y + h && j < m_nFbH; j++) {
		if (j < 0) continue;
		volatile u16 *row = Row(MENU_PAGE, j);
		for (int i = x; i < x + w && i < m_nFbW; i++) {
			if (i >= 0) row[i] = c;
		}
	}
}

void CX16Display::Text(int x, int y, const char *s, u32 fg, u32 bg, int scale)
{
	const u16 f = To565(fg), b = To565(bg);
	unsigned cw = m_Font.GetCharWidth(), ch = m_Font.GetCharHeight();
	for (; *s; s++, x += (int) cw * scale) {
		for (unsigned cy = 0; cy < ch; cy++) {
			CCharGenerator::TPixelLine line = m_Font.GetPixelLine(*s, cy);
			for (unsigned cx = 0; cx < cw; cx++) {
				u16 col = m_Font.GetPixel(cx, line) ? f : b;
				for (int sy = 0; sy < scale; sy++) {
					int py = y + (int) cy * scale + sy;
					if (py < 0 || py >= m_nFbH) continue;
					volatile u16 *row = Row(MENU_PAGE, py);
					for (int sx = 0; sx < scale; sx++) {
						int px = x + (int) cx * scale + sx;
						if (px >= 0 && px < m_nFbW) row[px] = col;
					}
				}
			}
		}
	}
}

int CX16Display::TextWidth(const char *s, int scale) const
{
	return (int) strlen(s) * (int) m_Font.GetCharWidth() * scale;
}
