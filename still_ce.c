// still_ce.c - thumbnails of video the built-in decoders can't handle (TSReader CE)
//
// H.264 with 4:2:2 or 10 bits, H.265 with 4:2:2 or without the decoder of Windows, and everything a built-in decoder has given up
// on. mpv, which also shows the live video, decodes one picture: a few pictures of the stream go to its standard input and
// the first one that can be decoded comes back from its standard output.
//
// The thread of the thumbnail keeps emptying the pipe from the parser all the time. The parser would wait for it otherwise,
// and with that the reception.

#ifndef LITE

#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <float.h>
#include <mmintrin.h>
#include "TSReader.h"
#include "resource.h"
#include "util.h"
#include "player_ce.h"
#include "still_ce.h"

extern PVARIABLES v;

#define MAX_STILL_BYTES		(32 * 1024 * 1024)
#define MAX_STILL_PLAYERS	2				// at the same time
#define STILL_SECONDS		30				// for all attempts
#define STILL_PLAYER_SECONDS	20			// for one of them, with a virus scanner the first start may be slow
#define STILL_WAIT_FOR_I	4000			// ms

// The number of coded pictures (a field may be one) the player gets. Some streams have no I pictures, only a part of each picture
// is new and all of it is there after a while
#define STILL_PICTURES		4
#define STILL_PICTURES_NO_I	160

typedef struct _tagStillDecode
{
	int nES;
	int nPID;
	int nFormat;
	HANDLE hPipe;							// from the parser
	BOOL fHDR;
	BOOL fLengths;							// the parser writes the length of each packet before it
	int nPacketLeft;
	BYTE bLength[sizeof(int)];
	int nLengthBytes;

	BYTE * pData;							// from the first sequence header on
	int nLength, nSize;
	int nScanned;
	int nHeaderAt;							// sequence header without a picture so far, or -1
	BOOL fAnyPicture;						// start with any, not only with I pictures
	BOOL fStarted;
	BOOL fFull;
	int nPictures;							// that have started

	HANDLE hProcess;
	HANDLE hInput, hOutput;					// our ends of the pipes of the player
	int nSent, nSend;
	char szHeader[64];
	int nHeader;
	BYTE * pImage;
	int nImage, nImageSize;
	int nWidth, nHeight;

	// Without the parser, nES is -1
	BOOL fNoIntra;
	int nMaxWidth, nMaxHeight;
	volatile BOOL * pfAbandon;
} STILLDECODE;

static HANDLE hPlayers;						// semaphore
static volatile BOOL fBusy[REAL_MAX_ES_PARSERS];

BOOL Still_Available()
{
	char szPath[MAX_PATH];

	return Player_Find(szPath, sizeof(szPath));
}

BOOL Still_Busy(int nES)
{
	return fBusy[nES];
}

// Not for a picture anymore: TSReader stops or the parser has moved on to another PID
static BOOL IsAbandoned(STILLDECODE * s)
{
	if (s->nES == -1)
		return *s->pfAbandon;
	return !v->fRunning || v->nESParsePID[s->nES] != s->nPID || v->hMPEGDecoderReadPipe[s->nES] != s->hPipe;
}

// p: at the byte after 00 00 01, at least two more follow
static BOOL IsSequenceHeader(int nFormat, const BYTE * p)
{
	switch (nFormat)
	{
	case STILL_H264:
		return (p[0] & 0x9f) == 7;
	case STILL_H265:
		return p[0] == (32 << 1);			// the VPS comes first
	case STILL_MPEG4:
		return p[0] >= 0x20 && p[0] <= 0x2f;
	}
	return p[0] == 0xb3;
}

