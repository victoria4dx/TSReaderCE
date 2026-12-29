// source_257.c - what the source modules of TSReader 2.8.57 need from the program:
// TSReader_Load, TSReader_Unload, TSReader_GetMiscString, TSReader_DisplayMultipleDevices
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include "TSReader.h"
#include "resource.h"
#include "source_257.h"
#include "signal_ce.h"
#include "devicepick_ce.h"

extern PVARIABLES v;
extern BOOL (* Tune) ();
extern BOOL (* GetTunerString)(char * szString);
extern BOOL (* GetSignalString)(char * szString);
extern int (* GetSyncLossCount)(BOOL fReset);
extern int (* GetRetuneCount)(BOOL fReset);
extern char gszAppName[];

BOOL (* GetMiscString)(char * szString);
int GenerateCAPMT(BYTE * pCAPMTBuffer, int nBufferLength, int nPMTIndex);	// CI-CAM.c
static BOOL (* Unload)();

// The TUNE command of the Control Server closes and opens the source in the Control Server's thread while the
// timers of the main window ask the module for the signal. Some modules (StreamReader) crash when they are
// asked then, so these functions of the module are only called while the source isn't suspended
static CRITICAL_SECTION csSource;			// not a SRWLOCK: a module may show a message while it answers
static BOOL fLockReady = FALSE;
static BOOL fSuspended = FALSE;
static volatile BOOL fTuning = TRUE;		// from the start of the program to the end of the first tuning
static BOOL (* Module_GetTunerString)(char * szString);
static BOOL (* Module_GetSignalString)(char * szString);
static int (* Module_GetSyncLossCount)(BOOL fReset);
static int (* Module_GetRetuneCount)(BOOL fReset);

static BOOL AskForString(BOOL (** Function)(char * szString), char * szString)
{
	BOOL fResult = FALSE;

	EnterCriticalSection(&csSource);
	if (!fSuspended && *Function != NULL)
		fResult = (*Function)(szString);
	else
		lstrcpy(szString, "n/a");
	LeaveCriticalSection(&csSource);
	return fResult;
}

static int AskForCount(int (** Function)(BOOL fReset), BOOL fReset)
{
	int nResult = 0;

	EnterCriticalSection(&csSource);
	if (!fSuspended && *Function != NULL)
		nResult = (*Function)(fReset);
	LeaveCriticalSection(&csSource);
	return nResult;
}

static BOOL Ask_GetTunerString(char * szString)
{
	return AskForString(&Module_GetTunerString, szString);
}

// If the module may be asked for the signal, only in csSource. Not while the source is being tuned: the drivers of the TBS cards let a
// question wait for the end of the search, and after 10 s they go on without the lock they are waiting for, which can crash the PC
static BOOL MayAskForSignal()
{
	return !fSuspended && !fTuning && Tuner_StreamReaderDevice() == STREAMREADER_ASK;
}

static BOOL Ask_GetSignalString(char * szString)
{
	BOOL fResult = FALSE;

	EnterCriticalSection(&csSource);
	if (MayAskForSignal() && Module_GetSignalString != NULL)
		fResult = Module_GetSignalString(szString);
	else
		lstrcpy(szString, "n/a");
	LeaveCriticalSection(&csSource);
	return fResult;
}

static int Ask_GetSyncLossCount(BOOL fReset)
{
	return AskForCount(&Module_GetSyncLossCount, fReset);
}

static int Ask_GetRetuneCount(BOOL fReset)
{
	return AskForCount(&Module_GetRetuneCount, fReset);
}

// After the functions of the module have been looked up
void Source_ProtectFunctions()
{
	Module_GetTunerString = GetTunerString;
	Module_GetSignalString = GetSignalString;
	Module_GetSyncLossCount = GetSyncLossCount;
	Module_GetRetuneCount = GetRetuneCount;
	if (GetTunerString != NULL)
		GetTunerString = Ask_GetTunerString;
	if (GetSignalString != NULL)
		GetSignalString = Ask_GetSignalString;
	if (GetSyncLossCount != NULL)
		GetSyncLossCount = Ask_GetSyncLossCount;
	if (GetRetuneCount != NULL)
		GetRetuneCount = Ask_GetRetuneCount;
}

