// instances.c - profiles and running TSReaders: finding, watching, starting and closing them (TSReader CE)
#include <winsock2.h>
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <shlwapi.h>
#include "remote.h"

#define WINDOW_CLASS L"TSReaderMain"		// ".<name>" behind it for a profile
#define MAX_PROFILES 256					// as in the profile browser
#define MAX_INSTANCES 32
#define SCAN_INTERVAL 1000
#define RETRY_INTERVAL 5000					// for an instance that doesn't let the host in
#define FIRST_STATUS_TIMEOUT 3000			// how long the list waits for the first status of a new instance
#define START_TIMEOUT 40000
#define EXIT_TIMEOUT 40000					// TSReader answers after it has ended the recordings. With many files or a slow disk that takes a while
#define CLOSE_TIMEOUT 60000

typedef struct tagPROFILE
{
	WCHAR szName[256];						// empty: the default profile
	WCHAR szModule[MAX_PATH];				// file name without the folder
	WCHAR szCommandLine[260];
	int nIndex;								// number of the tuner in the module
	char szTuning[64];
} PROFILE;

// ---- profiles, only read from the registry

static DWORD GetNumber(HKEY hKey, const WCHAR * szValue, DWORD dwDefault)
{
	DWORD dwValue, dwSize = sizeof(dwValue);

	return RegGetValueW(hKey, NULL, szValue, RRF_RT_REG_DWORD, NULL, &dwValue, &dwSize) == ERROR_SUCCESS ? dwValue : dwDefault;
}

static BOOL ContainsOneOf(const WCHAR * szText, const WCHAR * const * pszWords, int nWords)
{
	int i;

	for (i = 0; i < nWords; i++)
		if (StrStrIW(szText, pszWords[i]) != NULL)
			return TRUE;
	return FALSE;
}

// Files and networks: many instances can use such a module at the same time
static BOOL IsTuner(const WCHAR * szModule)
{
	static const WCHAR * const szOther[] = {L"_File", L"_UDP", L"_RTP", L"_HRTP", L"_IPv6", L"_HTTP", L"_TCP", L"_SRT", L"_IPTV", L"_SampleSource"};

	return szModule[0] != L'\0' && !ContainsOneOf(szModule, szOther, _countof(szOther));
}

static void GetTuning(HKEY hKey, PROFILE * pProfile)
{
	static const WCHAR * const szTerrestrial[] = {L"DVBT", L"DVBC", L"ISDB", L"QAM", L"ATSC", L"VSB", L"HDHomeRun", L"Airwavz", L"TTBudgetT", L"TTBudgetC", L"TTUSB20T", L"TTUSB20C"};
	int nFrequency = GetNumber(hKey, L"LastFrequency", 0), nSymbolRate = GetNumber(hKey, L"LastSymbolRate", 0);
	int nPolarity = GetNumber(hKey, L"LastPolarity", 0);

	pProfile->szTuning[0] = '\0';
	if (!IsTuner(pProfile->szModule) || nFrequency <= 0)
		return;
	if (ContainsOneOf(pProfile->szModule, szTerrestrial, _countof(szTerrestrial)))
		sprintf(pProfile->szTuning, "%d kHz", nFrequency);
	else
		sprintf(pProfile->szTuning, "%d %s %d", nFrequency, nPolarity == 1 ? "H" : nPolarity == 0 ? "V" : "-", nSymbolRate);
}

// What the profile browser shows of the path
static const WCHAR * GetSource(const PROFILE * p)
{
	const WCHAR * sz = wcsstr(p->szModule, L"TSReader_");

	return sz != NULL ? sz : L"";
}

// The columns of the profile browser that can be sorted
static int Compare(const PROFILE * p1, const PROFILE * p2, int nColumn)
{
	const WCHAR * sz1 = L"";
	const WCHAR * sz2 = L"";

	switch (nColumn)
	{
	case 0:
		sz1 = p1->szName[0] ? p1->szName : L"Default";
		sz2 = p2->szName[0] ? p2->szName : L"Default";
		break;
	case 1:
		sz1 = GetSource(p1);
		sz2 = GetSource(p2);
		break;
	case 4:
		sz1 = p1->szCommandLine;
		sz2 = p2->szCommandLine;
		break;
	}
	return lstrcmpW(sz1, sz2);
}

