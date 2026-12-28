// record_ce.c - recordings without a dialog, see record_ce.h
//
// The dialogs of the program are used as the command line and the control server do it: they come up with everything filled in and
// press OK by themselves. What could make them ask something is checked before
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include <stdio.h>
#include <ctype.h>
#include "TSReader.h"
#include "resource.h"
#include "charset_257.h"
#include "record_ce.h"

extern PVARIABLES v;
void GenerateSplitFilename(char * szInputFileName, char * szOutputFileName, char * szFormatString, int nSplitFileNumber);

static BOOL fStartedHere;				// by Record_Start()
static DWORD dwStopAt;					// tick count, 0: not limited
static char szFile[MAX_PATH], szLastError[256];
static struct { BOOL fValid; char szFile[MAX_PATH]; } user;	// the file name that the dialog in the window suggests
static struct { BOOL fValid, fNoTSHeader, fOneFile, fAppend, fPCR; } pids;	// the settings of the user meanwhile

BOOL Record_IsActive()
{
	return Record_GetKind() != RECORD_NONE;
}

BOOL Record_StartedHere()
{
	return fStartedHere;
}

int Record_GetKind()
{
	if (v->fRecording && !v->fStradisActive)
		return v->fRecordPIDMode ? RECORD_PIDS : v->fRecordAllTS ? RECORD_ALL : RECORD_PROGRAM;
	return v->fArchiveRunning ? RECORD_PROGRAMS : RECORD_NONE;
}

char * Record_GetFile()
{
	int nKind = Record_GetKind();

	return nKind == RECORD_PROGRAM || nKind == RECORD_ALL ? v->szActualRecordFile : nKind == RECORD_PIDS && fStartedHere ? szFile : "";
}

char * Record_GetError()
{
	return szLastError;
}

static void Ended()
{
	fStartedHere = FALSE;
	dwStopAt = 0;
	if (user.fValid)
	{
		// The window would overwrite this recording with the next one
		user.fValid = FALSE;
		strcpy(v->szRecordFile, user.szFile);
	}
	if (pids.fValid)
	{
		pids.fValid = FALSE;
		v->fRecordPIDMode = FALSE;
		v->fRecordPIDNoTSHeader = pids.fNoTSHeader;
		v->fRecordPIDsOneFile = pids.fOneFile;
		v->fRecordPIDsAppend = pids.fAppend;
		v->fRecordPIDIncludePCR = pids.fPCR;
	}
}

BOOL Record_Failed(DWORD dwError)
{
	if (!fStartedHere)
		return FALSE;
	Ended();
	szLastError[0] = '\0';
	FormatMessage(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, dwError, 0, szLastError, sizeof(szLastError), NULL);
	szLastError[strcspn(szLastError, "\r\n")] = '\0';
	if (szLastError[0] == '\0')
		sprintf(szLastError, "Error %u", dwError);
	return TRUE;
}

void Record_Stop()
{
	HWND hWnd = v->hWndMainWindow;

	// The stream to a player on the PC goes on
	switch (v->fRecording && !v->fStradisActive ? Record_GetKind() : RECORD_NONE)
	{
	case RECORD_PIDS:
		SendMessage(hWnd, WM_COMMAND, IDC_SI_PARSER_RECORD_PID, 0);
		v->fRecordPIDMode = FALSE;
		break;
	case RECORD_ALL:
		SendMessage(hWnd, WM_COMMAND, IDC_SI_PARSER_RECORD_ALL, 0);
		break;
	case RECORD_PROGRAM:
		SendMessage(hWnd, WM_COMMAND, IDC_SI_PARSER_RECORD, 0);
		break;
	}
	if (v->fArchiveRunning)
		SendMessage(hWnd, WM_COMMAND, ID_RECORD_RECORDALLPROGRAMS, 0);
	Ended();
}

void Record_Tick()
{
	if (!fStartedHere)
		return;
	if (!v->fRecording)					// stopped in the window
		Ended();
	else if (dwStopAt != 0 && (int)(GetTickCount() - dwStopAt) >= 0)
		Record_Stop();
}

