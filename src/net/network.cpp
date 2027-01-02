/*
 * network.cpp - see network.h
 *
 * From ZXMetalCircle (Shaeon, Carlos Palmero), adapted.
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#include "network.h"
#include "webserver.h"
#include "netstats.h"
#include "modem.h"
#include "../lang.h"
#include "../version.h"
#include <wlan/bcm4343.h>
#include <wlan/hostap/wpa_supplicant/wpasupplicant.h>
#include <circle/net/ntpdaemon.h>
#include <circle/net/mdnspublisher.h>
#include <circle/machineinfo.h>
#include <circle/timer.h>
#include <circle/sched/scheduler.h>
#include <circle/logger.h>
#include <circle/util.h>
#include <fatfs/ff.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
extern "C" {
#include "../platform.h"
}

#define FIRMWARE_PATH    "SD:/firmware/"
#define WPA_CONFIG_FILE  "SD:/wpa_supplicant.conf"
#define WIFI_LOG_FILE    "SD:/x16/wifi.txt"
#define WIFI_LOG_SIZE    65536                  /* (as ZXMC_WPA_LOG_SIZE) */

/* added to wpa_supplicant by tools/circle/patch_circle.sh */
int zxmc_wpa_get_state(char *pSSID, int nSize);
int zxmc_wpa_scan_start(void);
int zxmc_wpa_scanning(void);
int zxmc_wpa_get_bss(int nIndex, char *pSSID, int nSize, int *pLevel, int *pFreq, int *pOpen);
extern "C" int zxmc_wpa_psk_mismatches;
extern "C" int zxmc_wpa_log_on;
extern "C" unsigned zxmc_wpa_log_take(char *pBuffer, unsigned nSize, unsigned *pLost);
extern "C" int ether4330_get_rssi(void);
extern "C" int ether4330_get_link(int *rate, int *channel);
extern unsigned g_nZXTCPWindow, g_nZXTCPResent, g_nZXTCPOutOfOrder;

static const char From[] = "net";

CNetworkManager *CNetworkManager::s_pThis = 0;

/* for the line that each transfer leaves in the log */
static void StatsContext(CString *p)
{
	const CNetworkManager *net = CNetworkManager::Get();
	p->Format("%s, %s, %u MHz, tcpwin %u", CMachineInfo::Get()->GetMachineName(), net->IsWiFi() ? "WiFi" : "cable",
	          CMachineInfo::Get()->GetClockRate(CLOCK_ID_ARM) / 1000000, g_nZXTCPWindow / 1460);
	/* each question is an order to the chip: every 30 s at most, and one task at a time */
	static int signal, rate, channel, have;
	static unsigned last;
	static volatile boolean busy;
	unsigned now = CTimer::Get()->GetUptime();
	if (net->IsWiFi() && !busy && (!last || now - last >= 30)) {
		busy = TRUE;
		last = now | 1;
		int r, c;
		int h = ether4330_get_link(&r, &c);
		if (h) {
			signal = ether4330_get_rssi();
			rate = r;
			channel = c;
		}
		have = h;
		busy = FALSE;
	}
	if (net->IsWiFi() && have) {
		CString Part;
		Part.Format(", signal %d dBm, link %d Mbit/s, channel %d", signal, rate / 2, channel);
		p->Append(Part);
	}
}

class CNetStartTask : public CTask
{
public:
	CNetStartTask(CNetworkManager *p) : CTask(0x20000), m_p(p) { SetName("netstart"); }   /* wpa_supplicant likes stack */
	void Run(void) { m_p->Bring(); }
private:
	CNetworkManager *m_p;
};

CNetworkManager::CNetworkManager(const TSettings *s)
:	m_pSet(s), m_State(NetStateOff), m_bWiFi(FALSE), m_bServices(FALSE), m_pError(""),
	m_pWLAN(0), m_pNet(0), m_pSupplicant(0),
	m_pLog(0), m_nLog(0), m_nLogWrites(0), m_nConnectFrom(0), m_nSignal(0), m_nSignalTime(0)
{
	m_IPAddress[0] = m_WiFiName[0] = m_LogState[0] = m_Country[0] = 0;
	s_pThis = this;
}

