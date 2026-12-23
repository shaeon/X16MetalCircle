/*
 * update.h - new versions from the releases of github.com/shaeon/X16MetalCircle
 *
 * What takes long (asking, downloading, installing) runs in a task of its own; the menu shows
 * how it goes (menu.cpp, ScrUpdate). The package is the zip of the release: it is kept in
 * SD:/update, checked as a whole before anything is touched, and installed by CUpdater.
 *
 * From ZXMetalCircle (Shaeon, Carlos Palmero), adapted.
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#ifndef X16METAL_UPDATE_H
#define X16METAL_UPDATE_H

#include "updater.h"
#include <stddef.h>

class CUpdate
{
public:
	enum TState {
		Idle, Asking, Latest, Newer,            /* looking for a version */
		Downloading, Checking, Installing,      /* (the last two cannot be stopped) */
		Done, Unchanged, Failed,                /* Failed: nothing was touched; GetText() says why */
		Partial                                 /* it stopped half way: GetText() is the file */
	};
	enum { MAX_PACKAGES = 12, VERSION_LEN = 24 };

	CUpdate(void);
	static CUpdate *Get(void) { return s_pThis; }

	void Init(void);                                /* with the card mounted: was one left half done? */
	const char *GetUnfinished(void) const { return m_Unfinished; }

	bool Check(void);                               /* false: something is under way already */
	bool Install(const char *version);              /* the one found, or a kept package */
	void Cancel(void) { m_bCancel = m_State == Asking || m_State == Downloading; }

	TState GetState(void) const { return m_State; }
	void   Forget(void) { if (!m_bRunning) m_State = Idle; }
	bool   IsBusy(void) const { return m_State >= Downloading && m_State <= Done; }    /* nobody else may touch the card */
	bool   IsRunning(void) const { return m_bRunning; }
	const char *GetFound(void) const { return m_Found; }    /* a newer version, or "" */
	const char *GetTarget(void) const { return m_Target; }
	const char *GetText(void) const { return m_Text; }
	unsigned GetDone(void) const { return m_nDone; }        /* KB or steps */
	unsigned GetTotal(void) const { return m_nTotal; }      /* 0: not known */
	unsigned GetSeconds(void) const;                        /* since it began */
	const TUpdateResult &GetResult(void) const { return m_Result; }

	/* the packages in SD:/update, newest first */
	int  Packages(char list[][VERSION_LEN], int max);

private:
	friend class CUpdateTask;
	void Run(void);                                 /* the task */
	void RunCheck(void);
	void RunInstall(void);
	bool Certificates(void);
	void Fail(const char *fmt, ...) __attribute__((format(printf, 2, 3)));
	bool Start(bool install);
	static void OnDownload(void *pParam, size_t nReceived, size_t nTotal);
	static void OnInstall(void *pParam, unsigned nDone, unsigned nTotal);

	volatile TState m_State;
	volatile bool m_bRunning, m_bCancel;
	bool m_bInstall;
	unsigned m_nDone, m_nTotal, m_nStart;
	char m_Found[VERSION_LEN], m_FoundURL[512], m_Target[VERSION_LEN], m_Unfinished[VERSION_LEN];
	char m_Text[160];
	TUpdateResult m_Result;
	static CUpdate *s_pThis;
};

#endif
