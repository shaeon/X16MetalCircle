/*
 * midiio.cpp - see midiio.h
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#include "midiio.h"
#include "midicard.h"
#include "lang.h"
#include <circle/devicenameservice.h>
#include <circle/logger.h>
#include <circle/sched/scheduler.h>
#include <circle/sched/task.h>
#include <circle/timer.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
extern "C" {
#include "platform.h"
}

CMIDIIO *CMIDIIO::s_pThis = 0;

CMIDIIO::CMIDIIO(void)
:	m_pSet(0), m_pSerial(0), m_pUSB(0), m_nState(0), m_nLen(0), m_nNeed(0), m_nStatus(0), m_bSysEx(false)
{
	m_Path[0] = 0;
	s_pThis = this;
}

void CMIDIIO::Start(const TSettings *s, CSerialDevice *pSerial)
{
	m_pSet = s;
	m_pSerial = pSerial;
	if (s->midi_addr) {
		LoadSounds(s->sf2);
	}
}

/* ---- sounds --------------------------------------------------------------------------- */

class CSoundsTask : public CTask
{
public:
	CSoundsTask(CMIDIIO *p) : m_p(p) { SetName("sounds"); }
	void Run(void)
	{
		unsigned t0 = CTimer::GetClockTicks();
		plat_file *f = plat_fopen(m_p->m_Path, false);
		if (!f) {
			m_p->m_nState = 3;
			return;
		}
		size_t n = (size_t) plat_fsize(f), got = 0;
		char *data = n && n < (100u << 20) ? (char *) malloc(n) : 0;
		while (data && got < n) {                /* in pieces: the picture goes on in between */
			size_t k = plat_fread_at(f, got, data + got, n - got < 65536 ? n - got : 65536);
			if (!k) break;
			got += k;
			CScheduler::Get()->Yield();
		}
		plat_fclose(f);
		m_p->m_nState = data && got == n && midicard_sounds(data, (unsigned) n) ? 2 : 4;
		free(data);
		CLogger::Get()->Write("midi", LogNotice, "%s: %s, %u ms", m_p->m_Path, m_p->m_nState == 2 ? "ready" : "not a sound font",
		                      (CTimer::GetClockTicks() - t0) / 1000);
	}
private:
	CMIDIIO *m_p;
};

void CMIDIIO::LoadSounds(const char *path)
{
	if (m_nState == 1) {
		return;
	}
	snprintf(m_Path, sizeof m_Path, "%s", path);
	m_nState = 1;
	new CSoundsTask(this);
}

const char *CMIDIIO::State(void) const
{
	static const char *const ES[] = { "sin cargar", "cargando...", "listos", "no está el fichero", "no es un .sf2 válido" };
	static const char *const EN[] = { "not loaded", "loading...", "ready", "the file is missing", "not a valid .sf2" };
	return L(ES[m_nState], EN[m_nState]);
}

/* ---- devices ------------------------------------------------------------------------------ */

void CMIDIIO::Removed(CDevice *, void *pContext) { ((CMIDIIO *) pContext)->m_pUSB = 0; }

void CMIDIIO::PacketHandler(unsigned, u8 *pPacket, unsigned nLength)
{
	for (unsigned i = 0; i < nLength; i++) {
		midicard_put(pPacket[i]);
	}
}

void CMIDIIO::PollDevices(void)
{
	if (!m_pUSB && m_pSet && m_pSet->midi_addr) {
		CUSBMIDIDevice *p = (CUSBMIDIDevice *) CDeviceNameService::Get()->GetDevice("umidi1", FALSE);
		if (p) {
			p->RegisterRemovedHandler(Removed, this);
			p->RegisterPacketHandler(PacketHandler);
			m_pUSB = p;
		}
	}
}

void CMIDIIO::Poll(void)
{
	u8 b[64];
	unsigned n;
	while ((n = midicard_take(b, sizeof b)) != 0) {
		if (m_pSerial) {
			m_pSerial->Write(b, n);          /* (with interrupts: it does not wait) */
		} else {
			for (unsigned i = 0; i < n; i++) {
				unsigned len = Feed(b[i]);
				if (len) SendUSB(len);
			}
		}
	}
}

void CMIDIIO::SendUSB(unsigned n)
{
	CUSBMIDIDevice *p = m_pUSB;
	if (p) {
		p->SendPlainMIDI(0, m_Msg, n);
	}
}

/* USB wants whole messages, each with its status byte */
static unsigned data_bytes(u8 status)
{
	if (status < 0xF0) return (status & 0xE0) == 0xC0 ? 1 : 2;
	return status == 0xF2 ? 2 : status == 0xF1 || status == 0xF3 ? 1 : 0;
}

unsigned CMIDIIO::Feed(u8 b)
{
	if (b >= 0xF8) {                                 /* real time: alone, at any moment */
		if (m_pUSB) m_pUSB->SendPlainMIDI(0, &b, 1);
		return 0;
	}
	if (m_bSysEx && (b < 0x80 || b == 0xF7)) {
		if (m_nLen < sizeof m_Msg) m_Msg[m_nLen] = b;
		m_nLen++;
		if (b != 0xF7) return 0;
		m_bSysEx = false;
		unsigned n = m_nLen;
		m_nLen = 0;
		return n <= sizeof m_Msg ? n : 0;        /* (too long: thrown away) */
	}
	if (b >= 0x80) {
		m_bSysEx = b == 0xF0;
		m_nStatus = b < 0xF0 ? b : 0;
		m_Msg[0] = b;
		m_nLen = b == 0xF7 ? 0 : 1;
		m_nNeed = data_bytes(b);
		return b == 0xF6 ? 1 : 0;
	}
	if (m_nLen == 0) {                               /* running status */
		if (!m_nStatus) return 0;
		m_Msg[0] = m_nStatus;
		m_nLen = 1;
		m_nNeed = data_bytes(m_nStatus);
	}
	m_Msg[m_nLen++] = b;
	if (m_nLen <= m_nNeed) return 0;
	m_nLen = 0;
	return m_nNeed + 1;
}
