/*
 * display.cpp - frame buffer, page flipping, and a tiny text renderer for the menu.
 *
 * Renderer cores write finished lines straight into the page for their frame.
 * A page is only reused once the screen has moved on to a newer one, so the
 * picture never tears.  Page flipping and everything else that touches the
 * mailbox happens on core 0.
 *
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#include "display.h"
#include "fbmem.h"
#include "idle.h"
#include "framesync.h"
#include "platform.h"
#if RASPPI >= 5
#include "pi5plane.h"
#include <circle/memory.h>
#endif
#include <circle/synchronize.h>
#include <circle/bcmpropertytags.h>
#include <circle/logger.h>
#include <circle/util.h>

CX16Display *CX16Display::s_pThis = 0;

CX16Display::CX16Display(unsigned nRenderers, boolean bIntScale, boolean bCombine)
:	m_nRenderers(nRenderers), m_nRefreshNs(0),
	m_nFbW(W), m_nFbH(H), m_nX(0), m_nY(0), m_nStep(H), m_bIntScale(bIntScale), m_bCombine(bCombine),
	m_pFB(0), m_pBase(0), m_nPitch(0),
	m_nComplete(0), m_nShown(0), m_bMenu(FALSE), m_pMenu(0),
	m_nSlot(0), m_nLastNew(0), m_nRepeated(0), m_nSyncChecks(0), m_nSyncBad(0), m_nNextCheck(0)
{
	s_pThis = this;
	m_nCopyUs[0] = m_nCopyUs[1] = 0;
	for (unsigned i = 0; i < 8; i++) {
		m_nDone[i] = 0;
	}
}

/* what the firmware gives is checked: writing past its end would be writing over the firmware */
boolean CX16Display::GetFrameBuffer(void)
{
	unsigned lines = Lines();
	plat_boot_log("frame buffer: asking for %dx%d, %u lines", m_nFbW, m_nFbH, lines);
	m_pFB = new CBcmFrameBuffer(m_nFbW, m_nFbH, 16, m_nFbW, lines);
	boolean ok = m_pFB->Initialize();
	m_pBase = (u8 *) (uintptr) m_pFB->GetBuffer();
	m_nPitch = m_pFB->GetPitch();
	plat_boot_log("frame buffer: %s, %ux%u at 0x%X, %u bytes, pitch %u", ok ? "ok" : "FAILED", m_pFB->GetWidth(), m_pFB->GetHeight(),
	              (unsigned) m_pFB->GetBuffer(), (unsigned) m_pFB->GetSize(), m_nPitch);
	return ok && m_nPitch >= (unsigned) m_nFbW * 2 && (u64) m_pFB->GetSize() >= (u64) m_nPitch * lines;
}

#if RASPPI >= 5
boolean CX16Display::InitializePi5(void)
{
	CBcmPropertyTags Tags;
	TPropertyTagDisplayDimensions Dim;
	m_bIntScale = m_bCombine = FALSE;
	m_bPlane = FALSE;
	if (Tags.GetTag(PROPTAG_GET_DISPLAY_DIMENSIONS, &Dim, sizeof Dim) && Dim.nWidth >= W && Dim.nHeight >= H
	    && Dim.nWidth <= 8192 && Dim.nHeight <= 8192) {
		m_nFbW = (int) Dim.nWidth;
		m_nFbH = (int) Dim.nHeight;
	}
	plat_boot_log("display %dx%d", m_nFbW, m_nFbH);
	/* (the firmware can give something else than asked for) */
	if (!GetFrameBuffer() || m_pFB->GetDepth() != 16 || m_pFB->GetWidth() != (u32) m_nFbW || m_pFB->GetHeight() != (u32) m_nFbH) {
		delete m_pFB;
		m_nFbW = W;
		m_nFbH = H;
		if (!GetFrameBuffer() || m_pFB->GetDepth() != 16) {
			return FALSE;
		}
	}
	memset(m_pBase, 0, (size_t) m_nPitch * m_nFbH);
	m_pMenu = new u16[W * H];

	/* four pages of ours, as wide in memory as the firmware's */
	const size_t bytes = ((size_t) m_nPitch * H + 4095) & ~(size_t) 4095;
	u8 *p = (u8 *) CMemorySystem::HeapAllocate(bytes * PAGES + 4096, HEAP_DMA30);
	if (p) {
		p = (u8 *) (((uintptr) p + 4095) & ~(uintptr) 4095);
		memset(p, 0, bytes * PAGES);
		fb_publish(p, bytes * PAGES);
		asm volatile("dsb sy");
		for (unsigned i = 0; i < PAGES; i++) m_pPage[i] = p + i * bytes;
		m_bPlane = CPi5Plane::Get()->Take(m_pFB, W, H, PAGES, m_pPage);
		plat_boot_log("display controller: %s", m_bPlane ? "ours" : CPi5Plane::Get()->GetError());
	}
	if (!m_bPlane) {
		m_nX = (m_nFbW - W) / 2 & ~31;
		m_nY = (m_nFbH - H) / 2;
		for (unsigned i = 0; i < PAGES; i++) m_pPage[i] = m_pBase + (size_t) m_nY * m_nPitch + m_nX * 2;
		CLogger::Get()->Write("display", LogWarning, "the display controller is not ours (%s): one page, not enlarged",
		                      CPi5Plane::Get()->GetError());
	}
	m_nCopyUs[0] = m_nCopyUs[1] = TimeCopy();
	return TRUE;
}
#endif

