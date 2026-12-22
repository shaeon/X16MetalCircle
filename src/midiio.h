/* midiio.h - MIDI in and out of the Pi (core 0): USB devices, the GPIO14 pin, and the sounds */
#ifndef X16METAL_MIDIIO_H
#define X16METAL_MIDIIO_H

#include <circle/serial.h>
#include <circle/usb/usbmidi.h>
#include "settings.h"

class CMIDIIO
{
public:
	CMIDIIO(void);
	/* pSerial: the UART of GPIO14, already at 31250 baud, or 0 */
	void Start(const TSettings *pSettings, CSerialDevice *pSerial);
	void Poll(void);                         /* all the time: sends what the X16 sent */
	void PollDevices(void);                  /* 100 times per second: hot plug        */
	bool HasUSB(void) const { return m_pUSB != 0; }
	static CMIDIIO *Get(void) { return s_pThis; }
	/* reads the .sf2 in a task; State(): what there is, for the menu */
	void LoadSounds(const char *path);
	const char *State(void) const;

private:
	friend class CSoundsTask;
	static void PacketHandler(unsigned nCable, u8 *pPacket, unsigned nLength);
	static void Removed(CDevice *pDevice, void *pContext);
	unsigned Feed(u8 b);                     /* collects whole messages: the length when there is one */
	void SendUSB(unsigned n);

	const TSettings *m_pSet;
	CSerialDevice *m_pSerial;
	CUSBMIDIDevice *volatile m_pUSB;
	char m_Path[200];
	volatile int m_nState;                   /* 0 nothing, 1 loading, 2 there, 3 no file, 4 not good */
	u8 m_Msg[260];
	unsigned m_nLen, m_nNeed;
	u8 m_nStatus;
	bool m_bSysEx;
	static CMIDIIO *s_pThis;
};

#endif
