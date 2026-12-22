/*
 * web.cpp - see web.h
 * License: GPL-3.0-or-later (part of x16metal)
 */
#include "web.h"
#include "network.h"
#include "webfiles.h"
#include "../lang.h"
#include <circle/bcmrandom.h>
#include <circle/cputhrottle.h>
#include <circle/sched/scheduler.h>
#include <circle/timer.h>
#include <fatfs/ff.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
extern "C" {
#include "../platform.h"
#include "../machine.h"
}

#define PAGE_MAX  (384 * 1024)
#define PATH_MAX_ 240

static char g_code[20];                          /* of this start */
static unsigned g_wrong;                         /* passwords tried without luck, and when */
static unsigned g_wrong_at;

static volatile TWebAction g_action;
static char g_action_path[200];

TWebAction WebTakeRequest(char *path, unsigned size)
{
	TWebAction a = g_action;
	if (a != WebNothing) {
		snprintf(path, size, "%s", g_action_path);
		g_action = WebNothing;
	}
	return a;
}

/* ---- text -------------------------------------------------------------------------- */

static int hexval(char c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; }

/* the value of a field of "a=1&b=2", decoded; false (and "") if it is not there */
static bool field(const char *in, const char *name, char *out, unsigned size)
{
	size_t len = strlen(name);
	out[0] = 0;
	for (const char *p = in; p && *p; p = strchr(p, '&') ? strchr(p, '&') + 1 : 0) {
		if (strncmp(p, name, len) || p[len] != '=') {
			continue;
		}
		unsigned n = 0;
		for (p += len + 1; *p && *p != '&' && n + 1 < size; p++) {
			if (*p == '%' && hexval(p[1]) >= 0 && hexval(p[2]) >= 0) {
				out[n++] = (char) (hexval(p[1]) * 16 + hexval(p[2]));
				p += 2;
			} else {
				out[n++] = *p == '+' ? ' ' : *p;
			}
		}
		out[n] = 0;
		return true;
	}
	return false;
}

/* a folder or file of the card, "a/b": no "..", no drives */
static bool clean(char *path)
{
	if (strstr(path, "..") || strpbrk(path, "\\:*?\"<>|")) {
		return false;
	}
	size_t skip = strspn(path, "/"), n = strlen(path);
	memmove(path, path + skip, n - skip + 1);
	for (n -= skip; n && path[n - 1] == '/'; ) path[--n] = 0;
	return true;
}

struct TPage {                                   /* the page being written */
	char *p;
	unsigned n, size;
	void Add(const char *fmt, ...) __attribute__((format(printf, 2, 3)));
	void Html(const char *s);                /* text, with < > & " harmless */
	void Url(const char *s);
};
void TPage::Add(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	int k = vsnprintf(p + n, size - n, fmt, ap);
	va_end(ap);
	if (k > 0) n = n + (unsigned) k < size ? n + (unsigned) k : size - 1;
}
void TPage::Html(const char *s)
{
	for (; *s && n + 8 < size; s++) {
		switch (*s) {
		case '<': Add("&lt;"); break;
		case '>': Add("&gt;"); break;
		case '&': Add("&amp;"); break;
		case '"': Add("&quot;"); break;
		case '\'': Add("&#39;"); break;
		default: p[n++] = *s; p[n] = 0;
		}
	}
}
void TPage::Url(const char *s)
{
	for (; *s && n + 8 < size; s++) {
		unsigned char c = (unsigned char) *s;
		if ((c | 32) >= 'a' && (c | 32) <= 'z') p[n++] = (char) c;
		else if (strchr("0123456789-_./", c)) p[n++] = (char) c;
		else Add("%%%02X", c);
	}
	p[n] = 0;
}