static BOOL IsPicture(int nFormat, const BYTE * p)
{
	switch (nFormat)
	{
	case STILL_H264:						// first_mb_in_slice is 0
		return ((p[0] & 0x1f) == 1 || (p[0] & 0x1f) == 5) && (p[1] & 0x80);
	case STILL_H265:						// first_slice_segment_in_pic_flag, only of the base layer
		return (p[0] & 0x81) == 0 && (p[0] >> 1) < 32 && (p[1] >> 3) == 0 && (p[2] & 0x80);
	case STILL_MPEG4:
		return p[0] == 0xb6;
	}
	return p[0] == 0x00;
}

// Of a picture: can the decoder start with it?
static BOOL IsIntra(int nFormat, const BYTE * p)
{
	int nBits;

	switch (nFormat)
	{
	case STILL_H264:
		if ((p[0] & 0x1f) == 5)
			return TRUE;
		nBits = p[1] & 0x7f;				// slice_type follows, Exp-Golomb: 2 and 7 are I, 4 and 9 are SI
		return (nBits >> 4) == 3 || (nBits >> 2) == 5 || nBits == 8 || nBits == 10;
	case STILL_H265:						// IRAP
		return (p[0] >> 1) >= 16 && (p[0] >> 1) <= 23;
	case STILL_MPEG4:
		return (p[1] & 0xc0) == 0;
	}
	return ((p[2] >> 3) & 7) == 1;
}

BOOL Still_StartsWithoutIntra(int nFormat, const BYTE * pPacket, int nLength)
{
	BOOL fHeader = FALSE;
	int i;

	for (i = 0; i < nLength - 5; i++)
	{
		const BYTE * p = pPacket + i;

		if (p[0] || p[1] || p[2] != 1)
			continue;
		if (IsSequenceHeader(nFormat, p + 3))
			fHeader = TRUE;
		else if (fHeader && IsPicture(nFormat, p + 3))
			return !IsIntra(nFormat, p + 3);
	}
	return FALSE;
}

static void AddVideo(STILLDECODE * s, const BYTE * pData, int nLength)
{
	if (s->fFull)
		return;
	if (s->nLength + nLength > s->nSize)
	{
		int nSize = min(MAX_STILL_BYTES, max(s->nSize * 2, 2 * 1024 * 1024));
		BYTE * pNew;

		if (s->nLength + nLength > nSize)
		{
			s->fFull = TRUE;
			return;
		}
		pNew = (s->pData == NULL) ? LocalAlloc(LMEM_FIXED, nSize) : LocalReAlloc(s->pData, nSize, LMEM_MOVEABLE);
		if (pNew == NULL)
		{
			s->fFull = TRUE;
			return;
		}
		s->pData = pNew;
		s->nSize = nSize;
	}
	memcpy(s->pData + s->nLength, pData, nLength);
	s->nLength += nLength;

	for (; s->nScanned < s->nLength - 5; s->nScanned++)
	{
		const BYTE * p = s->pData + s->nScanned;

		if (p[0] || p[1] || p[2] != 1)
			continue;
		if (!s->fStarted && s->nHeaderAt < 0 && IsSequenceHeader(s->nFormat, p + 3))
			s->nHeaderAt = s->nScanned;
		else if (IsPicture(s->nFormat, p + 3))
		{
			if (!s->fStarted && s->nHeaderAt >= 0)
			{
				if (s->fAnyPicture || IsIntra(s->nFormat, p + 3))
				{
					s->fStarted = TRUE;
					if (s->nES != -1)
						fBusy[s->nES] = TRUE;
				}
				else
					s->nHeaderAt = -1;
			}
			if (s->fStarted)
				s->nPictures++;
		}
	}
	// Without a start there's no use for anything before the sequence header
	if (!s->fStarted || s->nHeaderAt > 0)
	{
		int nUnused = (s->nHeaderAt >= 0) ? s->nHeaderAt : s->nScanned;

		if (nUnused > 0)
		{
			s->nLength -= nUnused;
			memmove(s->pData, s->pData + nUnused, s->nLength);
			s->nScanned -= nUnused;
			if (s->nHeaderAt >= 0)
				s->nHeaderAt = 0;
		}
	}
}