void CX16Display::SetPicture(boolean bWide, boolean bSmooth, boolean bIntScale)
{
#if RASPPI >= 5
	CPi5Plane *p = CPi5Plane::Get();
	if (!m_bPlane) {
		return;
	}
	const unsigned dw = p->GetHvs()->Width(), dh = p->GetHvs()->Height();
	unsigned w = dw, h = dh;
	if (bIntScale && dw >= W && dh >= H) {
		const unsigned k = dw / W < dh / H ? dw / W : dh / H;
		w = W * k;
		h = H * k;
	} else if (!bWide) {
		if ((w = dh * 4 / 3 & ~1u) > dw) {
			w = dw;
			h = dw * 3 / 4 & ~1u;
		}
	}
	const boolean ok = p->SetScale(W, H, (dw - w) / 2, (dh - h) / 2, w, h, !bSmooth);
	plat_boot_log("picture: %ux%u in %ux%u, %s%s", w, h, dw, dh, bSmooth ? "smooth" : "sharp", ok ? "" : ": REFUSED");
#else
	(void) bWide; (void) bSmooth; (void) bIntScale;
#endif
}

void CX16Display::FlipTo(unsigned page)
{
#if RASPPI >= 5
	if (m_bPlane) {
		CPi5Plane::Get()->Flip(page);
	}
#else
	m_pFB->SetVirtualOffset(0, page * m_nStep);
#endif
}

boolean CX16Display::Initialize(void)
{
#if RASPPI >= 5
	return InitializePi5();
#endif
	if (m_bIntScale) {
		/* the firmware enlarges the frame buffer to the display: make it the display's size
		 * divided by a whole number */
		CBcmPropertyTags Tags;
		TPropertyTagDisplayDimensions Dim;
		if (Tags.GetTag(PROPTAG_GET_DISPLAY_DIMENSIONS, &Dim, sizeof Dim)) {
			int k = (int) Dim.nWidth / W < (int) Dim.nHeight / H ? (int) Dim.nWidth / W : (int) Dim.nHeight / H;
			while (k > 1 && (Dim.nWidth % k || Dim.nHeight % k)) k--;
			if (k >= 1) {
				m_nFbW = (int) Dim.nWidth / k;
				m_nFbH = (int) Dim.nHeight / k;
				m_nX = (m_nFbW - W) / 2 & ~3;           /* (rows are written 8 bytes at a time) */
				m_nY = (m_nFbH - H) / 2;
				m_nStep = m_nFbH - m_nY;        /* the pages share their black borders: the firmware takes 4096 lines */
			}
			plat_boot_log("display %ux%u, scale %d", Dim.nWidth, Dim.nHeight, k);
			CLogger::Get()->Write("display", LogNotice, "%ux%u, scale %d: frame buffer %dx%d",
			                      Dim.nWidth, Dim.nHeight, k, m_nFbW, m_nFbH);
		}
	}
	if (!GetFrameBuffer()) {
		if (!m_bIntScale || m_nFbW == W) {
			return FALSE;
		}
		/* the firmware does not take that size: as without a whole factor */
		delete m_pFB;
		m_nFbW = W;
		m_nFbH = m_nStep = H;
		m_nX = m_nY = 0;
		if (!GetFrameBuffer()) {
			return FALSE;
		}
	}
	m_pMenu = new u16[W * H];
	{
		const u16 *p = (const u16 *) m_pBase;
		plat_boot_log("frame buffer: it holds %04X %04X %04X %04X %04X %04X %04X %04X %04X %04X %04X %04X; clearing",
		              p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7], p[8], p[9], p[10], p[11]);
	}
	if (m_bCombine) {                         /* how long a frame takes to copy, before and after: for temp.csv */
		m_nCopyUs[0] = m_nCopyUs[1] = TimeCopy();
		m_bCombine = fbmem_combine(m_pBase, (size_t) m_nPitch * Lines());
		if (m_bCombine) m_nCopyUs[1] = TimeCopy();
		plat_boot_log("frame buffer: %s, a frame is copied in %u us (it was %u)", m_bCombine ? "write combining" : "device memory",
		              m_nCopyUs[1], m_nCopyUs[0]);
	}
	memset(m_pBase, 0, (size_t) m_nPitch * Lines());
	return TRUE;
}

