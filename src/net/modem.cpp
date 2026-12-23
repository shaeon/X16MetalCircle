/*
 * modem.cpp - see modem.h
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#include "modem.h"
#include "network.h"
#include <circle/net/dnsclient.h>
#include <circle/net/in.h>
#include <circle/sched/scheduler.h>
#include <circle/timer.h>
#include <circle/logger.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
extern "C" {
#include "../serialcard.h"
}

enum { OK = 0, CONNECT = 1, RING = 2, NO_CARRIER = 3, ERROR = 4, BUSY = 7, NO_ANSWER = 8, NOTHING = -1 };
enum { IAC = 255, DONT = 254, DO = 253, WONT = 252, WILL = 251, SB = 250, SE = 240 };
#define GUARD 80                                 /* silence around +++, in 1/100 s */

CModem *CModem::s_pThis = 0;

/* Waits for calls (ATA<port>); the modem's task takes them. */
class CModemListener : public CTask
{
public:
	CModemListener(CModem *p, u16 port) : m_p(p), m_nPort(port) { SetName("ring"); }
	void Run(void)
	{
		CSocket s(CNetworkManager::Get()->GetNet(), IPPROTO_TCP);
		if (s.Bind(m_nPort) < 0 || s.Listen(2) < 0) {
			m_p->m_nListen = 0;
			return;
		}
		for (;;) {
			CIPAddress ip;
			u16 port;
			CSocket *c = s.Accept(&ip, &port);
			if (!c) {
				CScheduler::Get()->MsSleep(100);
			} else if (m_p->m_pCaller || m_p->m_pSocket || m_p->m_nListen != m_nPort) {
				if (m_p->m_nListen) c->Send("BUSY\r\n", 6, MSG_DONTWAIT);
				CScheduler::Get()->MsSleep(100);
				delete c;
			} else {
				m_p->m_pCaller = c;
			}
		}
	}
private:
	CModem *m_p;
	u16 m_nPort;
};

CModem::CModem(const TSettings *s)
:	m_pSet(s), m_pSocket(0), m_pCaller(0), m_nListen(0), m_bStream(false), m_bTelnet(false), m_bAnswered(false), m_nId(0),
	m_nLine(0), m_nOut(0), m_nPlus(0), m_nLastByte(0), m_nRing(0), m_nRings(0), m_nTel(0), m_TelCmd(0), m_nWill(0), m_nDo(0),
	m_nResets(serialcard_resets())
{
	SetName("modem");
	s_pThis = this;
	m_Peer[0] = m_Line[0] = m_Last[0] = 0;
	Defaults();
}

void CModem::Defaults(void)
{
	static const int S[8] = { 0, 0, '+', 13, 10, 8, 0, 0 };
	m_bEcho = m_bExtended = true;
	m_bQuiet = m_bNumeric = false;
	m_nEOL = 1;
	memcpy(m_S, S, sizeof m_S);
}

/* ---- to the X16 ------------------------------------------------------------------- */

void CModem::Char(u8 c)
{
	unsigned t0 = CTimer::Get()->GetTicks();
	while (!serialcard_put(0, c)) {                  /* it is not reading: wait, but not for ever */
		if (CTimer::Get()->GetTicks() - t0 > 200) return;
		CScheduler::Get()->MsSleep(5);
	}
}

void CModem::Print(const char *fmt, ...)
{
	static const char *const EOL[4] = { "\r", "\r\n", "\n\r", "\n" };
	char t[300];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(t, sizeof t, fmt, ap);
	va_end(ap);
	for (const char *p = t; *p; p++) {
		if (*p == '\n') {
			for (const char *e = EOL[m_nEOL]; *e; e++) Char((u8) *e);
		} else {
			Char((u8) *p);
		}
	}
}

void CModem::Result(int code)
{
	if (m_bQuiet || code == NOTHING) return;
	if (m_bNumeric) {
		Print("\n%d\n", code);
		return;
	}
	const char *t = code == OK ? "OK" : code == RING ? "RING" : code == NO_CARRIER ? "NO CARRIER" : code == BUSY ? "BUSY" : code == NO_ANSWER ? "NO ANSWER" : "ERROR";
	Print("\n%s\n", t);
}

void CModem::Connected(void)                             /* CONNECT, and from here on, data */
{
	m_bStream = true;
	m_nPlus = 0;
	m_nLastByte = CTimer::Get()->GetTicks();
	serialcard_lines(0, true, false);
	if (m_bQuiet) return;
	if (m_bNumeric) Print("\n%s", m_bExtended ? "5" : "1");
	else Print("\nCONNECT");
	if (m_bExtended) Print(" %u", m_nId);
	Print("\n");
}

/* ---- the connection ------------------------------------------------------------------- */