// Where the last recording went, otherwise the folder for videos of the user
BOOL Record_GetFolder(char * szFolder)
{
	char * szName;
	DWORD dwAttributes;

	lstrcpyn(szFolder, user.fValid ? user.szFile : v->szRecordFile, MAX_PATH);	// not what the app has chosen this time
	szName = strrchr(szFolder, '\\');
	if (szName != NULL && strchr(szFolder, ':') == szFolder + 1 || strncmp(szFolder, "\\\\", 2) == 0 && szName > szFolder + 2)
	{
		*szName = '\0';
		if (strlen(szFolder) == 2)
			strcat(szFolder, "\\");
		dwAttributes = GetFileAttributes(szFolder);
		if (dwAttributes != INVALID_FILE_ATTRIBUTES && (dwAttributes & FILE_ATTRIBUTE_DIRECTORY))
			return TRUE;
	}
	if (SHGetFolderPath(NULL, CSIDL_MYVIDEO | CSIDL_FLAG_CREATE, NULL, SHGFP_TYPE_CURRENT, szFolder) != S_OK)
		return FALSE;
	return TRUE;
}

BOOL Record_IsFolder(const char * szFolder)
{
	char szDefault[MAX_PATH];
	DWORD dwAttributes;
	int nLength = (int)strlen(szFolder);

	if (nLength < 3 || nLength >= MAX_PATH || strpbrk(szFolder, "/*?\"<>|") != NULL || strstr(szFolder, "\\..") != NULL)
		return FALSE;
	if (!isalpha((BYTE)szFolder[0]) || szFolder[1] != ':' || szFolder[2] != '\\' || strchr(szFolder + 2, ':') != NULL)
	{
		// Another computer only when the user has already recorded there: looking for any other one would log on to it
		int n = Record_GetFolder(szDefault) ? (int)strlen(szDefault) : 0;

		if (n == 0 || _strnicmp(szFolder, szDefault, n) != 0 || (szFolder[n] != '\0' && szFolder[n] != '\\'))
			return FALSE;
	}
	dwAttributes = GetFileAttributes(szFolder);
	return dwAttributes != INVALID_FILE_ATTRIBUTES && (dwAttributes & FILE_ATTRIBUTE_DIRECTORY);
}

// The name of a channel comes from the satellite and may contain anything
static void CleanName(char * szName)
{
	char * p;
	int n;

	for (p = szName; *p != '\0'; p++)
	{
		if ((BYTE)*p < ' ' || strchr("\\/:*?\"<>|%", *p) != NULL)
			*p = '_';
	}
	for (n = (int)strlen(szName); n > 0 && (szName[n - 1] == ' ' || szName[n - 1] == '.'); n--)
		szName[n - 1] = '\0';
	while (*szName == ' ' || *szName == '.')
		memmove(szName, szName + 1, strlen(szName));
}

static int FindProgram(int nProgram)
{
	int i;

	for (i = 0; i < MAX_PAT_ENTRIES && v->pat.pmt[i].nPMTPID != 0; i++)
	{
		if (v->pat.pmt[i].nProgramNumber == nProgram && nProgram != 0)
			return i;
	}
	return -1;
}

// Split recordings have another name, and what is there is overwritten
static BOOL IsSplitNameFree(int nProgram, char * szSplit)
{
	int nRecordProgram = v->nRecordProgram;

	if (!v->fSplitRecord)
		return TRUE;
	v->nRecordProgram = nProgram;			// its event may be a part of the name
	GenerateSplitFilename(szFile, szSplit, v->szSplitFormatString, 1);
	v->nRecordProgram = nRecordProgram;
	return GetFileAttributes(szSplit) == INVALID_FILE_ATTRIBUTES;
}

// The extension of the recording is added anyway
static void RemoveExtension(char * szName)
{
	static char * szExtensions[] = {".ts", ".mpg", ".alpts"};
	int i;

	for (i = 0; i < 3; i++)
	{
		int n = (int)strlen(szName) - (int)strlen(szExtensions[i]);

		if (n > 0 && lstrcmpi(szName + n, szExtensions[i]) == 0)
		{
			szName[n] = '\0';
			return;
		}
	}
}

