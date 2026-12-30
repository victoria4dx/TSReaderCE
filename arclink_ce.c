// arclink_ce.c - other tuners for "Blindscan the Belt", see arclink_ce.h
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include "TSReader.h"
#include "source_257.h"
#include "switches_257.h"
#include "blindscan_ce.h"
#include "arcscan_ce.h"
#include "arclink_ce.h"

extern PVARIABLES v;
extern char gszMainClass[], gszAppName[];

// To the tuner
#define LINK_SETUP 1
#define LINK_JOB 2
#define LINK_THERE 3					// the dish
#define LINK_END 4
#define LINK_QUIT 5						// at once, also the pictures
// From the tuner
#define LINK_READY 11
#define LINK_FAILED 12
#define LINK_STATUS 13
#define LINK_ITEM 14
#define LINK_PICTURE 15
#define LINK_DONE 16
#define LINK_FREE 17					// the tuner, it only decodes pictures now

#define MAX_MESSAGE (64 * 1024 * 1024)

typedef struct tagHEADER
{
	int nKind, nSize;
} HEADER;

typedef struct tagPICTURE
{
	int nSatellite, nScanItem, nGrab, nPicture, nWidth, nHeight;	// 0: couldn't be decoded. The pixels follow
} PICTURE;

static BOOL Send(HANDLE hPipe, CRITICAL_SECTION * pcs, int nKind, const void * p1, int nSize1, const void * p2, int nSize2)
{
	HEADER h = {nKind, nSize1 + nSize2};
	DWORD dw;
	BOOL fOK;

	EnterCriticalSection(pcs);
	fOK = WriteFile(hPipe, &h, sizeof(h), &dw, NULL) && (nSize1 == 0 || WriteFile(hPipe, p1, nSize1, &dw, NULL)) && (nSize2 == 0 || WriteFile(hPipe, p2, nSize2, &dw, NULL));
	LeaveCriticalSection(pcs);
	return fOK;
}

static BOOL ReadAll(HANDLE hPipe, void * p, int nSize)
{
	DWORD dw;

	for (; nSize > 0; nSize -= dw, p = (BYTE *)p + dw)
		if (!ReadFile(hPipe, p, nSize, &dw, NULL) || dw == 0)
			return FALSE;
	return TRUE;
}

static BYTE * Receive(HANDLE hPipe, HEADER * p)		// free(). NULL: the other end is gone
{
	BYTE * pData;

	if (!ReadAll(hPipe, p, sizeof(HEADER)) || p->nSize < 0 || p->nSize > MAX_MESSAGE || (pData = calloc(1, p->nSize + 1)) == NULL)
		return NULL;
	if (ReadAll(hPipe, pData, p->nSize))
		return pData;
	free(pData);
	return NULL;
}

// ---- The program with the window ----

typedef struct tagLINK
{
	struct tagLINK * pNext;
	char szProfile[MAX_PATH];
	int nTuner, nRun, nState;
	BOOL fFree;							// has given the tuner back
	HANDLE hProcess, hRead, hWrite;
	CRITICAL_SECTION csSend;
	ARCDONE done;
	ARCSTATUS status;
} LINK;

static LINK * pLinks;
static ARCDONE doneLast[ARC_MAX_TUNERS];	// why the last one of each tuner has ended, when its link is gone
static SRWLOCK lock = SRWLOCK_INIT;		// for the list. A link stays there until its program has ended

static LINK * Find(int nTuner)
{
	LINK * p;

	for (p = pLinks; p != NULL && p->nTuner != nTuner; p = p->pNext)
		;
	return p;							// the newest one
}

static void FailLink(LINK * p, const char * szText)
{
	if (p->nState == ARC_LINK_FAILED)
		return;							// the first one is the reason
	memset(&p->done, 0, sizeof(p->done));
	lstrcpyn(p->done.szError, szText, sizeof(p->done.szError));
	p->nState = ARC_LINK_FAILED;
}

