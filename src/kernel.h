/* kernel.h - Circle application object of x16metal */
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
#include <circle/sched/scheduler.h>

#define X16METAL_VERSION "test 3 (22-Dec-2026)"

class CKernel;

/* Core roles: 0 = this app (USB, menu, SD, display, audio IRQ),
 * 1 = machine (CPU, VIA, VERA state, audio mixer), 2 and 3 = VERA renderers. */
class CX16Cores : public CMultiCoreSupport
{
public:
	CX16Cores(CMemorySystem *pMemory) : CMultiCoreSupport(pMemory) {}
	void Run(unsigned nCore);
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
	void Housekeeping(void);                /* once a second: clock chip, battery-backed RAM */

	CTimer          m_Timer;
	CSerialDevice   m_Serial;
	CLogger         m_Logger;
	CUSBHCIDevice   m_USB;
	CScheduler      m_Scheduler;        /* the network's tasks share core 0 with the main loop */
	CNetworkManager m_Net;
	CEMMCDevice     m_EMMC;
	FATFS           m_FileSystem;
	CConsole        m_Console;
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
	unsigned        m_nTemp;
	unsigned        m_nLoad[3];         /* %: machine core, renderers */
	unsigned        m_nLate;            /* late frames since the last log line */
	unsigned        m_nTickLoad, m_nTickTherm, m_nTickLog;
	unsigned        m_nLogRows;
	unsigned        m_nLogDrawn;
	char            m_LogText[8192];
	uint8_t         m_NVRAM[64];
	unsigned        m_nNVRAMAge;        /* seconds since it changed, 0 = saved */
	unsigned        m_nSeconds;
	bool            m_bTimeKnown;
	uint8_t        *m_pRom;
	unsigned        m_nRomSize;
};

#endif
