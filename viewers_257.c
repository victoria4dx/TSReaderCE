// viewers_257.c - user data, start code and Nielsen code viewers ported from TSReader 2.8.57
//
// The packet hooks run on the parser thread. They only copy data; decoding, files and the windows
// belong to other threads, so a slow window or decoder never holds up the parser.
#ifdef PRO
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include "TSReader.h"
#include "resource.h"
#include "util.h"
#include "es_parse.h"
#include "charset_257.h"
#include "viewers_257.h"

// liba52
#include <a52.h>
#include <audio_out.h>
#include <audio_out_internal.h>
#include <mm_accel.h>

extern PVARIABLES v;
extern char gszAppName[];

/////////////////////////////////////////////////////////////////////////////
// User data and start codes

#define WM_VIDEODATA (WM_USER + 1)				// lParam is a VIDEODATA to free
#define MAX_WAITING_DATA 500					// messages the window may be behind
#define MAX_VIDEODATA_TEXT 1000000				// characters in the window before the oldest half goes
#define START_CODES_PER_LINE 25

typedef struct _tagVideoData
{
	int nLength;
	BYTE bData[1];
} VIDEODATA, *PVIDEODATA;

static volatile LONG nVideoDataPID = -1;
static volatile LONG nVideoDataWaiting;			// messages on their way to the window
static volatile LONG nVideoDataSkipped;
static HWND volatile hDlgVideoData;
static BOOL fVideoStartCodes;
static int nVideoDataCodec;
static int nStartCodes;							// in the line being put together
static char szStartCodes[START_CODES_PER_LINE * 3 + 4];

int VideoData_PID()
{
	return nVideoDataPID;
}

static void PostVideoData(const BYTE * pData, int nLength)
{
	PVIDEODATA pVideoData;
	HWND hDlg = hDlgVideoData;					// NULL when the window has just closed: PostMessage would take that for a thread

	if (nLength <= 0 || hDlg == NULL)
		return;
	if (nVideoDataWaiting >= MAX_WAITING_DATA)
	{
		InterlockedIncrement(&nVideoDataSkipped);
		return;
	}
	pVideoData = LocalAlloc(LMEM_FIXED, sizeof(VIDEODATA) + nLength);
	if (pVideoData == NULL)
		return;
	pVideoData->nLength = nLength;
	memcpy(pVideoData->bData, pData, nLength);
	InterlockedIncrement(&nVideoDataWaiting);
	if (!PostMessage(hDlg, WM_VIDEODATA, 0, (LPARAM)pVideoData))
	{
		InterlockedDecrement(&nVideoDataWaiting);
		LocalFree(pVideoData);
	}
}

static void VideoUserData(BYTE * pUserData, int nLength, void * pContext)
{
	PostVideoData(pUserData, nLength);
}

void VideoData_ES(const BYTE * pES, int nLength)
{
	if (nVideoDataPID == -1 || hDlgVideoData == NULL)
		return;
	if (fVideoStartCodes)
	{
		BYTE bCodes[1024];
		int nOffset = 0;
		int nCodes;

		do
		{
			nCodes = GetVideoStartCodes(pES, nLength, nVideoDataCodec == VIDEO_CODEC_H264,
				                      nVideoDataCodec == VIDEO_CODEC_H265, &nOffset, bCodes, sizeof(bCodes));
			PostVideoData(bCodes, nCodes);
		} while (nCodes == sizeof(bCodes));
	}
	else if (nVideoDataCodec == VIDEO_CODEC_MPEG2)
		ParseMPEG2UserData(pES, nLength, VideoUserData, NULL);
	else
		ParseSEIUserData(pES, nLength, nVideoDataCodec == VIDEO_CODEC_H265, VideoUserData, NULL);
}

static void AppendVideoText(HWND hDlg, const char * szText)
{
	HWND hWndEdit = GetDlgItem(hDlg, IDC_USER_DATA);

	if (GetWindowTextLength(hWndEdit) > MAX_VIDEODATA_TEXT)
	{
		int nLine = SendMessage(hWndEdit, EM_LINEFROMCHAR, MAX_VIDEODATA_TEXT / 2, 0);

		SendMessage(hWndEdit, WM_SETREDRAW, FALSE, 0);
		SendMessage(hWndEdit, EM_SETSEL, 0, SendMessage(hWndEdit, EM_LINEINDEX, nLine, 0));
		SendMessage(hWndEdit, EM_REPLACESEL, FALSE, (LPARAM)"");
		SendMessage(hWndEdit, WM_SETREDRAW, TRUE, 0);
	}
	SendMessage(hWndEdit, EM_SETSEL, GetWindowTextLength(hWndEdit), GetWindowTextLength(hWndEdit));
	SendMessage(hWndEdit, EM_REPLACESEL, FALSE, (LPARAM)szText);
}

