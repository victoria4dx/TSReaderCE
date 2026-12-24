// player_ce.c - finding and starting mpv, for the live video and for thumbnails (TSReader CE)
#ifndef LITE

#include <windows.h>
#include <stdio.h>
#include "player_ce.h"

static HANDLE hJob;							// the players end with TSReader

BOOL Player_Find(char * szPath, int nSize)
{
	static char * szFiles[] = {"mpv\\mpv.exe", "mpv.exe"};
	char szFolder[MAX_PATH] = {0};
	char * pFile;
	int i;

	GetModuleFileName(NULL, szFolder, sizeof(szFolder) - 1);
	pFile = strrchr(szFolder, '\\');
	if (pFile != NULL)
		pFile[1] = '\0';
	for (i = 0; i < 2; i++)
	{
		_snprintf(szPath, nSize - 1, "%s%s", szFolder, szFiles[i]);
		szPath[nSize - 1] = '\0';
		if (GetFileAttributes(szPath) != INVALID_FILE_ATTRIBUTES)
			return TRUE;
	}
	return SearchPath(NULL, "mpv.exe", NULL, nSize, szPath, NULL) > 0;
}

// The environment for the player. Windows enlarges the window of TSReader on screens with a scale of more than 100 %, but not
// what mpv draws in it, so the video would be in the wrong place. This makes Windows treat both in the same way
static WCHAR * MakeEnvironment()
{
	static WCHAR szLayer[] = L"__COMPAT_LAYER=DPIUNAWARE";
	WCHAR * pCurrent = GetEnvironmentStringsW();
	WCHAR * pEnd = pCurrent;
	WCHAR * pNew;
	int nLength;

	if (pCurrent == NULL)
		return NULL;
	while (*pEnd)
		pEnd += lstrlenW(pEnd) + 1;
	nLength = (int)(pEnd - pCurrent);
	pNew = LocalAlloc(LPTR, (nLength + sizeof(szLayer) / sizeof(WCHAR) + 1) * sizeof(WCHAR));
	if (pNew != NULL)
	{
		WCHAR * pOutput = pNew;

		if (!IsProcessDPIAware())
		{
			lstrcpyW(pOutput, szLayer);
			pOutput += lstrlenW(szLayer) + 1;
		}
		for (pEnd = pCurrent; *pEnd; pEnd += lstrlenW(pEnd) + 1)
		{
			if (_wcsnicmp(pEnd, L"__COMPAT_LAYER=", 15) == 0)
				continue;
			lstrcpyW(pOutput, pEnd);
			pOutput += lstrlenW(pEnd) + 1;
		}
	}
	FreeEnvironmentStringsW(pCurrent);
	return pNew;
}

HANDLE Player_Start(WCHAR * szCommand, HANDLE hInput, HANDLE hOutput, DWORD dwPriorityClass)
{
	SECURITY_ATTRIBUTES sa = {sizeof(sa), NULL, TRUE};
	STARTUPINFOEXW si;
	PROCESS_INFORMATION pi = {0};
	WCHAR * pEnvironment;
	HANDLE hNull;
	HANDLE hInherit[3];
	SIZE_T nListSize = 0;
	BOOL fOK = FALSE;

	hNull = CreateFile("NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);

	// Only these handles go to the player, not the ones of recordings and pipes
	hInherit[0] = hInput;
	hInherit[1] = hNull;
	hInherit[2] = hOutput;
	memset(&si, 0, sizeof(si));
	si.StartupInfo.cb = sizeof(si);
	si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
	si.StartupInfo.hStdInput = hInput;
	si.StartupInfo.hStdOutput = (hOutput != NULL) ? hOutput : hNull;
	si.StartupInfo.hStdError = hNull;
	InitializeProcThreadAttributeList(NULL, 1, 0, &nListSize);
	si.lpAttributeList = LocalAlloc(LPTR, nListSize);
	pEnvironment = MakeEnvironment();
	if (si.lpAttributeList != NULL && InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &nListSize))
	{
		if (UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, hInherit,
			                          (hOutput != NULL ? 3 : 2) * sizeof(HANDLE), NULL, NULL))
			fOK = CreateProcessW(NULL, szCommand, NULL, NULL, TRUE,
				                 CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT | dwPriorityClass,
				                 pEnvironment, NULL, &si.StartupInfo, &pi);
		DeleteProcThreadAttributeList(si.lpAttributeList);
	}
	LocalFree(si.lpAttributeList);
	LocalFree(pEnvironment);
	CloseHandle(hNull);
	if (!fOK)
		return NULL;

	// The player ends with TSReader, however that ends
	if (hJob == NULL)
	{
		JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {0};
		HANDLE hNew = CreateJobObject(NULL, NULL);

		limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
		SetInformationJobObject(hNew, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
		if (InterlockedCompareExchangePointer(&hJob, hNew, NULL) != NULL)
			CloseHandle(hNew);
	}
	AssignProcessToJobObject(hJob, pi.hProcess);
	ResumeThread(pi.hThread);
	CloseHandle(pi.hThread);
	return pi.hProcess;
}

#endif LITE
