// switches_257.c - command line switches ported from TSReader 2.8.57
#ifndef LITE
#include <windows.h>
#include <commctrl.h>
#include <wininet.h>
#include <stdio.h>
#include <stdlib.h>
#include "TSReader.h"
#include "resource.h"
#include "util.h"
#include "charting_257.h"
#include "cs_257.h"
#include "switches_257.h"

extern PVARIABLES v;
extern char gszAppName[];
extern char gszKeyName[64];

BOOL CaptionLogStart(char * szFilename);

SWITCHES257 sw;

void Switches_Init()
{
	memset(&sw, 0, sizeof(sw));
	sw.nSDTPID = 0x0011;
	sw.dwPMTTimeout = DEFAULT_PMT_TIMEOUT;
	sw.dPCRLimit = DEFAULT_PCR_LIMIT;
}

// ------------------------------------------------------------------------------------
// Parser

static int Wrong(char * szText)
{
	MessageBox(NULL, szText, gszAppName, MB_ICONSTOP);
	return -1;
}

static char * SkipSpaces(char * sz)
{
	while (*sz == ' ')
		sz++;
	return sz;
}

// The next word or "quoted text". FALSE if there is none, the closing quote is missing or it doesn't fit
BOOL Switches_NextArgument(char ** pszCmdLine, char * szOut, int nSize)
{
	char * sz = SkipSpaces(*pszCmdLine);
	char * szEnd;

	szOut[0] = '\0';
	if (*sz == '"')
	{
		szEnd = strchr(++sz, '"');
		if (szEnd == NULL)
			return FALSE;
	}
	else
		szEnd = sz + strcspn(sz, " ");
	if (szEnd == sz || szEnd - sz >= nSize)
		return FALSE;
	memcpy(szOut, sz, szEnd - sz);
	szOut[szEnd - sz] = '\0';
	*pszCmdLine = SkipSpaces(*szEnd == '"' ? szEnd + 1 : szEnd);
	return TRUE;
}

// Decimal, or hexadecimal with 0x
static BOOL NextNumber(char ** pszCmdLine, int * nValue)
{
	char szNumber[32], * szEnd;

	if (!Switches_NextArgument(pszCmdLine, szNumber, sizeof(szNumber)))
		return FALSE;
	*nValue = (int)strtol(szNumber, &szEnd, strnicmp(szNumber, "0x", 2) == 0 ? 16 : 10);
	return szEnd != szNumber && *szEnd == '\0';
}

static BOOL NextPID(char ** pszCmdLine, int * nPID)
{
	return NextNumber(pszCmdLine, nPID) && *nPID >= 0 && *nPID < 0x1fff;
}

// A text file with a hexadecimal PID in each line. Returns their number, -1 if it can't be read
int Switches_LoadPIDFile(char * szFile, int * nPIDs, int nMaximum)
{
	FILE * pFile = fopen(szFile, "r");
	char szLine[256];
	int nCount = 0, nPID;

	if (pFile == NULL)
		return -1;
	while (nCount < nMaximum && fgets(szLine, sizeof(szLine), pFile) != NULL)
	{
		if (sscanf(szLine, "%x", &nPID) == 1 && nPID >= 0 && nPID < 0x2000)
			nPIDs[nCount++] = nPID;
	}
	fclose(pFile);
	return nCount;
}

// The -3 dialog: records one program of a source all day
typedef struct _tagSingleChannel
{
	DWORD dwVirtualChannel, dwProgram;
	char szName[32];
} SINGLECHANNEL;

