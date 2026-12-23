/*
 * modem.h - the modem behind the X16's network card: Hayes commands over the Pi's network
 *
 * Follows Zimodem (Bo Zimmerman), which is what the real card has: the commands that terminal
 * programs use, with its answers. ATD"host:port" (ATDT: telnet), +++, ATH, ATO, ATA<port> to
 * listen, ATI, ATE, ATQ, ATV, ATX, ATR, ATS, ATW, ATC, ATZ. It runs as a task on core 0.
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#ifndef X16METAL_MODEM_H
#define X16METAL_MODEM_H

#include <circle/net/socket.h>
#include <circle/net/ipaddress.h>
#include <circle/sched/task.h>
#include "../settings.h"

class CModem : public CTask
{
public:
	explicit CModem(const TSettings *pSettings);
	void Run(void) override;
	static CModem *Get(void) { return s_pThis; }
	bool Online(void) const { return m_pSocket != 0; }
	const char *Peer(void) const { return m_Peer; }          /* "host:port" */

private:
	friend class CModemListener;
	void Defaults(void);
	void Print(const char *fmt, ...) __attribute__((format(printf, 2, 3)));    /* \n: the line end chosen with ATR */
	void Char(u8 c);
	void Result(int code);
	void Connected(void);
	void Command(u8 c);                      /* a byte in command mode          */
	void Stream(u8 c);                       /* a byte while connected          */
	void Line(char *line);                   /* AT...                           */
	int  Dial(const char *arg, bool stream);
	void HangUp(bool tell);
	void FromNet(const u8 *p, unsigned n);
	void Flush(void);                        /* what is waiting for the network */
	void Telnet(u8 cmd, u8 opt);
	void Info(int n);
	void Networks(void);

	const TSettings *m_pSet;
	CSocket *m_pSocket;
	CSocket *volatile m_pCaller;             /* somebody is ringing             */
	volatile u16 m_nListen;                  /* port, 0 = not listening         */
	char m_Peer[80];
	bool m_bStream, m_bTelnet, m_bAnswered;
	unsigned m_nId;

	bool m_bEcho, m_bQuiet, m_bNumeric, m_bExtended;
	int  m_nEOL;
	int  m_S[8];
	char m_Line[256], m_Last[256];
	unsigned m_nLine;

	u8   m_Out[1024];
	unsigned m_nOut;
	unsigned m_nPlus;                        /* pluses so far, and when the last byte came */
	unsigned m_nLastByte;
	unsigned m_nRing, m_nRings;
	int  m_nTel;                             /* telnet parser                   */
	u8   m_TelCmd;
	u32  m_nWill, m_nDo;                     /* options already answered        */
	unsigned m_nResets;
	static CModem *s_pThis;
};

#endif