static DWORD WINAPI LinkThread(LPVOID lpv)
{
	LINK * p = lpv, ** pp;
	HEADER h;
	BYTE * pData;

	while ((pData = Receive(p->hRead, &h)) != NULL)
	{
		if (h.nKind == LINK_ITEM && h.nSize >= sizeof(ARCITEM))
			ArcScan_TakeItem(p->nRun, p->nTuner, (ARCITEM *)pData, (PSISERVICE *)(pData + sizeof(ARCITEM)), (h.nSize - sizeof(ARCITEM)) / sizeof(PSISERVICE));
		else if (h.nKind == LINK_PICTURE && h.nSize >= sizeof(PICTURE))
		{
			PICTURE * q = (PICTURE *)pData;
			BYTE * pRGB = NULL;

			if (q->nWidth > 0 && q->nHeight > 0 && q->nWidth <= 8192 && q->nHeight <= 8192 && q->nWidth * q->nHeight * 3 == h.nSize - (int)sizeof(PICTURE) &&
				(pRGB = LocalAlloc(LMEM_FIXED, q->nWidth * q->nHeight * 3)) != NULL)
				memcpy(pRGB, q + 1, q->nWidth * q->nHeight * 3);
			ArcScan_TakePicture(p->nRun, p->nTuner, q->nSatellite, q->nScanItem, q->nGrab, q->nPicture, pRGB, q->nWidth, q->nHeight);
		}
		else
		{
			AcquireSRWLockExclusive(&lock);
			if (h.nKind == LINK_READY && p->nState == ARC_LINK_STARTING)
				p->nState = ARC_LINK_READY;
			else if (h.nKind == LINK_FAILED)
				FailLink(p, (char *)pData);
			else if (h.nKind == LINK_STATUS && h.nSize == sizeof(ARCSTATUS))
				p->status = *(ARCSTATUS *)pData;
			else if (h.nKind == LINK_DONE && h.nSize == sizeof(ARCDONE) && p->nState == ARC_LINK_WORKING)
			{
				p->done = *(ARCDONE *)pData;
				p->nState = ARC_LINK_READY;
			}
			else if (h.nKind == LINK_FREE)
				p->fFree = TRUE;
			ReleaseSRWLockExclusive(&lock);
		}
		free(pData);
	}
	AcquireSRWLockExclusive(&lock);
	FailLink(p, "The TSReader for this tuner has ended.");
	ReleaseSRWLockExclusive(&lock);
	ArcScan_TunerIsGone(p->nRun, p->nTuner);
	WaitForSingleObject(p->hProcess, INFINITE);	// until then the tuner may not be free. The next use of the profile waits for this
	AcquireSRWLockExclusive(&lock);
	if (Find(p->nTuner) == p)
		doneLast[p->nTuner] = p->done;
	for (pp = &pLinks; *pp != p; pp = &(*pp)->pNext)
		;
	*pp = p->pNext;
	ReleaseSRWLockExclusive(&lock);
	CloseHandle(p->hProcess);
	CloseHandle(p->hRead);
	CloseHandle(p->hWrite);
	DeleteCriticalSection(&p->csSend);
	free(p);
	return 0;
}

static void SendTo(LINK * p, int nKind, const void * pData, int nSize)	// with the lock, so that it can't disappear
{
	Send(p->hWrite, &p->csSend, nKind, pData, nSize, NULL, 0);
}

static HWND FindProgram(const char * szProfile)
{
	char szClass[256 + MAX_PATH], * sz;

	lstrcpyn(szClass, gszMainClass, 256);	// with the profile of this program
	if (v->szProfileName[0] != '\0' && (sz = strchr(szClass, '.')) != NULL)
		*sz = '\0';
	if (szProfile[0] != '\0')
		sprintf(szClass + strlen(szClass), ".%s", szProfile);
	return FindWindow(szClass, NULL);
}

// Two programs can't use the same tuner, also when they have different profiles for it
static BOOL IsTunerInUse(const char * szProfile, char * szError, int nSize)
{
	ARCPROFILE * pList, tuner;
	int i, nCount;
	BOOL fUsed = FALSE;

	if (!ArcScan_GetProfile(szProfile, &tuner))
	{
		_snprintf(szError, nSize - 1, "This profile doesn't exist any more.");
		return TRUE;
	}
	pList = ArcScan_ListProfiles(&nCount);
	for (i = 0; i < nCount && !fUsed; i++)
		if (_stricmp(pList[i].szModule, tuner.szModule) == 0 && pList[i].nIndex == tuner.nIndex && FindProgram(pList[i].szName) != NULL)
		{
			fUsed = TRUE;
			_snprintf(szError, nSize - 1, "This tuner is in use by another TSReader window, with the profile %s. Close it first.", pList[i].szName[0] != '\0' ? pList[i].szName : "Default");
		}
	free(pList);
	return fUsed;
}

