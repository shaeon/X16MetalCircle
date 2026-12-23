/*
 * update.cpp - see update.h
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#include "update.h"
#include "updatefs.h"
#include "circleglue.h"
#include "httpsclient.h"
#include "../net/network.h"
#include "../lang.h"
#include "../version.h"
#include <circle/logger.h>
#include <circle/sched/scheduler.h>
#include <circle/sched/task.h>
#include <circle/timer.h>
#include <fatfs/ff.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
extern "C" {
#include "../platform.h"
#include "../machine.h"
}

#ifdef X16_QEMU                                         /* tests/net/update_server.py */
#define SITE      "https://10.0.2.2:8443"
#define SITE_API  SITE "/api"
#else
#define SITE      "https://github.com"
#define SITE_API  "https://api.github.com"
#endif
#define WEB_URL   SITE "/shaeon/X16MetalCircle/releases/latest"
#define API_URL   SITE_API "/repos/shaeon/X16MetalCircle/releases/latest"
#define CERTS     "SD:/certs/cacert.pem"
#define PREFIX    "X16MetalCircle-"
#define SUFFIX    "-sd.zip"
#define BUFFER_SIZE (48 * 1024 * 1024)                  /* the package of 1.0: 12 MB */

static const char From[] = "update";
static u8 *g_pBuffer;                                   /* Circle does not reuse blocks this big: only one */

CUpdate *CUpdate::s_pThis = 0;

class CUpdateTask : public CTask
{
public:
	CUpdateTask(CUpdate *p) : CTask(0x20000), m_p(p) { SetName("update"); }        /* TLS needs plenty of stack */
	void Run(void) { m_p->Run(); }
private:
	CUpdate *m_p;
};

/* stops at the next packet when asked to */
class CCancelTransport : public CCircleTransport
{
public:
	CCancelTransport(volatile bool *p) : m_p(p) {}
	bool Connect(const char *pHost, unsigned nPort) { return !*m_p && CCircleTransport::Connect(pHost, nPort); }
	int Send(const unsigned char *p, size_t n) { return *m_p ? -1 : CCircleTransport::Send(p, n); }
	int Receive(unsigned char *p, size_t n) { return *m_p ? -1 : CCircleTransport::Receive(p, n); }
	void Pause(unsigned ms) { if (!*m_p) CCircleTransport::Pause(ms); }
private:
	volatile bool *m_p;
};

CUpdate::CUpdate(void)
:	m_State(Idle), m_bRunning(false), m_bCancel(false), m_bInstall(false), m_nDone(0), m_nTotal(0), m_nStart(0)
{
	m_Found[0] = m_FoundURL[0] = m_Target[0] = m_Unfinished[0] = m_Text[0] = 0;
	memset(&m_Result, 0, sizeof m_Result);
	s_pThis = this;
}

void CUpdate::Init(void)
{
	CFatUpdateFS fs;
	unsigned n;
	if (fs.GetSize(UPDATE_MARKER, &n) && n < sizeof m_Unfinished && fs.Read(UPDATE_MARKER, (u8 *) m_Unfinished, n)) {
		m_Unfinished[n] = 0;
	}
}

unsigned CUpdate::GetSeconds(void) const { return CTimer::Get()->GetUptime() - m_nStart; }

void CUpdate::Fail(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(m_Text, sizeof m_Text, fmt, ap);
	va_end(ap);
	m_State = m_bCancel ? Idle : Failed;
	if (!m_bCancel) CLogger::Get()->Write(From, LogWarning, "%s", m_Text);
}

bool CUpdate::Start(bool install)
{
	if (m_bRunning) {
		return false;
	}
	m_bInstall = install;
	m_bCancel = false;
	m_nDone = m_nTotal = 0;
	m_nStart = CTimer::Get()->GetUptime();
	m_Text[0] = 0;
	m_State = install ? Downloading : Asking;
	m_bRunning = true;
	new CUpdateTask(this);                          /* (it deletes itself) */
	return true;
}

bool CUpdate::Check(void) { return Start(false); }

bool CUpdate::Install(const char *version)
{
	if (m_bRunning || strlen(version) >= sizeof m_Target) {
		return false;
	}
	memmove(m_Target, version, strlen(version) + 1);
	return Start(true);
}