static const char STYLE[] =
	"body{font-family:system-ui,sans-serif;background:#101830;color:#e0e0e0;margin:0;padding:12px;max-width:60em}"
	"h1{color:#ffd040;font-size:1.3em;margin:.2em 0}a{color:#8cc4ff;text-decoration:none}"
	".m{background:#204080;padding:8px;margin:8px 0;border-radius:4px}"
	"table{border-collapse:collapse;width:100%}td{padding:7px 6px;border-bottom:1px solid #204080}td.s{text-align:right;color:#90a0b0;white-space:nowrap}"
	"button,input{font:inherit;padding:6px 10px;background:#3060c0;color:#fff;border:0;border-radius:4px}"
	"input{background:#182448;border:1px solid #3060c0}form{margin:8px 0}.d{color:#90a0b0}";

static void head(TPage &pg)
{
	pg.Add("<!DOCTYPE html><html lang=\"%s\"><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
	       "<meta name=\"referrer\" content=\"no-referrer\"><title>x16metal</title><style>%s</style></head><body><h1>Commander X16</h1>", L("es", "en"), STYLE);
}

/* ---- the server -------------------------------------------------------------------------- */

CX16Web::CX16Web(CNetSubSystem *pNet, const TSettings *s, CX16Web *pListener, unsigned nWorker)
:	CWebDaemon(pNet, PAGE_MAX, HTTP_PORT, 60, pListener, nWorker), m_pNet(pNet), m_pSet(s), m_bOpen(false), m_nSaved(0)
{
	m_Message[0] = m_Path[0] = m_Temp[0] = 0;
	if (!g_code[0]) {
		CBcmRandomNumberGenerator Random;
		snprintf(g_code, sizeof g_code, "%08x%08x", (unsigned) Random.GetNumber(), (unsigned) Random.GetNumber());
	}
}

CWebDaemon *CX16Web::CreateWorker(unsigned nWorker) { return new CX16Web(m_pNet, m_pSet, this, nWorker); }

void CX16Web::Message(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(m_Message, sizeof m_Message, fmt, ap);
	va_end(ap);
}

void CX16Web::RequestStart(void)
{
	m_Message[0] = 0;
	m_nSaved = 0;
	if (m_bOpen) {                                   /* an upload that was cut */
		UploadEnd(FALSE);
	}
	m_Message[0] = 0;
}

static bool has_code(const char *params, const char *form)
{
	char k[24];
	return (field(params, "k", k, sizeof k) || field(form, "k", k, sizeof k)) && !strcmp(k, g_code);
}

bool CX16Web::Writable(void)
{
	if (m_pSet->web == 2) {
		Message("%s", L("La web está en modo solo lectura.", "The web page is read only."));
	} else if (plat_card_lent()) {
		Message("%s", L("El X16 está usando esta tarjeta como disco: hasta que se quite, aquí solo se puede leer.",
		                "The X16 is using this card as its disk: until it is ejected, this page can only read."));
	} else {
		return true;
	}
	return false;
}

static bool boot_file(const char *path)                  /* of the root */
{
	size_t n = strlen(path);
	return !strncasecmp(path, "firmware", 8) || !strncasecmp(path, "overlays", 8) || !strcasecmp(path, "x16")
	       || !strcasecmp(path, "x16/rom.bin") || !strcasecmp(path, "x16/x16.cfg")
	       || (!strchr(path, '/') && (!strncasecmp(path, "kernel", 6) || !strncasecmp(path, "start", 5) || !strncasecmp(path, "fixup", 5)
	           || !strncasecmp(path, "armstub", 7) || !strcasecmp(path, "bootcode.bin") || !strcasecmp(path, "config.txt")
	           || !strcasecmp(path, "cmdline.txt") || !strncasecmp(path, "wpa_supplicant", 14) || (n > 4 && !strcasecmp(path + n - 4, ".dtb"))));
}

static bool in_use(const TSettings *s, const char *path)
{
	return (!strncmp(s->disk, "SD:/", 4) && WebPathIsUnder(s->disk + 4, path)) || (s->cart[0] && WebPathIsUnder(s->cart + 4, path));
}