void CModem::Flush(void)
{
	if (m_nOut && m_pSocket) {
		if (m_pSocket->Send(m_Out, m_nOut, 0) < 0) {
			m_nOut = 0;
			HangUp(true);
			return;
		}
	}
	m_nOut = 0;
}

void CModem::HangUp(bool tell)
{
	bool was = m_pSocket != 0;
	delete m_pSocket;                                /* closes it */
	m_pSocket = 0;
	m_bStream = m_bTelnet = false;
	m_nOut = 0;
	serialcard_lines(0, false, false);
	if (was && tell) Result(NO_CARRIER);
}

/* "host", "host:port" or an address */
int CModem::Dial(const char *arg, bool stream)
{
	char host[80];
	unsigned port = 23, n = 0;
	CNetSubSystem *net = CNetworkManager::Get()->GetNet();
	while (*arg == ' ' || *arg == '"') arg++;
	while (*arg && *arg != ':' && *arg != '"' && *arg != ' ' && n < sizeof host - 1) host[n++] = *arg++;
	host[n] = 0;
	if (*arg == ':') port = (unsigned) atoi(arg + 1);
	if (!n || !port || port > 65535) return ERROR;
	if (!net) return NO_CARRIER;
	HangUp(false);
	CIPAddress ip;
	CDNSClient dns(net);
	if (!dns.Resolve(host, &ip)) return NO_ANSWER;
	CSocket *s = new CSocket(net, IPPROTO_TCP);
	if (s->Connect(ip, (u16) port) < 0) {
		delete s;
		return NO_ANSWER;
	}
	m_pSocket = s;
	m_nId++;
	m_bAnswered = false;
	m_nTel = 0;
	m_nWill = m_nDo = 0;
	snprintf(m_Peer, sizeof m_Peer, "%.70s:%u", host, port);
	CLogger::Get()->Write("modem", LogNotice, "connected to %s", m_Peer);
	Connected();
	m_bStream = stream;
	return NOTHING;
}

/* telnet: the options that make sense for a plain terminal */
void CModem::Telnet(u8 cmd, u8 opt)
{
	u8 answer = 0;
	u32 bit = opt < 32 ? 1u << opt : 0;
	if (cmd == DO || cmd == DONT) {                  /* what we do: binary, no go-ahead, terminal type */
		bool yes = cmd == DO && (opt == 0 || opt == 3 || opt == 24);
		if (bit && (m_nWill & bit) && yes) return;       /* said already: no loops */
		if (cmd == DONT && !(m_nWill & bit)) return;
		m_nWill = yes ? m_nWill | bit : m_nWill & ~bit;
		answer = yes ? WILL : WONT;
	} else {                                         /* what they do: binary, echo, no go-ahead */
		bool yes = cmd == WILL && (opt == 0 || opt == 1 || opt == 3);
		if (bit && (m_nDo & bit) && yes) return;
		if (cmd == WONT && !(m_nDo & bit)) return;
		m_nDo = yes ? m_nDo | bit : m_nDo & ~bit;
		answer = yes ? DO : DONT;
	}
	u8 out[3] = { IAC, answer, opt };
	m_pSocket->Send(out, 3, 0);
}

void CModem::FromNet(const u8 *p, unsigned n)
{
	for (; n && m_pSocket; n--, p++) {
		if (!m_bTelnet) {
			Char(*p);
			continue;
		}
		switch (m_nTel) {
		case 0:
			if (*p == IAC) m_nTel = 1;
			else Char(*p);
			break;
		case 1:                                  /* after IAC */
			m_TelCmd = *p;
			m_nTel = 0;
			if (*p == IAC) Char(IAC);
			else if (*p >= WILL && *p <= DONT) m_nTel = 2;
			else if (*p == SB) m_nTel = 3;
			break;
		case 2:
			m_nTel = 0;
			Telnet(m_TelCmd, *p);
			break;
		case 3:                                  /* a subnegotiation: which one */
			m_TelCmd = *p;
			m_nTel = 4;
			break;
		case 4:
			if (*p == 1 && m_TelCmd == 24) {         /* "send me your terminal type" */
				static const u8 type[] = { IAC, SB, 24, 0, 'a', 'n', 's', 'i', IAC, SE };
				m_pSocket->Send(type, sizeof type, 0);
			}
			m_nTel = *p == IAC ? 6 : 5;
			break;
		case 5: if (*p == IAC) m_nTel = 6; break;
		case 6: m_nTel = *p == SE ? 0 : 5; break;
		}
	}
}

/* ---- from the X16 ------------------------------------------------------------------------- */