static BOOL ChooseFile(char * szName, char * szExtension, int nProgram, const char * szOwnFolder, const char * szOwnName, char * szError, int nErrorSize)
{
	char szSplit[MAX_PATH], szLastSplit[MAX_PATH] = {0};
	char szFolder[MAX_PATH], szBase[MAX_PATH + 100];
	SYSTEMTIME st;
	HANDLE hFile;
	int i;

	if (szOwnFolder[0] != '\0')
	{
		if (!Record_IsFolder(szOwnFolder))
		{
			_snprintf(szError, nErrorSize, "There's no folder %s on the PC.", szOwnFolder);
			szError[nErrorSize - 1] = '\0';
			return FALSE;
		}
		strcpy(szFolder, szOwnFolder);
	}
	else if (!Record_GetFolder(szFolder))
	{
		lstrcpyn(szError, "There's no folder for recordings on the PC.", nErrorSize);
		return FALSE;
	}
	GetLocalTime(&st);
	CleanName(szName);
	if (szOwnName[0] != '\0')
	{
		char szClean[128];

		lstrcpyn(szClean, szOwnName, sizeof(szClean));
		RemoveExtension(szClean);
		CleanName(szClean);
		if (szClean[0] == '\0')
		{
			lstrcpyn(szError, "This isn't a name for a file.", nErrorSize);
			return FALSE;
		}
		_snprintf(szBase, sizeof(szBase), "%s%s%s", szFolder, szFolder[strlen(szFolder) - 1] == '\\' ? "" : "\\", szClean);
	}
	else
		_snprintf(szBase, sizeof(szBase), "%s%s%.60s%s%04d-%02d-%02d %02d%02d", szFolder, szFolder[strlen(szFolder) - 1] == '\\' ? "" : "\\", szName, szName[0] != '\0' ? " " : "",
			st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);
	szBase[sizeof(szBase) - 1] = '\0';
	if (strlen(szBase) + strlen(szExtension) + 24 > MAX_PATH)	// room for the numbers of files that are split
	{
		lstrcpyn(szError, "The path of the folder for recordings is too long.", nErrorSize);
		return FALSE;
	}
	for (i = 1; i < 100; i++)
	{
		if (i == 1)
			sprintf(szFile, "%s%s", szBase, szExtension);
		else
			sprintf(szFile, "%s (%d)%s", szBase, i, szExtension);
		hFile = CreateFile(szFile, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, NULL);
		if (hFile != INVALID_HANDLE_VALUE)
		{
			CloseHandle(hFile);
			if (IsSplitNameFree(nProgram, szSplit))
				return TRUE;
			if (strcmp(szSplit, szLastSplit) == 0)
			{
				lstrcpyn(szError, "The file exists already. The format for the names of split recordings needs %f on the PC.", nErrorSize);
				return FALSE;
			}
			strcpy(szLastSplit, szSplit);
			continue;
		}
		if (GetLastError() != ERROR_FILE_EXISTS)
			break;
	}
	_snprintf(szError, nErrorSize, "The PC can't write to the folder %s.", szFolder);
	szError[nErrorSize - 1] = '\0';
	return FALSE;
}