// Takes what the parser has written, without waiting. Returns TRUE if there was something
static BOOL EmptyPipe(STILLDECODE * s)
{
	BYTE bBuffer[32768];
	BOOL fAny = FALSE;
	int nTurns;

	for (nTurns = 0; nTurns < 64 && s->hPipe != NULL; nTurns++)
	{
		DWORD dwAvailable = 0, dwRead = 0;
		BYTE * p = bBuffer;

		if (!PeekNamedPipe(s->hPipe, NULL, 0, NULL, &dwAvailable, NULL) || dwAvailable == 0)
			break;
		if (!ReadFile(s->hPipe, bBuffer, min(dwAvailable, sizeof(bBuffer)), &dwRead, NULL) || dwRead == 0)
			break;
		fAny = TRUE;
		if (!s->fLengths)
		{
			AddVideo(s, p, dwRead);
			continue;
		}
		while (dwRead > 0)
		{
			int nPart;

			if (s->nPacketLeft <= 0)
			{
				s->bLength[s->nLengthBytes++] = *p++;
				dwRead--;
				if (s->nLengthBytes == sizeof(s->bLength))
				{
					memcpy(&s->nPacketLeft, s->bLength, sizeof(s->nPacketLeft));
					s->nLengthBytes = 0;
				}
				continue;
			}
			nPart = min(s->nPacketLeft, (int)dwRead);
			AddVideo(s, p, nPart);
			p += nPart;
			dwRead -= nPart;
			s->nPacketLeft -= nPart;
		}
	}
	return fAny;
}

static BOOL StartPlayer(STILLDECODE * s, BOOL fNoIntra, BOOL fHDR)
{
	static const WCHAR * szFormats[] = {L"h264", L"hevc", L"mpegvideo", L"m4v"};
	static SECURITY_ATTRIBUTES sa = {sizeof(sa), NULL, TRUE};
	WCHAR szCommand[1024];
	WCHAR szFilter[256] = L"";
	char szPath[MAX_PATH];
	HANDLE hTheirInput = NULL, hTheirOutput = NULL;
	DWORD dwMode = PIPE_NOWAIT;

	if (!Player_Find(szPath, sizeof(szPath)))
		return FALSE;
	if (!CreatePipe(&hTheirInput, &s->hInput, &sa, 1024 * 1024))
		return FALSE;
	if (!CreatePipe(&s->hOutput, &hTheirOutput, &sa, 1024 * 1024))
	{
		CloseHandle(hTheirInput);
		return FALSE;
	}
	SetHandleInformation(s->hInput, HANDLE_FLAG_INHERIT, 0);
	SetHandleInformation(s->hOutput, HANDLE_FLAG_INHERIT, 0);
	SetNamedPipeHandleState(s->hInput, &dwMode, NULL, NULL);

	// Without an I picture the decoder doesn't show anything, unless it's told to. The later pictures are complete
	if (fNoIntra)
		_snwprintf(szFilter, 255, L"lavfi=[select=gte(n\\,%d)],", s->nPictures * 2 / 5);
	// HDR (HLG and PQ) to what a normal screen shows. Large pictures only take time here, unless they are to be saved
	if (fHDR)
		_snwprintf(szFilter + lstrlenW(szFilter), 255 - lstrlenW(szFilter),
			L"lavfi=[%szscale=t=linear:npl=203,format=gbrpf32le,zscale=p=bt709,tonemap=mobius:desat=0,zscale=t=bt709],",
			(v->fSaveThumbnails && v->fSavedThumbnailsFullSize) ? L"" : L"scale=min(iw\\,1920):-2,");
	if (s->nMaxWidth > 0)					// what a small picture needs, with square pixels
		_snwprintf(szFilter + lstrlenW(szFilter), 255 - lstrlenW(szFilter), L"lavfi=[scale=trunc(min(%d\\,%d*dar)/2)*2:trunc(min(%d\\,%d/dar)/2)*2],",
			s->nMaxWidth, s->nMaxHeight, s->nMaxHeight, s->nMaxWidth);
	_snwprintf(szCommand, 1023,
		L"\"%S\" --no-config --no-terminal --load-scripts=no --ytdl=no --no-audio --sid=no --hwdec=no --vd-lavc-threads=%d%s"
		L" --demuxer=lavf --demuxer-lavf-format=%s --demuxer-lavf-probesize=32 --demuxer-lavf-probe-info=no"
		L" --frames=1 --vf=%sformat=rgb24 --ovc=ppm --of=image2pipe --o=- -- -",
		szPath, fNoIntra ? 4 : 1, fNoIntra ? L" --vd-lavc-show-all=yes" : L"", szFormats[s->nFormat], szFilter);
	szCommand[1023] = '\0';
	s->hProcess = Player_Start(szCommand, hTheirInput, hTheirOutput,
		                                 v->nThumbnailProcessingThreadPriority == 2 ? IDLE_PRIORITY_CLASS : BELOW_NORMAL_PRIORITY_CLASS);
	CloseHandle(hTheirInput);
	CloseHandle(hTheirOutput);
	s->nSent = 0;
	s->nSend = s->nLength;
	s->nHeader = 0;
	return s->hProcess != NULL;
}

