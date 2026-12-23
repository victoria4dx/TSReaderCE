// cs_257.c - Control Server commands ported from TSReader 2.8.57
//
// PASSWORD, SCRIPT, MENU, CAPTION, FORWARD, TIMESYNC, STREAMMONITOR, INFO VIDEO, sending exports
// over the connection, and File > Run Control Server script. The reply texts are those of 2.8.57.
#ifndef LITE
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include "TSReader.h"
#include "resource.h"
#include "util.h"
#include "cs_257.h"
#include "charting_257.h"
#include "monitor_257.h"
#include "forwarder_257.h"
#include "switches_257.h"

extern PVARIABLES v;
extern char gszAppName[];

void SetPCTimeToStreamTime(HWND hWnd);
extern SOCKET ControlBaseSocket;	// INVALID_SOCKET when the server isn't running

#define SCRIPT_DONE 0xff		// sent after every command in script mode

static BOOL fScriptMode;

void Reply(char * sz)
{
	SendControlResponse(sz, lstrlen(sz));
}

// Splits off the first word and makes it upper case. Returns the rest, NULL if there's none
static char * SplitCommand(char * szParameters)
{
	char * szRest = strchr(szParameters, ' ');

	if (szRest != NULL)
	{
		*szRest++ = '\0';
		while (*szRest == ' ')
			szRest++;
		if (*szRest == '\0')
			szRest = NULL;
	}
	strupr(szParameters);
	return szRest;
}

// Runs a menu item. It may bring up a dialog box, so don't wait for ever.
static void RunMenuItemWith(int nCommand, LPARAM lParam)
{
	DWORD_PTR dwResult;

	SendMessageTimeout(v->hWndMainWindow, WM_COMMAND, nCommand, lParam, SMTO_NORMAL, 5000, &dwResult);
}

static void RunMenuItem(int nCommand)
{
	RunMenuItemWith(nCommand, 0);
}

// Waits until *pf is fWanted, nTenths tenths of a second at most
static BOOL WaitForFlag(volatile BOOL * pf, BOOL fWanted, int nTenths)
{
	while ((*pf != 0) != fWanted && nTenths-- > 0)
		Sleep(100);
	return (*pf != 0) == fWanted;
}

// Called for every new connection
void CS__NewConnection()
{
	fScriptMode = FALSE;
	TimingLog_ConnectionClosed();
}

// Tells a script that the command is done
void CS__CommandDone()
{
	char c = (char)SCRIPT_DONE;

	if (fScriptMode)
		SendControlResponse(&c, 1);
}

void CS__Script(char * szParameters)
{
	fScriptMode = TRUE;
	Reply("xxx SCRIPT mode enabled\r\n");
}

BOOL CS__Password(char * szParameters)
{
	if (szParameters == NULL)
	{
		Reply("602 Password command not complete\r\n");
		return FALSE;
	}
	if (lstrcmp(szParameters, v->szControlServerPassword) != 0)
	{
		Sleep(1000);		// slows down guessing
		Reply("603 Incorrect Password\r\n");
		return FALSE;
	}
	Reply("342 Password accepted\r\n");
	return TRUE;
}

void CS__Menu(char * szParameters)
{
	int nCommand;

	if (szParameters == NULL)
	{
		Reply("5xx No parameters specified\r\n");
		return;
	}
	nCommand = atoi(szParameters);
	if (nCommand <= 0 || nCommand > 65535)
	{
		Reply("5xx MENU value incorrect\r\n");
		return;
	}
	RunMenuItem(nCommand);
	Reply("3xx MENU command sucessful\r\n");
}

void CS__TimeSync(char * szParameters)
{
	SetPCTimeToStreamTime(v->hWndMainWindow);
	Reply("341 Time sync completed\r\n");
}

// Waits for a second without any data
void CS__StallNoData(int nTimeout)
{
	int nQuiet = 0;

	while (nTimeout-- > 0 && nQuiet < 10)
	{
		EnterCriticalSection(&v->ss.csPIDCounter);
		nQuiet = v->ss.nLastSecondByteCounter == 0 ? nQuiet + 1 : 0;
		LeaveCriticalSection(&v->ss.csPIDCounter);
		Sleep(100);
	}
	Reply(nQuiet >= 10 ? "3xx No data situation detected\r\n" : "312 STALL command timed-out\r\n");
}

