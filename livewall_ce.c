// livewall_ce.c - a window with live video of all programs (TSReader CE)
//
// The idea is from the live mosaic by vempireblitz-dev, https://github.com/vempireblitz-dev/TSReader (GPL-3.0): a window of its own whose
// tiles fill it at any size, and a box at each program for its sound, so that several can be heard at once. That one plays with VLC,
// this one with mpv like the live video in the thumbnail area (live_video_ce.c), which doesn't need to be on.
//
// Each program has a player, a process of its own. It gets the first video and the first sound of the program and always decodes both.
// The box only switches "mute" off, through the pipe on which mpv takes commands, so the sound is there at once.
#ifdef PRO
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#include <windows.h>
#include <commctrl.h>
#include <uxtheme.h>
#include <stdio.h>
#include <stdlib.h>
#include "TSReader.h"
#include "resource.h"
#include "util.h"
#include "charset_257.h"
#include "live_audio_ce.h"
#include "live_video_ce.h"
#include "livewall_ce.h"
#include "player_ce.h"

extern PVARIABLES v;
extern char gszAppName[];

void GetThumbnailLabel(int nPMTIndex, char * szLabel);

#define MAX_TILES 32
#define BUFFER_PACKETS 16384			// 3 MB, more than a second of a fast video
#define WRITE_PACKETS 348
#define TABLE_INTERVAL 250				// packets between two PATs and PMTs
#define CHECK_INTERVAL 250				// ms
#define NO_DATA_TIME 4000				// ms without clear video until the player ends
#define CLEAR_PACKETS 100				// one after the other make it clear
#define NEW_MUX_TIME 1000				// ms, before that the PMTs aren't complete
#define MAX_STARTS 2					// players in one check
#define MAX_ERRORS 3
#define MAX_COMMAND_TRIES 40			// checks until the pipe for the commands has to be there
#define LABEL_HEIGHT 20
#define GAP 4
#define ID_SOUND 1000
#define ID_TIMER 1
#define WM_CHECK (WM_APP + 1)

enum { STATE_WAIT, STATE_SCRAMBLED, STATE_STARTING, STATE_PLAYS, STATE_ERROR };

typedef struct tagTILE
{
	BOOL fUsed;
	int nPMTIndex;
	LIVESTREAM video, sound;			// sound.nPID is 0 if there's none
	BOOL f302M;
	int nPMTPID;						// not used by another stream of the player
	char szLabel[1024];					// mixed text

	// Packets between the parser thread and the thread that writes the pipe
	BOOL fArmed;
	BYTE * pBuffer;
	int nFirstPacket, nPackets;
	BOOL fStarted;						// a clear packet that begins a picture has come
	BOOL fSkipping;						// the buffer was full
	int nClearPackets, nVideoPackets;
	DWORD dwLastClear;

	HWND hWndVideo, hWndSound;
	HANDLE hProcess, hPipe, hWriterThread;
	volatile BOOL fStopWriter;
	int nNumber;						// of the player, for the name of the pipe for commands
	BOOL fHeard;						// what the player has been told
	int nTries;
	int nErrors, nTicks, nState;
	WCHAR szName[1100];					// on the box
} TILE;

static TILE tile[MAX_TILES];
static HWND hWndWall;
static HBRUSH hbrBlack;
static HFONT hFont;
static RECT rcLast;						// where it was before it was closed
static int nPlayers;
static int nTooMany;					// programs without a tile
static BOOL fInitialised;
static CRITICAL_SECTION csBuffer;		// buffers and bTap
static CRITICAL_SECTION csPrograms;		// the PMTs stay as they are
static volatile BYTE bTap[8192];
static volatile LONG nMux;
static LONG nShownMux;
static DWORD dwNewMux;

/////////////////////////////////////////////////////////////////////////////
// Parser thread

