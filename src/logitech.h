/* logitech.h - Logitech K400 Plus: F1-F12 without the Fn key (from ZXMetalCircle) */
#ifndef X16METAL_LOGITECH_H
#define X16METAL_LOGITECH_H

#include <circle/usb/usbkeyboard.h>
#include <circle/usb/usbendpoint.h>
#include <circle/usb/usbrequest.h>

class CLogitechFn
{
public:
	CLogitechFn(void);
	void Attach(CUSBKeyboardDevice *pKeyboard);     /* core 0: a keyboard was connected (any one) */
	void Detach(void);                              /* it was removed, or there is another one    */
	void Set(bool on);                              /* F1-F12 without Fn, or as it comes          */
	void KeyReport(void);                           /* from the keyboard handler                  */
	void Poll(void);                                /* core 0                                     */

private:
	enum { QUEUE = 8, REPORT = 20, BUF = 64 };
	void SendFn(void);
	void Listen(void);
	int  SendReport(const u8 *pReport);
	boolean StartRead(void);
	static void Completion(CUSBRequest *pURB, void *pParam, void *pContext);

	CUSBKeyboardDevice *volatile m_pKeyboard;       /* only on a Unifying receiver */
	bool m_bOn, m_bRestore;
	volatile bool m_bResend, m_bListening;
	volatile unsigned m_nLastReport;
	u8 m_nDevice;
	volatile unsigned m_nTries;
	unsigned m_nRetryAt;                            /* 0 = none */
	volatile unsigned m_nGen;
	unsigned m_nErrors;
	CUSBEndpoint *m_pEndpoint;
	u8 *m_pBuffer;
	u8 m_Queue[QUEUE][REPORT];
	volatile unsigned m_nIn, m_nOut;
};

#endif