static BOOL Launch(char * szCommand, HANDLE hRead, HANDLE hWrite, PROCESS_INFORMATION * pInfo)	// the handles for the new one, or NULL
{
	STARTUPINFOEXA si = {0};
	HANDLE hInherit[2] = {hRead, hWrite};
	SIZE_T nListSize = 0;
	char szFolder[MAX_PATH];
	BOOL fOK = FALSE;

	SourceHelper_GetTSReaderEXEDirectory(v->hInstance, szFolder, sizeof(szFolder));
	si.StartupInfo.cb = sizeof(si);
	si.StartupInfo.dwFlags = hRead != NULL ? STARTF_FORCEOFFFEEDBACK : 0;
	InitializeProcThreadAttributeList(NULL, 1, 0, &nListSize);
	si.lpAttributeList = calloc(1, nListSize);
	if (si.lpAttributeList == NULL || !InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &nListSize))
	{
		free(si.lpAttributeList);
		return FALSE;
	}
	if (hRead == NULL)
		fOK = CreateProcessA(NULL, szCommand, NULL, NULL, FALSE, 0, NULL, szFolder, &si.StartupInfo, pInfo);
	else if (UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, hInherit, sizeof(hInherit), NULL, NULL))
		fOK = CreateProcessA(NULL, szCommand, NULL, NULL, TRUE, EXTENDED_STARTUPINFO_PRESENT, NULL, szFolder, &si.StartupInfo, pInfo);
	DeleteProcThreadAttributeList(si.lpAttributeList);
	free(si.lpAttributeList);
	if (fOK)
		CloseHandle(pInfo->hThread);
	return fOK;
}

static void MakeCommand(char * szCommand, int nSize, const char * szProfile)
{
	char szProgram[MAX_PATH] = {0};

	GetModuleFileName(NULL, szProgram, sizeof(szProgram) - 1);
	_snprintf(szCommand, nSize - 1, szProfile[0] != '\0' ? "\"%s\" -L \"%s\"" : "\"%s\"", szProgram, szProfile);
	szCommand[nSize - 1] = '\0';
}

#define OLD_ONE_TIME 30000				// ms

