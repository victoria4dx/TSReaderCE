// main.c - TSReaderRemote.exe: lets the Android app control TSReader on this PC (TSReader CE)
//
// Usage: TSReaderRemote.exe [-tray] [-show]
//   -tray      starts without showing the window, for the start with Windows
//   -show      shows the window, also of the one that is running already (this is what a start without anything does too)
//   -log file  writes down what happens in the connections
//   -local     only programs on this PC can connect, so the Windows firewall doesn't ask
//   -port n    instead of the port in the settings
// For tests, only together with -test:
//   -test key     uses HKEY_CURRENT_USER\Software\TSReaderPro\<key> for everything, also for the profiles. The name starts with RemoteTest or PortTest
//   -offscreen    windows where nobody sees them, no icon in the tray
//   -codetime n   seconds a pairing code is valid
//   -forget       deletes the certificate, its key and everything below the key of the test, and ends
#include <winsock2.h>
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "remote.h"

OPTIONS options;
WCHAR szProgramFolder[MAX_PATH];
static SRWLOCK csLog = SRWLOCK_INIT;

void Log(const char * szFormat, ...)
{
	char szText[512];
	SYSTEMTIME st;
	va_list arguments;
	FILE * pFile;

	if (options.szLog[0] == L'\0')
		return;
	va_start(arguments, szFormat);
	_vsnprintf(szText, sizeof(szText) - 1, szFormat, arguments);
	va_end(arguments);
	szText[sizeof(szText) - 1] = '\0';
	GetLocalTime(&st);
	AcquireSRWLockExclusive(&csLog);
	pFile = _wfopen(options.szLog, L"a");
	if (pFile != NULL)
	{
		fprintf(pFile, "%02u:%02u:%02u.%03u %s\n", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, szText);
		fclose(pFile);
	}
	ReleaseSRWLockExclusive(&csLog);
}

ULONGLONG GetUnixTime()
{
	FILETIME ft;

	GetSystemTimeAsFileTime(&ft);
	return ((ULONGLONG)ft.dwHighDateTime << 32 | ft.dwLowDateTime) / 10000000 - 11644473600ui64;
}