// 16 bytes a line with their characters
static void AppendUserData(HWND hDlg, const BYTE * pData, int nLength)
{
	int nLines = (nLength + 15) / 16;
	char * szText = LocalAlloc(LMEM_FIXED, nLines * 80 + 8);
	char * pText = szText;
	int nLine, i;

	if (szText == NULL)
		return;
	for (nLine = 0; nLine < nLines; nLine++)
	{
		const BYTE * pLine = pData + nLine * 16;
		int nBytes = min(16, nLength - nLine * 16);
		char * pStart = pText;

		for (i = 0; i < nBytes; i++)
			pText += wsprintf(pText, i == 7 ? "%02X  " : "%02X ", pLine[i]);
		while (pText < pStart + 52)
			*pText++ = ' ';
		for (i = 0; i < nBytes; i++)
		{
			*pText++ = pLine[i] >= 0x20 && pLine[i] < 0x7f ? pLine[i] : '.';
			if (i == 7)
				*pText++ = ' ';
		}
		*pText++ = '\r';
		*pText++ = '\n';
	}
	lstrcpy(pText, "\r\n");
	AppendVideoText(hDlg, szText);
	LocalFree(szText);
}

static void FlushStartCodes(HWND hDlg)
{
	if (nStartCodes)
	{
		lstrcpy(szStartCodes + nStartCodes * 3 - 1, "\r\n");
		AppendVideoText(hDlg, szStartCodes);
		nStartCodes = 0;
	}
}

static void AppendStartCodes(HWND hDlg, const BYTE * pData, int nLength)
{
	int i;

	for (i = 0; i < nLength; i++)
	{
		wsprintf(szStartCodes + nStartCodes * 3, "%02x ", pData[i]);
		if (++nStartCodes == START_CODES_PER_LINE)
			FlushStartCodes(hDlg);
	}
}

static void StopVideoData()
{
	InterlockedExchange(&nVideoDataPID, -1);
}

static BOOL CALLBACK VideoDataDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	switch (uMsg)
	{
	case WM_INITDIALOG:
		{
			char szText[128];
			char szPID[32];

			if (fVideoStartCodes)
				SetWindowText(hDlg, "Video Stream Start Codes");
			wsprintf(szPID, v->szOutputPIDFlags, (int)lParam);
			wsprintf(szText, fVideoStartCodes ? "Video Start Codes from PID %s" : "User Data from PID %s", szPID);
			SetDlgItemText(hDlg, IDC_USER_DATA_CAPTION, szText);
			SendDlgItemMessage(hDlg, IDC_USER_DATA, WM_SETFONT, (WPARAM)v->hCourierNew, MAKELONG(TRUE, 0));
			SendDlgItemMessage(hDlg, IDC_USER_DATA, EM_LIMITTEXT, 0, 0);
			nStartCodes = 0;
			nVideoDataWaiting = nVideoDataSkipped = 0;
			hDlgVideoData = hDlg;
			InterlockedExchange(&nVideoDataPID, (LONG)lParam);
		}
		return TRUE;
	case WM_VIDEODATA:
		{
			PVIDEODATA pVideoData = (PVIDEODATA)lParam;
			LONG nSkipped = InterlockedExchange(&nVideoDataSkipped, 0);

			InterlockedDecrement(&nVideoDataWaiting);
			if (nVideoDataPID != -1)
			{
				if (fVideoStartCodes)
					AppendStartCodes(hDlg, pVideoData->bData, pVideoData->nLength);
				else
					AppendUserData(hDlg, pVideoData->bData, pVideoData->nLength);
				if (nSkipped)
				{
					char szText[64];

					FlushStartCodes(hDlg);
					wsprintf(szText, "(%d skipped, the window is too slow)\r\n", nSkipped);
					AppendVideoText(hDlg, szText);
				}
			}
			LocalFree(pVideoData);
		}
		return TRUE;
	case WM_COMMAND:
		switch (LOWORD(wParam))
		{
		case IDOK:								// Stop, then Close
			if (nVideoDataPID != -1)
			{
				StopVideoData();
				FlushStartCodes(hDlg);
				SetDlgItemText(hDlg, IDOK, "Close");
				break;
			}
			// fall through
		case IDCANCEL:
			EndDialog(hDlg, TRUE);
			break;
		}
		break;
	case WM_DESTROY:
		{
			MSG msg;

			StopVideoData();
			hDlgVideoData = NULL;
			while (PeekMessage(&msg, hDlg, WM_VIDEODATA, WM_VIDEODATA, PM_REMOVE))
				LocalFree((HLOCAL)msg.lParam);
		}
		break;
	}
	return FALSE;
}

