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

	CTimer          m_Timer;
	CSerialDevice   m_Serial;
	CLogger         m_Logger;
	CUSBHCIDevice   m_USB;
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
	uint8_t        *m_pRom;
	unsigned        m_nRomSize;
};

#endif
