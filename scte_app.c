// scte_app.c
//
// The TSReader side of SCTE-35 and SCTE-104: keeps the last messages of every SCTE-35 stream for
// the details window and the XML export, writes the CSV log and runs the SCTE-104 monitor window.
//
// 2.8.57 hangs its message store off the PMT structure and lets the display read it while the parser
// writes it. Here everything is behind csSCTE. Messages arrive on the parser thread.

#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include "TSReader.h"
#include "resource.h"
#include "util.h"
#include "scte35.h"

#ifndef LITE

extern PVARIABLES v;
extern char gszAppName[];

#define MAX_STREAMS 256
#define MESSAGE_TEXT_SIZE (64 * 1024)		// enough for the largest section with its raw bytes in XML

typedef struct _tagSCTE35Message
{
	SCTE35ARRIVAL arrival;
	int nLength;
	BYTE bSection[1];
} SCTE35MESSAGE, *PSCTE35MESSAGE;

typedef struct _tagSCTE35Stream
{
	int nPMTIndex;
	int nESPID;
	int nStreamNumber;			// 1 is the first one in the program; the CSV log counts from 0 as 2.8.57 does
	int nMessages;
	PSCTE35MESSAGE pMessages[MAX_SCTE35_MESSAGES];		// newest first
	SECTIONASSEMBLER assembler;
} SCTE35STREAM, *PSCTE35STREAM;

static CRITICAL_SECTION csSCTE;
static PSCTE35STREAM pStreams[MAX_STREAMS];
static BYTE bSCTE35PID[8192];					// streams on each PID, to skip all the others quickly
static BOOL fLogging = FALSE;
static char szLogFile[MAX_PATH];

#define SCTE104_PES_SIZE (65536 + 6 + 188)

static volatile LONG nSCTE104PID = -1;
static HWND hDlgSCTE104 = NULL;
static BYTE * pSCTE104PES = NULL;
static int nSCTE104PESFill;
static SCTE104ASSEMBLER scte104;

void SCTE_Init()
{
	InitializeCriticalSection(&csSCTE);
}

// ------------------------------------------------------------------------------------
// SCTE-35 streams

void SCTE35_AddStream(int nPMTIndex, int nESPID)
{
	int i, nFree = -1, nInProgram = 0, nStreamNumber = 1;

	EnterCriticalSection(&csSCTE);
	for (i = 0; i < MAX_STREAMS; i++)
	{
		if (pStreams[i] == NULL)
		{
			if (nFree == -1)
				nFree = i;
		}
		else if (pStreams[i]->nPMTIndex == nPMTIndex)
		{
			if (pStreams[i]->nESPID == nESPID)
				break;		// have it already
			nInProgram++;
			if (pStreams[i]->nStreamNumber >= nStreamNumber)
				nStreamNumber = pStreams[i]->nStreamNumber + 1;
		}
	}
	if (i == MAX_STREAMS && nFree != -1 && nInProgram < MAX_SCTE35_STREAMS)
	{
		PSCTE35STREAM pStream = LocalAlloc(LPTR, sizeof(SCTE35STREAM));

		if (pStream != NULL)
		{
			pStream->nPMTIndex = nPMTIndex;
			pStream->nESPID = nESPID;
			pStream->nStreamNumber = nStreamNumber;
			SectionAssemblerInit(&pStream->assembler);
			pStreams[nFree] = pStream;
			bSCTE35PID[nESPID & 0x1fff]++;
		}
	}
	LeaveCriticalSection(&csSCTE);
}

static void FreeStreams(int nPMTIndex)		// -1 for all
{
	int i, j;

	EnterCriticalSection(&csSCTE);
	for (i = 0; i < MAX_STREAMS; i++)
	{
		if (pStreams[i] == NULL || (nPMTIndex != -1 && pStreams[i]->nPMTIndex != nPMTIndex))
			continue;
		for (j = 0; j < pStreams[i]->nMessages; j++)
			LocalFree(pStreams[i]->pMessages[j]);
		bSCTE35PID[pStreams[i]->nESPID & 0x1fff]--;
		LocalFree(pStreams[i]);
		pStreams[i] = NULL;
	}
	LeaveCriticalSection(&csSCTE);
}