BOOL ArcLink_Start(int nTuner, int nRun, const char * szProfile, const ARCSETUP * pSetup, char * szError, int nSize)
{
	SECURITY_ATTRIBUTES sa = {sizeof(sa), NULL, TRUE};
	HANDLE hItsRead = NULL, hItsWrite = NULL, hThread;
	PROCESS_INFORMATION pi;
	char szCommand[MAX_PATH * 2 + 200];
	DWORD dwStart = GetTickCount(), dwID;
	LINK * p;

	memset(szError, 0, nSize);
	// The one of the last scan may still decode pictures that nobody needs any more
	AcquireSRWLockShared(&lock);
	for (p = pLinks; p != NULL; p = p->pNext)
		if (_stricmp(p->szProfile, szProfile) == 0 && p->nRun != nRun)
			SendTo(p, LINK_QUIT, NULL, 0);
	ReleaseSRWLockShared(&lock);
	while (ArcLink_HasTuner(szProfile) && !BlindScan_IsStopping())
	{
		if (GetTickCount() - dwStart > OLD_ONE_TIME)
		{
			_snprintf(szError, nSize - 1, "This tuner is still busy with the last scan. Try it again in a moment.");
			return FALSE;
		}
		BlindScan_Wait(100);
	}
	if (BlindScan_IsStopping() || IsTunerInUse(szProfile, szError, nSize))
		return FALSE;

	_snprintf(szError, nSize - 1, "A TSReader for this tuner couldn't be started.");
	p = calloc(1, sizeof(LINK));
	if (p == NULL)
		return FALSE;
	if (!CreatePipe(&hItsRead, &p->hWrite, &sa, 65536) || !CreatePipe(&p->hRead, &hItsWrite, &sa, 1024 * 1024))
	{
		CloseHandle(hItsRead);
		CloseHandle(p->hWrite);
		free(p);
		return FALSE;
	}
	SetHandleInformation(p->hWrite, HANDLE_FLAG_INHERIT, 0);
	SetHandleInformation(p->hRead, HANDLE_FLAG_INHERIT, 0);
	MakeCommand(szCommand, sizeof(szCommand) - 80, szProfile);
	sprintf(szCommand + strlen(szCommand), " -arctuner %x %x -remote", (DWORD)hItsRead, (DWORD)hItsWrite);
	InitializeCriticalSection(&p->csSend);
	if (!Launch(szCommand, hItsRead, hItsWrite, &pi))
	{
		CloseHandle(hItsRead);
		CloseHandle(hItsWrite);
		CloseHandle(p->hRead);
		CloseHandle(p->hWrite);
		DeleteCriticalSection(&p->csSend);
		free(p);
		return FALSE;
	}
	CloseHandle(hItsRead);				// with these here its end wouldn't be noticed
	CloseHandle(hItsWrite);
	p->hProcess = pi.hProcess;
	p->nTuner = nTuner;
	p->nRun = nRun;
	p->nState = ARC_LINK_STARTING;
	lstrcpyn(p->szProfile, szProfile, sizeof(p->szProfile));
	SendTo(p, LINK_SETUP, pSetup, sizeof(ARCSETUP));
	AcquireSRWLockExclusive(&lock);
	p->pNext = pLinks;
	pLinks = p;
	ReleaseSRWLockExclusive(&lock);
	hThread = CreateThread(NULL, 0, LinkThread, p, 0, &dwID);
	if (hThread == NULL)				// hardly possible. It isn't in anybody else's hands yet
	{
		AcquireSRWLockExclusive(&lock);
		pLinks = p->pNext;
		ReleaseSRWLockExclusive(&lock);
		CloseHandle(p->hWrite);			// it ends by itself
		CloseHandle(p->hRead);
		CloseHandle(p->hProcess);
		DeleteCriticalSection(&p->csSend);
		free(p);
		return FALSE;
	}
	CloseHandle(hThread);
	szError[0] = '\0';
	return TRUE;
}

void ArcLink_Do(int nTuner, const ARCJOB * pJob)
{
	LINK * p;

	AcquireSRWLockExclusive(&lock);
	p = Find(nTuner);
	if (p != NULL && p->nState == ARC_LINK_READY)
	{
		p->nState = ARC_LINK_WORKING;
		memset(&p->done, 0, sizeof(p->done));
		memset(&p->status, 0, sizeof(p->status));
		SendTo(p, LINK_JOB, pJob, sizeof(ARCJOB));
	}
	ReleaseSRWLockExclusive(&lock);
}

void ArcLink_End(int nTuner)
{
	LINK * p;

	AcquireSRWLockExclusive(&lock);
	p = Find(nTuner);
	if (p != NULL)
	{
		SendTo(p, LINK_END, NULL, 0);
		p->nState = ARC_LINK_FAILED;	// has no jobs any more
	}
	ReleaseSRWLockExclusive(&lock);
}

int ArcLink_GetState(int nTuner, ARCDONE * pDone)
{
	LINK * p;
	int nState = ARC_LINK_NONE;

	AcquireSRWLockShared(&lock);
	p = Find(nTuner);
	if (p != NULL)
	{
		nState = p->nState;
		if (pDone != NULL)
			*pDone = p->done;
	}
	else if (pDone != NULL)
		*pDone = doneLast[nTuner];
	ReleaseSRWLockShared(&lock);
	return nState;
}

BOOL ArcLink_GetStatus(int nTuner, ARCSTATUS * pStatus)
{
	LINK * p;
	BOOL fWorking;

	AcquireSRWLockShared(&lock);
	p = Find(nTuner);
	fWorking = p != NULL && p->nState == ARC_LINK_WORKING;
	if (fWorking)
		*pStatus = p->status;
	ReleaseSRWLockShared(&lock);
	return fWorking;
}