// In the order of the profile browser. Free it with free()
static PROFILE * LoadProfiles(int * pnCount)
{
	PROFILE * pProfiles = malloc(MAX_PROFILES * sizeof(PROFILE));
	WCHAR szKey[256], szFound[256];
	HKEY hKeyAll, hKey;
	DWORD dwIndex;
	int nCount = 0, nColumn = 0, i, j;
	BOOL fAscending = FALSE;

	*pnCount = 0;
	if (pProfiles == NULL)
		return NULL;
	if (RegOpenKeyExW(HKEY_CURRENT_USER, options.szRegistry, 0, KEY_READ, &hKeyAll) != ERROR_SUCCESS)
		return pProfiles;
	if (RegOpenKeyExW(hKeyAll, L"TSReader\\Profiles", 0, KEY_READ, &hKey) == ERROR_SUCCESS)
	{
		nColumn = GetNumber(hKey, L"SortColumn", 0);
		fAscending = GetNumber(hKey, L"ColumnAscending", 0) == TRUE;
		RegCloseKey(hKey);
	}
	for (dwIndex = 0; nCount < MAX_PROFILES; dwIndex++)
	{
		PROFILE * pProfile = &pProfiles[nCount];
		PROFILE newProfile;
		WCHAR szSource[MAX_PATH];
		DWORD dwLength = 256, dwSize;
		LONG lResult = RegEnumKeyExW(hKeyAll, dwIndex, szFound, &dwLength, NULL, NULL, NULL, NULL);

		if (lResult != ERROR_SUCCESS)
			break;
		if (wcscmp(szFound, L"TSReader") != 0 && wcsncmp(szFound, L"TSReader-", 9) != 0)
			continue;
		_snwprintf(szKey, 255, L"%s", szFound);
		szKey[255] = L'\0';
		if (RegOpenKeyExW(hKeyAll, szKey, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
			continue;
		memset(pProfile, 0, sizeof(*pProfile));
		if (szFound[8] == L'-')
			lstrcpynW(pProfile->szName, szFound + 9, 256);
		dwSize = sizeof(szSource);
		if (RegGetValueW(hKey, NULL, L"SourceName", RRF_RT_REG_SZ, NULL, szSource, &dwSize) == ERROR_SUCCESS)
			lstrcpynW(pProfile->szModule, wcsrchr(szSource, L'\\') != NULL ? wcsrchr(szSource, L'\\') + 1 : szSource, MAX_PATH);
		dwSize = sizeof(pProfile->szCommandLine);
		if (RegGetValueW(hKey, NULL, L"ProfileCommandLine", RRF_RT_REG_SZ, NULL, pProfile->szCommandLine, &dwSize) != ERROR_SUCCESS)
			pProfile->szCommandLine[0] = L'\0';
		pProfile->nIndex = GetNumber(hKey, L"SourceIndex", 0);
		GetTuning(hKey, pProfile);
		RegCloseKey(hKey);
		// Equal ones keep their order, like in the list of the browser
		newProfile = *pProfile;
		for (i = nCount; i > 0; i--)
		{
			j = Compare(&pProfiles[i - 1], &newProfile, nColumn);
			if ((fAscending ? j : -j) <= 0)
				break;
			pProfiles[i] = pProfiles[i - 1];
		}
		pProfiles[i] = newProfile;
		nCount++;
	}
	RegCloseKey(hKeyAll);
	*pnCount = nCount;
	return pProfiles;
}

static PROFILE * FindProfile(PROFILE * pProfiles, int nCount, const char * szName)
{
	WCHAR szWide[256];
	int i;

	if (!FromUTF8(szName, szWide, 256))
		return NULL;
	for (i = 0; i < nCount; i++)
		if (_wcsicmp(pProfiles[i].szName, szWide) == 0)
			return &pProfiles[i];
	return NULL;
}

// ---- running instances

typedef struct tagINSTANCE
{
	DWORD dwProcess;						// 0: this place is free
	BOOL fPipe, fWindow;
	char szProfile[UTF8_NAME];
	char szState[32];
	BOOL fRecording;
	BOOL fKnown;							// there has been a status, or there won't be one
	ULONGLONG ullFound, ullRetry;
	HANDLE hThread, hStop;					// reads the status events
} INSTANCE;

static INSTANCE instance[MAX_INSTANCES];
static SRWLOCK csInstances = SRWLOCK_INIT;
static CONDITION_VARIABLE cvInstances = CONDITION_VARIABLE_INIT;	// after every look at the pipes
static BOOL fComplete;						// the list is up to date
static char * pListText;					// the last list, to notice a change
static volatile LONG lVersion;
static volatile BOOL fDemand;
static HANDLE hManager, hWake, hStopAll;

static BOOL IsSameName(const char * sz1, const char * sz2)
{
	WCHAR szWide1[256], szWide2[256];

	return FromUTF8(sz1, szWide1, 256) && FromUTF8(sz2, szWide2, 256) && _wcsicmp(szWide1, szWide2) == 0;
}

// The lock has to be held
static void WriteList(JSONWRITER * p, const char * szName)
{
	int i;

	JsonW_Array(p, szName);
	for (i = 0; i < MAX_INSTANCES; i++)
	{
		const INSTANCE * pInstance = &instance[i];

		if (pInstance->dwProcess == 0 || !pInstance->fKnown)
			continue;
		JsonW_Object(p, NULL);
		JsonW_Int(p, "instance", pInstance->dwProcess);
		JsonW_String(p, "profile", pInstance->szProfile);
		JsonW_String(p, "title", pInstance->szProfile[0] ? pInstance->szProfile : "Default");
		JsonW_String(p, "state", pInstance->szState);
		JsonW_Bool(p, "recording", pInstance->fRecording);
		JsonW_EndObject(p);
	}
	JsonW_EndArray(p);
}

static DWORD WINAPI WatchThread(void * pParameter)
{
	INSTANCE * pInstance = pParameter;		// this place isn't used for another one while the thread is running
	int nError;
	PIPECLIENT * pClient = PipeClient_Open(pInstance->dwProcess, pInstance->hStop, 5000, &nError);
	BOOL fEnded = FALSE;

	Log("Watching instance %u: %s", pInstance->dwProcess, pClient != NULL ? "ok" : "no access");
	while (pClient != NULL && !fEnded && WaitForSingleObject(pInstance->hStop, 0) != WAIT_OBJECT_0)
	{
		JSONVALUE * pEvent = PipeClient_Read(pClient, 10000, &fEnded);
		const JSONVALUE * pStatus = Json_Get(pEvent, "status");

		if (pStatus != NULL && pStatus->nType == JSON_OBJECT)
		{
			const char * szState = Json_GetString(pStatus, "state", "running");
			const char * szProfile = Json_GetString(pStatus, "profile", "");
			BOOL fRecording = Json_GetBool(Json_Get(pStatus, "recording"), "active", FALSE);

			AcquireSRWLockExclusive(&csInstances);
			if (!pInstance->fKnown || fRecording != pInstance->fRecording || strcmp(szState, pInstance->szState) != 0 || strcmp(szProfile, pInstance->szProfile) != 0)
			{
				lstrcpynA(pInstance->szState, szState, sizeof(pInstance->szState));
				lstrcpynA(pInstance->szProfile, szProfile, sizeof(pInstance->szProfile));
				pInstance->fRecording = fRecording;
				pInstance->fKnown = TRUE;
				SetEvent(hWake);
			}
			ReleaseSRWLockExclusive(&csInstances);
		}
		Json_Free(pEvent);
	}
	PipeClient_Close(pClient);
	if (pClient == NULL)
	{
		AcquireSRWLockExclusive(&csInstances);
		pInstance->ullRetry = GetTickCount64() + RETRY_INTERVAL;
		if (pInstance->fWindow)
			pInstance->fKnown = TRUE;		// it runs, that's all that can be said
		ReleaseSRWLockExclusive(&csInstances);
	}
	SetEvent(hWake);
	return 0;
}

typedef struct tagFOUND
{
	int nCount;
	struct
	{
		DWORD dwProcess;
		BOOL fPipe, fWindow;
		WCHAR szProfile[256];				// from the window
	} item[MAX_INSTANCES];
} FOUND;

static int AddFound(FOUND * pFound, DWORD dwProcess)
{
	int i;

	for (i = 0; i < pFound->nCount; i++)
		if (pFound->item[i].dwProcess == dwProcess)
			return i;
	if (dwProcess == 0 || i == MAX_INSTANCES)
		return -1;
	pFound->item[i].dwProcess = dwProcess;
	pFound->nCount++;
	return i;
}

static BOOL CALLBACK AddWindow(HWND hWnd, LPARAM lParam)
{
	WCHAR szClass[280];
	DWORD dwProcess = 0;
	int nPrefix = _countof(WINDOW_CLASS) - 1, i;

	if (GetClassNameW(hWnd, szClass, 280) == 0 || wcsncmp(szClass, WINDOW_CLASS, nPrefix) != 0 || (szClass[nPrefix] != L'\0' && szClass[nPrefix] != L'.'))
		return TRUE;
	GetWindowThreadProcessId(hWnd, &dwProcess);
	// A test only sees what belongs to it, not what is running on this PC
	if (options.szTest[0] && !Pipe_IsOurProgram(dwProcess))
		return TRUE;
	i = AddFound((FOUND *)lParam, dwProcess);
	if (i >= 0)
	{
		((FOUND *)lParam)->item[i].fWindow = TRUE;
		if (szClass[nPrefix] == L'.')
			lstrcpynW(((FOUND *)lParam)->item[i].szProfile, szClass + nPrefix + 1, 256);
	}
	return TRUE;
}

static void FindInstances(FOUND * pFound)
{
	WIN32_FIND_DATAW find;
	HANDLE hFind;

	memset(pFound, 0, sizeof(*pFound));
	hFind = FindFirstFileW(PIPE_NAME L"*", &find);
	if (hFind != INVALID_HANDLE_VALUE)
	{
		do
		{
			WCHAR szExpected[64];
			DWORD dwProcess;
			int i;

			// There is one entry for every connection of the pipe
			dwProcess = wcslen(find.cFileName) > 11 ? wcstoul(find.cFileName + 11, NULL, 10) : 0;
			_snwprintf(szExpected, 63, L"TSReaderCE-%u", dwProcess);
			szExpected[63] = L'\0';
			if (wcscmp(find.cFileName, szExpected) != 0 || (options.szTest[0] && !Pipe_IsOurProgram(dwProcess)))
				continue;
			i = AddFound(pFound, dwProcess);
			if (i >= 0)
				pFound->item[i].fPipe = TRUE;
		} while (FindNextFileW(hFind, &find));
		FindClose(hFind);
	}
	EnumWindows(AddWindow, (LPARAM)pFound);
}

// Has the process been running for more than ten seconds?
static BOOL IsOld(DWORD dwProcess)
{
	HANDLE hProcess = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, dwProcess);
	FILETIME ftCreated, ftOther, ftNow;
	BOOL fOK;

	if (hProcess == NULL)
		return FALSE;
	fOK = GetProcessTimes(hProcess, &ftCreated, &ftOther, &ftOther, &ftOther);
	CloseHandle(hProcess);
	GetSystemTimeAsFileTime(&ftNow);
	return fOK && ((ULONGLONG)ftNow.dwHighDateTime << 32 | ftNow.dwLowDateTime) - ((ULONGLONG)ftCreated.dwHighDateTime << 32 | ftCreated.dwLowDateTime) > 100000000;
}

// Waits for the thread, so without the lock
static void StopWatching(INSTANCE * pInstance)
{
	if (pInstance->hThread == NULL)
		return;
	SetEvent(pInstance->hStop);
	WaitForSingleObject(pInstance->hThread, INFINITE);
	CloseHandle(pInstance->hThread);
	CloseHandle(pInstance->hStop);
	pInstance->hThread = pInstance->hStop = NULL;
}

static void StartWatching(INSTANCE * pInstance)
{
	pInstance->hStop = CreateEventW(NULL, TRUE, FALSE, NULL);
	if (pInstance->hStop != NULL)
		pInstance->hThread = StartThread(WatchThread, pInstance);
	if (pInstance->hThread == NULL && pInstance->hStop != NULL)
	{
		CloseHandle(pInstance->hStop);
		pInstance->hStop = NULL;
	}
}

// Only the thread below changes which instances are in the table
static void Update(const FOUND * pFound)
{
	ULONGLONG ullNow = GetTickCount64();
	JSONWRITER w;
	char * pText;
	BOOL fAllKnown = TRUE, fChanged = FALSE;
	int i, j;

	for (i = 0; i < MAX_INSTANCES; i++)
	{
		INSTANCE * pInstance = &instance[i];

		if (pInstance->dwProcess == 0)
			continue;
		for (j = 0; j < pFound->nCount && pFound->item[j].dwProcess != pInstance->dwProcess; j++)
			;
		if (j == pFound->nCount)
		{
			StopWatching(pInstance);
			AcquireSRWLockExclusive(&csInstances);
			memset(pInstance, 0, sizeof(*pInstance));
			ReleaseSRWLockExclusive(&csInstances);
		}
	}
	for (j = 0; j < pFound->nCount; j++)
	{
		INSTANCE * pInstance = NULL;

		for (i = 0; i < MAX_INSTANCES; i++)
			if (instance[i].dwProcess == pFound->item[j].dwProcess)
				break;
		if (i == MAX_INSTANCES)
			for (i = 0; i < MAX_INSTANCES && instance[i].dwProcess != 0; i++)
				;
		if (i == MAX_INSTANCES)
			break;
		pInstance = &instance[i];
		AcquireSRWLockExclusive(&csInstances);
		if (pInstance->dwProcess == 0)
		{
			pInstance->dwProcess = pFound->item[j].dwProcess;
			pInstance->ullFound = ullNow;
			lstrcpyA(pInstance->szState, "running");
		}
		pInstance->fPipe = pFound->item[j].fPipe;
		pInstance->fWindow = pFound->item[j].fWindow;
		if (pInstance->fWindow && !pInstance->fKnown)
		{
			ToUTF8(pFound->item[j].szProfile, pInstance->szProfile, sizeof(pInstance->szProfile));
			// A version without remote control. Only at the start the window can be there before the pipe
			if (ullNow - pInstance->ullFound > FIRST_STATUS_TIMEOUT || (!pInstance->fPipe && IsOld(pInstance->dwProcess)))
				pInstance->fKnown = TRUE;
		}
		ReleaseSRWLockExclusive(&csInstances);
		if (pInstance->hThread != NULL && WaitForSingleObject(pInstance->hThread, 0) == WAIT_OBJECT_0)
			StopWatching(pInstance);
		if (pInstance->hThread == NULL && pInstance->fPipe && ullNow >= pInstance->ullRetry)
			StartWatching(pInstance);
		if (!pInstance->fKnown && ullNow - pInstance->ullFound <= FIRST_STATUS_TIMEOUT)
			fAllKnown = FALSE;
	}

	JsonW_Init(&w, MAX_ANSWER);
	AcquireSRWLockExclusive(&csInstances);
	WriteList(&w, NULL);
	pText = JsonW_Detach(&w, NULL);
	if (pText != NULL && (pListText == NULL || strcmp(pText, pListText) != 0))
	{
		fChanged = TRUE;
		free(pListText);
		pListText = pText;
		pText = NULL;
		InterlockedIncrement(&lVersion);
	}
	free(pText);
	fComplete = fAllKnown;
	ReleaseSRWLockExclusive(&csInstances);
	WakeAllConditionVariable(&cvInstances);
	if (fChanged)
		Server_InstancesChanged();
}

static DWORD WINAPI ManagerThread(void * pParameter)
{
	FOUND * pFound = malloc(sizeof(FOUND));
	HANDLE hWait[2];
	int i;

	UNREFERENCED_PARAMETER(pParameter);
	hWait[0] = hStopAll;
	hWait[1] = hWake;
	while (pFound != NULL)
	{
		if (fDemand)
		{
			FindInstances(pFound);
			Update(pFound);
		}
		else
		{
			// Nobody is connected, so nobody needs the threads
			AcquireSRWLockExclusive(&csInstances);
			fComplete = FALSE;
			ReleaseSRWLockExclusive(&csInstances);
			for (i = 0; i < MAX_INSTANCES; i++)
			{
				StopWatching(&instance[i]);
				AcquireSRWLockExclusive(&csInstances);
				memset(&instance[i], 0, sizeof(instance[i]));
				ReleaseSRWLockExclusive(&csInstances);
			}
		}
		if (WaitForMultipleObjects(2, hWait, FALSE, fDemand ? SCAN_INTERVAL : INFINITE) == WAIT_OBJECT_0)
			break;
	}
	free(pFound);
	for (i = 0; i < MAX_INSTANCES; i++)
		StopWatching(&instance[i]);
	return 0;
}

BOOL Instances_Start()
{
	if (hManager != NULL)
		return TRUE;
	if (hWake == NULL)
		hWake = CreateEventW(NULL, FALSE, FALSE, NULL);
	if (hStopAll == NULL)
		hStopAll = CreateEventW(NULL, TRUE, FALSE, NULL);
	if (hWake == NULL || hStopAll == NULL)
		return FALSE;
	ResetEvent(hStopAll);
	memset(instance, 0, sizeof(instance));
	fComplete = fDemand = FALSE;
	hManager = StartThread(ManagerThread, NULL);
	return hManager != NULL;
}

void Instances_Stop()
{
	if (hManager == NULL)
		return;
	SetEvent(hStopAll);						// also ends what Instances_Command() waits for
	WaitForSingleObject(hManager, INFINITE);
	CloseHandle(hManager);
	hManager = NULL;
}

void Instances_SetDemand(BOOL fNewDemand)
{
	if (fDemand != fNewDemand)
	{
		fDemand = fNewDemand;
		if (hWake != NULL)
			SetEvent(hWake);
	}
}

LONG Instances_GetVersion()
{
	return lVersion;
}

BOOL Instances_WriteList(JSONWRITER * p, const char * szName)
{
	BOOL fNow;

	AcquireSRWLockShared(&csInstances);
	fNow = fComplete;
	WriteList(p, szName);
	ReleaseSRWLockShared(&csInstances);
	return fNow;
}

// A copy of the table as it is now, not as it was at the last look. *pfComplete FALSE: there may be more than these, because the last device has
// just gone, the host ends or something takes too long
static int GetInstances(INSTANCE * pInstances, BOOL * pfComplete)
{
	ULONGLONG ullEnd = GetTickCount64() + FIRST_STATUS_TIMEOUT + 2 * SCAN_INTERVAL;
	int nCount = 0, i;

	AcquireSRWLockExclusive(&csInstances);
	fComplete = FALSE;
	SetEvent(hWake);
	while (!fComplete && GetTickCount64() < ullEnd && WaitForSingleObject(hStopAll, 0) != WAIT_OBJECT_0)
		SleepConditionVariableSRW(&cvInstances, &csInstances, 500, 0);
	for (i = 0; i < MAX_INSTANCES; i++)
		if (instance[i].dwProcess != 0 && instance[i].fKnown)
			pInstances[nCount++] = instance[i];
	*pfComplete = fComplete;
	ReleaseSRWLockExclusive(&csInstances);
	return nCount;
}

// ---- answers

void Answer_Begin(JSONWRITER * p, const JSONVALUE * pID, BOOL fOK)
{
	JsonW_Init(p, MAX_ANSWER);
	JsonW_Object(p, NULL);
	if (pID != NULL)
		JsonW_Value(p, "id", pID);
	JsonW_Bool(p, "ok", fOK);
}

void Answer_BeginError(JSONWRITER * p, const JSONVALUE * pID, const char * szError, const char * szMessage)
{
	Answer_Begin(p, pID, FALSE);
	JsonW_String(p, "error", szError);
	JsonW_String(p, "message", szMessage);
}

// ---- commands

#define NO_LIST "The PC doesn't know at the moment which TSReader programs are running. Try again."

typedef struct tagRESULT
{
	const char * szError;					// NULL: everything is fine
	char szMessage[256];
	DWORD dwInstances[MAX_INSTANCES];		// that are the reason of the error
	int nInstances;
	DWORD dwInstance;						// that was started
} RESULT;

static BOOL Fail(RESULT * pResult, const char * szError, const char * szMessage)
{
	pResult->szError = szError;
	lstrcpynA(pResult->szMessage, szMessage, sizeof(pResult->szMessage));
	return FALSE;
}

static void WriteProfiles(JSONWRITER * p)
{
	INSTANCE * pInstances = malloc(MAX_INSTANCES * sizeof(INSTANCE));
	int nProfiles, nInstances = 0, i, j;
	BOOL fAll;								// if not, those that are known count, as in the answer to `instances`
	PROFILE * pProfiles = LoadProfiles(&nProfiles);

	if (pInstances != NULL)
		nInstances = GetInstances(pInstances, &fAll);
	JsonW_Array(p, "profiles");
	for (i = 0; i < nProfiles; i++)
	{
		const PROFILE * pProfile = &pProfiles[i];
		char szName[UTF8_NAME];
		WCHAR szSource[MAX_PATH];

		if (!ToUTF8(pProfile->szName, szName, sizeof(szName)))
			continue;
		for (j = 0; j < nInstances && !IsSameName(pInstances[j].szProfile, szName); j++)
			;
		// As in the profile browser: without the prefix and the extension
		lstrcpynW(szSource, wcsncmp(pProfile->szModule, L"TSReader_", 9) == 0 ? pProfile->szModule + 9 : pProfile->szModule, MAX_PATH);
		if (wcsncmp(szSource, L"BDASource_", 10) == 0)
			memmove(szSource, szSource + 10, (wcslen(szSource + 10) + 1) * sizeof(WCHAR));
		if (wcsrchr(szSource, L'.') != NULL)
			*wcsrchr(szSource, L'.') = L'\0';
		JsonW_Object(p, NULL);
		JsonW_String(p, "name", szName);
		JsonW_String(p, "title", szName[0] ? szName : "Default");
		JsonW_StringW(p, "module", pProfile->szModule);
		JsonW_StringW(p, "source", szSource);
		JsonW_Int(p, "index", pProfile->nIndex);
		JsonW_String(p, "tuning", pProfile->szTuning);
		JsonW_Bool(p, "running", j < nInstances);
		if (j < nInstances)
			JsonW_Int(p, "instance", pInstances[j].dwProcess);
		JsonW_EndObject(p);
	}
	JsonW_EndArray(p);
	free(pProfiles);
	free(pInstances);
}

// Asks TSReader to end and waits for it. It is never ended by force: it may be writing a file or stopping the tuner
static BOOL CloseInstance(DWORD dwProcess, BOOL fForce, ULONGLONG ullEnd, RESULT * pResult)
{
	HANDLE hProcess = OpenProcess(SYNCHRONIZE, FALSE, dwProcess), hWait[2];
	PIPECLIENT * pClient;
	JSONVALUE * pAnswer;
	int nError;
	BOOL fEnded = FALSE, fOK = FALSE;
	DWORD dwWait;

	if (hProcess == NULL)
		return TRUE;						// it has ended in the meantime
	pClient = PipeClient_Open(dwProcess, hStopAll, 5000, &nError);
	if (pClient == NULL)
	{
		fOK = WaitForSingleObject(hProcess, 0) == WAIT_OBJECT_0;
		CloseHandle(hProcess);
		if (fOK)
			return TRUE;
		if (nError == PIPE_IS_BUSY)
			return Fail(pResult, "busy", "TSReader doesn't answer.");
		return Fail(pResult, "not_supported", "This TSReader can't be closed from here. Close it on the PC.");
	}
	pAnswer = PipeClient_Call(pClient, fForce ? "{\"id\":2,\"cmd\":\"exit\",\"force\":true}" : "{\"id\":2,\"cmd\":\"exit\",\"force\":false}", 2, EXIT_TIMEOUT, &fEnded);
	if (pAnswer != NULL && !Json_GetBool(pAnswer, "ok", FALSE))
	{
		static const char * const szKnown[] = {"recording", "busy", "not_allowed", "failed", "timeout"};
		const char * szError = Json_GetString(pAnswer, "error", "failed");
		int i;

		for (i = 0; i < _countof(szKnown) - 1 && strcmp(szError, szKnown[i]) != 0; i++)
			;
		if (i == _countof(szKnown) - 1)
			i = 3;
		Fail(pResult, szKnown[i], Json_GetString(pAnswer, "message", "TSReader couldn't be closed."));
		pResult->dwInstances[0] = dwProcess;
		pResult->nInstances = 1;
	}
	else if (pAnswer == NULL && !fEnded)
		Fail(pResult, "timeout", "TSReader doesn't answer.");
	else
	{
		ULONGLONG ullNow = GetTickCount64();

		ullEnd = min(ullEnd, ullNow + CLOSE_TIMEOUT);
		hWait[0] = hProcess;
		hWait[1] = hStopAll;
		dwWait = WaitForMultipleObjects(2, hWait, FALSE, ullEnd > ullNow ? (DWORD)(ullEnd - ullNow) : 0);
		fOK = dwWait == WAIT_OBJECT_0;
		if (!fOK)
			Fail(pResult, "timeout", "TSReader is still closing. There may be a question on the PC.");
	}
	Log("Closing instance %u: %s", dwProcess, fOK ? "ok" : pResult->szMessage);
	Json_Free(pAnswer);
	PipeClient_Close(pClient);
	CloseHandle(hProcess);
	return fOK;
}

static BOOL Close(const JSONVALUE * pRequest, RESULT * pResult)
{
	INSTANCE * pInstances;
	__int64 nInstance;
	int nInstances, i;
	BOOL fAll;

	if (!Json_GetInt(pRequest, "instance", 1, 0xffffffff, &nInstance))
		return Fail(pResult, "bad_request", "The number of the instance is missing.");
	pInstances = malloc(MAX_INSTANCES * sizeof(INSTANCE));
	if (pInstances == NULL)
		return Fail(pResult, "failed", "Not enough memory.");
	nInstances = GetInstances(pInstances, &fAll);
	for (i = 0; i < nInstances && pInstances[i].dwProcess != (DWORD)nInstance; i++)
		;
	free(pInstances);
	if (i >= nInstances)
		return fAll ? Fail(pResult, "not_running", "This TSReader isn't running any more.") : Fail(pResult, "timeout", NO_LIST);
	return CloseInstance((DWORD)nInstance, Json_GetBool(pRequest, "force", FALSE), GetTickCount64() + CLOSE_TIMEOUT, pResult);
}

// What is being started now, so that two apps don't start the same or use the same tuner
static struct
{
	BOOL fUsed;
	WCHAR szName[256];
	WCHAR szModule[MAX_PATH];
	int nIndex;
} starting[8];
static SRWLOCK csStarting = SRWLOCK_INIT;

static BOOL Launch(const PROFILE * pProfile, ULONGLONG ullEnd, RESULT * pResult)
{
	WCHAR szProgram[MAX_PATH + 32], szCommand[MAX_PATH + 1024];
	STARTUPINFOW si = {sizeof(si)};
	PROCESS_INFORMATION pi;
	HANDLE hWait[2];
	BOOL fReady = FALSE;

	_snwprintf(szProgram, MAX_PATH + 31, L"%sTSReaderPro.exe", szProgramFolder);
	szProgram[MAX_PATH + 31] = L'\0';
	if (pProfile->szName[0])
		_snwprintf(szCommand, _countof(szCommand) - 1, L"\"%s\" -L \"%s\"%s%s -remote", szProgram, pProfile->szName,
			       pProfile->szCommandLine[0] ? L" " : L"", pProfile->szCommandLine);
	else
		_snwprintf(szCommand, _countof(szCommand) - 1, L"\"%s\"%s%s -remote", szProgram, pProfile->szCommandLine[0] ? L" " : L"", pProfile->szCommandLine);
	szCommand[_countof(szCommand) - 1] = L'\0';
	if (!CreateProcessW(szProgram, szCommand, NULL, NULL, FALSE, CREATE_DEFAULT_ERROR_MODE, NULL, szProgramFolder, &si, &pi))
	{
		Log("CreateProcess: error %u", GetLastError());
		return Fail(pResult, "failed", "TSReader couldn't be started. Is TSReaderPro.exe in the same folder as this program?");
	}
	CloseHandle(pi.hThread);
	pResult->dwInstance = pi.dwProcessId;
	Log("Started instance %u", pi.dwProcessId);
	hWait[0] = pi.hProcess;
	hWait[1] = hStopAll;
	while (!fReady && pResult->szError == NULL)
	{
		DWORD dwWait = WaitForMultipleObjects(2, hWait, FALSE, 200);
		PIPECLIENT * pClient;
		JSONVALUE * pAnswer;
		BOOL fEnded = FALSE;
		int nError;

		if (dwWait == WAIT_OBJECT_0)
		{
			Fail(pResult, "failed", "TSReader has ended while it was starting.");
			break;
		}
		if (dwWait == WAIT_OBJECT_0 + 1 || GetTickCount64() >= ullEnd)
		{
			Fail(pResult, "timeout", "TSReader is still starting. There may be a question on the PC.");
			break;
		}
		pClient = PipeClient_Open(pi.dwProcessId, hStopAll, 1000, &nError);
		if (pClient == NULL && nError == PIPE_NOT_TRUSTED)
			Fail(pResult, "failed", "TSReader was started, but it can't be reached.");
		while (pClient != NULL && !fReady && !fEnded && GetTickCount64() < ullEnd)
		{
			pAnswer = PipeClient_Call(pClient, "{\"id\":2,\"cmd\":\"status\"}", 2, 2000, &fEnded);
			fReady = Json_GetBool(pAnswer, "ok", FALSE) && strcmp(Json_GetString(Json_Get(pAnswer, "status"), "state", "starting"), "starting") != 0;
			Json_Free(pAnswer);
			if (!fReady && WaitForMultipleObjects(2, hWait, FALSE, 200) != WAIT_TIMEOUT)
				break;						// the loop outside looks what it was
		}
		PipeClient_Close(pClient);
	}
	CloseHandle(pi.hProcess);
	return fReady;
}

static BOOL IsSameTuner(const WCHAR * szModule, int nIndex, const PROFILE * pProfile)
{
	return IsTuner(szModule) && nIndex == pProfile->nIndex && _wcsicmp(szModule, pProfile->szModule) == 0;
}

static BOOL Start(const JSONVALUE * pRequest, PROFILE * pProfiles, int nProfiles, INSTANCE * pInstances, RESULT * pResult)
{
	ULONGLONG ullEnd = GetTickCount64() + START_TIMEOUT;
	const char * szName = Json_GetString(pRequest, "profile", NULL);
	const JSONVALUE * pClose = Json_Get(pRequest, "close");
	const JSONVALUE * pValue;
	const PROFILE * pProfile;
	DWORD dwClose[MAX_INSTANCES];
	BOOL fForce = Json_GetBool(pRequest, "force", FALSE), fOK = TRUE;
	int nClose = 0, nInstances = 0, nPlace = -1, i, j;

	if (szName == NULL || (pClose != NULL && pClose->nType != JSON_ARRAY && pClose->nType != JSON_NULL))
		return Fail(pResult, "bad_request", "The profile is missing.");
	pProfile = FindProfile(pProfiles, nProfiles, szName);
	if (pProfile == NULL)
		return Fail(pResult, "bad_request", "There is no profile with this name on the PC.");
	if (wcschr(pProfile->szName, L'"') != NULL)
		return Fail(pResult, "not_supported", "A profile with a quotation mark in its name can't be started from here.");

	while (nPlace < 0)
	{
		BOOL fWait = FALSE, fAll;

		nInstances = GetInstances(pInstances, &fAll);
		for (i = 0; i < nInstances; i++)
			if (IsSameName(pInstances[i].szProfile, szName))
			{
				pResult->dwInstance = pInstances[i].dwProcess;
				return TRUE;
			}
		if (!fAll)
			return Fail(pResult, "timeout", NO_LIST);		// it may be running, or use the same tuner
		AcquireSRWLockExclusive(&csStarting);
		for (i = 0; i < _countof(starting); i++)
		{
			if (!starting[i].fUsed)
				nPlace = i;
			else if (_wcsicmp(starting[i].szName, pProfile->szName) == 0)
				fWait = TRUE;				// for the result of the other one
			else if (IsSameTuner(starting[i].szModule, starting[i].nIndex, pProfile))
				Fail(pResult, "busy", "Another device is starting TSReader with this tuner.");
		}
		if (fWait || pResult->szError != NULL)
			nPlace = -1;
		else if (nPlace < 0)
			Fail(pResult, "busy", "Several other profiles are being started.");
		else
		{
			starting[nPlace].fUsed = TRUE;
			lstrcpyW(starting[nPlace].szName, pProfile->szName);
			lstrcpyW(starting[nPlace].szModule, pProfile->szModule);
			starting[nPlace].nIndex = pProfile->nIndex;
		}
		ReleaseSRWLockExclusive(&csStarting);
		if (pResult->szError != NULL)
			return FALSE;
		if (fWait && (GetTickCount64() >= ullEnd || WaitForSingleObject(hStopAll, 500) == WAIT_OBJECT_0))
			return Fail(pResult, "timeout", "TSReader is still starting.");
	}

	// Which ones have to end, and who else has the tuner?
	for (pValue = pClose != NULL && pClose->nType == JSON_ARRAY ? pClose->u.pFirst : NULL; pValue != NULL; pValue = pValue->pNext)
	{
		__int64 nProcess;

		if (!Json_ValueToInt(pValue, 1, 0xffffffff, &nProcess))
		{
			fOK = Fail(pResult, "bad_request", "The list of what has to be closed isn't valid.");
			break;
		}
		for (i = 0; i < nInstances && pInstances[i].dwProcess != (DWORD)nProcess; i++)
			;
		for (j = 0; j < nClose && dwClose[j] != (DWORD)nProcess; j++)
			;
		if (i == nInstances || j < nClose)
			continue;						// it isn't running any more, or is in the list twice
		dwClose[nClose++] = (DWORD)nProcess;
		if (pInstances[i].fRecording && !fForce)
		{
			pResult->dwInstances[pResult->nInstances++] = (DWORD)nProcess;
			fOK = Fail(pResult, "recording", "TSReader is recording. Closing it would end the recording.");
		}
	}
	if (fOK)
	{
		for (i = 0; i < nInstances; i++)
		{
			const PROFILE * pOther = FindProfile(pProfiles, nProfiles, pInstances[i].szProfile);

			for (j = 0; j < nClose && dwClose[j] != pInstances[i].dwProcess; j++)
				;
			if (j == nClose && pOther != NULL && IsSameTuner(pOther->szModule, pOther->nIndex, pProfile))
				pResult->dwInstances[pResult->nInstances++] = pInstances[i].dwProcess;
		}
		if (pResult->nInstances > 0)
			fOK = Fail(pResult, "tuner_in_use", "Another TSReader is using this tuner.");
	}
	for (i = 0; i < nClose && fOK; i++)
		fOK = CloseInstance(dwClose[i], fForce, GetTickCount64() + CLOSE_TIMEOUT, pResult);
	if (fOK && nClose > 0)
	{
		Sleep(500);							// the driver needs a moment until the tuner can be opened again
		ullEnd = GetTickCount64() + START_TIMEOUT;
	}
	if (fOK)
		fOK = Launch(pProfile, ullEnd, pResult);
	AcquireSRWLockExclusive(&csStarting);
	starting[nPlace].fUsed = FALSE;
	ReleaseSRWLockExclusive(&csStarting);
	SetEvent(hWake);
	return fOK;
}

char * Instances_Command(const JSONVALUE * pRequest, int * pnLength)
{
	const JSONVALUE * pID = Json_Get(pRequest, "id");
	const char * szCommand = Json_GetString(pRequest, "cmd", "");
	RESULT result = {0};
	JSONWRITER w;
	int i;

	if (strcmp(szCommand, "profiles") == 0)
	{
		Answer_Begin(&w, pID, TRUE);
		WriteProfiles(&w);
	}
	else if (strcmp(szCommand, "instances") == 0)
	{
		INSTANCE * pInstances = malloc(MAX_INSTANCES * sizeof(INSTANCE));
		BOOL fAll;

		if (pInstances != NULL)
			GetInstances(pInstances, &fAll);	// waits until the list is complete
		free(pInstances);
		Answer_Begin(&w, pID, TRUE);
		Instances_WriteList(&w, "instances");
	}
	else
	{
		BOOL fOK;

		if (strcmp(szCommand, "start") == 0)
		{
			INSTANCE * pInstances = malloc(MAX_INSTANCES * sizeof(INSTANCE));
			int nProfiles;
			PROFILE * pProfiles = LoadProfiles(&nProfiles);

			if (pInstances != NULL && pProfiles != NULL)
				fOK = Start(pRequest, pProfiles, nProfiles, pInstances, &result);
			else
				fOK = Fail(&result, "failed", "Not enough memory.");
			free(pInstances);
			free(pProfiles);
		}
		else
			fOK = Close(pRequest, &result);
		if (fOK)
			Answer_Begin(&w, pID, TRUE);
		else
		{
			Answer_BeginError(&w, pID, result.szError, result.szMessage);
			if (result.nInstances > 0)
			{
				JsonW_Array(&w, "instances");
				for (i = 0; i < result.nInstances; i++)
					JsonW_Int(&w, NULL, result.dwInstances[i]);
				JsonW_EndArray(&w);
			}
		}
		if (result.dwInstance != 0)
			JsonW_Int(&w, "instance", result.dwInstance);
	}
	JsonW_EndObject(&w);
	return JsonW_Detach(&w, pnLength);
}
