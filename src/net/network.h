/*
 * network.h - the Pi's network: WiFi or cable, time (NTP), mDNS and the web page
 *
 * Circle's network is cooperative: its tasks (DHCP, WPA, web server...) only run when the
 * core 0 loop calls CScheduler::Yield(). Everything here runs on core 0, so there are no
 * races with the menu or with FatFs. The network starts in a task of its own: loading the
 * WiFi chip's firmware takes a couple of seconds.
 *
 * From ZXMetalCircle (Shaeon, Carlos Palmero), adapted.
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#ifndef X16METAL_NETWORK_H
#define X16METAL_NETWORK_H

#include <circle/net/netsubsystem.h>
#include <circle/sched/task.h>
#include <circle/string.h>
#include "wificonfig.h"
#include "../settings.h"

struct TWiFiScanEntry {
	char SSID[WIFI_SSID_MAX + 1];
	int  nRSSI;              /* dBm */
	boolean bOpen;           /* no password */
};

enum TNetState { NetStateOff, NetStateStarting, NetStateNoHardware, NetStateNoConfig, NetStateNoFirmware,
                 NetStateConnecting, NetStateRunning, NetStateError };

class CBcm4343Device;
class CWPASupplicant;

class CNetworkManager
{
public:
	explicit CNetworkManager(const TSettings *pSettings);
	static CNetworkManager *Get(void) { return s_pThis; }

	void Start(void);                        /* returns at once: it goes on in a task */
	void Process(void);                      /* now and then: starts the services once connected */

	TNetState   GetState(void) const { return m_State; }
	bool        IsRunning(void) const { return m_State == NetStateRunning; }
	bool        IsWiFi(void) const { return m_bWiFi; }
	int         GetSignal(void);             /* of the WiFi in use, dBm; 0 = not known */
	const char *GetIPAddress(void) const { return m_IPAddress; }
	const char *GetStateText(void) const;    /* for the menu */
	CNetSubSystem *GetNet(void) const { return m_State == NetStateRunning ? m_pNet : 0; }

	/* saved WiFi networks (SD:/wpa_supplicant.conf). Load: FALSE if the file makes no sense */
	static boolean LoadWiFiConfig(CWiFiConfig *pConfig);
	static boolean SaveWiFiConfig(const CWiFiConfig &Config);
	static boolean ModelHasWiFi(void);
	/* takes a few seconds, with the tasks running. Strongest first. *ppError: why not */
	boolean ScanWiFi(TWiFiScanEntry *pEntries, unsigned nMax, unsigned *pCount, const char **ppError);

private:
	friend class CNetStartTask;
	void Bring(void);                        /* the start itself (task) */

	const TSettings *m_pSet;
	volatile TNetState m_State;
	boolean m_bWiFi, m_bServices;
	const char *m_pError;
	CBcm4343Device *m_pWLAN;
	CNetSubSystem *m_pNet;
	CWPASupplicant *m_pSupplicant;
	void WiFiLog(const char *fmt, ...);      /* why it does not connect: SD:/x16/wifi.txt */
	void KeepWiFiLog(void);
	void EndWiFiLog(boolean connected);
	char *m_pLog;
	unsigned m_nLog, m_nLogWrites, m_nConnectFrom;
	char m_LogState[100];
	char m_Country[3];
	int m_nSignal;
	unsigned m_nSignalTime;
	char m_IPAddress[20];
	char m_WiFiName[WIFI_SSID_MAX + 1];      /* the first saved network */
	static CNetworkManager *s_pThis;
};

#endif
