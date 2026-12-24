/* display.h - 640x480x16 (RGB565) frame buffer with 4 pages; the menu uses the one that is free */
#ifndef X16METAL_DISPLAY_H
#define X16METAL_DISPLAY_H

#include <circle/bcmframebuffer.h>
#include <circle/chargenerator.h>
#include <circle/types.h>

class CX16Display
{
public:
	enum { W = 640, H = 480, PAGES = 4 };

	/* nIntScale: the largest whole scale factor that fits, the rest of the screen black */
	CX16Display(unsigned nRenderers, boolean bIntScale = FALSE, boolean bCombine = TRUE);
	boolean Initialize(void);
	static CX16Display *Get(void) { return s_pThis; }

	/* renderer cores (2, 3) */
	boolean PageReady(unsigned seq) const { return seq < __atomic_load_n(&m_nShown, __ATOMIC_ACQUIRE) + 2; }
	u8  *AcquirePage(unsigned seq, unsigned *pitch);
	void ReleasePage(unsigned renderer, unsigned seq);

	/* core 0 */
	/* us to copy a frame: 0 as Circle gives the memory, 1 as it is used */
	unsigned CopyTime(unsigned n) const { return m_nCopyUs[n & 1]; }
	void Poll(void);                     /* flip to the next finished frame when it is time */
	void SyncToDisplay(void);            /* measure the refresh (half a second)       */
	void SyncOff(void);
	/* Pi 5: how the picture is put on the display; at once. Elsewhere the firmware does it, from
	 * config.txt, and this does nothing */
	void SetPicture(boolean bWide, boolean bSmooth, boolean bIntScale);
	unsigned RefreshNs(void) const { return m_nRefreshNs; }   /* as last measured; 0 = not known */
	void SyncPoll(void);                 /* keeps in step: now and then, about 1 ms   */
	unsigned Repeated(void) { unsigned n = m_nRepeated; m_nRepeated = 0; return n; }
	void ShowMenu(boolean show);
	boolean MenuShown(void) const { return m_bMenu; }
	unsigned Completed(void) const { return m_nComplete; }

	/* menu page drawing (core 0) */
	void Clear(u32 color);
	void FillRect(int x, int y, int w, int h, u32 color);
	void Text(int x, int y, const char *s, u32 fg, u32 bg, int scale = 1);
	int  TextWidth(const char *s, int scale = 1) const;
	void Present(void);                  /* show what was drawn (all of it at once: no flicker) */

private:
	boolean WaitVSync(void);
	/* volatile: the frame buffer is device memory, where the vector stores that
	 * the compiler would use for plain loops can fault (alignment) */
	volatile u16 *Row(unsigned page, int y) const;
	static u16 To565(u32 c) { return (u16) (((c >> 8) & 0xF800) | ((c >> 5) & 0x07E0) | ((c >> 3) & 0x001F)); }

	unsigned m_nRenderers;
	unsigned m_nRefreshNs;
	void FlipTo(unsigned page);
#if RASPPI >= 5
	/* The firmware neither flips pages nor enlarges the picture: the display controller does
	 * it with a list of ours (pi5plane.h). Without it: one page, 1:1 in the middle. */
	boolean InitializePi5(void);
	u8 *m_pPage[PAGES];
	boolean m_bPlane;
#endif
	int m_nFbW, m_nFbH;           /* frame buffer size: 640x480, or more with a black frame */
	boolean GetFrameBuffer(void);
	unsigned Lines(void) const { return RASPPI >= 5 ? m_nFbH : (unsigned) (m_nStep * (PAGES - 1) + m_nFbH); }
	unsigned MenuPage(void) const;
	int m_nX, m_nY;               /* where the picture is in it */
	int m_nStep;                  /* lines from one page to the next */
	boolean m_bIntScale;
	boolean m_bCombine;           /* its memory as write combining (fbmem.h) */
	unsigned m_nCopyUs[2];
	unsigned TimeCopy(void);
	CBcmFrameBuffer *m_pFB;
	CCharGenerator m_Font;
	u8 *m_pBase;
	unsigned m_nPitch;
	volatile unsigned m_nDone[8];
	volatile unsigned m_nComplete;       /* number of finished frames         */
	volatile unsigned m_nShown;          /* frames flipped to the screen      */
	boolean m_bMenu;
	u16 *m_pMenu;                        /* the menu is drawn in RAM            */
	u64 m_nSlot;                         /* time of the next flip             */
	u64 m_nLastNew;                      /* when a new frame was last shown   */
	unsigned m_nRepeated;                /* refreshes that repeated a frame while the picture was moving */
	unsigned m_nSyncChecks, m_nSyncBad;
	u64 m_nNextCheck;
	static CX16Display *s_pThis;
};

#endif