void CUpdate::Run(void)
{
	if (m_bInstall) RunInstall();
	else RunCheck();
	m_bRunning = false;
}

/* Without them anyone in between could give us another program: then nothing is done. */
bool CUpdate::Certificates(void)
{
	static bool ready = false;
	if (ready) {
		return true;
	}
	plat_file *f = plat_fopen(CERTS, false);
	if (f) {
		size_t n = plat_fsize(f);
		char *p = new char[n + 1];
		p[plat_fread_at(f, 0, p, n)] = 0;
		plat_fclose(f);
		ready = HTTPSSetRootCerts(p, n + 1);
		delete[] p;                             /* Mbed TLS keeps its own copy */
	}
	if (!ready) {
		Fail("%s", L("falta certs/cacert.pem en la tarjeta: no se puede comprobar que es GitHub",
		             "certs/cacert.pem is missing on the card: GitHub cannot be verified"));
	}
	return ready;
}

/* The redirection of .../releases/latest to .../tag/vX.Y says the version with one small request
 * and no limit; if it fails, the API, which only answers 60 times an hour. */
void CUpdate::RunCheck(void)
{
	if (!CNetworkManager::Get()->GetNet()) {
		Fail("%s", L("la Raspberry no está conectada a la red (página Red)", "the Raspberry is not connected to the network (Network page)"));
		return;
	}
	if (!Certificates()) {
		return;
	}
	CCancelTransport transport(&m_bCancel);
	CHTTPSClient client(&transport);
	char location[1024], version[VERSION_LEN], url[sizeof m_FoundURL];
	bool found = false;
	int status = client.GetRedirect(WEB_URL, location, sizeof location);
	if (status >= 300 && status < 400) {
		found = CUpdater::ParseTagURL(location, version, sizeof version, url, sizeof url);
	}
	if (!found && !m_bCancel) {
		static u8 page[256 * 1024];
		size_t n = 0;
		status = client.Get(API_URL, page, sizeof page, &n);
		found = status == 200 && CUpdater::ParseRelease((const char *) page, (unsigned) n, version, sizeof version, url, sizeof url);
	}
	if (!found) {
		if (status == 404 || (status >= 200 && status < 400)) Fail("%s", L("en GitHub aún no hay ninguna versión publicada", "there is no published version on GitHub yet"));
		else if (status > 0) Fail(L("GitHub responde con el código %d", "GitHub answers with code %d"), status);
		else Fail("%s", client.GetError());
		return;
	}
	if (m_bCancel) {
		m_State = Idle;
		return;
	}
	bool newer = CUpdater::CompareVersions(version, X16METAL_VERSION) > 0;
	CLogger::Get()->Write(From, LogNotice, "the last version is %s, this is %s", version, X16METAL_VERSION);
	strcpy(m_Found, newer ? version : "");
	strcpy(m_FoundURL, newer ? url : "");
	m_State = newer ? Newer : Latest;
}

void CUpdate::OnDownload(void *pParam, size_t nReceived, size_t nTotal)
{
	CUpdate *p = (CUpdate *) pParam;
	p->m_nDone = (unsigned) (nReceived / 1024);
	p->m_nTotal = (unsigned) (nTotal / 1024);
}

void CUpdate::OnInstall(void *pParam, unsigned nDone, unsigned nTotal)
{
	CUpdate *p = (CUpdate *) pParam;
	p->m_State = nDone * 2 < nTotal ? Checking : Installing;
	p->m_nDone = nDone * 2 < nTotal ? nDone : nDone - nTotal / 2;
	p->m_nTotal = nTotal / 2;
	CScheduler::Get()->Yield();                     /* the menu draws it */
}