static void TilePacket(TILE * p, int nPID, const BYTE * pPacket)
{
	BOOL fVideo = nPID == p->video.nPID;
	BOOL fPictureStart = fVideo && (pPacket[1] & 0x40);

	if (!fVideo && nPID != p->sound.nPID)
		return;
	if (fVideo)
		p->nVideoPackets++;
	if (pPacket[3] & 0xc0)				// still scrambled
	{
		if (fVideo)
		{
			p->nClearPackets = 0;
			if (p->hProcess == NULL)
			{
				p->nFirstPacket = p->nPackets = 0;
				p->fStarted = FALSE;
			}
		}
		return;
	}
	if (p->pBuffer == NULL)
		return;
	if (fVideo && ++p->nClearPackets >= CLEAR_PACKETS)
		p->dwLastClear = GetTickCount();
	if (fPictureStart)
		p->fStarted = TRUE;
	if (p->fSkipping && p->nPackets < BUFFER_PACKETS / 4 && fPictureStart)
		p->fSkipping = FALSE;
	if (p->nPackets == BUFFER_PACKETS)
	{
		if (p->hProcess == NULL)		// not started yet: the newest packets are the useful ones
		{
			p->nFirstPacket = p->nPackets = 0;
			p->fStarted = fPictureStart;
		}
		else
			p->fSkipping = TRUE;
	}
	if (p->fStarted && !p->fSkipping)
	{
		memcpy(p->pBuffer + ((p->nFirstPacket + p->nPackets) % BUFFER_PACKETS) * 188, pPacket, 188);
		p->nPackets++;
	}
}

void LiveWall_Packet(int nPID, const BYTE * pPacket)
{
	int i;

	if (nPID < 0 || nPID >= sizeof(bTap) || bTap[nPID] == 0)
		return;
	EnterCriticalSection(&csBuffer);
	for (i = 0; i < MAX_TILES; i++)
	{
		if (tile[i].fArmed)
			TilePacket(&tile[i], nPID, pPacket);
	}
	LeaveCriticalSection(&csBuffer);
}

static void SetTaps()					// in csBuffer
{
	static BYTE bNew[sizeof(bTap)];
	int i;

	memset(bNew, 0, sizeof(bNew));
	for (i = 0; i < MAX_TILES; i++)
	{
		if (!tile[i].fArmed)
			continue;
		bNew[tile[i].video.nPID] = 1;
		if (tile[i].sound.nPID)
			bNew[tile[i].sound.nPID] = 1;
	}
	for (i = 0; i < sizeof(bNew); i++)
	{
		if (bTap[i] != bNew[i])
			bTap[i] = bNew[i];
	}
}

void LiveWall_NewMux()
{
	if (!fInitialised)
		return;
	EnterCriticalSection(&csPrograms);	// not in the middle of a look at the PMTs
	dwNewMux = GetTickCount();
	nMux++;
	LeaveCriticalSection(&csPrograms);
	if (hWndWall != NULL)
		PostMessage(hWndWall, WM_CHECK, 0, 0);
}

/////////////////////////////////////////////////////////////////////////////
// The player

static DWORD WINAPI WriterThread(LPVOID lpv)
{
	TILE * p = lpv;
	BYTE * pWrite = LocalAlloc(LMEM_FIXED, (WRITE_PACKETS + 16) * 188);
	int nPATContinuity = 0, nPMTContinuity = 0, nSinceTables = TABLE_INTERVAL;
	DWORD dwWritten;

	while (pWrite != NULL && !p->fStopWriter)
	{
		int nWrite = 0, nTake;

		if (nSinceTables >= TABLE_INTERVAL)
		{
			nWrite = LiveVideo_MakeTables(pWrite, p->nPMTPID, &p->video, p->sound.nPID ? &p->sound : NULL, &nPATContinuity, &nPMTContinuity);
			nSinceTables = 0;
		}
		EnterCriticalSection(&csBuffer);
		nTake = min(min(p->nPackets, WRITE_PACKETS), BUFFER_PACKETS - p->nFirstPacket);
		if (nTake)
		{
			memcpy(pWrite + nWrite * 188, p->pBuffer + p->nFirstPacket * 188, nTake * 188);
			p->nFirstPacket = (p->nFirstPacket + nTake) % BUFFER_PACKETS;
			p->nPackets -= nTake;
		}
		LeaveCriticalSection(&csBuffer);
		nWrite += nTake;
		nSinceTables += nTake;
		if (nWrite && !WriteFile(p->hPipe, pWrite, nWrite * 188, &dwWritten, NULL))
			break;						// the player has ended
		if (nTake < WRITE_PACKETS)
			Sleep(10);
	}
	LocalFree(pWrite);
	return 0;
}