unsigned CX16Display::TimeCopy(void)
{
	memset(m_pMenu, 0, W * H * 2);
	u64 t = plat_micros();
	for (unsigned y = 0; y < H; y++) {
		fb_copy((u8 *) Row(0, y), (const u8 *) (m_pMenu + y * W), W * 2);
		fb_publish((const void *) Row(0, y), W * 2);
	}
	asm volatile("dsb sy");
	return (unsigned) (plat_micros() - t);
}

volatile u16 *CX16Display::Row(unsigned page, int y) const
{
#if RASPPI >= 5
	return (volatile u16 *) (m_pPage[page] + (size_t) y * m_nPitch);
#else
	return (volatile u16 *) (m_pBase + ((size_t) page * m_nStep + m_nY + y) * m_nPitch) + m_nX;
#endif
}

u8 *CX16Display::AcquirePage(unsigned seq, unsigned *pitch)
{
	/* four pages: the one on screen, the one just asked for (the flip takes effect at the
	 * next refresh, until then the old one is still being read), and two to draw in */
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
	unsigned show = c;
	if (framesync_on()) {
		u64 now = plat_micros();
		if (now < m_nSlot) {
			return;
		}
		m_nSlot = framesync_next(now, FS_FLIP_US);
		/* one frame per refresh, in order: a frame that comes late makes one refresh
		 * repeat, and from then on there is one in reserve */
		if (c - m_nShown == 2) {
			show = m_nShown + 1;
		}
		if (c == m_nShown && now - m_nLastNew < 50000) {
			m_nRepeated++;
		}
		if (c != m_nShown) {
			m_nLastNew = now;
		}
	}
	if (show != m_nShown) {
		FlipTo((show - 1) % PAGES);
		__atomic_store_n(&m_nShown, show, __ATOMIC_RELEASE);
		x16_wake();                       /* a renderer may be waiting for the page */
	}
}

/* ---- in step with the display ------------------------------------------------- */

boolean CX16Display::WaitVSync(void)
{
#ifdef X16_QEMU                                   /* QEMU has no refresh: make one up, 60 Hz */
	u64 t = ((plat_micros() + 2) * 3 / 50000 + 1) * 50000 / 3;
	while (plat_micros() < t) {
		plat_relax();
	}
	return TRUE;
#elif RASPPI >= 5
	kms::Hvs *h = CPi5Plane::Get()->GetHvs();
	return h && h->WaitForChange(h->FrameCount(), 100);
#else
	return m_pFB->WaitForVerticalSync();
#endif
}

void CX16Display::SyncOff(void)
{
	framesync_set(0, 0);
	m_nSlot = 0;
}

void CX16Display::SyncToDisplay(void)
{
	enum { N = 30 };
	unsigned d[N], ns = 0;
	boolean ok = FALSE;
	u64 t = 0;
	SyncOff();
	for (unsigned nTry = 0; nTry < 3 && !ok; nTry++) {
		WaitVSync();
		u64 t0 = t = plat_micros();
		for (unsigned i = 0; i < N; i++) {
			WaitVSync();
			u64 t1 = plat_micros();
			unsigned v = (unsigned) (t1 - t), j = i;      /* sorted: the median ignores hiccups */
			for (; j > 0 && d[j - 1] > v; j--) {
				d[j] = d[j - 1];
			}
			d[j] = v;
			t = t1;
		}
		unsigned med = d[N / 2];
		if (med < 1000) {
			break;                    /* the firmware does not wait at all */
		}
		unsigned k = (unsigned) ((t - t0 + med / 2) / med);  /* refreshes that really went by */
		ns = (unsigned) ((t - t0) * 1000 / k);
		m_nRefreshNs = ns;
		ok = framesync_set(t, ns);
	}
	m_nSyncChecks = m_nSyncBad = 0;
	m_nNextCheck = t + 1000000;
	CLogger::Get()->Write("display", LogNotice, "refresh every %u us: %s", ns / 1000,
	                      ok ? "the X16 follows it" : "not usable, the X16 runs at its own rate");
}