boolean CNetworkManager::ModelHasWiFi(void)
{
	switch (CMachineInfo::Get()->GetMachineModel()) {
	case MachineModelZero2W: case MachineModel3B: case MachineModel3APlus: case MachineModel3BPlus:
	case MachineModel4B: case MachineModel400: case MachineModelCM4:
	case MachineModel5: case MachineModel500: case MachineModelCM5: case MachineModelCM5Lite:
		return TRUE;
	default:
		return FALSE;
	}
}

static boolean exists(const char *path)
{
	FILINFO fi;
	return f_stat(path, &fi) == FR_OK;
}

boolean CNetworkManager::LoadWiFiConfig(CWiFiConfig *pConfig)
{
	pConfig->Clear();
	plat_file *f = plat_fopen(WPA_CONFIG_FILE, false);
	if (!f) {
		return TRUE;                      /* none yet */
	}
	char *text = new char[WIFI_FILE_MAX + 1];
	boolean ok = plat_fsize(f) <= WIFI_FILE_MAX;
	if (ok) {
		text[plat_fread_at(f, 0, text, WIFI_FILE_MAX)] = 0;
		ok = pConfig->Parse(text);
	}
	plat_fclose(f);
	delete[] text;
	return ok;
}

boolean CNetworkManager::SaveWiFiConfig(const CWiFiConfig &Config)
{
	char *text = new char[WIFI_FILE_MAX + 1];
	unsigned n = Config.Format(text, WIFI_FILE_MAX + 1);
	boolean ok = n && plat_fsave(WPA_CONFIG_FILE, text, n);
	delete[] text;
	return ok;
}

void CNetworkManager::Start(void)
{
	if (m_pSet->net_mode && m_State == NetStateOff) {
		m_State = NetStateStarting;
		new CNetStartTask(this);
	}
}