void VideoData_Show(HWND hWnd, BOOL fStartCodes)
{
	int nPID = -1;
	int nESIndex;

	if (hDlgVideoData != NULL)
		return;
	if (v->nSelectedProgram == -1)
	{
		MessageBox(hWnd, "Before using this function, please select the program.", gszAppName, MB_ICONSTOP);
		return;
	}
	for (nESIndex = 0; nESIndex < MAX_ESLIST_ENTRIES && nPID == -1; nESIndex++)
	{
		if (v->pat.pmt[v->nSelectedProgram].es[nESIndex].nESPID == 0)
			break;
		switch (v->pat.pmt[v->nSelectedProgram].es[nESIndex].nStreamType)
		{
		case 0x01:
		case 0x02:
		case 0x80:
			nVideoDataCodec = VIDEO_CODEC_MPEG2;
			break;
		case 0x1b:
			nVideoDataCodec = VIDEO_CODEC_H264;
			break;
		case 0x24:
			nVideoDataCodec = VIDEO_CODEC_H265;
			break;
		default:
			continue;
		}
		nPID = v->pat.pmt[v->nSelectedProgram].es[nESIndex].nESPID;
	}
	if (nPID == -1)
	{
		MessageBox(hWnd, "No compatible video stream found in this program", gszAppName, MB_ICONSTOP);
		return;
	}
	if (v->fPIDScrambled[nPID])
	{
		MessageBox(hWnd, "Video stream is scrambled", gszAppName, MB_ICONSTOP);
		return;
	}
	fVideoStartCodes = fStartCodes;
	DialogBoxParam(v->hInstance, MAKEINTRESOURCE(IDD_VIDEO_USER_DATA), hWnd, VideoDataDlgProc, nPID);
}

/////////////////////////////////////////////////////////////////////////////
// Nielsen codes
//
// Ten seconds of the AC-3 stream are written as a WAV file for the sample program of the Nielsen SDK,
// which leaves its results in text files next to it.

#define NIELSEN_DECODER "AudioSDKDecoderSample.exe"
#define NIELSEN_SECONDS 10
#define NIELSEN_BUFFER (1024 * 1024)
#define NIELSEN_DECODER_TIMEOUT 10000
#define WM_NIELSEN (WM_USER + 2)				// wParam: seconds sampled, lParam: TRUE while decoding
#define NIELSEN_OLD_SECONDS 60					// codes are shown in red after this time

typedef struct _tagNielsen
{
	HWND hDlg;
	HFONT hFont, hFontBold;
	HANDLE hThread;
	HANDLE hStop;								// event
	HANDLE hData;								// event
	CRITICAL_SECTION cs;						// the buffer and the codes
	int nReadPos, nBytes;
	BYTE bBuffer[NIELSEN_BUFFER];
	NIELSENCODES codes;
} NIELSEN, *PNIELSEN;

typedef struct _tagWAVFile
{
	HANDLE hFile;
	char szFile[MAX_PATH];
	int nSampleRate;
	DWORD dwBytes;
} WAVFILE, *PWAVFILE;

static volatile LONG nNielsenPID = -1;
static volatile LONG fNielsenBusy;				// the parser thread is in Nielsen_Packet
static PNIELSEN pNielsen;

static void GetNielsenDecoder(char * szFile, int nSize)
{
	SourceHelper_GetTSReaderEXEDirectory(v->hInstance, szFile, nSize - sizeof(NIELSEN_DECODER) - 1);
	lstrcat(szFile, "\\" NIELSEN_DECODER);
}

BOOL Nielsen_Available()
{
	char szFile[MAX_PATH];

	GetNielsenDecoder(szFile, sizeof(szFile));
	return GetFileAttributes(szFile) != INVALID_FILE_ATTRIBUTES;
}

BOOL Nielsen_Active()
{
	return pNielsen != NULL;
}