static void StopPlayer(STILLDECODE * s)
{
	if (s->hProcess != NULL)
	{
		TerminateProcess(s->hProcess, 0);
		CloseHandle(s->hProcess);
	}
	if (s->hInput != NULL)
		CloseHandle(s->hInput);
	if (s->hOutput != NULL)
		CloseHandle(s->hOutput);
	s->hProcess = s->hInput = s->hOutput = NULL;
}

// "P6 width height 255" and the picture. Returns FALSE if it's something else
static BOOL AddOutput(STILLDECODE * s, const BYTE * p, int nLength)
{
	while (s->pImage == NULL && nLength > 0)
	{
		int nMaximum = 0;
		int i, nSpaces = 0;

		if (s->nHeader >= sizeof(s->szHeader) - 1)
			return FALSE;
		s->szHeader[s->nHeader++] = *p++;
		s->szHeader[s->nHeader] = '\0';
		nLength--;
		for (i = 0; i < s->nHeader; i++)
			nSpaces += (s->szHeader[i] == ' ' || s->szHeader[i] == '\n');
		if (nSpaces < 4)
			continue;
		if (sscanf(s->szHeader, "P6 %d %d %d", &s->nWidth, &s->nHeight, &nMaximum) != 3 || nMaximum != 255)
			return FALSE;
		if (s->nWidth < 16 || s->nHeight < 16 || s->nWidth > 8192 || s->nHeight > 8192)
			return FALSE;
		s->nImageSize = s->nWidth * s->nHeight * 3;
		s->nImage = 0;
		s->pImage = LocalAlloc(LMEM_FIXED, s->nImageSize);
		if (s->pImage == NULL)
			return FALSE;
	}
	nLength = min(nLength, s->nImageSize - s->nImage);
	if (nLength > 0)
	{
		memcpy(s->pImage + s->nImage, p, nLength);
		s->nImage += nLength;
	}
	return TRUE;
}