// TRUE before Stop() and DeInit(), waits for a question that is being answered. FALSE after Init()
void Source_Suspend(BOOL fSuspend)
{
	if (!fLockReady)
		return;
	EnterCriticalSection(&csSource);
	fSuspended = fSuspend;
	if (fSuspend)
		Signal_Detach();
	LeaveCriticalSection(&csSource);
}

// TRUE before Source_Suspend(FALSE), so that there is no moment for a question between them
void Source_SetTuning(BOOL fNewTuning)
{
	if (!fNewTuning)
		Tuner_CheckStreamReader();
	fTuning = fNewTuning;
}

// Only the main window's thread closes and opens the source, but messages of other threads get in between, for example while a module
// builds its filter graph. TRUE from the start of RestartTSReader_Stop() until it's being tuned or a blind scan has it
static BOOL fRestarting;

void Source_SetRestarting(BOOL fNewRestarting)
{
	fRestarting = fNewRestarting;
}

// Closed by RestartTSReader_Stop(). It stays like that after a TUNE command with parameters that the module doesn't understand, and
// the modules can't be closed a second time
static BOOL fClosed;

void Source_SetClosed(BOOL fNewClosed)
{
	fClosed = fNewClosed;
}

BOOL Source_IsClosed()
{
	return fClosed;
}

// If it can't be restarted now. While the parser is paused a restart would wait for ever for its end
BOOL Source_IsBusy()
{
	return fRestarting || fTuning || v->fStopping || v->fPauseParsing;
}

// Not when it's closed and nobody is going to open it
BOOL Source_IsOpening()
{
	return fTuning || (fSuspended && (fRestarting || !fClosed));
}

#define TIMER_CLOSE 0x434C

static VOID CALLBACK CloseAgain(HWND hWnd, UINT uMsg, UINT nID, DWORD dwTime)
{
	KillTimer(hWnd, nID);
	PostMessage(hWnd, WM_CLOSE, 0, 0);
}

// For WM_CLOSE of the main window. TRUE if it comes in the middle of a restart: then it's sent again after that
BOOL Source_CloseLater(HWND hWnd)
{
	if (!fRestarting && !v->fStopping && !v->fPauseParsing)
		return FALSE;
	SetTimer(hWnd, TIMER_CLOSE, 100, (TIMERPROC)CloseAgain);
	return TRUE;
}

void Source_ReadSignal()
{
	if (!fLockReady)
		return;
	EnterCriticalSection(&csSource);
	if (!fSuspended && !fTuning)
		Signal_Start();
	LeaveCriticalSection(&csSource);
}

void Source_ForgetSignal()
{
	if (!fLockReady)
		return;
	EnterCriticalSection(&csSource);
	Signal_Detach();
	LeaveCriticalSection(&csSource);
}

// For the Control Server's thread. If the source is closed while the main window is still tuning it, it
// is started after that and nobody stops it any more
BOOL Source_WaitForTuning(DWORD dwTimeout)
{
	DWORD dwStart = GetTickCount();

	while (fTuning)
	{
		if (GetTickCount() - dwStart > dwTimeout || (v->hWndMainWindow != NULL && !IsWindow(v->hWndMainWindow)))
			return FALSE;			// the window doesn't exist yet at the start of the program
		Sleep(50);
	}
	return TRUE;
}

#define DEVICES_NOT_SUPPORTED "The source module doesn't support this capability. You should check with the developer\nof the source module to see if an updated module with this feature is available"

// Modules that were replaced. 2.8.57 also has the Hauppauge and DTVWorks modules in this list, but
// it is still possible to install and use these
static char * szObsoleteModule[] = {"TSReader_TTBudget.dll", "TSReader_Twinhan2.dll", "TSReader_Twinhan.dll", "TSReader_SkySeeker"};

void Source_CheckObsolete(HWND hWnd)
{
	int i;

	for (i = 0; i < sizeof(szObsoleteModule) / sizeof(szObsoleteModule[0]); i++)
	{
		if (strstr(v->szSourceName, szObsoleteModule[i]) != NULL)
		{
			v->szSourceName[0] = '\0';
			v->ss.fSerialReceiverControlEnabled = FALSE;
			MessageBox(hWnd, "An obsolete source module has been detected. Please select the replacement\nsource module from the following dialog.", gszAppName, MB_ICONINFORMATION);
			break;
		}
	}
}