static void CommandPipeName(TILE * p, WCHAR * szName)
{
	wsprintfW(szName, L"\\\\.\\pipe\\TSReaderWall%u_%d", GetCurrentProcessId(), p->nNumber);
}

static BOOL StartPlayer(TILE * p)
{
	static SECURITY_ATTRIBUTES sa = {sizeof(sa), NULL, TRUE};
	WCHAR szCommand[4096], szPipe[64];
	char szPath[MAX_PATH];
	HANDLE hRead = NULL;
	DWORD dwThreadID;

	if (!Player_Find(szPath, sizeof(szPath)))
		return FALSE;
	if (!CreatePipe(&hRead, &p->hPipe, &sa, 256 * 1024))
	{
		p->hPipe = NULL;
		return FALSE;
	}
	SetHandleInformation(p->hPipe, HANDLE_FLAG_INHERIT, 0);
	p->nNumber = ++nPlayers;
	CommandPipeName(p, szPipe);

	// The reasons for these options are in live_video_ce.c
	_snwprintf(szCommand, 4095,
		L"\"%S\" --no-config --no-terminal --wid=%u --profile=fast --vo=gpu,gpu-next --hwdec=auto-safe --vd-lavc-threads=4 --d3d11-sync-interval=0 --deinterlace=auto"
		L" --demuxer=lavf --demuxer-lavf-format=mpegts --demuxer-lavf-probe-info=nostreams --demuxer-lavf-analyzeduration=0.1 --demuxer-lavf-probesize=65536"
		L" --idle=no --keep-open=no --osc=no --load-scripts=no --ytdl=no --sid=no --input-default-bindings=no --input-cursor=no --input-media-keys=no"
		L" --media-controls=no --stop-screensaver=no --cursor-autohide=no --osd-level=0 --input-ipc-server=%s %s%s -- -",
		szPath, (unsigned)(UINT_PTR)p->hWndVideo, szPipe, p->sound.nPID ? L"--mute=yes --audio-client-name=TSReader" : L"--aid=no",
		p->f302M ? L" --ad-lavc-o=non_pcm_mode=decode_drop" : L"");
	szCommand[4095] = '\0';
	p->hProcess = Player_Start(szCommand, hRead, NULL, BELOW_NORMAL_PRIORITY_CLASS);
	CloseHandle(hRead);
	if (p->hProcess == NULL)
	{
		CloseHandle(p->hPipe);
		p->hPipe = NULL;
		return FALSE;
	}
	p->nTicks = p->nTries = 0;
	p->fHeard = FALSE;
	p->fStopWriter = FALSE;
	p->hWriterThread = CreateThread(NULL, 0, WriterThread, p, 0, &dwThreadID);
	return TRUE;
}

static void Kill(TILE * p)				// without waiting
{
	p->fStopWriter = TRUE;
	if (p->hProcess != NULL)
		TerminateProcess(p->hProcess, 0);
}

static void Disarm(TILE * p)
{
	if (p->fArmed)
	{
		EnterCriticalSection(&csBuffer);
		p->fArmed = FALSE;
		SetTaps();
		LeaveCriticalSection(&csBuffer);
	}
	Kill(p);
	if (p->hProcess != NULL)
		WaitForSingleObject(p->hProcess, 1000);
	if (p->hWriterThread != NULL)
	{
		WaitForSingleObject(p->hWriterThread, INFINITE);
		CloseHandle(p->hWriterThread);
	}
	if (p->hPipe != NULL)
		CloseHandle(p->hPipe);
	if (p->hProcess != NULL)
		CloseHandle(p->hProcess);
	p->hWriterThread = p->hPipe = p->hProcess = NULL;
	if (p->pBuffer != NULL)
		VirtualFree(p->pBuffer, 0, MEM_RELEASE);
	p->pBuffer = NULL;
	p->nPackets = 0;
}