// One start of the player with the video collected so far
static BOOL RunPlayer(STILLDECODE * s, BOOL fNoIntra, BOOL fHDR)
{
	BYTE bBuffer[65536];
	DWORD dwStart = GetTickCount();
	BOOL fComplete = FALSE;

	if (StartPlayer(s, fNoIntra, fHDR))
	{
		while (!fComplete && !IsAbandoned(s) && GetTickCount() - dwStart < STILL_PLAYER_SECONDS * 1000)
		{
			BOOL fIdle = !EmptyPipe(s);
			DWORD dwBytes = 0;

			if (s->hInput != NULL)
			{
				if (!WriteFile(s->hInput, s->pData + s->nSent, min(s->nSend - s->nSent, 65536), &dwBytes, NULL))
					dwBytes = (GetLastError() == ERROR_NO_DATA || GetLastError() == ERROR_BROKEN_PIPE) ? s->nSend - s->nSent : 0;	// it has seen enough
				s->nSent += dwBytes;
				if (dwBytes > 0)
					fIdle = FALSE;
				if (s->nSent >= s->nSend)
				{
					CloseHandle(s->hInput);		// the end of the video for the player
					s->hInput = NULL;
				}
			}
			if (!PeekNamedPipe(s->hOutput, NULL, 0, NULL, &dwBytes, NULL))
				break;							// it has ended without a complete picture
			if (dwBytes > 0)
			{
				if (!ReadFile(s->hOutput, bBuffer, min(dwBytes, sizeof(bBuffer)), &dwBytes, NULL) || !AddOutput(s, bBuffer, dwBytes))
					break;
				fComplete = (s->pImage != NULL && s->nImage == s->nImageSize);
				fIdle = FALSE;
			}
			if (fIdle)
				Sleep(5);
		}
	}
	StopPlayer(s);
	if (!fComplete && s->pImage != NULL)
	{
		LocalFree(s->pImage);
		s->pImage = NULL;
	}
	return fComplete;
}

BYTE * Still_Decode(int nES, int nPID, HANDLE hPipe, int nFormat, BOOL fHDR, BOOL fLengths, int * pnWidth, int * pnHeight)
{
	STILLDECODE s = {0};
	DWORD dwStart = GetTickCount();
	int nWanted = STILL_PICTURES;
	BOOL fDone = FALSE;
	BOOL fFailed = FALSE;

	if (hPlayers == NULL)
	{
		HANDLE hNew = CreateSemaphore(NULL, MAX_STILL_PLAYERS, MAX_STILL_PLAYERS, NULL);

		if (InterlockedCompareExchangePointer(&hPlayers, hNew, NULL) != NULL)
			CloseHandle(hNew);
	}
	s.nES = nES;
	s.nPID = nPID;
	s.nFormat = nFormat;
	s.hPipe = hPipe;
	s.fLengths = fLengths;
	s.nHeaderAt = -1;
	while (!fDone && !fFailed && !IsAbandoned(&s) && GetTickCount() - dwStart < STILL_SECONDS * 1000)
	{
		BOOL fIdle = !EmptyPipe(&s);

		if (!s.fStarted && !s.fAnyPicture && GetTickCount() - dwStart > STILL_WAIT_FOR_I)
		{
			s.fAnyPicture = TRUE;
			nWanted = STILL_PICTURES_NO_I;
		}
		// One more has to start for the last one to be complete
		if (s.fStarted && (s.nPictures > nWanted || s.fFull) && WaitForSingleObject(hPlayers, 0) == WAIT_OBJECT_0)
		{
			BOOL fNoIntra = (nWanted == STILL_PICTURES_NO_I);

			fDone = RunPlayer(&s, fNoIntra, fHDR);
			if (!fDone && fHDR)					// a player without these filters
				fDone = RunPlayer(&s, fNoIntra, FALSE);
			ReleaseSemaphore(hPlayers, 1, NULL);
			fFailed = !fDone && (fNoIntra || s.fFull);
			nWanted = STILL_PICTURES_NO_I;
		}
		else if (fIdle)
			Sleep(5);
	}
	fBusy[nES] = FALSE;
	if (s.pData != NULL)
		LocalFree(s.pData);
	if (fDone)
	{
		*pnWidth = s.nWidth;
		*pnHeight = s.nHeight;
	}
#ifdef LIVEVIDEO_TRACE
	{
		char szTemp[128];
		wsprintf(szTemp, "TSReader: still PID %d: %s %dx%d, %d wanted, %d pictures, %d ms\n", nPID, fDone ? "done" : "failed", s.nWidth, s.nHeight, nWanted, s.nPictures, GetTickCount() - dwStart);
		OutputDebugString(szTemp);
		{
			FILE * f = fopen("still.log", "at");
			if (f != NULL)
			{
				fprintf(f, "%u %s", GetCurrentProcessId(), szTemp);
				fclose(f);
			}
		}
	}
#endif LIVEVIDEO_TRACE
	return s.pImage;
}