void ArcLink_DishIsThere(int nTuner)
{
	LINK * p;

	AcquireSRWLockShared(&lock);
	p = Find(nTuner);
	if (p != NULL)
		SendTo(p, LINK_THERE, NULL, 0);
	ReleaseSRWLockShared(&lock);
}

BOOL ArcLink_HasTuner(const char * szProfile)
{
	LINK * p;

	AcquireSRWLockShared(&lock);
	for (p = pLinks; p != NULL && (p->fFree || _stricmp(p->szProfile, szProfile) != 0); p = p->pNext)
		;
	ReleaseSRWLockShared(&lock);
	return p != NULL;
}

void ArcLink_Close()
{
	LINK * p;

	AcquireSRWLockShared(&lock);
	for (p = pLinks; p != NULL; p = p->pNext)
		SendTo(p, LINK_QUIT, NULL, 0);
	ReleaseSRWLockShared(&lock);
}

// ---- A window for another tuner ----

#define COPYDATA_TUNE 0x43524154		// "TARC"
#define COPYDATA_ANSWER 1000			// a program that doesn't know this returns 0

typedef struct tagTUNEDATA
{
	int nFrequency, nPolarity, nSymbolRate, nSwitchInput, nLNBFrequency, n22KHz, nVoltage, nStandard, nModulation, nCodeRate;
	BOOL fForce;
} TUNEDATA;

static BOOL ToItem(const TUNEDATA * p, SCANITEM * pItem)
{
	memset(pItem, 0, sizeof(SCANITEM));
	pItem->nFrequency = p->nFrequency;
	pItem->nPolarity = p->nPolarity;
	pItem->dwSymbolRate = p->nSymbolRate;
	pItem->nSwitchInput = p->nSwitchInput;
	pItem->nLNBFrequency = p->nLNBFrequency;
	pItem->n22KHz = p->n22KHz;
	pItem->nVoltage = p->nVoltage;
	pItem->nStandard = p->nStandard;
	pItem->nModulation = p->nModulation;
	pItem->nCodeRate = p->nCodeRate;
	return p->nFrequency > 0 && p->nFrequency < 50000000 && (p->nPolarity == SCAN_VERTICAL || p->nPolarity == SCAN_HORIZONTAL) && p->nSymbolRate > 0;
}

int ArcLink_Tune(const char * szProfile, const SCANITEM * p, BOOL fForce)
{
	TUNEDATA d = {p->nFrequency, p->nPolarity, (int)p->dwSymbolRate, p->nSwitchInput, p->nLNBFrequency, p->n22KHz, p->nVoltage, p->nStandard, p->nModulation, p->nCodeRate, fForce};
	HWND hWnd = FindProgram(szProfile);
	PROCESS_INFORMATION pi;
	char szCommand[MAX_PATH * 2 + 300];

	if (hWnd != NULL)
	{
		COPYDATASTRUCT cds = {COPYDATA_TUNE, sizeof(d), &d};
		DWORD_PTR dwResult = 0;

		if (!SendMessageTimeout(hWnd, WM_COPYDATA, (WPARAM)v->hWndMainWindow, (LPARAM)&cds, SMTO_ABORTIFHUNG, 5000, &dwResult) || dwResult < COPYDATA_ANSWER)
			return SCAN_BUSY;
		if (dwResult == COPYDATA_ANSWER + SCAN_OK)
		{
			if (IsIconic(hWnd))
				ShowWindow(hWnd, SW_RESTORE);
			SetForegroundWindow(hWnd);
		}
		return (int)dwResult - COPYDATA_ANSWER;
	}
	MakeCommand(szCommand, sizeof(szCommand) - 160, szProfile);
	sprintf(szCommand + strlen(szCommand), " -arctune %d %d %d %d %d %d %d %d %d %d", d.nFrequency, d.nPolarity, d.nSymbolRate, d.nSwitchInput, d.nLNBFrequency, d.n22KHz,
		d.nVoltage, d.nStandard, d.nModulation, d.nCodeRate);
	if (!Launch(szCommand, NULL, NULL, &pi))
		return SCAN_ERROR;
	CloseHandle(pi.hProcess);
	return SCAN_OK;
}

static SCANITEM itemToTune;

static void CALLBACK TuneTimer(HWND hWnd, UINT uMsg, UINT_PTR nID, DWORD dwTime)
{
	KillTimer(NULL, nID);
	BlindScan_TuneFound(&itemToTune, TRUE);
}