void CNetworkManager::Bring(void)
{
	int mode = m_pSet->net_mode;
	CWiFiConfig *pConfig = new CWiFiConfig;
	boolean known = !LoadWiFiConfig(pConfig);        /* written by hand and not understood: wpa_supplicant may */
	if (pConfig->GetCount() > 0) {
		known = TRUE;
		strcpy(m_WiFiName, pConfig->Get(0)->SSID);
	}
	snprintf(m_Country, sizeof m_Country, "%s", pConfig->GetCountry());
	unsigned networks = pConfig->GetCount();
	boolean parsed = known && networks > 0;
	delete pConfig;

	m_bWiFi = mode == 2 || (mode == 1 && ModelHasWiFi() && known);
	if (m_bWiFi) {
		if (!ModelHasWiFi()) {
			m_State = NetStateNoHardware;
			return;
		}
		if (!known) {
			m_State = NetStateNoConfig;
			return;
		}
		if (!exists(FIRMWARE_PATH "brcmfmac43455-sdio.bin")) {
			m_State = NetStateNoFirmware;
			return;
		}
		m_pLog = new char[2 * WIFI_LOG_SIZE + 1];
		zxmc_wpa_log_on = 1;
		WiFiLog("X16MetalCircle %s, %s, %u saved network(s), country \"%s\"", X16METAL_VERSION,
		        CMachineInfo::Get()->GetMachineName(), networks, m_Country);
		m_pWLAN = new CBcm4343Device(FIRMWARE_PATH);
		if (!m_pWLAN->Initialize()) {
			CLogger::Get()->Write(From, LogError, "the WiFi chip does not start");
			m_pError = L("no arranca el chip WiFi", "the WiFi chip does not start");
			m_State = NetStateError;
			EndWiFiLog(FALSE);
			return;
		}
		/* The chip only takes the countries of its .clm_blob (not UA, RU or BY). Without one
		 * wpa_supplicant never looks for the network, and it does not say so. */
		if (parsed) {
			CString Order;
			Order.Format("country %s", m_Country);
			if (!m_Country[0] || !m_pWLAN->Control("%s", (const char *) Order)) {
				static char why[90];
				if (m_Country[0]) {
					snprintf(why, sizeof why, L("el chip WiFi no admite country=%s (wpa_supplicant.conf)",
					                            "the WiFi chip refuses country=%s (wpa_supplicant.conf)"), m_Country);
				} else {
					snprintf(why, sizeof why, "%s", L("falta country= en wpa_supplicant.conf", "wpa_supplicant.conf has no country="));
				}
				CLogger::Get()->Write(From, LogError, "WiFi: country \"%s\" not set", m_Country);
				m_pError = why;
				m_State = NetStateError;
				EndWiFiLog(FALSE);
				return;
			}
		}
	}
	g_nZXTCPWindow = (unsigned) m_pSet->tcp_win * 1460;
	CNetStats::s_pContext = StatsContext;
	CNetStats::s_pResent = &g_nZXTCPResent;
	CNetStats::s_pOutOfOrder = &g_nZXTCPOutOfOrder;
	const u8 *ip = 0, *mask = 0, *gw = 0, *dns = 0;
#ifdef X16_QEMU                                          /* its DHCP answer never gets here */
	static const u8 QIP[] = { 10, 0, 2, 15 }, QMASK[] = { 255, 255, 255, 0 }, QGW[] = { 10, 0, 2, 2 }, QDNS[] = { 10, 0, 2, 3 };
	ip = QIP; mask = QMASK; gw = QGW; dns = QDNS;
#endif
	CNetSubSystem *net = new CNetSubSystem(ip, mask, gw, dns, m_pSet->hostname[0] ? m_pSet->hostname : "x16metalcircle",
	                                       m_bWiFi ? NetDeviceTypeWLAN : NetDeviceTypeEthernet);
	if (!net->Initialize(FALSE)) {
		CLogger::Get()->Write(From, LogNotice, "no network device");
		m_State = NetStateNoHardware;
		return;
	}
	m_pNet = net;
	if (m_bWiFi) {
		m_pSupplicant = new CWPASupplicant(WPA_CONFIG_FILE);
		if (!m_pSupplicant->Initialize()) {
			m_pError = L("revisa wpa_supplicant.conf", "check wpa_supplicant.conf");
			m_State = NetStateError;
			EndWiFiLog(FALSE);
			return;
		}
	}
	m_nConnectFrom = CTimer::Get()->GetUptime();
	m_State = NetStateConnecting;
}

/* ---- why the WiFi does not connect ------------------------------------------------ */

void CNetworkManager::WiFiLog(const char *fmt, ...)
{
	if (!m_pLog) return;
	char line[200];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(line, sizeof line, fmt, ap);
	va_end(ap);
	int n = snprintf(m_pLog + m_nLog, WIFI_LOG_SIZE - m_nLog, "%6u    %s\r\n", CTimer::Get()->GetUptime(), line);
	if (n > 0 && m_nLog + (unsigned) n < WIFI_LOG_SIZE) m_nLog += (unsigned) n;
}

/* what wpa_supplicant and the chip have said since the last time; never a line with a password */
void CNetworkManager::KeepWiFiLog(void)
{
	unsigned n, lost;
	char *text = m_pLog + WIFI_LOG_SIZE;      /* all of it at once: no line is cut in two */
	if (m_pLog && (n = zxmc_wpa_log_take(text, WIFI_LOG_SIZE, &lost)) > 0) {
		text[n] = 0;
		for (char *p = text; *p; ) {
			char *end = strchr(p, '\n');
			unsigned len = end ? (unsigned) (end - p) + 1 : (unsigned) strlen(p);
			char keep = p[len];
			p[len] = 0;
			if (!strstr(p, "psk") && !strstr(p, "password") && m_nLog + len < WIFI_LOG_SIZE) {
				memcpy(m_pLog + m_nLog, p, len);
				m_nLog += len;
			}
			p[len] = keep;
			p += len;
		}
	}
}

