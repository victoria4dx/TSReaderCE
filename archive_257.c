// archive_257.c - "Record All Programs" features ported from TSReader 2.8.57: files, XML, event log,
// removal of old recordings and the status window. The settings and the packets are in archive.c
#ifdef PRO
#include <windows.h>
#include <commctrl.h>
#include <mmsystem.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>

#include "TSReader.h"
#include "bcdmux.h"
#include "util.h"
#include "charset_257.h"
#include "cs_257.h"
#include "ui_257.h"
#include "charting_257.h"
#include "switches_257.h"
#include "es_parse.h"
#include "archive_257.h"
#include "resource.h"

extern PVARIABLES v;
extern char gszAppName[];
extern BOOL (* GetTunerString)(char * szString);
extern BOOL (* GetSignalString)(char * szString);
extern int  (* GetSyncLossCount)(BOOL fReset);
extern int  (* GetRetuneCount)(BOOL fReset);

char * GetTSRVersion(char * szOutput);
BOOL LocateCurrentProgram(int nPMTIndex, char * szCurrentProgram, char * szDescription,
						  SYSTEMTIME * stStart, SYSTEMTIME * stDuration, BOOL fForDisplay);

#define DATA_FOLDER "data\\"
#define JPG_FOLDER "jpg\\"
#define SECONDS 10000000				// of a FILETIME
#define START_PACKET_TIMEOUT 10000		// ms

static volatile LONG lUsers;			// other threads that are using the archive now

static char * szAudioExtensions[] = {".mp2", ".ac3", ".ec3", ".ac4", ".aac", ".dts", NULL};

// ------------------------------------------------------------------------------------
// Helpers

BOOL Archive_IsProgram(int nPMTIndex)
{
	return v->pat.pmt[nPMTIndex].nProgramNumber != 0 && archive->ap[nPMTIndex] != NULL && archive->ap[nPMTIndex]->fEnabled;
}

BOOL Archive_Enter()
{
	InterlockedIncrement(&lUsers);
	if (v->fArchiveRunning && archive != NULL && archive->fReadyForData)
		return TRUE;
	InterlockedDecrement(&lUsers);
	return FALSE;
}

void Archive_Leave()
{
	InterlockedDecrement(&lUsers);
}

void Archive_WaitForUsers()
{
	while (lUsers != 0)
		Sleep(1);
}

// The thread has to decrement archive->lThreads as the last thing it does
BOOL Archive_StartThread(LPTHREAD_START_ROUTINE pFunction, LPVOID lpv)
{
	DWORD dwThreadID;
	HANDLE hThread;

	InterlockedIncrement(&archive->lThreads);
	hThread = CreateThread(NULL, 0, pFunction, lpv, 0, &dwThreadID);
	if (hThread == NULL)
	{
		InterlockedDecrement(&archive->lThreads);
		return FALSE;
	}
	CloseHandle(hThread);
	return TRUE;
}

void Archive_AddBackslash(char * szFolder)
{
	int nLength = lstrlen(szFolder);

	if (nLength != 0 && szFolder[nLength - 1] != '\\')
		lstrcpy(&szFolder[nLength], "\\");
}

void Archive_ChannelName(int nPMTIndex, char * szOutput)
{
	lstrcpyn(szOutput, archive->ap[nPMTIndex]->szChannelName, 64);
	if (lstrlen(szOutput) == 0)
		wsprintf(szOutput, "%05d", v->pat.pmt[nPMTIndex].nProgramNumber);
}

static void CleanupFileName(char * szFilename)
{
	for ( ; *szFilename; szFilename++)
	{
		if ((BYTE)*szFilename < ' ' || strchr("/\\:*\"<>|?", *szFilename) != NULL)
			*szFilename = ' ';
	}
}

static char * FileNameOf(char * szPath)
{
	char * szSlash = strrchr(szPath, '\\');
	return szSlash == NULL ? szPath : szSlash + 1;
}

static void SetExtension(char * szFile, char * szExtension)
{
	char * szDot = strrchr(FileNameOf(szFile), '.');
	lstrcpy(szDot == NULL ? szFile + lstrlen(szFile) : szDot, szExtension);
}

// c:\folder\name.mpg to c:\folder\data\name.xml. The names leave room for these (see MakeFileName)
static void RelatedFile(char * szOutput, char * szMPEGFile, char * szFolder, char * szExtension)
{
	char * szName = FileNameOf(szMPEGFile);
	int nFolder = szName - szMPEGFile;

	memcpy(szOutput, szMPEGFile, nFolder);
	_snprintf(&szOutput[nFolder], MAX_PATH - 1 - nFolder, "%s%s", szFolder, szName);
	szOutput[MAX_PATH - 1] = '\0';
	SetExtension(szOutput, szExtension);
}

static __int64 ToFileTime(SYSTEMTIME * pst)
{
	__int64 nTime = 0;
	SystemTimeToFileTime(pst, (FILETIME *)&nTime);
	return nTime;
}

static __int64 DurationOf(SYSTEMTIME * pst)
{
	return (__int64)(pst->wHour * 3600 + pst->wMinute * 60 + pst->wSecond) * SECONDS;
}

static __int64 Now()
{
	SYSTEMTIME st;
	GetSystemTime(&st);
	return ToFileTime(&st);
}

// A growing text
typedef struct _tagText
{
	char * sz;
	int nLength, nSize;
} TEXTBUFFER;

static BOOL TextRoom(TEXTBUFFER * pText, int nLength)
{
	if (pText->nLength + nLength + 1 > pText->nSize)
	{
		int nSize = (pText->nLength + nLength + 1) * 2 + 4096;
		char * szNew = pText->sz == NULL ? LocalAlloc(LPTR, nSize) : LocalReAlloc(pText->sz, nSize, LMEM_MOVEABLE | LMEM_ZEROINIT);

		if (szNew == NULL)
			return FALSE;
		pText->sz = szNew;
		pText->nSize = nSize;
	}
	return TRUE;
}

static void TextF(TEXTBUFFER * pText, char * szFormat, ...)
{
	int nLength;
	va_list args;

	va_start(args, szFormat);
	nLength = _vscprintf(szFormat, args);
	va_end(args);
	if (nLength < 0 || !TextRoom(pText, nLength))
		return;
	va_start(args, szFormat);
	pText->nLength += _vsnprintf(pText->sz + pText->nLength, nLength + 1, szFormat, args);
	va_end(args);
}

// <TAG>text</TAG>, escaped
static void TextTag(TEXTBUFFER * pText, char * szTag, char * szText)
{
	TextF(pText, "<%s>", szTag);
	for ( ; *szText; szText++)
	{
		switch (*szText)
		{
		case '&':	TextF(pText, "&amp;"); break;
		case '<':	TextF(pText, "&lt;"); break;
		case '>':	TextF(pText, "&gt;"); break;
		case '\"':	TextF(pText, "&quot;"); break;
		case '\'':	TextF(pText, "&apos;"); break;
		default:
			if (TextRoom(pText, 1))
				pText->sz[pText->nLength++] = (BYTE)*szText < ' ' && *szText != '\t' ? ' ' : *szText;
			break;
		}
	}
	TextF(pText, "</%s>\r\n", szTag);
}

