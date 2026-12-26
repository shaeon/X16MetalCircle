/*
 * logitech.cpp - Logitech K400 Plus: F1-F12 without the Fn key.
 *
 * As it comes, the top row of the K400 Plus sends multimedia functions, and F1-F12 (F12 is the
 * menu here) need Fn. On a PC, Logitech's program or Solaar ("fn-swap") changes it with a HID++
 * order through the Unifying receiver (046D:C52B), which the keyboard forgets when it sleeps.
 * This is the code of ZXMetalCircle (kernel.cpp and kernellogitech.cpp), for one keyboard:
 *
 * - The order: 10 dd 09 19 00 = F1-F12 without Fn, 10 dd 09 18 01 = as it comes (device dd,
 *   feature 9 = FN_INVERSION, function 1), with SET_REPORT to the receiver's HID++ interface
 *   (number 2). The bytes are those of github.com/sginne/fn_key_k400_for_logitech,
 *   github.com/lenisko/k400_plus and github.com/h8man/k400p-fn-lock-win.
 * - It is sent on connecting, on changing the setting, and with the first key after 3 seconds
 *   without any (the keyboard may have slept).
 * - After a long sleep the keyboard links again and may not be ready for it: the receiver is
 *   asked for its connection notices (10 FF 80 00 00 01 00), its HID++ interface is read, and with
 *   the notice of a K400 Plus (10 dd 41 .. ff wl wh, WPID 404D) the order goes out again. If the
 *   keyboard answers with an error, again every half second, up to 8 times.
 *
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#include "logitech.h"
#include <circle/usb/usb.h>
#include <circle/usb/usbhostcontroller.h>
#include <circle/synchronize.h>
#include <circle/logger.h>
#include <circle/timer.h>
#include <string.h>

#define UNIFYING_VID  0x046D
#define UNIFYING_PID  0xC52B
#define K400P_WPID    0x404D
#define IDLE_US       3000000
#define RETRY_US      500000
#define MAX_TRIES     8

static const char From[] = "k400";

CLogitechFn::CLogitechFn(void)
:	m_pKeyboard(0), m_bOn(false), m_bRestore(false), m_bResend(false), m_bListening(false), m_nLastReport(0), m_nDevice(1), m_nTries(0),
	m_nRetryAt(0), m_nGen(0), m_nErrors(0), m_pEndpoint(0), m_pBuffer(0), m_nIn(0), m_nOut(0)
{
}

void CLogitechFn::Detach(void)
{
	m_pKeyboard = 0;
	m_nGen++;                                 /* (its read stops) */
	m_bResend = m_bListening = false;
	m_nRetryAt = 0;
}

void CLogitechFn::Attach(CUSBKeyboardDevice *pKeyboard)
{
	Detach();
	CUSBDevice *dev = pKeyboard->GetDevice();
	const TUSBDeviceDescriptor *d = dev->GetDeviceDescriptor();
	if (!d || d->idVendor != UNIFYING_VID || d->idProduct != UNIFYING_PID) {
		return;
	}
	m_nDevice = 1;                            /* (the first one paired, until there is a notice) */
	m_nTries = m_nErrors = 0;
	m_nOut = m_nIn;
	m_nLastReport = CTimer::GetClockTicks();
	m_pEndpoint = 0;
	m_pKeyboard = pKeyboard;
	m_bResend = true;

	/* the interrupt IN endpoint of interface 2 */
	const TUSBConfigurationDescriptor *cfg = dev->GetConfigurationDescriptor();
	const TUSBEndpointDescriptor *ep = 0;
	if (cfg) {
		const u8 *p = (const u8 *) cfg, *end = p + cfg->wTotalLength;
		bool in = false;
		for (; !ep && p + 2 <= end && p[0] >= 2 && p + p[0] <= end; p += p[0]) {
			if (p[1] == DESCRIPTOR_INTERFACE) {
				const TUSBInterfaceDescriptor *i = (const TUSBInterfaceDescriptor *) p;
				in = i->bInterfaceNumber == 2 && i->bAlternateSetting == 0;
			} else if (in && p[1] == DESCRIPTOR_ENDPOINT) {
				const TUSBEndpointDescriptor *e = (const TUSBEndpointDescriptor *) p;
				if ((e->bEndpointAddress & 0x80) && (e->bmAttributes & 3) == 3) ep = e;
			}
		}
	}
	if (!ep) {
		CLogger::Get()->Write(From, LogWarning, "Logitech receiver without a HID++ endpoint");
		return;
	}
	/* (endpoint and buffer are not freed on removal: a read may still be pending) */
	m_pEndpoint = new CUSBEndpoint(dev, ep);
	if (!m_pBuffer) {
		m_pBuffer = new u8[BUF];
	}
	if (!m_pEndpoint || !m_pBuffer) {
		m_pEndpoint = 0;
		return;
	}
	Listen();
}

/* Reading keeps the USB busy all the time: only with the setting on */
void CLogitechFn::Listen(void)
{
	if (!m_bOn || m_bListening || !m_pEndpoint) {
		return;
	}
	m_bListening = StartRead();
	static const u8 NOTIFY[7] = { 0x10, 0xFF, 0x80, 0x00, 0x00, 0x01, 0x00 };
	SendReport(NOTIFY);
}