void CNetworkManager::EndWiFiLog(boolean connected)
{
	if (!m_pLog) return;
	KeepWiFiLog();
	zxmc_wpa_log_on = 0;
	WiFiLog("%s", connected ? "connected" : m_pError);
	if ((!connected || m_nLogWrites) && !plat_card_lent()) {
		plat_fsave(WIFI_LOG_FILE, m_pLog, m_nLog);
	}
	delete[] m_pLog;
	m_pLog = 0;
}

void CNetworkManager::Process(void)
{
	if (m_State == NetStateConnecting && m_bWiFi && m_pLog) {
		KeepWiFiLog();
		const char *state = GetStateText();
		if (strcmp(state, m_LogState)) {
			snprintf(m_LogState, sizeof m_LogState, "%s", state);
			WiFiLog("state: %s", state);
		}
		unsigned waited = CTimer::Get()->GetUptime() - m_nConnectFrom;
		if (waited >= (m_nLogWrites ? 180u : 45u) && m_nLogWrites < 2 && !plat_card_lent() && !m_pNet->IsRunning()) {
			m_nLogWrites++;
			plat_fsave(WIFI_LOG_FILE, m_pLog, m_nLog);
		}
	}
	if (m_State != NetStateConnecting || !m_pNet->IsRunning()) {
		return;
	}
	CString IP;
	m_pNet->GetConfig()->GetIPAddress()->Format(&IP);
	snprintf(m_IPAddress, sizeof m_IPAddress, "%s", (const char *) IP);
	CLogger::Get()->Write(From, LogNotice, "running: http://%s/", m_IPAddress);
	m_State = NetStateRunning;
	EndWiFiLog(TRUE);
	if (m_bServices) {
		return;
	}
	m_bServices = TRUE;
	if (m_pSet->time_net) {
		new CNTPDaemon(m_pSet->ntp[0] ? m_pSet->ntp : "pool.ntp.org", m_pNet);
	}
	if (m_pSet->web) {
		new CX16Web(m_pNet);
		CmDNSPublisher *mdns = new CmDNSPublisher(m_pNet);
		static const char *Text[] = { "path=/", 0 };
		mdns->PublishService("X16MetalCircle", "_http._tcp", 80, Text);
	}
}

int CNetworkManager::GetSignal(void)
{
	if (!IsWiFi() || !IsRunning()) {
		return 0;
	}
	unsigned now = CTimer::Get()->GetUptime();        /* the chip is asked every 3 seconds at most */
	if (!m_nSignalTime || now - m_nSignalTime >= 3) {
		m_nSignal = ether4330_get_rssi();
		m_nSignalTime = now | 1;
	}
	return m_nSignal;
}

const char *CNetworkManager::GetStateText(void) const
{
	static char text[100];
	switch (m_State) {
	case NetStateOff:        return L("apagada", "off");
	case NetStateStarting:   return L("arrancando...", "starting...");
	case NetStateNoHardware: return m_bWiFi ? L("esta Pi no tiene WiFi", "this Pi has no WiFi") : L("no hay conector de red", "no network adapter");
	case NetStateNoConfig:   return L("elige una red WiFi", "choose a WiFi network");
	case NetStateNoFirmware: return L("falta la carpeta firmware en la tarjeta", "the firmware folder is missing on the card");
	case NetStateError:      return m_pError;
	case NetStateRunning:
		snprintf(text, sizeof text, "%s, %s%s", m_bWiFi ? "WiFi" : L("cable", "cable"), m_pSet->web ? "http://" : "", m_IPAddress);
		return text;
	case NetStateConnecting: break;
	}
	if (!m_bWiFi) {
		return L("cable: esperando conexión", "cable: waiting for a connection");
	}
	char ssid[WIFI_SSID_MAX + 1] = "";
	int step = zxmc_wpa_get_state(ssid, sizeof ssid);
	if (step == 3) {
		snprintf(text, sizeof text, L("WiFi: %s, esperando dirección", "WiFi: %s, waiting for an address"), ssid);
	} else if (zxmc_wpa_psk_mismatches > 0) {
		snprintf(text, sizeof text, "%s", L("WiFi: contraseña rechazada", "WiFi: wrong password"));
	} else if (step == 2) {
		snprintf(text, sizeof text, L("WiFi: conectando a %s", "WiFi: connecting to %s"), ssid[0] ? ssid : m_WiFiName);
	} else {
		snprintf(text, sizeof text, L("WiFi: buscando %s", "WiFi: looking for %s"), m_WiFiName);
	}
	return text;
}