void CModem::Stream(u8 c)
{
	unsigned now = CTimer::Get()->GetTicks(), quiet = now - m_nLastByte;
	if (c == (u8) m_S[2] && (m_nPlus ? m_nPlus < 3 : quiet >= GUARD)) m_nPlus++;
	else m_nPlus = 0;
	m_nLastByte = now;
	if (m_bTelnet && c == IAC) m_Out[m_nOut++] = IAC;
	m_Out[m_nOut++] = c;
	if (m_nOut > sizeof m_Out - 4) Flush();
}

void CModem::Command(u8 c)
{
	m_nLastByte = CTimer::Get()->GetTicks();
	if (c == (u8) m_S[3] || c == '\n') {
		if (c == '\n' && !m_nLine) return;       /* the second half of CR LF */
		if (m_bEcho) Print("\n");
		m_Line[m_nLine] = 0;
		m_nLine = 0;
		Line(m_Line);
	} else if (c == (u8) m_S[5] || c == 8 || c == 20 || c == 127) {
		if (m_nLine) {
			m_nLine--;
			if (m_bEcho) Char(c);
		}
	} else if (c >= 32 && m_nLine < sizeof m_Line - 1) {
		if (m_bEcho) Char(c);
		m_Line[m_nLine++] = (char) c;
		if (m_nLine == 2 && (m_Line[0] | 32) == 'a' && m_Line[1] == '/') {   /* the last one again */
			m_nLine = 0;
			strcpy(m_Line, m_Last);
			Line(m_Line);
		}
	}
}

void CModem::Info(int n)
{
	const CNetworkManager *net = CNetworkManager::Get();
	switch (n) {
	case 0:
		Print("\nX16MetalCircle modem (Zimodem commands)\n");
		if (net->IsRunning()) Print("CONNECTED TO %s (%s)\n", net->IsWiFi() ? "WIFI" : "CABLE", net->GetIPAddress());
		else Print("NO NETWORK\n");
		Print("READY.\n");
		break;
	case 1: case 5:
		Print("ATB%uE%dQ%dV%dX%dF0R%dS0=%dS2=%dS3=%dS4=%dS5=%d\n", serialcard_baud(0), m_bEcho, m_bQuiet, !m_bNumeric, m_bExtended, m_nEOL, m_S[0], m_S[2], m_S[3], m_S[4], m_S[5]);
		break;
	case 2: Print("%s\n", net->GetIPAddress()); break;
	case 3: Print("%s\n", net->IsWiFi() ? "WIFI" : "CABLE"); break;
	case 4: Print("4.0\n"); break;
	case 7: {
		CString *t = CTimer::Get()->GetTimeString();
		if (t) Print("%s\n", (const char *) *t);
		delete t;
		break;
	}
	}
}

void CModem::Networks(void)
{
	TWiFiScanEntry *e = new TWiFiScanEntry[24];
	unsigned n = 0;
	const char *why;
	if (CNetworkManager::Get()->ScanWiFi(e, 24, &n, &why)) {
		for (unsigned i = 0; i < n; i++) Print("%s (%d)%s\n", e[i].SSID, e[i].nRSSI, e[i].bOpen ? " " : "*");
	}
	delete[] e;
}