LRESULT ArcLink_CopyData(COPYDATASTRUCT * p)
{
	SCANITEM item;
	int nResult;

	if (p == NULL || p->dwData != COPYDATA_TUNE || p->cbData != sizeof(TUNEDATA) || !ToItem(p->lpData, &item))
		return 0;
	nResult = BlindScan_CanTune(((TUNEDATA *)p->lpData)->fForce);
	if (nResult == SCAN_OK)
	{
		itemToTune = item;
		SetTimer(NULL, 0, 10, TuneTimer);	// the other program waits for the answer, tuning takes seconds
	}
	return COPYDATA_ANSWER + nResult;
}

// ---- The program that was started ----

static BOOL fTuner, fWindow;
static HANDLE hIn, hOut;
static CRITICAL_SECTION csOut;
static ARCSETUP setup;
static volatile BOOL fSetup, fEnding, fQuit;
static BOOL fJob;
static ARCJOB job;
static CRITICAL_SECTION csJob;
static int nPhase;						// of TunerTimer()
static DWORD dwPhaseStart;
static volatile BOOL fNewJob;

#define START_TIME 60000				// ms, until the source is ready for a scan
#define DIALOG_TIME 1000				// a message has been there for so long: nobody sees it
#define DIALOG_LONGEST 15000

static char * FindWord(char * szCommandLine, char * szWord)
{
	char * sz;
	BOOL fQuotes = FALSE;

	for (sz = szCommandLine; *sz != '\0'; sz++)
	{
		if (*sz == '"')
			fQuotes = !fQuotes;
		if (!fQuotes && strncmp(sz, szWord, strlen(szWord)) == 0 && sz[strlen(szWord)] == ' ' && (sz == szCommandLine || sz[-1] == ' '))
			return sz;
	}
	return NULL;
}

void ArcLink_Check(char * szCommandLine)
{
	TUNEDATA d = {0};
	char * sz;
	int nLength = 0;

	if ((sz = FindWord(szCommandLine, "-arctuner")) != NULL)
	{
		if (sscanf(sz, "-arctuner %x %x%n", (DWORD *)&hIn, (DWORD *)&hOut, &nLength) != 2 || GetFileType(hIn) != FILE_TYPE_PIPE || GetFileType(hOut) != FILE_TYPE_PIPE)
			ExitProcess(1);
		memset(sz, ' ', nLength);
		SetHandleInformation(hIn, HANDLE_FLAG_INHERIT, 0);
		SetHandleInformation(hOut, HANDLE_FLAG_INHERIT, 0);
		InitializeCriticalSection(&csOut);
		InitializeCriticalSection(&csJob);
		fTuner = TRUE;
	}
	else if ((sz = FindWord(szCommandLine, "-arctune")) != NULL &&
		sscanf(sz, "-arctune %d %d %d %d %d %d %d %d %d %d%n", &d.nFrequency, &d.nPolarity, &d.nSymbolRate, &d.nSwitchInput, &d.nLNBFrequency, &d.n22KHz,
			&d.nVoltage, &d.nStandard, &d.nModulation, &d.nCodeRate, &nLength) == 10)
	{
		memset(sz, ' ', nLength);
		fWindow = ToItem(&d, &itemToTune);
		for (sz += strlen(sz); sz > szCommandLine && sz[-1] == ' ';)
			*--sz = '\0';				// the source modules would take blanks for their parameters
	}
}

BOOL ArcLink_IsTuner()
{
	return fTuner;
}

BOOL ArcLink_IsWindow()
{
	return fWindow;
}

void ArcLink_PrepareSettings()
{
	if (!fTuner)
		return;
	// They are never saved, see SaveSettings()
	v->fControlServerEnabled = v->fEITServerEnabled = v->fSingleInstance = v->fLiveVideo = v->fSignalLockAlarm = v->fAlwaysOnTop = FALSE;
	v->fAutoRestartOnDataStop = v->fAutoRestartOnPATVersionChange = v->fHideWhenMinimized = FALSE;
	sw.fStartHidden = TRUE;
}