/* ---- looking for networks --------------------------------------------------------- */

// Lo que da el chip al buscar sin wpa_supplicant (como en driver_circle.cpp
// de Circle: mismos campos y la misma alineación)
struct TBrcmBSSInfo
{
	u32 nVersion;
	u32 nLength;			// de este registro, con sus IE
	u8 BSSID[6];
	u16 nBeaconPeriod;
	u16 nCapability;		// bit 4: cifrada
	u8 nSSIDLen;
	u8 SSID[32];
	struct
	{
		u32 nCount;
		u8 Rates[16];
	} RateSet;
	u16 nChanSpec;			// canal en los 8 bits bajos
	u16 nATIMWindow;
	u8 nDTIMPeriod;
	u16 nRSSI;			// dBm (con signo)
};

struct TBrcmEScanResult
{
	u32 nBufLen;
	u32 nVersion;
	u16 nSyncID;
	u16 nBSSCount;
	TBrcmBSSInfo BSSInfo;		// nBSSCount de ellos, cada uno de nLength bytes
};

// Añade una red a la lista (si ya está, se queda con la de más señal)
static void AddScanEntry (TWiFiScanEntry *pEntries, unsigned nMax, unsigned *pCount,
			  const char *pSSID, int nRSSI, boolean bOpen)
{
	if (pSSID[0] == '\0')
	{
		return;				// oculta
	}
	for (unsigned i = 0; i < *pCount; i++)
	{
		if (strcmp (pEntries[i].SSID, pSSID) == 0)
		{
			if (nRSSI > pEntries[i].nRSSI)
			{
				pEntries[i].nRSSI = nRSSI;
				pEntries[i].bOpen = bOpen;
			}
			return;
		}
	}
	if (*pCount >= nMax)
	{
		return;
	}
	TWiFiScanEntry *p = &pEntries[(*pCount)++];
	strncpy (p->SSID, pSSID, sizeof p->SSID - 1);
	p->SSID[sizeof p->SSID - 1] = '\0';
	p->nRSSI = nRSSI;
	p->bOpen = bOpen;
}