void CModem::Line(char *line)
{
	char *p = line;
	while (*p && !((p[0] | 32) == 'a' && (p[1] | 32) == 't')) p++;
	if (!*p) {
		return;                                  /* no AT: nothing */
	}
	if (line != m_Last) snprintf(m_Last, sizeof m_Last, "%s", p);
	p += 2;
	int r = OK;
	while (*p && r == OK) {
		char c = (char) tolower(*p++);
		if (c == ' ') continue;
		if (c == '&' || c == '+' || c == '%') {          /* extended: known ones do nothing here */
			char d = (char) tolower(*p);
			if (c == '&' && d == 'f') Defaults();
			else if (c == '&' && strchr("wlkcdpsuv", d) && d) { }
			else if (c == '+' && !strncasecmp(p, "config", 6)) {
				Print("\nThe network is set up in the emulator's menu (F12).\n");
			} else r = ERROR;
			while (*p && *p != ' ') p++;
			continue;
		}
		if (c == 'd' || c == 'c' || c == 'w') {          /* the rest of the line, or what is in quotes */
			static const char MODS[] = "tTpPeExXrRsS,";
			bool telnet = false;
			char *q = p;
			while (*q && strchr(MODS, *q)) q++;
			if (*q && !strchr(" \"0123456789", *q)) {       /* a name without quotes: ATDTexample.com */
				q = p + (tolower(*p) == 't' || tolower(*p) == 'p');
			}
			for (; p < q; p++) {
				if (tolower(*p) == 't') telnet = true;
			}
			while (*p == ' ') p++;
			char arg[200];
			unsigned n = 0;
			bool quoted = *p == '"';
			if (quoted) p++;
			while (*p && !(quoted && *p == '"') && n < sizeof arg - 1) arg[n++] = *p++;
			arg[n] = 0;
			if (*p == '"') p++;
			if (c == 'w') {
				if (n) r = ERROR;                /* the networks are chosen in the menu */
				else Networks();
			} else if (!n || !strcmp(arg, "0")) {
				if (c == 'c') {
					if (m_pSocket) Print("CONNECTED %u %s\n", m_nId, m_Peer);
					if (m_nListen) Print("LISTENING 0 *:%u\n", m_nListen);
				} else if (m_pSocket) {
					Connected();
					r = NOTHING;
				} else {
					r = ERROR;
				}
			} else {
				r = Dial(arg, c == 'd');
				if (r == NOTHING) m_bTelnet = telnet;
			}
			continue;
		}
		bool given = isdigit((unsigned char) *p);
		int v = given ? (int) strtol(p, &p, 10) : 0;
		switch (c) {
		case 'e': m_bEcho = v != 0; break;
		case 'q': m_bQuiet = v != 0; break;
		case 'v': m_bNumeric = v == 0; break;
		case 'x': m_bExtended = v != 0; break;
		case 'r': m_nEOL = v & 3; break;
		case 'b': case 'f': case 'l': case 'm': case 'n': break;
		case 'i': Info(v); break;
		case 'h': HangUp(false); break;
		case 'z': HangUp(false); m_nListen = 0; Defaults(); break;
		case 's':
			if (*p == '?') {
				Print("\n%d\n", v < 8 ? m_S[v] : 0);
				p++;
			} else if (*p == '=') {
				int x = (int) strtol(p + 1, &p, 10);
				if (v < 8) m_S[v] = x & 255;
			} else {
				r = ERROR;
			}
			break;
		case 'o':
			if (m_pSocket) {
				Connected();
				r = NOTHING;
			} else {
				r = ERROR;
			}
			break;
		case 'a':
			if (v) {
				if (!CNetworkManager::Get()->GetNet() || v > 65535) {
					r = ERROR;
				} else if (m_nListen != v) {
					static u16 opened[4];            /* a port, once open, stays: it only answers BUSY */
					m_nListen = (u16) v;
					int i = 0;
					while (i < 4 && opened[i] && opened[i] != v) i++;
					if (i == 4) { m_nListen = 0; r = ERROR; }
					else if (!opened[i]) { opened[i] = (u16) v; new CModemListener(this, (u16) v); }
				}
			} else if (m_pCaller) {
				HangUp(false);
				m_pSocket = m_pCaller;
				m_pCaller = 0;
				m_nId++;
				m_bAnswered = true;
				m_nRings = 0;
				strcpy(m_Peer, "caller");
				Connected();
				r = NOTHING;
			}
			break;
		default: r = ERROR; break;
		}
	}
	Result(r);
}

/* ---- the task -------------------------------------------------------------------------------- */

void CModem::Run(void)
{
	static u8 in[2048];                              /* (a segment that does not fit would be cut) */
	for (;;) {
		bool did = false;
		if (serialcard_resets() != m_nResets) {          /* the X16 starts again: so do we */
			m_nResets = serialcard_resets();
			HangUp(false);
			Defaults();
			m_nLine = 0;
		}
		int c;
		for (unsigned n = 0; n < 1000 && (c = serialcard_get(0)) >= 0; n++) {
			if (m_bStream) Stream((u8) c);
			else Command((u8) c);
			did = true;
		}
		Flush();
		unsigned now = CTimer::Get()->GetTicks();
		if (m_bStream && m_nPlus == 3 && now - m_nLastByte >= GUARD) {
			m_bStream = false;                       /* still connected: ATO goes back */
			m_nPlus = 0;
			Result(OK);
		}
		if (m_pSocket && m_bStream && serialcard_room(0) > sizeof in) {
			int n = m_pSocket->Receive(in, sizeof in, MSG_DONTWAIT);
			if (n > 0) {
				FromNet(in, (unsigned) n);
				did = true;
			} else if (n < 0) {
				HangUp(true);
			}
		}
		if (m_pCaller && !m_pSocket && now - m_nRing >= 300) {   /* RING every three seconds */
			m_nRing = now;
			serialcard_lines(0, false, true);
			Result(RING);
			CScheduler::Get()->MsSleep(100);
			serialcard_lines(0, false, false);
			if (++m_nRings == (unsigned) m_S[0]) {           /* S0: answer by itself */
				char a[] = "ATA";
				Line(a);
			} else if (m_nRings > 10) {
				delete m_pCaller;
				m_pCaller = 0;
				m_nRings = 0;
			}
		}
		if (!did) {
			CScheduler::Get()->MsSleep(serialcard_baud(0) ? 2 : 100);
		} else {
			CScheduler::Get()->Yield();
		}
	}
}