/* Look at a real refresh and correct the phase: after 1, 2, 4 and 8 s, then every 10 s.
 * WAIT_FOR_VSYNC blocks this core, so ask just before the refresh is due. */
void CX16Display::SyncPoll(void)
{
	if (!framesync_on() || m_bMenu) {
		return;
	}
	u64 now = plat_micros();
	if (now < m_nNextCheck) {
		return;
	}
	u64 due = framesync_next(now, 0) - now;
	if (due > 1200 || due < 500) {
		return;                           /* not the moment yet */
	}
	WaitVSync();
	if (framesync_seen(plat_micros())) {
		m_nSyncBad = 0;
	} else if (++m_nSyncBad >= 5) {
		SyncToDisplay();
		return;
	}
	now = plat_micros();
	m_nSlot = framesync_next(now, FS_FLIP_US);
	m_nNextCheck = now + (m_nSyncBad ? 500000 : m_nSyncChecks < 3 ? 1000000ull << m_nSyncChecks : 10000000);
	m_nSyncChecks++;
}

void CX16Display::ShowMenu(boolean show)
{
	m_bMenu = show;
	if (!show) {                              /* (the first Present() shows the menu) */
		unsigned c = m_nComplete;
		FlipTo(c ? (c - 1) % PAGES : 0);
	}
}

/* The menu needs no page of its own: with m_nShown = n the screen shows frame n-1 and the renderers
 * stop after n+1, so the page of n-2 is free while the menu is open. (A fifth page made the frame
 * buffer of the whole factor 2580 lines at 1080p, and a Pi 3 showed only stripes.) */
unsigned CX16Display::MenuPage(void) const
{
	return (m_nShown + PAGES - 2) % PAGES;
}

void CX16Display::Present(void)
{
	const unsigned page = MenuPage();
	for (int y = 0; y < H; y++) {
		volatile u64 *out = (volatile u64 *) Row(page, y);
		const u64 *in = (const u64 *) (m_pMenu + W * y);
		for (int i = 0; i < W / 4; i++) out[i] = in[i];
		fb_publish((const void *) out, W * 2);
	}
	asm volatile("dsb sy");
	FlipTo(page);
}

/* the next character of a UTF-8 text, as Latin-1 (what the font has) */
static unsigned char next_char(const char *&s)
{
	unsigned char c = (unsigned char) *s++;
	if ((c == 0xC2 || c == 0xC3) && ((unsigned char) *s & 0xC0) == 0x80) {
		return (unsigned char) ((c << 6) | ((unsigned char) *s++ & 0x3F));
	}
	if (c >= 0xE0) {                          /* something else: one question mark */
		while (((unsigned char) *s & 0xC0) == 0x80) s++;
		return '?';
	}
	return c;
}

void CX16Display::Clear(u32 color)
{
	const u16 c = To565(color);
	for (int j = 0; j < H; j++) {
		u16 *row = m_pMenu + W * j;
		for (int i = 0; i < W; i++) row[i] = c;
	}
}

void CX16Display::FillRect(int x, int y, int w, int h, u32 color)
{
	const u16 c = To565(color);
	for (int j = y; j < y + h && j < H; j++) {
		if (j < 0) continue;
		u16 *row = m_pMenu + W * j;
		for (int i = x; i < x + w && i < W; i++) {
			if (i >= 0) row[i] = c;
		}
	}
}

void CX16Display::Text(int x, int y, const char *s, u32 fg, u32 bg, int scale)
{
	const u16 f = To565(fg), b = To565(bg);
	unsigned cw = m_Font.GetCharWidth(), ch = 16;      /* (the font's cell has two more lines, for underlining) */
	for (; *s; x += (int) cw * scale) {
		const char c = (char) next_char(s);
		for (unsigned cy = 0; cy < ch; cy++) {
			CCharGenerator::TPixelLine line = m_Font.GetPixelLine(c, cy);
			for (unsigned cx = 0; cx < cw; cx++) {
				u16 col = m_Font.GetPixel(cx, line) ? f : b;
				for (int sy = 0; sy < scale; sy++) {
					int py = y + (int) cy * scale + sy;
					if (py < 0 || py >= H) continue;
					u16 *row = m_pMenu + W * py;
					for (int sx = 0; sx < scale; sx++) {
						int px = x + (int) cx * scale + sx;
						if (px >= 0 && px < W) row[px] = col;
					}
				}
			}
		}
	}
}

int CX16Display::TextWidth(const char *s, int scale) const
{
	int n = 0;
	while (*s) {
		next_char(s);
		n++;
	}
	return n * (int) m_Font.GetCharWidth() * scale;
}