void SCTE35_FreeProgram(int nPMTIndex)
{
	FreeStreams(nPMTIndex);
}

void SCTE35_FreeAll()
{
	FreeStreams(-1);
}

// Call with csSCTE held
static PSCTE35STREAM FindStream(int nPMTIndex, int nESPID)
{
	int i;

	for (i = 0; i < MAX_STREAMS; i++)
	{
		if (pStreams[i] != NULL && pStreams[i]->nPMTIndex == nPMTIndex && pStreams[i]->nESPID == nESPID)
			return pStreams[i];
	}
	return NULL;
}

int SCTE35_CountMessages(int nPMTIndex, int nESPID)
{
	PSCTE35STREAM pStream;
	int nMessages;

	EnterCriticalSection(&csSCTE);
	pStream = FindStream(nPMTIndex, nESPID);
	nMessages = pStream != NULL ? pStream->nMessages : 0;
	LeaveCriticalSection(&csSCTE);
	return nMessages;
}

BOOL SCTE35_HasStream(int nPMTIndex, int nESPID)
{
	BOOL fFound;

	EnterCriticalSection(&csSCTE);
	fFound = FindStream(nPMTIndex, nESPID) != NULL;
	LeaveCriticalSection(&csSCTE);
	return fFound;
}

// ------------------------------------------------------------------------------------
// The CSV log

static void LogMessage(PSCTE35STREAM pStream, PSCTE35MESSAGE pMessage)
{
	char szDate[64] = {0}, szTime[64] = {0};
	TEXTOUT out;
	DWORD dwWritten;
	char * szLine;
	HANDLE hFile = CreateFile(szLogFile, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);

	if (hFile == INVALID_HANDLE_VALUE)
		return;
	szLine = LocalAlloc(LMEM_FIXED, MESSAGE_TEXT_SIZE);
	if (szLine != NULL)
	{
		// UTC in the system's format, as 2.8.57 does
		GetDateFormat(LOCALE_SYSTEM_DEFAULT, DATE_SHORTDATE, &pMessage->arrival.stUTC, NULL, szDate, sizeof(szDate));
		GetTimeFormat(LOCALE_SYSTEM_DEFAULT, 0, &pMessage->arrival.stUTC, NULL, szTime, sizeof(szTime));
		TextOutInit(&out, szLine, MESSAGE_TEXT_SIZE);
		TextOutF(&out, "%d,%d,%s,%s,%s,", v->pat.pmt[pStream->nPMTIndex].nProgramNumber, pStream->nStreamNumber - 1, szDate, szTime,
				 GetSCTE35LogCommand(pMessage->bSection, pMessage->nLength));
		TextOutHex(&out, pMessage->bSection, pMessage->nLength, "0x%02x");
		TextOutF(&out, "\r\n");
		SetFilePointer(hFile, 0, NULL, FILE_END);
		WriteFile(hFile, szLine, out.nLength, &dwWritten, NULL);
		LocalFree(szLine);
	}
	CloseHandle(hFile);
}

BOOL SCTE35_IsLogging()
{
	return fLogging;
}