void Nielsen_Packet(int nPID, const BYTE * pPacket)
{
	const BYTE * pPayload = pPacket + 4;
	int nLength = 184;

	if (nPID != nNielsenPID)
		return;
	InterlockedExchange(&fNielsenBusy, TRUE);
	if (nPID == nNielsenPID && !(pPacket[3] & 0xc0) && (pPacket[3] & 0x10))
	{
		if (pPacket[3] & 0x20)
		{
			nLength -= 1 + pPacket[4];
			pPayload += 1 + pPacket[4];
		}
		if ((pPacket[1] & 0x40) && nLength >= 9 && pPayload[0] == 0 && pPayload[1] == 0 && pPayload[2] == 1)
		{
			int nHeader = 9 + pPayload[8];

			pPayload += nHeader;
			nLength -= nHeader;
		}
		if (nLength > 0)
		{
			EnterCriticalSection(&pNielsen->cs);
			if (pNielsen->nBytes + nLength <= NIELSEN_BUFFER)	// otherwise the decoder is still busy with the last file
			{
				int nWritePos = (pNielsen->nReadPos + pNielsen->nBytes) % NIELSEN_BUFFER;
				int nFirst = min(nLength, NIELSEN_BUFFER - nWritePos);

				memcpy(pNielsen->bBuffer + nWritePos, pPayload, nFirst);
				memcpy(pNielsen->bBuffer, pPayload + nFirst, nLength - nFirst);
				pNielsen->nBytes += nLength;
			}
			LeaveCriticalSection(&pNielsen->cs);
			SetEvent(pNielsen->hData);
		}
	}
	InterlockedExchange(&fNielsenBusy, FALSE);
}

// Waits for nLength bytes. FALSE: stop
static BOOL ReadNielsenData(BYTE * pOutput, int nLength)
{
	HANDLE hEvents[2];

	hEvents[0] = pNielsen->hStop;
	hEvents[1] = pNielsen->hData;
	while (nLength)
	{
		int nPart = 0;

		EnterCriticalSection(&pNielsen->cs);
		if (pNielsen->nBytes)
		{
			nPart = min(min(nLength, pNielsen->nBytes), NIELSEN_BUFFER - pNielsen->nReadPos);
			memcpy(pOutput, pNielsen->bBuffer + pNielsen->nReadPos, nPart);
			pNielsen->nReadPos = (pNielsen->nReadPos + nPart) % NIELSEN_BUFFER;
			pNielsen->nBytes -= nPart;
		}
		LeaveCriticalSection(&pNielsen->cs);
		pOutput += nPart;
		nLength -= nPart;
		if (WaitForMultipleObjects(2, hEvents, FALSE, nPart ? 0 : INFINITE) == WAIT_OBJECT_0)
			return FALSE;
	}
	return TRUE;
}

static void WriteWAVHeader(PWAVFILE pWAV)
{
	BYTE bHeader[44];
	DWORD dwWritten;

	memcpy(bHeader, "RIFF", 4);
	*(DWORD *)(bHeader + 4) = pWAV->dwBytes + 36;
	memcpy(bHeader + 8, "WAVEfmt ", 8);
	*(DWORD *)(bHeader + 16) = 16;
	*(WORD *)(bHeader + 20) = 1;		// PCM
	*(WORD *)(bHeader + 22) = 2;
	*(DWORD *)(bHeader + 24) = pWAV->nSampleRate;
	*(DWORD *)(bHeader + 28) = pWAV->nSampleRate * 4;
	*(WORD *)(bHeader + 32) = 4;
	*(WORD *)(bHeader + 34) = 16;
	memcpy(bHeader + 36, "data", 4);
	*(DWORD *)(bHeader + 40) = pWAV->dwBytes;
	SetFilePointer(pWAV->hFile, 0, NULL, FILE_BEGIN);
	WriteFile(pWAV->hFile, bHeader, sizeof(bHeader), &dwWritten, NULL);
}