STILLDECODE * Still_Open(int nFormat)
{
	STILLDECODE * s = LocalAlloc(LPTR, sizeof(STILLDECODE));

	if (s != NULL)
	{
		s->nES = s->nHeaderAt = -1;
		s->nFormat = nFormat;
	}
	return s;
}

void Still_AddVideo(STILLDECODE * s, const BYTE * pData, int nLength)
{
	AddVideo(s, pData, nLength);
}

void Still_TakeAny(STILLDECODE * s)
{
	if (!s->fStarted)
		s->fAnyPicture = s->fNoIntra = TRUE;
}

BOOL Still_HasEnough(STILLDECODE * s)
{
	return s->fFull || (s->fStarted && s->nPictures > (s->fNoIntra ? STILL_PICTURES_NO_I : STILL_PICTURES));
}

BYTE * Still_DecodeSmall(STILLDECODE * s, int nMaxWidth, int nMaxHeight, volatile BOOL * pfAbandon, int * pnWidth, int * pnHeight)
{
	BYTE * pImage;

	s->nMaxWidth = nMaxWidth;
	s->nMaxHeight = nMaxHeight;
	s->pfAbandon = pfAbandon;
	// The second attempt shows a picture with errors too
	if (!s->fStarted || !(RunPlayer(s, s->fNoIntra, FALSE) || (!s->fNoIntra && RunPlayer(s, TRUE, FALSE))))
		return NULL;
	*pnWidth = s->nWidth;
	*pnHeight = s->nHeight;
	pImage = s->pImage;
	s->pImage = NULL;
	return pImage;
}

void Still_Free(STILLDECODE * s)
{
	if (s == NULL)
		return;
	LocalFree(s->pImage);
	LocalFree(s->pData);
	LocalFree(s);
}

void Still_ResetFPU()
{
	_mm_empty();
	_fpreset();
}

void Still_Show(int nES, int nPMTIndex, int nESIndex, BYTE * pImage, int nWidth, int nHeight)
{
	int nDestHeight, nDestWidth;
	int nSourceHeight = nHeight;

	GetNewThumbnailSize(&nSourceHeight, nWidth, &nDestHeight, &nDestWidth, -1);
	GenerateSizedThumbnail(pImage, nDestWidth, nDestHeight, nWidth, nSourceHeight, nPMTIndex, nESIndex);
	if (v->fSaveThumbnails)
		DecoderThread_SaveThumbnail(NULL, nES, nWidth, nHeight, pImage);
#ifdef PRO
	if (v->fArchiveRunning)
		SaveArchiveThumbnail(NULL, nES);
	if (v->hWndVideoMosaic != NULL)
		InvalidateRect(v->hWndVideoMosaic, NULL, FALSE);
#endif PRO
}

void Still_Finish(int nES, int nPID, HANDLE hReadPipe, HANDLE hWritePipe)
{
	EnterCriticalSection(&v->esparserinfo[nES].csThreadSignal);
	if (v->hMPEGDecoderReadPipe[nES] == hReadPipe)
	{
		if (v->nESParsePID[nES] == nPID)
			v->fESParseDecoderCompletedLibMPEG[nES] = TRUE;
		v->fMPEG2DecoderThreadRunning[nES] = FALSE;
	}
	LeaveCriticalSection(&v->esparserinfo[nES].csThreadSignal);

	// The parser may just be about to write its last packet
	Sleep(50);
	CloseHandle(hReadPipe);
	CloseHandle(hWritePipe);
}

#endif LITE