static BOOL CALLBACK SingleChannelDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	SINGLECHANNEL * psc = (SINGLECHANNEL *)GetWindowLong(hDlg, GWL_USERDATA);

	switch(uMsg)
	{
	case WM_INITDIALOG:
		SetWindowLong(hDlg, GWL_USERDATA, lParam);
		psc = (SINGLECHANNEL *)lParam;
		SetDlgItemInt(hDlg, IDC_SINGLE_CHANNEL_VIRTUAL, psc->dwVirtualChannel, FALSE);
		SetDlgItemInt(hDlg, IDC_SINGLE_CHANNEL_PROGRAM, psc->dwProgram, FALSE);
		SendDlgItemMessage(hDlg, IDC_SINGLE_CHANNEL_NAME, EM_LIMITTEXT, sizeof(psc->szName) - 1, 0);
		SetDlgItemText(hDlg, IDC_SINGLE_CHANNEL_NAME, psc->szName);
		return TRUE;
	case WM_CLOSE:
		EndDialog(hDlg, FALSE);
		break;
	case WM_COMMAND:
		switch(LOWORD(wParam))
		{
		case IDOK:
			psc->dwVirtualChannel = GetDlgItemInt(hDlg, IDC_SINGLE_CHANNEL_VIRTUAL, NULL, FALSE);
			psc->dwProgram = GetDlgItemInt(hDlg, IDC_SINGLE_CHANNEL_PROGRAM, NULL, FALSE);
			GetDlgItemText(hDlg, IDC_SINGLE_CHANNEL_NAME, psc->szName, sizeof(psc->szName));
			CharUpper(psc->szName);
			if (psc->dwProgram == 0 || psc->szName[0] == '\0' || strpbrk(psc->szName, "\\/:*?\"<>|") != NULL)
				MessageBox(hDlg, "Please enter a program number and a channel name that can be used in a filename", gszAppName, MB_ICONSTOP);
			else
				EndDialog(hDlg, TRUE);
			break;
		case IDCANCEL:
			EndDialog(hDlg, FALSE);
			break;
		}
		break;
	}
	return FALSE;
}

static void SetArchiveValue(HKEY hKey, DWORD dwProgram, char * szName, DWORD dwType, void * pData)
{
	char szValue[64];

	wsprintf(szValue, "%05d_%s", dwProgram, szName);
	RegSetValueEx(hKey, szValue, 0, dwType, (BYTE *)pData, dwType == REG_SZ ? lstrlen((char *)pData) + 1 : sizeof(DWORD));
}

// FALSE when it was cancelled. Sets the program to record and what goes with it; *pszCmdLine gets the rest of the
// command line with the virtual channel behind it as the last parameter of the source
static BOOL SetupSingleChannel(char ** pszCmdLine)
{
	static char szCommandLine[2048];
	SINGLECHANNEL sc;
	char szKey[MAX_PATH], szValue[128];
	HKEY hKey;
	DWORD dwSize, dwType, dwZero = 0, dwOne = 1, i;

	memset(&sc, 0, sizeof(sc));
	lstrcpy(szKey, gszKeyName);
	if (lstrlen(v->szProfileName))
		wsprintf(szKey + lstrlen(szKey), "-%s", v->szProfileName);
	lstrcat(szKey, "\\Archive");
	if (RegCreateKeyEx(v->hRegistryRoot, szKey, 0, gszAppName, REG_OPTION_NON_VOLATILE, KEY_ALL_ACCESS, NULL, &hKey, NULL) != ERROR_SUCCESS)
		return FALSE;
	dwSize = sizeof(DWORD);
	RegQueryValueEx(hKey, "SingleChannelArchiveVirtualChannel", NULL, &dwType, (BYTE *)&sc.dwVirtualChannel, &dwSize);
	dwSize = sizeof(DWORD);
	RegQueryValueEx(hKey, "SingleChannelArchiveMPEGProgram", NULL, &dwType, (BYTE *)&sc.dwProgram, &dwSize);
	dwSize = sizeof(sc.szName) - 1;
	RegQueryValueEx(hKey, "SingleChannelArchiveName", NULL, &dwType, (BYTE *)sc.szName, &dwSize);

	if (DialogBoxParam(v->hInstance, MAKEINTRESOURCE(IDD_SINGLE_CHANNEL_ARCHIVE), NULL, SingleChannelDlgProc, (LPARAM)&sc) != TRUE)
	{
		RegCloseKey(hKey);
		return FALSE;
	}
	RegSetValueEx(hKey, "SingleChannelArchiveVirtualChannel", 0, REG_DWORD, (BYTE *)&sc.dwVirtualChannel, sizeof(DWORD));
	RegSetValueEx(hKey, "SingleChannelArchiveMPEGProgram", 0, REG_DWORD, (BYTE *)&sc.dwProgram, sizeof(DWORD));
	RegSetValueEx(hKey, "SingleChannelArchiveName", 0, REG_SZ, (BYTE *)sc.szName, lstrlen(sc.szName) + 1);

	// Only this program is recorded
	for (i = 0; ; i++)
	{
		dwSize = sizeof(szValue);
		if (RegEnumValue(hKey, i, szValue, &dwSize, NULL, &dwType, NULL, NULL) != ERROR_SUCCESS)
			break;
		if (dwType == REG_DWORD && lstrlen(szValue) == 13 && lstrcmp(szValue + 5, "_Enabled") == 0)
			RegSetValueEx(hKey, szValue, 0, REG_DWORD, (BYTE *)&dwZero, sizeof(DWORD));
	}
	SetArchiveValue(hKey, sc.dwProgram, "OutputLocation", REG_SZ, "d:\\");
	SetArchiveValue(hKey, sc.dwProgram, "ChannelName", REG_SZ, sc.szName);
	SetArchiveValue(hKey, sc.dwProgram, "Enabled", REG_DWORD, &dwOne);
	SetArchiveValue(hKey, sc.dwProgram, "AudioFiles", REG_DWORD, &dwZero);
	SetArchiveValue(hKey, sc.dwProgram, "EPGType", REG_DWORD, &dwZero);
	SetArchiveValue(hKey, sc.dwProgram, "EPGServer", REG_SZ, "");
	RegCloseKey(hKey);

	// Same as -F +3600 c:\epg\<name>.epg -nH
	_snprintf(sw.szScript, sizeof(sw.szScript) - 1, "c:\\epg\\%s.epg", sc.szName);
	sw.nScriptReload = 3600;
	sw.fScriptList = FALSE;
	sw.fArchiveHidesMain = v->fAutomaticRecordAll = TRUE;
	if (_snprintf(szCommandLine, sizeof(szCommandLine) - 1, "%s %d", *pszCmdLine, sc.dwVirtualChannel) > 0)
		*pszCmdLine = szCommandLine;
	return TRUE;
}