boolean CNetworkManager::ScanWiFi (TWiFiScanEntry *pEntries, unsigned nMax, unsigned *pCount,
				   const char **ppError)
{
	*pCount = 0;
	*ppError = "";
	if (!ModelHasWiFi ())
	{
		*ppError = L("esta Pi no tiene WiFi", "this Pi has no WiFi");
		return FALSE;
	}
	if (m_State == NetStateStarting) {
		*ppError = L("la red está arrancando: prueba en unos segundos", "the network is starting: try again in a few seconds");
		return FALSE;
	}
	CScheduler *pScheduler = CScheduler::Get ();

	if (m_pSupplicant != 0 && m_State != NetStateError)
	{
		// WiFi en marcha: que busque wpa_supplicant (unos 3 s) y leer lo que ha
		// visto. Mientras conecta, no: una búsqueda a mitad de la asociación o
		// de la contraseña la puede cortar; entonces, lo que vio en la última
		// suya (busca él solo hasta que encuentra la red)
		boolean bConnecting = m_State == NetStateConnecting;
		if (!bConnecting)
		{
			zxmc_wpa_scan_start ();
		}
		unsigned nStart = CTimer::Get ()->GetClockTicks ();
		boolean bStarted = FALSE;
		while (!bConnecting && CTimer::Get ()->GetClockTicks () - nStart < 10 * CLOCKHZ)
		{
			pScheduler->MsSleep (100);
			if (zxmc_wpa_scanning ())
			{
				bStarted = TRUE;
			}
			else if (bStarted || CTimer::Get ()->GetClockTicks () - nStart > 2 * CLOCKHZ)
			{
				break;			// terminada (o no empezó: lo que haya)
			}
		}
		char SSID[WIFI_SSID_MAX + 1];
		int nLevel, nFreq, bOpen;
		for (int i = 0; zxmc_wpa_get_bss (i, SSID, sizeof SSID, &nLevel, &nFreq, &bOpen); i++)
		{
			// el driver de Circle da la señal sin signo (los 16 bits de un
			// número negativo: -48 dBm llega como 65488)
			if (nLevel > 0)
			{
				nLevel = (s16) (u16) nLevel;
			}
			if (nFreq < 3000)		// solo 2,4 GHz
			{
				AddScanEntry (pEntries, nMax, pCount, SSID, nLevel, bOpen);
			}
		}
	}
	else
	{
		// Sin WiFi arrancada: solo el chip (la primera vez carga su firmware)
		if (m_pWLAN == 0)
		{
			if (!exists (FIRMWARE_PATH "brcmfmac43455-sdio.bin"))
			{
				*ppError = L("falta la carpeta firmware en la tarjeta", "the firmware folder is missing on the card");
				return FALSE;
			}
			m_pWLAN = new CBcm4343Device (FIRMWARE_PATH);
			if (m_pWLAN == 0 || !m_pWLAN->Initialize ())
			{
				CLogger::Get ()->Write (From, LogError, "scan: the WiFi chip does not start");
				delete m_pWLAN;
				m_pWLAN = 0;
				*ppError = L("no arranca el chip WiFi", "the WiFi chip does not start");
				return FALSE;
			}
		}
		u8 *pBuffer = new u8[FRAME_BUFFER_SIZE];
		if (pBuffer == 0)
		{
			return FALSE;
		}
		unsigned nLength;
		while (m_pWLAN->ReceiveScanResult (pBuffer, &nLength))
		{
			// lo que quedara de antes
		}
		if (!m_pWLAN->Control ("escan 4"))
		{
			delete [] pBuffer;
			*ppError = L("el chip WiFi no busca", "the WiFi chip does not search");
			return FALSE;
		}
		unsigned nStart = CTimer::Get ()->GetClockTicks ();
		while (CTimer::Get ()->GetClockTicks () - nStart < 5 * CLOCKHZ)
		{
			pScheduler->MsSleep (50);
			while (m_pWLAN->ReceiveScanResult (pBuffer, &nLength))
			{
				if (nLength < sizeof (TBrcmEScanResult))
				{
					continue;
				}
				const TBrcmEScanResult *pResult = (const TBrcmEScanResult *) pBuffer;
				const u8 *pBSS = (const u8 *) &pResult->BSSInfo;
				for (unsigned i = 0; i < pResult->nBSSCount; i++)
				{
					const TBrcmBSSInfo *pInfo = (const TBrcmBSSInfo *) pBSS;
					if (   pBSS + sizeof (TBrcmBSSInfo) > pBuffer + nLength
					    || pInfo->nLength < sizeof (TBrcmBSSInfo))
					{
						break;
					}
					unsigned nChannel = pInfo->nChanSpec & 0xFF;
					if (nChannel >= 1 && nChannel <= 14 && pInfo->nSSIDLen <= 32)
					{
						char SSID[WIFI_SSID_MAX + 1];
						memcpy (SSID, pInfo->SSID, pInfo->nSSIDLen);
						SSID[pInfo->nSSIDLen] = '\0';
						AddScanEntry (pEntries, nMax, pCount, SSID, (s16) pInfo->nRSSI,
							      !(pInfo->nCapability & 0x0010));
					}
					pBSS += pInfo->nLength;
				}
			}
		}
		m_pWLAN->Control ("escan 0");		// por si sigue
		delete [] pBuffer;
	}

	// de más a menos señal
	for (unsigned i = 1; i < *pCount; i++)
	{
		TWiFiScanEntry Entry = pEntries[i];
		unsigned j = i;
		while (j > 0 && pEntries[j - 1].nRSSI < Entry.nRSSI)
		{
			pEntries[j] = pEntries[j - 1];
			j--;
		}
		pEntries[j] = Entry;
	}
	CLogger::Get ()->Write (From, LogNotice, "scan: %u networks", *pCount);
	return TRUE;
}