BOOL SCTE35_StartLog(const char * szFile)
{
	DWORD dwWritten;
	HANDLE hFile;

	if (lstrlen(szFile) >= sizeof(szLogFile))
		return FALSE;
	hFile = CreateFile(szFile, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (hFile == INVALID_HANDLE_VALUE)
		return FALSE;
	WriteFile(hFile, SCTE35_LOG_HEADER, lstrlen(SCTE35_LOG_HEADER), &dwWritten, NULL);
	CloseHandle(hFile);
	EnterCriticalSection(&csSCTE);
	lstrcpy(szLogFile, szFile);
	fLogging = TRUE;
	LeaveCriticalSection(&csSCTE);
	CheckMenuItem(GetMenu(v->hWndMainWindow), ID_EXPORT_LOGSCTE35, MF_CHECKED | MF_BYCOMMAND);
	return TRUE;
}

void SCTE35_StopLog()
{
	EnterCriticalSection(&csSCTE);
	fLogging = FALSE;
	LeaveCriticalSection(&csSCTE);
	CheckMenuItem(GetMenu(v->hWndMainWindow), ID_EXPORT_LOGSCTE35, MF_UNCHECKED | MF_BYCOMMAND);
}

void SCTE35_ToggleLog(HWND hWnd)
{
	OPENFILENAME ofn;
	char szOutputFile[MAX_PATH] = {0};

	if (fLogging)
	{
		SCTE35_StopLog();
		return;
	}
	memset(&ofn, 0, sizeof(ofn));
	ofn.lStructSize	= sizeof(ofn);
	ofn.hwndOwner = hWnd;
	ofn.lpstrFile = szOutputFile;
	ofn.nMaxFile = MAX_PATH;
	ofn.lpstrFilter = "CSV Files (*.csv)\0*.csv\0All Files (*.*)\0*.*\0\0";
	ofn.lpstrTitle = "Log SCTE 35 Messages";
	ofn.lpstrDefExt = "csv";
	ofn.lpstrInitialDir = v->szLogSCTE35Folder;
	ofn.Flags =  OFN_HIDEREADONLY | OFN_OVERWRITEPROMPT | OFN_EXPLORER;
	ofn.hInstance = v->hInstance;
	if (myGetSaveFileName(&ofn) == TRUE)
	{
		if (SCTE35_StartLog(szOutputFile) == FALSE)
			MessageBox(hWnd, "Unable to open SCTE-35 message log file", gszAppName, MB_ICONSTOP);
	}
}

// ------------------------------------------------------------------------------------
// Incoming messages

// Called with csSCTE held
static void SCTE35Section(BYTE * pSection, int nLength, void * pContext)
{
	PSCTE35STREAM pStream = pContext;
	PSCTE35MESSAGE pMessage;
	BOOL fCRCError;

	if (pSection[0] != SCTE35_TABLE_ID || nLength < 18)		// 18: the fixed fields, no command and the CRC
		return;
	fCRCError = SourceHelper_CRC_Check(pSection, nLength) != TRUE;
	if (fCRCError && !v->fIgnoreTableCRCErrors)
		return;
	if (v->fIgnoreNULLCUEI && IsSCTE35Null(pSection, nLength))
		return;		// not logged either

	pMessage = LocalAlloc(LPTR, sizeof(SCTE35MESSAGE) + nLength);
	if (pMessage == NULL)
		return;
	memcpy(pMessage->bSection, pSection, nLength);
	pMessage->nLength = nLength;
	pMessage->arrival.fCRCError = fCRCError;
	GetSystemTime(&pMessage->arrival.stUTC);
	SystemTimeToTzSpecificLocalTime(NULL, &pMessage->arrival.stUTC, &pMessage->arrival.stLocal);
	pMessage->arrival.stStream.wYear = (WORD)v->dvbtdt.nYear;
	pMessage->arrival.stStream.wMonth = (WORD)v->dvbtdt.nMonth;
	pMessage->arrival.stStream.wDay = (WORD)v->dvbtdt.nDay;
	pMessage->arrival.stStream.wHour = (WORD)v->dvbtdt.nHour;
	pMessage->arrival.stStream.wMinute = (WORD)v->dvbtdt.nMinute;
	pMessage->arrival.stStream.wSecond = (WORD)v->dvbtdt.nSecond;

	if (pStream->nMessages == MAX_SCTE35_MESSAGES)
		LocalFree(pStream->pMessages[--pStream->nMessages]);
	memmove(&pStream->pMessages[1], &pStream->pMessages[0], pStream->nMessages * sizeof(pStream->pMessages[0]));
	pStream->pMessages[0] = pMessage;
	pStream->nMessages++;

	if (fLogging)
		LogMessage(pStream, pMessage);
	PostMessage(v->hDlgSIParser, WM_USER + 8, pStream->nPMTIndex, pStream->nESPID);	// shows it if the stream is selected
}

static void SCTE104Message(const BYTE * pMessage, int nLength, const SCTE104POSITION * pPosition, void * pContext)
{
	TEXTOUT out;
	SYSTEMTIME st;
	HWND hDlg = hDlgSCTE104;
	char * szText = LocalAlloc(LMEM_FIXED, MESSAGE_TEXT_SIZE);

	if (szText == NULL)
		return;
	GetLocalTime(&st);
	TextOutInit(&out, szText, MESSAGE_TEXT_SIZE);
	TextOutF(&out, "%02d:%02d:%02d;%03d: Line %d Offset %d%s%s ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
			 pPosition->nLine, pPosition->nHorizontalOffset, pPosition->fCColor ? " (C)" : "", pPosition->fChecksumError ? " *CHECKSUM*" : "");
	FormatSCTE104Message(&out, pMessage, nLength);
	TextOutF(&out, "\r\n");
	if (hDlg == NULL || PostMessage(hDlg, WM_USER + 1, 0, (LPARAM)szText) == FALSE)
		LocalFree(szText);
}

static void SCTE104PESComplete()
{
	if (nSCTE104PESFill > 9 && pSCTE104PES[0] == 0 && pSCTE104PES[1] == 0 && pSCTE104PES[2] == 1)
	{
		int nStart = 9 + pSCTE104PES[8];
		int nLength = pSCTE104PES[4] << 8 | pSCTE104PES[5];

		if (nLength == 0 || nLength + 6 > nSCTE104PESFill)
			nLength = nSCTE104PESFill;
		else
			nLength += 6;
		if (nStart < nLength)
			ParseSMPTE2038(&scte104, pSCTE104PES + nStart, nLength - nStart, SCTE104Message, NULL);
	}
	nSCTE104PESFill = 0;
}

static void SCTE104Packet(const BYTE * pPacket)
{
	int nLength;
	const BYTE * pPayload = GetTSPayload(pPacket, &nLength);

	if (pPayload == NULL || (pPacket[3] & 0xc0))
		return;
	if (pPacket[1] & 0x40)
		SCTE104PESComplete();
	else if (nSCTE104PESFill == 0)
		return;
	if (nSCTE104PESFill + nLength > SCTE104_PES_SIZE)
	{
		nSCTE104PESFill = 0;
		return;
	}
	memcpy(pSCTE104PES + nSCTE104PESFill, pPayload, nLength);
	nSCTE104PESFill += nLength;
	if (nSCTE104PESFill >= 6)
	{
		int nPESLength = pSCTE104PES[4] << 8 | pSCTE104PES[5];

		if (nPESLength != 0 && nSCTE104PESFill >= nPESLength + 6)
			SCTE104PESComplete();		// no need to wait for the next one
	}
}

void SCTE_Packet(int nPID, const BYTE * pPacket)
{
	int i;

	if (nPID == nSCTE104PID)
	{
		EnterCriticalSection(&csSCTE);
		if (nPID == nSCTE104PID)
			SCTE104Packet(pPacket);
		LeaveCriticalSection(&csSCTE);
	}
	if (bSCTE35PID[nPID & 0x1fff] == 0)
		return;
	EnterCriticalSection(&csSCTE);
	for (i = 0; i < MAX_STREAMS; i++)
	{
		if (pStreams[i] != NULL && pStreams[i]->nESPID == nPID)
			SectionAssemblerPacket(&pStreams[i]->assembler, pPacket, SCTE35Section, pStreams[i]);
	}
	LeaveCriticalSection(&csSCTE);
}

// ------------------------------------------------------------------------------------
// Display and export

void SCTE35_FormatStream(int nPMTIndex, int nESPID, char * szBuffer, int nBufferSize)
{
	static const char szLine[] = "---------------------------------------------\r\n";
	PSCTE35STREAM pStream;

	EnterCriticalSection(&csSCTE);
	pStream = FindStream(nPMTIndex, nESPID);
	if (pStream != NULL)
	{
		TEXTOUT out;
		int i;

		out.szBuffer = szBuffer;
		out.nSize = nBufferSize;
		out.nLength = lstrlen(szBuffer);
		TextOutF(&out, "SCTE-35 CUE Messages%s\r\n", v->fIgnoreNULLCUEI ? " (NULLs dropped)" : "");
		for (i = 0; i < pStream->nMessages; i++)
		{
			if (i == 0)
				TextOutF(&out, szLine);
			FormatSCTE35Message(&out, pStream->pMessages[i]->bSection, pStream->pMessages[i]->nLength, &pStream->pMessages[i]->arrival, i + 1, FALSE);
			TextOutF(&out, szLine);
		}
	}
	LeaveCriticalSection(&csSCTE);
}

void SCTE35_ExportXML(HANDLE hXMLFile, int nPMTIndex, int nESPID)
{
	PSCTE35STREAM pStream;
	char * szText = LocalAlloc(LMEM_FIXED, MESSAGE_TEXT_SIZE);

	if (szText == NULL)
		return;
	EnterCriticalSection(&csSCTE);
	pStream = FindStream(nPMTIndex, nESPID);
	if (pStream != NULL)
	{
		TEXTOUT out;
		int i;

		wsprintf(szText, "    <NULL-CUE-MESSAGES-DROPPED>%d</NULL-CUE-MESSAGES-DROPPED>\r\n    <CUE-MESSAGE-PID>0x%04x</CUE-MESSAGE-PID>", v->fIgnoreNULLCUEI, nESPID);
		WriteHTMLLine(hXMLFile, szText);
		for (i = 0; i < pStream->nMessages; i++)
		{
			TextOutInit(&out, szText, MESSAGE_TEXT_SIZE);
			FormatSCTE35Message(&out, pStream->pMessages[i]->bSection, pStream->pMessages[i]->nLength, &pStream->pMessages[i]->arrival, i + 1, TRUE);
			WriteHTMLLine(hXMLFile, szText);
		}
	}
	LeaveCriticalSection(&csSCTE);
	LocalFree(szText);
}

// ------------------------------------------------------------------------------------
// The SCTE-104 monitor

static LRESULT CALLBACK SCTE104DlgProc(HWND hDlg, UINT message, WPARAM wParam, LPARAM lParam)
{
	switch(message)
	{
	case WM_INITDIALOG:
		SendDlgItemMessage(hDlg, IDC_SCTE104_TEXT, EM_SETLIMITTEXT, 0, 0);
		return TRUE;
	case WM_USER + 1:
		{
			HWND hWndText = GetDlgItem(hDlg, IDC_SCTE104_TEXT);
			int nLength = GetWindowTextLength(hWndText);

			if (nLength > 512 * 1024)
			{
				SetWindowText(hWndText, "");
				nLength = 0;
			}
			SendMessage(hWndText, EM_SETSEL, nLength, nLength);
			SendMessage(hWndText, EM_REPLACESEL, FALSE, lParam);
			LocalFree((HLOCAL)lParam);
		}
		return TRUE;
	case WM_COMMAND:
		switch(LOWORD(wParam))
		{
		case IDC_SCTE104_CLEAR:
			SetDlgItemText(hDlg, IDC_SCTE104_TEXT, "");
			return TRUE;
		case IDOK:
		case IDCANCEL:
			DestroyWindow(hDlg);
			return TRUE;
		}
		break;
	case WM_CLOSE:
		DestroyWindow(hDlg);
		return TRUE;
	case WM_DESTROY:
		{
			MSG msg;

			EnterCriticalSection(&csSCTE);
			nSCTE104PID = -1;
			hDlgSCTE104 = NULL;
			LeaveCriticalSection(&csSCTE);
			while (PeekMessage(&msg, hDlg, WM_USER + 1, WM_USER + 1, PM_REMOVE))
				LocalFree((HLOCAL)msg.lParam);
		}
		break;
	}
	return FALSE;
}

// SMPTE ST 2038 streams are stream type 6 with a "VANC" registration descriptor
static BOOL HasVANCRegistration(int nPMTIndex, int nESIndex)
{
	BYTE * pDescriptors = v->pat.pmt[nPMTIndex].es[nESIndex].pDescriptors;
	int nLength = v->pat.pmt[nPMTIndex].es[nESIndex].nDescriptorsLength;
	int i = 0;

	if (pDescriptors == NULL)
		return FALSE;
	while (i + 2 <= nLength)
	{
		if (pDescriptors[i] == 0x05 && pDescriptors[i + 1] >= 4 && i + 6 <= nLength && memcmp(&pDescriptors[i + 2], "VANC", 4) == 0)
			return TRUE;
		i += 2 + pDescriptors[i + 1];
	}
	return FALSE;
}

void SCTE104_Monitor(HWND hWnd)
{
	int nESIndex, nPID = -1;
	int nPMTIndex = v->nSelectedProgram;
	char szTitle[128];

	if (hDlgSCTE104 != NULL)
	{
		SetForegroundWindow(hDlgSCTE104);
		return;
	}
	if (nPMTIndex == -1)
	{
		MessageBox(hWnd, "Before using this function, please select the program you wish to view SCTE-104 messages from.", gszAppName, MB_ICONSTOP);
		return;
	}

	for (nESIndex = 0; nESIndex < MAX_ESLIST_ENTRIES; nESIndex++)
	{
		if (v->pat.pmt[nPMTIndex].es[nESIndex].nESPID == 0)
			break;
		if (v->pat.pmt[nPMTIndex].es[nESIndex].nStreamType != 0x06)
			continue;
		if (HasVANCRegistration(nPMTIndex, nESIndex))
		{
			nPID = v->pat.pmt[nPMTIndex].es[nESIndex].nESPID;
			break;
		}
		// 2.8.57 takes any private stream; leave out the ones that say they are something else
		if (nPID == -1 && !IsAC3AudioStream(nPMTIndex, nESIndex) && !IsPCMAudioStream(nPMTIndex, nESIndex)
			&& !IsDTSAudioStream(nPMTIndex, nESIndex) && !IsEAC3OrAC4AudioStream(nPMTIndex, nESIndex)
			&& !IsTeleTextOrVBIStream(nPMTIndex, nESIndex) && !IsSubtitleStream(nPMTIndex, nESIndex))
			nPID = v->pat.pmt[nPMTIndex].es[nESIndex].nESPID;
	}
	if (nPID == -1)
	{
		MessageBox(hWnd, "No SCTE-104 stream found in this program", gszAppName, MB_ICONSTOP);
		return;
	}
	if (v->fPIDScrambled[nPID])
	{
		MessageBox(hWnd, "SCTE-104 stream is scrambled", gszAppName, MB_ICONSTOP);
		return;
	}

	if (pSCTE104PES == NULL)
		pSCTE104PES = LocalAlloc(LPTR, SCTE104_PES_SIZE);
	if (pSCTE104PES == NULL)
		return;
	hDlgSCTE104 = CreateDialog(v->hInstance, MAKEINTRESOURCE(IDD_SCTE104_MONITOR), hWnd, (DLGPROC)SCTE104DlgProc);
	if (hDlgSCTE104 == NULL)
		return;
	wsprintf(szTitle, "SCTE-104 Monitor - Program %d PID %d (0x%04x)", v->pat.pmt[nPMTIndex].nProgramNumber, nPID, nPID);
	SetWindowText(hDlgSCTE104, szTitle);
	ShowWindow(hDlgSCTE104, SW_SHOW);

	EnterCriticalSection(&csSCTE);
	nSCTE104PESFill = 0;
	memset(&scte104, 0, sizeof(scte104));
	nSCTE104PID = nPID;
	LeaveCriticalSection(&csSCTE);
}

// The source is being stopped or restarted
void SCTE104_Stop()
{
	HWND hDlg = hDlgSCTE104;

	EnterCriticalSection(&csSCTE);
	nSCTE104PID = -1;
	LeaveCriticalSection(&csSCTE);
	if (hDlg != NULL)
		PostMessage(hDlg, WM_CLOSE, 0, 0);
}

#endif LITE
