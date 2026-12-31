/*
 * webserver.cpp - the web page: the card's files (upload with progress, download, rename, copy,
 * move, replace, delete, folders, text editor), open them in the X16, the settings, the log,
 * a speed test, and restarting or turning off the Pi.
 *
 * It is ZXMetalCircle's web server (Shaeon, Carlos Palmero), adapted. Texts: webtext.h.
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#include "webserver.h"
#include "webfiles.h"
#include "webtext.h"
#include "filecopy.h"
#include "logring.h"
#include "../exclusions.h"
#include "../menu.h"
#include "../update/update.h"
#include "../version.h"
#include <circle/bcmrandom.h>
#include <circle/sched/scheduler.h>
#include <circle/sched/task.h>
#include <circle/util.h>
#include <circle/timer.h>
#include <fatfs/ff.h>
#include <stdlib.h>
#include <strings.h>
extern "C" {
#include "../platform.h"
}

#define MAX_PAGE_SIZE		(2 * 1024 * 1024)	// las páginas (el búfer se reserva una vez); los
							// ficheros van a trozos, sin límite de tamaño
#define CARD_LENT		"El X16 está usando esta tarjeta como disco: hasta que se quite, aquí solo se puede leer"
#define REQUEST_TIMEOUT		60			// segundos sin recibir nada
#define EDIT_MAX_SIZE		(256 * 1024)		// lo más grande que abre el editor de textos

////////////////////////////////////////////////////////////////////////////////
// Utilidades para la web

static const char *FindLast (const char *pString, char ch)
{
	const char *pLast = 0;
	for (; *pString != '\0'; pString++)
	{
		if (*pString == ch)
		{
			pLast = pString;
		}
	}
	return pLast;
}

static int HexValue (char ch)
{
	if (ch >= '0' && ch <= '9') return ch - '0';
	if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
	if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
	return -1;
}

static void URLDecode (const char *pIn, unsigned nInLen, char *pOut, unsigned nOutSize)
{
	unsigned o = 0;
	for (unsigned i = 0; i < nInLen && pIn[i] != '\0' && o < nOutSize - 1; i++)
	{
		if (pIn[i] == '+')
		{
			pOut[o++] = ' ';
		}
		else if (   pIn[i] == '%' && i + 2 < nInLen
			 && HexValue (pIn[i + 1]) >= 0 && HexValue (pIn[i + 2]) >= 0)
		{
			pOut[o++] = (char) (HexValue (pIn[i + 1]) * 16 + HexValue (pIn[i + 2]));
			i += 2;
		}
		else
		{
			pOut[o++] = pIn[i];
		}
	}
	pOut[o] = '\0';
}

// Busca "nombre=valor" en los parámetros de la URL y lo decodifica
static boolean GetParam (const char *pParams, const char *pName, char *pOut, unsigned nOutSize)
{
	size_t nNameLen = strlen (pName);
	const char *p = pParams;
	while (p != 0 && *p != '\0')
	{
		const char *pEnd = strchr (p, '&');
		unsigned nLen = pEnd != 0 ? pEnd - p : strlen (p);
		if (nLen > nNameLen && strncmp (p, pName, nNameLen) == 0 && p[nNameLen] == '=')
		{
			URLDecode (p + nNameLen + 1, nLen - nNameLen - 1, pOut, nOutSize);
			return TRUE;
		}
		p = pEnd != 0 ? pEnd + 1 : 0;
	}

	pOut[0] = '\0';
	return FALSE;
}

static void URLEncode (const char *pIn, CString *pOut)
{
	static const char Hex[] = "0123456789ABCDEF";
	*pOut = "";
	for (const unsigned char *p = (const unsigned char *) pIn; *p != '\0'; p++)
	{
		char Buf[4];
		if (   (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9')
		    || *p == '-' || *p == '_' || *p == '.' || *p == '/')
		{
			Buf[0] = *p;
			Buf[1] = '\0';
		}
		else
		{
			Buf[0] = '%';
			Buf[1] = Hex[*p >> 4];
			Buf[2] = Hex[*p & 15];
			Buf[3] = '\0';
		}
		pOut->Append (Buf);
	}
}

static void HTMLEscape (const char *pIn, CString *pOut)
{
	*pOut = "";
	for (const char *p = pIn; *p != '\0'; p++)
	{
		switch (*p)
		{
		case '<':  pOut->Append ("&lt;");	break;
		case '>':  pOut->Append ("&gt;");	break;
		case '&':  pOut->Append ("&amp;");	break;
		case '"':  pOut->Append ("&quot;");	break;
		default:
			{
				char Buf[2] = {*p, '\0'};
				pOut->Append (Buf);
			}
			break;
		}
	}
}

static CX16Menu *s_pMenu = 0;			// (WebSetMenu)
static TSettings *s_pSet = 0;

void WebSetMenu (CX16Menu *pMenu, TSettings *pSettings)
{
	s_pMenu = pMenu;
	s_pSet = pSettings;
}

static unsigned WebMode (void)		{ return s_pSet->web; }		// 1 = completo, 2 = solo lectura
static const char *WebPassword (void)	{ return s_pSet->web_password; }	// "" = sin contraseña
static bool WebProtect (void)		{ return s_pSet->web_protect; }
static bool WebConfig (void)		{ return s_pSet->web_config && s_pMenu != 0; }
static bool WebLog (void)		{ return s_pSet->web_log; }

static bool Uses (const char *pFile, const char *pPath)	// pFile: "SD:/..." o ""
{
	return strncmp (pFile, "SD:/", 4) == 0 && WebPathIsUnder (pFile + 4, pPath);
}

// Lo que está puesto en el X16 (o la carpeta que lo tiene)
static bool InUse (const char *pPath)
{
	return Uses (s_pSet->disk, pPath) || Uses (s_pSet->cart, pPath) || Uses (s_pSet->sf2, pPath);
}

static const char *BaseOf (const char *pPath);

// La ruta con el nombre de verdad del fichero: FatFs también lo abre con el
// nombre corto (WPA_SU~1.CON), que es el que lleva una ~ (las rutas con
// partes vacías, «.» o acabadas en punto no pasan de CleanPath)
static void RealPath (const char *pPath, CString *pOut)
{
	*pOut = pPath;
	const char *pName = BaseOf (pPath);
	if (strchr (pName, '~') == 0)
	{
		return;
	}
	char Path[HTTP_MAX_PATH + 1];
	strncpy (Path, pPath, sizeof Path - 1);
	Path[sizeof Path - 1] = '\0';
	Path[pName - pPath] = '\0';
	char Folder[HTTP_MAX_PATH + 8];
	strcpy (Folder, "SD:/");
	strcat (Folder, Path);
	size_t nLen = strlen (Folder);
	if (nLen > 4)
	{
		Folder[nLen - 1] = '\0';		// (sin la / del final)
	}
	DIR Dir;
	FILINFO Info;
	if (f_opendir (&Dir, Folder) != FR_OK)
	{
		return;
	}
	while (f_readdir (&Dir, &Info) == FR_OK && Info.fname[0] != '\0')
	{
		if (strcasecmp (Info.altname, pName) == 0)
		{
			pOut->Format ("%s%s", Path, Info.fname);
			break;
		}
	}
	f_closedir (&Dir);
}

// Tienen contraseñas: ni se ven, ni se bajan, ni se tocan desde la web
static bool Secret (const char *pPath)
{
	CString Real;
	RealPath (pPath, &Real);
	return WebIsSecret (Real) || WebIsSecret (pPath);
}

// Lo del sistema, mientras esté protegido (menú, Red: desde la web no se
// puede cambiar)
static bool Protected (const char *pPath)
{
	CString Real;
	RealPath (pPath, &Real);
	return Secret (pPath) || (WebProtect () && (WebIsSystem (Real) || WebIsSystem (pPath)));
}

static bool ProtectedFolder (const char *pDir)
{
	CString Real;
	RealPath (pDir, &Real);
	return WebProtect () && (WebIsSystemFolder (Real) || WebIsSystemFolder (pDir));
}

// Por qué no se puede escribir ahora en la tarjeta (0: sí se puede)
static const char *CardTaken (void)
{
	return   CUpdate::Get ()->IsBusy () ? T ("Se está actualizando: espera a que termine")
	       : plat_card_lent () ? T (CARD_LENT) : 0;
}

// Código de seguridad: va en todos los enlaces y formularios de la página, y
// se exige en lo que cambia algo. Una página de fuera no lo conoce, así que no
// puede hacer que el navegador borre o cargue algo con un enlace escondido
static char s_CSRF[20] = "";

// Lo que se está moviendo: "mover" lo marca, se navega a la carpeta de destino
// y "Pegar aquí" lo mueve. Una sola cosa a la vez (la web es para una persona)
static char s_Cut[HTTP_MAX_PATH + 1] = "";
static bool s_bCutCopy = false;		// "copiar" en vez de "mover": se pega una copia

static bool IsDisk (const char *pName);
static const char *BaseOf (const char *pPath);

static bool ValidCSRF (const char *pParams, const char *pFormData);
static boolean ConfigRequest (const char *pChanges, CString *pResult);

static boolean CleanPath (const char *pIn, char *pOut, unsigned nOutSize)
{
	if (strstr (pIn, "..") != 0 || strchr (pIn, '\\') != 0 || strchr (pIn, ':') != 0)
	{
		return FALSE;
	}

	while (*pIn == '/')
	{
		pIn++;
	}
	// cada parte, con un nombre que la FAT no cambie al abrirla: así una ruta
	// solo se puede escribir de una manera (lo protegido se mira por su nombre)
	for (const char *p = pIn; *p != '\0'; p++)
	{
		if (   (*p == '/' && (p[1] == '/' || p[1] == '.' || p[1] == ' '))
		    || ((*p == '.' || *p == ' ') && (p[1] == '/' || p[1] == '\0')) || (p == pIn && *p == '.' && p[1] == '/'))
		{
			return FALSE;
		}
	}

	strncpy (pOut, pIn, nOutSize - 1);
	pOut[nOutSize - 1] = '\0';

	size_t nLen = strlen (pOut);
	while (nLen > 0 && pOut[nLen - 1] == '/')
	{
		pOut[--nLen] = '\0';
	}

	return TRUE;
}

static boolean HasExtension (const char *pName, const char *pExt)
{
	size_t nLen = strlen (pName);
	size_t nExtLen = strlen (pExt);
	return nLen > nExtLen && strcasecmp (pName + nLen - nExtLen, pExt) == 0;
}

static const char PageStyle[] =
	"<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">"
	"<title>X16MetalCircle</title><style>"
	"body{font-family:sans-serif;background:#10123a;color:#e8e8e8;margin:0;padding:12px}"
	"h1{color:#eeeb46;font-size:1.3em;margin:0 0 4px}"
	"a{color:#7fd6ff}.st{color:#8a8ca0;font-size:.9em}"
	".msg{background:#36efde;color:#000;padding:6px;margin:8px 0}"
	"table{border-collapse:collapse;width:100%}table.f{table-layout:fixed}"
	"td{padding:6px;border-bottom:1px solid #2a2c5a;vertical-align:middle}"
	"td.n{overflow:hidden;text-overflow:ellipsis;white-space:nowrap}"
	"td.s{text-align:right;color:#8a8ca0;white-space:nowrap;width:5.5em}"
	"form{margin:10px 0;padding:8px;background:#1c1f55;display:flex;flex-wrap:wrap;gap:6px;align-items:center}"
	"form input[name=q],form input[name=n]{flex:1;min-width:8em;max-width:20em}input[type=file]{max-width:100%}"
	"form.i{display:inline;margin:0;padding:0;background:none}"
	"form.i button,.cut a{background:none;border:0;color:#7fd6ff;padding:0;font:inherit;"
	"text-decoration:underline;cursor:pointer}"
	".pr{color:#8a8ca0}.cut{background:#3a3d8a;padding:6px;margin:8px 0}"
	"td.a{position:relative;width:2.2em;text-align:right}.t{display:none}"
	"label.m{display:inline-block;padding:0 .5em;font-size:1.4em;line-height:1;color:#7fd6ff;cursor:pointer}"
	".acts{display:none;position:absolute;right:4px;top:100%;z-index:5;background:#1c1f55;"
	"border:1px solid #3a3d8a;min-width:11em;text-align:left;padding:4px 0}"
	".t:checked~.acts{display:block}"
	".acts>*,.acts>form.i{display:block;padding:9px 14px;white-space:nowrap}"
	".acts a{text-decoration:none}.acts form.i button{text-decoration:none;padding:0;text-align:left}"
	"@media(min-width:960px){td.s{width:6em}td.a{width:29em;white-space:nowrap;text-align:left}"
	"label.m{display:none}.acts{display:inline;position:static;background:none;border:0;"
	"min-width:0;padding:0}.acts>*,.acts>form.i{display:inline;padding:0;margin-right:.7em}"
	".acts a,.acts form.i button{text-decoration:underline}}"
	"</style></head><body>";

static bool IsDisk (const char *pName)
{
	return HasExtension (pName, ".img");
}

// Un .bin puede ser cualquier cosa: aquí solo valen de cartucho los que el X16
// arranca solo, que empiezan por «CX16» (en el menú se puede elegir cualquiera)
static bool IsCartBin (const char *pPath)	// desde la raíz de la SD
{
	if (!HasExtension (pPath, ".bin"))
	{
		return false;
	}
	CString SDPath;
	SDPath.Format ("SD:/%s", pPath);
	FIL File;
	if (f_open (&File, SDPath, FA_READ) != FR_OK)
	{
		return false;
	}
	char Mark[4];
	UINT nRead = 0;
	bool bOK =    f_read (&File, Mark, sizeof Mark, &nRead) == FR_OK
		   && nRead == sizeof Mark && memcmp (Mark, "CX16", 4) == 0;
	f_close (&File);
	return bOK;
}

// Lo que se pone en el X16 al pulsar su nombre
static bool IsLoadable (const char *pPath)
{
	return    IsDisk (pPath) || HasExtension (pPath, ".prg") || HasExtension (pPath, ".crt")
	       || IsCartBin (pPath);
}

// Texto para JavaScript entre comillas simples: sin comillas simples ni '\'
static void JSText (const char *pText, CString *pOut)
{
	*pOut = "";
	for (const char *p = pText; *p != '\0'; p++)
	{
		char c[2] = {*p == '\'' || *p == '\\' ? ' ' : *p, '\0'};
		pOut->Append (c);
	}
}

////////////////////////////////////////////////////////////////////////////////
// Servidor web

CX16Web::CX16Web (CNetSubSystem *pNetSubSystem, CX16Web *pListener, unsigned nWorker)
:	CWebDaemon (pNetSubSystem, MAX_PAGE_SIZE, HTTP_PORT, REQUEST_TIMEOUT, pListener, nWorker),
	m_pNet (pNetSubSystem),
	m_bUploadOpen (FALSE),
	m_bUploadExists (FALSE),
	m_nUploadBytes (0),
	m_nUploadSaved (0),
	m_nUploadParts (0),
	m_pEdit (0),
	m_nEdit (0),
	m_bEditing (FALSE),
	m_bEditSaved (FALSE)
{
	m_bSpeedUp = FALSE;
	m_Token[0] = '\0';
	if (s_CSRF[0] == '\0')
	{
		CBcmRandomNumberGenerator Random;
		CString Code;
		Code.Format ("%08x%08x", Random.GetNumber (), Random.GetNumber ());
		strncpy (s_CSRF, Code, sizeof s_CSRF - 1);
	}
}

CWebDaemon *CX16Web::CreateWorker (unsigned nWorker)
{
	return new CX16Web (m_pNet, this, nWorker);
}

void CX16Web::WriteAccessLog (const CIPAddress &rRemoteIP, THTTPRequestMethod RequestMethod,
				   const char *pRequestURI, THTTPStatus Status, unsigned nContentLength)
{
	// sin registro: el puerto serie va lento y no aporta nada al usuario
}

////////////////////////////////////////////////////////////////////////////////
// Contraseña (webpass=): el servidor web de Circle no da las cabeceras de la
// petición (ni cookies ni Authorization) ni deja poner cabeceras en la
// respuesta, así que no hay contraseña "del navegador". Tras entrar con la
// contraseña se crea una clave de sesión al azar, que va en cada enlace y
// formulario de las páginas (parámetro k). Las claves se pierden al apagar.
// Va sin cifrar (HTTP): protege de curiosos de la red local, no de espías.

#define MAX_SESSIONS		6
#define LOGIN_MAX_FAILS		5
#define LOGIN_LOCK_SECONDS	30

static char s_Sessions[MAX_SESSIONS][17];
static unsigned s_nNextSession = 0;
static unsigned s_nLoginFails = 0;
static unsigned s_nLoginLockUntil = 0;		// segundos (CTimer::GetUptime)
static u64 s_nRandom = 0;

static u64 Random64 (void)
{
	if (s_nRandom == 0)
	{
		s_nRandom = CTimer::GetClockTicks64 () * 0x9E3779B97F4A7C15ULL | 1;
	}
	s_nRandom ^= CTimer::GetClockTicks64 ();	// mezcla el momento de cada petición
	s_nRandom ^= s_nRandom << 13;
	s_nRandom ^= s_nRandom >> 7;
	s_nRandom ^= s_nRandom << 17;
	return s_nRandom;
}

static boolean ValidSession (const char *pToken)
{
	if (strlen (pToken) != 16)
	{
		return FALSE;
	}
	for (unsigned i = 0; i < MAX_SESSIONS; i++)
	{
		if (s_Sessions[i][0] != '\0' && strcmp (s_Sessions[i], pToken) == 0)
		{
			return TRUE;
		}
	}
	return FALSE;
}

static const char *NewSession (void)
{
	char *pSlot = s_Sessions[s_nNextSession];
	s_nNextSession = (s_nNextSession + 1) % MAX_SESSIONS;
	u64 nValue = Random64 ();
	static const char Hex[] = "0123456789abcdef";
	for (unsigned i = 0; i < 16; i++)
	{
		pSlot[i] = Hex[(nValue >> (4 * i)) & 15];
	}
	pSlot[16] = '\0';
	return pSlot;
}

// Añade la clave de sesión a la página: a los enlaces internos (href="/...")
// y a la acción de los formularios POST como ?k=, y a todos los formularios
// como campo oculto (el navegador quita la parte ?... de la acción de un GET).
// Se escribe en un búfer reservado de una vez: añadir carácter a carácter a
// un CString lo copia entero cada vez y una carpeta grande tardaría mucho.
void CX16Web::AddToken (CString *pHtml)
{
	const char *pIn = *pHtml;
	unsigned nInLen = strlen (pIn);

	// lo que se añade: el código de seguridad y, con contraseña, la clave
	CString QueryText, HiddenText;
	if (m_Token[0] != '\0')
	{
		QueryText.Format ("k=%s&t=%s", m_Token, s_CSRF);
		HiddenText.Format ("<input type=\"hidden\" name=\"k\" value=\"%s\">"
				   "<input type=\"hidden\" name=\"t\" value=\"%s\">", m_Token, s_CSRF);
	}
	else
	{
		QueryText.Format ("t=%s", s_CSRF);
		HiddenText.Format ("<input type=\"hidden\" name=\"t\" value=\"%s\">", s_CSRF);
	}
	const char *Hidden = HiddenText;
	unsigned nHidden = strlen (Hidden);
	const char *pQuery = QueryText;
	unsigned nToken = strlen (pQuery);

	// cuántos sitios: cada uno añade como mucho la clave o el campo oculto
	unsigned nPlaces = 0;
	for (const char *q = pIn; (q = strchr (q, '<')) != 0; q++)
	{
		nPlaces++;
	}
	unsigned nMax = nInLen + nPlaces * (nHidden + nToken + 4) + 1;
	char *pOut = new char[nMax];
	if (pOut == 0)
	{
		return;
	}
	unsigned nOut = 0;
	auto Put = [&] (const char *pText, unsigned nLen)
	{
		if (nOut + nLen < nMax)
		{
			memcpy (pOut + nOut, pText, nLen);
			nOut += nLen;
		}
	};

	const char *p = pIn;
	boolean bInForm = FALSE;		// dentro de una etiqueta <form ...>
	boolean bPostForm = FALSE;
	while (*p != '\0')
	{
		if (strncmp (p, "<form", 5) == 0)
		{
			const char *pClose = strchr (p, '>');
			bInForm = pClose != 0;
			bPostForm = FALSE;
			for (const char *q = p; pClose != 0 && q + 13 <= pClose; q++)
			{
				if (strncmp (q, "method=\"post\"", 13) == 0)
				{
					bPostForm = TRUE;
				}
			}
		}

		boolean bHref = strncmp (p, "href=\"/", 7) == 0;
		boolean bAction = bInForm && bPostForm && strncmp (p, "action=\"/", 9) == 0;
		if (bHref || bAction)
		{
			const char *pOpen = strchr (p, '"');
			const char *pEnd = pOpen != 0 ? strchr (pOpen + 1, '"') : 0;
			if (pEnd != 0)
			{
				boolean bQuery = FALSE;
				for (const char *q = p; q < pEnd; q++)
				{
					bQuery |= *q == '?';
				}
				Put (p, pEnd - p);
				Put (bQuery ? "&" : "?", 1);
				Put (pQuery, nToken);
				p = pEnd;
				continue;
			}
		}

		if (*p == '>' && bInForm)
		{
			Put (">", 1);
			Put (Hidden, nHidden);	// detrás de la etiqueta <form ...>
			bInForm = FALSE;
			p++;
			continue;
		}

		Put (p, 1);
		p++;
	}
	pOut[nOut] = '\0';
	*pHtml = pOut;
	delete [] pOut;
}

THTTPStatus CX16Web::SendLogin (const char *pMessage, u8 *pBuffer, unsigned *pLength)
{
	CString Html, Line;
	Html.Format ("<!DOCTYPE html><html lang=\"%s\"><head><meta charset=\"utf-8\">"
		     "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">"
		     "<title>X16MetalCircle</title><style>"
		     "body{font-family:sans-serif;background:#10123a;color:#e8e8e8;margin:0;padding:12px}"
		     "h1{color:#eeeb46;font-size:1.3em}.msg{background:#36efde;color:#000;padding:6px;margin:8px 0}"
		     "form{margin:10px 0;padding:8px;background:#1c1f55}"
		     "</style></head><body>", WebLanguage ());
	Line.Format ("<h1>X16MetalCircle %s</h1>", WebVersion ());
	Html.Append (Line);
	if (pMessage != 0 && *pMessage != '\0')
	{
		Line.Format ("<div class=\"msg\">%s</div>", pMessage);
		Html.Append (Line);
	}
	Line.Format ("<form method=\"post\" action=\"/login\">%s <input type=\"password\" name=\"p\" autofocus> "
		     "<input type=\"submit\" value=\"%s\"></form></body></html>",
		     T ("Contraseña:"), T ("Entrar"));
	Html.Append (Line);

	unsigned nLen = Html.GetLength ();
	if (nLen > *pLength)
	{
		return HTTPContentBufferTooSmall;
	}
	memcpy (pBuffer, (const char *) Html, nLen);
	*pLength = nLen;
	return HTTPOK;
}

THTTPStatus CX16Web::GetContent (const char *pPath, const char *pParams, const char *pFormData,
				      u8 *pBuffer, unsigned *pLength, const char **ppContentType)
{
	char Arg[HTTP_MAX_PATH + 1];
	char Clean[HTTP_MAX_PATH + 1];

	// contraseña: sin una clave de sesión válida, solo la página de entrada
	m_Token[0] = '\0';
	const char *pPassword = WebPassword ();
	if (*pPassword != '\0')
	{
		if (strcmp (pPath, "/login") == 0)
		{
			char Try[40];
			GetParam (pFormData, "p", Try, sizeof Try);
			unsigned nNow = CTimer::Get ()->GetUptime ();
			if (nNow < s_nLoginLockUntil)
			{
				return SendLogin (T ("Demasiados intentos: espera unos segundos"), pBuffer, pLength);
			}
			if (strcmp (Try, pPassword) != 0)
			{
				if (++s_nLoginFails >= LOGIN_MAX_FAILS)
				{
					s_nLoginFails = 0;
					s_nLoginLockUntil = nNow + LOGIN_LOCK_SECONDS;
				}
				return SendLogin (T ("Contraseña incorrecta"), pBuffer, pLength);
			}
			s_nLoginFails = 0;
			strcpy (m_Token, NewSession ());
			return SendDirectory ("", "", pBuffer, pLength);
		}
		char Token[24];
		GetParam (pParams, "k", Token, sizeof Token);
		if (!ValidSession (Token))
		{
			if (strncmp (pPath, "/sd/", 4) == 0)
			{
				return HTTPNotFound;		// (Circle no tiene 403)
			}
			return SendLogin ("", pBuffer, pLength);
		}
		strcpy (m_Token, Token);
	}

	plat_card_refresh ();			// (lo que el X16 haya escrito en la tarjeta)

	// solo lectura: nada de subir, borrar ni crear carpetas
	boolean bReadOnly = WebMode () == 2;

	// /sd/<ruta>: descarga de un fichero
	if (strncmp (pPath, "/sd/", 4) == 0)
	{
		URLDecode (pPath + 4, strlen (pPath + 4), Arg, sizeof Arg);
		if (!CleanPath (Arg, Clean, sizeof Clean))
		{
			return HTTPBadRequest;
		}
		return SendFile (Clean);
	}

	GetParam (pParams, "d", Arg, sizeof Arg);
	if (!CleanPath (Arg, Clean, sizeof Clean))
	{
		Clean[0] = '\0';
	}

	CString Message;

	boolean bChanges =    strcmp (pPath, "/up") == 0 || strcmp (pPath, "/del") == 0
			   || strcmp (pPath, "/mkdir") == 0
			   || strcmp (pPath, "/ren") == 0 || strcmp (pPath, "/mv") == 0
			   || strcmp (pPath, "/cp") == 0 || strcmp (pPath, "/edsave") == 0
			   || (strcmp (pPath, "/config") == 0 && pFormData != 0 && *pFormData != '\0')
			   || strcmp (pPath, "/pi") == 0;
	if ((bChanges || strcmp (pPath, "/load") == 0 || strcmp (pPath, "/x16") == 0) && !ValidCSRF (pParams, pFormData))
	{
		Message = T ("Petición caducada: vuelve a cargar la página");
	}
	else if (bReadOnly && bChanges)
	{
		Message = T ("La web está en modo solo lectura");
	}
	else if (bChanges && strcmp (pPath, "/config") != 0 && strcmp (pPath, "/pi") != 0 && CardTaken () != 0)
	{
		Message = CardTaken ();
	}
	else if (CUpdate::Get ()->IsBusy () && (bChanges || strcmp (pPath, "/load") == 0 || strcmp (pPath, "/x16") == 0))
	{
		Message = CardTaken ();
	}
	else if (strcmp (pPath, "/x16") == 0)
	{
		char Do[8];
		GetParam (pParams, "do", Do, sizeof Do);
		if (strcmp (Do, "reset") == 0 || strcmp (Do, "eject") == 0)
		{
			CString Request;
			Request.Format ("!%s", Do);
			if (ConfigRequest (Request, &Message))
			{
				Message = Do[0] == 'r' ? T ("X16 reiniciado") : T ("Disco quitado");
			}
		}
	}
	else if (strcmp (pPath, "/ren") == 0)
	{
		Message = Rename (pParams);
	}
	else if (strcmp (pPath, "/mv") == 0)
	{
		Message = Move (pParams);
	}
	else if (strcmp (pPath, "/cp") == 0)
	{
		Message = Copy (pParams);
	}
	else if (strcmp (pPath, "/speeddown") == 0 || strcmp (pPath, "/speedup") == 0)
	{
		// la prueba de velocidad de la red (página del registro): bajar
		// mb= MB de relleno desde la memoria, o subirlos (se tiran: ver
		// UploadBegin); sin la tarjeta, para separar la red de la SD
		if (!WebLog ())
		{
			return HTTPNotFound;
		}
		if (pPath[6] == 'd')
		{
			char MB[8];
			unsigned nMB = 0;
			if (GetParam (pParams, "mb", MB, sizeof MB))
			{
				for (const char *p = MB; *p >= '0' && *p <= '9'; p++)
				{
					nMB = nMB * 10 + (*p - '0');
				}
			}
			if (nMB < 1 || nMB > 256)
			{
				nMB = 16;
			}
			SendPatternLater ((u64) nMB << 20);
		}
		*ppContentType = "text/plain";
		*pLength = 2;
		memcpy (pBuffer, "ok", 2);
		return HTTPOK;
	}
	else if (strcmp (pPath, "/log") == 0 || strcmp (pPath, "/logdata") == 0)
	{
		if (!WebLog ())
		{
			if (pPath[4] == 'd')
			{
				return HTTPNotFound;
			}
			Message = T ("El registro por la web está apagado (menú, Red)");
		}
		else
		{
			return pPath[4] == 'd' ? SendLogData (pParams, pBuffer, pLength, ppContentType)
					       : SendLog (pBuffer, pLength);
		}
	}
	else if (strcmp (pPath, "/config") == 0)
	{
		char Page[8];
		unsigned nPage = 0;
		GetParam (pParams, "p", Page, sizeof Page);
		for (const char *q = Page; *q >= '0' && *q <= '9' && nPage < 1000; q++)
		{
			nPage = nPage * 10 + (*q - '0');
		}
		if (!WebConfig ())
		{
			Message = T ("La configuración desde la web está apagada (menú, Red)");
		}
		else
		{
			if (pFormData != 0 && *pFormData != '\0')
			{
				Message = SaveConfig (nPage, pFormData);	// (y así ya se ha vuelto a leer)
			}
			return SendConfig (nPage, Message, pBuffer, pLength);
		}
	}
	else if (strcmp (pPath, "/pi") == 0)
	{
		if (!WebConfig ())
		{
			Message = T ("La configuración desde la web está apagada (menú, Red)");
		}
		else
		{
			return SendPi (pFormData, pBuffer, pLength);
		}
	}
	else if (strcmp (pPath, "/edit") == 0 || strcmp (pPath, "/edsave") == 0)
	{
		if (pPath[3] == 's')
		{
			Message = EditResult ();
		}
		char File[HTTP_MAX_PATH + 1], CleanFile[HTTP_MAX_PATH + 1];
		if (   GetParam (pParams, "f", File, sizeof File) && CleanPath (File, CleanFile, sizeof CleanFile)
		    && CleanFile[0] != '\0')
		{
			return SendEditor (CleanFile, Message, pBuffer, pLength);
		}
	}
	else if (strcmp (pPath, "/cut") == 0)
	{
		char File[HTTP_MAX_PATH + 1], CleanFile[HTTP_MAX_PATH + 1];
		if (   GetParam (pParams, "f", File, sizeof File) && CleanPath (File, CleanFile, sizeof CleanFile)
		    && CleanFile[0] != '\0')
		{
			strcpy (s_Cut, CleanFile);
			char Copy[4];
			s_bCutCopy = GetParam (pParams, "c", Copy, sizeof Copy) && Copy[0] == '1';
		}
	}
	else if (strcmp (pPath, "/nocut") == 0)
	{
		s_Cut[0] = '\0';
	}
	else if (strcmp (pPath, "/up") == 0)
	{
		Message = UploadResult ();
	}
	else if (strcmp (pPath, "/del") == 0 || strcmp (pPath, "/load") == 0)
	{
		char File[HTTP_MAX_PATH + 1], CleanFile[HTTP_MAX_PATH + 1];
		GetParam (pParams, "f", File, sizeof File);
		if (File[0] != '\0' && CleanPath (File, CleanFile, sizeof CleanFile))
		{
			CString SDPath;
			SDPath.Format ("SD:/%s", CleanFile);

			if (pPath[1] == 'd')
			{
				FILINFO Info;
				boolean bDir = f_stat (SDPath, &Info) == FR_OK && (Info.fattrib & AM_DIR);
				FRESULT Result;
				if (Protected (CleanFile))
				{
					Message.Format (T ("Protegido: %s"), CleanFile);
				}
				else if (InUse (CleanFile))
				{
					Message.Format (T ("En uso: %s (sácalo antes)"), CleanFile);
				}
				else if ((Result = f_unlink (SDPath)) == FR_OK)
				{
					Message.Format (T ("Borrado: %s"), CleanFile);
				}
				else
				{
					Message.Format (bDir && Result == FR_DENIED ? T ("La carpeta no está vacía: %s")
										  : T ("No se pudo borrar %s"), CleanFile);
				}
			}
			else
			{
				if (!IsLoadable (CleanFile) || SDPath.GetLength () >= sizeof s_pSet->disk)
				{
					Message.Format (T ("El X16 no puede abrir %s"), CleanFile);
				}
				else
				{
					CString Request;
					Request.Format ("!open=%s", (const char *) SDPath);
					if (ConfigRequest (Request, &Message) && Message.GetLength () == 0)
					{
						Message.Format (T ("En el X16: %s"), CleanFile);
					}
				}
			}
		}
	}
	else if (strcmp (pPath, "/mkdir") == 0)
	{
		char Name[HTTP_MAX_PATH + 1];
		GetParam (pParams, "n", Name, sizeof Name);
		if (ProtectedFolder (Clean))
		{
			Message = T ("Protegido: aquí no se puede crear nada");
		}
		else if (!WebValidName (Name))
		{
			Message = T ("Nombre no válido");
		}
		else
		{
			CString SDPath;
			SDPath.Format (Clean[0] != '\0' ? "SD:/%s/%s" : "SD:/%s%s", Clean, Name);
			Message.Format (f_mkdir (SDPath) == FR_OK ? T ("Carpeta creada: %s") : T ("No se pudo crear %s"),
					Name);
		}
	}
	else if (strcmp (pPath, "/") != 0 && strcmp (pPath, "/index.html") != 0)
	{
		return HTTPNotFound;
	}

	return SendDirectory (Clean, Message, pBuffer, pLength);
}

static bool ValidCSRF (const char *pParams, const char *pFormData)
{
	char Code[sizeof s_CSRF];
	if (   !GetParam (pParams, "t", Code, sizeof Code)
	    && (pFormData == 0 || !GetParam (pFormData, "t", Code, sizeof Code)))
	{
		return false;
	}
	return s_CSRF[0] != '\0' && strcmp (Code, s_CSRF) == 0;
}

// La última '/' de una ruta (Circle no tiene strrchr)
static const char *LastSlash (const char *pPath)
{
	const char *pLast = 0;
	for (const char *p = pPath; *p != '\0'; p++)
	{
		if (*p == '/')
		{
			pLast = p;
		}
	}
	return pLast;
}

// La carpeta de una ruta ("juegos/a.tap" -> "juegos"; "a.tap" -> "")
static void ParentOf (const char *pPath, char *pOut, unsigned nSize)
{
	size_t nLen = strnlen (pPath, nSize - 1);
	memcpy (pOut, pPath, nLen);
	pOut[nLen] = '\0';
	const char *pSlash = LastSlash (pOut);
	if (pSlash != 0)
	{
		pOut[pSlash - pOut] = '\0';
	}
	else
	{
		pOut[0] = '\0';
	}
}

static const char *BaseOf (const char *pPath)
{
	const char *pSlash = LastSlash (pPath);
	return pSlash != 0 ? pSlash + 1 : pPath;
}

static void SDPathOf (const char *pDir, const char *pName, CString *pOut)
{
	pOut->Format (pDir[0] != '\0' ? "SD:/%s/%s" : "SD:/%s%s", pDir, pName);
}

// Lo que se comprueba antes de quitar algo de su sitio (renombrar o mover)
static const char *CheckSource (const char *pPath)
{
	FILINFO Info;
	CString SDPath;
	SDPath.Format ("SD:/%s", pPath);
	if (pPath[0] == '\0' || f_stat (SDPath, &Info) != FR_OK)
	{
		return T ("No existe: %s");
	}
	if (Protected (pPath))
	{
		return T ("Protegido: %s");
	}
	if (InUse (pPath))
	{
		return T ("En uso: %s (sácalo antes)");
	}
	return 0;
}

// /ren?f=<ruta>&n=<nombre nuevo>: en la misma carpeta
CString CX16Web::Rename (const char *pParams)
{
	CString Message;
	char Arg[HTTP_MAX_PATH + 1], Path[HTTP_MAX_PATH + 1], Name[HTTP_MAX_PATH + 1];
	if (   !GetParam (pParams, "f", Arg, sizeof Arg) || !CleanPath (Arg, Path, sizeof Path)
	    || !GetParam (pParams, "n", Name, sizeof Name))
	{
		return CString (T ("Petición no válida"));
	}
	const char *pError = CheckSource (Path);
	if (pError != 0)
	{
		Message.Format (pError, Path);
		return Message;
	}
	if (!WebValidName (Name))
	{
		return CString (T ("Nombre no válido"));
	}
	char Dir[HTTP_MAX_PATH + 1];
	ParentOf (Path, Dir, sizeof Dir);
	CString From, To, NewRel;
	From.Format ("SD:/%s", Path);
	SDPathOf (Dir, Name, &To);
	NewRel.Format (Dir[0] != '\0' ? "%s/%s" : "%s%s", Dir, Name);
	FILINFO Info;
	if (Protected (NewRel))
	{
		Message.Format (T ("Protegido: %s"), Name);
	}
	else if (strcasecmp (BaseOf (Path), Name) != 0 && f_stat (To, &Info) == FR_OK)
	{
		Message.Format (T ("Ya existe %s"), Name);
	}
	else if (f_rename (From, To) == FR_OK)
	{
		Message.Format (T ("Renombrado: %s"), Name);
	}
	else
	{
		Message.Format (T ("No se pudo renombrar %s"), BaseOf (Path));
	}
	return Message;
}

// /mv?f=<ruta>&to=<carpeta>: a otra carpeta de la SD (no se copia: es inmediato)
CString CX16Web::Move (const char *pParams)
{
	CString Message;
	char Arg[HTTP_MAX_PATH + 1], Path[HTTP_MAX_PATH + 1], Dest[HTTP_MAX_PATH + 1];
	if (   !GetParam (pParams, "f", Arg, sizeof Arg) || !CleanPath (Arg, Path, sizeof Path))
	{
		return CString (T ("Petición no válida"));
	}
	if (!GetParam (pParams, "to", Arg, sizeof Arg) || !CleanPath (Arg, Dest, sizeof Dest))
	{
		Dest[0] = '\0';		// la raíz
	}
	const char *pError = CheckSource (Path);
	if (pError != 0)
	{
		Message.Format (pError, Path);
		return Message;
	}
	FILINFO Info;
	CString DestSD;
	DestSD.Format ("SD:/%s", Dest);
	if (Dest[0] != '\0' && (f_stat (DestSD, &Info) != FR_OK || !(Info.fattrib & AM_DIR)))
	{
		Message.Format (T ("No existe: %s"), Dest);
		return Message;
	}
	if (ProtectedFolder (Dest))
	{
		return CString (T ("Protegido: aquí no se puede crear nada"));
	}
	if (WebPathIsUnder (Dest, Path))
	{
		return CString (T ("No se puede mover una carpeta dentro de sí misma"));
	}
	const char *pName = BaseOf (Path);
	CString From, To, NewRel;
	From.Format ("SD:/%s", Path);
	SDPathOf (Dest, pName, &To);
	NewRel.Format (Dest[0] != '\0' ? "%s/%s" : "%s%s", Dest, pName);
	if (Protected (NewRel))
	{
		Message.Format (T ("Protegido: %s"), pName);
	}
	else if (f_stat (To, &Info) == FR_OK)
	{
		Message.Format (T ("Ya existe %s"), pName);
	}
	else if (f_rename (From, To) == FR_OK)
	{
		Message.Format (T ("Movido: %s"), pName);
		if (strcmp (s_Cut, Path) == 0)
		{
			s_Cut[0] = '\0';
		}
	}
	else
	{
		Message.Format (T ("No se pudo mover %s"), pName);
	}
	return Message;
}

// /cp?f=<fichero>&to=<carpeta>: una copia en otra carpeta (o en la misma, como
// "nombre (2).ext"); si ya hay uno con ese nombre, también con "(2)". Se copia
// a trozos con un nombre temporal (CFileCopy): la emulación sigue y nunca
// queda un fichero a medias
CString CX16Web::Copy (const char *pParams)
{
	CString Message;
	char Arg[HTTP_MAX_PATH + 1], Path[HTTP_MAX_PATH + 1], Dest[HTTP_MAX_PATH + 1];
	if (!GetParam (pParams, "f", Arg, sizeof Arg) || !CleanPath (Arg, Path, sizeof Path) || Path[0] == '\0')
	{
		return CString (T ("Petición no válida"));
	}
	if (!GetParam (pParams, "to", Arg, sizeof Arg) || !CleanPath (Arg, Dest, sizeof Dest))
	{
		Dest[0] = '\0';		// la raíz
	}
	FILINFO Info;
	CString From, DestSD;
	From.Format ("SD:/%s", Path);
	if (f_stat (From, &Info) != FR_OK)
	{
		Message.Format (T ("No existe: %s"), Path);
		return Message;
	}
	if (Secret (Path))
	{
		Message.Format (T ("Protegido: %s"), Path);
		return Message;
	}
	if (Info.fattrib & AM_DIR)
	{
		return CString (T ("Las carpetas no se copian (sí se pueden mover)"));
	}
	DestSD.Format ("SD:/%s", Dest);
	if (Dest[0] != '\0' && (f_stat (DestSD, &Info) != FR_OK || !(Info.fattrib & AM_DIR)))
	{
		Message.Format (T ("No existe: %s"), Dest);
		return Message;
	}
	if (ProtectedFolder (Dest))
	{
		return CString (T ("Protegido: aquí no se puede crear nada"));
	}

	// el nombre: el mismo o, si ya hay uno, "nombre (2).ext"
	char Name[HTTP_MAX_PATH + 1];
	strncpy (Name, BaseOf (Path), sizeof Name - 1);
	Name[sizeof Name - 1] = '\0';
	CString To;
	SDPathOf (Dest, Name, &To);
	if (f_stat (To, &Info) == FR_OK)
	{
		char Free[HTTP_MAX_PATH + 1];
		if (!CFileCopy::FreeName (DestSD, Name, Free, sizeof Free))
		{
			Message.Format (T ("Ya existe %s"), Name);
			return Message;
		}
		strcpy (Name, Free);
		SDPathOf (Dest, Name, &To);
	}
	CString NewRel;
	NewRel.Format (Dest[0] != '\0' ? "%s/%s" : "%s%s", Dest, Name);
	if (Protected (NewRel))
	{
		Message.Format (T ("Protegido: %s"), Name);
		return Message;
	}

	static CFileCopy Copy;		// una copia a la vez desde la web
	if (Copy.IsActive ())
	{
		return CString (T ("Ya hay una copia en marcha"));
	}
	const char *pError = Copy.Start (From, To, "~x16web.tmp", FALSE);
	if (pError != 0)
	{
		Message.Format (T (pError), Name);
		return Message;
	}
	int nResult;
	while ((nResult = Copy.Step (256 * 1024)) == 0)
	{
		CScheduler::Get ()->Yield ();	// el emulador sigue mientras tanto
	}
	if (nResult < 0)
	{
		Message.Format (T (Copy.GetError ()), Name);
		return Message;
	}
	if (strcmp (s_Cut, Path) == 0)
	{
		s_Cut[0] = '\0';
	}
	Message.Format (T ("Copiado: %s"), Name);
	return Message;
}

THTTPStatus CX16Web::SendFile (const char *pRelPath)
{
	CString SDPath;
	SDPath.Format ("SD:/%s", pRelPath);

	FILINFO Info;
	if (Secret (pRelPath) || f_stat (SDPath, &Info) != FR_OK || (Info.fattrib & AM_DIR))
	{
		return HTTPNotFound;
	}

	SendFileLater (SDPath, BaseOf (pRelPath));	// a trozos, después de la cabecera

	return HTTPOK;
}

////////////////////////////////////////////////////////////////////////////////
// Subidas: el formulario multipart llega a trozos (CWebDaemon) y cada fichero
// se escribe mientras llega, en un temporal; solo al terminar bien se pone en
// su sitio, así que si algo falla el que había no se pierde. Con r=<nombre>,
// el primero sustituye a ese fichero (que tiene que existir).

void CX16Web::RequestStart (void)
{
	if (m_bUploadOpen)
	{
		m_UploadWriter.End ();
		f_close (&m_UploadFile);
		f_unlink (m_UploadTemp);
		m_bUploadOpen = FALSE;
	}
	m_nUploadSaved = 0;
	m_nUploadParts = 0;
	m_UploadError = "";
	m_bSpeedUp = FALSE;
	delete [] m_pEdit;
	m_pEdit = 0;
	m_nEdit = 0;
	m_bEditing = FALSE;
	m_bEditSaved = FALSE;
}

boolean CX16Web::UploadBegin (const char *pPath, const char *pParams, const char *pFormData,
				   const char *pFileName)
{
	m_nUploadParts++;
	if (strcmp (pPath, "/edsave") == 0)
	{
		return m_nUploadParts == 1 && EditBegin (pParams, pFormData);
	}
	if (strcmp (pPath, "/speedup") == 0)
	{
		// la prueba de velocidad (desde la página del registro): lo que
		// llega se cuenta y se tira, sin la tarjeta
		if (m_nUploadParts > 1 || !WebLog () || !SessionOK (pParams, pFormData))
		{
			return FALSE;
		}
		m_bSpeedUp = TRUE;
		m_NetStats.Begin ("upload speedtest", "speedtest.bin", CTimer::GetClockTicks64 ());
		return TRUE;
	}
	if (strcmp (pPath, "/up") != 0 || m_UploadError.GetLength () > 0)
	{
		return FALSE;			// (tras un error, no se guarda nada más)
	}

	// lo mismo que mira GetContent antes de nada, pero antes de escribir
	if (!SessionOK (pParams, pFormData))
	{
		return FALSE;			// (GetContent dará la página de entrada)
	}
	if (!ValidCSRF (pParams, pFormData))
	{
		m_UploadError = T ("Petición caducada: vuelve a cargar la página");
		return FALSE;
	}
	if (WebMode () == 2)
	{
		m_UploadError = T ("La web está en modo solo lectura");
		return FALSE;
	}
	if (CardTaken () != 0)
	{
		m_UploadError = CardTaken ();
		return FALSE;
	}

	char Arg[HTTP_MAX_PATH + 1], Dir[HTTP_MAX_PATH + 1];
	GetParam (pParams, "d", Arg, sizeof Arg);
	if (!CleanPath (Arg, Dir, sizeof Dir))
	{
		Dir[0] = '\0';
	}
	char Replace[HTTP_MAX_PATH + 1];
	if (!GetParam (pParams, "r", Replace, sizeof Replace))
	{
		Replace[0] = '\0';
	}
	if (ProtectedFolder (Dir))
	{
		m_UploadError = T ("Protegido: aquí no se puede crear nada");
		return FALSE;
	}

	// algunos navegadores mandan la ruta completa: solo vale el nombre
	const char *pBase = pFileName;
	for (const char *p = pFileName; *p != '\0'; p++)
	{
		if (*p == '/' || *p == '\\' || *p == ':')
		{
			pBase = p + 1;
		}
	}
	if (*pBase == '\0' || strstr (pBase, "..") != 0)
	{
		return FALSE;
	}
	if (Replace[0] != '\0')
	{
		if (m_nUploadParts > 1)
		{
			return FALSE;		// al sustituir, solo el primero
		}
		pBase = Replace;
	}
	if (!WebValidName (pBase))
	{
		m_UploadError.Format (T ("Nombre no válido: %s"), pBase);
		return FALSE;
	}

	CString Rel;
	m_UploadPath.Format (Dir[0] != '\0' ? "SD:/%s/%s" : "SD:/%s%s", Dir, pBase);
	Rel.Format (Dir[0] != '\0' ? "%s/%s" : "%s%s", Dir, pBase);
	m_UploadTemp.Format ("%s.~subida%u", (const char *) m_UploadPath, GetWorker ());	// (una por trabajador)
	m_UploadName = pBase;
	FILINFO Info;
	m_bUploadExists = f_stat (m_UploadPath, &Info) == FR_OK;
	if (Protected (Rel))
	{
		m_UploadError.Format (T ("Protegido: %s"), pBase);
		return FALSE;
	}
	if (InUse (Rel))
	{
		m_UploadError.Format (T ("En uso: %s (sácalo antes)"), pBase);
		return FALSE;
	}
	if (Replace[0] != '\0' && !m_bUploadExists)
	{
		m_UploadError.Format (T ("No existe: %s"), pBase);
		return FALSE;
	}
	if (m_bUploadExists && (Info.fattrib & AM_DIR))
	{
		m_UploadError.Format (T ("Ya existe %s"), pBase);
		return FALSE;
	}

	if (f_open (&m_UploadFile, m_UploadTemp, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK)
	{
		m_UploadError.Format (T ("No se pudo guardar %s"), pBase);
		return FALSE;
	}
	m_bUploadOpen = TRUE;
	m_UploadWriter.Begin (&m_UploadFile);
	m_nUploadBytes = 0;
	m_NetStats.Begin ("upload", pBase, CTimer::GetClockTicks64 ());
	return TRUE;
}

// El bloque de la subida, a la SD
boolean CX16Web::FlushUpload (void)
{
	if (m_UploadWriter.IsEmpty ())
	{
		return TRUE;
	}
	u64 nT0 = CTimer::GetClockTicks64 ();
	boolean bOK = m_UploadWriter.Flush ();
	m_NetStats.AddSD ((unsigned) (CTimer::GetClockTicks64 () - nT0));
	return bOK;
}

boolean CX16Web::UploadData (const u8 *pData, unsigned nLength)
{
	if (m_bSpeedUp)
	{
		m_NetStats.AddBytes (nLength);
		return TRUE;
	}
	if (m_bEditing)
	{
		if (m_nEdit + nLength > EDIT_MAX_SIZE)
		{
			m_UploadError.Format (T ("Demasiado grande para el editor (más de %u KB)"), EDIT_MAX_SIZE / 1024);
			return FALSE;
		}
		memcpy (m_pEdit + m_nEdit, pData, nLength);
		m_nEdit += nLength;
		return TRUE;
	}
	if (!m_bUploadOpen)
	{
		return FALSE;
	}
	for (unsigned nDone = 0; nDone < nLength;)
	{
		nDone += m_UploadWriter.Add (pData + nDone, nLength - nDone);
		if (m_UploadWriter.IsFull ())
		{
			if (!FlushUpload ())
			{
				return FALSE;
			}
			CScheduler::Get ()->Yield ();	// que siga la emulación entre bloque y bloque
		}
	}
	m_NetStats.AddBytes (nLength);
	m_nUploadBytes += nLength;
	return TRUE;
}

void CX16Web::UploadEnd (boolean bComplete)
{
	if (m_bSpeedUp)
	{
		m_bSpeedUp = FALSE;
		NetStatsEnd (bComplete);
		return;
	}
	if (m_bEditing)
	{
		m_bEditing = FALSE;
		EditEnd (bComplete);
		return;
	}
	if (!m_bUploadOpen)
	{
		return;
	}
	m_bUploadOpen = FALSE;
	bComplete = bComplete && FlushUpload ();	// (el último trozo)
	m_UploadWriter.End ();
	u64 nT0 = CTimer::GetClockTicks64 ();
	boolean bOK = f_close (&m_UploadFile) == FR_OK && bComplete;
	if (bOK && m_bUploadExists)
	{
		bOK = f_unlink (m_UploadPath) == FR_OK;
	}
	if (bOK)
	{
		bOK = f_rename (m_UploadTemp, m_UploadPath) == FR_OK;
	}
	m_NetStats.AddSD ((unsigned) (CTimer::GetClockTicks64 () - nT0));	// (cerrar y renombrar)
	NetStatsEnd (bOK);
	if (!bOK)
	{
		f_unlink (m_UploadTemp);
		if (m_UploadError.GetLength () == 0)
		{
			m_UploadError.Format (T ("No se pudo guardar %s"), (const char *) m_UploadName);
		}
		return;
	}
	m_nUploadSaved++;
}

// El mensaje de /up, cuando ya ha llegado todo
CString CX16Web::UploadResult (void)
{
	CString Message;
	if (m_UploadError.GetLength () > 0)
	{
		if (m_nUploadSaved > 0)
		{
			Message.Format (T ("Subidos %u fichero(s)"), m_nUploadSaved);
			Message.Append (". ");
		}
		Message.Append (m_UploadError);
	}
	else if (m_nUploadSaved == 0)
	{
		Message = T ("No se ha recibido ningún fichero");
	}
	else
	{
		Message.Format (T ("Subidos %u fichero(s)"), m_nUploadSaved);
	}
	return Message;
}

////////////////////////////////////////////////////////////////////////////////
// El editor de textos: /edit?f=<fichero> lo enseña (para editar o solo para
// verlo) y el formulario lo manda a /edsave?f=<fichero> como multipart, con el
// texto en el campo «x», que llega a trozos como un fichero (IsTextUpload):
// así no tiene el límite de los demás campos y vale sin JavaScript. Se guarda
// como estaba el original (codificación y finales de línea: webfiles.cpp), en
// un fichero aparte que luego toma su nombre; lo del sistema deja el de antes
// en <nombre>.bak.

// Lo que se puede hacer con un fichero en el editor: 0 nada, 1 verlo, 2 editarlo
static unsigned EditModeFor (const char *pRel)
{
	if (!WebIsTextName (pRel) || !s_pSet->web_edit || Secret (pRel))
	{
		return 0;
	}
	if (WebMode () == 2 || Protected (pRel) || InUse (pRel))
	{
		return 1;
	}
	return 2;
}

// cmdline.txt: una sola línea (la de la raíz)
static bool IsOneLine (const char *pRel)
{
	return strcasecmp (pRel, "cmdline.txt") == 0;
}

// <ruta sin extensión>.bak
static void BackupPathOf (const char *pSDPath, CString *pOut)
{
	const char *pSlash = FindLast (pSDPath, '/');
	const char *pDot = FindLast (pSDPath, '.');
	if (pDot == 0 || (pSlash != 0 && pDot < pSlash))
	{
		pOut->Format ("%s.bak", pSDPath);
	}
	else
	{
		char Base[HTTP_MAX_PATH + 8];		// (CString::Format de Circle no entiende "%.*s")
		unsigned nLen = pDot - pSDPath < (int) sizeof Base - 1 ? pDot - pSDPath : sizeof Base - 1;
		memcpy (Base, pSDPath, nLen);
		Base[nLen] = '\0';
		pOut->Format ("%s.bak", Base);
	}
}

// Lee un fichero de texto entero (como mucho EDIT_MAX_SIZE). Devuelve el error
// ("" si va bien); *ppData con new[] (lo libera quien llama)
static const char *ReadTextFile (const char *pSDPath, u8 **ppData, unsigned *pLength)
{
	*ppData = 0;
	*pLength = 0;
	FILINFO Info;
	if (f_stat (pSDPath, &Info) != FR_OK || (Info.fattrib & AM_DIR))
	{
		return T ("No existe: %s");
	}
	if (Info.fsize > EDIT_MAX_SIZE)
	{
		return T ("Demasiado grande para el editor: %s");
	}
	FIL File;
	if (f_open (&File, pSDPath, FA_READ | FA_OPEN_EXISTING) != FR_OK)
	{
		return T ("No se pudo leer %s");
	}
	unsigned nSize = (unsigned) Info.fsize;
	u8 *pData = new u8[nSize + 1];
	UINT nRead = 0;
	boolean bOK = pData != 0 && f_read (&File, pData, nSize, &nRead) == FR_OK && nRead == nSize;
	f_close (&File);
	if (!bOK)
	{
		delete [] pData;
		return T ("No se pudo leer %s");
	}
	if (WebTextIsBinary (pData, nSize))
	{
		delete [] pData;
		return T ("No parece un fichero de texto: %s");
	}
	*ppData = pData;
	*pLength = nSize;
	return "";
}

boolean CX16Web::SessionOK (const char *pParams, const char *pFormData)
{
	if (*WebPassword () == '\0')
	{
		return TRUE;
	}
	char Token[24];
	if (!GetParam (pParams, "k", Token, sizeof Token) && !GetParam (pFormData, "k", Token, sizeof Token))
	{
		Token[0] = '\0';
	}
	return ValidSession (Token);
}

boolean CX16Web::IsTextUpload (const char *pPath, const char *pName)
{
	return strcmp (pPath, "/edsave") == 0 && strcmp (pName, "x") == 0;
}

boolean CX16Web::EditBegin (const char *pParams, const char *pFormData)
{
	if (!SessionOK (pParams, pFormData))
	{
		return FALSE;			// (GetContent dará la página de entrada)
	}
	if (!ValidCSRF (pParams, pFormData))
	{
		m_UploadError = T ("Petición caducada: vuelve a cargar la página");
		return FALSE;
	}
	char Arg[HTTP_MAX_PATH + 1], Rel[HTTP_MAX_PATH + 1];
	if (!GetParam (pParams, "f", Arg, sizeof Arg) || !CleanPath (Arg, Rel, sizeof Rel) || Rel[0] == '\0')
	{
		return FALSE;
	}
	m_EditRel = Rel;
	if (CardTaken () != 0)
	{
		m_UploadError = CardTaken ();
		return FALSE;
	}
	if (EditModeFor (Rel) != 2)
	{
		m_UploadError.Format (T ("No se puede guardar %s desde la web"), Rel);
		return FALSE;
	}

	// cómo está escrito el de ahora (así se guarda igual)
	CString SDPath;
	SDPath.Format ("SD:/%s", Rel);
	u8 *pOld;
	unsigned nOld;
	const char *pError = ReadTextFile (SDPath, &pOld, &nOld);
	if (*pError != '\0')
	{
		m_UploadError.Format (pError, Rel);
		return FALSE;
	}
	WebTextDetect (pOld, nOld, &m_EditFormat);
	delete [] pOld;

	m_pEdit = new char[EDIT_MAX_SIZE + 1];
	if (m_pEdit == 0)
	{
		m_UploadError.Format (T ("No se pudo guardar %s"), Rel);
		return FALSE;
	}
	m_nEdit = 0;
	m_bEditing = TRUE;
	return TRUE;
}

void CX16Web::EditEnd (boolean bComplete)
{
	const char *pRel = m_EditRel;
	if (!bComplete || m_UploadError.GetLength () > 0)
	{
		if (m_UploadError.GetLength () == 0)
		{
			m_UploadError.Format (T ("No se pudo guardar %s"), pRel);
		}
		return;
	}

	// como estaba el original
	boolean bOneLine = IsOneLine (pRel);
	unsigned nMax = 2 * m_nEdit + 2;
	u8 *pOut = new u8[nMax];
	if (pOut == 0)
	{
		m_UploadError.Format (T ("No se pudo guardar %s"), pRel);
		return;
	}
	unsigned nOut = WebTextFromEditor (m_pEdit, m_nEdit, m_EditFormat, bOneLine, pOut, nMax);

	// a un fichero aparte y luego en su sitio (un corte no deja el fichero a
	// medias); lo del sistema deja el de antes en .bak
	CString SDPath, Temp, Backup;
	SDPath.Format ("SD:/%s", pRel);
	Temp.Format ("%s.~edit%u", (const char *) SDPath, GetWorker ());
	BackupPathOf (SDPath, &Backup);
	boolean bBackup = WebIsSystem (pRel);
	FIL File;
	UINT nWritten = 0;
	boolean bOK = f_open (&File, Temp, FA_WRITE | FA_CREATE_ALWAYS) == FR_OK;
	if (bOK)
	{
		bOK = (nOut == 0 || f_write (&File, pOut, nOut, &nWritten) == FR_OK) && nWritten == nOut;
		bOK = f_close (&File) == FR_OK && bOK;
	}
	if (bOK && bBackup)
	{
		f_unlink (Backup);
		bOK = f_rename (SDPath, Backup) == FR_OK;
	}
	else if (bOK)
	{
		bOK = f_unlink (SDPath) == FR_OK;
	}
	if (bOK)
	{
		if (f_rename (Temp, SDPath) != FR_OK)
		{
			if (bBackup)
			{
				f_rename (Backup, SDPath);	// el de antes, otra vez en su sitio
			}
			bOK = FALSE;
		}
	}
	if (!bOK)
	{
		f_unlink (Temp);
		m_UploadError.Format (T ("No se pudo guardar %s"), pRel);
	}
	else
	{
		m_bEditSaved = TRUE;
	}
	delete [] pOut;
}

CString CX16Web::EditResult (void)
{
	CString Message;
	if (m_UploadError.GetLength () > 0)
	{
		Message = m_UploadError;
	}
	else if (!m_bEditSaved)
	{
		Message = T ("No ha llegado el texto: vuelve a cargar la página");
	}
	else
	{
		Message.Format (T ("Guardado: %s"), (const char *) m_EditRel);
		if (WebIsSystem (m_EditRel))
		{
			Message.Append (". ");
			Message.Append (T ("Se aplica al reiniciar la Pi."));
		}
	}
	return Message;
}

// Escapa para HTML (también las comillas: AddToken no debe ver «href="/» en
// el texto) de una vez, sin copiar la página entera por cada carácter
static void AppendHTMLText (CString *pHtml, const char *pText, unsigned nLength)
{
	char *pOut = new char[6 * nLength + 1];
	if (pOut == 0)
	{
		return;
	}
	unsigned n = 0;
	for (unsigned i = 0; i < nLength; i++)
	{
		const char *pRep = 0;
		switch (pText[i])
		{
		case '<':	pRep = "&lt;";		break;
		case '>':	pRep = "&gt;";		break;
		case '&':	pRep = "&amp;";		break;
		case '"':	pRep = "&quot;";	break;
		default:	pOut[n++] = pText[i];	continue;
		}
		size_t nRep = strlen (pRep);
		memcpy (pOut + n, pRep, nRep);
		n += nRep;
	}
	pOut[n] = '\0';
	pHtml->Append (pOut);
	delete [] pOut;
}

// Lo del editor que no va en las demás páginas
static const char EditStyle[] = R"(<style>
.ed{display:block;background:none;padding:0;margin:0}
.opts{display:flex;flex-wrap:wrap;gap:4px 16px;margin:6px 0;font-size:.9em;color:#c8c8d8}
.opts label{cursor:pointer;white-space:nowrap}.opts input{vertical-align:middle}
.edw{position:relative;background:#0b0c28}
.edw textarea,.edw .bk{display:block;margin:0;box-sizing:border-box;width:100%;padding:8px;border:1px solid #3a3d8a;
font:14px/1.35 ui-monospace,Consolas,monospace;tab-size:8;white-space:pre;overflow-wrap:normal;word-break:normal}
.edw textarea{position:relative;height:60vh;background:transparent;color:#e8e8e8;caret-color:#eeeb46;overflow:auto;resize:vertical}
.edw .bk{position:absolute;left:0;top:0;overflow:hidden;color:transparent;border-color:transparent;pointer-events:none}
.edw.wr textarea,.edw.wr .bk{white-space:pre-wrap;overflow-wrap:anywhere}
.edw.one textarea{height:8em}
.edw .nl,.edw .eof{position:relative}
.edw .nl::after{content:"\21B5";position:absolute;color:#5c6fd0}
.edw .eof::after{content:"\25AA";position:absolute;color:#5c6fd0}
.edw.nom .nl::after,.edw.nom .eof::after{content:none}
.edw.ro{background:#14163f}.edw.ro textarea{border-style:dashed;color:#c8c8d8;caret-color:transparent}
.tag{display:inline-block;background:#3a3d8a;color:#eeeb46;font-size:.6em;padding:1px 7px;margin-left:8px;vertical-align:middle;border-radius:3px}
.warn{background:#5a3a10;color:#ffd27f;padding:6px;margin:8px 0}
.note{background:#1c1f55;color:#c8c8d8;padding:6px;margin:8px 0;font-size:.9em}
.bar{display:flex;flex-wrap:wrap;gap:8px;align-items:center;margin:8px 0}
.bar button,.bar a.btn{font:inherit;padding:6px 14px}
.bar a.btn{display:inline-block;background:#efefef;color:#000;text-decoration:none;border:1px solid #767676;border-radius:3px}
@media(max-width:719px){.edw textarea,.edw .bk{font-size:13px}.edw textarea{height:55vh}
.bar.sk{position:sticky;bottom:0;background:#10123a;padding:8px 0;margin:0;border-top:1px solid #3a3d8a}
.bar.sk button,.bar.sk a.btn{flex:1;text-align:center}.bar.sk .st{flex-basis:100%;text-align:center}}
</style>)";

// Los saltos de línea con un ↵ en una capa debajo del texto (no cambia dónde
// se parten las líneas), el ajuste de línea, Ctrl+S y el aviso de cambios sin
// guardar. Sin JavaScript, el editor funciona igual, sin eso
static const char EditScript[] = R"(<script>(function(){
var w=document.querySelector('.edw');if(!w)return;
var ta=w.querySelector('textarea'),bk=w.querySelector('.bk'),f=ta.form,
owr=document.getElementById('owr'),onl=document.getElementById('onl'),nlw=document.getElementById('nlw'),
one=w.classList.contains('one'),ro=ta.readOnly,orig=ta.value,K='x16ed';
function get(k,d){try{var v=localStorage.getItem(K+k);return v==null?d:v=='1'}catch(e){return d}}
function put(k,v){try{localStorage.setItem(K+k,v?'1':'0')}catch(e){}}
function esc(t){return t.replace(/&/g,'&amp;').replace(/</g,'&lt;')}
function sync(){bk.style.width=(ta.clientWidth+2)+'px';bk.style.height=(ta.clientHeight+2)+'px';
bk.scrollTop=ta.scrollTop;bk.scrollLeft=ta.scrollLeft}
function draw(){bk.innerHTML=esc(ta.value).replace(/\n/g,'<span class="nl"></span>\n')+'<span class="eof"></span>\n';
sync();if(nlw)nlw.style.display=ta.value.indexOf('\n')>=0?'':'none'}
owr.checked=get(one?'wr1':'wr0',one);onl.checked=get('nl',true);
w.classList.toggle('wr',owr.checked);w.classList.toggle('nom',!onl.checked);
owr.onchange=function(){w.classList.toggle('wr',owr.checked);put(one?'wr1':'wr0',owr.checked);draw()};
onl.onchange=function(){w.classList.toggle('nom',!onl.checked);put('nl',onl.checked)};
ta.addEventListener('input',draw);ta.addEventListener('scroll',sync);window.addEventListener('resize',draw);
if(window.ResizeObserver)new ResizeObserver(sync).observe(ta);
var saving=false;f.addEventListener('submit',function(){saving=true});
window.addEventListener('beforeunload',function(e){if(!saving&&!ro&&ta.value!=orig){e.preventDefault();e.returnValue=''}});
document.addEventListener('keydown',function(e){if((e.ctrlKey||e.metaKey)&&(e.key=='s'||e.key=='S')){
e.preventDefault();if(!ro){saving=true;f.submit()}}});
draw();})();</script>)";

THTTPStatus CX16Web::SendEditor (const char *pRel, const char *pMessage, u8 *pBuffer, unsigned *pLength)
{
	char Dir[HTTP_MAX_PATH + 1];
	ParentOf (pRel, Dir, sizeof Dir);

	unsigned nMode = EditModeFor (pRel);
	if (nMode == 0)
	{
		CString Message;
		Message.Format (T ("No se puede abrir %s en el editor"), pRel);
		return SendDirectory (Dir, Message, pBuffer, pLength);
	}
	CString SDPath;
	SDPath.Format ("SD:/%s", pRel);
	u8 *pData;
	unsigned nSize;
	const char *pError = ReadTextFile (SDPath, &pData, &nSize);
	if (*pError != '\0')
	{
		CString Message;
		Message.Format (pError, pRel);
		return SendDirectory (Dir, Message, pBuffer, pLength);
	}
	TWebTextFormat Format;
	WebTextDetect (pData, nSize, &Format);
	char *pText = new char[2 * nSize + 1];
	if (pText == 0)
	{
		delete [] pData;
		return HTTPInternalServerError;
	}
	unsigned nText = WebTextToEditor (pData, nSize, Format, pText, 2 * nSize + 1);
	delete [] pData;
	boolean bOneLine = IsOneLine (pRel);
	while (bOneLine && nText > 0 && pText[nText - 1] == '\n')
	{
		pText[--nText] = '\0';		// (el salto del final, como estaba, al guardar)
	}
	boolean bEdit = nMode == 2;
	boolean bSystem = WebIsSystem (pRel);

	CString Html, Line, Esc, Enc, DirEnc;
	HTMLEscape (pRel, &Esc);
	URLEncode (pRel, &Enc);
	URLEncode (Dir, &DirEnc);
	Html.Format ("<!DOCTYPE html><html lang=\"%s\"><head><meta charset=\"utf-8\">", WebLanguage ());
	Html.Append (PageStyle);
	Html.Append (EditStyle);
	Line.Format ("<div class=\"st\"><a href=\"/?d=%s\">&larr; %s</a></div>", (const char *) DirEnc, T ("Ficheros"));
	Html.Append (Line);
	Line.Format ("<h1>%s SD:/%s%s%s%s</h1>", bEdit ? T ("Editar:") : T ("Ver:"), (const char *) Esc,
		     bEdit ? "" : "<span class=\"tag\">", bEdit ? "" : T ("solo ver"), bEdit ? "" : "</span>");
	Html.Append (Line);
	Line.Format ("<div class=\"st\">%u KB &middot; %s &middot; %s</div>", (nSize + 1023) / 1024,
		     Format.bLatin1 ? "Latin-1" : "UTF-8",
		     Format.bCRLF ? T ("finales de línea CRLF (se mantienen)") : T ("finales de línea LF"));
	Html.Append (Line);

	if (pMessage != 0 && *pMessage != '\0')
	{
		HTMLEscape (pMessage, &Esc);
		Line.Format ("<div class=\"msg\">%s</div>", (const char *) Esc);
		Html.Append (Line);
	}
	if (bEdit && bSystem)
	{
		CString Backup;
		BackupPathOf (pRel, &Backup);
		HTMLEscape (Backup, &Esc);
		Line.Format ("<div class=\"warn\">%s ", T ("Es del sistema: si lo cambias mal, la Pi puede no arrancar."));
		Html.Append (Line);
		Line.Format (T ("Al guardar, el de antes queda en %s."), (const char *) Esc);
		Html.Append (Line);
		if (bOneLine)
		{
			Html.Append (" ");
			Html.Append (T ("cmdline.txt tiene que ser una sola línea."));
		}
		Html.Append ("</div>");
	}

	Line.Format ("<div class=\"opts\"><label><input type=\"checkbox\" id=\"owr\"%s> %s</label>"
		     "<label><input type=\"checkbox\" id=\"onl\" checked> %s</label></div>",
		     bOneLine ? " checked" : "", T ("Ajuste de línea"), T ("Ver saltos de línea (↵)"));
	Html.Append (Line);
	Line.Format ("<form class=\"ed\" method=\"post\" enctype=\"multipart/form-data\" action=\"/edsave?f=%s\">"
		     "<div class=\"edw%s%s%s\"><div class=\"bk\"></div>"
		     "<textarea name=\"x\" spellcheck=\"false\" autocapitalize=\"off\" autocomplete=\"off\"%s>\n",
		     (const char *) Enc, bOneLine ? " one" : "", bOneLine ? " wr" : "", bEdit ? "" : " ro",
		     bEdit ? "" : " readonly");
	Html.Append (Line);
	AppendHTMLText (&Html, pText, nText);
	delete [] pText;
	Html.Append ("</textarea></div>");
	if (bEdit)
	{
		if (bOneLine)
		{
			Line.Format ("<div class=\"warn\" id=\"nlw\" style=\"display:none\">%s</div>",
				     T ("Hay saltos de línea (↵): cmdline.txt tiene que ser una sola línea; al guardar pasan a espacios."));
			Html.Append (Line);
		}
		Line.Format ("<div class=\"bar sk\"><button type=\"submit\">%s</button>"
			     "<a class=\"btn\" href=\"/?d=%s\">%s</a><span class=\"st\">%s%s%s</span></div></form>",
			     T ("Guardar"), (const char *) DirEnc, T ("Cancelar"), T ("Ctrl+S guarda"),
			     bSystem ? " &middot; " : "", bSystem ? T ("Se aplica al reiniciar la Pi") : "");
		Html.Append (Line);
	}
	else
	{
		Line.Format ("</form><div class=\"bar sk\"><a class=\"btn\" href=\"/sd/%s\" download>%s</a>"
			     "<a class=\"btn\" href=\"/?d=%s\">%s</a></div>",
			     (const char *) Enc, T ("Descargar"), (const char *) DirEnc, T ("Volver"));
		Html.Append (Line);
		const char *pWhy =   WebMode () == 2 ? T ("Solo se puede ver: la web está en modo solo lectura.")
				   : Protected (pRel) ? T ("Solo se puede ver: es un fichero del sistema y están protegidos («Ficheros del sistema», en el menú, Red).")
				   : T ("Solo se puede ver: lo está usando el emulador.");
		Line.Format ("<div class=\"note\">%s", pWhy);
		Html.Append (Line);
		if (bOneLine && WebConfig ())
		{
			Line.Format (" <a href=\"/config\">%s</a>", T ("Sus opciones se cambian en Configuración."));
			Html.Append (Line);
		}
		Html.Append ("</div>");
	}
	Html.Append (EditScript);
	Html.Append ("</body></html>");
	AddToken (&Html);

	unsigned nLen = Html.GetLength ();
	if (nLen > *pLength)
	{
		CString Message;
		Message.Format (T ("Demasiado grande para el editor: %s"), pRel);
		return SendDirectory (Dir, Message, pBuffer, pLength);
	}
	memcpy (pBuffer, (const char *) Html, nLen);
	*pLength = nLen;
	return HTTPOK;
}

////////////////////////////////////////////////////////////////////////////////
// Arriba de las páginas: Ficheros · Configuración · Registro (las que estén
// encendidas), con la de ahora sin enlace

static void AppendNav (CString *pHtml, unsigned nCurrent)	// 0 ficheros, 1 configuración, 2 registro
{
	if (!WebConfig () && !WebLog () && nCurrent == 0)
	{
		return;
	}
	struct { const char *pURL; const char *pName; boolean bOn; } Items[3] =
	{
		{"/", T ("Ficheros"), TRUE},
		{"/config", T ("Configuración"), WebConfig ()},
		{"/log", T ("Registro"), WebLog ()}
	};
	pHtml->Append ("<div class=\"st\" style=\"margin:4px 0 8px\">");
	boolean bFirst = TRUE;
	for (unsigned i = 0; i < 3; i++)
	{
		if (!Items[i].bOn && i != nCurrent)
		{
			continue;
		}
		CString Item;
		if (i == nCurrent)
		{
			Item.Format ("%s<b style=\"color:#e8e8e8\">%s</b>", bFirst ? "" : " &middot; ", Items[i].pName);
		}
		else
		{
			Item.Format ("%s<a href=\"%s\">%s</a>", bFirst ? "" : " &middot; ", Items[i].pURL, Items[i].pName);
		}
		pHtml->Append (Item);
		bFirst = FALSE;
	}
	pHtml->Append ("</div>");
}

////////////////////////////////////////////////////////////////////////////////
// El registro (/log, weblog=): lo del anillo de logring.h. La página pide lo
// nuevo cada segundo a /logdata?from=<posición> (primera línea: la posición
// siguiente y si se ha perdido algo; luego el texto) y lo pinta con los
// colores que pone Circle (\x1b[93m aviso, 95 error, 91 pánico); «Descargar»
// es /logdata?all=1 sin los códigos de color.

static const char LogStyle[] = R"(<style>
.lbar{display:flex;flex-wrap:wrap;gap:6px 12px;align-items:center;background:#1c1f55;padding:8px;margin:8px 0}
.lbar button,.lbar a.btn{font:inherit;padding:4px 12px}
.lbar a.btn{background:#efefef;color:#000;text-decoration:none;border:1px solid #767676;border-radius:3px}
.lbar input[type=search]{flex:1;min-width:8em;max-width:18em;font:inherit;background:#0b0c28;color:#e8e8e8;border:1px solid #3a3d8a;padding:4px}
.lbar label{white-space:nowrap;color:#c8c8d8;font-size:.9em}
#log{background:#0b0c28;border:1px solid #3a3d8a;height:62vh;overflow:auto;margin:0;padding:8px;font:13px/1.35 ui-monospace,Consolas,monospace;white-space:pre}
#log.wr{white-space:pre-wrap;overflow-wrap:anywhere}
#log .lw{color:#ffd27f}#log .le{color:#ff8ad8}#log .lp{color:#ff6b6b;font-weight:bold}#log .tm{color:#6a6c80}
#log .lost{color:#8a8ca0;font-style:italic}
.ls{display:flex;justify-content:space-between;gap:8px;color:#8a8ca0;font-size:.85em;margin-top:4px}
.live{color:#36efde}.live::before{content:"\25CF "}.paused{color:#eeeb46}
@media(max-width:719px){.lbar button,.lbar a.btn{flex:1}#log{height:60vh;font-size:12px}}
</style>)";

static const char LogScript[] = R"(<script>(function(){
var log=document.getElementById('log'),st=document.getElementById('state'),cnt=document.getElementById('cnt'),
flt=document.getElementById('flt'),onlyw=document.getElementById('onlyw'),wr=document.getElementById('wr'),
pb=document.getElementById('pause'),D=st.dataset,url=document.getElementById('lu').href,
from=0,paused=false,busy=false,lines=0,rest='',timer=null;
function esc(t){return t.replace(/&/g,'&amp;').replace(/</g,'&lt;')}
function show(d){var f=flt.value.toLowerCase(),w=onlyw.checked;
d.style.display=(!f||d.textContent.toLowerCase().indexOf(f)>=0)&&(!w||d.className)?'':'none'}
function add(text){var bottom=log.scrollTop+log.clientHeight>=log.scrollHeight-8,frag=document.createDocumentFragment();
text=rest+text;var a=text.split('\n');rest=a.pop();
a.forEach(function(l){l=l.replace(/\r$/,'');var c='';var m=l.match(/\x1b\[(\d+)m/);
if(m)c=m[1]=='93'?'lw':m[1]=='95'?'le':m[1]=='91'?'lp':'';l=l.replace(/\x1b\[\d+m/g,'');
if(!l)return;var d=document.createElement('div');if(c)d.className=c;
var t=l.match(/^((?:[A-Z][a-z]{2} [ \d]\d )?\d\d:\d\d:\d\d\.\d\d )(.*)$/);
d.innerHTML=t?'<span class="tm">'+t[1]+'</span>'+esc(t[2]):esc(l);show(d);frag.appendChild(d);lines++});
log.appendChild(frag);cnt.textContent=lines+' '+D.l;if(bottom)log.scrollTop=log.scrollHeight}
function note(t){var d=document.createElement('div');d.className='lost';d.textContent=t;log.appendChild(d)}
function poll(){if(paused||busy)return;busy=true;var x=new XMLHttpRequest();
x.open('GET',url+(url.indexOf('?')<0?'?':'&')+'from='+from);
x.onload=function(){busy=false;if(x.status!=200){st.className='paused';st.textContent=D.e;return}
var r=x.responseText,i=r.indexOf('\n'),h=r.slice(0,i).split(' ');
if(h[1]=='1')note(D.o);from=+h[0];if(r.length>i+1)add(r.slice(i+1));
if(st.className!='live'){st.className='live';st.textContent=D.v}};
x.onerror=function(){busy=false;st.className='paused';st.textContent=D.e};x.send()}
function refilter(){log.querySelectorAll('div:not(.lost)').forEach(show)}
flt.oninput=refilter;onlyw.onchange=refilter;
try{wr.checked=localStorage.getItem('x16logwr')=='1'}catch(e){}log.classList.toggle('wr',wr.checked);
wr.onchange=function(){log.classList.toggle('wr',wr.checked);try{localStorage.setItem('x16logwr',wr.checked?'1':'0')}catch(e){}};
pb.onclick=function(){paused=!paused;pb.textContent=paused?D.s:D.p;st.className=paused?'paused':'live';
st.textContent=paused?D.q:D.v;if(!paused)poll()};
document.getElementById('clr').onclick=function(){log.innerHTML='';lines=0;cnt.textContent='0 '+D.l};
poll();timer=setInterval(poll,1000);})();</script>)";

// La prueba de velocidad (/speeddown y /speedup): el tiempo, desde el
// navegador; los bytes de bajada se cuentan según llegan (sin guardarlos)
static const char SpeedScript[] = R"(<script>(function(){
var o=document.getElementById('spd'),dn=document.getElementById('spdd'),up=document.getElementById('spdu'),N=16;
function done(b,t){var s=(performance.now()-t)/1000;o.textContent=Math.round(b/1024/s)+' KB/s ('+(b>>20)+' MB, '+s.toFixed(1)+' s)';dn.disabled=up.disabled=false}
function fail(){o.textContent=o.dataset.e;dn.disabled=up.disabled=false}
dn.onclick=function(){dn.disabled=up.disabled=true;o.textContent=o.dataset.w;var t=performance.now(),b=0;
fetch(document.getElementById('sdn').href+'&mb='+N).then(function(r){if(!r.ok||!r.body)throw 0;var rd=r.body.getReader();
function pump(){return rd.read().then(function(x){if(x.done){done(b,t);return}b+=x.value.length;return pump()})}return pump()}).catch(fail)};
up.onclick=function(){dn.disabled=up.disabled=true;o.textContent=o.dataset.w;var a=new Uint8Array(1<<20),p=[];
for(var i=0;i<a.length;i++)a[i]=i*7&255;for(var i=0;i<N;i++)p.push(a);var f=new FormData();
f.append('f',new Blob(p),'speedtest.bin');var t=performance.now();
fetch(document.getElementById('sup').href,{method:'POST',body:f}).then(function(r){if(!r.ok)throw 0;done(N<<20,t)}).catch(fail)};
})();</script>)";

THTTPStatus CX16Web::SendLog (u8 *pBuffer, unsigned *pLength)
{
	CString Html, Line, Texts[8];
	const char *pTexts[8] =
	{
		T ("líneas"), T ("En directo · se actualiza cada segundo"),
		T ("En pausa (la Pi sigue apuntando; al seguir llega lo que falte)"),
		T ("Sin respuesta de la Pi: se vuelve a intentar"), T ("Pausa"), T ("Seguir"),
		T ("(lo anterior ya no estaba: se guardan los últimos 256 KB)"), ""
	};
	for (unsigned i = 0; i < 7; i++)
	{
		HTMLEscape (pTexts[i], &Texts[i]);
	}
	Html.Format ("<!DOCTYPE html><html lang=\"%s\"><head><meta charset=\"utf-8\">", WebLanguage ());
	Html.Append (PageStyle);
	Html.Append (LogStyle);
	Line.Format ("<h1>X16MetalCircle %s</h1>", WebVersion ());
	Html.Append (Line);
	AppendNav (&Html, 2);
	Line.Format ("<div class=\"lbar\"><button id=\"pause\">%s</button>"
		     "<a class=\"btn\" href=\"/logdata?all=1\" download=\"registro.txt\">%s</a>"
		     "<button id=\"clr\">%s</button><input type=\"search\" id=\"flt\" placeholder=\"%s\">"
		     "<label><input type=\"checkbox\" id=\"onlyw\"> %s</label>"
		     "<label><input type=\"checkbox\" id=\"wr\"> %s</label></div>",
		     (const char *) Texts[4], T ("Descargar"), T ("Limpiar"), T ("Filtrar (p. ej. net, usb)"),
		     T ("Solo avisos y errores"), T ("Ajuste de línea"));
	Html.Append (Line);
	Line.Format ("<pre id=\"log\"><div class=\"lost\">%s</div></pre>",
		     T ("(desde el arranque; se guardan los últimos 256 KB)"));
	Html.Append (Line);
	Line.Format ("<div class=\"ls\"><span id=\"state\" class=\"live\" data-l=\"%s\" data-v=\"%s\" data-q=\"%s\" "
		     "data-e=\"%s\" data-p=\"%s\" data-s=\"%s\" data-o=\"%s\">%s</span><span id=\"cnt\"></span></div>"
		     "<a id=\"lu\" href=\"/logdata\" hidden></a>",
		     (const char *) Texts[0], (const char *) Texts[1], (const char *) Texts[2], (const char *) Texts[3],
		     (const char *) Texts[4], (const char *) Texts[5], (const char *) Texts[6], (const char *) Texts[1]);
	Html.Append (Line);
	// la prueba de velocidad de la red: 16 MB de bajada y de subida, sin la
	// tarjeta (lo que sale aquí es lo del navegador; la línea «net: ...
	// speedtest» del registro, lo que ha visto la Pi)
	Line.Format ("<div class=\"lbar\">%s <button id=\"spdd\">%s</button><button id=\"spdu\">%s</button>"
		     " <span id=\"spd\" data-w=\"%s\" data-e=\"%s\"></span></div>"
		     "<a id=\"sdn\" href=\"/speeddown\" hidden></a><a id=\"sup\" href=\"/speedup\" hidden></a>",
		     T ("Velocidad de la red (sin la tarjeta):"), T ("Bajar 16 MB"), T ("Subir 16 MB"),
		     T ("midiendo..."), T ("no ha ido bien"));
	Html.Append (Line);
	Html.Append (LogScript);
	Html.Append (SpeedScript);
	Html.Append ("</body></html>");
	AddToken (&Html);

	unsigned nLen = Html.GetLength ();
	if (nLen > *pLength)
	{
		return HTTPInternalServerError;
	}
	memcpy (pBuffer, (const char *) Html, nLen);
	*pLength = nLen;
	return HTTPOK;
}

// /logdata?from=N: "<siguiente> <perdido>\n" y lo nuevo; ?all=1: todo, sin colores
THTTPStatus CX16Web::SendLogData (const char *pParams, u8 *pBuffer, unsigned *pLength,
				       const char **ppContentType)
{
	*ppContentType = "text/plain; charset=utf-8";
	CLogRing *pRing = LogRing ();
	char Arg[24];
	boolean bAll = GetParam (pParams, "all", Arg, sizeof Arg);
	uint64_t nFrom = 0;
	if (!bAll && GetParam (pParams, "from", Arg, sizeof Arg))
	{
		for (const char *p = Arg; *p >= '0' && *p <= '9'; p++)
		{
			nFrom = nFrom * 10 + (*p - '0');
		}
	}
	if (bAll)
	{
		nFrom = pRing->GetStart ();
	}

	unsigned nHead = bAll ? 0 : 32;
	if (*pLength <= nHead + 1)
	{
		return HTTPInternalServerError;
	}
	uint64_t nNext;
	bool bLost;
	unsigned nMax = *pLength - nHead < LOGRING_SIZE ? *pLength - nHead : LOGRING_SIZE;
	unsigned n = pRing->Read (nFrom, (char *) pBuffer + nHead, nMax, &nNext, &bLost);
	if (bAll)
	{
		// sin los códigos de color
		unsigned nOut = 0;
		for (unsigned i = 0; i < n; i++)
		{
			if (pBuffer[i] == 0x1B && i + 1 < n && pBuffer[i + 1] == '[')
			{
				i += 2;
				while (i < n && pBuffer[i] != 'm')
				{
					i++;
				}
				continue;
			}
			pBuffer[nOut++] = pBuffer[i];
		}
		*pLength = nOut;
		return HTTPOK;
	}
	// "<siguiente> <perdido>\n" (a mano: 64 bits)
	char Digits[24], Head[33];
	unsigned nDigits = 0;
	do
	{
		Digits[nDigits++] = (char) ('0' + nNext % 10);
		nNext /= 10;
	}
	while (nNext > 0);
	unsigned nHeadLen = 0;
	while (nDigits > 0)
	{
		Head[nHeadLen++] = Digits[--nDigits];
	}
	Head[nHeadLen++] = ' ';
	Head[nHeadLen++] = bLost ? '1' : '0';
	Head[nHeadLen++] = '\n';
	memmove (pBuffer + nHeadLen, pBuffer + nHead, n);	// (la cabecera, justo delante)
	memcpy (pBuffer, Head, nHeadLen);
	*pLength = nHeadLen + n;
	return HTTPOK;
}

////////////////////////////////////////////////////////////////////////////////
// La configuración desde la web (/config?p=<página>): las filas salen de la
// tabla de settings.cpp (una opción nueva sale aquí sola), cada una con sus
// valores; al guardar, los cambios los hace el bucle del emulador (ver
// webserver.h), y aquí se espera su respuesta.
////////////////////////////////////////////////////////////////////////////////
// La configuración desde la web (/config?p=<página>): las páginas y las
// opciones son las del menú (menu.h); los cambios, lo de la Pi y lo que se
// abre en el X16 los hace el bucle principal, no la página, y aquí se espera
// su respuesta (WebTakeRequest y WebRequestDone, en kernel.cpp).

static CString s_Request, s_Result;
static volatile unsigned s_nAsked = 0;		// petición en curso (número)
static volatile unsigned s_nTaken = 0;		// la que tiene el bucle
static volatile unsigned s_nDone = 0;		// la que ha terminado
#define REQUEST_WAIT_MS		10000

boolean WebTakeRequest (CString *pRequest)
{
	if (s_nAsked == s_nTaken)
	{
		return FALSE;
	}
	s_nTaken = s_nAsked;
	*pRequest = s_Request;
	return TRUE;
}

void WebRequestDone (const char *pResult)
{
	s_Result = pResult;
	s_nDone = s_nTaken;
}

// Lo pide al bucle principal (y espera): FALSE si no contesta
static boolean ConfigRequest (const char *pRequest, CString *pResult)
{
	if (s_nDone != s_nAsked)
	{
		*pResult = T ("La Pi está con otro cambio: inténtalo otra vez.");
		return FALSE;
	}
	s_Request = pRequest;
	unsigned nAsk = s_nAsked + 1;
	s_nAsked = nAsk;
	for (unsigned t = 0; t < REQUEST_WAIT_MS / 10 && s_nDone != nAsk; t++)
	{
		CScheduler::Get ()->MsSleep (10);
	}
	if (s_nDone != nAsk)
	{
		s_nTaken = s_nDone = nAsk;		// (se deja: no ha llegado a cogerla)
		*pResult = T ("La Pi no contesta: inténtalo otra vez.");
		return FALSE;
	}
	*pResult = s_Result;
	return TRUE;
}

// ¿Viene el campo en el formulario, aunque esté vacío? (GetParam no lo
// distingue de que no esté: una IP vacía es «automática»)
static boolean HasField (const char *pForm, const char *pName)
{
	size_t nLen = strlen (pName);
	for (const char *p = pForm; p != 0 && *p != '\0'; )
	{
		if (strncmp (p, pName, nLen) == 0 && p[nLen] == '=')
		{
			return TRUE;
		}
		p = strchr (p, '&');
		p = p != 0 ? p + 1 : 0;
	}
	return FALSE;
}

#define CONFIG_FIRST	CX16Menu::PgDisks		// (la de inicio no tiene opciones)
#define CONFIG_MAX	24				// opciones de una página

CString CX16Web::SaveConfig (unsigned nPage, const char *pFormData)
{
	CX16Menu::TOption *pOptions = new CX16Menu::TOption[CONFIG_MAX];
	int nOptions = s_pMenu->PageOptions (nPage, pOptions, CONFIG_MAX);
	CString Changes, Result;
	for (int i = 0; i < nOptions; i++)
	{
		CString Field;
		Field.Format ("o_%d", pOptions[i].id);
		char Value[8];
		if (!HasField (pFormData, Field))
		{
			continue;
		}
		GetParam (pFormData, Field, Value, sizeof Value);
		int nValue = atoi (Value);
		if (Value[0] < '0' || Value[0] > '9' || nValue >= pOptions[i].count || nValue == pOptions[i].current)
		{
			continue;
		}
		CString Change;
		Change.Format ("%s%d=%d", Changes.GetLength () > 0 ? "&" : "", pOptions[i].id, nValue);
		Changes.Append (Change);
	}
	delete [] pOptions;
	if (Changes.GetLength () == 0)
	{
		return CString (T ("Sin cambios."));
	}
	if (ConfigRequest (Changes, &Result))
	{
		Result = T ("Guardado.");
	}
	return Result;
}


// Lo de la configuración que no va en las demás páginas (la de la maqueta)
static const char ConfigStyle[] = R"(<style>
.nav{margin:4px 0 8px}.nav b{color:#e8e8e8}
.secs{position:relative;margin:8px 0}
.secs label.hb{display:flex;align-items:center;gap:10px;padding:8px 10px;background:#3a3d8a;color:#eeeb46;cursor:pointer;user-select:none}
.secs label.hb .ic{font-size:1.3em;line-height:1;color:#e8e8e8}.secs label.hb .fl{margin-left:auto;color:#8a8ca0;font-size:.85em}
.tabs{display:none;flex-direction:column;margin:0;position:absolute;left:0;right:0;top:100%;z-index:6;background:#1c1f55;border:1px solid #3a3d8a}
.tabs a{padding:11px 14px;text-decoration:none;border-bottom:1px solid #2a2c5a}
.tabs a.on{background:#3a3d8a;color:#eeeb46}
.secs .t:checked~.tabs{display:flex}
@media(min-width:720px){.secs label.hb{display:none}.tabs{display:flex;flex-direction:row;flex-wrap:wrap;gap:4px;position:static;border:0;background:none}
.tabs a{padding:5px 9px;background:#1c1f55;border:0}.tabs a.on{background:#3a3d8a}}
form.c{display:block;background:none;padding:0;margin:0}
table.c td.l{width:45%}table.c select,table.c input{width:100%;max-width:22em;box-sizing:border-box;font:inherit;
background:#0b0c28;color:#e8e8e8;border:1px solid #3a3d8a;padding:4px}
table.c select:disabled,table.c input:disabled{opacity:.6}
tr.g td.l{color:#6a6c80}tr.g select,tr.g input{color:#8a8ca0}.r{color:#eeeb46}.lk{color:#8a8ca0;font-size:.85em}
h2{color:#eeeb46;font-size:1.05em;margin:16px 0 4px}
.bar{display:flex;flex-wrap:wrap;gap:8px;align-items:center;margin:10px 0}.bar button{font:inherit;padding:6px 14px}
.note{background:#1c1f55;color:#c8c8d8;padding:6px;margin:8px 0;font-size:.9em}
form.pend{background:#5a3a10;color:#ffd27f;padding:8px;margin:8px 0;display:flex;flex-wrap:wrap;gap:8px;align-items:center}
form.pend span{flex:1;min-width:14em}form.pend button{font:inherit;padding:4px 12px}
.now{background:#1c1f55;border-left:4px solid #36efde;padding:8px;margin:8px 0}.now b{color:#36efde}
</style>)";

// «La Pi» (en la página de Actualización): reiniciar, apagar, imagen segura y
// configuración de fábrica, en tarjetas; cada una pregunta antes en una
// ventana de la página, y lo hace el bucle del emulador (WebPiPoll)
static const char PiStyle[] = R"(<style>
.pi{margin:18px 0 8px}.pi h2{font-size:1em;color:#eeeb46;margin:0 0 4px}.pi .sub{color:#8a8ca0;font-size:.9em;margin:0 0 10px}
.pig{display:grid;grid-template-columns:repeat(2,1fr);gap:10px;max-width:820px}@media(max-width:640px){.pig{grid-template-columns:1fr}}
.pc{display:flex;flex-direction:column;gap:8px;background:#181b4c;border:1px solid #2a2e6e;border-radius:8px;padding:12px 14px}
.pc .t{display:flex;align-items:center;gap:10px;font-weight:600}
.pc .i{width:30px;height:30px;border-radius:50%;display:flex;align-items:center;justify-content:center;background:#23276a;color:#7fd6ff;font-size:16px;flex:none}
.pc p{margin:0;color:#a9abbd;font-size:.88em;line-height:1.35;flex:1}
.pc button,.dlg button{font:inherit;font-size:.92em;padding:6px 14px;border-radius:6px;cursor:pointer;border:1px solid #3a3f8a;background:#23276a;color:#e8e8e8}
.pc button{align-self:flex-start}.pc button:hover,.dlg button:hover{border-color:#7fd6ff}
.pc.main .i{background:#36efde;color:#10123a}.pc.main button,.dlg button.y{background:#36efde;border-color:#36efde;color:#10123a;font-weight:600}
.pc.danger{border-color:#5a2a3a}.pc.danger .i{background:#3a1c2c;color:#ff5a50}
.pc.danger button{background:transparent;border-color:#ff5a50;color:#ff5a50}.pc.danger button:hover{background:#ff5a50;color:#10123a}
.dlg button.y.d{background:#ff5a50;border-color:#ff5a50}
.ov{position:fixed;inset:0;background:rgba(5,6,25,.72);display:flex;align-items:center;justify-content:center;padding:16px}.ov[hidden]{display:none}
.dlg{background:#181b4c;border:1px solid #2a2e6e;border-radius:10px;max-width:420px;width:100%;padding:18px 20px;box-shadow:0 10px 40px rgba(0,0,0,.5)}
.dlg h3{margin:0 0 8px;color:#eeeb46;font-size:1.05em}.dlg p{margin:0 0 16px;color:#a9abbd;font-size:.92em;line-height:1.4}
.dlg .b{display:flex;gap:8px;justify-content:flex-end;flex-wrap:wrap}
.dlg label{display:flex;gap:8px;align-items:center;font-size:.9em;margin:-6px 0 14px}.dlg label[hidden]{display:none}
.off{display:flex;justify-content:center;padding:40px 0}.off .dlg{text-align:center}
.off .ic{width:56px;height:56px;border-radius:50%;background:#36efde;color:#10123a;font-size:28px;display:flex;align-items:center;justify-content:center;margin:0 auto 12px}
</style>)";
static void AppendPiSection (CString *pHtml)
{
	struct { const char *pDo; const char *pClass; const char *pIcon; const char *pTitle; const char *pText;
		 const char *pButton; const char *pAsk; const char *pAskText; } Cards[] =
	{
		{"reboot", "", "&#8635;", T ("Reiniciar"), T ("Vuelve a arrancar la Pi."), T ("Reiniciar"),
		 T ("¿Reiniciar la Pi?"), T ("La Pi vuelve a arrancar; esta página volverá a contestar en unos segundos.")},
		{"poweroff", " main", "&#9211;", T ("Apagar"), T ("Guarda lo pendiente y cierra la tarjeta. Después ya puedes desenchufarla."),
		 T ("Apagar la Pi"), T ("¿Apagar la Pi?"),
		 T ("Se guarda lo pendiente y se cierra la tarjeta. Para encenderla otra vez, desenchúfala y vuelve a enchufarla.")},
	};
	CString Line, A, B, C, D;
	pHtml->Append (PiStyle);
	Line.Format ("<section class=\"pi\"><h2>%s</h2><div class=\"sub\">%s</div><div class=\"pig\">",
		     T ("La Pi"), T ("Reiniciar o apagar sin tener que estar delante de la Pi."));
	pHtml->Append (Line);
	for (unsigned i = 0; i < sizeof Cards / sizeof Cards[0]; i++)
	{
		HTMLEscape (Cards[i].pTitle, &A);
		HTMLEscape (Cards[i].pText, &B);
		HTMLEscape (Cards[i].pAsk, &C);
		HTMLEscape (Cards[i].pAskText, &D);
		Line.Format ("<div class=\"pc%s\"><div class=\"t\"><span class=\"i\">%s</span>%s</div><p>%s</p>"
			     "<button type=\"button\" data-do=\"%s\" data-q=\"%s\" data-t=\"%s\">",
			     Cards[i].pClass, Cards[i].pIcon, (const char *) A, (const char *) B, Cards[i].pDo,
			     (const char *) C, (const char *) D);
		pHtml->Append (Line);
		HTMLEscape (Cards[i].pButton, &A);
		pHtml->Append (A);
		pHtml->Append ("</button></div>");
	}
	HTMLEscape (T ("Cancelar"), &B);
	Line.Format ("</div></section><div class=\"ov\" id=\"piov\" hidden><form class=\"dlg\" method=\"post\" action=\"/pi\">"
		     "<h3 id=\"piq\"></h3><p id=\"pit\"></p>"
		     "<input type=\"hidden\" name=\"do\" id=\"pido\"><div class=\"b\"><button type=\"button\" id=\"pino\">%s</button>"
		     "<button type=\"submit\" class=\"y\" id=\"piyes\"></button></div></form></div>",
		     (const char *) B);
	pHtml->Append (Line);
	pHtml->Append ("<script>(function(){var o=document.getElementById('piov');function $(i){return document.getElementById(i)}"
		       "document.querySelectorAll('.pc button').forEach(function(b){b.onclick=function(){"
		       "$('piq').textContent=b.dataset.q;$('pit').textContent=b.dataset.t;$('pido').value=b.dataset.do;"
		       "$('piyes').textContent=b.textContent;o.hidden=false}});"
		       "$('pino').onclick=function(){o.hidden=true};o.onclick=function(e){if(e.target==o)o.hidden=true};"
		       "document.addEventListener('keydown',function(e){if(e.key=='Escape')o.hidden=true})})();</script>");
}

// POST /pi (do=reboot|poweroff): lo pide al bucle principal, que espera un
// poco para que la respuesta llegue antes de que la Pi se reinicie o se pare
THTTPStatus CX16Web::SendPi (const char *pFormData, u8 *pBuffer, unsigned *pLength)
{
	char Do[16];
	GetParam (pFormData, "do", Do, sizeof Do);
	boolean bOff = strcmp (Do, "poweroff") == 0;
	CString Request, Result;
	Request.Format ("!%s", Do);
	if ((!bOff && strcmp (Do, "reboot") != 0) || !ConfigRequest (Request, &Result))
	{
		return SendConfig (CX16Menu::PgSystem, Result, pBuffer, pLength);
	}

	CString Html, Line, A, B, C;
	Html.Format ("<!DOCTYPE html><html lang=\"%s\"><head><meta charset=\"utf-8\">", WebLanguage ());
	if (!bOff)
	{
		Html.Append ("<meta http-equiv=\"refresh\" content=\"25;url=/\">");	// (con contraseña, se vuelve a entrar)
	}
	Html.Append (PageStyle);
	Html.Append (PiStyle);
	Line.Format ("<h1>X16MetalCircle %s</h1>", WebVersion ());
	Html.Append (Line);
	HTMLEscape (bOff ? T ("La Pi está parada") : T ("La Pi se está reiniciando"), &A);
	HTMLEscape (bOff ? T ("Todo está guardado y la tarjeta, cerrada: ya puedes desenchufarla. Para encenderla otra vez, desenchúfala y vuelve a enchufarla.")
			 : T ("Esta página se vuelve a cargar sola cuando la Pi haya arrancado."), &B);
	HTMLEscape (bOff ? T ("Esta página ya no contesta.") : T ("Si no vuelve, recárgala tú en unos segundos."), &C);
	Line.Format ("<div class=\"off\"><div class=\"dlg\"><div class=\"ic\">%s</div><h3>%s</h3><p>%s</p>"
		     "<p style=\"margin:0;font-size:.82em;color:#8a8ca0\">%s</p></div></div></body></html>",
		     bOff ? "&#9211;" : "&#8635;", (const char *) A, (const char *) B, (const char *) C);
	Html.Append (Line);
	return SendPage (&Html, pBuffer, pLength);
}

THTTPStatus CX16Web::SendPage (CString *pHtml, u8 *pBuffer, unsigned *pLength)
{
	AddToken (pHtml);
	unsigned nLen = pHtml->GetLength ();
	if (nLen > *pLength)
	{
		return HTTPInternalServerError;
	}
	memcpy (pBuffer, (const char *) *pHtml, nLen);
	*pLength = nLen;
	return HTTPOK;
}

THTTPStatus CX16Web::SendConfig (unsigned nPage, const char *pMessage, u8 *pBuffer, unsigned *pLength)
{
	if (nPage < CONFIG_FIRST || nPage >= CX16Menu::PgCount)
	{
		nPage = CONFIG_FIRST;
	}
	boolean bReadOnly = WebMode () == 2;

	CString Html, Line, Esc;
	Html.Format ("<!DOCTYPE html><html lang=\"%s\"><head><meta charset=\"utf-8\">", WebLanguage ());
	Html.Append (PageStyle);
	Html.Append (ConfigStyle);
	Line.Format ("<h1>X16MetalCircle %s</h1>", WebVersion ());
	Html.Append (Line);
	AppendNav (&Html, 1);

	// las páginas: pestañas, o el menú ☰ en el móvil
	Line.Format ("<div class=\"secs\"><input type=\"checkbox\" id=\"hb\" class=\"t\">"
		     "<label for=\"hb\" class=\"hb\"><span class=\"ic\">&#9776;</span><span>%s</span>"
		     "<span class=\"fl\">&#9660;</span></label><div class=\"tabs\">", CX16Menu::PageTitle (nPage));
	Html.Append (Line);
	for (unsigned i = CONFIG_FIRST; i < CX16Menu::PgCount; i++)
	{
		Line.Format ("<a href=\"/config?p=%u\"%s>%s</a>", i, i == nPage ? " class=\"on\"" : "", CX16Menu::PageTitle (i));
		Html.Append (Line);
	}
	Html.Append ("</div></div>");

	if (pMessage != 0 && *pMessage != '\0')
	{
		HTMLEscape (pMessage, &Esc);
		Line.Format ("<div class=\"msg\">%s</div>", (const char *) Esc);
		Html.Append (Line);
	}
	// lo que falta para que valga lo cambiado (aquí o en el menú)
	if (s_pMenu->NeedsReset ())
	{
		Line.Format ("<div class=\"note\">%s <a href=\"/x16?do=reset\">%s</a></div>",
			     T ("Hay cambios que valen al reiniciar el X16:"), T ("reiniciar el X16"));
		Html.Append (Line);
	}
	if (s_pMenu->NeedsReboot ())
	{
		Line.Format ("<div class=\"note\">%s <a href=\"/config?p=%u\">%s</a></div>",
			     T ("Hay cambios que valen al reiniciar la Pi:"), (unsigned) CX16Menu::PgSystem,
			     CX16Menu::PageTitle (CX16Menu::PgSystem));
		Html.Append (Line);
	}

	Line.Format ("<form class=\"c\" method=\"post\" action=\"/config?p=%u\"><table class=\"c\">", nPage);
	Html.Append (Line);
	CX16Menu::TOption *pOptions = new CX16Menu::TOption[CONFIG_MAX];
	int nOptions = s_pMenu->PageOptions (nPage, pOptions, CONFIG_MAX);
	boolean bRestart = FALSE;
	for (int i = 0; i < nOptions; i++)
	{
		const CX16Menu::TOption &Option = pOptions[i];
		bRestart |= Option.reboot;
		HTMLEscape (Option.label, &Esc);
		Line.Format ("<tr%s><td class=\"l\">%s%s</td><td><select name=\"o_%d\"%s>", Option.off ? " class=\"g\"" : "",
			     (const char *) Esc, Option.reboot ? " <span class=\"r\">*</span>" : "", Option.id,
			     bReadOnly ? " disabled" : "");
		Html.Append (Line);
		if (Option.current < 0)
		{
			Html.Append ("<option value=\"\" selected>&ndash;</option>");	// (puesto a mano en x16.cfg)
		}
		for (int n = 0; n < Option.count; n++)
		{
			char Name[80];
			if (!s_pMenu->OptionName (Option.id, n, Name, sizeof Name))
			{
				continue;
			}
			HTMLEscape (Name, &Esc);
			Line.Format ("<option value=\"%d\"%s>%s</option>", n, n == Option.current ? " selected" : "",
				     (const char *) Esc);
			Html.Append (Line);
		}
		Html.Append ("</select></td></tr>");
	}
	delete [] pOptions;
	Html.Append ("</table>");
	if (!bReadOnly)
	{
		Line.Format ("<div class=\"bar\"><button type=\"submit\" name=\"do\" value=\"save\">%s</button>"
			     "<button type=\"reset\">%s</button><span class=\"st\">%s%s</span></div>",
			     T ("Guardar"), T ("Deshacer"), bRestart ? "<span class=\"r\">*</span> " : "",
			     bRestart ? T ("se aplica al reiniciar la Pi") : "");
		Html.Append (Line);
	}
	Html.Append ("</form>");
	if (bReadOnly)
	{
		Line.Format ("<div class=\"note\">%s</div>", T ("Solo se puede ver: la web está en modo solo lectura."));
		Html.Append (Line);
	}
	else if (nPage == CX16Menu::PgNet)
	{
		Line.Format ("<div class=\"note\">%s</div>",
			     T ("Lo de la propia web (si está encendida, su contraseña y lo que deja hacer) solo se cambia en la Pi: así nadie puede abrirla desde la red."));
		Html.Append (Line);
	}
	else if (nPage == CX16Menu::PgSystem)
	{
		AppendPiSection (&Html);
	}
	// el menú ☰ se cierra al tocar fuera
	Html.Append ("<script>document.addEventListener('click',function(e){if(!e.target.closest('.secs'))"
		     "document.getElementById('hb').checked=false});</script></body></html>");
	return SendPage (&Html, pBuffer, pLength);
}



// La subida con aviso: la página manda el formulario de subir (o lo que se
// arrastra a la zona de debajo, o un «sustituir») ella misma, a la misma
// dirección y con los mismos campos, para ir enseñando cuánto lleva. Sin
// JavaScript, el formulario va como siempre. Los textos, en data-* del aviso
static const char UploadStyle[] = R"(<style>
.up{position:sticky;top:0;z-index:8;background:#1c1f55;border:2px solid #36efde;padding:10px;margin:10px 0}
.up .h{display:flex;align-items:center;gap:8px}.up .h b{color:#eeeb46;flex:1;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.up button{font:inherit;padding:4px 12px}
.up .f{margin:6px 0;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.up .bar{height:14px;background:#0b0c28;border:1px solid #3a3d8a}.up .bar i{display:block;height:100%;width:0;background:#36efde}
.up .n{color:#c8c8d8;font-size:.9em;margin-top:6px}
.up.err{border-color:#ff8a5c}.up.err .bar i{background:#ff8a5c}.up .e{color:#ffd27f;margin-top:6px;font-size:.9em}
.drop{border:2px dashed #3a3d8a;padding:10px;text-align:center;color:#8a8ca0;margin:6px 0}
.drop.on{border-color:#36efde;color:#e8e8e8}
@media(max-width:719px){.up{position:fixed;top:auto;bottom:0;left:0;right:0;margin:0;border-width:2px 0 0}}
@media(hover:none){.drop{display:none}}
</style>)";

static const char UploadScript[] = R"(<script>(function(){
var up=document.getElementById('up'),fm=document.getElementById('upf'),dz=document.getElementById('drop');
if(!up||!fm||!window.FormData||!window.XMLHttpRequest)return;
var D=up.dataset,busy=false,title=document.title;
function q(s){return up.querySelector(s)}
function fmt(s,a){return s.replace(/%(\d)/g,function(m,i){return a[i-1]})}
function mb(n){return n<1048576?Math.round(n/1024)+' KB':(n/1048576).toFixed(1).replace('.',',')+' MB'}
window.addEventListener('beforeunload',function(e){if(busy){e.preventDefault();e.returnValue=''}});
function send(form,files){
var list=files||form.f.files,n=list.length;if(!n||busy)return;
var fd=new FormData(form);if(files){fd.delete('f');for(var i=0;i<n;i++)fd.append('f',files[i],files[i].name)}
var sizes=[],tot=0;for(var i=0;i<n;i++){sizes.push(list[i].size);tot+=list[i].size}
var x=new XMLHttpRequest(),t0=Date.now(),sent=0;busy=true;
up.className='up';up.hidden=false;if(getComputedStyle(up).position=='fixed')document.body.style.paddingBottom=(up.offsetHeight+12)+'px';q('b').textContent=D.t;q('.e').textContent='';q('.f').textContent='';
var bt=q('button');bt.textContent=D.c;bt.onclick=function(){x.abort()};
var sb=fm.querySelector('[type=submit]');if(sb)sb.disabled=true;
function done(k){var a=0,c=0;for(var i=0;i<n;i++){a+=sizes[i];if(a<=k)c++}return c}
x.upload.onprogress=function(e){if(!e.lengthComputable)return;
sent=e.total?tot*e.loaded/e.total:0;var a=0,k=0;for(;k<n-1;k++){a+=sizes[k];if(sent<a)break}
var pc=tot?Math.floor(100*sent/tot):100,s=(Date.now()-t0)/1000,v=s>0.5?sent/s:0;
q('.bar i').style.width=(tot?100*sent/tot:100)+'%';
q('.f').textContent=e.loaded>=e.total?D.w:fmt(D.f,[k+1,n,list[k].name]);
q('.n').textContent=fmt(D.n,[mb(sent),mb(tot),pc])+(v?' \u00b7 '+mb(v)+'/s \u00b7 '+fmt(D.r,[Math.ceil((tot-sent)/v)]):'');
document.title=pc+'% \u00b7 '+title};
function fail(head){busy=false;document.title=title;if(sb)sb.disabled=false;up.className='up err';
q('b').textContent=head;q('.f').textContent=fmt(D.g,[done(sent),n]);q('.e').textContent=D.e;
bt.textContent=D.x;bt.onclick=function(){location.reload()}}
x.onload=function(){busy=false;document.open();document.write(x.responseText);document.close()};
x.onerror=function(){fail(D.k)};x.onabort=function(){fail(D.a)};
x.open('POST',form.action);x.send(fd)}
window.x16Send=send;
fm.addEventListener('submit',function(e){if(e.defaultPrevented)return;e.preventDefault();send(fm)});
if(dz){dz.hidden=false;
dz.addEventListener('dragover',function(e){e.preventDefault();dz.className='drop on'});
dz.addEventListener('dragleave',function(){dz.className='drop'});
dz.addEventListener('drop',function(e){e.preventDefault();dz.className='drop';
var fs=e.dataTransfer.files;if(!fs.length)return;
if(fm.onsubmit&&fm.onsubmit()===false)return;send(fm,fs)})}
})();</script>)";

struct TDirEntry
{
	char Name[256];
	boolean bDir;
	unsigned nSize;
};

static int CompareEntries (const TDirEntry *a, const TDirEntry *b)
{
	if (a->bDir != b->bDir)
	{
		return a->bDir ? -1 : 1;
	}
	return strcasecmp (a->Name, b->Name);
}

// Debajo de las secciones: lo libre en la tarjeta, el disco puesto y el X16
static void AppendStatus (CString *pHtml)
{
	CString Line, Esc;
	pHtml->Append ("<div class=\"st\">");
	DWORD nFree;
	FATFS *pFS;
	if (f_getfree ("SD:", &nFree, &pFS) == FR_OK)
	{
		unsigned nMB = (unsigned) ((u64) nFree * pFS->csize / 2048);
		if (nMB >= 1024)
		{
			Line.Format (T ("%u.%u GB libres"), nMB / 1024, nMB % 1024 * 10 / 1024);
		}
		else
		{
			Line.Format (T ("%u MB libres"), nMB);
		}
		pHtml->Append (Line);
		pHtml->Append (" &middot; ");
	}
	const char *pDisk = s_pSet->disk;
	if (*pDisk != '\0')
	{
		HTMLEscape (strcmp (pDisk, DISK_CARD) == 0 ? T ("la tarjeta de la Pi") : BaseOf (pDisk), &Esc);
		Line.Format ("%s %s <a href=\"/x16?do=eject\">%s</a> &middot; ", T ("Disco:"), (const char *) Esc, T ("quitar"));
		pHtml->Append (Line);
	}
	Line.Format ("<a href=\"/x16?do=reset\">%s</a></div>", T ("reiniciar el X16"));
	pHtml->Append (Line);
}

THTTPStatus CX16Web::SendDirectory (const char *pDir, const char *pMessage,
					 u8 *pBuffer, unsigned *pLength)
{
	// Lee el directorio
	const unsigned nMaxEntries = 2000;
	TDirEntry *pEntries = new TDirEntry[nMaxEntries];
	if (pEntries == 0)
	{
		return HTTPInternalServerError;
	}

	unsigned nEntries = 0;
	CString SDDir;
	SDDir.Format ("SD:/%s", pDir);
	DIR Dir;
	FILINFO Info;
	if (f_opendir (&Dir, SDDir) == FR_OK)
	{
		while (   nEntries < nMaxEntries
		       && f_readdir (&Dir, &Info) == FR_OK && Info.fname[0] != '\0')
		{
			if (Info.fattrib & (AM_HID | AM_SYS))
			{
				continue;
			}
			CString Rel;
			Rel.Format (pDir[0] != '\0' ? "%s/%s" : "%s%s", pDir, Info.fname);
			if (WebIsSecret (Rel))		// (tienen contraseñas)
			{
				continue;
			}
			if (   CExclusions::Get () != 0		// excluir.txt
			    && CExclusions::Get ()->IsExcluded (SDDir, Info.fname, (Info.fattrib & AM_DIR) != 0))
			{
				continue;
			}
			// (un nombre que no cabe: el corto 8.3, que también vale)
			const char *pName =    strlen (Info.fname) < sizeof pEntries[0].Name || Info.altname[0] == '\0'
					    ? Info.fname : Info.altname;
			strncpy (pEntries[nEntries].Name, pName, sizeof pEntries[0].Name - 1);
			pEntries[nEntries].Name[sizeof pEntries[0].Name - 1] = '\0';
			pEntries[nEntries].bDir = (Info.fattrib & AM_DIR) != 0;
			pEntries[nEntries].nSize = Info.fsize;
			nEntries++;
		}
		f_closedir (&Dir);
	}

	// orden: carpetas primero, luego por nombre (inserción: listas pequeñas)
	for (unsigned i = 1; i < nEntries; i++)
	{
		TDirEntry Tmp = pEntries[i];
		unsigned j = i;
		while (j > 0 && CompareEntries (&pEntries[j - 1], &Tmp) > 0)
		{
			pEntries[j] = pEntries[j - 1];
			j--;
		}
		pEntries[j] = Tmp;
	}

	CString Html;
	CString Esc, Enc, Line;

	Html.Format ("<!DOCTYPE html><html lang=\"%s\"><head><meta charset=\"utf-8\">", WebLanguage ());
	Html.Append (PageStyle);

	Line.Format ("<h1>X16MetalCircle %s</h1>", WebVersion ());
	Html.Append (Line);
	AppendNav (&Html, 0);
	AppendStatus (&Html);

	if (pMessage != 0 && *pMessage != '\0')
	{
		HTMLEscape (pMessage, &Esc);
		Html.Append ("<div class=\"msg\">");
		Html.Append (Esc);
		Html.Append ("</div>");
	}

	// ruta actual con enlaces a cada nivel
	Html.Append ("<p><a href=\"/\">SD:</a>");
	{
		char Partial[HTTP_MAX_PATH + 1];
		unsigned n = 0;
		for (const char *p = pDir; *p != '\0'; p++)
		{
			Partial[n++] = *p;
			if (p[1] == '/' || p[1] == '\0')
			{
				Partial[n] = '\0';
				const char *pLast = FindLast (Partial, '/');
				HTMLEscape (pLast != 0 ? pLast + 1 : Partial, &Esc);
				URLEncode (Partial, &Enc);
				Line.Format (" / <a href=\"/?d=%s\">%s</a>", (const char *) Enc, (const char *) Esc);
				Html.Append (Line);
			}
		}
	}
	Html.Append ("</p>");

	URLEncode (pDir, &Enc);
	CString DirEnc = Enc;
	CString DirEsc;
	HTMLEscape (pDir, &DirEsc);

	boolean bReadOnly = WebMode () == 2;

	// sin protección, en la raíz o en una carpeta del sistema se avisa antes de
	// poner algo (subir o pegar), porque puede sustituir algo del sistema
	CString PutWarn;
	if (!WebProtect () && (pDir[0] == '\0' || WebIsSystemFolder (pDir)))
	{
		CString WarnJS, WarnAttr;
		JSText (T ("Aquí hay ficheros del sistema: si sustituyes alguno por error, la Pi puede no arrancar. ¿Seguro?"),
			&WarnJS);
		HTMLEscape (WarnJS, &WarnAttr);
		PutWarn.Format (" onsubmit=\"return confirm('%s')\"", (const char *) WarnAttr);
	}

	if (s_Cut[0] != '\0' && !bReadOnly)
	{
		CString CutEsc;
		HTMLEscape (s_Cut, &CutEsc);
		Line.Format ("<div class=\"cut\">%s <b>%s</b> "
			     "<form class=\"i\" action=\"%s\"%s><input type=\"hidden\" name=\"d\" value=\"%s\">"
			     "<input type=\"hidden\" name=\"f\" value=\"%s\">"
			     "<input type=\"hidden\" name=\"to\" value=\"%s\"><button>%s</button></form> "
			     "<a href=\"/nocut?d=%s\">%s</a></div>",
			     s_bCutCopy ? T ("Copiando:") : T ("Moviendo:"), (const char *) CutEsc,
			     s_bCutCopy ? "/cp" : "/mv", (const char *) PutWarn, (const char *) DirEsc, (const char *) CutEsc,
			     (const char *) DirEsc, T ("Pegar aquí"), (const char *) DirEnc, T ("Cancelar"));
		Html.Append (Line);
	}
	if (!bReadOnly)
	{
		// el aviso de la subida (lo enseña UploadScript) y sus textos
		Html.Append (UploadStyle);
		CString Title, Texts[11];
		HTMLEscape (pDir, &Esc);
		Title.Format (T ("Subiendo a SD:/%s"), (const char *) Esc);
		const char *pTexts[11] =
		{
			T ("Cancelar"), T ("%1 de %2: %3"), T ("Terminando…"), T ("%1 de %2 (%3 %)"),
			T ("quedan %1 s"), T ("Han llegado enteros %1 de %2."),
			T ("Lo que no llegó entero no queda en la SD. Vuelve a cargar la página para ver lo que se ha guardado."),
			T ("Cerrar"), T ("Subida cortada"), T ("Subida cancelada"), (const char *) Title
		};
		for (unsigned i = 0; i < 11; i++)
		{
			HTMLEscape (pTexts[i], &Texts[i]);
		}
		Line.Format ("<div class=\"up\" id=\"up\" hidden data-c=\"%s\" data-f=\"%s\" data-w=\"%s\" data-n=\"%s\" "
			     "data-r=\"%s\" data-g=\"%s\" data-e=\"%s\" data-x=\"%s\" data-k=\"%s\" data-a=\"%s\" data-t=\"%s\">"
			     "<div class=\"h\"><b></b><button type=\"button\"></button></div><div class=\"f\"></div>"
			     "<div class=\"bar\"><i></i></div><div class=\"n\"></div><div class=\"e\"></div></div>",
			     (const char *) Texts[0], (const char *) Texts[1], (const char *) Texts[2], (const char *) Texts[3],
			     (const char *) Texts[4], (const char *) Texts[5], (const char *) Texts[6], (const char *) Texts[7],
			     (const char *) Texts[8], (const char *) Texts[9], (const char *) Texts[10]);
		Html.Append (Line);

		Line.Format ("<form id=\"upf\" method=\"post\" enctype=\"multipart/form-data\" action=\"/up?d=%s\"%s>"
			     "%s <input type=\"file\" name=\"f\" multiple> "
			     "<input type=\"submit\" value=\"%s\"></form>", (const char *) DirEnc, (const char *) PutWarn,
			     T ("Subir a esta carpeta:"), T ("Subir"));
		Html.Append (Line);
		Line.Format ("<div class=\"drop\" id=\"drop\" hidden>%s</div>", T ("o arrastra aquí ficheros"));
		Html.Append (Line);
	}

	Html.Append ("<table class=\"f\">");
	if (pDir[0] != '\0')
	{
		char Parent[HTTP_MAX_PATH + 1];
		strncpy (Parent, pDir, sizeof Parent - 1);
		Parent[sizeof Parent - 1] = '\0';
		char *pSlash = (char *) FindLast (Parent, '/');
		if (pSlash != 0)
		{
			*pSlash = '\0';
		}
		else
		{
			Parent[0] = '\0';
		}
		URLEncode (Parent, &Enc);
		Line.Format ("<tr><td class=\"n\"><a href=\"/?d=%s\">[..]</a></td><td class=\"s\"></td><td class=\"a\"></td></tr>",
			     (const char *) Enc);
		Html.Append (Line);
	}

	for (unsigned i = 0; i < nEntries; i++)
	{
		CString Rel;
		Rel.Format (pDir[0] != '\0' ? "%s/%s" : "%s%s", pDir, pEntries[i].Name);
		URLEncode (Rel, &Enc);
		HTMLEscape (pEntries[i].Name, &Esc);
		CString RelEsc;
		HTMLEscape (Rel, &RelEsc);
		boolean bDir = pEntries[i].bDir;

		// el nombre: entra en la carpeta, carga el fichero o, si no se puede cargar, nada
		CString Name;
		if (bDir)
		{
			Name.Format ("<a href=\"/?d=%s\">[%s]</a>", (const char *) Enc, (const char *) Esc);
		}
		else if (IsLoadable (Rel))
		{
			CString Confirm;
			if (IsDisk (pEntries[i].Name))
			{
				CString Ask, AskJS, AskAttr;
				Ask.Format (T ("¿Poner %s como disco? El X16 se reinicia."), pEntries[i].Name);
				JSText (Ask, &AskJS);
				HTMLEscape (AskJS, &AskAttr);
				Confirm.Format (" onclick=\"return confirm('%s')\"", (const char *) AskAttr);
			}
			Name.Format ("<a href=\"/load?d=%s&f=%s\"%s>%s</a>", (const char *) DirEnc, (const char *) Enc,
				     (const char *) Confirm, (const char *) Esc);
		}
		else
		{
			Name = Esc;
		}

		// las acciones
		CString Actions;
		if (!bDir)
		{
			Line.Format ("<a href=\"/sd/%s\" download>%s</a>", (const char *) Enc, T ("descargar"));
			Actions.Append (Line);

			// los textos: editarlos, o solo verlos (webedit=ro, solo lectura,
			// protegidos o en uso)
			unsigned nEditMode = EditModeFor (Rel);
			if (nEditMode != 0)
			{
				Line.Format ("<a href=\"/edit?f=%s\">%s</a>", (const char *) Enc,
					     nEditMode == 2 ? T ("editar") : T ("ver"));
				Actions.Append (Line);
			}
		}
		if (bReadOnly)
		{
			// solo descargar
		}
		else if (Protected (Rel))
		{
			Line.Format ("<span class=\"pr\">%s</span>", T ("protegido"));
			Actions.Append (Line);
		}
		else if (InUse (Rel))
		{
			Line.Format ("<span class=\"pr\">%s</span>", T ("en uso"));
			Actions.Append (Line);
		}
		else
		{
			CString Text, TextJS, TextAttr;

			// sin protección, lo del sistema avisa antes de cada operación
			boolean bSystem = WebIsSystem (Rel);
			CString Warn, WarnJS, WarnAttr, WarnPrefix;
			if (bSystem)
			{
				JSText (T ("Es del sistema: si lo cambias mal, la Pi puede no arrancar. ¿Seguro?"), &WarnJS);
				HTMLEscape (WarnJS, &WarnAttr);
				WarnPrefix.Format ("if(!confirm('%s'))return false;", (const char *) WarnAttr);
			}

			// renombrar: se pide el nombre nuevo
			JSText (T ("Nuevo nombre:"), &TextJS);
			HTMLEscape (TextJS, &TextAttr);
			Line.Format ("<form class=\"i\" action=\"/ren\" onsubmit=\"%svar n=prompt('%s',this.n.value);"
				     "if(!n||n==this.n.value)return false;this.n.value=n\">"
				     "<input type=\"hidden\" name=\"d\" value=\"%s\">"
				     "<input type=\"hidden\" name=\"f\" value=\"%s\">"
				     "<input type=\"hidden\" name=\"n\" value=\"%s\"><button>%s</button></form>",
				     (const char *) WarnPrefix, (const char *) TextAttr, (const char *) DirEsc,
				     (const char *) RelEsc, (const char *) Esc, T ("renombrar"));
			Actions.Append (Line);

			// copiar (los ficheros): se marca y se pega una copia en la de destino
			if (!bDir)
			{
				Line.Format ("<a href=\"/cut?d=%s&f=%s&c=1\">%s</a>", (const char *) DirEnc, (const char *) Enc,
					     T ("copiar"));
				Actions.Append (Line);
			}

			// mover: se marca y se pega en la carpeta de destino
			Line.Format ("<a href=\"/cut?d=%s&f=%s\"%s%s%s>%s</a>", (const char *) DirEnc, (const char *) Enc,
				     bSystem ? " onclick=\"return confirm('" : "", (const char *) WarnAttr,
				     bSystem ? "')\"" : "", T ("mover"));
			Actions.Append (Line);

			// sustituir: se elige el fichero nuevo y se confirma
			if (!bDir)
			{
				Text.Format (T ("¿Sustituir %s por el fichero elegido?"), pEntries[i].Name);
				if (bSystem)
				{
					CString Both;
					Both.Format ("%s %s", T ("Es del sistema: si lo cambias mal, la Pi puede no arrancar. ¿Seguro?"),
						     (const char *) Text);
					Text = Both;
				}
				JSText (Text, &TextJS);
				HTMLEscape (TextJS, &TextAttr);
				CString NameEnc;
				URLEncode (pEntries[i].Name, &NameEnc);
				Line.Format ("<form class=\"i\" method=\"post\" enctype=\"multipart/form-data\" "
					     "action=\"/up?d=%s&r=%s\"><input type=\"file\" name=\"f\" style=\"display:none\" "
					     "onchange=\"if(this.files.length&&confirm('%s'))(window.x16Send||function(f){f.submit()})(this.form);"
					     "else this.value=''\">"
					     "<button type=\"button\" onclick=\"this.form.f.click()\">%s</button></form>",
					     (const char *) DirEnc, (const char *) NameEnc, (const char *) TextAttr,
					     T ("sustituir"));
				Actions.Append (Line);
			}

			// borrar (las carpetas, solo si están vacías)
			Text.Format (T ("¿Borrar %s?"), pEntries[i].Name);
			if (bSystem)
			{
				CString Both;
				Both.Format ("%s %s", T ("Es del sistema: si lo cambias mal, la Pi puede no arrancar. ¿Seguro?"),
					     (const char *) Text);
				Text = Both;
			}
			JSText (Text, &TextJS);
			HTMLEscape (TextJS, &TextAttr);
			Line.Format ("<a href=\"/del?d=%s&f=%s\" onclick=\"return confirm('%s')\">%s</a>",
				     (const char *) DirEnc, (const char *) Enc, (const char *) TextAttr, T ("borrar"));
			Actions.Append (Line);
		}

		// el menú de acciones: en el móvil se despliega con el ⋮; en pantallas
		// anchas, el CSS las pone en la fila
		CString Menu;
		if (Actions.GetLength () > 0)
		{
			Menu.Format ("<input type=\"checkbox\" class=\"t\" id=\"m%u\">"
				     "<label class=\"m\" for=\"m%u\" aria-label=\"%s\">&#8942;</label>"
				     "<div class=\"acts\">%s</div>", i, i, T ("Acciones"), (const char *) Actions);
		}
		CString Size;
		if (!bDir)
		{
			Size.Format ("%u KB", (pEntries[i].nSize + 1023) / 1024);
		}
		Line.Format ("<tr><td class=\"n\">%s</td><td class=\"s\">%s</td><td class=\"a\">%s</td></tr>",
			     (const char *) Name, (const char *) Size, (const char *) Menu);
		Html.Append (Line);
	}
	Html.Append ("</table><script>"
		     "document.addEventListener('change',function(e){var t=e.target;"
		     "if(t.className=='t'&&t.checked)document.querySelectorAll('.t').forEach(function(c){"
		     "if(c!=t)c.checked=false})});"
		     "document.addEventListener('click',function(e){if(!e.target.closest('td.a'))"
		     "document.querySelectorAll('.t').forEach(function(c){c.checked=false})});"
		     "</script>");
	if (!bReadOnly)
	{
		Html.Append (UploadScript);
	}

	HTMLEscape (pDir, &Esc);
	if (!bReadOnly)
	{
		Line.Format ("<form action=\"/mkdir\"><input type=\"hidden\" name=\"d\" value=\"%s\">"
			     "%s <input name=\"n\"> <input type=\"submit\" value=\"%s\"></form>",
			     (const char *) Esc, T ("Nueva carpeta:"), T ("Crear"));
		Html.Append (Line);
	}
	const char *pNote = *WebPassword () == '\0' ? T ("Sin contraseña: úsala solo en tu red local.")
						     : T ("Con contraseña, pero sin cifrar: úsala en tu red local.");
	Line.Format ("<p class=\"st\">%s%s</p></body></html>", pNote,
		     bReadOnly ? T (" Modo solo lectura.") : "");
	Html.Append (Line);
	AddToken (&Html);

	delete [] pEntries;

	unsigned nLen = Html.GetLength ();
	if (nLen > *pLength)
	{
		return HTTPInternalServerError;
	}
	memcpy (pBuffer, (const char *) Html, nLen);
	*pLength = nLen;

	return HTTPOK;
}
