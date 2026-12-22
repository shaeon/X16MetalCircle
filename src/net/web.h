/*
 * web.h - the web page: files of the card (upload, download, rename, delete, folders),
 * open them in the X16, eject and reset.
 *
 * Every action needs a code that changes with each start (nobody else's page can send it);
 * with a password set (menu, Network), every page does.
 *
 * License: GPL-3.0-or-later (part of x16metal)
 */
#ifndef X16METAL_WEB_H
#define X16METAL_WEB_H

#include "webdaemon.h"
#include "blockwriter.h"
#include "../settings.h"

class CX16Web : public CWebDaemon
{
public:
	CX16Web(CNetSubSystem *pNet, const TSettings *pSettings, CX16Web *pListener = 0, unsigned nWorker = 0);

	THTTPStatus GetContent(const char *pPath, const char *pParams, const char *pFormData,
	                       u8 *pBuffer, unsigned *pLength, const char **ppContentType) override;

protected:
	CWebDaemon *CreateWorker(unsigned nWorker) override;
	void RequestStart(void) override;
	boolean UploadBegin(const char *pPath, const char *pParams, const char *pFormData, const char *pFileName) override;
	boolean UploadData(const u8 *pData, unsigned nLength) override;
	void UploadEnd(boolean bComplete) override;

private:
	bool Writable(void);                     /* else m_Message says why */
	bool Free(const char *path);             /* not in use, not needed to start */
	void Do(const char *action, const char *dir, const char *form);
	THTTPStatus Folder(const char *dir, u8 *pBuffer, unsigned *pLength);
	THTTPStatus Login(u8 *pBuffer, unsigned *pLength);
	void Message(const char *fmt, ...) __attribute__((format(printf, 2, 3)));

	CNetSubSystem *m_pNet;
	const TSettings *m_pSet;
	char m_Message[300];
	FIL  m_File;
	CBlockWriter m_Writer;
	bool m_bOpen;
	unsigned m_nSaved;
	char m_Path[300], m_Temp[310];
};

#endif