boolean CLogitechFn::StartRead(void)
{
	CUSBKeyboardDevice *kb = m_pKeyboard;
	if (!m_pEndpoint || !kb) {
		return FALSE;
	}
	unsigned size = m_pEndpoint->GetMaxPacketSize();
	if (size == 0 || size > BUF) {
		size = BUF;
	}
	CUSBRequest *urb = new CUSBRequest(m_pEndpoint, m_pBuffer, size);
	if (!urb) {
		return FALSE;
	}
	urb->SetCompletionRoutine(Completion, (void *) (uintptr) m_nGen, this);
	return kb->GetHost()->SubmitAsyncRequest(urb);
}

/* (in the USB interrupt) into the queue, and another read */
void CLogitechFn::Completion(CUSBRequest *pURB, void *pParam, void *pContext)
{
	CLogitechFn *t = static_cast<CLogitechFn *>(pContext);
	unsigned gen = (unsigned) (uintptr) pParam;
	boolean ok = pURB->GetStatus() != 0;
	/* (after a failed read, as when the receiver is unplugged, Circle stops if asked for the length) */
	unsigned n = ok ? pURB->GetResultLength() : 0;
	delete pURB;
	if (gen != t->m_nGen || !t->m_pKeyboard) {
		return;                           /* removed */
	}
	if (!t->m_bOn) {
		t->m_bListening = false;
		return;
	}
	if (!ok) {
		if (++t->m_nErrors >= 3) {
			t->m_bListening = false;
			return;
		}
	} else {
		t->m_nErrors = 0;
		unsigned next = (t->m_nIn + 1) % QUEUE;
		if (n && next != t->m_nOut) {
			u8 *slot = t->m_Queue[t->m_nIn];
			memset(slot, 0, REPORT);
			memcpy(slot, t->m_pBuffer, n < REPORT ? n : (unsigned) REPORT);
			DataMemBarrier();
			t->m_nIn = next;
		}
	}
	t->StartRead();
}

void CLogitechFn::Set(bool on)
{
	if (on == m_bOn) {
		return;
	}
	m_bOn = on;
	m_nTries = 0;
	m_bRestore = m_bResend = true;            /* also to go back to how it comes */
}

void CLogitechFn::KeyReport(void)
{
	unsigned now = CTimer::GetClockTicks();
	if (m_pKeyboard && now - m_nLastReport > IDLE_US) {
		m_nTries = 0;
		m_bResend = true;
	}
	m_nLastReport = now;
}

void CLogitechFn::Poll(void)
{
	if (!m_pKeyboard) {
		return;
	}
	if (m_bResend) {
		m_bResend = false;
		Listen();
		if (m_bOn || m_bRestore) {
			SendFn();
		}
		m_bRestore = false;
	}
	while (m_nOut != m_nIn) {
		DataMemBarrier();
		u8 r[REPORT];
		memcpy(r, m_Queue[m_nOut], REPORT);
		m_nOut = (m_nOut + 1) % QUEUE;
		if (r[0] == 0x10 && r[2] == 0x41) {                      /* connection notice */
			unsigned wpid = r[5] | r[6] << 8;
			bool link = !(r[4] & 0x40);
			CLogger::Get()->Write(From, LogNotice, "device %u (%04X) %s", r[1], wpid, link ? "linked" : "link lost");
			if (wpid == K400P_WPID) {
				m_nDevice = r[1];
				if (link && m_bOn) {
					m_nTries = 0;
					SendFn();
				}
			}
		} else if (r[1] == m_nDevice && ((r[0] == 0x10 && r[2] == 0x8F) || (r[0] == 0x11 && r[2] == 0xFF)) && r[3] == 0x09) {
			CLogger::Get()->Write(From, LogNotice, "F1-F12 error %02X (try %u)", r[5], m_nTries);
			if (m_nTries < MAX_TRIES) {
				m_nRetryAt = (CTimer::GetClockTicks() + RETRY_US) | 1;
			}
		} else if (r[1] == m_nDevice && r[2] == 0x09) {
			CLogger::Get()->Write(From, LogNotice, "F1-F12 OK");
			m_nRetryAt = 0;
		}
	}
	if (m_nRetryAt && (int) (CTimer::GetClockTicks() - m_nRetryAt) >= 0) {
		m_nRetryAt = 0;
		SendFn();
	}
}

void CLogitechFn::SendFn(void)
{
	const u8 report[7] = { 0x10, m_nDevice, 0x09, (u8) (m_bOn ? 0x19 : 0x18), (u8) (m_bOn ? 0x00 : 0x01), 0, 0 };
	m_nTries++;
	int n = SendReport(report);
	CLogger::Get()->Write(From, LogNotice, "F1-F12 %s Fn (%d)", m_bOn ? "without" : "with", n);
}

/* a short HID++ report to the receiver */
int CLogitechFn::SendReport(const u8 *pReport)
{
	CUSBKeyboardDevice *kb = m_pKeyboard;
	if (!kb) {
		return -1;
	}
	DMA_BUFFER(u8, Report, 7);
	memcpy(Report, pReport, 7);
	return kb->GetHost()->ControlMessage(kb->GetEndpoint0(), REQUEST_OUT | REQUEST_CLASS | REQUEST_TO_INTERFACE,
	                                     0x09 /* SET_REPORT */, 0x0210 /* output report 0x10 */, 2 /* interface */, Report, 7);
}