int Source_CantBeLoaded(HWND hWnd)
{
	char szText[MAX_PATH + 256];

	sprintf(szText, "The source module:\r\n\r\n%s\r\n\r\ncan't be loaded. Please re-select your source on the following dialog.", v->szSourceName);
	return MessageBox(hWnd, szText, gszAppName, MB_OKCANCEL | MB_ICONWARNING);
}

// Windows puts a message in the middle of the screen. This one appears in the middle of its owner, or of the main window
// if the owner can't be seen
static __declspec(thread) HHOOK hCenterHook;
static __declspec(thread) HWND hWndCenter;

static LRESULT CALLBACK CenterProc(int nCode, WPARAM wParam, LPARAM lParam)
{
	HHOOK hHook = hCenterHook;
	char szClass[16];

	if (nCode == HCBT_ACTIVATE && GetClassName((HWND)wParam, szClass, sizeof(szClass)) != 0 && lstrcmp(szClass, "#32770") == 0)
	{
		RECT rcOwner, rcMessage;
		MONITORINFO mi;
		int x, y;

		UnhookWindowsHookEx(hHook);			// only for the message, not for what comes after it
		hCenterHook = NULL;
		mi.cbSize = sizeof(mi);
		if (GetWindowRect(hWndCenter, &rcOwner) && GetWindowRect((HWND)wParam, &rcMessage) &&
			GetMonitorInfo(MonitorFromWindow(hWndCenter, MONITOR_DEFAULTTONEAREST), &mi))
		{
			int nWidth = rcMessage.right - rcMessage.left, nHeight = rcMessage.bottom - rcMessage.top;

			x = (rcOwner.left + rcOwner.right - nWidth) / 2;
			y = (rcOwner.top + rcOwner.bottom - nHeight) / 2;
			x = max(mi.rcWork.left, min(x, mi.rcWork.right - nWidth));
			y = max(mi.rcWork.top, min(y, mi.rcWork.bottom - nHeight));
			SetWindowPos((HWND)wParam, NULL, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
		}
	}
	return CallNextHookEx(hHook, nCode, wParam, lParam);
}

static int CenteredMessageBox(HWND hWnd, LPCSTR szText, LPCSTR szCaption, UINT uType)
{
	int nResult;

	hWndCenter = hWnd != NULL ? GetAncestor(hWnd, GA_ROOT) : NULL;
	if (hWndCenter == NULL || !IsWindowVisible(hWndCenter) || IsIconic(hWndCenter))
		hWndCenter = v->hWndMainWindow;
	if (hCenterHook == NULL && hWndCenter != NULL && IsWindowVisible(hWndCenter) && !IsIconic(hWndCenter))
		hCenterHook = SetWindowsHookEx(WH_CBT, CenterProc, NULL, GetCurrentThreadId());
	nResult = MessageBoxA(hWnd, szText, szCaption, uType);
	if (hCenterHook != NULL)
	{
		UnhookWindowsHookEx(hCenterHook);
		hCenterHook = NULL;
	}
	Signal_AlarmSeen();				// somebody is here
	return nResult;
}

// The modules for the TBS 6504, 6904SE and 6910 ask the driver at every tuning if it can select a stream of a multistream
// transponder (properties 19 and 20 of TBS's USB boxes), also when no stream has been chosen: for the PLS code they
// forget to check that. The driver of the 6904SE doesn't have these properties, so there was always the message
// "PLP interface not supported" or "PLS interface not supported" although nothing is wrong. The answer only matters
// if a stream has been chosen
//
// What a module says about an error while it is being tuned is kept for TuneSource(), which decides if it matters
static BOOL fKeepErrors;
static char szTuneError[256];

static int WINAPI Module_MessageBox(HWND hWnd, LPCSTR szText, LPCSTR szCaption, UINT uType)
{
	static int nReported = SINGLE_STREAM;
	int nStream = v->ss.nUDPMulticastPort;
	char szMessage[512];
	static char szWhy[640];

	if (szText != NULL && strncmp(szText, "Cannot connect to requested ", 28) == 0)
	{
		char szExplanation[400];

		DevicePick_Explain(szExplanation, sizeof(szExplanation));
		if (szExplanation[0])
		{
			sprintf(szWhy, "%.200s\n\n%s", szText, szExplanation);
			szText = szWhy;
		}
	}
	if (szText == NULL || (strncmp(szText, "PLP interface not supported", 27) != 0 && strncmp(szText, "PLS interface not supported", 27) != 0))
	{
		if (!fKeepErrors || szText == NULL || (uType & MB_TYPEMASK) != MB_OK)
			return CenteredMessageBox(hWnd, szText, szCaption, uType);
		if (szTuneError[0] == '\0' && strstr(szText, "Failed to lock") == NULL)
			lstrcpyn(szTuneError, szText, sizeof(szTuneError));
		sprintf(szMessage, "TSReader: Source module while tuning: %.256s\n", szText);
		OutputDebugString(szMessage);
		return IDOK;
	}

	wsprintf(szMessage, "TSReader: the driver can't select streams (%.3s), chosen: %d\n", szText, nStream);
	OutputDebugString(szMessage);
	if (nStream == 0 || nStream == SINGLE_STREAM || nStream == nReported)
		return IDOK;
	nReported = nStream;			// once is enough, not for the PLP, the PLS code and every retry
	wsprintf(szMessage, "The driver of this tuner doesn't let the source module select a stream of a multistream transponder.\n\n"
			 "Input stream or PLP %d (PLS code %d) has no effect, the tuner chooses the stream by itself.",
			 STREAM_ISI(nStream), (DWORD)nStream >> 14);
	return CenteredMessageBox(hWnd, szMessage, szCaption, MB_ICONEXCLAMATION);
}

// Lets the module call another function than szFunction of szModule. Only changes the module's import table in memory
static void ReplaceImport(HMODULE hModule, char * szModule, char * szFunction, FARPROC pReplacement)
{
	BYTE * pBase = (BYTE *)hModule;
	IMAGE_NT_HEADERS * pHeaders = (IMAGE_NT_HEADERS *)(pBase + ((IMAGE_DOS_HEADER *)pBase)->e_lfanew);
	IMAGE_DATA_DIRECTORY * pDirectory = &pHeaders->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
	IMAGE_IMPORT_DESCRIPTOR * pImport;
	HMODULE hExporter = GetModuleHandle(szModule);
	FARPROC pOriginal = hExporter != NULL ? GetProcAddress(hExporter, szFunction) : NULL;

	if (pDirectory->VirtualAddress == 0 || pOriginal == NULL)
		return;
	for (pImport = (IMAGE_IMPORT_DESCRIPTOR *)(pBase + pDirectory->VirtualAddress); pImport->Name != 0; pImport++)
	{
		FARPROC * pFunction;

		if (lstrcmpi((char *)(pBase + pImport->Name), szModule) != 0)
			continue;
		for (pFunction = (FARPROC *)(pBase + pImport->FirstThunk); *pFunction != NULL; pFunction++)
		{
			DWORD dwProtect;

			if (*pFunction == pOriginal && VirtualProtect(pFunction, sizeof(FARPROC), PAGE_READWRITE, &dwProtect))
			{
				*pFunction = pReplacement;
				VirtualProtect(pFunction, sizeof(FARPROC), dwProtect, &dwProtect);
			}
		}
	}
}

// The modules for the TBS cards write the signal into the status line every 5 s, in a thread of their own. DeInit() waits for the
// end of this thread, but it sleeps: every tuning stopped the window for up to 5 s. So long pauses of a module's own threads end
// when the module is closed. The thread may also be asking the driver at this moment with what DeInit() takes away first, so
// DeInit() comes after its end
typedef struct tagMODULETHREAD
{
	HANDLE hThread;
	DWORD dwID;
	int nPauses, nIgnored;				// long ones, and how often it wanted to sleep again after it was woken up
} MODULETHREAD;

#define MAX_MODULE_THREADS 16
#define LONG_PAUSE 1000					// ms
#define THREAD_END_TIME 3000
#define QUESTION_TIME 10000				// so long at most for an answer of the driver

static MODULETHREAD thread[MAX_MODULE_THREADS];
static CRITICAL_SECTION csThreads;
static HANDLE hWakeUp;
static BOOL (* Module_DeInit)();

static HANDLE WINAPI Module_CreateThread(LPSECURITY_ATTRIBUTES pAttributes, SIZE_T nStack, LPTHREAD_START_ROUTINE pStart, LPVOID pParameter, DWORD dwFlags, LPDWORD pdwID)
{
	HANDLE hThread;
	DWORD dwID = 0;
	int i;

	EnterCriticalSection(&csThreads);	// before it sleeps it has to be in the list
	hThread = CreateThread(pAttributes, nStack, pStart, pParameter, dwFlags, &dwID);
	for (i = 0; hThread != NULL && i < MAX_MODULE_THREADS; i++)
	{
		if (thread[i].hThread != NULL && WaitForSingleObject(thread[i].hThread, 0) != WAIT_TIMEOUT)
		{
			CloseHandle(thread[i].hThread);
			thread[i].hThread = NULL;
		}
		if (thread[i].hThread == NULL)
		{
			memset(&thread[i], 0, sizeof(thread[i]));
			if (DuplicateHandle(GetCurrentProcess(), hThread, GetCurrentProcess(), &thread[i].hThread, SYNCHRONIZE, FALSE, 0))
				thread[i].dwID = dwID;
			else
				thread[i].hThread = NULL;
			break;
		}
	}
	LeaveCriticalSection(&csThreads);
	if (pdwID != NULL)
		*pdwID = dwID;
	return hThread;
}

static void WINAPI Module_Sleep(DWORD dwTime)
{
	int i = MAX_MODULE_THREADS;

	if (dwTime >= LONG_PAUSE && dwTime != INFINITE)
	{
		EnterCriticalSection(&csThreads);
		for (i = 0; i < MAX_MODULE_THREADS && (thread[i].hThread == NULL || thread[i].dwID != GetCurrentThreadId()); i++)
			;
		if (i < MAX_MODULE_THREADS)
		{
			thread[i].nPauses++;
			if (WaitForSingleObject(hWakeUp, 0) == WAIT_OBJECT_0 && ++thread[i].nIgnored > 1)
				dwTime = 20;			// it doesn't want to end
		}
		LeaveCriticalSection(&csThreads);
	}
	if (i == MAX_MODULE_THREADS)		// also when the program tunes or scans: this isn't a thread of the module
		Sleep(dwTime);
	else if (dwTime < LONG_PAUSE)
		Sleep(dwTime);
	else
		WaitForSingleObject(hWakeUp, dwTime);
}

// Waits for the threads that make long pauses, or may be on the way to their first one
static void WaitForModule()
{
	BOOL fTBS = Tuner_IsTBSModule();		// not v->szSourceName: the dialog for the source has written the new name already
	DWORD dwStart = GetTickCount();
	int i;

	for (;;)
	{
		HANDLE hWait = NULL;
		MSG msg;

		EnterCriticalSection(&csThreads);
		for (i = 0; i < MAX_MODULE_THREADS && hWait == NULL; i++)
		{
			if (thread[i].hThread != NULL && (thread[i].nPauses > 0 || fTBS) && thread[i].nIgnored < 2 &&
				WaitForSingleObject(thread[i].hThread, 0) == WAIT_TIMEOUT)
				DuplicateHandle(GetCurrentProcess(), thread[i].hThread, GetCurrentProcess(), &hWait, SYNCHRONIZE, FALSE, 0);
		}
		LeaveCriticalSection(&csThreads);
		if (hWait == NULL)
			return;
		// Some send a message to the window at their end
		if (MsgWaitForMultipleObjects(1, &hWait, FALSE, 10, QS_SENDMESSAGE) == WAIT_OBJECT_0 + 1)
			PeekMessage(&msg, NULL, WM_NULL, WM_NULL, PM_NOREMOVE | PM_QS_SENDMESSAGE);
		CloseHandle(hWait);
		if (GetTickCount() - dwStart > (DWORD)(fTBS ? QUESTION_TIME : THREAD_END_TIME))
			return;
	}
}

static BOOL CloseModule()
{
	BOOL fResult;
	int i;

	EnterCriticalSection(&csThreads);
	for (i = 0; i < MAX_MODULE_THREADS; i++)
		thread[i].nIgnored = 0;
	LeaveCriticalSection(&csThreads);
	SetEvent(hWakeUp);
	WaitForModule();
	fResult = Module_DeInit();
	ResetEvent(hWakeUp);
	return fResult;
}

static BOOL (* Module_Init)(PSOURCESTRUCT pss);

static BOOL OpenModule(PSOURCESTRUCT pss)
{
	BOOL fResult;

	DevicePick_Begin(v->hSource, &pss->nSourceIndex, CoCreateInstance);
	fResult = Module_Init(pss);
	DevicePick_End();
	return fResult;
}

// The module's Init(), or NULL if it doesn't have it
FARPROC Source_GetInit()
{
	Module_Init = (BOOL (*)(PSOURCESTRUCT))GetProcAddress(v->hSource, "TSReader_Init");
	return Module_Init != NULL ? (FARPROC)OpenModule : NULL;
}

// The module's DeInit(), or NULL if it doesn't have it
FARPROC Source_GetDeInit()
{
	Module_DeInit = (BOOL (*)())GetProcAddress(v->hSource, "TSReader_DeInit");
	return Module_DeInit != NULL ? (FARPROC)CloseModule : NULL;
}

// Directly after LoadLibrary
void Source_Loaded()
{
	BOOL (* Load)(PSOURCESTRUCT pss) = (BOOL (*)(PSOURCESTRUCT))GetProcAddress(v->hSource, "TSReader_Load");

	if (!fLockReady)
	{
		InitializeCriticalSection(&csSource);
		fLockReady = TRUE;
	}
	Tuner_SetModule();
	ReplaceImport(v->hSource, "user32.dll", "MessageBoxA", (FARPROC)Module_MessageBox);
	ReplaceImport(v->hSource, "ole32.dll", "CoCreateInstance", (FARPROC)Tuner_CoCreateInstance);
	if (hWakeUp == NULL)
	{
		InitializeCriticalSection(&csThreads);
		hWakeUp = CreateEvent(NULL, TRUE, FALSE, NULL);
	}
	ReplaceImport(v->hSource, "kernel32.dll", "CreateThread", (FARPROC)Module_CreateThread);
	ReplaceImport(v->hSource, "kernel32.dll", "Sleep", (FARPROC)Module_Sleep);
	if (Load != NULL)
		Load(&v->ss);
	Unload = (BOOL (*)())GetProcAddress(v->hSource, "TSReader_Unload");
	GetMiscString = (BOOL (*)(char *))GetProcAddress(v->hSource, "TSReader_GetMiscString");
}

void Source_Free()
{
	BOOL (* UnloadThis)() = Unload;

	if (v->hSource == NULL)
		return;
	EnterCriticalSection(&csSource);
	GetMiscString = NULL;
	Module_GetTunerString = NULL;
	Module_GetSignalString = NULL;
	Module_GetSyncLossCount = NULL;
	Module_GetRetuneCount = NULL;
	Signal_Detach();
	LeaveCriticalSection(&csSource);
	Unload = NULL;
	if (UnloadThis != NULL)
		UnloadThis();
	FreeLibrary(v->hSource);
	v->hSource = NULL;
}

// szString has 64 characters. Empty when the module has nothing to add. The BDA modules for TBS cards only have the
// name of the tuner, the SNR is more useful
void Source_GetMiscString(char * szString)
{
	char szMisc[256] = {0};			// more than the modules are told

	if (fLockReady)
	{
		EnterCriticalSection(&csSource);
		if (MayAskForSignal() && GetMiscString != NULL)
			GetMiscString(szMisc);
		else if (!fSuspended && !fTuning && Tuner_StreamReaderDevice() == STREAMREADER_6904SE)
			lstrcpy(szMisc, "TBS 6904SE: no signal data through StreamReader");
		else if (!fSuspended && !fTuning && Tuner_StreamReaderDevice() == STREAMREADER_UNKNOWN)
			lstrcpy(szMisc, "No signal data: the device may be a TBS 6904SE");
		LeaveCriticalSection(&csSource);
	}
	Signal_FormatSNR(szMisc);		// for StreamReader the same text, but from the same moment as the minimum below it
	lstrcpyn(szString, szMisc, 64);
}

// The "..." button of the source dialog. 2.8.57 took the functions from the source in use
// instead of the one that is selected in the list
// The BDA modules for TBS cards look for the lock only once, 200 ms after tuning. The driver often isn't
// ready by then although the data already arrives: no lock two times out of three on a TBS 6908, with 2.8.57
// as well. So wait for data without transport errors before giving up
//
// Without a lock these modules leave the tuner tuned and their filter graph running. So a signal that is too weak
// isn't an error any more: the program runs, shows the level and goes on by itself when the lock comes. The other
// modules may have closed everything, with them it's an error as before
#define LOCK_WAIT 2000				// ms
#define LOCK_PACKETS 200

// Another transponder that is too weak hasn't lost its lock. The same one again has, if it's still missing
static void CheckNewSignal()
{
	static char szLastSource[MAX_PATH];
	static int nLast[5];
	int nNow[5] = {v->ss.nFrequency, v->ss.nPolarity, v->ss.nSymbolRate, v->ss.nDiSEqCInput, v->ss.n22KHz};

	if (memcmp(nLast, nNow, sizeof(nLast)) != 0 || strcmp(szLastSource, v->szSourceName) != 0)
		Signal_StopAlarm();
	memcpy(nLast, nNow, sizeof(nLast));
	lstrcpyn(szLastSource, v->szSourceName, sizeof(szLastSource));
}

char * Source_GetError()
{
	return szTuneError;
}

int Source_TuneQuietly(char * szError, int nErrorSize)
{
	BOOL fQuietMode = v->ss.fQuietMode, fLocked;

	szTuneError[0] = '\0';
	fKeepErrors = TRUE;
	v->ss.fQuietMode = TRUE;
	fLocked = Tune();
	v->ss.fQuietMode = fQuietMode;
	fKeepErrors = FALSE;
	lstrcpyn(szError, szTuneError, nErrorSize);
	return fLocked ? TUNE_LOCKED : szTuneError[0] != '\0' ? TUNE_FAILED : TUNE_NOT_LOCKED;
}

int TuneSource(HWND hWnd)
{
	char szError[sizeof(szTuneError)];
	DWORD dwStart;
	int nResult;

	CheckNewSignal();
	if (!Tuner_IsTBSModule())
		return Tune() ? TUNE_LOCKED : TUNE_FAILED;

	nResult = Source_TuneQuietly(szError, sizeof(szError));
	if (nResult == TUNE_FAILED && !v->ss.fQuietMode)
		CenteredMessageBox(hWnd, szError, v->szSourceModuleDescription, MB_ICONEXCLAMATION);
	if (nResult != TUNE_NOT_LOCKED)
		return nResult;

	Sleep(100);						// what is left from before
	v->nSyncThread_GoodPackets = 0;
	dwStart = GetTickCount();
	while (GetTickCount() - dwStart < LOCK_WAIT)
	{
		Sleep(50);
		if (v->nSyncThread_GoodPackets >= LOCK_PACKETS)
		{
			char szTemp[128];

			wsprintf(szTemp, "TSReader: Data after %d ms - locked\n", GetTickCount() - dwStart);
			OutputDebugString(szTemp);
			return TUNE_LOCKED;
		}
	}
	return TUNE_NOT_LOCKED;
}

void Source_DisplayMultipleDevices(HWND hDlg, char * szModule)
{
	HMODULE hModule = LoadLibrary(szModule);
	BOOL (* ModuleInit)(PSOURCESTRUCT pss) = NULL;
	BOOL (* ModuleDeInit)() = NULL;
	BOOL (* DisplayMultipleDevices)(HWND hDlg, int nDeviceNumber) = NULL;
	td_GetDescription Description = NULL;

	if (hModule != NULL)
	{
		ModuleInit = (BOOL (*)(PSOURCESTRUCT))GetProcAddress(hModule, "TSReader_Init");
		ModuleDeInit = (BOOL (*)())GetProcAddress(hModule, "TSReader_DeInit");
		DisplayMultipleDevices = (BOOL (*)(HWND, int))GetProcAddress(hModule, "TSReader_DisplayMultipleDevices");
		Description = (td_GetDescription)GetProcAddress(hModule, "TSReader_GetDescription");
	}
	if (ModuleInit == NULL || ModuleDeInit == NULL || DisplayMultipleDevices == NULL)
		MessageBox(hDlg, DEVICES_NOT_SUPPORTED, gszAppName, MB_ICONINFORMATION);
	else if (hModule == v->hSource && !fClosed)
		MessageBox(hDlg, "The devices can't be listed while this source module is running.", gszAppName, MB_ICONINFORMATION);
	else
	{
		BOOL fOwn = hModule == v->hSource;
		DWORD dwCapabilities = 0;

		if (fOwn)
			Source_SetRestarting(TRUE);	// a TUNE command has to wait until the list is closed
		if (Description != NULL)
			Description(NULL, NULL, NULL, NULL, &dwCapabilities);
		if ((dwCapabilities & CAPABILITIES_LIST_WITHOUT_INIT) == 0)
			ModuleInit(&v->ss);
		DisplayMultipleDevices(hDlg, GetDlgItemInt(hDlg, IDC_SOURCE_DEVICE_NUMBER, NULL, FALSE));
		if ((dwCapabilities & CAPABILITIES_LIST_WITHOUT_INIT) == 0)
			ModuleDeInit();
		if (fOwn)
			Source_SetRestarting(FALSE);
	}
	if (hModule != NULL)
		FreeLibrary(hModule);
}

// What the Common Interface of the source gets when a channel is selected: the PMT itself with
// CAPABILITIES_CI_CAM_NEEDS_PMT, else a CA PMT. Returns the length
static BYTE * AddBytes(BYTE * p, BYTE * pEnd, BYTE * pData, int nLength)
{
	if (p == NULL || nLength > pEnd - p)
		return NULL;
	memcpy(p, pData, nLength);
	return p + nLength;
}

static BYTE * AddDescriptors(BYTE * p, BYTE * pEnd, BYTE * pData, int nLength)
{
	BYTE bLength[2];

	if (pData == NULL)
		nLength = 0;
	bLength[0] = 0xf0 | (nLength >> 8 & 0x0f);
	bLength[1] = nLength;
	p = AddBytes(p, pEnd, bLength, 2);
	return nLength > 0 ? AddBytes(p, pEnd, pData, nLength) : p;
}

int Source_GenerateCAMessage(BYTE * pBuffer, int nBufferLength, int nPMTIndex)
{
	BYTE * pEnd = pBuffer + (nBufferLength < 1024 ? nBufferLength : 1024) - 4;		// the CRC
	BYTE * p;
	BYTE b[10];
	int nESIndex, nLength;
	DWORD dwCRC;

	if ((v->dwSourceCapabilities & CAPABILITIES_CI_CAM_NEEDS_PMT) == 0)
		return GenerateCAPMT(pBuffer, nBufferLength, nPMTIndex);

	b[0] = 0x02;
	b[1] = b[2] = 0;				// the section length, below
	b[3] = v->pat.pmt[nPMTIndex].nProgramNumber >> 8;
	b[4] = v->pat.pmt[nPMTIndex].nProgramNumber;
	b[5] = 0xc3;					// version 1, current
	b[6] = b[7] = 0;
	b[8] = 0xe0 | (v->pat.pmt[nPMTIndex].nPCRPID >> 8 & 0x1f);
	b[9] = v->pat.pmt[nPMTIndex].nPCRPID;
	p = AddBytes(pBuffer, pEnd, b, 10);
	p = AddDescriptors(p, pEnd, v->pat.pmt[nPMTIndex].pProgramInfo, v->pat.pmt[nPMTIndex].nProgramInfoLength);
	for (nESIndex = 0; nESIndex < MAX_ESLIST_ENTRIES && v->pat.pmt[nPMTIndex].es[nESIndex].nESPID != 0; nESIndex++)
	{
		b[0] = v->pat.pmt[nPMTIndex].es[nESIndex].nStreamType;
		b[1] = 0xe0 | (v->pat.pmt[nPMTIndex].es[nESIndex].nESPID >> 8 & 0x1f);
		b[2] = v->pat.pmt[nPMTIndex].es[nESIndex].nESPID;
		p = AddBytes(p, pEnd, b, 3);
		p = AddDescriptors(p, pEnd, v->pat.pmt[nPMTIndex].es[nESIndex].pDescriptors, v->pat.pmt[nPMTIndex].es[nESIndex].nDescriptorsLength);
	}
	if (p == NULL)
		return 0;					// too long for a section
	nLength = p - pBuffer + 1;		// with the CRC, without the first three bytes
	pBuffer[1] = 0xb0 | (nLength >> 8 & 0x0f);
	pBuffer[2] = nLength;
	dwCRC = SourceHelper_CRC_Calc(pBuffer, p - pBuffer);
	*p++ = (BYTE)(dwCRC >> 24);
	*p++ = (BYTE)(dwCRC >> 16);
	*p++ = (BYTE)(dwCRC >> 8);
	*p++ = (BYTE)dwCRC;
	return p - pBuffer;
}