static int ParseTwoDashes(char ** pszCmdLine)
{
	char cSwitch = (*pszCmdLine)[2];
	char * sz = *pszCmdLine + strcspn(*pszCmdLine, " ");
	int n[4], i;

	switch(cSwitch)
	{
	case 'a':	// parse the packets even if they are marked as scrambled
		sw.fIgnoreScrambling = TRUE;
		break;
	case 'G':	// SDT PID
		if (!NextPID(&sz, &n[0]))
			return Wrong("Invalid --G switch. Usage is PID (0x prefix for hex)");
		sw.nSDTPID = n[0];
		break;
	case 'N':	// Stream Monitor position
		if (!NextNumber(&sz, &n[0]) || !NextNumber(&sz, &n[1]))
			return Wrong("--N switch requires x y parameters");
		sw.nMonitorX = n[0];
		sw.nMonitorY = n[1];
		break;
	case 'n':	// no Stream Monitor log
		sw.fNoMonitorLog = TRUE;
		break;
	case 'P':	// longest PCR interval, ms
		if (!NextNumber(&sz, &n[0]) || n[0] < 0)
			return Wrong("Invalid --P switch. Usage is milliseconds");
		sw.dPCRLimit = n[0] ? n[0] * 0.001 : DEFAULT_PCR_LIMIT;
		break;
	case 'p':	// main window position and size
		for (i = 0; i < 4; i++)
		{
			if (!NextNumber(&sz, &n[i]))
				return Wrong("--p switch requires x y width height parameters");
		}
		sw.nMainX = n[0];
		sw.nMainY = n[1];
		sw.nMainW = n[2];
		sw.nMainH = n[3];
		sw.fMainWindow = n[2] > 0 && n[3] > 0;
		break;
	case 'T':	// PMT timeout, ms
		if (!NextNumber(&sz, &n[0]) || n[0] <= 0)
			return Wrong("Invalid --T switch. Usage is milliseconds");
		sw.dwPMTTimeout = n[0];
		break;
	case 't':	// tuner in the Stream Monitor log
		v->fStreamMonitorLogTuner = TRUE;
		break;
	case 'v':	// video/audio timing log
		if (!NextNumber(&sz, &sw.nTimingProgram))
			return Wrong("Invalid --v parameters (--v program filename)");
		if (!Switches_NextArgument(&sz, sw.szTimingFile, sizeof(sw.szTimingFile)))
			return Wrong("Invalid --v filename");
		break;
	default:
		return 0;
	}
	*pszCmdLine = SkipSpaces(sz);
	return 1;
}