void CUpdate::RunInstall(void)
{
	CFatUpdateFS fs;
	char package[80];
	CUpdater::PackageName(m_Target, package, sizeof package);
	DWORD clusters;
	FATFS *vol;
	if (f_getfree("SD:", &clusters, &vol) == FR_OK && (u64) clusters * vol->csize < 64 * 2048) {
		Fail("%s", L("hacen falta 64 MB libres en la tarjeta", "64 MB must be free on the card"));
		return;
	}
	if (!g_pBuffer) {
		g_pBuffer = new u8[BUFFER_SIZE];
	}
	if (!g_pBuffer) {
		Fail("%s", L("no hay memoria", "out of memory"));
		return;
	}
	unsigned size = 0;
	if (fs.GetSize(package, &size) && size && size <= BUFFER_SIZE && fs.Read(package, g_pBuffer, size)) {
		CLogger::Get()->Write(From, LogNotice, "%s is on the card", package);
	} else {
		if (strcmp(m_Target, m_Found) || !m_FoundURL[0]) {
			Fail("%s", L("no se puede leer el paquete", "the package cannot be read"));
			return;
		}
		if (!CNetworkManager::Get()->GetNet()) {
			Fail("%s", L("la Raspberry no está conectada a la red (página Red)", "the Raspberry is not connected to the network (Network page)"));
			return;
		}
		if (!Certificates()) {
			return;
		}
		CCancelTransport transport(&m_bCancel);
		CHTTPSClient client(&transport);
		client.SetProgress(OnDownload, this);
		size_t n = 0;
		int status = client.Get(m_FoundURL, g_pBuffer, BUFFER_SIZE, &n);
		if (status != 200 || m_bCancel) {
			if (status > 0) Fail(L("GitHub responde con el código %d", "GitHub answers with code %d"), status);
			else Fail("%s", client.GetError());
			return;
		}
		size = (unsigned) n;
		fs.MakeDir(UPDATE_DIR);
		if (!fs.Write(package, g_pBuffer, size)) {
			fs.Remove(package);             /* (it can go on without it) */
		}
	}

	m_State = Checking;
	CUpdater::Install(&fs, g_pBuffer, size, FALSE, m_Target, &m_Result, OnInstall, this);
	CLogger::Get()->Write(From, LogNotice, "%s: result %d, %u files changed, %u the same %s", m_Target, (int) m_Result.Status,
	                      m_Result.nChanged, m_Result.nUnchanged, m_Result.Failed);
	switch (m_Result.Status) {
	case UpdateOK: {
		m_Unfinished[0] = 0;
		/* this package and the one of the version there was stay, to be able to go back */
		char list[MAX_PACKAGES][VERSION_LEN];
		int k = Packages(list, MAX_PACKAGES);
		for (int i = 0; i < k; i++) {
			if (strcmp(list[i], m_Target) && strcmp(list[i], X16METAL_VERSION)) {
				CUpdater::PackageName(list[i], package, sizeof package);
				fs.Remove(package);
			}
		}
		m_State = m_Result.nChanged ? Done : Unchanged;
		break;
	}
	case UpdateBadPackage:
		fs.Remove(package);                     /* the next time, it is downloaded again */
		Fail(L("el paquete está dañado %s", "the package is damaged %s"), m_Result.Failed);
		break;
	case UpdateNoMemory:
		Fail("%s", L("no hay memoria", "out of memory"));
		break;
	case UpdateWriteError:
		snprintf(m_Text, sizeof m_Text, "%s", m_Result.Failed);
		strcpy(m_Unfinished, m_Target);
		m_State = Partial;
		break;
	}
}

int CUpdate::Packages(char list[][VERSION_LEN], int max)
{
	DIR dir;
	FILINFO fi;
	int n = 0;
	const size_t a = strlen(PREFIX), b = strlen(SUFFIX);
	if (f_opendir(&dir, "SD:/" UPDATE_DIR) != FR_OK) {
		return 0;
	}
	while (n < max && f_readdir(&dir, &fi) == FR_OK && fi.fname[0]) {
		size_t len = strlen(fi.fname);
		if ((fi.fattrib & AM_DIR) || len <= a + b || len - a - b >= VERSION_LEN || strncasecmp(fi.fname, PREFIX, a)
		    || strcasecmp(fi.fname + len - b, SUFFIX)) {
			continue;
		}
		char v[VERSION_LEN];
		memcpy(v, fi.fname + a, len - a - b);
		v[len - a - b] = 0;
		int i = n++;
		for (; i > 0 && CUpdater::CompareVersions(list[i - 1], v) < 0; i--) strcpy(list[i], list[i - 1]);
		strcpy(list[i], v);
	}
	f_closedir(&dir);
	return n;
}
