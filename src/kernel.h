/* kernel.h - Circle application object of X16MetalCircle */
#ifndef X16METAL_KERNEL_H
#define X16METAL_KERNEL_H

#include <circle/actled.h>
#include <circle/koptions.h>
#include <circle/devicenameservice.h>
#include <circle/nulldevice.h>
#include <circle/exceptionhandler.h>
#include <circle/interrupt.h>
#include <circle/serial.h>
#include <circle/timer.h>
#include <circle/logger.h>
#include <circle/usb/usbhcidevice.h>
#include <circle/usb/usbserial.h>
#include <circle/input/console.h>
#include <SDCard/emmc.h>
#include <fatfs/ff.h>
#include <circle_glue.h>
#include <stdlib.h>
#include <circle/cputhrottle.h>
#include <circle/multicore.h>
#include <circle/memory.h>
#include "display.h"
#include "input.h"
#include "menu.h"
#include "settings.h"
#include "audio_out.h"
#include "governor.h"
#include "net/network.h"
#include "midiio.h"
#include <circle/sched/scheduler.h>

#include "version.h"
#include "exclusions.h"
#include "update/update.h"

class CKernel;

/* Core roles: 0 = this app (USB, menu, SD, display, audio IRQ),
 * 1 = machine (CPU, VIA, VERA state, audio mixer), 2 and 3 = VERA renderers. */
class CX16Cores : public CMultiCoreSupport
{
public:
	CX16Cores(CMemorySystem *pMemory) : CMultiCoreSupport(pMemory) {}
	void Run(unsigned nCore);
};

/* What is logged and printed goes to the serial port (GPIO14), unless MIDI has it. Until the
 * settings are read it waits here. */
class CLogOutput : public CDevice
{
public:
	CLogOutput(void) : m_pTarget(0), m_nHeld(0) {}
	int Write(const void *pBuffer, size_t nCount) override
	{
		if (m_pTarget) return m_pTarget->Write(pBuffer, nCount);
		for (size_t i = 0; i < nCount && m_nHeld < sizeof m_Held; i++) m_Held[m_nHeld++] = ((const char *) pBuffer)[i];
		return (int) nCount;
	}
	void SetTarget(CDevice *p)
	{
		m_pTarget = p;
		if (m_nHeld) p->Write(m_Held, m_nHeld);
		m_nHeld = 0;
	}
private:
	CDevice *m_pTarget;
	unsigned m_nHeld;
	char m_Held[4096];
};

/* minimal stand-in for circle-stdlib's CStdlibApp (avoids its WLAN/network headers) */
class CStdlibApp
{
public:
	enum TShutdownMode { ShutdownNone, ShutdownHalt, ShutdownReboot };
	CStdlibApp(const char *) {}
	virtual ~CStdlibApp(void) {}
	virtual bool Initialize(void) { return mInterrupt.Initialize(); }
	virtual void Cleanup(void) {}
	virtual TShutdownMode Run(void) = 0;
protected:
	CActLED            mActLED;
	CKernelOptions     mOptions;
	CDeviceNameService mDeviceNameService;
	CNullDevice        mNullDevice;
	CExceptionHandler  mExceptionHandler;
	CInterruptSystem   mInterrupt;
};

class CKernel : public CStdlibApp
{
public:
	CKernel(void);
	bool Initialize(void);
	TShutdownMode Run(void);

private:
	bool LoadRom(void);
	void Fatal(const char *msg);
	void SetClock(unsigned nMHz);
	void ClockAndHeat(unsigned nTicks);     /* clock governor, temperature, log */
	void LogHeat(unsigned nSeconds);
	void PollSerial(void);
	void WebRequest(void);                  /* what the web page asked for */
	void Housekeeping(void);                /* once a second: clock chip, battery-backed RAM */

	CTimer          m_Timer;
	CLogOutput      m_LogOut;
	CSerialDevice  *m_pSerial;
	CLogger         m_Logger;
	CUSBHCIDevice   m_USB;
	CUpdate         m_Update;           /* new versions from GitHub */
	CExclusions     m_Exclusions;       /* files not to be shown (excluir.txt) */
	CScheduler      m_Scheduler;        /* the network's tasks share core 0 with the main loop */
	CNetworkManager m_Net;
	CEMMCDevice     m_EMMC;
	FATFS           m_FileSystem;
	CConsole        m_Console;
	CMIDIIO         m_MIDI;
	CCPUThrottle    m_Throttle;
	CX16Display    *m_pDisplay;
	CX16Input      *m_pInput;
	CX16Menu       *m_pMenu;
	CX16Cores      *m_pCores;
	CX16PWMSound   *m_pPWM;
	CX16HDMISound  *m_pHDMI;
	TSettings       m_Settings;
	governor_t      m_Governor;
	unsigned        m_nMHz;             /* measured clock */
	bool            m_bResting;         /* menu open: clock at the minimum */
	bool            m_bUpdating;        /* ...except while an update is on its way */
	bool            m_bUpdateAsked;
	unsigned m_nPasses = 0, m_nPassMax = 0, m_nPassSlow = 0;   /* of the loop of core 0, for temp.csv */
	int             m_nBootMode;        /* HDMI mode that the Pi started with */
	unsigned        m_nTemp;
	unsigned        m_nLoad[3];         /* %: machine core, renderers */
	unsigned        m_nLate;            /* late frames since the last log line */
	unsigned        m_nUnder, m_nOver;  /* sound gaps and skips since the last log line */
	unsigned        m_nGlitchLines;
	unsigned        m_nTickLoad, m_nTickTherm, m_nTickLog;
	unsigned        m_nLogRows;
	unsigned        m_nLogDrawn;
	char            m_LogText[8192];
	uint8_t         m_NVRAM[64];
	unsigned        m_nNVRAMAge;        /* seconds since it changed, 0 = saved */
	unsigned        m_nSeconds;
	bool            m_bTimeKnown;
	unsigned        m_nSerialBaud;
	uint8_t        *m_pRom;
	unsigned        m_nRomSize;
};

#endif