HANDLE StartThread(LPTHREAD_START_ROUTINE pFunction, void * pParameter)
{
	return CreateThread(NULL, THREAD_STACK, pFunction, pParameter, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
}

// FALSE if it doesn't fit. The output is a whole text in any case
BOOL ToUTF8(const WCHAR * szInput, char * szOutput, int nSize)
{
	if (WideCharToMultiByte(CP_UTF8, 0, szInput, -1, szOutput, nSize, NULL, NULL) > 0)
		return TRUE;
	szOutput[0] = '\0';
	return FALSE;
}

// The same, but what is too long is cut off
BOOL FromUTF8(const char * szInput, WCHAR * szOutput, int nSize)
{
	int nLength = MultiByteToWideChar(CP_UTF8, 0, szInput, -1, NULL, 0);
	WCHAR * szAll;

	szOutput[0] = L'\0';
	if (nLength > 0 && nLength <= nSize)
		return MultiByteToWideChar(CP_UTF8, 0, szInput, -1, szOutput, nSize) > 0;
	szAll = nLength > 0 ? LocalAlloc(LPTR, nLength * sizeof(WCHAR)) : NULL;
	if (szAll != NULL)
	{
		MultiByteToWideChar(CP_UTF8, 0, szInput, -1, szAll, nLength);
		lstrcpynW(szOutput, szAll, nSize);
		if (nSize > 1 && IS_HIGH_SURROGATE(szOutput[nSize - 2]))
			szOutput[nSize - 2] = L'\0';
		LocalFree(szAll);
	}
	return FALSE;
}

static BOOL IsTestName(const WCHAR * szName)
{
	const WCHAR * p;

	if (wcsncmp(szName, L"RemoteTest", 10) != 0 && wcsncmp(szName, L"PortTest", 8) != 0)
		return FALSE;
	for (p = szName; *p; p++)
		if (!((*p >= L'0' && *p <= L'9') || (*p >= L'A' && *p <= L'Z') || (*p >= L'a' && *p <= L'z')))
			return FALSE;
	return p - szName < 48;
}

// FALSE: something is wrong with the command line
static BOOL ReadOptions(BOOL * pfForget)
{
	int nArguments, i;
	WCHAR ** pszArgument = CommandLineToArgvW(GetCommandLineW(), &nArguments);
	BOOL fOK = pszArgument != NULL, fOnlyTest = FALSE;

	lstrcpyW(options.szRegistry, L"Software\\TSReaderPro");
	options.nCodeSeconds = 300;
	for (i = 1; i < nArguments && fOK; i++)
	{
		const WCHAR * szOption = pszArgument[i];
		const WCHAR * szValue = i + 1 < nArguments ? pszArgument[i + 1] : NULL;

		if (szOption[0] == L'/' || szOption[0] == L'-')
			szOption++;
		if (_wcsicmp(szOption, L"tray") == 0)
			options.fTray = TRUE;
		else if (_wcsicmp(szOption, L"show") == 0)
			options.fTray = FALSE;
		else if (_wcsicmp(szOption, L"local") == 0)
			options.fLocal = TRUE;
		else if (_wcsicmp(szOption, L"offscreen") == 0)
			options.fOffScreen = fOnlyTest = TRUE;
		else if (_wcsicmp(szOption, L"forget") == 0)
			*pfForget = fOnlyTest = TRUE;
		else if (szValue != NULL && _wcsicmp(szOption, L"port") == 0)
		{
			options.nPort = _wtoi(szValue);
			fOK = options.nPort > 0 && options.nPort < 65536;
			i++;
		}
		else if (szValue != NULL && _wcsicmp(szOption, L"codetime") == 0)
		{
			options.nCodeSeconds = _wtoi(szValue);
			fOK = options.nCodeSeconds > 0 && options.nCodeSeconds <= 300;
			fOnlyTest = TRUE;
			i++;
		}
		else if (szValue != NULL && _wcsicmp(szOption, L"log") == 0)
		{
			lstrcpynW(options.szLog, szValue, MAX_PATH);
			i++;
		}
		else if (szValue != NULL && _wcsicmp(szOption, L"test") == 0)
		{
			fOK = IsTestName(szValue);
			if (fOK)
			{
				lstrcpyW(options.szTest, szValue);
				_snwprintf(options.szRegistry, _countof(options.szRegistry) - 1, L"Software\\TSReaderPro\\%s", szValue);
			}
			i++;
		}
		else
			fOK = FALSE;
	}
	LocalFree(pszArgument);
	return fOK && (!fOnlyTest || options.szTest[0]);
}

// Another one is running already: it shows its window
static void ShowOther()
{
	HWND hWnd = NULL;
	DWORD dwProcess;
	int i;

	if (options.fTray)
		return;
	for (i = 0; i < 50 && hWnd == NULL; i++)
	{
		hWnd = FindWindowW(szWindowClass, NULL);
		if (hWnd == NULL)
			Sleep(100);				// it is just starting
	}
	if (hWnd != NULL)
	{
		GetWindowThreadProcessId(hWnd, &dwProcess);
		AllowSetForegroundWindow(dwProcess);
		PostMessageW(hWnd, uShowMessage, 0, 0);
	}
}

static void DeleteTest()
{
	Server_DeleteCertificate();
	RegDeleteTreeW(HKEY_CURRENT_USER, options.szRegistry);
}

int WINAPI wWinMain(_In_ HINSTANCE hInstance, _In_opt_ HINSTANCE hPrevInstance, _In_ LPWSTR szCommandLine, _In_ int nShow)
{
	INITCOMMONCONTROLSEX controls = {sizeof(controls), ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES};
	WCHAR szMutex[96];
	HANDLE hMutex;
	WSADATA wsa;
	MSG msg;
	BOOL fForget = FALSE;
	DWORD dwLength;

	UNREFERENCED_PARAMETER(hPrevInstance);
	UNREFERENCED_PARAMETER(szCommandLine);
	UNREFERENCED_PARAMETER(nShow);
	HeapSetInformation(NULL, HeapEnableTerminationOnCorruption, NULL, 0);
	SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
	SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);

	if (!ReadOptions(&fForget))
	{
		MessageBoxW(NULL, L"Usage: TSReaderRemote.exe [-tray] [-show] [-port number] [-local] [-log file]", L"TSReader Remote", MB_ICONINFORMATION);
		return 2;
	}
	dwLength = GetModuleFileNameW(NULL, szProgramFolder, MAX_PATH);
	if (dwLength == 0 || dwLength >= MAX_PATH || wcsrchr(szProgramFolder, L'\\') == NULL)
		return 1;
	wcsrchr(szProgramFolder, L'\\')[1] = L'\0';

	_snwprintf(szWindowClass, _countof(szWindowClass) - 1, L"TSReaderRemote%s%s", options.szTest[0] ? L"." : L"", options.szTest);
	uShowMessage = RegisterWindowMessageW(L"TSReaderRemote.Show");
	_snwprintf(szMutex, _countof(szMutex) - 1, L"Local\\%s", szWindowClass);
	szMutex[_countof(szMutex) - 1] = L'\0';
	hMutex = CreateMutexW(NULL, FALSE, szMutex);
	if (hMutex == NULL || GetLastError() == ERROR_ALREADY_EXISTS)
	{
		if (!fForget)
			ShowOther();
		if (hMutex != NULL)
			CloseHandle(hMutex);
		return fForget ? 1 : 0;
	}
	if (fForget)
	{
		DeleteTest();
		return 0;
	}

	if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
		return 1;
	InitCommonControlsEx(&controls);
	Devices_Load();
	if (!Window_Create(hInstance))
		return 1;
	while (GetMessageW(&msg, NULL, 0, 0) > 0)
	{
		if (Window_IsMessage(&msg))
			continue;
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}
	Server_Stop();
	Window_Destroy();
	WSACleanup();
	CloseHandle(hMutex);
	return 0;
}