void ArcLink_Fail(const char * szText)
{
	char szLine[200];
	int i = 0;

	if (!fTuner)
		return;
	// It's shown in one line
	for (; *szText != '\0' && i < sizeof(szLine) - 1; szText++)
		if ((BYTE)*szText > ' ')
			szLine[i++] = *szText;
		else if (i > 0 && szLine[i - 1] != ' ')
			szLine[i++] = ' ';
	szLine[i] = '\0';
	Send(hOut, &csOut, LINK_FAILED, szLine, i + 1, NULL, 0);
	fQuit = TRUE;
	BlindScan_Stop();
}

static DWORD WINAPI CommandThread(LPVOID lpv)
{
	HEADER h;
	BYTE * p;

	while ((p = Receive(hIn, &h)) != NULL)
	{
		if (h.nKind == LINK_SETUP && h.nSize == sizeof(ARCSETUP))
		{
			setup = *(ARCSETUP *)p;
			fSetup = TRUE;
		}
		else if (h.nKind == LINK_JOB && h.nSize == sizeof(ARCJOB))
		{
			EnterCriticalSection(&csJob);
			job = *(ARCJOB *)p;
			fJob = TRUE;
			LeaveCriticalSection(&csJob);
		}
		else if (h.nKind == LINK_THERE)
			ArcScan_DishIsThere();
		else if (h.nKind == LINK_END || h.nKind == LINK_QUIT)
		{
			fQuit |= h.nKind == LINK_QUIT;
			fEnding = TRUE;
			BlindScan_Stop();
		}
		free(p);
	}
	// The other program has ended
	fQuit = fEnding = TRUE;
	BlindScan_Stop();
	return 0;
}

typedef struct tagMESSAGETEXT
{
	HWND hWnd;
	char szText[200];
} MESSAGETEXT;

static BOOL CALLBACK LongestText(HWND hWnd, LPARAM lParam)
{
	MESSAGETEXT * p = (MESSAGETEXT *)lParam;
	char szText[200] = {0};

	SendMessageTimeout(hWnd, WM_GETTEXT, sizeof(szText) - 1, (LPARAM)szText, SMTO_ABORTIFHUNG, 1000, NULL);
	if (strlen(szText) > strlen(p->szText))
		strcpy(p->szText, szText);
	return TRUE;
}

static BOOL CALLBACK FindMessage(HWND hWnd, LPARAM lParam)
{
	DWORD dwProcess;
	char szClass[16] = {0};

	GetWindowThreadProcessId(hWnd, &dwProcess);
	GetClassName(hWnd, szClass, sizeof(szClass) - 1);
	if (dwProcess != GetCurrentProcessId() || !IsWindowVisible(hWnd) || strcmp(szClass, "#32770") != 0)
		return TRUE;
	((MESSAGETEXT *)lParam)->hWnd = hWnd;
	return FALSE;
}

// Tells what this tuner is doing, and that something has gone wrong when a window waits for an answer
static DWORD WINAPI StatusThread(LPVOID lpv)
{
	ARCSTATUS last = {0};
	HWND hWndLast = NULL;
	DWORD dwSince = 0;
	int nAnswers = 0;

	while (TRUE)
	{
		ARCSTATUS s = {0};
		MESSAGETEXT m = {0};

		Sleep(200);
		if (ArcScan_IsRunning())
		{
			SCANSTATE * p = BlindScan_Lock();

			lstrcpyn(s.szText, p->szMessage, sizeof(s.szText));
			s.nPercent = p->nPercent;
			BlindScan_Unlock();
			s.fMoving = ArcScan_Lock()->fMoving;
			ArcScan_Unlock();
			if (fNewJob || memcmp(&s, &last, sizeof(s)) != 0)
			{
				fNewJob = FALSE;
				last = s;
				Send(hOut, &csOut, LINK_STATUS, &s, sizeof(s), NULL, 0);
			}
		}
		EnumWindows(FindMessage, (LPARAM)&m);
		if (m.hWnd != hWndLast)
		{
			hWndLast = m.hWnd;
			dwSince = GetTickCount();
			nAnswers = 0;
		}
		if (m.hWnd == NULL || GetTickCount() - dwSince < (DWORD)DIALOG_TIME * (nAnswers + 1))
			continue;
		if (nAnswers++ == 0)
		{
			EnumChildWindows(m.hWnd, LongestText, (LPARAM)&m);
			ArcLink_Fail(m.szText[0] != '\0' ? m.szText : "This tuner asks something. Start TSReader with its profile to see it.");
			PostMessage(m.hWnd, WM_CLOSE, 0, 0);
		}
		else if (nAnswers == 2)
			PostMessage(m.hWnd, WM_COMMAND, LOWORD(SendMessage(m.hWnd, DM_GETDEFID, 0, 0)), 0);
		else if (GetTickCount() - dwSince > DIALOG_LONGEST)
			ExitProcess(1);
	}
	return 0;
}