int Switches_Parse(char ** pszCmdLine)
{
	char cSwitch = (*pszCmdLine)[1];
	char cOption = cSwitch ? (*pszCmdLine)[2] : '\0';
	char * sz = *pszCmdLine + strcspn(*pszCmdLine, " ");
	char szTemp[MAX_PATH];
	int nValue;

	switch(cSwitch)
	{
	case '-':
		return ParseTwoDashes(pszCmdLine);
	case '2':	// let the PC sleep
		v->fAllowPCSleep = TRUE;
		break;
	case '3':	// single channel archive
		sz = SkipSpaces(sz);
		if (!SetupSingleChannel(&sz))
			return -1;
		break;
	case '6':	// control server output to the debugger
		sw.fControlServerDebug = TRUE;
		break;
	case '7':	// started by another program: [h] window value
		if (!Switches_NextArgument(&sz, szTemp, sizeof(szTemp)))
			return Wrong("Invalid -7 parameters");
		if (lstrcmp(szTemp, "h") == 0)
		{
			sw.fEmbeddedHidden = TRUE;
			if (!Switches_NextArgument(&sz, szTemp, sizeof(szTemp)))
				return Wrong("Invalid -7 parameters");
		}
		if (sscanf(szTemp, "%x", &nValue) != 1 || !NextNumber(&sz, &sw.nEmbedderValue))
			return Wrong("Invalid -7 parameters");
		sw.hWndEmbedder = (HWND)nValue;
		sw.fEmbedded = TRUE;
		v->ss.fQuietMode = v->fQuietFromCommandLine = TRUE;
		break;
	case '8':	// log the TS bit counter
		sw.fLogTSBitCounter = TRUE;
		break;
	case '9':	// the list of multicasts: UDPMulticast-n.lst
		if (*sz >= '0' && *sz <= '9')
			v->nMulticastList = *sz++ - '0';
		break;
	case 'f':	// forward automatically: the interface
		sz = SkipSpaces(sz);
		if (*sz != '+')
			return 0;
		sz++;
		if (!Switches_NextArgument(&sz, sw.szForwardAddress, sizeof(sw.szForwardAddress)))
			return Wrong("Invalid -f interface address");
		v->fAutomaticForwarding = TRUE;
		break;
	case 'F':	// control server script when the PMTs are parsed: [+seconds | *seconds] file
		sz = SkipSpaces(sz);
		sw.fScriptList = *sz == '*';
		sw.nScriptReload = 0;
		if (*sz == '+' || *sz == '*')
		{
			sz++;
			if (!NextNumber(&sz, &sw.nScriptReload) || sw.nScriptReload < 0)
				return Wrong("Invalid -F {+reload} filename");
		}
		if (!Switches_NextArgument(&sz, sw.szScript, sizeof(sw.szScript)))
			return Wrong("Invalid -F {+reload} filename");
		break;
	case 'G':	// PAT PID
		if (!NextPID(&sz, &sw.nPATPID))
			return Wrong("Invalid -G switch. Usage is PID (0x prefix for hex)");
		v->nPMTPID = sw.nPATPID;	// the first table to wait for; a restarted source sets it again
		break;
	case 'j':	// caption decoder: [+options file] program
		sz = SkipSpaces(sz);
		if (*sz == '+')
		{
			sz++;
			if (!Switches_NextArgument(&sz, szTemp, sizeof(szTemp)) || sscanf(szTemp, "%x", &sw.nCaptionOptions) != 1)
				return Wrong("Invalid -j+ option");
			if (!Switches_NextArgument(&sz, sw.szCaptionFile, sizeof(sw.szCaptionFile)))
				return Wrong("Invalid -j+ filename");
			sw.fCaptionLog = TRUE;
		}
		if (!NextNumber(&sz, &sw.nCaptionProgram))
			return Wrong("Invalid -j program number");
		sw.fCaptions = TRUE;
		break;
	case 'M':	// start with the main window hidden
		if (cOption != 'h')
			return 0;
		sw.fStartHidden = TRUE;
		break;
	case 'n':	// record all programs with the main window hidden
		if (cOption != 'H')
			return 0;
		v->fAutomaticRecordAll = sw.fArchiveHidesMain = TRUE;
		break;
	case 'N':
		if (cOption == '-')			// only the Stream Monitor
			sw.fMonitorOnly = TRUE;
		else if (cOption == '+')	// with its log file
		{
			sz = *pszCmdLine + 3;
			if (!Switches_NextArgument(&sz, v->szStreamMonitorLogFile, sizeof(v->szStreamMonitorLogFile)))
				return Wrong("Invalid -N+ filename");
		}
		else
			return 0;
		v->fAutomaticStreamMonitor = TRUE;
		break;
	case 'y':	// delay of the automatic export; a negative one isn't restarted by new tables
		if (!NextNumber(&sz, &nValue))
			return Wrong("Invalid -y delay");
		sw.fExportDelayFixed = nValue < 0;
		v->nAutoExportDelay = abs(nValue);
		break;
	default:
		return 0;
	}
	*pszCmdLine = SkipSpaces(sz);
	return 1;
}