static void Unescape(char * szText)
{
	static const struct { char * szEntity; char c; } entities[] =
		{{"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '\"'}, {"&apos;", '\''}};
	char * szOutput = szText;

	while (*szText)
	{
		int i = 5;

		if (*szText == '&')
		{
			for (i = 0; i < 5; i++)
			{
				if (strncmp(szText, entities[i].szEntity, lstrlen(entities[i].szEntity)) == 0)
					break;
			}
		}
		if (i < 5)
		{
			*szOutput++ = entities[i].c;
			szText += lstrlen(entities[i].szEntity);
		}
		else
			*szOutput++ = *szText++;
	}
	*szOutput = '\0';
}

static BOOL SaveText(char * szFile, TEXTBUFFER * pText, DWORD dwDisposition)
{
	DWORD dwWritten = 0;
	BOOL fRetVal;
	HANDLE hFile = CreateFile(szFile, GENERIC_WRITE, FILE_SHARE_READ, NULL, dwDisposition, FILE_ATTRIBUTE_NORMAL, NULL);

	if (hFile == INVALID_HANDLE_VALUE)
		return FALSE;
	if (dwDisposition == OPEN_ALWAYS)
		SetFilePointer(hFile, 0, NULL, FILE_END);
	fRetVal = WriteFile(hFile, pText->sz, pText->nLength, &dwWritten, NULL) && dwWritten == (DWORD)pText->nLength;
	if (!fRetVal)
	{
		DWORD dwError = GetLastError();
		CloseHandle(hFile);
		SetLastError(dwError);
	}
	else
		CloseHandle(hFile);
	return fRetVal;
}

// With a zero at the end. LocalFree it
static char * LoadText(char * szFile)
{
	char * szText = NULL;
	DWORD dwSize, dwRead = 0;
	HANDLE hFile = CreateFile(szFile, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);

	if (hFile == INVALID_HANDLE_VALUE)
		return NULL;
	dwSize = GetFileSize(hFile, NULL);
	if (dwSize < 16 * 1024 * 1024)
		szText = LocalAlloc(LPTR, dwSize + 1);
	if (szText != NULL)
		ReadFile(hFile, szText, dwSize, &dwRead, NULL);
	CloseHandle(hFile);
	return szText;
}

// ------------------------------------------------------------------------------------
// MD5 (RFC 1321)

static void MD5_Init(ARCHIVEMD5 * pMD5)
{
	pMD5->ullLength = 0;
	pMD5->dwState[0] = 0x67452301;
	pMD5->dwState[1] = 0xefcdab89;
	pMD5->dwState[2] = 0x98badcfe;
	pMD5->dwState[3] = 0x10325476;
}

static void MD5_Block(DWORD * dwState, const BYTE * pBlock)
{
	static const DWORD k[64] = {
		0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
		0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
		0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
		0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
		0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
		0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
		0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
		0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
	static const BYTE r[4][4] = {{7, 12, 17, 22}, {5, 9, 14, 20}, {4, 11, 16, 23}, {6, 10, 15, 21}};
	DWORD a = dwState[0], b = dwState[1], c = dwState[2], d = dwState[3];
	DWORD w[16];
	int i;

	memcpy(w, pBlock, 64);
	for (i = 0; i < 64; i++)
	{
		DWORD f, dwTemp;
		int g;

		switch (i / 16)
		{
		case 0:		f = (b & c) | (~b & d); g = i; break;
		case 1:		f = (d & b) | (~d & c); g = (5 * i + 1) & 15; break;
		case 2:		f = b ^ c ^ d; g = (3 * i + 5) & 15; break;
		default:	f = c ^ (b | ~d); g = (7 * i) & 15; break;
		}
		dwTemp = d;
		d = c;
		c = b;
		b += _rotl(a + f + k[i] + w[g], r[i / 16][i & 3]);
		a = dwTemp;
	}
	dwState[0] += a;
	dwState[1] += b;
	dwState[2] += c;
	dwState[3] += d;
}

static void MD5_Add(ARCHIVEMD5 * pMD5, const BYTE * pData, int nLength)
{
	int nFill = (int)(pMD5->ullLength & 63);

	pMD5->ullLength += nLength;
	if (nFill)
	{
		int nCopy = min(64 - nFill, nLength);

		memcpy(&pMD5->bBlock[nFill], pData, nCopy);
		pData += nCopy;
		nLength -= nCopy;
		if (nFill + nCopy < 64)
			return;
		MD5_Block(pMD5->dwState, pMD5->bBlock);
	}
	for ( ; nLength >= 64; nLength -= 64, pData += 64)
		MD5_Block(pMD5->dwState, pData);
	memcpy(pMD5->bBlock, pData, nLength);
}

// Leaves pMD5 as it is
static void MD5_Result(ARCHIVEMD5 * pMD5, char * szOutput)
{
	static const BYTE bPadding[64] = {0x80};
	ARCHIVEMD5 md5 = *pMD5;
	ULONGLONG ullBits = md5.ullLength * 8;
	int i;

	MD5_Add(&md5, bPadding, 1 + (int)((119 - (md5.ullLength & 63)) & 63));
	MD5_Add(&md5, (BYTE *)&ullBits, 8);
	for (i = 0; i < 16; i++)
		wsprintf(&szOutput[i * 2], "%02x", ((BYTE *)md5.dwState)[i]);
}

// ------------------------------------------------------------------------------------
// Events: shown in the status window, warnings and errors are also mailed

static void LogEvent(PEVENTLIST pEvent)
{
	char szFile[MAX_PATH];
	TEXTBUFFER text = {0};

	if (_snprintf(szFile, sizeof(szFile), "%s%sArchive-%s-%04d-%02d-%02d.log", archive->szLogFolder,
				  archive->szLogFolder[max(lstrlen(archive->szLogFolder) - 1, 0)] == '\\' ? "" : "\\",
				  lstrlen(v->szProfileName) ? v->szProfileName : "Default",
				  pEvent->stEvent.wYear, pEvent->stEvent.wMonth, pEvent->stEvent.wDay) >= sizeof(szFile))
		return;
	szFile[sizeof(szFile) - 1] = '\0';
	TextF(&text, "%04d-%02d-%02d %02d:%02d:%02d %s", pEvent->stEvent.wYear, pEvent->stEvent.wMonth, pEvent->stEvent.wDay,
		  pEvent->stEvent.wHour, pEvent->stEvent.wMinute, pEvent->stEvent.wSecond, pEvent->szShort);
	if (lstrlen(pEvent->szLong))
		TextF(&text, " (%s)", pEvent->szLong);
	TextF(&text, "\r\n");
	if (text.sz != NULL && !SaveText(szFile, &text, OPEN_ALWAYS))
		OutputDebugString("TSReader: Archive - can't write the log file\n");
	LocalFree(text.sz);
}

// Counts the mails of this hour. FALSE if there were enough
static BOOL EmailAllowed(SYSTEMTIME * pst)
{
	int nHour = pst->wDay * 24 + pst->wHour;

	if (!archive->fEmailLimit)
		return TRUE;
	if (nHour != archive->nEmailHour)
	{
		archive->nEmailHour = nHour;
		archive->nEmails = 0;
	}
	if (archive->nEmails >= archive->nEmailLimitCount)
	{
		OutputDebugString("TSReader: Archive - too many messages in 1 hour\n");
		return FALSE;
	}
	archive->nEmails++;
	return TRUE;
}

void ArchiveEventListWrite(int nIcon, char * szShortStatus, char * szLongStatus)
{
	EVENTLIST el;
	BOOL fMail;

	memset(&el, 0, sizeof(el));
	el.nEventType = nIcon;
	GetSystemTime(&el.stEvent);
	lstrcpyn(el.szShort, szShortStatus, sizeof(el.szShort));
	lstrcpyn(el.szLong, szLongStatus, sizeof(el.szLong));

	EnterCriticalSection(&archive->csEventList);
	memmove(&archive->eventlist[1], &archive->eventlist[0], sizeof(EVENTLIST) * (MAX_EVENTS - 1));
	archive->eventlist[0] = el;
	if (archive->fLogEnabled)
		LogEvent(&el);
	fMail = nIcon > EVENT_ICON_INFORMATION && EmailAllowed(&el.stEvent);
	LeaveCriticalSection(&archive->csEventList);
	if (archive->hWndStatus != NULL)
		InvalidateRect(archive->hWndStatus, NULL, FALSE);

	if (fMail)
	{
		PEVENTEMAILITEM pEmail = NewEmail(NULL);

		if (pEmail != NULL)
		{
			memcpy(&pEmail->el, &el, sizeof(EVENTLIST));
			lstrcpy(pEmail->szSubjectPrefix, v->szArchiveMailSubjectPrefix);
			SendEmail(pEmail);
		}
	}
}

void Archive_EventF(int nIcon, char * szFormat, ...)
{
	char szText[1024];
	va_list args;

	va_start(args, szFormat);
	_vsnprintf(szText, sizeof(szText) - 1, szFormat, args);
	va_end(args);
	szText[sizeof(szText) - 1] = '\0';
	// What doesn't fit into the list is still in the mail and in the log file
	ArchiveEventListWrite(nIcon, szText, lstrlen(szText) >= 128 ? szText : "");
}

// ------------------------------------------------------------------------------------
// The output file

static void WriteError(int nPMTIndex, DWORD dwError)
{
	PARCHIVEPROGRAM ap = archive->ap[nPMTIndex];

	ap->nWriteErrors++;
	if (ap->dwLastWriteError == 0 || GetTickCount() - ap->dwLastWriteError > 60000)
	{
		ap->dwLastWriteError = GetTickCount() | 1;
		Archive_EventF(EVENT_ICON_STOP, "WriteFileEx returned %d on channel %d", dwError, v->pat.pmt[nPMTIndex].nProgramNumber);
	}
}

static void CALLBACK FileIOCompletionRoutine(DWORD dwErrorCode, DWORD dwNumberOfBytesTransfered, LPOVERLAPPED lpOverlapped)
{
	int nPMTIndex = (int)lpOverlapped->hEvent;
	PARCHIVEPROGRAM ap = archive->ap[nPMTIndex];
	int i = lpOverlapped - ap->overlappedWrites;

	if (i < 0 || i >= MAX_ASYNC_IO)
	{
		Archive_EventF(EVENT_ICON_STOP, "I/O:    %s - Unable to locate overlapped I/O", ap->szChannelName);
		return;
	}
	if (dwErrorCode != 0 || dwNumberOfBytesTransfered != (DWORD)ap->nWriteBufferOffset[i])
		WriteError(nPMTIndex, dwErrorCode);
	ap->hAsyncOutputFile[i] = NULL;
	ap->nWriteBufferOffset[i] = 0;
	ap->fWritePending[i] = FALSE;
}

static void FlushBufferData(int nPMTIndex)
{
	PARCHIVEPROGRAM ap = archive->ap[nPMTIndex];
	int i = ap->nCurrentAsyncIO;
	int nLength = ap->nWriteBufferOffset[i];
	BOOL fWritten;

	if (nLength == 0 || ap->fWritePending[i])
		return;
	if (ap->hOutputFile == INVALID_HANDLE_VALUE)
	{
		ap->nWriteBufferOffset[i] = 0;
		return;
	}

	if (archive->fNonOverlapped)
	{
		DWORD dwWritten = 0;

		fWritten = WriteFile(ap->hOutputFile, ap->pBlockBuffer[i], nLength, &dwWritten, NULL) && dwWritten == (DWORD)nLength;
	}
	else
	{
		memset(&ap->overlappedWrites[i], 0, sizeof(OVERLAPPED));
		ap->overlappedWrites[i].Offset = ap->lnCurrentFileWritePtr.LowPart;
		ap->overlappedWrites[i].OffsetHigh = ap->lnCurrentFileWritePtr.HighPart;
		ap->overlappedWrites[i].hEvent = (HANDLE)nPMTIndex;
		ap->hAsyncOutputFile[i] = ap->hOutputFile;
		ap->fWritePending[i] = TRUE;
		fWritten = WriteFileEx(ap->hOutputFile, ap->pBlockBuffer[i], nLength, &ap->overlappedWrites[i], FileIOCompletionRoutine);
	}
	if (!fWritten)
	{
		WriteError(nPMTIndex, GetLastError());
		ap->hAsyncOutputFile[i] = NULL;
		ap->nWriteBufferOffset[i] = 0;
		ap->fWritePending[i] = FALSE;
		return;
	}
	MD5_Add(&ap->md5, ap->pBlockBuffer[i], nLength);
	if (archive->fNonOverlapped)
		ap->nWriteBufferOffset[i] = 0;

	EnterCriticalSection(&ap->csThumbnailList);
	ap->lnCurrentFileWritePtr.QuadPart += nLength;
	LeaveCriticalSection(&ap->csThumbnailList);
	ap->nCurrentAsyncIO = (i + 1) % MAX_ASYNC_IO;
}

// Whether a whole packet can be buffered: half of one would damage the rest of the file
static BOOL IsRoom(PARCHIVEPROGRAM ap, int nLength)
{
	int i = ap->nCurrentAsyncIO;

	if (ap->fWritePending[i])
		return FALSE;
	return archive->nBlockSize * 1024 - ap->nWriteBufferOffset[i] >= nLength || !ap->fWritePending[(i + 1) % MAX_ASYNC_IO];
}

void WriteArchiveBlockBuffer(int nPMTIndex, BYTE * pData, int nLength)
{
	PARCHIVEPROGRAM ap = archive->ap[nPMTIndex];

	if (ap->hOutputFile == INVALID_HANDLE_VALUE)
		return;
	if (!IsRoom(ap, nLength))
	{
		// All buffers are being written: wait a bit, the pipe holds the data meanwhile
		DWORD dwStart = GetTickCount();
		DWORD dwWait = (ap->nStatus & STATUS_NO_ASYNC_IO) ? 0 : 1000;

		do
			SleepEx(dwWait ? 10 : 0, TRUE);
		while (!IsRoom(ap, nLength) && GetTickCount() - dwStart < dwWait);
		if (!IsRoom(ap, nLength))
		{
			SET_STATUS(ap, STATUS_NO_ASYNC_IO);
			return;
		}
	}
	if (ap->nStatus & STATUS_NO_ASYNC_IO)
		CLEAR_STATUS(ap, STATUS_NO_ASYNC_IO);

	while (nLength > 0)
	{
		int i = ap->nCurrentAsyncIO;
		int nCopy = min(nLength, archive->nBlockSize * 1024 - ap->nWriteBufferOffset[i]);

		memcpy(&ap->pBlockBuffer[i][ap->nWriteBufferOffset[i]], pData, nCopy);
		ap->nWriteBufferOffset[i] += nCopy;
		pData += nCopy;
		nLength -= nCopy;
		if (ap->nWriteBufferOffset[i] == archive->nBlockSize * 1024)
			FlushBufferData(nPMTIndex);
	}
}

static BOOL IsWriting(PARCHIVEPROGRAM ap, HANDLE hFile)
{
	int i;

	for (i = 0; i < MAX_ASYNC_IO; i++)
	{
		if (ap->fWritePending[i] && ap->hAsyncOutputFile[i] == hFile)
			return TRUE;
	}
	return FALSE;
}

static void CloseOutputFile(PARCHIVEPROGRAM ap, HANDLE * phFile)
{
	DWORD dwStart = GetTickCount();

	if (*phFile != NULL && *phFile != INVALID_HANDLE_VALUE)
	{
		while (IsWriting(ap, *phFile) && GetTickCount() - dwStart < 10000)
			SleepEx(5, TRUE);
		if (IsWriting(ap, *phFile))
		{
			CancelIo(*phFile);
			dwStart = GetTickCount();
			while (IsWriting(ap, *phFile) && GetTickCount() - dwStart < 5000)
				SleepEx(5, TRUE);
		}
		CloseHandle(*phFile);
	}
	*phFile = NULL;
}

void CheckOutstandingFileCloses()
{
	int nPMTIndex;

	FOR_EACH_RECORDED(nPMTIndex)
	{
		PARCHIVEPROGRAM ap = archive->ap[nPMTIndex];

		if (ap->hPriorOutputFile != NULL && !IsWriting(ap, ap->hPriorOutputFile))
			CloseOutputFile(ap, &ap->hPriorOutputFile);
	}
}

// "<folder>\<channel>_yyyymmdd_hhmmss_<program>.mpg", short enough for the names that are derived from it
static void MakeFileName(int nPMTIndex, SYSTEMTIME * pst, char * szProgram, char * szOutput)
{
	char szName[64 + 32 + 1024 + 8];
	char szChannelName[64];
	int nRoom;

	lstrcpyn(szOutput, archive->ap[nPMTIndex]->szOutputLocation, MAX_PATH - 100);
	Archive_AddBackslash(szOutput);
	Archive_ChannelName(nPMTIndex, szChannelName);
	wsprintf(szName, "%s_%04d%02d%02d_%02d%02d%02d", szChannelName, pst->wYear, pst->wMonth, pst->wDay, pst->wHour, pst->wMinute, pst->wSecond);
	if (lstrlen(szProgram))
	{
		lstrcat(szName, "_");
		lstrcat(szName, szProgram);
	}
	nRoom = MAX_PATH - 1 - lstrlen(szOutput) - lstrlen(DATA_FOLDER) - 12;
	if (lstrlen(szName) > nRoom)
		szName[nRoom] = '\0';
	CleanupFileName(szName);
	lstrcat(szOutput, szName);
	lstrcat(szOutput, ".mpg");
}

static void CloseCaptionFiles(PARCHIVEPROGRAM ap)
{
	int i;

	for (i = 0; i < MAX_CAPTION_CHANNELS; i++)
	{
		if (ap->hCaptionOutputFile[i] != NULL)
		{
			CloseHandle(ap->hCaptionOutputFile[i]);
			ap->hCaptionOutputFile[i] = NULL;
			if (ap->nCaptionProgramBytes[i] == 0 && !DeleteFile(ap->szCaptionOutputFilename[i]))
				Archive_EventF(EVENT_ICON_WARNING, "Can't delete %s GLE = %d", ap->szCaptionOutputFilename[i], GetLastError());
		}
	}
}

static void OpenCaptionFiles(PARCHIVEPROGRAM ap)
{
	int i;

	// The channel that is selected and the pictures that wait for others stay: the text continues in the new file
	for (i = 0; i < MAX_CAPTION_CHANNELS; i++)
	{
		char szExtension[16];

		ap->nCaptionOutputPosition[i] = 0;
		ap->nCaptionProgramBytes[i] = 0;
		if (archive->fNoCaptions)
			continue;
		wsprintf(szExtension, i < 4 ? ".cc%d.txt" : ".text%d.txt", (i & 3) + 1);
		RelatedFile(ap->szCaptionOutputFilename[i], ap->szOutputFileName, DATA_FOLDER, szExtension);
		ap->hCaptionOutputFile[i] = CreateFile(ap->szCaptionOutputFilename[i], GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
		if (ap->hCaptionOutputFile[i] == INVALID_HANDLE_VALUE)
			ap->hCaptionOutputFile[i] = NULL;
	}
}

// ---- Audio streams in their own files ----

void Archive_SetupAudio(int nPMTIndex)
{
	PARCHIVEPROGRAM ap = archive->ap[nPMTIndex];
	int nES;

	ap->nAudio = 0;
	if (!ap->fAudioFiles)
		return;
	for (nES = 0; nES < MAX_ESLIST_ENTRIES && v->pat.pmt[nPMTIndex].es[nES].nESPID != 0 && ap->nAudio < MAX_ARCHIVE_AUDIO; nES++)
	{
		char * szExtension = NULL;

		switch (v->pat.pmt[nPMTIndex].es[nES].nStreamType)
		{
		case 0x03:
		case 0x04:
			szExtension = ".mp2";
			break;
		case 0x0f:
		case 0x11:
			szExtension = ".aac";
			break;
		default:
			if (IsEAC3AudioStream(nPMTIndex, nES))
				szExtension = ".ec3";
			else if (IsAC4AudioStream(nPMTIndex, nES))
				szExtension = ".ac4";
			else if (IsAC3AudioStream(nPMTIndex, nES))
				szExtension = ".ac3";
			else if (IsDTSAudioStream(nPMTIndex, nES))
				szExtension = ".dts";
			break;
		}
		if (szExtension != NULL)
		{
			ARCHIVEAUDIO * pAudio = &ap->audio[ap->nAudio++];

			pAudio->nPID = v->pat.pmt[nPMTIndex].es[nES].nESPID;
			pAudio->nESIndex = nES;
			lstrcpy(pAudio->szExtension, szExtension);
		}
	}
}

static void FlushAudio(ARCHIVEAUDIO * pAudio)
{
	DWORD dwWritten = 0;

	if (pAudio->hFile != NULL && pAudio->nFill)
		WriteFile(pAudio->hFile, pAudio->bBuffer, pAudio->nFill, &dwWritten, NULL);
	pAudio->ullWritten += dwWritten;
	pAudio->nFill = 0;
}

static void CloseAudioFiles(PARCHIVEPROGRAM ap)
{
	int i;

	for (i = 0; i < ap->nAudio; i++)
	{
		ARCHIVEAUDIO * pAudio = &ap->audio[i];

		if (pAudio->hFile != NULL)
		{
			FlushAudio(pAudio);
			CloseHandle(pAudio->hFile);
			pAudio->hFile = NULL;
			if (pAudio->ullWritten == 0)
				DeleteFile(pAudio->szFilename);
		}
	}
}

static void OpenAudioFiles(PARCHIVEPROGRAM ap)
{
	int i;

	for (i = 0; i < ap->nAudio; i++)
	{
		ARCHIVEAUDIO * pAudio = &ap->audio[i];
		char szExtension[16];

		wsprintf(szExtension, "_%d%s", pAudio->nESIndex + 1, pAudio->szExtension);
		RelatedFile(pAudio->szFilename, ap->szOutputFileName, "", szExtension);
		pAudio->fStarted = FALSE;
		pAudio->nFill = pAudio->nSkip = 0;
		pAudio->ullWritten = 0;
		pAudio->hFile = CreateFile(pAudio->szFilename, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
		if (pAudio->hFile == INVALID_HANDLE_VALUE)
		{
			pAudio->hFile = NULL;
			Archive_EventF(EVENT_ICON_WARNING, "Unable to open %s - GLE = %d", pAudio->szFilename, GetLastError());
		}
	}
}

void Archive_AudioPacket(int nPMTIndex, BYTE * pPacket, int nPID)
{
	PARCHIVEPROGRAM ap = archive->ap[nPMTIndex];
	int nOffset = (pPacket[3] & 0x20) ? 5 + pPacket[4] : 4;
	int i;

	if (!(pPacket[3] & 0x10) || nOffset >= 188)
		return;
	for (i = 0; i < ap->nAudio; i++)
	{
		ARCHIVEAUDIO * pAudio = &ap->audio[i];
		BYTE * pData = &pPacket[nOffset];
		int nLength = 188 - nOffset;

		if (pAudio->nPID != nPID || pAudio->hFile == NULL)
			continue;
		if (pPacket[1] & 0x40)
		{
			if (nLength < 9 || pData[0] != 0 || pData[1] != 0 || pData[2] != 1)
				continue;
			pAudio->fStarted = TRUE;
			pAudio->nSkip = 9 + pData[8];
		}
		if (!pAudio->fStarted)
			continue;
		if (pAudio->nSkip)
		{
			int nSkip = min(pAudio->nSkip, nLength);

			pAudio->nSkip -= nSkip;
			pData += nSkip;
			nLength -= nSkip;
		}
		if (pAudio->nFill + nLength > sizeof(pAudio->bBuffer))
			FlushAudio(pAudio);
		memcpy(&pAudio->bBuffer[pAudio->nFill], pData, nLength);
		pAudio->nFill += nLength;
	}
}

// ---- Captions of H.264 and H.265 ----

static void PictureUserData(BYTE * pUserData, int nLength, void * pContext)
{
	// Only "GA94" type 3 is captions: AFD and others would only cost time
	if (nLength >= 6 && nLength <= MAX_CAPTION_USER_DATA && memcmp(pUserData, "GA94\x03", 5) == 0)
		WriteUserData((int)pContext, pUserData, nLength);
}

void Archive_FlushPictures(int nPMTIndex)
{
	CaptionQueue_Flush(&archive->ap[nPMTIndex]->captions, PictureUserData, (void *)nPMTIndex);
}

// The captions have to be written in the order the pictures are shown
void Archive_PictureCaptions(int nPMTIndex, BYTE * pES, int nLength, __int64 nPTS, __int64 nDTS)
{
	PARCHIVEPROGRAM ap = archive->ap[nPMTIndex];

	ap->nFrameCount++;
	CaptionQueue_Picture(&ap->captions, pES, nLength, ap->nVideoStreamType == 0x24, nPTS, nDTS, PictureUserData, (void *)nPMTIndex);
}

// ------------------------------------------------------------------------------------
// The XML file of a recording and "data\*.events", from which it can be made after a crash

static void SetOffsets(TEXTBUFFER * pText)
{
	TIME_ZONE_INFORMATION tzi;
	SYSTEMTIME stUTC, stLocal;
	int nMinutes;

	GetTimeZoneInformation(&tzi);
	TextF(pText, "<UTC-OFFSET>%s%d%02d</UTC-OFFSET>\r\n", tzi.Bias > 0 ? "-" : "", abs(tzi.Bias) / 60, abs(tzi.Bias) % 60);
	GetSystemTime(&stUTC);
	SystemTimeToTzSpecificLocalTime(NULL, &stUTC, &stLocal);
	nMinutes = (int)((ToFileTime(&stLocal) - ToFileTime(&stUTC)) / SECONDS / 60);
	TextF(pText, "<LOCAL-TO-UTC-OFFSET>%s%d%02d</LOCAL-TO-UTC-OFFSET>\r\n", nMinutes < 0 ? "-" : "", abs(nMinutes) / 60, abs(nMinutes) % 60);
}

// ap can be one that has been put together from an .events file: then nPMTIndex is -1
static BOOL WriteXMLFile(PARCHIVEPROGRAM ap, int nPMTIndex, int nProgramNumber, char * szNextFile, char * szChannelName)
{
	char szXMLName[MAX_PATH], szTemp[1024];
	TEXTBUFFER text = {0};
	BOOL fWritten;
	int i;

	TextF(&text, "<?xml version=\"1.0\" encoding=\"ISO-8859-1\" ?>\r\n<EVENT>\r\n");
	TextTag(&text, "CHANNEL", szChannelName);
	TextF(&text, "<SCHEDULED-START-DATE>%04d/%02d/%02d</SCHEDULED-START-DATE>\r\n", ap->stCurrentStart.wYear, ap->stCurrentStart.wMonth, ap->stCurrentStart.wDay);
	TextF(&text, "<SCHEDULED-START-TIME>%02d:%02d:%02d</SCHEDULED-START-TIME>\r\n", ap->stCurrentStart.wHour, ap->stCurrentStart.wMinute, ap->stCurrentStart.wSecond);
	TextF(&text, "<ACTUAL-START-DATE>%04d/%02d/%02d</ACTUAL-START-DATE>\r\n", ap->stActualStart.wYear, ap->stActualStart.wMonth, ap->stActualStart.wDay);
	TextF(&text, "<ACTUAL-START-TIME>%02d:%02d:%02d</ACTUAL-START-TIME>\r\n", ap->stActualStart.wHour, ap->stActualStart.wMinute, ap->stActualStart.wSecond);
	TextF(&text, "<DURATION>%02d:%02d:%02d</DURATION>\r\n", ap->stCurrentDuration.wHour, ap->stCurrentDuration.wMinute, ap->stCurrentDuration.wSecond);
	if (ap->nFrameCount != 0)
		TextF(&text, "<FRAME-COUNT>%d</FRAME-COUNT>\r\n", ap->nFrameCount);
	TextTag(&text, "PROGRAM", ap->szCurrentProgram);
	if (lstrlen(archive->szHostName))
		TextTag(&text, "HOST-NAME", archive->szHostName);
	TextTag(&text, "ARCHIVER-VERSION", GetTSRVersion(szTemp));
	TextF(&text, "<ARCHIVER-BUILD-DATE-TIME>%s %s</ARCHIVER-BUILD-DATE-TIME>\r\n", __DATE__, __TIME__);
	TextTag(&text, "DESCRIPTION", ap->szCurrentDescription);
	if (lstrlen(ap->szPriorFileName))
		TextTag(&text, "PRIOR-FILE", ap->szPriorFileName);
	if (szNextFile != NULL)
		TextTag(&text, "NEXT-FILE", FileNameOf(szNextFile));
	TextTag(&text, "RATING", ap->szCurrentRating);
	if (nPMTIndex != -1)
	{
		TextF(&text, "<SYNC-LOSSES>%d</SYNC-LOSSES>\r\n", max(v->nSyncLossCount - ap->nSyncLossCount, 0));
		TextF(&text, "<RETUNES>%d</RETUNES>\r\n", max(v->nRetuneCount - ap->nRetuneCount, 0));
		TextF(&text, "<ES-CC-ERRORS>%d</ES-CC-ERRORS>\r\n", max(GetProgramCCorTEICount(nPMTIndex, TRUE) - ap->nContinuityErrorCount, 0));
		TextF(&text, "<ES-TEI-ERRORS>%d</ES-TEI-ERRORS>\r\n", max(GetProgramCCorTEICount(nPMTIndex, FALSE) - ap->nTEIErrorCount, 0));
		TextF(&text, "<SCRAMBLED-PACKETS>%d</SCRAMBLED-PACKETS>\r\n", ap->nScrambledPackets);
		TextF(&text, "<WRITE-ERRORS>%d</WRITE-ERRORS>\r\n", ap->nWriteErrors);
	}
	if (lstrlen(archive->szSource))
		TextTag(&text, "SOURCE", archive->szSource);
	if (lstrlen(archive->szLocation))
		TextTag(&text, "LOCATION", archive->szLocation);
	TextF(&text, "<MPEG-PROGRAM>%d</MPEG-PROGRAM>\r\n", nProgramNumber);
	SetOffsets(&text);
	if (nPMTIndex != -1 && GetTunerString != NULL)
	{
		memset(szTemp, 0, sizeof(szTemp));
		GetTunerString(szTemp);
		TextTag(&text, "TUNER", szTemp);
	}
	if (nPMTIndex != -1 && ap->nWriteErrors == 0)
	{
		MD5_Result(&ap->md5, szTemp);
		TextTag(&text, "MD5", szTemp);
	}
	for (i = 0; i < MAX_CAPTION_CHANNELS; i++)
	{
		if (ap->nCaptionProgramBytes[i] != 0)
		{
			wsprintf(szTemp, "CAPTION-FILE-%d", i + 1);
			TextTag(&text, szTemp, FileNameOf(ap->szCaptionOutputFilename[i]));
		}
	}

	TextF(&text, "<THUMBNAILS>\r\n");
	EnterCriticalSection(&ap->csThumbnailList);
	for (i = 0; ap->tl != NULL && i < MAX_THUMBNAILS && ap->tl[i].fActive; i++)
	{
		PTHUMBNAILLIST pThumbnail = &ap->tl[i];

		TextF(&text, "<THUMBNAIL%d>\r\n", i + 1);
		TextTag(&text, "FILENAME", pThumbnail->szFilename);
		TextF(&text, "<TIME>%02d:%02d:%02d</TIME>\r\n", pThumbnail->st.wHour, pThumbnail->st.wMinute, pThumbnail->st.wSecond);
		TextF(&text, "<DATE>%04d/%02d/%02d</DATE>\r\n", pThumbnail->st.wYear, pThumbnail->st.wMonth, pThumbnail->st.wDay);
		TextF(&text, "<MPEG-OFFSET-H>%u</MPEG-OFFSET-H>\r\n", pThumbnail->lnByteOffset.HighPart);
		TextF(&text, "<MPEG-OFFSET-L>%u</MPEG-OFFSET-L>\r\n", pThumbnail->lnByteOffset.LowPart);
		TextF(&text, "</THUMBNAIL%d>\r\n", i + 1);
		pThumbnail->fActive = FALSE;
	}
	LeaveCriticalSection(&ap->csThumbnailList);
	TextF(&text, "</THUMBNAILS>\r\n</EVENT>\r\n");

	RelatedFile(szXMLName, ap->szOutputFileName, DATA_FOLDER, ".xml");
	fWritten = text.sz != NULL && SaveText(szXMLName, &text, CREATE_ALWAYS);
	if (!fWritten)
		Archive_EventF(EVENT_ICON_STOP, "Unable to open XML file %s - GLE = %d", szXMLName, GetLastError());
	LocalFree(text.sz);
	return fWritten;
}

static void EventsLine(TEXTBUFFER * pText, char * szLine)
{
	int nStart = pText->nLength;

	TextF(pText, "%s", szLine);
	for ( ; nStart < pText->nLength; nStart++)
	{
		if ((BYTE)pText->sz[nStart] < ' ')
			pText->sz[nStart] = ' ';
	}
	TextF(pText, "\r\n");
}

static void WriteEventsFile(int nPMTIndex)
{
	PARCHIVEPROGRAM ap = archive->ap[nPMTIndex];
	char szFile[MAX_PATH], szTemp[64];
	TEXTBUFFER text = {0};

	Archive_ChannelName(nPMTIndex, szTemp);
	EventsLine(&text, szTemp);
	EventsLine(&text, ap->szOutputFileName);
	EventsLine(&text, ap->szCurrentProgram);
	EventsLine(&text, ap->szCurrentDescription);
	TextF(&text, "%04d/%02d/%02d %02d:%02d:%02d\r\n", ap->stCurrentStart.wYear, ap->stCurrentStart.wMonth, ap->stCurrentStart.wDay,
		  ap->stCurrentStart.wHour, ap->stCurrentStart.wMinute, ap->stCurrentStart.wSecond);
	TextF(&text, "%02d:%02d:%02d\r\n", ap->stCurrentDuration.wHour, ap->stCurrentDuration.wMinute, ap->stCurrentDuration.wSecond);
	EventsLine(&text, ap->szCurrentRating);
	TextF(&text, "\r\n");
	RelatedFile(szFile, ap->szOutputFileName, DATA_FOLDER, ".events");
	if (text.sz == NULL || !SaveText(szFile, &text, CREATE_ALWAYS))
		Archive_EventF(EVENT_ICON_WARNING, "Unable to open %s - GLE = %d", szFile, GetLastError());
	LocalFree(text.sz);
}

// From the thumbnail threads
BOOL GetArchiveThumbnailName(int nPMTIndex, char * szThumbnailName)
{
	BOOL fRetVal = FALSE;
	PARCHIVEPROGRAM ap;
	int i;

	if (!Archive_Enter())
		return FALSE;
	if (Archive_IsProgram(nPMTIndex) && !archive->fDontSaveThumbnails)
	{
		SYSTEMTIME st;
		char szName[96], szChannelName[64], szFile[MAX_PATH];

		ap = archive->ap[nPMTIndex];
		GetSystemTime(&st);
		Archive_ChannelName(nPMTIndex, szChannelName);
		wsprintf(szName, "%s_%04d%02d%02d_%02d%02d%02d.jpg", szChannelName, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
		CleanupFileName(szName);

		EnterCriticalSection(&ap->csThumbnailList);
		if (ap->hOutputFile != INVALID_HANDLE_VALUE)
		{
			for (i = 0; i < MAX_THUMBNAILS && ap->tl[i].fActive; i++)
				;
			if (i < MAX_THUMBNAILS)
			{
				TEXTBUFFER text = {0};

				ap->tl[i].st = st;
				lstrcpy(ap->tl[i].szFilename, szName);
				ap->tl[i].lnByteOffset = ap->lnCurrentFileWritePtr;
				ap->tl[i].fActive = TRUE;
				RelatedFile(szFile, ap->szOutputFileName, DATA_FOLDER, ".events");
				TextF(&text, "%04d/%02d/%02d,%02d:%02d:%02d,%u,%u,%s\r\n", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
					  ap->tl[i].lnByteOffset.HighPart, ap->tl[i].lnByteOffset.LowPart, szName);
				if (text.sz != NULL)
					SaveText(szFile, &text, OPEN_ALWAYS);
				LocalFree(text.sz);
				RelatedFile(szThumbnailName, ap->szOutputFileName, JPG_FOLDER, "");
				lstrcpy(FileNameOf(szThumbnailName), szName);
				fRetVal = TRUE;
			}
		}
		LeaveCriticalSection(&ap->csThumbnailList);
	}
	Archive_Leave();
	return fRetVal;
}

// ------------------------------------------------------------------------------------
// From one file to the next

static void OpenArchiveFile(int nPMTIndex)
{
	PARCHIVEPROGRAM ap = archive->ap[nPMTIndex];
	char szFolder[MAX_PATH], szChannelName[64], szShort[1024 + 128], szLong[MAX_PATH + 32];

	lstrcpyn(szFolder, ap->szOutputFileName, sizeof(szFolder));
	lstrcpy(FileNameOf(szFolder), "jpg");
	CreateDirectory(szFolder, NULL);
	lstrcpy(FileNameOf(szFolder), "data");
	CreateDirectory(szFolder, NULL);

	ap->dCurrentFileWritten = 0.0;
	memset(&ap->stCurrentFileRun, 0, sizeof(ap->stCurrentFileRun));
	MD5_Init(&ap->md5);
	ap->dwLastOpen = GetTickCount();
	EnterCriticalSection(&ap->csThumbnailList);
	ap->lnCurrentFileWritePtr.QuadPart = 0;
	ap->hOutputFile = CreateFile(ap->szOutputFileName, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS,
								 FILE_ATTRIBUTE_NORMAL | (archive->fNonOverlapped ? 0 : FILE_FLAG_OVERLAPPED), NULL);
	LeaveCriticalSection(&ap->csThumbnailList);
	if (ap->hOutputFile == INVALID_HANDLE_VALUE)
	{
		CLEAR_STATUS(ap, STATUS_NORMAL);
		Archive_EventF(EVENT_ICON_STOP, "Unable to open output file %s - GLE = %d", ap->szOutputFileName, GetLastError());
		return;
	}
	SET_STATUS(ap, STATUS_NORMAL);
	WriteEventsFile(nPMTIndex);
	OpenCaptionFiles(ap);
	OpenAudioFiles(ap);
	WriteArchivePATandPMT(nPMTIndex, TRUE);

	Archive_ChannelName(nPMTIndex, szChannelName);
	if (ap->nEPGType >= EPG_TYPE_30_MIN)
	{
		wsprintf(szShort, "Start: %s - %s recording%s", szChannelName,
				 ap->nEPGType == EPG_TYPE_30_MIN ? "30 minute" : ap->nEPGType == EPG_TYPE_60_MIN ? "60 minute" : "10 second",
				 ap->fPreviouslyRemoteEPG ? " - remote EPG disconnected" : "");
	}
	else
		_snprintf(szShort, sizeof(szShort), "Start: %s - %s", szChannelName, ap->szCurrentProgram);
	szShort[sizeof(szShort) - 1] = '\0';
	wsprintf(szLong, "Output file %s", ap->szOutputFileName);
	ArchiveEventListWrite(EVENT_ICON_INFORMATION, szShort, szLong);
}

static void ResetCounters(int nPMTIndex)
{
	PARCHIVEPROGRAM ap = archive->ap[nPMTIndex];

	ap->nSyncLossCount = v->nSyncLossCount;
	ap->nRetuneCount = v->nRetuneCount;
	ap->nContinuityErrorCount = GetProgramCCorTEICount(nPMTIndex, TRUE);
	ap->nTEIErrorCount = GetProgramCCorTEICount(nPMTIndex, FALSE);
	ap->nScrambledPackets = ap->nWriteErrors = ap->nFrameCount = 0;
	ap->dwLastWriteError = 0;
}

// szNextFile is NULL at the end of the recording
static void CompleteFile(int nPMTIndex, char * szNextFile)
{
	PARCHIVEPROGRAM ap = archive->ap[nPMTIndex];
	char szChannelName[64];

	if (ap->hOutputFile == INVALID_HANDLE_VALUE)
		return;
	if (szNextFile == NULL)
	{
		Archive_FlushPictures(nPMTIndex);
		Archive_FlushGOP(nPMTIndex);
	}
	CloseCaptionFiles(ap);
	CloseAudioFiles(ap);
	FlushBufferData(nPMTIndex);
	if (szNextFile == NULL)
	{
		HANDLE hFile = ap->hOutputFile;

		// All of it has to be written before the errors are counted
		CloseOutputFile(ap, &hFile);
	}
	Archive_ChannelName(nPMTIndex, szChannelName);
	WriteXMLFile(ap, nPMTIndex, v->pat.pmt[nPMTIndex].nProgramNumber, szNextFile, szChannelName);

	Archive_EventF(EVENT_ICON_INFORMATION, "Stop: %s - cc:%d,tei:%d,sync:%d,rt:%d,sc:%d %s", szChannelName,
				   max(GetProgramCCorTEICount(nPMTIndex, TRUE) - ap->nContinuityErrorCount, 0),
				   max(GetProgramCCorTEICount(nPMTIndex, FALSE) - ap->nTEIErrorCount, 0),
				   max(v->nSyncLossCount - ap->nSyncLossCount, 0),
				   max(v->nRetuneCount - ap->nRetuneCount, 0),
				   ap->nScrambledPackets, ap->szCurrentProgram);

	if (szNextFile != NULL)
	{
		// It's closed as soon as everything is written
		CloseOutputFile(ap, &ap->hPriorOutputFile);
		ap->hPriorOutputFile = ap->hOutputFile;
	}
	EnterCriticalSection(&ap->csThumbnailList);
	ap->hOutputFile = INVALID_HANDLE_VALUE;
	LeaveCriticalSection(&ap->csThumbnailList);
	lstrcpyn(ap->szPriorFileName, FileNameOf(ap->szOutputFileName), sizeof(ap->szPriorFileName));
}

void Archive_SwitchFile(int nPMTIndex, PARCHIVEEVENT pEvent)
{
	PARCHIVEPROGRAM ap = archive->ap[nPMTIndex];
	char szNextFile[MAX_PATH];
	SYSTEMTIME stNow;

	GetSystemTime(&stNow);
	MakeFileName(nPMTIndex, &stNow, pEvent->szProgram, szNextFile);
	CompleteFile(nPMTIndex, szNextFile);
	ResetCounters(nPMTIndex);

	lstrcpy(ap->szCurrentProgram, pEvent->szProgram);
	lstrcpy(ap->szCurrentDescription, pEvent->szDescription);
	lstrcpy(ap->szCurrentRating, pEvent->szRating);
	ap->stCurrentStart = pEvent->stStart;
	ap->stCurrentDuration = pEvent->stDuration;
	ap->stActualStart = stNow;
	lstrcpy(ap->szOutputFileName, szNextFile);
	ap->fSwitchPending = FALSE;
	OpenArchiveFile(nPMTIndex);
}

void Archive_CompleteLastFile(int nPMTIndex)
{
	PARCHIVEPROGRAM ap = archive->ap[nPMTIndex];

	CompleteFile(nPMTIndex, NULL);
	CloseOutputFile(ap, &ap->hPriorOutputFile);
}

// "Ensure PCRs begin each file": the next file waits for a packet a player can start with
void Archive_RequestSwitch(int nPMTIndex, PARCHIVEEVENT pEvent)
{
	PARCHIVEPROGRAM ap = archive->ap[nPMTIndex];

	if (!archive->fEnsurePCRStart)
	{
		Archive_SwitchFile(nPMTIndex, pEvent);
		return;
	}
	ap->evPending = *pEvent;
	if (!ap->fSwitchPending)
	{
		ap->fSwitchPending = TRUE;
		ap->dwSwitchPending = GetTickCount();
	}
}

void Archive_SwitchPending(int nPMTIndex)
{
	Archive_SwitchFile(nPMTIndex, &archive->ap[nPMTIndex]->evPending);
}

BOOL Archive_IsStartPacket(int nPMTIndex, BYTE * pPacket, int nPID)
{
	PARCHIVEPROGRAM ap = archive->ap[nPMTIndex];

	if (nPID != v->pat.pmt[nPMTIndex].nPCRPID || !(pPacket[3] & 0x20) || pPacket[4] == 0 || !(pPacket[5] & 0x10))
		return FALSE;
	return nPID != ap->nVideoPID || (pPacket[1] & 0x40);
}

// 30 minutes up to the next half hour, 60 minutes up to the next hour, 10 seconds
void Archive_StartTimedEvent(int nPMTIndex, PARCHIVEEVENT pEvent)
{
	SYSTEMTIME stEnd;
	__int64 nEnd;
	int nSeconds;

	memset(pEvent, 0, sizeof(*pEvent));
	GetSystemTime(&pEvent->stStart);
	pEvent->stStart.wMilliseconds = 0;
	switch (archive->ap[nPMTIndex]->nEPGType)
	{
	case EPG_TYPE_10_SEC:
		nSeconds = 10;
		break;
	default:
		nSeconds = archive->ap[nPMTIndex]->nEPGType == EPG_TYPE_60_MIN ? 3600 : 1800;
		nEnd = ToFileTime(&pEvent->stStart) + (__int64)nSeconds * SECONDS;
		FileTimeToSystemTime((FILETIME *)&nEnd, &stEnd);
		stEnd.wSecond = 0;
		stEnd.wMinute = nSeconds == 3600 ? 0 : stEnd.wMinute / 30 * 30;
		nSeconds = (int)((ToFileTime(&stEnd) - ToFileTime(&pEvent->stStart)) / SECONDS);
		break;
	}
	pEvent->stDuration.wHour = nSeconds / 3600;
	pEvent->stDuration.wMinute = nSeconds / 60 % 60;
	pEvent->stDuration.wSecond = nSeconds % 60;
}

// ------------------------------------------------------------------------------------
// EPG

static BOOL EPGDataWithin15SecondsPresent(int nPMTIndex)
{
	BOOL fRetVal = FALSE;
	PEITEVENT pCurrent;
	__int64 nNow = Now();

	EnterCriticalSection(&v->csEIT);
	for (pCurrent = v->pEvents[v->pat.pmt[nPMTIndex].nProgramNumber]; pCurrent != NULL && !fRetVal; pCurrent = (PEITEVENT)pCurrent->dwNextEvent)
	{
		__int64 nDifference = ToFileTime(&pCurrent->stStartTime) - nNow;
		fRetVal = nDifference >= 0 && nDifference <= (__int64)15 * SECONDS;
	}
	LeaveCriticalSection(&v->csEIT);
	return fRetVal;
}

// How many hours from now the last program starts
static int GetEPGHours(int nPMTIndex)
{
	PEITEVENT pCurrent;
	__int64 nNow = Now(), nLast = nNow;

	EnterCriticalSection(&v->csEIT);
	for (pCurrent = v->pEvents[v->pat.pmt[nPMTIndex].nProgramNumber]; pCurrent != NULL; pCurrent = (PEITEVENT)pCurrent->dwNextEvent)
		nLast = max(nLast, ToFileTime(&pCurrent->stStartTime));
	LeaveCriticalSection(&v->csEIT);
	return (int)((nLast - nNow) / SECONDS / 3600);
}

static void UpdateEPGHours()
{
	int nPMTIndex;

	FOR_EACH_RECORDED(nPMTIndex)
	{
		PARCHIVEPROGRAM ap = archive->ap[nPMTIndex];

		if (ap->nSavedEPGType != EPG_TYPE_LOCAL_EPG)
			continue;
		ap->nEPGHours = GetEPGHours(nPMTIndex);
		if (!archive->fEPGWarning)
			continue;
		if (ap->nEPGHours >= archive->nEPGWarningHours)
			ap->fEPGWarned = FALSE;
		else if (!ap->fEPGWarned)
		{
			char szChannelName[64];

			ap->fEPGWarned = TRUE;
			Archive_ChannelName(nPMTIndex, szChannelName);
			Archive_EventF(EVENT_ICON_WARNING, "EPG:    %s - Less than %d hours remaining", szChannelName, archive->nEPGWarningHours);
		}
	}
}

// Connecting can take long, the packets can't wait for it
static DWORD WINAPI ReconnectRemoteEPGThread(LPVOID lpv)
{
	int nPMTIndex = (int)lpv;

	if (!OpenRemoteEPGConnection(nPMTIndex))
		archive->ap[nPMTIndex]->nRemoteEPGReconnectCounter = 60;	// try again in a minute
	archive->ap[nPMTIndex]->fRemoteEPGConnecting = FALSE;
	InterlockedDecrement(&archive->lThreads);
	return 0;
}

static void SetEPGType(int nPMTIndex, int nType, char * szText)
{
	char szChannelName[64];

	archive->ap[nPMTIndex]->nEPGType = nType;
	Archive_ChannelName(nPMTIndex, szChannelName);
	Archive_EventF(EVENT_ICON_INFORMATION, "Switch: %s - %s", szChannelName, szText);
}

void Archive_GetRemoteEvent(PARCHIVEPROGRAM ap, PARCHIVEEVENT pEvent)
{
	memset(pEvent, 0, sizeof(*pEvent));
	lstrcpy(pEvent->szProgram, ap->szNextProgram);
	lstrcpy(pEvent->szDescription, ap->szNextDescription);
	pEvent->stStart = ap->stNextStart;
	pEvent->stDuration = ap->stNextDuration;
	ap->fNewRemoteProgramDetected = FALSE;
}

static void CheckProgramEPG(int nPMTIndex, BOOL fForceNew, PARCHIVEEVENT pEvent)
{
	PARCHIVEPROGRAM ap = archive->ap[nPMTIndex];

	if (ap->nEPGType >= EPG_TYPE_30_MIN)
	{
		if (ap->fPreviouslyLocalEPG)
		{
			if (LocateCurrentProgram(nPMTIndex, NULL, NULL, NULL, NULL, FALSE))
			{
				ap->fPreviouslyLocalEPG = FALSE;
				SetEPGType(nPMTIndex, EPG_TYPE_LOCAL_EPG, "From timed back to EPG");
				fForceNew = TRUE;
			}
		}
		else if (ap->fPreviouslyRemoteEPG && !ap->fRemoteEPGConnecting)
		{
			if (ap->fRemoteEPGThreadRunning)
			{
				if (ap->fNewRemoteProgramDetected)
				{
					ap->fPreviouslyRemoteEPG = FALSE;
					SetEPGType(nPMTIndex, EPG_TYPE_REMOTE_EPG, "From timed back to REPG");
				}
			}
			else if (--ap->nRemoteEPGReconnectCounter <= 0)
			{
				ap->fRemoteEPGConnecting = TRUE;
				if (!Archive_StartThread(ReconnectRemoteEPGThread, (LPVOID)nPMTIndex))
					ap->fRemoteEPGConnecting = FALSE;
			}
		}
	}

	if (ap->nEPGType == EPG_TYPE_LOCAL_EPG)
	{
		memset(pEvent, 0, sizeof(*pEvent));
		if (LocateCurrentProgram(nPMTIndex, pEvent->szProgram, pEvent->szDescription, &pEvent->stStart, &pEvent->stDuration, FALSE))
		{
			if (lstrlen(pEvent->szProgram) == 0 && !fForceNew)
				return;		// ignore null length programs
			RemoveATSCRatingFromProgram(pEvent->szProgram, pEvent->szRating);
			if (memcmp(&ap->stCurrentStart, &pEvent->stStart, sizeof(SYSTEMTIME)) != 0 || fForceNew)
				Archive_RequestSwitch(nPMTIndex, pEvent);
			return;
		}
		// There is no EPG data now. If a program starts within 15 seconds wait for it, otherwise
		// record 30 minutes until there is some again
		if (!fForceNew && EPGDataWithin15SecondsPresent(nPMTIndex))
			return;
		ap->fPreviouslyLocalEPG = TRUE;
		SetEPGType(nPMTIndex, EPG_TYPE_30_MIN, "From EPG to timed");
		fForceNew = TRUE;
	}
	else if (ap->nEPGType == EPG_TYPE_REMOTE_EPG)
	{
		if (ap->fNewRemoteProgramDetected)
		{
			Archive_GetRemoteEvent(ap, pEvent);
			Archive_RequestSwitch(nPMTIndex, pEvent);
			return;
		}
		if (ap->fRemoteEPGThreadRunning)
		{
			if (fForceNew)
			{
				lstrcpy(pEvent->szProgram, ap->szCurrentProgram);
				lstrcpy(pEvent->szDescription, ap->szCurrentDescription);
				lstrcpy(pEvent->szRating, ap->szCurrentRating);
				pEvent->stStart = ap->stCurrentStart;
				pEvent->stDuration = ap->stCurrentDuration;
				Archive_RequestSwitch(nPMTIndex, pEvent);
			}
			return;
		}
		// The connection is lost
		ap->fPreviouslyRemoteEPG = TRUE;
		ap->nRemoteEPGReconnectCounter = 61;
		SetEPGType(nPMTIndex, EPG_TYPE_30_MIN, "From REPG to timed");
		fForceNew = TRUE;
	}

	if (fForceNew || Now() >= ToFileTime(&ap->stCurrentStart) + DurationOf(&ap->stCurrentDuration))
	{
		Archive_StartTimedEvent(nPMTIndex, pEvent);
		Archive_RequestSwitch(nPMTIndex, pEvent);
	}
}

// Called often by the archive thread, does something once a second
void CheckEPG()
{
	static ARCHIVEEVENT event;		// too large for the stack, only this thread uses it
	SYSTEMTIME stNow;
	BOOL fForceNew = archive->fForceNew;
	int nPMTIndex;

	GetSystemTime(&stNow);
	stNow.wMilliseconds = 0;
	if (memcmp(&stNow, &archive->stTimeCheck, sizeof(stNow)) == 0)
		return;
	archive->stTimeCheck = stNow;
	archive->fForceNew = FALSE;

	FOR_EACH_RECORDED(nPMTIndex)
	{
		PARCHIVEPROGRAM ap = archive->ap[nPMTIndex];

		if (ap->fSwitchPending)
		{
			// No PCR or no picture at all: don't lose the whole program because of that
			if (GetTickCount() - ap->dwSwitchPending > START_PACKET_TIMEOUT)
				Archive_SwitchPending(nPMTIndex);
			continue;
		}
		// The drive may be back
		CheckProgramEPG(nPMTIndex, fForceNew || (ap->hOutputFile == INVALID_HANDLE_VALUE && GetTickCount() - ap->dwLastOpen > 60000), &event);
	}
}

// ------------------------------------------------------------------------------------
// PID filter of the source module

typedef BOOL (* td_FilterPIDs)(char * szPIDs);

BOOL Archive_CanFilterPIDs()
{
	return v->hSource != NULL && GetProcAddress(v->hSource, "TSReader_FilterPIDs") != NULL;
}

static void AddPID(TEXTBUFFER * pText, BYTE * bUsed, int nPID)
{
	if (nPID > 0 && nPID < 0x1fff && !bUsed[nPID])
	{
		bUsed[nPID] = TRUE;
		TextF(pText, " 0x%04x", nPID);
	}
}

// Only what's recorded and the EPG, or everything again
void Archive_FilterPIDs(BOOL fAll)
{
	td_FilterPIDs pFilterPIDs = v->hSource == NULL ? NULL : (td_FilterPIDs)GetProcAddress(v->hSource, "TSReader_FilterPIDs");
	TEXTBUFFER text = {0};
	BYTE bUsed[8192] = {0};
	int i;

	if (pFilterPIDs == NULL)
		return;
	if (fAll)
		TextF(&text, "0x0000-0x1FFF");
	else
	{
		TextF(&text, "0x0000");
		if (v->nNetworkPID == 0x1ffb || v->nNetworkPID == 0x0ffe)
		{
			AddPID(&text, bUsed, v->nNetworkPID);
			for (i = 0; i < MAX_MGT_ENTRIES && v->mgt[i].nTableType != -1; i++)
			{
				// EIT and ETT
				if ((v->mgt[i].nTableType >= 0x100 && v->mgt[i].nTableType < 0x180) || (v->mgt[i].nTableType >= 0x200 && v->mgt[i].nTableType < 0x280))
					AddPID(&text, bUsed, v->mgt[i].nTablePID);
			}
		}
		else
			AddPID(&text, bUsed, 0x12);
		for (i = 0; i < MAX_PAT_ENTRIES && v->pat.pmt[i].nPMTPID != 0; i++)
		{
			if (Archive_IsProgram(i))
				AddPID(&text, bUsed, v->pat.pmt[i].nPMTPID);
		}
		for (i = 0; i < 8192; i++)
		{
			if (archive->nArchivePIDs[i][0])
				AddPID(&text, bUsed, i);
		}
	}
	if (text.sz != NULL)
		pFilterPIDs(text.sz);
	LocalFree(text.sz);
	PostMessage(v->hWndMainWindow, WM_COMMAND, ID_HELP_RESETALL, 0);
}

// ------------------------------------------------------------------------------------
// Recordings on the disk

static BOOL LocateXMLTag(char * szXML, char * szTag, char * szDestination, int nDestinationSize)
{
	int nOutputSize;
	char * szStart, * szEnd;
	char szFullTag[128];

	wsprintf(szFullTag, "<%s>", szTag);
	szStart = strstr(szXML, szFullTag);
	if (szStart == NULL)
		return FALSE;
	szStart += lstrlen(szFullTag);
	wsprintf(szFullTag, "</%s>", szTag);
	szEnd = strstr(szStart, szFullTag);
	if (szEnd == NULL)
		return FALSE;
	nOutputSize = min(szEnd - szStart, nDestinationSize - 1);
	memcpy(szDestination, szStart, nOutputSize);
	szDestination[nOutputSize] = '\0';
	Unescape(szDestination);
	return TRUE;
}

BOOL Archive_LoadXML(char * szXMLFile, PARCHIVEDPROGRAMS pRecording)
{
	char * szXML = LoadText(szXMLFile);
	char * szThumbnail;
	char * szFolder;
	int i;
	BOOL fRetVal;

	memset(pRecording, 0, sizeof(*pRecording));
	lstrcpyn(pRecording->szXMLFile, szXMLFile, MAX_PATH);
	if (szXML == NULL)
		return FALSE;

	// c:\folder\data\name.xml belongs to c:\folder\name.mpg
	lstrcpy(pRecording->szMPEGFile, pRecording->szXMLFile);
	SetExtension(pRecording->szMPEGFile, ".mpg");
	szFolder = FileNameOf(pRecording->szMPEGFile) - lstrlen(DATA_FOLDER);
	if (szFolder > pRecording->szMPEGFile && szFolder[-1] == '\\' && _strnicmp(szFolder, DATA_FOLDER, lstrlen(DATA_FOLDER)) == 0)
	{
		pRecording->fDataFolder = TRUE;
		memmove(szFolder, szFolder + lstrlen(DATA_FOLDER), lstrlen(szFolder) + 1 - lstrlen(DATA_FOLDER));
	}

	fRetVal = LocateXMLTag(szXML, "CHANNEL", pRecording->szChannel, sizeof(pRecording->szChannel));
	if (!LocateXMLTag(szXML, "ACTUAL-START-DATE", pRecording->szStartDate, sizeof(pRecording->szStartDate)))
		fRetVal &= LocateXMLTag(szXML, "START-DATE", pRecording->szStartDate, sizeof(pRecording->szStartDate));
	if (!LocateXMLTag(szXML, "ACTUAL-START-TIME", pRecording->szStartTime, sizeof(pRecording->szStartTime)))
		fRetVal &= LocateXMLTag(szXML, "START-TIME", pRecording->szStartTime, sizeof(pRecording->szStartTime));
	fRetVal &= LocateXMLTag(szXML, "DURATION", pRecording->szDuration, sizeof(pRecording->szDuration));
	fRetVal &= LocateXMLTag(szXML, "PROGRAM", pRecording->szProgram, sizeof(pRecording->szProgram));
	fRetVal &= LocateXMLTag(szXML, "DESCRIPTION", pRecording->szDescription, sizeof(pRecording->szDescription));

	for (szThumbnail = szXML; (szThumbnail = strstr(szThumbnail, "<FILENAME>")) != NULL; szThumbnail++)
		pRecording->nThumbnails++;
	if (pRecording->nThumbnails)
		pRecording->at = LocalAlloc(LPTR, sizeof(ARCHIVEDTHUMBNAILS) * pRecording->nThumbnails);
	if (pRecording->at == NULL)
		pRecording->nThumbnails = 0;
	szThumbnail = szXML;
	for (i = 0; i < pRecording->nThumbnails; i++)
	{
		szThumbnail = strstr(szThumbnail, "<FILENAME>");
		LocateXMLTag(szThumbnail++, "FILENAME", pRecording->at[i].szFilename, sizeof(pRecording->at[i].szFilename));
		CleanupFileName(pRecording->at[i].szFilename);		// it's deleted later: must not lead to another folder
	}
	LocalFree(szXML);
	return fRetVal;
}

void Archive_FreeXML(PARCHIVEDPROGRAMS pRecording)
{
	LocalFree(pRecording->at);
	pRecording->at = NULL;
	pRecording->nThumbnails = 0;
}

typedef BOOL (* td_RecordingFile)(char * szFile, char * szFolder, void * pContext);

// Calls the function for the files of a recording that exist. The recording itself is the first one, if that
// fails the others are left alone. The XML file is the last one
static BOOL ForEachFile(PARCHIVEDPROGRAMS pRecording, td_RecordingFile pFunction, void * pContext)
{
	static char * szData[] = {".cc1.txt", ".cc2.txt", ".cc3.txt", ".cc4.txt", ".text1.txt", ".text2.txt", ".text3.txt", ".text4.txt",
							  ".events", ".user-data", NULL};
	char * szDataFolder = pRecording->fDataFolder ? DATA_FOLDER : "";
	char szFile[MAX_PATH];
	WIN32_FIND_DATA fd;
	HANDLE hFind;
	int i;

#define EXISTS(sz) (GetFileAttributes(sz) != 0xffffffff)
	if (EXISTS(pRecording->szMPEGFile) && !pFunction(pRecording->szMPEGFile, "", pContext))
		return FALSE;

	// Audio: name_1.mp2
	RelatedFile(szFile, pRecording->szMPEGFile, "", "_*.*");
	hFind = FindFirstFile(szFile, &fd);
	if (hFind != INVALID_HANDLE_VALUE)
	{
		do
		{
			char * szRest = fd.cFileName + (lstrlen(FileNameOf(szFile)) - 3);		// after the underscore

			if (lstrlen(fd.cFileName) < lstrlen(FileNameOf(szFile)) || (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
				continue;
			if (*szRest < '0' || *szRest > '9')
				continue;
			szRest += strspn(szRest, "0123456789");
			for (i = 0; szAudioExtensions[i] != NULL && lstrcmpi(szRest, szAudioExtensions[i]) != 0; i++)
				;
			if (szAudioExtensions[i] != NULL)
			{
				char szAudio[MAX_PATH * 2];

				lstrcpy(szAudio, szFile);
				lstrcpy(FileNameOf(szAudio), fd.cFileName);
				pFunction(szAudio, "", pContext);
			}
		} while (FindNextFile(hFind, &fd));
		FindClose(hFind);
	}

	for (i = 0; szData[i] != NULL; i++)
	{
		RelatedFile(szFile, pRecording->szMPEGFile, szDataFolder, szData[i]);
		if (EXISTS(szFile))
			pFunction(szFile, szDataFolder, pContext);
	}
	for (i = 0; i < pRecording->nThumbnails; i++)
	{
		if (lstrlen(pRecording->at[i].szFilename) == 0)
			continue;
		RelatedFile(szFile, pRecording->szMPEGFile, JPG_FOLDER, "");
		lstrcpyn(FileNameOf(szFile), pRecording->at[i].szFilename, MAX_PATH - (FileNameOf(szFile) - szFile));
		if (EXISTS(szFile))
			pFunction(szFile, JPG_FOLDER, pContext);
	}
	return pFunction(pRecording->szXMLFile, szDataFolder, pContext);
}

static BOOL DeleteOneFile(char * szFile, char * szFolder, void * pContext)
{
	return DeleteFile(szFile);
}

BOOL Archive_DeleteRecording(PARCHIVEDPROGRAMS pRecording)
{
	return ForEachFile(pRecording, DeleteOneFile, NULL);
}

// Copies with the limit of the settings, then deletes the original
static BOOL MoveOneFile(char * szFile, char * szFolder, void * pContext)
{
	char szNewFile[MAX_PATH * 2], szDirectory[MAX_PATH + 8];
	HANDLE hInput, hOutput = INVALID_HANDLE_VALUE;
	FILETIME ftCreated, ftAccessed, ftWritten;
	BOOL fOK = FALSE;
	DWORD dwError = 0, dwStart = GetTickCount();
	double dCopied = 0.0;
	BYTE * pBuffer;

	lstrcpyn(szDirectory, archive->szAutoRemoveLocation, MAX_PATH);
	Archive_AddBackslash(szDirectory);
	lstrcat(szDirectory, szFolder);
	if (lstrlen(szFolder))
		CreateDirectory(szDirectory, NULL);
	wsprintf(szNewFile, "%s%s", szDirectory, FileNameOf(szFile));
	if (toupper(szFile[0]) == toupper(szNewFile[0]) && szFile[1] == ':' && szNewFile[1] == ':')
	{
		if (lstrcmpi(szFile, szNewFile) == 0)
			return FALSE;
		if (MoveFileEx(szFile, szNewFile, MOVEFILE_REPLACE_EXISTING))
			return TRUE;
	}

	pBuffer = LocalAlloc(LMEM_FIXED, 65536);
	hInput = CreateFile(szFile, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
	if (hInput != INVALID_HANDLE_VALUE && pBuffer != NULL)
		hOutput = CreateFile(szNewFile, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
	if (hOutput != INVALID_HANDLE_VALUE)
	{
		while (!archive->fStopRemoval)
		{
			DWORD dwRead, dwWritten;

			if (!ReadFile(hInput, pBuffer, 65536, &dwRead, NULL))
				break;
			if (dwRead == 0)
			{
				fOK = TRUE;
				break;
			}
			if (!WriteFile(hOutput, pBuffer, dwRead, &dwWritten, NULL) || dwWritten != dwRead)
				break;
			dCopied += dwRead;
			if (archive->nAutoRemoveMaxRate > 0)
			{
				double dMilliseconds = dCopied * 8.0 / (archive->nAutoRemoveMaxRate * 1000.0);
				double dAhead = dMilliseconds - (double)(GetTickCount() - dwStart);

				if (dAhead > 1.0)
					Sleep((DWORD)min(dAhead, 1000.0));
			}
		}
		if (!fOK)
			dwError = GetLastError();
		if (GetFileTime(hInput, &ftCreated, &ftAccessed, &ftWritten))
			SetFileTime(hOutput, &ftCreated, &ftAccessed, &ftWritten);
		if (!CloseHandle(hOutput) && fOK)
		{
			dwError = GetLastError();
			fOK = FALSE;
		}
		if (!fOK)
			DeleteFile(szNewFile);
	}
	else
		dwError = GetLastError();
	if (hInput != INVALID_HANDLE_VALUE)
		CloseHandle(hInput);
	LocalFree(pBuffer);

	if (fOK)
	{
		fOK = DeleteFile(szFile);
		if (!fOK)
			dwError = GetLastError();
	}
	if (!fOK && !archive->fStopRemoval)
		Archive_EventF(EVENT_ICON_WARNING, "Unable to move (GLE = %d) %s to %s", dwError, szFile, szNewFile);
	return fOK;
}

// "<channel>_yyyymmdd_hhmmss...": its date if it's one of this channel
static BOOL GetRecordingDate(char * szName, char * szChannelName, char * szDate)
{
	int nLength = lstrlen(szChannelName), i;

	if (_strnicmp(szName, szChannelName, nLength) != 0)
		return FALSE;
	szName += nLength;
	for (i = 0; i < 16; i++)
	{
		if (i == 0 || i == 9 ? szName[i] != '_' : szName[i] < '0' || szName[i] > '9')
			return FALSE;
	}
	lstrcpyn(szDate, &szName[1], 16);
	return TRUE;
}

static int DriveOf(char * szFolder)
{
	int nDrive = toupper(szFolder[0]) - 'A';
	return szFolder[0] != '\0' && szFolder[1] == ':' && nDrive >= 0 && nDrive < 26 ? nDrive : -1;
}

// The oldest recording after szAfter on this drive, of the channels that may be removed
static BOOL FindOldestRecording(int nDrive, char * szAfter, char * szOldestFile, char * szOldestDate)
{
	int nPMTIndex, i;

	szOldestFile[0] = '\0';
	lstrcpy(szOldestDate, "~");
	FOR_EACH_RECORDED(nPMTIndex)
	{
		PARCHIVEPROGRAM ap = archive->ap[nPMTIndex];
		char szChannelName[64];

		if (ap->fNoDelete || DriveOf(ap->szOutputLocation) != nDrive)
			continue;
		Archive_ChannelName(nPMTIndex, szChannelName);
		CleanupFileName(szChannelName);
		for (i = 0; i < 2; i++)			// up to 2.8.53 there was no data folder
		{
			char szFolder[MAX_PATH + 8], szSearch[MAX_PATH + 16];
			WIN32_FIND_DATA fd;
			HANDLE hFind;

			lstrcpyn(szFolder, ap->szOutputLocation, MAX_PATH);
			Archive_AddBackslash(szFolder);
			if (i == 0)
				lstrcat(szFolder, DATA_FOLDER);
			wsprintf(szSearch, "%s*.xml", szFolder);
			hFind = FindFirstFile(szSearch, &fd);
			if (hFind == INVALID_HANDLE_VALUE)
				continue;
			do
			{
				char szDate[16];

				if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !GetRecordingDate(fd.cFileName, szChannelName, szDate))
					continue;
				if (strcmp(szDate, szOldestDate) < 0 && strcmp(szDate, szAfter) > 0 && lstrlen(szFolder) + lstrlen(fd.cFileName) < MAX_PATH)
				{
					lstrcpy(szOldestDate, szDate);
					wsprintf(szOldestFile, "%s%s", szFolder, fd.cFileName);
				}
			} while (FindNextFile(hFind, &fd));
			FindClose(hFind);
		}
	}
	return lstrlen(szOldestFile) != 0;
}

static BOOL AddFileSize(char * szFile, char * szFolder, void * pContext)
{
	WIN32_FILE_ATTRIBUTE_DATA fad;

	if (GetFileAttributesEx(szFile, GetFileExInfoStandard, &fad))
		*(ULONGLONG *)pContext += ((ULONGLONG)fad.nFileSizeHigh << 32) + fad.nFileSizeLow;
	return TRUE;
}

static void RemovalWait()
{
	int i;
	for (i = 0; i < 600 && !archive->fStopRemoval; i++)
		Sleep(100);
}

// Deletes or moves the oldest recording of a drive
static DWORD WINAPI RemoveOldestThread(LPVOID lpv)
{
	int nDrive = (int)lpv, nTry;
	char szAfter[16] = "", szDate[16], szOldest[MAX_PATH];
	BOOL fMove = archive->nAutoRemoveOldFiles == 2;
	BOOL fDone = FALSE;

	for (nTry = 0; nTry < 10 && !fDone && !archive->fStopRemoval; nTry++)
	{
		ARCHIVEDPROGRAMS recording;

		if (!FindOldestRecording(nDrive, szAfter, szOldest, szDate))
			break;
		Archive_LoadXML(szOldest, &recording);
		if (lstrlen(recording.szMPEGFile))
		{
			if (fMove)
			{
				ULONGLONG ullSize = 0;
				ULARGE_INTEGER uliFree;

				ForEachFile(&recording, AddFileSize, &ullSize);
				if (GetDiskFreeSpaceEx(archive->szAutoRemoveLocation, &uliFree, NULL, NULL) && uliFree.QuadPart < ullSize)
				{
					if (!archive->fMoveSpaceWarned)
						Archive_EventF(EVENT_ICON_WARNING, "Not enough space at %s to move %s", archive->szAutoRemoveLocation, szOldest);
					archive->fMoveSpaceWarned = TRUE;
					Archive_FreeXML(&recording);
					break;
				}
				archive->fMoveSpaceWarned = FALSE;
				fDone = ForEachFile(&recording, MoveOneFile, NULL);
			}
			else
			{
				fDone = Archive_DeleteRecording(&recording);
				if (!fDone && nTry == 0)
					Archive_EventF(EVENT_ICON_WARNING, "Can't delete %s GLE = %d", recording.szMPEGFile, GetLastError());
			}
		}
		Archive_FreeXML(&recording);
		if (fDone)
			Archive_EventF(EVENT_ICON_INFORMATION, fMove ? "Moved: %s" : "Free up: %s", szOldest);
		lstrcpy(szAfter, szDate);		// if it's in use take the next one
	}
	if (!fDone)
		RemovalWait();					// nothing to remove or the target is full: don't try it all the time
	archive->bFileRemovalActive[nDrive] = FALSE;
	InterlockedDecrement(&archive->lThreads);
	return 0;
}

static double FreeGigabytes(char * szFolder)
{
	ULARGE_INTEGER uliFree;

	if (!GetDiskFreeSpaceEx(szFolder, &uliFree, NULL, NULL))
		return 0.0;
	return (double)(__int64)uliFree.QuadPart / 1024.0 / 1024.0 / 1024.0;
}

static void UpdateOutputFreeSpace()
{
	BYTE bRemovable[26] = {0};
	int nPMTIndex, i;

	memset(archive->bActiveDrive, 0, sizeof(archive->bActiveDrive));
	FOR_EACH_RECORDED(nPMTIndex)
	{
		i = DriveOf(archive->ap[nPMTIndex]->szOutputLocation);
		if (i != -1)
		{
			archive->bActiveDrive[i] = TRUE;
			if (!archive->ap[nPMTIndex]->fNoDelete)
				bRemovable[i] = TRUE;
		}
	}
	for (i = 0; i < 26; i++)
	{
		char szDrive[8];

		wsprintf(szDrive, "%c:\\", i + 'A');
		archive->dDriveFreeSpace[i] = archive->bActiveDrive[i] ? FreeGigabytes(szDrive) : 0.0;
	}
	archive->dMoveFreeSpace = archive->nAutoRemoveOldFiles == 2 ? FreeGigabytes(archive->szAutoRemoveLocation) : 0.0;

	for (i = 0; i < 26 && archive->nAutoRemoveOldFiles && !archive->fDisableCopyDelete; i++)
	{
		if (bRemovable[i] && !archive->bFileRemovalActive[i] && archive->dDriveFreeSpace[i] < (double)archive->nAutoRemoveSizeGB)
		{
			archive->bFileRemovalActive[i] = TRUE;
			if (!Archive_StartThread(RemoveOldestThread, (LPVOID)i))
				archive->bFileRemovalActive[i] = FALSE;
		}
	}
}

// ---- After a crash: makes the XML files from the .events files ----

static char * NextLine(char ** pszText, char * szOutput, int nSize)
{
	int nLength = strcspn(*pszText, "\r\n");

	lstrcpyn(szOutput, *pszText, min(nLength + 1, nSize));
	*pszText += nLength;
	if (**pszText == '\r')
		(*pszText)++;
	if (**pszText == '\n')
		(*pszText)++;
	return szOutput;
}

static BOOL ScanDate(char * sz, SYSTEMTIME * pst, char * szFormat, BOOL fDate)
{
	int n[6] = {0};

	memset(pst, 0, sizeof(*pst));
	if (fDate)
	{
		if (sscanf(sz, szFormat, &n[0], &n[1], &n[2], &n[3], &n[4], &n[5]) != 6)
			return FALSE;
	}
	else if (sscanf(sz, szFormat, &n[3], &n[4], &n[5]) != 3)
		return FALSE;
	pst->wYear = n[0];
	pst->wMonth = n[1];
	pst->wDay = n[2];
	pst->wHour = n[3];
	pst->wMinute = n[4];
	pst->wSecond = n[5];
	return TRUE;
}

static BOOL ConsolidateFile(char * szEventsFile, char * szMPEGFile, int nPMTIndex)
{
	PARCHIVEPROGRAM ap;
	char * szText, * szNext;
	char szLine[4096], szChannel[64], szDate[16];
	HANDLE hFile;
	BOOL fRetVal = FALSE;
	int i;

	// Someone may still be writing it, for example another TSReader
	hFile = CreateFile(szMPEGFile, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if (hFile == INVALID_HANDLE_VALUE)
		return FALSE;
	CloseHandle(hFile);

	szText = szNext = LoadText(szEventsFile);
	ap = LocalAlloc(LPTR, sizeof(ARCHIVEPROGRAM));
	if (ap != NULL)
		ap->tl = LocalAlloc(LPTR, sizeof(THUMBNAILLIST) * MAX_THUMBNAILS);
	if (szText != NULL && ap != NULL && ap->tl != NULL)
	{
		InitializeCriticalSection(&ap->csThumbnailList);
		NextLine(&szNext, szChannel, sizeof(szChannel));
		NextLine(&szNext, szLine, MAX_PATH);
		lstrcpyn(ap->szOutputFileName, szMPEGFile, MAX_PATH);			// the folder may have another name now
		NextLine(&szNext, ap->szCurrentProgram, sizeof(ap->szCurrentProgram));
		NextLine(&szNext, ap->szCurrentDescription, sizeof(ap->szCurrentDescription));
		fRetVal = ScanDate(NextLine(&szNext, szLine, sizeof(szLine)), &ap->stCurrentStart, "%d/%d/%d %d:%d:%d", TRUE);
		fRetVal &= ScanDate(NextLine(&szNext, szLine, sizeof(szLine)), &ap->stCurrentDuration, "%d:%d:%d", FALSE);
		NextLine(&szNext, ap->szCurrentRating, sizeof(ap->szCurrentRating));
		NextLine(&szNext, szLine, sizeof(szLine));

		// The actual start is in the file name
		lstrcpyn(szLine, szChannel, sizeof(szChannel));
		CleanupFileName(szLine);
		if (!GetRecordingDate(FileNameOf(szMPEGFile), szLine, szDate) || !ScanDate(szDate, &ap->stActualStart, "%4d%2d%2d_%2d%2d%2d", TRUE))
			ap->stActualStart = ap->stCurrentStart;

		for (i = 0; i < MAX_THUMBNAILS && *szNext; )
		{
			PTHUMBNAILLIST pThumbnail = &ap->tl[i];
			char * szName;

			NextLine(&szNext, szLine, sizeof(szLine));
			szName = strrchr(szLine, ',');
			if (szName == NULL || !ScanDate(szLine, &pThumbnail->st, "%d/%d/%d,%d:%d:%d", TRUE))
				continue;
			if (sscanf(szLine, "%*[^,],%*[^,],%u,%u", &pThumbnail->lnByteOffset.HighPart, &pThumbnail->lnByteOffset.LowPart) != 2)
				continue;
			lstrcpyn(pThumbnail->szFilename, szName + 1, sizeof(pThumbnail->szFilename));
			pThumbnail->fActive = TRUE;
			i++;
		}

		for (i = 0; i < MAX_CAPTION_CHANNELS; i++)
		{
			WIN32_FILE_ATTRIBUTE_DATA fad;
			char szExtension[16];

			wsprintf(szExtension, i < 4 ? ".cc%d.txt" : ".text%d.txt", (i & 3) + 1);
			RelatedFile(ap->szCaptionOutputFilename[i], szMPEGFile, DATA_FOLDER, szExtension);
			if (GetFileAttributesEx(ap->szCaptionOutputFilename[i], GetFileExInfoStandard, &fad))
			{
				if (fad.nFileSizeLow || fad.nFileSizeHigh)
					ap->nCaptionProgramBytes[i] = 1;
				else
					DeleteFile(ap->szCaptionOutputFilename[i]);
			}
		}
		if (fRetVal)
			fRetVal = WriteXMLFile(ap, -1, v->pat.pmt[nPMTIndex].nProgramNumber, NULL, szChannel);
		DeleteCriticalSection(&ap->csThumbnailList);
	}
	if (ap != NULL)
		LocalFree(ap->tl);
	LocalFree(ap);
	LocalFree(szText);
	return fRetVal;
}

void Archive_Consolidate(HWND hDlg)
{
	int nPMTIndex, nFiles = 0;
	char szTemp[128];

	CursorWait(hDlg);
	FOR_EACH_RECORDED(nPMTIndex)
	{
		char szFolder[MAX_PATH + 8], szSearch[MAX_PATH + 16];
		WIN32_FIND_DATA fd;
		HANDLE hFind;

		if (lstrlen(archive->ap[nPMTIndex]->szOutputLocation) == 0)
			continue;
		lstrcpyn(szFolder, archive->ap[nPMTIndex]->szOutputLocation, MAX_PATH);
		Archive_AddBackslash(szFolder);
		wsprintf(szSearch, "%sdata\\*.events", szFolder);
		hFind = FindFirstFile(szSearch, &fd);
		if (hFind == INVALID_HANDLE_VALUE)
			continue;
		do
		{
			char szEvents[MAX_PATH], szXML[MAX_PATH], szMPEG[MAX_PATH], szChannelName[64], szDate[16];

			// The folder can be the same for all channels: each one takes its own files
			Archive_ChannelName(nPMTIndex, szChannelName);
			CleanupFileName(szChannelName);
			if (lstrlen(szFolder) + lstrlen(fd.cFileName) + lstrlen(DATA_FOLDER) >= MAX_PATH || !GetRecordingDate(fd.cFileName, szChannelName, szDate))
				continue;
			wsprintf(szMPEG, "%s%s", szFolder, fd.cFileName);
			SetExtension(szMPEG, ".mpg");
			RelatedFile(szEvents, szMPEG, DATA_FOLDER, ".events");
			RelatedFile(szXML, szMPEG, DATA_FOLDER, ".xml");
			if (GetFileAttributes(szXML) == 0xffffffff && ConsolidateFile(szEvents, szMPEG, nPMTIndex))
				nFiles++;
		} while (FindNextFile(hFind, &fd));
		FindClose(hFind);
	}
	CursorNormal();
	if (nFiles == 0)
		lstrcpy(szTemp, "No files needed consolidation");
	else
		wsprintf(szTemp, "%d file(s) were consolidated", nFiles);
	MessageBox(hDlg, szTemp, gszAppName, MB_ICONINFORMATION);
}

// ---- "Confirm Deletion" ----

static BOOL CALLBACK ConfirmDeletionDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	switch (uMsg)
	{
	case WM_INITDIALOG:
		SetDlgItemText(hDlg, IDC_ARCHIVE_CONFIRM_DELETE_FILENAME, (char *)lParam);
		return TRUE;
	case WM_CLOSE:
		EndDialog(hDlg, FALSE);
		break;
	case WM_COMMAND:
		if (LOWORD(wParam) == IDOK)
			v->fArchiveDeleteConfirm = IsDlgButtonChecked(hDlg, IDC_ARCHIVE_CONFIRM_DELETE_DONT_ASK);
		if (LOWORD(wParam) == IDOK || LOWORD(wParam) == IDCANCEL)
			EndDialog(hDlg, LOWORD(wParam) == IDOK);
		break;
	}
	return FALSE;
}

BOOL Archive_ConfirmDeletion(HWND hWnd, char * szName)
{
	if (v->fArchiveDeleteConfirm)		// "Don't ask me this again"
		return TRUE;
	return DialogBoxParam(v->hInstance, MAKEINTRESOURCE(IDD_ARCHIVE_CONFIRM_DELETE), hWnd, ConfirmDeletionDlgProc, (LPARAM)szName) == TRUE;
}

// ------------------------------------------------------------------------------------
// Status window

static void GetRecordedString(char * szOutput, double dTotal)
{
	if (dTotal / 1024.0 / 1024.0 / 1024.0 > 1000)
		sprintf(szOutput, "%.3f TB", dTotal / 1024.0 / 1024.0 / 1024.0 / 1024.0);
	else if (dTotal / 1024.0 / 1024.0 > 1000)
		sprintf(szOutput, "%.3f GB", dTotal / 1024.0 / 1024.0 / 1024.0);
	else			
		sprintf(szOutput, "%.1f MB", dTotal / 1024.0 / 1024.0);
}

static HFONT StatusFont(HDC hDC, int nTenths, int nWeight)
{
	return CreateFont(-MulDiv(nTenths, GetDeviceCaps(hDC, LOGPIXELSY), 720), 0, 0, 0, nWeight, FALSE, FALSE, FALSE,
					  ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, FF_DONTCARE | VARIABLE_PITCH, "Arial Unicode MS");
}

static DWORD WINAPI BeepThread(LPVOID pvarg)
{
	DWORD dwLastErrorTime[5] = {0};		// ERROR_BEEP_*
	int i, nErrorBeep = 0;

	Sleep(1000);	// snooze while the data thread starts
	while (!archive->fTerminateBeepThread)
	{
		int nNow = archive->nErrorBeep;

		if (nNow != nErrorBeep)
		{
			int nNotify = 0;

			// Not more than one message of a kind in 5 minutes
			for (i = 0; i < 5; i++)
			{
				if ((nNow & (1 << i)) && (dwLastErrorTime[i] == 0 || GetTickCount() - dwLastErrorTime[i] > 5 * 60 * 1000))
				{
					dwLastErrorTime[i] = GetTickCount() | 1;
					nNotify |= 1 << i;
				}
			}
			if (nNotify & ERROR_BEEP_MPEG)
			{
				char szChannelName[64];

				Archive_ChannelName(archive->nErrorPMTIndex, szChannelName);
				Archive_EventF(EVENT_ICON_WARNING, "MPEG:  %s - %s%s%s%s", szChannelName,
							   nNotify & ERROR_BEEP_SCRAMBLED ? "scrambled " : "",
							   nNotify & ERROR_BEEP_NO_DATA ? "no-data " : "",
							   nNotify & ERROR_BEEP_NO_ASYNC_IO ? "no I/Os " : "",
							   nNotify & ERROR_BEEP_INVALID ? "invalid " : "");
			}
			if (nNotify & ERROR_BEEP_DISK_SPACE)
				ArchiveEventListWrite(EVENT_ICON_WARNING, "Low space ", "");
			nErrorBeep = nNow;
		}

		if (nNow && !archive->fSilent)
		{
			PlaySound(archive->szAlarmSoundFilename, NULL, SND_FILENAME | SND_SYNC);
			for (i = 0; i < 100 && !archive->fTerminateBeepThread; i++)
				Sleep(100);
		}
		else
			Sleep(100);
	}
	InterlockedDecrement(&archive->lThreads);
	return 0;
}

static char * StatusText(PARCHIVEPROGRAM ap, int * pnError)
{
	int nStatus = ap->nStatus;

	*pnError = 0;
	if (nStatus == STATUS_NORMAL)
		return "Normal";
	*pnError = ERROR_BEEP_INVALID;
	if (!(nStatus & STATUS_NORMAL))
		return "Invalid";
	if (nStatus & STATUS_SCRAMBLED)
	{
		*pnError = ERROR_BEEP_SCRAMBLED;
		return "Scrambled";
	}
	if (nStatus & STATUS_NO_DATA)
	{
		*pnError = ERROR_BEEP_NO_DATA;
		return "No Data";
	}
	*pnError = ERROR_BEEP_NO_ASYNC_IO;
	return "No I/Os";
}

static double GetMinimumFreeSpace()
{
	double dMinimum = 1024.0 * 1024.0 * 1024.0;
	int i;

	for (i = 0; i < 26; i++)
	{
		if (archive->bActiveDrive[i])
			dMinimum = min(dMinimum, archive->dDriveFreeSpace[i]);
	}
	return dMinimum;
}

// Each second: also while the window is minimized
static void UpdateErrors()
{
	int nPMTIndex, nChannels = 0, nBad = 0, nBeep = 0;

	FOR_EACH_RECORDED(nPMTIndex)
	{
		int nError;

		StatusText(archive->ap[nPMTIndex], &nError);
		nChannels++;
		if (nError)
		{
			nBad++;
			if (nBeep == 0)
				archive->nErrorPMTIndex = nPMTIndex;
			nBeep |= nError;
		}
	}
	if (archive->nErrorGB > 0 && GetMinimumFreeSpace() < (double)archive->nErrorGB)
		nBeep |= ERROR_BEEP_DISK_SPACE;
	archive->nErrorBeep = nBeep;

	if (archive->nSeriousErrorCounter)
		archive->nSeriousErrorCounter--;
	if (nBad * 2 > nChannels && !archive->nSeriousErrorCounter && archive->nSeconds > 5)
	{
		archive->nSeriousErrorCounter = 60;
		Archive_EventF(EVENT_ICON_STOP, "Serious error - %d out of %d channels error status", nBad, nChannels);
	}
}

static void AddSecond(SYSTEMTIME * pst)
{
	if (++pst->wSecond <= 59)
		return;
	pst->wSecond = 0;
	if (++pst->wMinute <= 59)
		return;
	pst->wMinute = 0;
	if (++pst->wHour <= 23)
		return;
	pst->wHour = 0;
	pst->wDay++;
}

static void Text(HDC hDC, int x, int y, char * szText)
{
	Mixed_TextOut(hDC, x, y, szText, -1);
}

static int TextWidth(HDC hDC, char * szText)
{
	SIZE size;
	GetTextExtentPoint(hDC, szText, lstrlen(szText), &size);
	return size.cx;
}

// Returns where it begins
static int TextRight(HDC hDC, int nRight, int y, char * szText)
{
	int x = nRight - TextWidth(hDC, szText);
	Text(hDC, x, y, szText);
	return x;
}

// Shortens szText (it's changed) to nWidth
static void TextFit(HDC hDC, int x, int y, char * szText, int nWidth)
{
	int nLength = lstrlen(szText);

	while (nLength > 0 && TextWidth(hDC, szText) > nWidth)
		szText[--nLength] = '\0';
	Text(hDC, x, y, szText);
}

static void EstimateText(char * szOutput, char * szPrefix, double dSeconds)
{
	int nMinutes = (int)min(dSeconds / 60.0, 100000000.0);
	int nDays = nMinutes / 1440;

	if (nDays)
		wsprintf(szOutput, "%s%dd%02dh%02dm", szPrefix, nDays, nMinutes / 60 % 24, nMinutes % 60);
	else
		wsprintf(szOutput, "%s%dh%02dm", szPrefix, nMinutes / 60, nMinutes % 60);
}

// What's on the main window, for when that is hidden
static int PaintMainStatus(HDC hDC, int y)
{
	char szTemp[1024];
	SIZE size;

	GetTextExtentPoint(hDC, "M", 1, &size);
	Text(hDC, 5, y, "Continuity Errors:");
	FormatErrorCount(szTemp, v->nContinuityErrors);
	Text(hDC, 130, y, szTemp);
	Text(hDC, 5, y + size.cy, "TEI Errors:");
	FormatErrorCount(szTemp, v->nTEIErrors);
	Text(hDC, 130, y + size.cy, szTemp);
	if (GetSyncLossCount != NULL)
	{
		Text(hDC, 5, y + size.cy * 2, "Sync losses:");
		wsprintf(szTemp, "%d", v->nSyncLossCount);
		Text(hDC, 130, y + size.cy * 2, szTemp);
	}
	if (GetRetuneCount != NULL)
	{
		Text(hDC, 5, y + size.cy * 3, "Retunes:");
		wsprintf(szTemp, "%d", v->nRetuneCount);
		Text(hDC, 130, y + size.cy * 3, szTemp);
	}

	Text(hDC, 205, y, "Mux. bitrate:");
	lstrcpy(szTemp, "n/a");
	EnterCriticalSection(&v->ss.csPIDCounter);
	if (v->dDisplayMuxRate > 0 && v->nMuxRateCounter)
		sprintf(szTemp, "%.0f bps", (v->dDisplayMuxRate / (double)v->nMuxRateCounter) * 8.0);
	LeaveCriticalSection(&v->ss.csPIDCounter);
	Text(hDC, 305, y, szTemp);
	Text(hDC, 205, y + size.cy, "Last sec.:");
	sprintf(szTemp, "%.3f Mbit", (double)v->lnPIDSecondCounter[59] * 8.0 / 1000.0 / 1000.0);
	Text(hDC, 305, y + size.cy, szTemp);
	Text(hDC, 205, y + size.cy * 2, "Tuner:");
	memset(szTemp, 0, sizeof(szTemp));
	if (GetTunerString != NULL)
		GetTunerString(szTemp);
	else
		lstrcpy(szTemp, "n/a");
	Text(hDC, 305, y + size.cy * 2, szTemp);
	Text(hDC, 205, y + size.cy * 3, "Signal:");
	memset(szTemp, 0, sizeof(szTemp));
	if (GetSignalString != NULL)
		GetSignalString(szTemp);
	else
		lstrcpy(szTemp, "n/a");
	Text(hDC, 305, y + size.cy * 3, szTemp);
	return y + size.cy * 4 + size.cy / 2;
}

// Returns the average rate in Kb/s
static int PaintGraph(HDC hDC, PARCHIVEPROGRAM ap, int y, int nRight)
{
	RECT rc;
	POINT pt[MAX_HISTORIC_SAMPLES];
	char szTemp[64];
	int nLeft = 55, nWidth = nRight - 60 - nLeft, nAverage = 0;
	int i, nSamples = 0, nPeak = 0;

	SetRect(&rc, 2, y, nRight - 5, y + 25);
	FrameRect(hDC, &rc, archive->hGreenBrush);

	SetRect(&rc, nLeft, y + 3, nLeft + (int)((double)max(nWidth, 0) * ap->nLastSampleGraphBytes / ap->nGraphBytesMax), y + 5);
	FillRect(hDC, &rc, ap->nStatus == STATUS_NORMAL ? archive->hGreenBrush : archive->hRedBrush);

	wsprintf(szTemp, "%d Kb", MulDiv(ap->nGraphBytesMin, 8, 1000));
	Text(hDC, 5, y, szTemp);
	wsprintf(szTemp, "%d Kb", MulDiv(ap->nGraphBytesMax, 8, 1000));
	Text(hDC, 5, y + 11, szTemp);
	wsprintf(szTemp, "%d Kb", MulDiv(ap->nLastSampleGraphBytes, 8, 1000));
	Text(hDC, nRight - 55, y, szTemp);
	if (ap->dGraphBytesTotalCount > 0.0)
	{
		nAverage = (int)(ap->dGraphBytesTotal * 8.0 / ap->dGraphBytesTotalCount / 1000.0);
		wsprintf(szTemp, "%d Kb", nAverage);
		Text(hDC, nRight - 55, y + 11, szTemp);
	}

	nWidth = min(max(nWidth, 0), MAX_HISTORIC_SAMPLES);
	for (i = MAX_HISTORIC_SAMPLES - nWidth; i < MAX_HISTORIC_SAMPLES; i++)
		nPeak = max(nPeak, ap->nHistoricLastSampleGraphBytes[i]);
	for (i = MAX_HISTORIC_SAMPLES - nWidth; i < MAX_HISTORIC_SAMPLES && nPeak; i++, nSamples++)
	{
		pt[nSamples].x = nLeft + nSamples;
		pt[nSamples].y = y + 20 - (int)(14.0 * ap->nHistoricLastSampleGraphBytes[i] / nPeak);
	}
	if (nSamples)
	{
		HGDIOBJ hOldPen = SelectObject(hDC, archive->hYellowPen);
		Polyline(hDC, pt, nSamples);
		SelectObject(hDC, hOldPen);
	}
	return nAverage;
}

static void PaintProgram(HDC hDC, int nPMTIndex, int y, int nRight, int * pnAverage)
{
	PARCHIVEPROGRAM ap = archive->ap[nPMTIndex];
	char szTemp[1100], szRecorded[64];
	int nError, nEnd, nLeft;
	__int64 nRemaining;
	char * szStatus = StatusText(ap, &nError);

	SelectObject(hDC, archive->hSmallTextFontBold);
	SetTextColor(hDC, nError ? RGB(0xff, 0x00, 0x00) : RGB(0x00, 0xff, 0x00));
	Text(hDC, 5, y, szStatus);

	// First line: channel, program, bytes and time of the file
	SelectObject(hDC, archive->hSmallTextFont);
	SetTextColor(hDC, RGB(0x00, 0xff, 0xff));
	wsprintf(szTemp, "%03d:%02d:%02d:%02d", ap->stCurrentFileRun.wDay, ap->stCurrentFileRun.wHour, ap->stCurrentFileRun.wMinute, ap->stCurrentFileRun.wSecond);
	nEnd = TextRight(hDC, nRight - 5, y, szTemp);
	GetRecordedString(szRecorded, ap->dCurrentFileWritten);
	wsprintf(szTemp, " Current: %s ", szRecorded);
	nEnd = TextRight(hDC, nEnd, y, szTemp);
	wsprintf(szTemp, "%d [%s]", v->pat.pmt[nPMTIndex].nProgramNumber, ap->szChannelName);
	TextFit(hDC, 80, y, szTemp, 135);
	nLeft = 80 + TextWidth(hDC, szTemp);
	switch (ap->nEPGType)
	{
	case EPG_TYPE_30_MIN:	lstrcpy(szTemp, " 30 minute"); break;
	case EPG_TYPE_60_MIN:	lstrcpy(szTemp, " 60 minute"); break;
	case EPG_TYPE_10_SEC:	lstrcpy(szTemp, " 10 sec"); break;
	default:				wsprintf(szTemp, " %s", ap->szCurrentProgram); break;
	}
	TextFit(hDC, nLeft, y, szTemp, nEnd - nLeft);

	// Second line: file name, days of EPG, all bytes, remaining time of the program
	y += 13;
	nRemaining = max(ToFileTime(&ap->stCurrentStart) + DurationOf(&ap->stCurrentDuration) - Now(), 0) / SECONDS;
	wsprintf(szTemp, "%02d:%02d:%02d", (int)(nRemaining / 3600), (int)(nRemaining / 60 % 60), (int)(nRemaining % 60));
	nEnd = TextRight(hDC, nRight - 5, y, szTemp);
	GetRecordedString(szRecorded, ap->dAllBytesWritten);
	wsprintf(szTemp, " All: %s ", szRecorded);
	nEnd = TextRight(hDC, nEnd, y, szTemp);
	if (ap->nEPGHours)
	{
		sprintf(szTemp, " EPG: %.2f ", (double)ap->nEPGHours / 24.0);
		if (archive->fEPGWarning)
			SetTextColor(hDC, ap->nEPGHours < archive->nEPGWarningHours ? RGB(0xff, 0x00, 0x00) : RGB(0x00, 0xff, 0x00));
		nEnd = TextRight(hDC, nEnd, y, szTemp);
		SetTextColor(hDC, RGB(0x00, 0xff, 0xff));
	}
	lstrcpy(szTemp, ap->szOutputFileName);
	TextFit(hDC, 5, y, szTemp, nEnd - 5);

	*pnAverage = ap->nGraphBytesMax ? PaintGraph(hDC, ap, y + 14, nRight) : 0;
}

static BYTE * GetVideoFrame(int nPMTIndex, int nES)
{
	switch (v->pat.pmt[nPMTIndex].es[nES].nStreamType)
	{
	case 0x01:	// MPEG-1
	case 0x02:	// MPEG-2
	case 0x10:	// MPEG-4
	case 0x1b:	// H.264
	case 0x24:	// H.265
	case 0x80:	// DCII
	case 0xea:	// VC1
		return v->pat.pmt[nPMTIndex].es[nES].pRGBVideoFrame;
	}
	return NULL;
}

// The next program with a picture. The critical section of the thumbnails must have been entered
static void FindNextThumbnail()
{
	int nTry, nES, nPrograms;

	for (nPrograms = 0; nPrograms < MAX_PAT_ENTRIES && v->pat.pmt[nPrograms].nPMTPID != 0; nPrograms++)
		;
	for (nTry = 1; nTry <= nPrograms; nTry++)
	{
		int nPMTIndex = (archive->nCurrentThumbnailDisplay + nTry) % nPrograms;

		if (!Archive_IsProgram(nPMTIndex))
			continue;
		for (nES = 0; nES < MAX_ESLIST_ENTRIES && v->pat.pmt[nPMTIndex].es[nES].nESPID != 0; nES++)
		{
			if (GetVideoFrame(nPMTIndex, nES) != NULL)
			{
				archive->nCurrentThumbnailDisplay = nPMTIndex;
				archive->nThumbnailES = nES;
				archive->fNeedNewThumbnail = FALSE;
				return;
			}
		}
	}
}

// Returns its width
static int PaintThumbnail(HDC hDC, int y)
{
	int nWidth = 0, nPMTIndex, nES;

	if (archive->fLowRateUIUpdates)
		return 0;
	EnterCriticalSection(&v->csThumbnails);
	if (archive->fNeedNewThumbnail)
		FindNextThumbnail();
	nPMTIndex = archive->nCurrentThumbnailDisplay;
	nES = archive->nThumbnailES;
	if (Archive_IsProgram(nPMTIndex) && GetVideoFrame(nPMTIndex, nES) != NULL)
	{
		char szTemp[128];

		nWidth = v->pat.pmt[nPMTIndex].es[nES].nVideoWidth;
		_ISDrawRGB(hDC, GetVideoFrame(nPMTIndex, nES), nWidth, v->pat.pmt[nPMTIndex].es[nES].nVideoHeight,
				   5, y + 5, nWidth, v->pat.pmt[nPMTIndex].es[nES].nVideoHeight, NULL);
		SetBkMode(hDC, TRANSPARENT);
		SetTextColor(hDC, RGB(0x00, 0xff, 0x00));
		wsprintf(szTemp, "%d [%s]", v->pat.pmt[nPMTIndex].nProgramNumber, archive->ap[nPMTIndex]->szChannelName);
		Text(hDC, 5, y + 5, szTemp);
	}
	LeaveCriticalSection(&v->csThumbnails);
	return nWidth;
}

static void PaintEvents(HDC hDC, int x, int y, int nBottom)
{
	int i;

	EnterCriticalSection(&archive->csEventList);
	SetTextColor(hDC, RGB(0x00, 0xff, 0x00));
	SelectObject(hDC, archive->hSmallTextFontBold);
	for (i = 0; i < MAX_EVENTS && y < nBottom && archive->eventlist[i].nEventType != 0; i++, y += 16)
	{
		SYSTEMTIME st = archive->eventlist[i].stEvent;
		char szTemp[160];

		if (archive->fLocalTime)
			SystemTimeToTzSpecificLocalTime(NULL, &archive->eventlist[i].stEvent, &st);
		DrawIconEx(hDC, x + 10, y + 5, archive->hStatusIcon[archive->eventlist[i].nEventType - 1], 16, 16, 0, NULL, DI_NORMAL);
		wsprintf(szTemp, "%02d:%02d:%02d %s", st.wHour, st.wMinute, st.wSecond, archive->eventlist[i].szShort);
		Text(hDC, x + 28, y + 5, szTemp);
	}
	LeaveCriticalSection(&archive->csEventList);
}

static void PaintStatus(HWND hWnd)
{
	PAINTSTRUCT ps;
	RECT rc;
	HDC hRealDC = BeginPaint(hWnd, &ps);
	HDC hDC = CreateCompatibleDC(hRealDC);
	HBITMAP hBitmap, hOldBitmap;
	HGDIOBJ hOldFont;
	char szTemp[1024];
	char szFreeSpace[1024] = {0};
	int nPMTIndex, i, y = 0;
	int nPending = 0, nMaximum = 0;
	int nRunTime, nFreeSpaceEnd = 150;
	double dFreeSpace = 0.0, dMinimum = GetMinimumFreeSpace(), dKilobits = 0.0;

	GetClientRect(hWnd, &rc);
	hBitmap = CreateCompatibleBitmap(hRealDC, max(rc.right, 1), max(rc.bottom, 1));
	hOldBitmap = SelectObject(hDC, hBitmap);
	hOldFont = GetCurrentObject(hDC, OBJ_FONT);
	SetBkMode(hDC, TRANSPARENT);

	// First line: pending writes, free space, run time
	FOR_EACH_RECORDED(nPMTIndex)
	{
		for (i = 0; i < MAX_ASYNC_IO; i++)
		{
			if (archive->ap[nPMTIndex]->fWritePending[i])
				nPending++;
		}
		nMaximum += MAX_ASYNC_IO;
	}
	archive->nMaxIOsPending = max(archive->nMaxIOsPending, nPending);
	if (!archive->fNonOverlapped)
	{
		wsprintf(szTemp, "I/Os %d (max %d/%d)", nPending, archive->nMaxIOsPending, nMaximum);
		SetTextColor(hDC, archive->nMaxIOsPending > nMaximum / 2 ? RGB(0xff, 0xff, 0x00) : RGB(0x00, 0xff, 0x00));
		Text(hDC, 5, y, szTemp);
	}

	SetTextColor(hDC, RGB(0x00, 0xff, 0x00));
	for (i = 0; i < 26; i++)
	{
		if (archive->bActiveDrive[i])
		{
			sprintf(&szFreeSpace[lstrlen(szFreeSpace)], "%c: %.1f GB%s ", i + 'A', archive->dDriveFreeSpace[i], archive->bFileRemovalActive[i] ? "*" : "");
			dFreeSpace += archive->dDriveFreeSpace[i];
		}
	}
	if (archive->dMoveFreeSpace > 0.0)
		sprintf(&szFreeSpace[lstrlen(szFreeSpace)], " (%c: %.1f GB)", toupper(archive->szAutoRemoveLocation[0]), archive->dMoveFreeSpace);
	if (lstrlen(szFreeSpace))
	{
		if (archive->nErrorGB > 0 && dMinimum < (double)archive->nErrorGB)
			SetTextColor(hDC, RGB(0xff, 0x00, 0x00));
		else if (archive->nWarningGB > 0 && dMinimum < (double)archive->nWarningGB)
			SetTextColor(hDC, RGB(0xff, 0xff, 0x00));
		Text(hDC, 150, y, szFreeSpace);
		nFreeSpaceEnd = 150 + TextWidth(hDC, szFreeSpace);
	}

	SetTextColor(hDC, RGB(0x00, 0xff, 0x00));
	wsprintf(szTemp, "%03d:%02d:%02d:%02d", archive->stTotalRun.wDay, archive->stTotalRun.wHour, archive->stTotalRun.wMinute, archive->stTotalRun.wSecond);
	nRunTime = TextRight(hDC, rc.right - 5, y, szTemp);

	y = 20;
	if (archive->fHideMain)
		y = PaintMainStatus(hDC, y);
	FOR_EACH_RECORDED(nPMTIndex)
	{
		int nAverage;

		PaintProgram(hDC, nPMTIndex, y, rc.right, &nAverage);
		dKilobits += nAverage;
		y += 55;
		if (y > rc.bottom)
			break;
	}

	// Now the bitrate is known: how long there is space
	SelectObject(hDC, hOldFont);
	SetTextColor(hDC, RGB(0x00, 0xff, 0x00));
	if (dKilobits > 0.0 && dFreeSpace > 0.0)
	{
		double dSeconds = 1024.0 * 1024.0 * 1024.0 * 8.0 / 1000.0 / dKilobits;	// of each GB

		EstimateText(szTemp, "", dFreeSpace * dSeconds);
		if (nFreeSpaceEnd + TextWidth(hDC, szTemp) < nRunTime - 5)
			TextRight(hDC, nRunTime - 5, 0, szTemp);
		if (archive->dMoveFreeSpace > 0.0)
		{
			EstimateText(szTemp, "+", archive->dMoveFreeSpace * dSeconds);
			TextRight(hDC, nRunTime - 5, 10, szTemp);
		}
	}

	PaintEvents(hDC, PaintThumbnail(hDC, y), y, rc.bottom);

	SelectObject(hDC, hOldFont);
	BitBlt(hRealDC, 0, 25, rc.right, rc.bottom, hDC, 0, 0, SRCCOPY);
	SelectObject(hDC, hOldBitmap);
	DeleteObject(hBitmap);
	DeleteDC(hDC);
	EndPaint(hWnd, &ps);
}

// ---- "Archive Warning" ----

static BOOL CALLBACK TerminateDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	switch (uMsg)
	{
	case WM_INITDIALOG:
		SetFocus(GetDlgItem(hDlg, IDCANCEL));
		break;
	case WM_CLOSE:
		EndDialog(hDlg, FALSE);
		break;
	case WM_COMMAND:
		if (LOWORD(wParam) == IDOK && IsDlgButtonChecked(hDlg, IDC_ARCHIVE_TERMINATE_DONT_ASK))
		{
			archive->fDontPromptTerminate = TRUE;
			SaveArchiveSetting("DontPromptTerminate", TRUE);
		}
		if (LOWORD(wParam) == IDOK || LOWORD(wParam) == IDCANCEL)
			EndDialog(hDlg, LOWORD(wParam) == IDOK);
		break;
	}
	return FALSE;
}

static void HideMainWindow(BOOL fHide)
{
	archive->fHideMain = fHide;
	if (fHide != archive->fMainHidden)
	{
		archive->fMainHidden = fHide;
		ShowWindow(v->hWndMainWindow, fHide ? SW_HIDE : SW_SHOW);
	}
}

static void StatusTimer(HWND hWnd)
{
	int nPMTIndex;

	archive->nSeconds++;
	FOR_EACH_RECORDED(nPMTIndex)
		AddSecond(&archive->ap[nPMTIndex]->stCurrentFileRun);
	AddSecond(&archive->stTotalRun);

	// The main window does it when it's painted
	if (GetSyncLossCount != NULL)
		v->nSyncLossCount = GetSyncLossCount(FALSE);
	if (GetRetuneCount != NULL)
		v->nRetuneCount = GetRetuneCount(FALSE);

	if (archive->nSeconds % 2 == 1)
		UpdateOutputFreeSpace();
	if (++archive->nThumbnailCounter >= 2)
	{
		archive->nThumbnailCounter = 0;
		archive->fNeedNewThumbnail = TRUE;
	}
	if (archive->nSeconds % 60 == 1)
		UpdateEPGHours();
	UpdateErrors();
	if (archive->fLowRateUIUpdates)
		InvalidateRect(hWnd, NULL, FALSE);
}

BOOL CALLBACK ArchiveRunDialogProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	int nPMTIndex, i;

	switch(uMsg)
	{
	case WM_INITDIALOG:
		{
			HDC hDC;
			char szTemp[MAX_PATH + 32];

			v->hWndArchiveRun = archive->hWndStatus = hWnd;
			hDC = GetDC(hWnd);
			archive->hSmallTextFont = StatusFont(hDC, 75, 400);
			archive->hSmallTextFontBold = StatusFont(hDC, 90, 500);
			ReleaseDC(hWnd, hDC);
			archive->hGreenBrush = CreateSolidBrush(RGB(0x00, 0xff, 0x00));
			archive->hRedBrush = CreateSolidBrush(RGB(0xff, 0x00, 0x00));
			archive->hGreenPen = CreatePen(PS_SOLID, 1, RGB(0x00, 0xff, 0x00));
			archive->hYellowPen = CreatePen(PS_SOLID, 1, RGB(0xff, 0xff, 0x00));
			archive->hStatusIcon[EVENT_ICON_INFORMATION - 1] = LoadImage(v->hInstance, MAKEINTRESOURCE(IDI_LOG_INFO), IMAGE_ICON, 16, 16, 0);
			archive->hStatusIcon[EVENT_ICON_STOP - 1] = LoadImage(v->hInstance, MAKEINTRESOURCE(IDI_LOG_STOP), IMAGE_ICON, 16, 16, 0);
			archive->hStatusIcon[EVENT_ICON_WARNING - 1] = LoadImage(v->hInstance, MAKEINTRESOURCE(IDI_LOG_WARNING), IMAGE_ICON, 16, 16, 0);

			SetTimer(hWnd, 1, 250, NULL);
			SetTimer(hWnd, 2, 1000, NULL);
			_snprintf(szTemp, sizeof(szTemp) - 1, "Archive Status - %s", lstrlen(v->szProfileName) ? v->szProfileName : "Default");
			szTemp[sizeof(szTemp) - 1] = '\0';
			SetWindowText(hWnd, szTemp);
			if (v->nArchiveWindowW && v->nArchiveWindowH)
				SetWindowPos(hWnd, NULL, v->nArchiveWindowX, v->nArchiveWindowY, v->nArchiveWindowW, v->nArchiveWindowH, SWP_NOZORDER);
			archive->fNeedNewThumbnail = TRUE;
			Archive_StartThread(BeepThread, NULL);
#ifndef _DEBUG
			ShowWindow(GetDlgItem(hWnd, IDC_ARCHIVE_RUN_DEBUG), SW_HIDE);
			EnableWindow(GetDlgItem(hWnd, IDC_ARCHIVE_RUN_DEBUG), FALSE);
#endif _DEBUG
			CheckDlgButton(hWnd, IDC_ARCHIVE_SILENT, archive->fSilent);
			CheckDlgButton(hWnd, IDC_ARCHIVE_LOCAL_TIME, archive->fLocalTime);
			HideMainWindow(archive->fHideTSReader || sw.fArchiveHidesMain);		// -nH only for this time
			CheckDlgButton(hWnd, IDC_ARCHIVE_HIDE_MAIN, archive->fHideMain);
		}
		break;
	case WM_CLOSE:
		v->fArchiveTerminate = v->fStopping || archive->fDontPromptTerminate
							|| DialogBox(v->hInstance, MAKEINTRESOURCE(IDD_ARCHIVE_TERMINATE), hWnd, TerminateDlgProc) == TRUE;
		if (v->fArchiveTerminate)
		{
			PostMessage(v->hWndMainWindow, WM_COMMAND, ID_RECORD_RECORDALLPROGRAMS, ARCHIVE_ONLY_STOP);
			if (archive->fShutdown && !v->fStopping)
				PostMessage(v->hWndMainWindow, WM_CLOSE, 0, 0);
		}
		return TRUE;
	case WM_DESTROY:
		{
			MSG msg;
			BOOL fWait;

			KillTimer(hWnd, 1);
			KillTimer(hWnd, 2);
			archive->fTerminateBeepThread = archive->fStopRemoval = TRUE;
			if (!IsIconic(hWnd) && !IsZoomed(hWnd))
			{
				RECT rc;

				GetWindowRect(hWnd, &rc);
				v->nArchiveWindowX = rc.left;
				v->nArchiveWindowY = rc.top;
				v->nArchiveWindowW = rc.right - rc.left;
				v->nArchiveWindowH = rc.bottom - rc.top;
			}
			if (archive->fMainHidden)
				ShowWindow(v->hWndMainWindow, SW_SHOW);
			do
			{
				// A copy stops after its current block
				for (i = 0, fWait = FALSE; i < 26; i++)
					fWait |= archive->bFileRemovalActive[i];
				while (PeekMessage(&msg, NULL, WM_PAINT, WM_PAINT, PM_REMOVE))
					DispatchMessage(&msg);
				if (fWait)
					Sleep(50);
			} while (fWait);
			archive->hWndStatus = NULL;

			DeleteObject(archive->hSmallTextFont);
			DeleteObject(archive->hSmallTextFontBold);
			DeleteObject(archive->hGreenBrush);
			DeleteObject(archive->hRedBrush);
			DeleteObject(archive->hGreenPen);
			DeleteObject(archive->hYellowPen);
			for (i = 0; i < 3; i++)
				DestroyIcon(archive->hStatusIcon[i]);
		}
		break;
	case WM_COMMAND:
		switch(LOWORD(wParam))
		{
#ifdef _DEBUG
		case IDC_ARCHIVE_RUN_DEBUG:
			ArchiveEventListWrite(EVENT_ICON_WARNING, "Debug", "debug long");
			break;
#endif _DEBUG
		case IDC_ARCHIVE_SILENT:
			archive->fSilent = IsDlgButtonChecked(hWnd, IDC_ARCHIVE_SILENT);
			SaveArchiveSetting("Silent", archive->fSilent);
			break;
		case IDC_ARCHIVE_LOCAL_TIME:
			archive->fLocalTime = IsDlgButtonChecked(hWnd, IDC_ARCHIVE_LOCAL_TIME);
			SaveArchiveSetting("LocalTime", archive->fLocalTime);
			InvalidateRect(hWnd, NULL, FALSE);
			break;
		case IDC_ARCHIVE_HIDE_MAIN:
			HideMainWindow(IsDlgButtonChecked(hWnd, IDC_ARCHIVE_HIDE_MAIN));
			archive->fHideTSReader = archive->fHideMain;
			SaveArchiveSetting("HideTSReader", archive->fHideTSReader);
			InvalidateRect(hWnd, NULL, FALSE);
			break;
		case IDC_ARCHIVE_DISABLE_COPY:
			archive->fDisableCopyDelete = IsDlgButtonChecked(hWnd, IDC_ARCHIVE_DISABLE_COPY);
			break;
		case IDC_ARCHIVE_RUN_FORCE_NEW:
			archive->fForceNew = TRUE;
			break;
		case IDC_ARCHIVE_RUN_RESET_COUNTS:
			PostMessage(v->hWndMainWindow, WM_COMMAND, ID_HELP_RESETALL, 0);
			break;
		case IDC_ARCHIVE_RUN_RESET_MIN_MAX:
			FOR_EACH_RECORDED(nPMTIndex)
			{
				archive->ap[nPMTIndex]->nGraphBytesMin = 1024 * 1024 * 1024;
				archive->ap[nPMTIndex]->nGraphBytesMax = 0;
			}
			archive->nMaxIOsPending = 0;
			break;
		}
		break;
	case WM_ACTIVATE:
		if (!archive->fMainHidden)
			PostMessage(v->hWndMainWindow, WM_ACTIVATE, 0, 0);
		break;
	case WM_TIMER:
		if (wParam == 1 && !archive->fLowRateUIUpdates && !IsIconic(hWnd))
			InvalidateRect(hWnd, NULL, FALSE);
		else if (wParam == 2)
			StatusTimer(hWnd);
		break;
	case WM_PAINT:
		if (IsIconic(hWnd))
			break;
		PaintStatus(hWnd);
		return TRUE;
	case WM_SIZE:
		InvalidateRect(hWnd, NULL, FALSE);
		break;
	}

	return FALSE;
}

// ------------------------------------------------------------------------------------
// Control Server

// INFO ARCHIVE
void SendArchiveStatus()
{
	int nPMTIndex;

	if (!Archive_Enter())
		return;
	FOR_EACH_RECORDED(nPMTIndex)
	{
		PARCHIVEPROGRAM ap = archive->ap[nPMTIndex];
		char szService[64], szTemp[1200];
		char * szStatus;
		int nError;

		wsprintf(szService, "2xx Service %d", v->pat.pmt[nPMTIndex].nProgramNumber);
		szTemp[sizeof(szTemp) - 1] = '\0';
		_snprintf(szTemp, sizeof(szTemp) - 1, "%s Name: %s\r\n", szService, ap->szChannelName);
		Reply(szTemp);
		if (ap->nEPGType == EPG_TYPE_LOCAL_EPG)
			wsprintf(szTemp, "%s EPG: Hours %d\r\n", szService, ap->nEPGHours);
		else
			wsprintf(szTemp, "%s EPG: n/a\r\n", szService);
		Reply(szTemp);
		_snprintf(szTemp, sizeof(szTemp) - 1, "%s Filename: %s\r\n", szService, ap->szOutputFileName);
		Reply(szTemp);
		_snprintf(szTemp, sizeof(szTemp) - 1, "%s Program: %s\r\n", szService, ap->szCurrentProgram);
		Reply(szTemp);
		szStatus = StatusText(ap, &nError);
		wsprintf(szTemp, "%s Status: %s\r\n", szService, nError == ERROR_BEEP_NO_ASYNC_IO ? "No I/Os available" : szStatus);
		Reply(szTemp);
	}
	Archive_Leave();
}

// INFO ARCHIVE-SPACE
void SendArchiveSpace()
{
	int i;

	if (!Archive_Enter())
		return;
	for (i = 0; i < 26; i++)
	{
		if (archive->bActiveDrive[i])
		{
			char szTemp[64];

			sprintf(szTemp, "2xx %c: %.1f GB\r\n", 'A' + i, archive->dDriveFreeSpace[i]);
			Reply(szTemp);
		}
	}
	Archive_Leave();
}

// INFO ARCHIVE-EPG: the channel with the least EPG
void SendArchiveEPG()
{
	int nPMTIndex, nHours = -1;
	char szTemp[64];

	if (!Archive_Enter())
		return;
	FOR_EACH_RECORDED(nPMTIndex)
	{
		PARCHIVEPROGRAM ap = archive->ap[nPMTIndex];

		if (ap->nEPGType == EPG_TYPE_LOCAL_EPG && (nHours == -1 || ap->nEPGHours < nHours))
			nHours = ap->nEPGHours;
	}
	if (nHours == -1)
		lstrcpy(szTemp, "5xx No EPG Channels\r\n");
	else
		wsprintf(szTemp, "2xx %d\r\n", nHours);
	Reply(szTemp);
	Archive_Leave();
}

#endif PRO