static void CALLBACK TunerTimer(HWND hWnd, UINT uMsg, UINT_PTR nID, DWORD dwTime)
{
	static BOOL fInside, fFree;
	int nResult;

	if (fInside || v->hWndMainWindow == NULL || !IsWindow(v->hWndMainWindow))
		return;
	fInside = TRUE;
	switch (nPhase)
	{
	case 0:								// the source starts with the last transponder
		if (!fEnding && !fQuit)
		{
			if (!fSetup || Source_IsBusy() || Source_IsOpening())
				break;
			nResult = BlindScan_IsSupported();
			if ((nResult == SCAN_BUSY || nResult == SCAN_NOT_RUNNING) && GetTickCount() - dwPhaseStart < START_TIME)
				break;
			if (nResult == SCAN_OK)
				nResult = ArcScan_StartTuner(&setup);
			if (nResult == SCAN_BUSY && GetTickCount() - dwPhaseStart < START_TIME)
				break;
			if (nResult != SCAN_OK)
				ArcLink_Fail(nResult == SCAN_NOT_RUNNING ? "The tuner couldn't be started." : BlindScan_ErrorText(nResult));
		}
		nPhase = 1;
		break;
	case 1:
		if (ArcScan_IsRunning())
			break;
		if (!fFree)
			Send(hOut, &csOut, LINK_FREE, NULL, 0, NULL, 0);
		fFree = TRUE;
		if (!fQuit && ArcPicture_GetWaiting() > 0)
			break;
		nPhase = 2;
		PostMessage(v->hWndMainWindow, WM_CLOSE, 0, 0);
		break;
	}
	fInside = FALSE;
}

void ArcLink_SourceIsLoaded()
{
	if (fWindow)
		BlindScan_TuneFirst(&itemToTune);
	if (!fTuner)
		return;
	dwPhaseStart = GetTickCount();
	SetTimer(NULL, 0, 100, TunerTimer);
}

void ArcLink_StartThreads()
{
	DWORD dwID;

	if (!fTuner)
		return;
	CloseHandle(CreateThread(NULL, 0, CommandThread, NULL, 0, &dwID));
	CloseHandle(CreateThread(NULL, 0, StatusThread, NULL, 0, &dwID));
}

void ArcLink_Ready()
{
	Send(hOut, &csOut, LINK_READY, NULL, 0, NULL, 0);
}

BOOL ArcLink_GetJob(ARCJOB * p)
{
	BOOL fResult;

	EnterCriticalSection(&csJob);
	fResult = fJob;
	*p = job;
	fJob = FALSE;
	LeaveCriticalSection(&csJob);
	fNewJob |= fResult;
	return fResult;
}

void ArcLink_JobDone(const ARCDONE * p)
{
	Send(hOut, &csOut, LINK_DONE, p, sizeof(ARCDONE), NULL, 0);
}

void ArcLink_SendItem(const ARCITEM * p)
{
	Send(hOut, &csOut, LINK_ITEM, p, sizeof(ARCITEM), p->item.psi.pServices, p->item.psi.nServices * sizeof(PSISERVICE));
}

void ArcLink_SendPicture(const ARCITEM * p, int nPicture, const BYTE * pRGB, int nWidth, int nHeight)
{
	PICTURE d = {p->nSatellite, p->nScanItem, p->nGrab, nPicture, pRGB != NULL ? nWidth : 0, pRGB != NULL ? nHeight : 0};

	Send(hOut, &csOut, LINK_PICTURE, &d, sizeof(d), pRGB, d.nWidth * d.nHeight * 3);
}