static void Arm(TILE * p)
{
	for (p->nPMTPID = 0x1f00; p->nPMTPID == p->video.nPID || p->nPMTPID == p->sound.nPID; p->nPMTPID++)
		;
	EnterCriticalSection(&csBuffer);
	p->pBuffer = VirtualAlloc(NULL, BUFFER_PACKETS * 188, MEM_COMMIT, PAGE_READWRITE);
	p->nFirstPacket = p->nPackets = 0;
	p->fStarted = p->fSkipping = FALSE;
	p->nClearPackets = p->nVideoPackets = 0;
	p->dwLastClear = GetTickCount();
	p->fArmed = TRUE;
	SetTaps();
	LeaveCriticalSection(&csBuffer);
}

// The box and the player have to agree. The pipe for the commands doesn't exist at once
static void SetSound(TILE * p)
{
	BOOL fHeard = IsDlgButtonChecked(hWndWall, ID_SOUND + (int)(p - tile)) == BST_CHECKED;
	WCHAR szPipe[64];
	char szCommand[128];
	DWORD dwWritten;
	HANDLE hPipe;

	if (p->hProcess == NULL || p->sound.nPID == 0 || fHeard == p->fHeard || p->nTries >= MAX_COMMAND_TRIES)
		return;
	p->nTries++;
	CommandPipeName(p, szPipe);
	hPipe = CreateFileW(szPipe, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
	if (hPipe == INVALID_HANDLE_VALUE)
		return;
	sprintf(szCommand, "{\"command\":[\"set_property\",\"mute\",%s]}\n", fHeard ? "false" : "true");
	if (WriteFile(hPipe, szCommand, lstrlen(szCommand), &dwWritten, NULL))
	{
		p->fHeard = fHeard;
		p->nTries = 0;
	}
	CloseHandle(hPipe);
}

/////////////////////////////////////////////////////////////////////////////
// Window

static void SetState(TILE * p, int nState)
{
	if (p->nState == nState)
		return;
	p->nState = nState;
	InvalidateRect(p->hWndVideo, NULL, TRUE);
}

static LRESULT CALLBACK VideoWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	static char * szState[] = {"Waiting for the video", "Scrambled", "Starting", "", "The player doesn't start"};

	if (uMsg == WM_PAINT)
	{
		PAINTSTRUCT ps;
		HDC hDC = BeginPaint(hWnd, &ps);
		RECT rc;
		int i;

		GetClientRect(hWnd, &rc);
		FillRect(hDC, &rc, hbrBlack);
		for (i = 0; i < MAX_TILES && tile[i].hWndVideo != hWnd; i++)
			;
		if (i < MAX_TILES)
		{
			SelectObject(hDC, hFont);
			SetBkMode(hDC, TRANSPARENT);
			SetTextColor(hDC, RGB(150, 150, 150));
			DrawText(hDC, szState[tile[i].nState], -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
		}
		EndPaint(hWnd, &ps);
		return 0;
	}
	if (uMsg == WM_ERASEBKGND)
		return 1;
	return DefWindowProc(hWnd, uMsg, wParam, lParam);
}

// As large as possible: the number of columns whose tiles have the largest picture
static void Layout()
{
	int nTiles = 0, nColumns = 1, nRows, nBest = 0, i, n = 0;
	int cxTile, cyTile, xFirst, yFirst;
	RECT rc;
	HDWP hdwp;

	GetClientRect(hWndWall, &rc);
	for (i = 0; i < MAX_TILES; i++)
		nTiles += tile[i].fUsed;
	if (nTiles == 0 || rc.right <= 0 || rc.bottom <= 0)
		return;
	for (i = 1; i <= nTiles; i++)
	{
		int cx = (rc.right - GAP) / i - GAP;
		int cy = (rc.bottom - GAP) / ((nTiles + i - 1) / i) - GAP - LABEL_HEIGHT;
		int nWidth = min(cx, cy * 16 / 9);

		if (nWidth > nBest)
		{
			nBest = nWidth;
			nColumns = i;
		}
	}
	nRows = (nTiles + nColumns - 1) / nColumns;
	cxTile = max(16, nBest);
	cyTile = max(9, cxTile * 9 / 16);
	xFirst = max(GAP, (rc.right - nColumns * (cxTile + GAP) + GAP) / 2);
	yFirst = max(GAP, (rc.bottom - nRows * (cyTile + LABEL_HEIGHT + GAP) + GAP) / 2);
	hdwp = BeginDeferWindowPos(nTiles * 2);
	for (i = 0; i < MAX_TILES; i++)
	{
		int x, y;

		if (!tile[i].fUsed)
			continue;
		x = xFirst + n % nColumns * (cxTile + GAP);
		y = yFirst + n / nColumns * (cyTile + LABEL_HEIGHT + GAP);
		n++;
		if (hdwp != NULL)
			hdwp = DeferWindowPos(hdwp, tile[i].hWndVideo, NULL, x, y, cxTile, cyTile, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
		if (hdwp != NULL)
			hdwp = DeferWindowPos(hdwp, tile[i].hWndSound, NULL, x, y + cyTile, cxTile, LABEL_HEIGHT, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
	}
	if (hdwp != NULL)
		EndDeferWindowPos(hdwp);
	InvalidateRect(hWndWall, NULL, TRUE);
}

// What each program has. FALSE if nobody may look at the PMTs now
static BOOL GetPrograms(TILE * pWanted, int * pnWanted, int * pnMore)
{
	int nPMTIndex, i;

	*pnWanted = *pnMore = 0;
	EnterCriticalSection(&csPrograms);
	if (GetTickCount() - dwNewMux < NEW_MUX_TIME || v->fIPDVBMode)
	{
		LeaveCriticalSection(&csPrograms);
		return TRUE;
	}
	if (!TryEnterCriticalSection(&v->csThumbnails))	// waiting for it could be for ever: LiveWall_NewMux() waits for the other one
	{
		LeaveCriticalSection(&csPrograms);
		return FALSE;
	}
	for (nPMTIndex = 0; nPMTIndex < MAX_PAT_ENTRIES && v->pat.pmt[nPMTIndex].nPMTPID != 0; nPMTIndex++)
	{
		int nVideo = -1, nSound = -1;
		TILE * p;

		for (i = 0; i < MAX_ESLIST_ENTRIES && v->pat.pmt[nPMTIndex].es[i].nESPID != 0; i++)
		{
			if (nVideo == -1 && LiveVideo_IsVideoType(v->pat.pmt[nPMTIndex].es[i].nStreamType))
				nVideo = i;
			if (nSound == -1 && LiveVideo_IsAudio(nPMTIndex, i))
				nSound = i;
		}
		if (nVideo == -1)
			continue;
		if (*pnWanted == MAX_TILES)
		{
			(*pnMore)++;
			continue;
		}
		p = &pWanted[(*pnWanted)++];
		p->nPMTIndex = nPMTIndex;
		LiveVideo_CopyStream(&p->video, nPMTIndex, nVideo);
		memset(&p->sound, 0, sizeof(p->sound));
		p->f302M = FALSE;
		if (nSound != -1)
		{
			LiveVideo_CopyStream(&p->sound, nPMTIndex, nSound);
			if (LiveVideo_Is302M(nPMTIndex, nSound))
			{
				LIVESOUND sound = {0};

				LiveVideo_SetSound302M(&sound, LIVEAUDIO_UNKNOWN, -1, 0);
				p->f302M = sound.f302M;
				if (!p->f302M)			// an old player would play Dolby E as noise
					memset(&p->sound, 0, sizeof(p->sound));
			}
		}
		p->szLabel[0] = '\0';
		GetThumbnailLabel(nPMTIndex, p->szLabel);
	}
	LeaveCriticalSection(&v->csThumbnails);
	LeaveCriticalSection(&csPrograms);
	return TRUE;
}

static void SetName(TILE * p)
{
	WCHAR * szName = Mixed_ToWide(p->szLabel, -1);
	WCHAR szNew[1100];

	_snwprintf(szNew, 1099, L"%s%s", szName != NULL ? szName : L"", p->sound.nPID ? L"" : L" (no sound)");
	szNew[1099] = '\0';
	LocalFree(szName);
	if (lstrcmpW(szNew, p->szName) != 0)
	{
		lstrcpyW(p->szName, szNew);
		SetWindowTextW(p->hWndSound, szNew);
	}
	EnableWindow(p->hWndSound, p->sound.nPID != 0);
}

static void SetTitle()
{
	char szTitle[128], szOld[128];
	int nTiles = 0, nPlaying = 0, i;

	for (i = 0; i < MAX_TILES; i++)
	{
		nTiles += tile[i].fUsed;
		nPlaying += tile[i].fUsed && tile[i].nState == STATE_PLAYS;
	}
	sprintf(szTitle, "Live Video Mosaic - %d of %d programs", nPlaying, nTiles + nTooMany);
	if (nTooMany)
		sprintf(szTitle + strlen(szTitle), " (%d at most)", MAX_TILES);
	if (nPlaying)
		strcat(szTitle, " - check the ones you want to hear");
	GetWindowText(hWndWall, szOld, sizeof(szOld));
	if (strcmp(szOld, szTitle) != 0)
		SetWindowText(hWndWall, szTitle);
}

static void Remove(TILE * p)
{
	Disarm(p);
	ShowWindow(p->hWndVideo, SW_HIDE);
	ShowWindow(p->hWndSound, SW_HIDE);
	p->fUsed = FALSE;
}

static void Check()
{
	static TILE wanted[MAX_TILES];
	BOOL fNew = nMux != nShownMux, fSame = TRUE;
	int nWanted, nStarts = 0, i;

	if (!GetPrograms(wanted, &nWanted, &nTooMany))
		return;
	nShownMux = nMux;
	// The tiles are in the order of the programs. A program that comes or goes moves those behind it, but that's only while tables arrive
	for (i = 0; i < MAX_TILES; i++)
	{
		TILE * p = &tile[i];

		if (p->fUsed && (fNew || i >= nWanted || memcmp(&p->video, &wanted[i].video, sizeof(p->video)) || memcmp(&p->sound, &wanted[i].sound, sizeof(p->sound))))
		{
			Kill(p);					// all of them first, then the waiting
			p->nState = -1;
		}
	}
	for (i = 0; i < MAX_TILES; i++)
	{
		if (tile[i].fUsed && tile[i].nState == -1)
		{
			Remove(&tile[i]);
			fSame = FALSE;
		}
	}
	for (i = 0; i < nWanted; i++)
	{
		TILE * p = &tile[i];

		if (!p->fUsed)
		{
			if (p->hWndVideo == NULL)
				p->hWndVideo = CreateWindowEx(WS_EX_NOPARENTNOTIFY, "TSReaderLiveWallVideo", "", WS_CHILD | WS_DISABLED | WS_CLIPSIBLINGS | WS_CLIPCHILDREN, 0, 0, 16, 16, hWndWall, NULL, v->hInstance, NULL);
			if (p->hWndSound == NULL)
			{
				p->hWndSound = CreateWindowW(L"BUTTON", L"", WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX | BS_NOTIFY, 0, 0, 16, 16, hWndWall, (HMENU)(UINT_PTR)(ID_SOUND + i), v->hInstance, NULL);
				SendMessage(p->hWndSound, WM_SETFONT, (WPARAM)hFont, 0);
				SetWindowTheme(p->hWndSound, L"", L"");		// with a theme the text can't be white
			}
			if (p->hWndVideo == NULL || p->hWndSound == NULL)
				continue;
			CheckDlgButton(hWndWall, ID_SOUND + i, BST_UNCHECKED);
			p->video = wanted[i].video;
			p->sound = wanted[i].sound;
			p->f302M = wanted[i].f302M;
			p->nPMTIndex = wanted[i].nPMTIndex;
			p->nErrors = 0;
			p->nState = STATE_WAIT;
			p->fUsed = TRUE;
			fSame = FALSE;
		}
		lstrcpyn(p->szLabel, wanted[i].szLabel, sizeof(p->szLabel));
		SetName(p);
		if (p->nErrors >= MAX_ERRORS)
		{
			SetState(p, STATE_ERROR);
			continue;
		}
		if (!p->fArmed)
			Arm(p);
		if (p->hProcess == NULL)
		{
			SetState(p, p->nVideoPackets > CLEAR_PACKETS && p->nClearPackets == 0 ? STATE_SCRAMBLED : STATE_WAIT);
			if (!p->fStarted || p->nClearPackets < CLEAR_PACKETS || nStarts == MAX_STARTS)
				continue;
			nStarts++;
			SetState(p, STATE_STARTING);
			if (!StartPlayer(p))
			{
				p->nErrors = MAX_ERRORS;
				Disarm(p);
			}
		}
		else if (WaitForSingleObject(p->hProcess, 0) == WAIT_OBJECT_0)
		{
			OutputDebugString("TSReader: a player of the live mosaic has ended by itself\n");
			p->nErrors++;
			Disarm(p);
		}
		else if (GetTickCount() - p->dwLastClear > NO_DATA_TIME)
			Disarm(p);					// scrambled or no signal: it begins again with the next clear packet
		else
		{
			if (GetWindow(p->hWndVideo, GW_CHILD) != NULL)
			{
				if (p->nTicks < 40)
					p->nTicks++;
				if (p->nTicks == 2)
					SetState(p, STATE_PLAYS);
				if (p->nTicks == 40)
					p->nErrors = 0;		// it has worked for ten seconds
			}
			SetSound(p);
		}
	}
	if (!fSame)
		Layout();
	SetTitle();
	if (nWanted == 0 && !fSame)
		InvalidateRect(hWndWall, NULL, TRUE);
}

static LRESULT CALLBACK WallWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	switch (uMsg)
	{
	case WM_TIMER:
	case WM_CHECK:
		if (hWnd == hWndWall)
			Check();
		return 0;
	case WM_SIZE:
		if (hWnd == hWndWall && wParam != SIZE_MINIMIZED)
			Layout();
		return 0;
	case WM_GETMINMAXINFO:
		((MINMAXINFO *)lParam)->ptMinTrackSize.x = 320;
		((MINMAXINFO *)lParam)->ptMinTrackSize.y = 240;
		return 0;
	case WM_COMMAND:
		if (LOWORD(wParam) == IDCANCEL)	// Esc
			DestroyWindow(hWnd);
		else if (LOWORD(wParam) >= ID_SOUND && LOWORD(wParam) < ID_SOUND + MAX_TILES && HIWORD(wParam) == BN_CLICKED)
		{
			tile[LOWORD(wParam) - ID_SOUND].nTries = 0;
			SetSound(&tile[LOWORD(wParam) - ID_SOUND]);
		}
		return 0;
	case WM_CTLCOLORSTATIC:				// the boxes
	case WM_CTLCOLORBTN:
		SetTextColor((HDC)wParam, RGB(230, 230, 230));
		SetBkColor((HDC)wParam, RGB(0, 0, 0));
		return (LRESULT)hbrBlack;
	case WM_PAINT:
		{
			PAINTSTRUCT ps;
			HDC hDC = BeginPaint(hWnd, &ps);

			if (!tile[0].fUsed)
			{
				RECT rc;

				GetClientRect(hWnd, &rc);
				SelectObject(hDC, hFont);
				SetBkMode(hDC, TRANSPARENT);
				SetTextColor(hDC, RGB(150, 150, 150));
				DrawText(hDC, "Waiting for programs with video", -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
			}
			EndPaint(hWnd, &ps);
			return 0;
		}
	case WM_DESTROY:
		{
			WINDOWPLACEMENT wp = {sizeof(wp)};
			int i;

			KillTimer(hWnd, ID_TIMER);
			if (GetWindowPlacement(hWnd, &wp))
				rcLast = wp.rcNormalPosition;
			for (i = 0; i < MAX_TILES; i++)
				Kill(&tile[i]);
			for (i = 0; i < MAX_TILES; i++)
				Disarm(&tile[i]);
			memset(tile, 0, sizeof(tile));	// the windows go with this one
			hWndWall = NULL;
			return 0;
		}
	}
	return DefWindowProc(hWnd, uMsg, wParam, lParam);
}

void LiveWall_Show(HWND hWnd)
{
	WINDOWPLACEMENT wp = {sizeof(wp)};
	char szPath[MAX_PATH];

	if (hWndWall != NULL)
	{
		if (IsIconic(hWndWall))
			ShowWindow(hWndWall, SW_RESTORE);
		SetForegroundWindow(hWndWall);
		return;
	}
	if (!Player_Find(szPath, sizeof(szPath)))
	{
		MessageBox(hWnd, "Live video needs the free player mpv, which wasn't found.\n\nCreate a folder \"mpv\" in the folder of TSReader and put mpv.exe in it. "
			       "The builds for Windows are on https://mpv.io/installation/", gszAppName, MB_ICONINFORMATION);
		return;
	}
	if (!fInitialised)
	{
		WNDCLASS wc = {0};

		InitializeCriticalSection(&csBuffer);
		InitializeCriticalSection(&csPrograms);
		hbrBlack = (HBRUSH)GetStockObject(BLACK_BRUSH);
		hFont = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
		wc.hInstance = v->hInstance;
		wc.hCursor = LoadCursor(NULL, IDC_ARROW);
		wc.hbrBackground = hbrBlack;
		wc.lpfnWndProc = VideoWndProc;
		wc.lpszClassName = "TSReaderLiveWallVideo";
		RegisterClass(&wc);
		wc.lpfnWndProc = WallWndProc;
		wc.hIcon = LoadIcon(v->hInstance, MAKEINTRESOURCE(IDI_DVBSMALL_LOGO));
		wc.lpszClassName = "TSReaderLiveWall";
		if (!RegisterClass(&wc))
			return;
		fInitialised = TRUE;
	}
	if (IsRectEmpty(&rcLast))			// three quarters of the screen TSReader is on
	{
		MONITORINFO mi = {sizeof(mi)};
		int cx, cy;

		GetMonitorInfo(MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST), &mi);
		cx = (mi.rcWork.right - mi.rcWork.left) / 8;
		cy = (mi.rcWork.bottom - mi.rcWork.top) / 8;
		SetRect(&rcLast, cx, cy, cx * 7, cy * 7);
		if (mi.dwFlags != MONITORINFOF_PRIMARY)		// rcNormalPosition begins at the work area of the first screen
			OffsetRect(&rcLast, mi.rcWork.left, mi.rcWork.top);
	}
	// No owner: it may be behind the window of TSReader, and stays when that is minimized
	hWndWall = CreateWindowEx(WS_EX_CONTROLPARENT, "TSReaderLiveWall", "Live Video Mosaic", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, 0, 0, 640, 480, NULL, NULL, v->hInstance, NULL);
	if (hWndWall == NULL)
		return;
	nShownMux = nMux;
	wp.showCmd = SW_SHOWNORMAL;
	wp.rcNormalPosition = rcLast;
	SetWindowPlacement(hWndWall, &wp);
	SetForegroundWindow(hWndWall);
	SetTimer(hWndWall, ID_TIMER, CHECK_INTERVAL, NULL);
	Check();
}

// The source stops. The window stays and waits for the next programs
void LiveWall_Stop()
{
	int i;

	if (hWndWall == NULL)
		return;
	EnterCriticalSection(&csPrograms);
	dwNewMux = GetTickCount();			// those that are still known don't count any more
	LeaveCriticalSection(&csPrograms);
	for (i = 0; i < MAX_TILES; i++)
		Kill(&tile[i]);
	for (i = 0; i < MAX_TILES; i++)
	{
		if (tile[i].fUsed)
			Remove(&tile[i]);
	}
	nTooMany = 0;
	SetTitle();
	InvalidateRect(hWndWall, NULL, TRUE);
}

void LiveWall_Close()
{
	if (hWndWall != NULL)
		DestroyWindow(hWndWall);
}

BOOL LiveWall_DialogMessage(MSG * pMsg)
{
	return hWndWall != NULL && (pMsg->hwnd == hWndWall || IsChild(hWndWall, pMsg->hwnd)) && IsDialogMessage(hWndWall, pMsg);
}

#endif PRO