// ------------------------------------------------------------------------------------
// Things to do once the PMTs are parsed

void Switches_PMTComplete()
{
	sw.fPMTComplete = TRUE;
}

static BOOL SelectProgram(int nProgram)
{
	int i;

	for (i = 0; i < MAX_PAT_ENTRIES; i++)
	{
		if (v->pat.pmt[i].nPMTPID && v->pat.pmt[i].nProgramNumber == nProgram && v->pat.pmt[i].hPMTTreeItem != NULL)
		{
			HWND hWndTV = GetDlgItem(v->hDlgSIParser, IDC_SI_TREE);

			TreeView_SelectItem(hWndTV, v->pat.pmt[i].hPMTTreeItem);
			TreeView_SelectSetFirstVisible(hWndTV, v->pat.pmt[i].hPMTTreeItem);
			return v->nSelectedProgram == i;
		}
	}
	return FALSE;
}

// The time in the first line, "XMLTV DATE yyyymmddhhmm". Empty if it doesn't have one
static void GetScriptDate(char * szFile, char * szDate)
{
	static char szHeader[] = {"XMLTV DATE "};
	FILE * pFile = fopen(szFile, "r");
	char szLine[128] = {0};

	szDate[0] = '\0';
	if (pFile == NULL)
		return;
	if (fgets(szLine, sizeof(szLine), pFile) != NULL && strncmp(szLine, szHeader, sizeof(szHeader) - 1) == 0)
	{
		lstrcpyn(szDate, szLine + sizeof(szHeader) - 1, 13);
		szDate[strspn(szDate, "0123456789")] = '\0';
	}
	fclose(pFile);
}

