/*
 * webserver.h - the web page: see webserver.cpp
 *
 * From ZXMetalCircle (Shaeon, Carlos Palmero), adapted.
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#ifndef X16METAL_WEBSERVER_H
#define X16METAL_WEBSERVER_H

#include "blockwriter.h"
#include "webdaemon.h"
#include "webfiles.h"
#include "../settings.h"
#include "../version.h"
#include "../lang.h"
#include <fatfs/ff.h>
#include <circle/string.h>
#include <circle/types.h>

class CX16Menu;
void WebSetMenu (CX16Menu *pMenu, TSettings *pSettings);	// antes de arrancar la red

static inline const char *WebVersion (void)	{ return L (X16METAL_VERSION_ES, X16METAL_VERSION); }
static inline const char *WebLanguage (void)	{ return L ("es", "en"); }

// Lo que pide la página y hace el bucle principal, entre cuadro y cuadro (así
// se aplica como desde el menú): "!open=SD:/...", "!eject", "!reset",
// "!reboot", "!poweroff" o los cambios de la configuración, "id=valor&...".
// Con WebRequestDone se contesta ("" = bien)
boolean WebTakeRequest (CString *pRequest);
void WebRequestDone (const char *pResult);

class CX16Web : public CWebDaemon
{
public:
	CX16Web (CNetSubSystem *pNetSubSystem, CX16Web *pListener = 0, unsigned nWorker = 0);

	THTTPStatus GetContent (const char *pPath, const char *pParams, const char *pFormData,
				u8 *pBuffer, unsigned *pLength, const char **ppContentType) override;

	void WriteAccessLog (const CIPAddress &rRemoteIP, THTTPRequestMethod RequestMethod,
			     const char *pRequestURI, THTTPStatus Status, unsigned nContentLength) override;

protected:
	CWebDaemon *CreateWorker (unsigned nWorker) override;
	void RequestStart (void) override;
	boolean UploadBegin (const char *pPath, const char *pParams, const char *pFormData,
			     const char *pFileName) override;
	boolean UploadData (const u8 *pData, unsigned nLength) override;
	void UploadEnd (boolean bComplete) override;
	boolean IsTextUpload (const char *pPath, const char *pName) override;

private:
	THTTPStatus SendFile (const char *pSDPath);
	THTTPStatus SendDirectory (const char *pDir, const char *pMessage, u8 *pBuffer, unsigned *pLength);
	CString UploadResult (void);
	CString Rename (const char *pParams);
	CString Move (const char *pParams);
	CString Copy (const char *pParams);
	THTTPStatus SendLogin (const char *pMessage, u8 *pBuffer, unsigned *pLength);
	boolean SessionOK (const char *pParams, const char *pFormData);
	// el editor de textos (/edit para verlo, /edsave para guardarlo)
	THTTPStatus SendEditor (const char *pRel, const char *pMessage, u8 *pBuffer, unsigned *pLength);
	boolean EditBegin (const char *pParams, const char *pFormData);
	void EditEnd (boolean bComplete);
	CString EditResult (void);
	// la configuración (/config) y la Pi (/pi)
	THTTPStatus SendConfig (unsigned nPage, const char *pMessage, u8 *pBuffer, unsigned *pLength);
	CString SaveConfig (unsigned nPage, const char *pFormData);
	THTTPStatus SendPi (const char *pFormData, u8 *pBuffer, unsigned *pLength);
	THTTPStatus SendPage (CString *pHtml, u8 *pBuffer, unsigned *pLength);
	// el registro (/log y /logdata)
	THTTPStatus SendLog (u8 *pBuffer, unsigned *pLength);
	THTTPStatus SendLogData (const char *pParams, u8 *pBuffer, unsigned *pLength, const char **ppContentType);
	void AddToken (CString *pHtml);		// la clave de sesión en enlaces y formularios

	CNetSubSystem *m_pNet;
	char m_Token[24];			// clave de esta petición ("" = sin contraseña)

	// la subida en curso (un fichero cada vez) y cómo va la petición
	FIL m_UploadFile;
	CBlockWriter m_UploadWriter;		// a la SD, en bloques de 64 KB
	boolean FlushUpload (void);
	boolean m_bUploadOpen;
	CString m_UploadTemp, m_UploadPath, m_UploadName;
	boolean m_bUploadExists;
	u64 m_nUploadBytes;
	unsigned m_nUploadSaved;
	unsigned m_nUploadParts;		// partes con fichero (para «sustituir»: solo la primera)
	CString m_UploadError;			// el primer error ("" = ninguno)
	boolean m_bSpeedUp;			// la prueba de velocidad (/speedup): se cuenta y se tira

	// lo que llega del editor (todo en memoria: los textos son pequeños)
	char *m_pEdit;
	unsigned m_nEdit;
	boolean m_bEditing;			// llegando
	boolean m_bEditSaved;			// guardado bien
	CString m_EditRel;			// el fichero (relativo a la SD)
	TWebTextFormat m_EditFormat;		// cómo estaba escrito (así se guarda)
};

#endif