static BOOL OpenWAVFile(PWAVFILE pWAV, int nSampleRate)
{
	SYSTEMTIME st;
	int nLength;

	GetLocalTime(&st);
	nLength = GetTempPath(sizeof(pWAV->szFile) - 64, pWAV->szFile);
	if (nLength == 0 || nLength > sizeof(pWAV->szFile) - 64)
		return FALSE;
	wsprintf(pWAV->szFile + nLength, "TSReader-Nielsen-%d-%04d%02d%02d-%02d%02d%02d.wav", GetCurrentProcessId(),
		     st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
	pWAV->hFile = CreateFile(pWAV->szFile, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (pWAV->hFile == INVALID_HANDLE_VALUE)
		return FALSE;
	pWAV->nSampleRate = nSampleRate;
	pWAV->dwBytes = 0;
	WriteWAVHeader(pWAV);
	return TRUE;
}

// What the decoder writes for a WAV file. nRow -1: only to be deleted
static const struct
{
	const char * szExtension;
	int nRow;
} nielsenfiles[] =
{
	".ch0.n2.log", -1,
	".ch0.n2.txt", 0,
	".ch0.N6.log", -1,
	".ch0.N6.reduced.txt", 2,
	".ch1.n2.log", -1,
	".ch1.n2.txt", 1,
	".ch1.N6.log", -1,
	".ch1.N6.reduced.txt", 3,
	".sdk.log", -1,
};

// Field nField of a line with commas, without the spaces around it
static BOOL GetNielsenField(const char * szLine, int nField, char * szOutput, int nSize)
{
	int nLength = 0;

	while (nField--)
	{
		szLine = strchr(szLine, ',');
		if (szLine == NULL)
			return FALSE;
		szLine++;
	}
	while (*szLine == ' ' || *szLine == '\t')
		szLine++;
	while (szLine[nLength] != '\0' && strchr(",\r\n", szLine[nLength]) == NULL && nLength < nSize - 1)
	{
		szOutput[nLength] = szLine[nLength];
		nLength++;
	}
	while (nLength && szOutput[nLength - 1] == ' ')
		nLength--;
	szOutput[nLength] = '\0';
	return nLength != 0;
}

BOOL Nielsen_ParseFile(const char * szFile, int nRow, PNIELSENCODES pCodes)
{
	BOOL fN6 = nRow >= 2;
	const char * szHeader = fN6 ? "Channel," : "Timestamp,";
	BOOL fHeader = FALSE;
	BOOL fFound = FALSE;
	char szLine[1024];
	FILE * pFile = fopen(szFile, "r");

	if (pFile == NULL)
		return FALSE;
	while (fgets(szLine, sizeof(szLine), pFile) != NULL)
	{
		char szSID[32], szType[32], szChannel[32];

		if (!fHeader)
		{
			fHeader = strncmp(szLine + strspn(szLine, " "), szHeader, strlen(szHeader)) == 0;
			continue;
		}
		// The table ends with the first line that doesn't have its fields
		if (   !GetNielsenField(szLine, fN6 ? 0 : 2, szChannel, sizeof(szChannel))
			|| !GetNielsenField(szLine, 3, szSID, sizeof(szSID))
			|| !GetNielsenField(szLine, fN6 ? 8 : 4, szType, sizeof(szType))
			|| atoi(szSID) <= 0)
			break;
		if (lstrcmp(szType, fN6 ? "0" : "PC") == 0)
			pCodes->row[nRow].nProgramSID = atoi(szSID);
		else if (lstrcmp(szType, fN6 ? "1" : "FD") == 0)
			pCodes->row[nRow].nFinalSID = atoi(szSID);
		else
			continue;
		GetSystemTime(&pCodes->row[nRow].stSeen);
		fFound = TRUE;
	}
	fclose(pFile);
	return fFound;
}

static void RunNielsenDecoder(PWAVFILE pWAV)
{
	char szDecoder[MAX_PATH];
	char szFolder[MAX_PATH];
	char szCommand[MAX_PATH * 2 + 16];
	STARTUPINFO si = {0};
	PROCESS_INFORMATION pi;
	int i;

	WriteWAVHeader(pWAV);
	CloseHandle(pWAV->hFile);
	pWAV->hFile = INVALID_HANDLE_VALUE;

	GetNielsenDecoder(szDecoder, sizeof(szDecoder));
	GetTempPath(sizeof(szFolder), szFolder);
	wsprintf(szCommand, "\"%s\" -i \"%s\"", szDecoder, pWAV->szFile);
	si.cb = sizeof(si);
	if (CreateProcess(szDecoder, szCommand, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, szFolder, &si, &pi))
	{
		HANDLE hWait[2];

		hWait[0] = pi.hProcess;
		hWait[1] = pNielsen->hStop;
		if (WaitForMultipleObjects(2, hWait, FALSE, NIELSEN_DECODER_TIMEOUT) != WAIT_OBJECT_0)
		{
			TerminateProcess(pi.hProcess, 1);
			WaitForSingleObject(pi.hProcess, 1000);
		}
		CloseHandle(pi.hThread);
		CloseHandle(pi.hProcess);
	}
	else
	{
		char szTemp[MAX_PATH + 64];

		wsprintf(szTemp, "TSReader: %s didn't start GLE=%d\n", szDecoder, GetLastError());
		OutputDebugString(szTemp);
	}

	DeleteFile(pWAV->szFile);
	for (i = 0; i < sizeof(nielsenfiles) / sizeof(nielsenfiles[0]); i++)
	{
		char szFile[MAX_PATH + 32];

		wsprintf(szFile, "%s%s", pWAV->szFile, nielsenfiles[i].szExtension);
		if (nielsenfiles[i].nRow != -1)
		{
			EnterCriticalSection(&pNielsen->cs);
			Nielsen_ParseFile(szFile, nielsenfiles[i].nRow, &pNielsen->codes);
			LeaveCriticalSection(&pNielsen->cs);
		}
		DeleteFile(szFile);
	}
}

static DWORD WINAPI NielsenThread(LPVOID lpv)
{
	a52_state_t * pState = a52_init(0);
	WAVFILE wav;
	BYTE bFrame[3840];
	int nHave = 0;								// bytes in bFrame

	wav.hFile = INVALID_HANDLE_VALUE;
	while (pState != NULL)
	{
		int nFlags, nSampleRate, nBitRate, nFrame, nSecond;
		sample_t level = 1, bias = 384;			// what float2s16_2 needs
		int i;

		if (!ReadNielsenData(bFrame + nHave, 7 - nHave))
			break;
		nHave = 7;
		nFrame = a52_syncinfo(bFrame, &nFlags, &nSampleRate, &nBitRate);
		if (nFrame <= 7 || nFrame > sizeof(bFrame))
		{
			memmove(bFrame, bFrame + 1, --nHave);
			continue;
		}
		if (!ReadNielsenData(bFrame + nHave, nFrame - nHave))
			break;
		nHave = 0;

		nFlags = A52_STEREO | A52_ADJUST_LEVEL;
		if (a52_frame(pState, bFrame, &nFlags, &level, bias))
			continue;
		if (wav.hFile != INVALID_HANDLE_VALUE && wav.nSampleRate != nSampleRate)
		{
			CloseHandle(wav.hFile);
			DeleteFile(wav.szFile);
			wav.hFile = INVALID_HANDLE_VALUE;
		}
		if (wav.hFile == INVALID_HANDLE_VALUE && !OpenWAVFile(&wav, nSampleRate))
		{
			if (WaitForSingleObject(pNielsen->hStop, 1000) == WAIT_OBJECT_0)
				break;
			continue;
		}
		nSecond = wav.dwBytes / (nSampleRate * 4);
		for (i = 0; i < 6 && !a52_block(pState); i++)
		{
			int16_t samples[256 * 2];
			DWORD dwWritten = 0;

			float2s16_2(a52_samples(pState), samples);
			WriteFile(wav.hFile, samples, sizeof(samples), &dwWritten, NULL);
			wav.dwBytes += dwWritten;
		}
		if ((int)(wav.dwBytes / (nSampleRate * 4)) != nSecond)
		{
			nSecond = wav.dwBytes / (nSampleRate * 4);
			PostMessage(pNielsen->hDlg, WM_NIELSEN, nSecond, nSecond >= NIELSEN_SECONDS);
			if (nSecond >= NIELSEN_SECONDS)
			{
				RunNielsenDecoder(&wav);
				PostMessage(pNielsen->hDlg, WM_NIELSEN, 0, FALSE);
			}
		}
	}

	if (wav.hFile != INVALID_HANDLE_VALUE)
	{
		CloseHandle(wav.hFile);
		DeleteFile(wav.szFile);
	}
	if (pState != NULL)
		a52_free(pState);
	return 0;
}

static void DrawNielsenCodes(HWND hDlg, HDC hDC)
{
	static const char * szHeadings[] = {"Channel", "Program Content SID", "Final Distribution SID", "Last Time Seen"};
	static const char * szRows[] = {"N2 Ch0.", "N2 Ch1.", "N6 Ch0.", "N6 Ch1."};
	static const int nColumns[] = {0, 100, 250, 400};
	NIELSENCODES codes;
	RECT rcClient, rcButton;
	SIZE size;
	HDC hMemDC;
	HBITMAP hBitmap, hOldBitmap;
	HFONT hOldFont;
	int nRow, i;

	EnterCriticalSection(&pNielsen->cs);
	codes = pNielsen->codes;
	LeaveCriticalSection(&pNielsen->cs);

	GetClientRect(hDlg, &rcClient);
	GetWindowRect(GetDlgItem(hDlg, IDOK), &rcButton);
	MapWindowPoints(NULL, hDlg, (LPPOINT)&rcButton, 2);
	rcClient.top = rcButton.bottom + 2;
	hMemDC = CreateCompatibleDC(hDC);
	hBitmap = CreateCompatibleBitmap(hDC, rcClient.right, rcClient.bottom - rcClient.top);
	hOldBitmap = SelectObject(hMemDC, hBitmap);
	SetBkMode(hMemDC, TRANSPARENT);
	SetTextColor(hMemDC, RGB(0, 255, 0));
	hOldFont = SelectObject(hMemDC, pNielsen->hFontBold);
	GetTextExtentPoint32(hMemDC, "X", 1, &size);
	for (i = 0; i < 4; i++)
		TextOut(hMemDC, nColumns[i], 0, szHeadings[i], lstrlen(szHeadings[i]));
	SelectObject(hMemDC, pNielsen->hFont);
	for (nRow = 0; nRow < 4; nRow++)
	{
		int y = (nRow + 1) * size.cy;
		char szText[64];

		TextOut(hMemDC, 0, y, szRows[nRow], lstrlen(szRows[nRow]));
		SetTextAlign(hMemDC, TA_CENTER);
		for (i = 0; i < 2; i++)
		{
			int nSID = i ? codes.row[nRow].nFinalSID : codes.row[nRow].nProgramSID;

			if (nSID)
				wsprintf(szText, "%d", nSID);
			else
				lstrcpy(szText, "-");
			TextOut(hMemDC, i ? 325 : 175, y, szText, lstrlen(szText));
		}
		SetTextAlign(hMemDC, TA_LEFT);
		if (codes.row[nRow].stSeen.wYear)
		{
			SYSTEMTIME st;
			FILETIME ftNow, ftSeen;

			GetSystemTime(&st);
			SystemTimeToFileTime(&st, &ftNow);
			SystemTimeToFileTime(&codes.row[nRow].stSeen, &ftSeen);
			if ((*(__int64 *)&ftNow - *(__int64 *)&ftSeen) / 10000000 > NIELSEN_OLD_SECONDS)
				SetTextColor(hMemDC, RGB(255, 0, 0));
			SystemTimeToTzSpecificLocalTime(NULL, &codes.row[nRow].stSeen, &st);
			wsprintf(szText, "%04d/%02d/%02d %02d:%02d:%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
		}
		else
			lstrcpy(szText, "-");
		TextOut(hMemDC, nColumns[3], y, szText, lstrlen(szText));
		SetTextColor(hMemDC, RGB(0, 255, 0));
	}
	BitBlt(hDC, 0, rcClient.top, rcClient.right, rcClient.bottom - rcClient.top, hMemDC, 0, 0, SRCCOPY);
	SelectObject(hMemDC, hOldFont);
	SelectObject(hMemDC, hOldBitmap);
	DeleteObject(hBitmap);
	DeleteDC(hMemDC);
}

static void FreeNielsen()
{
	PNIELSEN pOld = pNielsen;

	if (pOld == NULL)
		return;
	InterlockedExchange(&nNielsenPID, -1);
	while (fNielsenBusy)
		Sleep(1);
	SetEvent(pOld->hStop);
	if (pOld->hThread != NULL)
	{
		WaitForSingleObject(pOld->hThread, INFINITE);
		CloseHandle(pOld->hThread);
	}
	pNielsen = NULL;
	DeleteObject(pOld->hFont);
	DeleteObject(pOld->hFontBold);
	CloseHandle(pOld->hStop);
	CloseHandle(pOld->hData);
	DeleteCriticalSection(&pOld->cs);
	LocalFree(pOld);
	CheckMenuItem(GetMenu(v->hWndMainWindow), ID_VIEW_NIELSENCODES, MF_UNCHECKED | MF_BYCOMMAND);
}

static BOOL CALLBACK NielsenDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	switch (uMsg)
	{
	case WM_INITDIALOG:
		SendDlgItemMessage(hDlg, IDC_NIELSEN_PROGRESS, PBM_SETRANGE, 0, MAKELPARAM(0, NIELSEN_SECONDS));
		return TRUE;
	case WM_NIELSEN:
		SendDlgItemMessage(hDlg, IDC_NIELSEN_PROGRESS, PBM_SETPOS, wParam, 0);
		ShowWindow(GetDlgItem(hDlg, IDC_NIELSEN_DECODING), lParam ? SW_SHOW : SW_HIDE);
		InvalidateRect(hDlg, NULL, FALSE);
		return TRUE;
	case WM_PAINT:
		{
			PAINTSTRUCT ps;
			HDC hDC = BeginPaint(hDlg, &ps);

			if (pNielsen != NULL && pNielsen->hFont != NULL)
				DrawNielsenCodes(hDlg, hDC);
			EndPaint(hDlg, &ps);
		}
		return TRUE;
	case WM_COMMAND:
		if (LOWORD(wParam) == IDOK || LOWORD(wParam) == IDCANCEL)
			DestroyWindow(hDlg);
		break;
	case WM_DESTROY:							// also when TSReader closes
		FreeNielsen();
		break;
	}
	return FALSE;
}

void Nielsen_Stop()
{
	if (pNielsen != NULL)
		DestroyWindow(pNielsen->hDlg);
}

void Viewers_NewMux()
{
	HWND hDlg = NULL;

	StopVideoData();
	InterlockedExchange(&nNielsenPID, -1);
	if (pNielsen != NULL)
		hDlg = pNielsen->hDlg;
	if (hDlg != NULL)
		PostMessage(hDlg, WM_CLOSE, 0, 0);
}

static BOOL Is64BitWindows()
{
	typedef BOOL (WINAPI * td_IsWow64Process)(HANDLE hProcess, PBOOL pfWow64);
	td_IsWow64Process pIsWow64Process = (td_IsWow64Process)GetProcAddress(GetModuleHandle("kernel32"), "IsWow64Process");
	BOOL fWow64 = FALSE;

	return pIsWow64Process != NULL && pIsWow64Process(GetCurrentProcess(), &fWow64) && fWow64;
}

void Nielsen_Toggle(HWND hWnd, int nPMTIndex, int nESIndex)
{
	char szText[256];
	char szPID[32];
	char szChannel[32];
	DWORD dwThreadID;
	HDC hDC;
	int nHeight, nPID;

	if (pNielsen != NULL)
	{
		Nielsen_Stop();
		return;
	}
	if (!Is64BitWindows())
	{
		MessageBox(hWnd, "Nielsen code display is only available on 64-bit Windows operating systems.", gszAppName, MB_ICONSTOP);
		return;
	}
	if (nPMTIndex == -1)
	{
		MessageBox(hWnd, "Before using this function, please select the program you wish to view Nielsen codes from.", gszAppName, MB_ICONSTOP);
		return;
	}
	if (nESIndex == -1)
	{
		for (nESIndex = 0; nESIndex < MAX_ESLIST_ENTRIES; nESIndex++)
		{
			if (v->pat.pmt[nPMTIndex].es[nESIndex].nESPID == 0)
				nESIndex = MAX_ESLIST_ENTRIES;
			else if (IsAC3AudioStream(nPMTIndex, nESIndex))
				break;
		}
	}
	if (nESIndex >= MAX_ESLIST_ENTRIES || !IsAC3AudioStream(nPMTIndex, nESIndex))
	{
		MessageBox(hWnd, "No compatible AC-3 audio streams found", gszAppName, MB_ICONSTOP);
		return;
	}
	nPID = v->pat.pmt[nPMTIndex].es[nESIndex].nESPID;

	pNielsen = LocalAlloc(LPTR, sizeof(NIELSEN));
	if (pNielsen == NULL)
		return;
	InitializeCriticalSection(&pNielsen->cs);
	pNielsen->hStop = CreateEvent(NULL, TRUE, FALSE, NULL);
	pNielsen->hData = CreateEvent(NULL, FALSE, FALSE, NULL);
	hDC = GetDC(hWnd);
	nHeight = -MulDiv(95, GetDeviceCaps(hDC, LOGPIXELSY), 720);
	ReleaseDC(hWnd, hDC);
	pNielsen->hFont = CreateFont(nHeight, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, VARIABLE_PITCH, "Arial Unicode MS");
	pNielsen->hFontBold = CreateFont(nHeight, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, VARIABLE_PITCH, "Arial Unicode MS");

	pNielsen->hDlg = CreateDialogParam(v->hInstance, MAKEINTRESOURCE(IDD_NIELSEN), v->hWndMainWindow, NielsenDlgProc, 0);
	if (pNielsen->hDlg == NULL)
	{
		FreeNielsen();
		return;
	}
	szChannel[0] = '\0';
	if (GetLogicalChannelNumber(v->pat.pmt[nPMTIndex].nProgramNumber))
		FormatLogicalChannelNumber(szChannel, GetLogicalChannelNumber(v->pat.pmt[nPMTIndex].nProgramNumber), "/");
	wsprintf(szPID, v->szOutputPIDFlags, nPID);
	wsprintf(szText, "Nielsen Codes from program %s%d PID %s", szChannel, v->pat.pmt[nPMTIndex].nProgramNumber, szPID);
	SetWindowText(pNielsen->hDlg, szText);
	ShowWindow(pNielsen->hDlg, SW_SHOW);
	pNielsen->hThread = CreateThread(NULL, 0, NielsenThread, NULL, 0, &dwThreadID);
	InterlockedExchange(&nNielsenPID, nPID);
	CheckMenuItem(GetMenu(v->hWndMainWindow), ID_VIEW_NIELSENCODES, MF_CHECKED | MF_BYCOMMAND);
}
#endif PRO