bool CX16Web::Free(const char *path)
{
	if (boot_file(path)) {
		Message(L("%s hace falta para arrancar: no se toca.", "%s is needed to start: it stays."), path);
	} else if (in_use(m_pSet, path)) {
		Message(L("%s está puesto en el X16: quítalo antes.", "%s is in the X16: eject it first."), path);
	} else {
		return true;
	}
	return false;
}

/* ---- uploads --------------------------------------------------------------------------------- */

boolean CX16Web::UploadBegin(const char *pPath, const char *pParams, const char *pFormData, const char *pFileName)
{
	char dir[PATH_MAX_];
	if (strcmp(pPath, "/up") || m_Message[0] || !has_code(pParams, pFormData) || !Writable()) {
		return FALSE;
	}
	field(pParams, "d", dir, sizeof dir);
	const char *name = pFileName;                    /* some browsers send a whole path */
	for (const char *p = pFileName; *p; p++) {
		if (*p == '/' || *p == '\\' || *p == ':') name = p + 1;
	}
	if (!clean(dir) || !WebValidName(name) || strlen(dir) + strlen(name) > 230) {
		Message(L("Nombre no válido: %s", "Not a valid name: %s"), name);
		return FALSE;
	}
	char rel[PATH_MAX_ + 8];
	snprintf(rel, sizeof rel, "%s%s%s", dir, dir[0] ? "/" : "", name);
	snprintf(m_Path, sizeof m_Path, "SD:/%s", rel);
	if (in_use(m_pSet, rel)) {
		Message(L("%s está puesto en el X16: quítalo antes.", "%s is in the X16: eject it first."), name);
		return FALSE;
	}
	snprintf(m_Temp, sizeof m_Temp, "%s.~up%u", m_Path, GetWorker());
	if (f_open(&m_File, m_Temp, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK) {
		Message(L("No se puede guardar %s", "%s cannot be saved"), name);
		return FALSE;
	}
	m_bOpen = true;
	m_Writer.Begin(&m_File);
	return TRUE;
}

boolean CX16Web::UploadData(const u8 *pData, unsigned nLength)
{
	while (m_bOpen && nLength) {
		unsigned n = m_Writer.Add(pData, nLength);
		pData += n;
		nLength -= n;
		if (m_Writer.IsFull()) {
			if (!m_Writer.Flush()) {
				Message("%s", L("No cabe en la tarjeta", "The card is full"));
				return FALSE;
			}
			CScheduler::Get()->Yield();      /* the picture goes on between blocks */
		}
	}
	return m_bOpen;
}

void CX16Web::UploadEnd(boolean bComplete)
{
	if (!m_bOpen) {
		return;
	}
	m_bOpen = false;
	bool ok = bComplete && !m_Message[0] && m_Writer.Flush();
	m_Writer.End();
	ok = f_close(&m_File) == FR_OK && ok;
	if (ok) {
		f_unlink(m_Path);
		ok = f_rename(m_Temp, m_Path) == FR_OK;
	}
	if (ok) {
		m_nSaved++;
	} else {
		f_unlink(m_Temp);
		if (!m_Message[0]) Message(L("No se ha podido guardar %s", "%s could not be saved"), m_Path + 4);
	}
}

/* ---- pages ------------------------------------------------------------------------------------ */

static bool openable(const char *name)
{
	const char *e = strrchr(name, '.');
	return e && (!strcasecmp(e, ".img") || !strcasecmp(e, ".prg") || !strcasecmp(e, ".crt"));
}

void CX16Web::Do(const char *action, const char *dir, const char *form)
{
	char name[PATH_MAX_], other[PATH_MAX_], rel[2 * PATH_MAX_], path[2 * PATH_MAX_ + 8];
	if (!strcmp(action, "reset") || !strcmp(action, "eject")) {
		g_action = action[0] == 'r' ? WebReset : WebEject;
		Message("%s", action[0] == 'r' ? L("X16 reiniciado.", "X16 reset.") : L("Disco quitado.", "Disk ejected."));
		return;
	}
	field(form, "f", name, sizeof name);
	field(form, "n", other, sizeof other);
	if (!strcmp(action, "mkdir")) {
		strcpy(name, other);
	}
	if (!WebValidName(name) || (!strcmp(action, "ren") && !WebValidName(other)) || strlen(dir) + strlen(name) + strlen(other) > 400) {
		Message(L("Nombre no válido: %s", "Not a valid name: %s"), !strcmp(action, "ren") ? other : name);
		return;
	}
	snprintf(rel, sizeof rel, "%s%s%s", dir, dir[0] ? "/" : "", name);
	snprintf(path, sizeof path, "SD:/%s", rel);
	if (!strcmp(action, "open")) {
		if (openable(name) && strlen(path) < sizeof g_action_path) {
			strcpy(g_action_path, path);
			g_action = WebOpen;
			Message(L("%s: en el X16.", "%s: in the X16."), name);
		}
		return;
	}
	if (!Writable()) {
		return;
	}
	FRESULT r = FR_OK;
	if (!strcmp(action, "mkdir")) {
		r = f_mkdir(path);
	} else if (!Free(rel)) {
		return;
	} else if (!strcmp(action, "del")) {
		r = f_unlink(path);
		if (r == FR_DENIED) {
			Message(L("%s no está vacía.", "%s is not empty."), name);
			return;
		}
	} else if (!strcmp(action, "ren")) {
		char to[2 * PATH_MAX_ + 8];
		snprintf(to, sizeof to, "SD:/%s%s%s", dir, dir[0] ? "/" : "", other);
		r = f_rename(path, to);
	}
	if (r == FR_EXIST) Message("%s", L("Ya hay algo con ese nombre.", "There is something with that name already."));
	else if (r != FR_OK) Message(L("No se ha podido (error %d).", "It did not work (error %d)."), (int) r);
	else Message("%s", L("Hecho.", "Done."));
}

THTTPStatus CX16Web::Login(u8 *pBuffer, unsigned *pLength)
{
	TPage pg = { (char *) pBuffer, 0, *pLength };
	head(pg);
	if (m_Message[0]) pg.Add("<div class=m>%s</div>", m_Message);
	pg.Add("<form method=post action=/login>%s <input type=password name=p autofocus> <button>%s</button></form></body></html>",
	       L("Contraseña:", "Password:"), L("Entrar", "Enter"));
	*pLength = pg.n;
	return HTTPOK;
}

struct TItem { char *name; bool dir; FSIZE_t size; };
static int by_name(const void *a, const void *b)
{
	const TItem *x = (const TItem *) a, *y = (const TItem *) b;
	return x->dir != y->dir ? (x->dir ? -1 : 1) : strcasecmp(x->name, y->name);
}

THTTPStatus CX16Web::Folder(const char *dir, u8 *pBuffer, unsigned *pLength)
{
	TPage pg = { (char *) pBuffer, 0, *pLength };
	const char *k = g_code;
	char path[PATH_MAX_ + 8];
	snprintf(path, sizeof path, "SD:/%s", dir);
	head(pg);
	if (m_Message[0]) { pg.Add("<div class=m>"); pg.Html(m_Message); pg.Add("</div>"); }

	pg.Add("<form method=post action=/do><input type=hidden name=k value=%s><input type=hidden name=d value=\"", k);
	pg.Html(dir);
	pg.Add("\">%s <b>", L("Disco:", "Disk:"));
	pg.Html(!m_pSet->disk[0] ? L("ninguno", "none") : !strcmp(m_pSet->disk, DISK_CARD) ? L("esta tarjeta", "this card") : m_pSet->disk + 4);
	pg.Add("</b> <button name=a value=eject>%s</button> <button name=a value=reset>%s</button> <span class=d>%u &deg;C</span></form>",
	       L("Quitar", "Eject"), L("Reiniciar el X16", "Reset the X16"), CCPUThrottle::Get()->GetTemperature());

	pg.Add("<p><a href=\"/?k=%s\">SD</a>", k);           /* where we are, each part a link */
	char part[PATH_MAX_];
	for (const char *p = dir; *p;) {
		const char *e = strchr(p, '/');
		size_t n = e ? (size_t) (e - dir) : strlen(dir);
		snprintf(part, sizeof part, "%.*s", (int) n, dir);
		pg.Add(" / <a href=\"/?k=%s&amp;d=", k);
		pg.Url(part);
		pg.Add("\">");
		pg.Html(strrchr(part, '/') ? strrchr(part, '/') + 1 : part);
		pg.Add("</a>");
		p = e ? e + 1 : "";
	}
	pg.Add("</p>");

	plat_card_refresh();
	DIR d;
	FILINFO fi;
	if (f_opendir(&d, path) != FR_OK) {
		pg.Add("<p>%s</p></body></html>", L("Esa carpeta no existe.", "There is no such folder."));
		*pLength = pg.n;
		return HTTPOK;
	}
	unsigned n = 0, cap = 256;
	TItem *item = (TItem *) malloc(cap * sizeof(TItem));
	while (item && f_readdir(&d, &fi) == FR_OK && fi.fname[0] && n < 3000) {
		if (fi.fattrib & (AM_HID | AM_SYS)) continue;
		if (n == cap) {
			TItem *q = (TItem *) realloc(item, (cap *= 2) * sizeof(TItem));
			if (!q) break;
			item = q;
		}
		item[n].name = strdup(fi.fname);
		item[n].dir = fi.fattrib & AM_DIR;
		item[n++].size = fi.fsize;
	}
	f_closedir(&d);
	if (item) qsort(item, n, sizeof(TItem), by_name);

	bool rw = m_pSet->web != 2 && !plat_card_lent();
	pg.Add("<form method=post action=/do id=o><input type=hidden name=k value=%s><input type=hidden name=d value=\"", k);
	pg.Html(dir);
	pg.Add("\"><input type=hidden name=f><input type=hidden name=n><input type=hidden name=a></form><table>");
	for (unsigned i = 0; i < n; i++) {
		pg.Add("<tr data-f=\"");
		pg.Html(item[i].name);
		pg.Add("\"><td><a href=\"%s?k=%s&amp;%s=", item[i].dir ? "/" : "/get", k, item[i].dir ? "d" : "f");
		if (dir[0]) { pg.Url(dir); pg.Add("/"); }
		pg.Url(item[i].name);
		pg.Add("\">");
		pg.Html(item[i].name);
		pg.Add("</a>%s</td><td class=s>", item[i].dir ? "/" : "");
		if (!item[i].dir) {
			if (item[i].size >= 10u << 20) pg.Add("%u MB", (unsigned) (item[i].size >> 20));
			else pg.Add("%u KB", (unsigned) ((item[i].size + 1023) >> 10));
		}
		pg.Add("</td><td class=s>");
		if (!item[i].dir && openable(item[i].name) && (dir[0] || !boot_file(item[i].name))) pg.Add("<button data-a=open>%s</button> ", L("Abrir", "Open"));
		if (rw) pg.Add("<button data-a=ren>%s</button> <button data-a=del>%s</button>", L("Renombrar", "Rename"), L("Borrar", "Delete"));
		pg.Add("</td></tr>");
		free(item[i].name);
		if (pg.n > pg.size - 4000) {
			for (i++; i < n; i++) free(item[i].name);
			break;
		}
	}
	free(item);
	pg.Add("</table>");
	if (rw) {
		pg.Add("<form method=post enctype=multipart/form-data action=\"/up?k=%s&amp;d=", k);
		pg.Url(dir);
		pg.Add("\"><input type=file name=u multiple> <button>%s</button></form>"
		       "<form method=post action=/do><input type=hidden name=k value=%s><input type=hidden name=a value=mkdir><input type=hidden name=d value=\"",
		       L("Subir aquí", "Upload here"), k);
		pg.Html(dir);
		pg.Add("\"><input name=n placeholder=\"%s\"> <button>%s</button></form>", L("carpeta nueva", "new folder"), L("Crear", "Create"));
	}
	pg.Add("<script>document.querySelector('table').onclick=function(e){var b=e.target,a=b.dataset&&b.dataset.a;if(!a)return;"
	       "var f=b.closest('tr').dataset.f,o=document.getElementById('o'),n='';"
	       "if(a=='del'&&!confirm('%s '+f+'?'))return;if(a=='ren'){n=prompt('%s',f);if(!n||n==f)return}"
	       "o.f.value=f;o.n.value=n;o.a.value=a;o.submit()}</script></body></html>",
	       L("¿Borrar", "Delete"), L("Nombre nuevo", "New name"));
	*pLength = pg.n;
	return HTTPOK;
}

THTTPStatus CX16Web::GetContent(const char *pPath, const char *pParams, const char *pFormData,
                                u8 *pBuffer, unsigned *pLength, const char **ppContentType)
{
	char dir[PATH_MAX_], arg[40];
	*ppContentType = "text/html; charset=utf-8";
	if (!strcmp(pPath, "/favicon.ico")) {
		return HTTPNotFound;
	}
	bool code = has_code(pParams, pFormData);
	if (m_pSet->web_password[0] && !code) {
		if (!strcmp(pPath, "/login")) {
			unsigned now = CTimer::Get()->GetUptime();
			if (now - g_wrong_at > 30) g_wrong = 0;
			field(pFormData, "p", arg, sizeof arg);
			if (g_wrong >= 5) {
				Message("%s", L("Demasiados intentos: espera medio minuto.", "Too many attempts: wait half a minute."));
			} else if (!strcmp(arg, m_pSet->web_password)) {
				return Folder("", pBuffer, pLength);
			} else {
				g_wrong++;
				g_wrong_at = now;
				Message("%s", L("Contraseña incorrecta.", "Wrong password."));
			}
		}
		return Login(pBuffer, pLength);
	}
	if (!strcmp(pPath, "/get")) {
		field(pParams, "f", dir, sizeof dir);
		if (!clean(dir) || !dir[0] || !strncasecmp(dir, "wpa_supplicant", 14) || !strcasecmp(dir, "x16/x16.cfg")) {
			return HTTPNotFound;                     /* (they have passwords) */
		}
		plat_card_refresh();
		static char path[4][PATH_MAX_ + 8];              /* one for each worker: it is sent after this */
		char *p = path[GetWorker() & 3];
		snprintf(p, sizeof path[0], "SD:/%s", dir);
		SendFileLater(p, strrchr(p, '/') + 1);
		return HTTPOK;
	}
	if (!field(pFormData, "d", dir, sizeof dir)) {
		field(pParams, "d", dir, sizeof dir);
	}
	if (!clean(dir)) {
		dir[0] = 0;
	}
	if (!strcmp(pPath, "/do") || !strcmp(pPath, "/up")) {
		if (!code) {
			Message("%s", L("La página era de antes de encender la Pi: prueba otra vez.", "That page was from before the Pi was started: try again."));
		} else if (pPath[1] == 'd') {
			field(pFormData, "a", arg, sizeof arg);
			Do(arg, dir, pFormData);
		} else if (m_nSaved && !m_Message[0]) {
			Message(L("Ficheros guardados: %u", "Files saved: %u"), m_nSaved);
		}
	} else if (strcmp(pPath, "/") && strcmp(pPath, "/login")) {
		return HTTPNotFound;
	}
	return Folder(dir, pBuffer, pLength);
}