BOOL Record_Start(int nKind, int nProgram, const int * pnPID, int nPIDs, int nMinutes, const char * szOwnFolder, const char * szOwnName, char * szError, int nErrorSize)
{
	HWND hWnd = v->hWndMainWindow, hWndTree = GetDlgItem(v->hDlgSIParser, IDC_SI_TREE);
	BOOL fLimit = v->fRecordLimit;
	int nLimitSeconds = v->nAutoRecordSeconds, nIndex = -1, i;
	char szName[256] = {0}, * szExtension = ".ts";

	Record_Tick();						// the last one may just have been stopped in the window
	if (v->fRecording || v->fArchiveRunning)
	{
		lstrcpyn(szError, v->fStradisActive ? "The PC is streaming to a player, that has to be stopped before." : "A recording is running already.", nErrorSize);
		return FALSE;
	}
	if (!v->fRunning || v->fIPDVBMode)
	{
		lstrcpyn(szError, "The source isn't running.", nErrorSize);
		return FALSE;
	}
	if (v->fSplitRecord && v->nSplitFileSize == 0)
	{
		lstrcpyn(szError, "The size for splitting recordings isn't set on the PC.", nErrorSize);
		return FALSE;
	}
	if (nKind == RECORD_PROGRAM)
	{
		nIndex = nProgram == 0 ? v->nSelectedProgram : FindProgram(nProgram);
		if (nIndex < 0 || v->pat.pmt[nIndex].nPMTPID == 0 || v->pat.pmt[nIndex].hPMTTreeItem == NULL || v->pat.pmt[nIndex].es[0].nESPID == 0)
		{
			lstrcpyn(szError, "This program isn't there (yet).", nErrorSize);
			return FALSE;
		}
		nProgram = v->pat.pmt[nIndex].nProgramNumber;
		lstrcpyn(szName, Text_ShortNameANSI(nProgram), sizeof(szName));
		if (szName[0] == '\0')
			sprintf(szName, "Program %d", nProgram);
		szExtension = v->fRecordProgramStream ? ".mpg" : v->fRecordALPTS ? ".alpts" : ".ts";
	}
	else if (nKind == RECORD_ALL)
	{
		if (v->dwSourceCapabilities & CAPABILITIES_POWER)
			sprintf(szName, "%d %c %d", v->ss.nFrequency, v->nPolarity == 0 ? 'V' : 'H', v->ss.nSymbolRate);
		else
			strcpy(szName, "Stream");
		szExtension = v->fRecordALPTS ? ".alpts" : ".ts";
	}
	else
	{
		if (nPIDs < 1 || nPIDs > MAX_RECORD_BUFFERS)
		{
			lstrcpyn(szError, "No PIDs, or too many.", nErrorSize);
			return FALSE;
		}
		for (i = 0; i < nPIDs; i++)
		{
			int j;

			for (j = 0; j < 8192 && !(v->pc[j].nPID == pnPID[i] && v->pc[j].lnPackets); j++)
				;
			if (j == 8192)				// the dialog has only those to choose from
			{
				_snprintf(szError, nErrorSize, "There's no PID %d.", pnPID[i]);
				szError[nErrorSize - 1] = '\0';
				return FALSE;
			}
		}
		sprintf(szName, nPIDs == 1 ? "PID %d" : "PIDs %d etc", pnPID[0]);
	}
	if (!ChooseFile(szName, szExtension, nKind == RECORD_PROGRAM ? nProgram : 0, szOwnFolder, szOwnName, szError, nErrorSize))
		return FALSE;

	szLastError[0] = '\0';
	v->fRecordPIDMode = FALSE;			// stays on after a recording of PIDs
	v->fRecordLimit = FALSE;			// the time limit of the dialog ends the program in this mode
	v->nAutoRecordSeconds = 0;
	v->nStreamTo = 0;
	if (nKind == RECORD_PIDS)
	{
		char szFolder[MAX_PATH];

		pids.fValid = TRUE;
		pids.fNoTSHeader = v->fRecordPIDNoTSHeader;
		pids.fOneFile = v->fRecordPIDsOneFile;
		pids.fAppend = v->fRecordPIDsAppend;
		pids.fPCR = v->fRecordPIDIncludePCR;
		strcpy(szFolder, v->szRecordPIDFolder);
		for (i = 0; i < MAX_RECORD_BUFFERS; i++)
			v->nAutoRecordPIDsPID[i] = i < nPIDs ? pnPID[i] : 0x1fff;
		strcpy(v->szAutoRecordPIDsFile, szFile);
		v->nAutoRecordPIDsOptions = 2;	// one file
		v->nAutoRecordPIDsDuration = 1000000;	// this timer would close the program
		SendMessage(hWnd, WM_COMMAND, IDC_SI_PARSER_RECORD_PID, 0);
		KillTimer(v->hDlgSIParser, 5);
		for (i = 0; i < MAX_RECORD_BUFFERS; i++)
			v->nAutoRecordPIDsPID[i] = 0x1fff;
		strcpy(v->szRecordPIDFolder, szFolder);
	}
	else
	{
		if (nKind == RECORD_PROGRAM && v->nSelectedProgram != nIndex)
			TreeView_SelectItem(hWndTree, v->pat.pmt[nIndex].hPMTTreeItem);
		if (nKind == RECORD_ALL || v->nSelectedProgram == nIndex)
		{
			v->nAutoRecord = nKind == RECORD_ALL ? AUTO_RECORD_ALL : AUTO_RECORD_VLC;
			v->fAutoRecordFromControlServer = TRUE;
			v->nAutoRecordAudioTrack = 0;
			v->fAutoRecordSubtitles = TRUE;
			user.fValid = TRUE;
			strcpy(user.szFile, v->szRecordFile);
			strcpy(v->szRecordFile, szFile);
			strcpy(v->szAutoRecordFile, szFile);
			SendMessage(hWnd, WM_COMMAND, nKind == RECORD_ALL ? IDC_SI_PARSER_RECORD_ALL : IDC_SI_PARSER_RECORD, 0);
			v->nAutoRecord = AUTO_RECORD_NONE;
			v->fAutoRecordFromControlServer = FALSE;
			v->fAutoRecordSubtitles = FALSE;
		}
	}
	v->fRecordLimit = fLimit;
	if (nLimitSeconds != 0)
		v->nAutoRecordSecondsReload = nLimitSeconds;	// the dialog shows it again. The other one would end this recording
	if (!v->fRecording)
	{
		Ended();
		lstrcpyn(szError, "The recording couldn't be started.", nErrorSize);
		return FALSE;
	}
	fStartedHere = TRUE;
	dwStopAt = nMinutes > 0 ? (GetTickCount() + nMinutes * 60000) | 1 : 0;
	return TRUE;
}