// The elapsed time of a recording
void FormatRecordingTime(char * szOutput)
{
	ULARGE_INTEGER ulNow;
	int nSeconds;

	GetSystemTimeAsFileTime((FILETIME *)&ulNow);
	if (v->lnRecordTime == 0)
	{
		lstrcpy(szOutput, "Not recording??");
		return;
	}
	nSeconds = (int)((ulNow.QuadPart - v->lnRecordTime) / 10000000);
	wsprintf(szOutput, "%03d:%02d:%02d", nSeconds / 3600, nSeconds / 60 % 60, nSeconds % 60);
}

// Sends an exported file over the connection and deletes it
void CS__SendExportFile(char * szFilename)
{
	HANDLE hFile;

	Reply("211 Start export data\r\n");
	hFile = CreateFile(szFilename, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if (hFile != INVALID_HANDLE_VALUE)
	{
		char cLast = '\n';
		char szBuffer[8192];
		DWORD dwRead;

		while (ReadFile(hFile, szBuffer, sizeof(szBuffer), &dwRead, NULL) && dwRead > 0)
		{
			char * p = szBuffer;

			cLast = szBuffer[dwRead - 1];
			while (dwRead > 0)
			{
				int nSent = SendControlResponse(p, dwRead);

				if (nSent <= 0)
					break;
				p += nSent;
				dwRead -= nSent;
			}
			if (dwRead > 0)
				break;		// the other end is gone
		}
		if (cLast != '\n')
			Reply("\r\n");
		CloseHandle(hFile);
	}
	DeleteFile(szFilename);
	Reply("212 Stop export data\r\n");
}

// Part of the thumbnail that is black, by the rule of 2.8.57: red, green and blue below 5
double GetBlackPercentage(int nPMTIndex, int nES)
{
	double dRetVal = 0.0;
	int i, nPixels, nBlack = 0;

	EnterCriticalSection(&v->csThumbnails);
	nPixels = v->pat.pmt[nPMTIndex].es[nES].nVideoWidth * v->pat.pmt[nPMTIndex].es[nES].nVideoHeight;
	if (v->pat.pmt[nPMTIndex].es[nES].pRGBVideoFrame != NULL && nPixels > 0)
	{
		BYTE * p = v->pat.pmt[nPMTIndex].es[nES].pRGBVideoFrame;

		for (i = 0; i < nPixels; i++, p += 3)
		{
			if (p[0] < 5 && p[1] < 5 && p[2] < 5)
				nBlack++;
		}
		dRetVal = nBlack * 100.0 / nPixels;
	}
	LeaveCriticalSection(&v->csThumbnails);
	return dRetVal;
}

void CS__InfoVideo()
{
	int nPMTIndex, nES;

	for (nPMTIndex = 0; nPMTIndex < MAX_PAT_ENTRIES && v->pat.pmt[nPMTIndex].nPMTPID; nPMTIndex++)
	{
		for (nES = 0; nES < MAX_ESLIST_ENTRIES && v->pat.pmt[nPMTIndex].es[nES].nESPID; nES++)
		{
			char szTemp[256];
			char * szType;
			int nWidth, nHeight;
			BOOL fInterlaced;
			void * pParsed = v->pat.pmt[nPMTIndex].es[nES].pParsedData;

			if (pParsed == NULL)
				continue;
			switch(v->pat.pmt[nPMTIndex].es[nES].nParseType)
			{
			case PARSE_ES_TYPE_MPEG2_VIDEO:
				{
					PPARSEDMPEGVIDEO pMPEG = pParsed;

					szType = "MPEG-2";
					nWidth = pMPEG->horizontal_size_value;
					nHeight = pMPEG->vertical_size_value;
					if (pMPEG->marker_bit2)
					{
						nWidth |= pMPEG->horizontal_size_extension << 12;
						nHeight |= pMPEG->vertical_size_extension << 12;
					}
					fInterlaced = pMPEG->progressive_sequence != 1;
				}
				break;
			case PARSE_ES_TYPE_H264_VIDEO:
				szType = "H.264";
				nWidth = ((PPARSEDH264VIDEO)pParsed)->horizontal_size_value;
				nHeight = ((PPARSEDH264VIDEO)pParsed)->vertical_size_value;
				fInterlaced = ((PPARSEDH264VIDEO)pParsed)->interlaced;
				break;
			case PARSE_ES_TYPE_H265_VIDEO:
				szType = "H.265";
				nWidth = ((PPARSEDH265VIDEO)pParsed)->horizontal_size_value;
				nHeight = ((PPARSEDH265VIDEO)pParsed)->vertical_size_value;
				fInterlaced = (((PPARSEDH265VIDEO)pParsed)->interlaced_progressive & 1) == 0;
				break;
			default:
				continue;
			}
			sprintf(szTemp, "208 Program %d %s %dx%d%s Black: %.3f%%\r\n", v->pat.pmt[nPMTIndex].nProgramNumber, szType,
					nWidth, nHeight, fInterlaced ? "i" : "p", GetBlackPercentage(nPMTIndex, nES));
			Reply(szTemp);
			break;			// one video stream for a program
		}
	}
	Reply("315 INFO complete\r\n");
}

BOOL IsProgramScrambled(int nPMTIndex)
{
	int nES;

	for (nES = 0; nES < MAX_ESLIST_ENTRIES && v->pat.pmt[nPMTIndex].es[nES].nESPID; nES++)
	{
		if (v->fPIDScrambled[v->pat.pmt[nPMTIndex].es[nES].nESPID & 0x1fff])
			return TRUE;
	}
	return FALSE;
}

#ifdef PRO
void CS__Caption(char * szParameters)
{
	char * szRest;

	if (szParameters == NULL)
	{
		Reply("568 No parameters specified\r\n");
		return;
	}
	szRest = SplitCommand(szParameters);
	if (lstrcmp(szParameters, "START") == 0)
	{
		if (v->nSelectedProgram == -1)
		{
			Reply("570 Select the program first\r\n");
			return;
		}
		RunMenuItem(ID_VIEW_CLOSEDCAPTIONS);
		Reply(v->nCaptionPID != -1 ? "330 Caption decoder started\r\n" : "571 Caption decoder not active\r\n");
	}
	else if (lstrcmp(szParameters, "STOP") == 0)
	{
		if (v->nCaptionPID == -1)
		{
			Reply("571 Caption decoder not active\r\n");
			return;
		}
		PostMessage(v->hWndCCDisplay, WM_CLOSE, 0, 0);
		Reply("331 Caption decoder closed\r\n");
	}
	else if (lstrcmp(szParameters, "LOG") == 0)
	{
		char * szFilename;
		int nOptions;

		if (v->nCaptionPID == -1)
		{
			Reply("572 Caption decoder not active\r\n");
			return;
		}
		if (szRest == NULL)
		{
			if (!v->fCCLogActive)
			{
				Reply("573 CAPTION LOG command missing parameters\r\n");
				return;
			}
			CaptionLogStop();
			Reply("333 Caption logging stopped\r\n");
			return;
		}
		szFilename = strchr(szRest, ' ');
		if (szFilename == NULL)
		{
			Reply("574 CAPTION LOG filename missing\r\n");
			return;
		}
		nOptions = atoi(szRest);
		if (nOptions == 0)
			Reply("575 CAPTION LOG options field zero - nothing to record\r\n");
		else if (v->fCCLogActive)
			Reply("576 CAPTION LOG already running - disable with CAPTION LOG with no other parameters\r\n");
		else
		{
			v->nCCDumpOptions = nOptions;
			if (CaptionLogStart(szFilename + 1))
				Reply("332 Caption logging enabled\r\n");
			else
				Reply("574 CAPTION LOG file can't be opened\r\n");
		}
	}
	else
		Reply("577 Unknown CAPTION command\r\n");
}

// FORWARD START|STOP module description
// The list of PIDs that are replaced or dropped; no PIDs: clears it
static void SetForwarderPIDFilter(char * szPIDs)
{
	BYTE bList[sizeof(v->bPIDForwarderDropList)] = {0};
	char * szPID;

	for (szPID = strtok(szPIDs != NULL ? szPIDs : "", " "); szPID != NULL; szPID = strtok(NULL, " "))
	{
		char * szEnd;
		int nPID = strnicmp(szPID, "0x", 2) == 0 ? strtol(szPID + 2, &szEnd, 16) : strtol(szPID, &szEnd, 10);

		if (*szEnd != '\0' || nPID < 0 || nPID > 0x1fff)
		{
			Reply("584 Invalid PID\r\n");
			return;
		}
		bList[nPID >> 3] |= 1 << (nPID & 7);
	}
	memcpy(v->bPIDForwarderDropList, bList, sizeof(bList));
	Reply("334 Forwarder PID filter list set\r\n");
}

// UDPFORWARD ON | OFF | PROGRAM number [destination] | MUX [destination] | STATUS
void CS__UDPForward(char * szParameters)
{
	char * szRest;
	HKEY hKey;
	DWORD dwEnabled;

	if (szParameters == NULL)
	{
		Reply("591 No parameters specified\r\n");
		return;
	}
	szRest = SplitCommand(szParameters);
	if (lstrcmp(szParameters, "ON") == 0 || lstrcmp(szParameters, "START") == 0)
	{
		if (v->fForwarderEnabled)
			Reply("592 UDP Forwarder already running\r\n");
		else
		{
			v->fAutomaticForwarding = TRUE;		// starts without the dialog
			if (v->nPMTPID == v->nNullPID || v->pat.hPATTreeItem != NULL)	// otherwise when the PMTs are complete
				PostMessage(v->hWndMainWindow, WM_COMMAND, ID_FORWARD_FORWARDTOUDP, 0);
			Reply("337 UDP Forwarder now active\r\n");
		}
	}
	else if (lstrcmp(szParameters, "OFF") == 0 || lstrcmp(szParameters, "STOP") == 0)
	{
		if (!v->fForwarderEnabled)
			Reply("593 UDP Forwarder not running\r\n");
		else
		{
			RunMenuItem(ID_FORWARD_FORWARDTOUDP);
			Reply("338 UDP Forwarder now inactive\r\n");
		}
	}
	else if (lstrcmp(szParameters, "PROGRAM") == 0)
	{
		char szValue[64];
		int nProgram = szRest != NULL ? atoi(szRest) : 0;
		char * szDestination = szRest != NULL ? strchr(szRest, ' ') : NULL;

		while (szDestination != NULL && *szDestination == ' ')
			szDestination++;
		if (szDestination != NULL && *szDestination == '\0')
			szDestination = NULL;
		if (nProgram < 1 || nProgram > 0xffff)
		{
			Reply("595 UDP Forwarder program number invalid\r\n");
			return;
		}
		if (szDestination != NULL && lstrlen(szDestination) >= MAX_PATH)
			szDestination[MAX_PATH - 1] = '\0';
		hKey = Forwarder_OpenKey(NULL);
		if (hKey == NULL)
		{
			Reply("596 UDP Forwarder program unable to open registry\r\n");
			return;
		}
		dwEnabled = szDestination != NULL;
		wsprintf(szValue, "%05d_Enabled", nProgram);
		RegSetValueEx(hKey, szValue, 0, REG_DWORD, (BYTE *)&dwEnabled, sizeof(dwEnabled));
		if (szDestination != NULL)
		{
			wsprintf(szValue, "%05d_Destination", nProgram);
			RegSetValueEx(hKey, szValue, 0, REG_SZ, (BYTE *)szDestination, lstrlen(szDestination) + 1);
		}
		RegCloseKey(hKey);
		if (v->fForwarderEnabled && !Forwarder_SetProgram(nProgram, szDestination))
			Reply(szDestination != NULL ? "600 Problem enabling the UDP forwarded program\r\n" : "601 Problem disabling the UDP forwarded program\r\n");
		else
			Reply("339 UDPFORWARD PROGRAM command completed\r\n");
	}
	else if (lstrcmp(szParameters, "MUX") == 0)
	{
		if (v->fForwarderEnabled)
		{
			Reply("597 UDP Forwarder must not be running before using this command\r\n");
			return;
		}
		hKey = Forwarder_OpenKey(NULL);
		if (hKey == NULL)
		{
			Reply("598 UDP Forwarder mux unable to open registry\r\n");
			return;
		}
		dwEnabled = szRest != NULL;
		RegSetValueEx(hKey, "MuxEnabled", 0, REG_DWORD, (BYTE *)&dwEnabled, sizeof(dwEnabled));
		if (szRest != NULL)
			RegSetValueEx(hKey, "MuxDestination", 0, REG_SZ, (BYTE *)szRest, lstrlen(szRest) + 1);
		RegCloseKey(hKey);
		Reply("340 UDPFORWARD MUX command completed\r\n");
	}
	else if (lstrcmp(szParameters, "STATUS") == 0)
	{
		int i;

		if (!v->fForwarderEnabled)
		{
			Reply("593 UDP Forwarder not running\r\n");
			return;
		}
		for (i = 0; i <= MAX_PAT_ENTRIES; i++)
		{
			char szText[512], szReply[600];

			if (Forwarder_Status(i, szText, sizeof(szText)))
			{
				wsprintf(szReply, "2xx %s\r\n", szText);
				Reply(szReply);
			}
		}
		Reply("343 UDPFORWARD STATUS command completed\r\n");
	}
	else
		Reply("599 Unrecognized UDPFORWARD sub-command\r\n");
}

void CS__Forward(char * szParameters)
{
	char * szModule;
	int nIndex;
	BOOL fStart;

	if (szParameters == NULL)
	{
		Reply("583 No parameters specified\r\n");
		return;
	}
	szModule = SplitCommand(szParameters);
	if (lstrcmp(szParameters, "PIDFILTER") == 0)
	{
		SetForwarderPIDFilter(szModule);
		return;
	}
	if (szModule == NULL)
	{
		Reply("584 Not enough parameters\r\n");
		return;
	}
	fStart = lstrcmp(szParameters, "START") == 0;
	if (!fStart && lstrcmp(szParameters, "STOP") != 0)
	{
		Reply("590 Unknown FORWARD command\r\n");
		return;
	}
	for (nIndex = 0; nIndex < v->fwd.nForwarderDLLCount; nIndex++)
	{
		char szDescription[512] = {0};

		if (v->fwd.functions[nIndex].Fwd_GetDescription != NULL)
		{
			v->fwd.functions[nIndex].Fwd_GetDescription(szDescription);
			if (lstrcmpi(szDescription, szModule) == 0)
				break;
		}
	}
	if (nIndex >= v->fwd.nForwarderDLLCount)
		Reply("585 Forwarder module not found\r\n");
	else if (v->fwd.fActive[nIndex] && fStart)
		Reply("586 Forwarder module already active\r\n");
	else if (!v->fwd.fActive[nIndex] && !fStart)
		Reply("588 Forwarder module already inactive\r\n");
	else
	{
		RunMenuItemWith(ID_FORWARD_DLL_BASE + nIndex, FORWARDER_COMMAND_QUIET);
		if (fStart)
			Reply(v->fwd.fActive[nIndex] ? "335 Forwarder module now active\r\n" : "587 Forwarder module didn't activate\r\n");
		else
			Reply(v->fwd.fActive[nIndex] ? "589 Forwarder module didn't deactivate\r\n" : "336 Forwarder module now inactive\r\n");
	}
}

void CS__StreamMonitor(char * szParameters)
{
	static char * szTests[MONITOR_COUNT] = {
		"1_1", "1_2", "1_3", "1_4", "1_5", "1_6", "1_7",
		"2_1", "2_2", "2_3", "2_4", "2_5", "2_6",
		"3_1", "3_2", "3_3", "3_4", "3_5", "3_6", "3_7", "3_8", "3_9", "3_10"};
	static int nErrorsSent;
	char szTemp[2048];
	int i;

	if (szParameters == NULL)
	{
		Reply("612 No parameters specified\r\n");
		return;
	}
	SplitCommand(szParameters);
	if (lstrcmp(szParameters, "START") == 0)
	{
		if (v->fMonitorRunning)
		{
			Reply("613 STREAMMONITOR already running\r\n");
			return;
		}
		nErrorsSent = 0;
		RunMenuItem(ID_VIEW_STREAMMONITOR);
		// It starts by itself when its window is activated, which doesn't happen when TSReader is in the background
		if (!WaitForFlag(&v->fMonitorRunning, TRUE, 10) && IsWindow(v->hDlgStreamMonitor))
			SendMessage(v->hDlgStreamMonitor, WM_COMMAND, IDOK, 0);
		Reply(v->fMonitorRunning ? "347 Stream Monitor started\r\n" : "614 STREAMMONITOR not running\r\n");
		return;
	}
	if (lstrcmp(szParameters, "STOP") != 0 && lstrcmp(szParameters, "STATUS") != 0 && lstrcmp(szParameters, "ERRORS") != 0)
	{
		Reply("615 Unknown STREAMMONITOR sub-command\r\n");
		return;
	}
	if (!v->fMonitorRunning)
	{
		Reply("614 STREAMMONITOR not running\r\n");
		return;
	}
	if (lstrcmp(szParameters, "STOP") == 0)
	{
		SendMessage(v->hDlgStreamMonitor, WM_CLOSE, 0, 0);
		Reply("348 Stream Monitor stopped\r\n");
	}
	else if (lstrcmp(szParameters, "STATUS") == 0)
	{
		for (i = 0; i < MONITOR_COUNT; i++)
		{
			char * szStatus = "n/a";

			switch(v->sm[i].nStatus)
			{
			case 1:	szStatus = "Green";		break;
			case 2:	szStatus = "Red";		break;
			case 3:	szStatus = "Yellow";	break;
			}
			wsprintf(szTemp, "%s %s\r\n", szTests[i], szStatus);
			Reply(szTemp);
		}
		Reply("349 Stream Monitor status complete\r\n");
	}
	else
	{
		// Only what wasn't sent before
		EnterCriticalSection(&v->csStreamMonitorLog);
		if (nErrorsSent > v->nStreamMonitorCurrent)
			nErrorsSent = 0;
		LeaveCriticalSection(&v->csStreamMonitorLog);
		do
		{
			STREAMMONITORLOG sml;
			SYSTEMTIME stLocal;
			char szDate[64], szTime[64], szText[MAX_ALARM_TEXT];
			BOOL fFound = FALSE;

			EnterCriticalSection(&v->csStreamMonitorLog);
			if (nErrorsSent < v->nStreamMonitorCurrent && v->sml != NULL)
			{
				sml = v->sml[nErrorsSent++];
				TranslateAlarmCode(szText, sml.nAlarmCode, sml.nAlarmSubcode, sml.szData);	// the data goes with the window
				fFound = TRUE;
			}
			LeaveCriticalSection(&v->csStreamMonitorLog);
			if (!fFound)
				break;
			SystemTimeToTzSpecificLocalTime(NULL, &sml.st, &stLocal);
			GetDateFormat(LOCALE_SYSTEM_DEFAULT, DATE_SHORTDATE, &stLocal, NULL, szDate, sizeof(szDate));
			GetTimeFormat(LOCALE_SYSTEM_DEFAULT, 0, &stLocal, NULL, szTime, sizeof(szTime));
			sprintf(szTemp, "%s %s: %s\r\n", szDate, szTime, szText);
			Reply(szTemp);
		} while (TRUE);
		Reply("350 Stream Monitor errors sent\r\n");
	}
}
#endif PRO

typedef struct _tagScriptRun
{
	SOCKET s;
	char szFilename[MAX_PATH];
} SCRIPTRUN, *PSCRIPTRUN;

// Sends a line and, if fWait, reads the replies until the command is done. FALSE when the connection is closed.
static BOOL SendScriptLine(SOCKET s, char * szLine, BOOL fWait)
{
	char szBuffer[1024];

	if (send(s, szLine, lstrlen(szLine), 0) <= 0 || send(s, "\r\n", 2, 0) <= 0)
		return FALSE;
	while (fWait)
	{
		int n = recv(s, szBuffer, sizeof(szBuffer), 0);

		if (n <= 0)
			return FALSE;
		if ((BYTE)szBuffer[n - 1] == SCRIPT_DONE)
			break;
	}
	return TRUE;
}

static DWORD WINAPI ScriptThread(LPVOID lpv)
{
	PSCRIPTRUN pRun = lpv;
	char szLine[4096];
	FILE * pFile = fopen(pRun->szFilename, "r");
	BOOL fOK = TRUE;

	if (pFile == NULL)
		OutputDebugString("TSReader: Unable to open the control server script\n");
	else
	{
		if (lstrlen(v->szControlServerPassword))
		{
			wsprintf(szLine, "PASSWORD %s", v->szControlServerPassword);
			fOK = SendScriptLine(pRun->s, szLine, FALSE);
		}
		if (fOK)
			fOK = SendScriptLine(pRun->s, "SCRIPT", TRUE);
		while (fOK && fgets(szLine, sizeof(szLine), pFile) != NULL)
		{
			char * szCommand = szLine + strspn(szLine, " \t");

			szCommand[strcspn(szCommand, "\r\n")] = '\0';
			if (*szCommand != '\0' && *szCommand != ';')		// ; starts a comment
				fOK = SendScriptLine(pRun->s, szCommand, TRUE);
		}
		if (fOK)
			SendScriptLine(pRun->s, "QUIT", FALSE);
		fclose(pFile);
	}
	closesocket(pRun->s);
	LocalFree(pRun);
	Switches_ScriptDone();
	return 0;
}

BOOL RunControlServerScript(char * szFilename)
{
	SOCKADDR_IN sin;
	PSCRIPTRUN pRun;
	HANDLE hThread;
	DWORD dwThreadID;

	if (ControlBaseSocket == INVALID_SOCKET)	// our server isn't running: another one could have the port
		return FALSE;
	pRun = LocalAlloc(LPTR, sizeof(SCRIPTRUN));
	if (pRun == NULL)
		return FALSE;
	lstrcpyn(pRun->szFilename, szFilename, sizeof(pRun->szFilename));
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_addr.s_addr = v->dwControlServerAddress ? v->dwControlServerAddress : inet_addr("127.0.0.1");
	sin.sin_port = htons((u_short)v->nControlServerPort);
	pRun->s = socket(AF_INET, SOCK_STREAM, 0);
	if (pRun->s != INVALID_SOCKET)
	{
		if (connect(pRun->s, (struct sockaddr *)&sin, sizeof(sin)) == 0)
		{
			hThread = CreateThread(NULL, 0, ScriptThread, pRun, 0, &dwThreadID);
			if (hThread != NULL)
			{
				CloseHandle(hThread);
				return TRUE;
			}
		}
		closesocket(pRun->s);
	}
	LocalFree(pRun);
	return FALSE;
}

void SelectControlServerScript(HWND hWnd)
{
	OPENFILENAME ofn;
	char szFilename[MAX_PATH] = {0};

	if (!v->fControlServerEnabled)
	{
		MessageBox(hWnd, "The Control Server is not enabled - it must be enabled before use this feature", gszAppName, MB_ICONSTOP);
		return;
	}
	memset(&ofn, 0, sizeof(ofn));
	ofn.lStructSize = sizeof(ofn);
	ofn.hwndOwner = hWnd;
	ofn.lpstrFile = szFilename;
	ofn.nMaxFile = sizeof(szFilename);
	ofn.lpstrFilter = "Text & EPG Files (*.txt, *.epg)\0*.txt;*.epg\0All Files (*.*)\0*.*\0\0";
	ofn.lpstrTitle = "Run Control Server Script";
	ofn.lpstrDefExt = "txt";
	ofn.Flags = OFN_HIDEREADONLY | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
	if (GetOpenFileName(&ofn) && !RunControlServerScript(szFilename))
		MessageBox(hWnd, "Unable to run control server script", gszAppName, MB_ICONSTOP);
}

// The timing log over the connection
void CS__Timing(char * szParameters)
{
	if (szParameters == NULL)
		Reply("616 No TIMING mode selected\r\n");
	else if (lstrcmpi(szParameters, "START") == 0)
	{
		if (v->nSelectedProgram == -1)
			Reply("507 No program selected\r\n");
		else if (TimingLog_Active())
			Reply("617 Video/Audio timing already active\r\n");
		else if (TimingChart_Active())
			Reply("618 Video/Audio charting already active\r\n");
		else if (TimingLog_Start(NULL) != TIMING_OK)
			Reply("621 No appropriate streams found in selected program\r\n");
		else
			Reply("351 Starting timing data\r\n");
	}
	else if (lstrcmpi(szParameters, "STOP") == 0)
	{
		if (!TimingLog_Active())
			Reply("619 Video/Audio timing not active\r\n");
		else
		{
			TimingLog_Stop();
			Reply("352 Timing data stopped\r\n");
		}
	}
	else
		Reply("620 Invalid TIMING sub-command\r\n");
}

// Sends a file as lines of 32 bytes in hexadecimal and a line with a dot
static BOOL SendHexFile(char * szFile)
{
	HANDLE hFile = CreateFile(szFile, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	BYTE bData[32];
	DWORD dwRead, i;

	if (hFile == INVALID_HANDLE_VALUE)
		return FALSE;
	while (ReadFile(hFile, bData, sizeof(bData), &dwRead, NULL) && dwRead)
	{
		char szLine[80];

		for (i = 0; i < dwRead; i++)
			wsprintf(szLine + i * 2, "%02x", bData[i]);
		lstrcat(szLine, "\r\n");
		if (SendControlResponse(szLine, lstrlen(szLine)) <= 0)
			break;
	}
	CloseHandle(hFile);
	Reply(".\r\n");
	return TRUE;
}

// GRAPH POINTS, SAVE and SEND. Returns FALSE if it's none of them.
BOOL CS__GraphCommand(char * szCommand, char * szArgument)
{
	BOOL fSend = lstrcmp(szCommand, "SEND") == 0;
	PGRAPHPNG pPNG;
	BOOL fOK;
	int i;

	if (lstrcmp(szCommand, "POINTS") == 0)
	{
		int nPoints = szArgument == NULL ? 0 : atoi(szArgument);

		if (nPoints < 2 || nPoints > 100000)
			Reply("538 No point count specified\r\n");
		else
		{
			v->nGraphHistoricalPoints = nPoints;
			Reply("321 Graph point count updated\r\n");
		}
		return TRUE;
	}
	if (!fSend && lstrcmp(szCommand, "SAVE") != 0)
		return FALSE;
	if (Charts_Count() == 0)
	{
		Reply("557 No graphs currently active\r\n");
		return TRUE;
	}
	if (!fSend && (szArgument == NULL || lstrlen(szArgument) == 0))
	{
		Reply("558 No output file specified\r\n");
		return TRUE;
	}
	pPNG = LocalAlloc(LPTR, sizeof(GRAPHPNG));
	if (pPNG == NULL)
		return TRUE;
	if (fSend)
	{
		char szTemp[32];

		GetTempPath(MAX_PATH - 32, pPNG->szFile);
		wsprintf(szTemp, "TSReaderChart-%u.png", GetTickCount());
		lstrcat(pPNG->szFile, szTemp);
	}
	else
		lstrcpyn(pPNG->szFile, szArgument, MAX_PATH);
	fOK = (BOOL)SendMessage(v->hWndMainWindow, WM_SAVE_GRAPH_PNG, 0, (LPARAM)pPNG);
	if (fSend)
	{
		for (i = 0; i < pPNG->nFiles; i++)
		{
			if (fOK)
				fOK = SendHexFile(pPNG->szFiles[i]);
			DeleteFile(pPNG->szFiles[i]);
		}
		Reply(fOK ? "326 File sent\r\n" : "580 Error sending graph\r\n");
	}
	else
		Reply(fOK ? "327 File saved\r\n" : "581 Unable to save graph file\r\n");
	LocalFree(pPNG);
	return TRUE;
}

// LOG TSBITCOUNTER ON|OFF
char * CS__LogTSBitCounter(char * szArgument)
{
	if (lstrcmpi(szArgument, "OFF") == 0)
	{
		if (!BitCounter_Active())
			return "605 TSBitCounter is not currently enabled\r\n";
		RunMenuItem(ID_EXPORT_LOGTSBITCOUNTER);
		return "343 TSBitCounter disabled\r\n";
	}
	if (lstrcmpi(szArgument, "ON") != 0)
		return "607 LOG TSBITCOUNTER command badly formed\r\n";
	if (BitCounter_Active())
		return "606 TSBitCounter is already currently enabled\r\n";
	if (lstrlen(v->szTSBitCounterFolder) == 0)		// the menu item would ask for it
		return "607 The TSBitCounter output folder is not set\r\n";
	RunMenuItem(ID_EXPORT_LOGTSBITCOUNTER);
	return "344 TSBitCounter enabled\r\n";
}

BOOL CALLBACK ControlServerFailedDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	switch(uMsg)
	{
	case WM_INITDIALOG:
		return TRUE;
	case WM_COMMAND:
		if (LOWORD(wParam) == IDOK || LOWORD(wParam) == IDCANCEL)
		{
			if (IsDlgButtonChecked(hDlg, IDC_CS_DONT_SHOW))
				v->fDontShowControlServerWarning = TRUE;
			EndDialog(hDlg, 0);
		}
		break;
	}
	return FALSE;
}
#endif LITE