static BOOL DownloadScript(char * szURL, char * szFile)
{
	HINTERNET hInternet = InternetOpen("TSReader", INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
	HINTERNET hURL = NULL;
	FILE * pFile = NULL;
	char bData[4096];
	DWORD dwRead, dwStatus = 0, dwSize = sizeof(dwStatus);
	BOOL fOK = FALSE;

	if (hInternet != NULL)
		hURL = InternetOpenUrl(hInternet, szURL, NULL, 0, INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_NO_UI, 0);
	if (hURL != NULL && HttpQueryInfo(hURL, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &dwStatus, &dwSize, NULL) && dwStatus == 200)
		pFile = fopen(szFile, "wb");
	if (pFile != NULL)
	{
		while ((fOK = InternetReadFile(hURL, bData, sizeof(bData), &dwRead)) && dwRead)
			fwrite(bData, 1, dwRead, pFile);
		fclose(pFile);
	}
	if (hURL != NULL)
		InternetCloseHandle(hURL);
	if (hInternet != NULL)
		InternetCloseHandle(hInternet);
	return fOK;
}

// The newest script of a list, or the first one that is there if none has a date
static BOOL ChooseScript(char * szList, char * szScript)
{
	FILE * pFile = fopen(szList, "r");
	char szLine[1024], szTempFolder[MAX_PATH], szFile[MAX_PATH], szDate[16], szNewest[16] = {0};
	int nScripts = 0;
	BOOL fFound = FALSE;

	if (pFile == NULL)
		return FALSE;
	GetTempPath(sizeof(szTempFolder), szTempFolder);
	while (nScripts < MAX_SWITCH_SCRIPTS && fgets(szLine, sizeof(szLine), pFile) != NULL)
	{
		szLine[strcspn(szLine, "\r\n")] = '\0';
		if (szLine[0] == '\0')
			continue;
		nScripts++;
		if (strnicmp(szLine, "http:", 5) == 0)
		{
			if (_snprintf(szFile, sizeof(szFile), "%sTSReader%dScript%d.txt", szTempFolder, GetCurrentProcessId(), nScripts) < 0 ||
				!DownloadScript(szLine, szFile))
				continue;
		}
		else
			lstrcpyn(szFile, szLine, sizeof(szFile));
		if (GetFileAttributes(szFile) == INVALID_FILE_ATTRIBUTES)
			continue;
		GetScriptDate(szFile, szDate);
		if (!fFound || lstrcmp(szDate, szNewest) > 0)
		{
			lstrcpy(szScript, szFile);
			lstrcpy(szNewest, szDate);
			fFound = TRUE;
		}
	}
	fclose(pFile);
	return fFound;
}

// In a thread because of the downloads
static DWORD WINAPI StartScriptThread(LPVOID lpv)
{
	char szScript[MAX_PATH], szTemp[MAX_PATH + 64];
	BOOL fOK = TRUE;

	lstrcpy(szScript, sw.szScript);
	if (sw.fScriptList)
		fOK = ChooseScript(sw.szScript, szScript);
	if (fOK)
	{
		wsprintf(szTemp, "TSReader: Running control server script %s\n", szScript);
		OutputDebugString(szTemp);
		fOK = RunControlServerScript(szScript);		// Switches_ScriptDone follows when it is through
	}
	if (!fOK)
	{
		OutputDebugString("TSReader: Unable to run the -F control server script\n");
		UpdateMainStatusText("Unable to run the control server script");
		Switches_ScriptDone();
	}
	return 0;
}

static void StartScript()
{
	HANDLE hThread;
	DWORD dwThreadID;

	if (InterlockedExchange(&sw.lScriptRunning, TRUE))
		return;
	sw.nScriptCountdown = 0;
	hThread = CreateThread(NULL, 0, StartScriptThread, NULL, 0, &dwThreadID);
	if (hThread == NULL)
		sw.lScriptRunning = FALSE;
	else
		CloseHandle(hThread);
}

void Switches_ScriptDone()
{
	if (InterlockedExchange(&sw.lScriptRunning, FALSE))
		sw.nScriptCountdown = sw.nScriptReload;
}

void Switches_Timer(HWND hWnd)
{
	if (sw.fPMTComplete)
	{
		sw.fPMTComplete = FALSE;
		if (lstrlen(sw.szScript))
			StartScript();
		if (sw.fLogTSBitCounter)
		{
			sw.fLogTSBitCounter = FALSE;
			PostMessage(v->hWndMainWindow, WM_COMMAND, ID_EXPORT_LOGTSBITCOUNTER, 0);
		}
		if (sw.fCaptions)
		{
			sw.fCaptions = FALSE;
			if (SelectProgram(sw.nCaptionProgram))
				PostMessage(v->hWndMainWindow, WM_COMMAND, ID_VIEW_CLOSEDCAPTIONS, 0);
			else
			{
				sw.fCaptionLog = FALSE;
				UpdateMainStatusText("Closed captions: the program isn't in this multiplex");
			}
		}
		if (lstrlen(sw.szTimingFile))
		{
			if (!SelectProgram(sw.nTimingProgram) || TimingLog_Start(sw.szTimingFile) != TIMING_OK)
				UpdateMainStatusText("Unable to log the video/audio timing of the program");
			sw.szTimingFile[0] = '\0';
		}
	}
	if (sw.nScriptCountdown > 0 && --sw.nScriptCountdown == 0)
		StartScript();
}

void Switches_CaptionWindow()
{
	if (!sw.fCaptionLog)
		return;
	sw.fCaptionLog = FALSE;
	v->nCCDumpOptions = sw.nCaptionOptions;
	if (!CaptionLogStart(sw.szCaptionFile))
		UpdateMainStatusText("Unable to open the caption log file");
}

void Switches_MonitorClosed()
{
	if (!sw.fMonitorOnly)
		return;
	if (v->fStopping)		// the source restarts and the Stream Monitor comes back
		v->fAutomaticStreamMonitor = TRUE;
	else
		PostMessage(v->hWndMainWindow, WM_CLOSE, 0, 0);
}

void Switches_Exit()
{
	if (sw.fEmbedded && IsWindow(sw.hWndEmbedder))
		PostMessage(sw.hWndEmbedder, WM_USER + 1, sw.nEmbedderValue, 0);
}

// ------------------------------------------------------------------------------------
// Thumbnails in the XML export, for the program that started TSReader with -7

static char * EncodeBase64(BYTE * pData, int nLength, int * nOutput)
{
	static char szCharacters[] = {"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"};
	char * szOut, * sz;
	int i;

	*nOutput = (nLength + 2) / 3 * 4;
	szOut = sz = LocalAlloc(LMEM_FIXED, *nOutput + 1);
	if (szOut == NULL)
		return NULL;
	for (i = 0; i < nLength; i += 3)
	{
		DWORD dw = pData[i] << 16 | (i + 1 < nLength ? pData[i + 1] << 8 : 0) | (i + 2 < nLength ? pData[i + 2] : 0);

		*sz++ = szCharacters[dw >> 18];
		*sz++ = szCharacters[(dw >> 12) & 0x3f];
		*sz++ = i + 1 < nLength ? szCharacters[(dw >> 6) & 0x3f] : '=';
		*sz++ = i + 2 < nLength ? szCharacters[dw & 0x3f] : '=';
	}
	*sz = '\0';
	return szOut;
}

void Switches_ExportThumbnail(HANDLE hFile, int nPMTIndex, int nESIndex)
{
	ESLIST * pES = &v->pat.pmt[nPMTIndex].es[nESIndex];
	int nWidth = pES->nVideoWidth, nHeight = pES->nVideoHeight;
	int nStride = (nWidth * 3 + 3) & ~3;
	int nSize = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER) + nStride * nHeight;
	BITMAPFILEHEADER * pbf;
	BITMAPINFOHEADER * pbi;
	BYTE * pBitmap, * pRGB = pES->pRGBVideoFrame;
	char * szBase64;
	char szTemp[128];
	int x, y, nLength;
	DWORD dwWritten;

	if (!sw.fEmbedded || pRGB == NULL || nWidth <= 0 || nHeight <= 0 || nWidth > 8192 || nHeight > 8192)
		return;
	pBitmap = LocalAlloc(LPTR, nSize);
	if (pBitmap == NULL)
		return;
	pbf = (BITMAPFILEHEADER *)pBitmap;
	pbi = (BITMAPINFOHEADER *)(pbf + 1);
	pbf->bfType = 0x4d42;
	pbf->bfSize = nSize;
	pbf->bfOffBits = nSize - nStride * nHeight;
	pbi->biSize = sizeof(BITMAPINFOHEADER);
	pbi->biWidth = nWidth;
	pbi->biHeight = nHeight;
	pbi->biPlanes = 1;
	pbi->biBitCount = 24;
	for (y = 0; y < nHeight; y++)
	{
		BYTE * pIn = pRGB + (nHeight - 1 - y) * nWidth * 3;
		BYTE * pOut = pBitmap + pbf->bfOffBits + y * nStride;

		for (x = 0; x < nWidth; x++, pIn += 3, pOut += 3)
		{
			pOut[0] = pIn[2];
			pOut[1] = pIn[1];
			pOut[2] = pIn[0];
		}
	}
	szBase64 = EncodeBase64(pBitmap, nSize, &nLength);
	if (szBase64 != NULL)
	{
		wsprintf(szTemp, "    <THUMBNAIL-WIDTH>%d</THUMBNAIL-WIDTH>", nWidth);
		WriteHTMLLine(hFile, szTemp);
		wsprintf(szTemp, "    <THUMBNAIL-HEIGHT>%d</THUMBNAIL-HEIGHT>", nHeight);
		WriteHTMLLine(hFile, szTemp);
		wsprintf(szTemp, "    <THUMBNAIL-RAW-SIZE>%d</THUMBNAIL-RAW-SIZE>", nSize);
		WriteHTMLLine(hFile, szTemp);
		wsprintf(szTemp, "    <THUMBNAIL-SIZE>%d</THUMBNAIL-SIZE>", nLength);
		WriteHTMLLine(hFile, szTemp);
		WriteFile(hFile, "    <THUMBNAIL>", 15, &dwWritten, NULL);
		WriteFile(hFile, szBase64, nLength, &dwWritten, NULL);
		WriteHTMLLine(hFile, "</THUMBNAIL>");
		LocalFree(szBase64);
	}
	LocalFree(pBitmap);
}
#endif LITE
