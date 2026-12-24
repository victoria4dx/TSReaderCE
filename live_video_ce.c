// live_video_ce.c - live video of the selected program in place of its thumbnail (TSReader CE)
//
// The player is mpv, a program of its own that draws in a window on top of the thumbnail. It gets a transport stream
// with only the selected video (and the sound, if wanted) through a pipe to its standard input. The parser thread just
// copies the packets to a buffer and another thread writes the pipe: when the player is slow or hangs, packets for it
// are dropped and nothing else has to wait.
#ifdef PRO
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include "TSReader.h"
#include "resource.h"
#include "util.h"
#include "charset_257.h"
#include "live_video_ce.h"

extern PVARIABLES v;
extern char gszAppName[];

void UpdateVideoPix(HWND hDlg);
void GetThumbnailLabel(int nPMTIndex, char * szLabel);

#define BUFFER_PACKETS 65536			// 12 MB: a second of the fastest video, several of the usual ones
#define WRITE_PACKETS 348				// for one write, about 64 KB
#define TABLE_INTERVAL 250				// packets between two PATs and PMTs
#define PLAYER_PMT_PID 0x0020
#define CHECK_INTERVAL 250				// ms
#define NO_DATA_TIME 4000				// ms without clear video until the thumbnail comes back
#define CLEAR_PACKETS 100				// one after the other make it clear: scrambled video has a clear packet now and then
#define MAX_PLAYER_ERRORS 3				// starts that fail before it's left alone until the next selection
#define MAX_ES_DESCRIPTORS 200
#define WM_SCROLLTOTHUMBNAIL (WM_APP + 1)

typedef struct tagLIVESTREAM
{
	int nPID;							// 0: none
	int nStreamType;					// as the player needs it
	int nDescriptorsLength;
	BYTE bDescriptors[MAX_ES_DESCRIPTORS];
} LIVESTREAM;

// What is selected
static int nSelectedPMTIndex = -1;
static int nSelectedPID;
static BOOL fScrollToThumbnail;
static CRITICAL_SECTION csSelection;	// also held while the PMT is read, as LiveVideo_NewMux() comes from another thread

// What is played, or waits for the first clear packet when hPlayer is NULL
static LIVESTREAM video, audio;
static volatile LONG nTapVideoPID = -1;	// for the parser thread, in one place
static volatile LONG nTapAudioPID = -1;
static BOOL fArmed;
static HANDLE hPlayer, hPipe, hWriterThread, hJob;
static volatile BOOL fStopWriter;
static int nPlayerErrors;
static int nPictureTicks;				// checks since the player has a window

// Packets between the parser thread and the thread that writes the pipe
static CRITICAL_SECTION csBuffer;
static BYTE * pBuffer;
static int nFirstPacket, nPackets;
static BOOL fStarted;					// a clear packet that begins a picture has come
static BOOL fSkipping;					// the buffer was full
static int nClearPackets;				// of the video since the last scrambled one
static DWORD dwLastClear;

static HWND hWndVideo;
static RECT rcVideo;
static BOOL fPlaced;					// rcVideo is where the thumbnail is
static char szVideoLabel[1024];			// mixed text

static BOOL fInitialised;

/////////////////////////////////////////////////////////////////////////////
// Parser thread

void LiveVideo_Packet(int nPID, const BYTE * pPacket)
{
	if (nPID != nTapVideoPID && nPID != nTapAudioPID)
		return;
	EnterCriticalSection(&csBuffer);
	if (pPacket[3] & 0xc0)				// still scrambled
	{
		if (nPID == nTapVideoPID)
		{
			nClearPackets = 0;
			if (hPlayer == NULL)
			{
				nFirstPacket = nPackets = 0;
				fStarted = FALSE;
			}
		}
		LeaveCriticalSection(&csBuffer);
		return;
	}
	if (pBuffer != NULL && (nPID == nTapVideoPID || nPID == nTapAudioPID))
	{
		BOOL fPictureStart = nPID == nTapVideoPID && (pPacket[1] & 0x40);

		if (nPID == nTapVideoPID && ++nClearPackets >= CLEAR_PACKETS)
			dwLastClear = GetTickCount();
		if (!fStarted && fPictureStart)
			fStarted = TRUE;
		if (fSkipping && nPackets < BUFFER_PACKETS / 4 && fPictureStart)
			fSkipping = FALSE;
		if (nPackets == BUFFER_PACKETS)
		{
			if (hPlayer == NULL)		// it's being started: the newest packets are the useful ones
			{
				nFirstPacket = nPackets = 0;
				fStarted = fPictureStart;
			}
			else
				fSkipping = TRUE;
		}
		if (fStarted && !fSkipping)
		{
			memcpy(pBuffer + ((nFirstPacket + nPackets) % BUFFER_PACKETS) * 188, pPacket, 188);
			nPackets++;
		}
	}
	LeaveCriticalSection(&csBuffer);
}

/////////////////////////////////////////////////////////////////////////////
// The thread that writes to the player

// A section as packets. Returns their number
static int MakePackets(BYTE * pOutput, int nPID, BYTE * pSection, int nLength, int * pnContinuity)
{
	DWORD dwCRC = 0xffffffff;
	int nOffset = 0;
	int nCount = 0;
	int i, j;

	pSection[1] = 0xb0 | ((nLength + 4 - 3) >> 8);
	pSection[2] = (BYTE)(nLength + 4 - 3);
	for (i = 0; i < nLength; i++)
	{
		dwCRC ^= (DWORD)pSection[i] << 24;
		for (j = 0; j < 8; j++)
			dwCRC = dwCRC & 0x80000000 ? (dwCRC << 1) ^ 0x04c11db7 : dwCRC << 1;
	}
	for (i = 0; i < 4; i++)
		pSection[nLength++] = (BYTE)(dwCRC >> (24 - i * 8));

	while (nOffset < nLength)
	{
		BYTE * pPacket = pOutput + 188 * nCount;
		int nHeader = nOffset == 0 ? 5 : 4;
		int nCopy = min(188 - nHeader, nLength - nOffset);

		memset(pPacket, 0xff, 188);
		pPacket[0] = 0x47;
		pPacket[1] = (nOffset == 0 ? 0x40 : 0) | (BYTE)(nPID >> 8);
		pPacket[2] = (BYTE)nPID;
		pPacket[3] = 0x10 | (*pnContinuity & 0x0f);
		if (nOffset == 0)
			pPacket[4] = 0;				// pointer field
		memcpy(pPacket + nHeader, pSection + nOffset, nCopy);
		nOffset += nCopy;
		(*pnContinuity)++;
		nCount++;
	}
	return nCount;
}

static int AddStream(BYTE * pSection, const LIVESTREAM * pStream)
{
	pSection[0] = (BYTE)pStream->nStreamType;
	pSection[1] = 0xe0 | (BYTE)(pStream->nPID >> 8);
	pSection[2] = (BYTE)pStream->nPID;
	pSection[3] = 0xf0 | (BYTE)(pStream->nDescriptorsLength >> 8);
	pSection[4] = (BYTE)pStream->nDescriptorsLength;
	memcpy(pSection + 5, pStream->bDescriptors, pStream->nDescriptorsLength);
	return 5 + pStream->nDescriptorsLength;
}

// A PAT and a PMT with only what the player gets. It finds the streams at once then
static int MakeTables(BYTE * pOutput, int * pnPATContinuity, int * pnPMTContinuity)
{
	BYTE bPAT[16] = {0x00, 0, 0, 0x00, 0x01, 0xc1, 0, 0, 0x00, 0x01, 0xe0 | (PLAYER_PMT_PID >> 8), PLAYER_PMT_PID};
	BYTE bPMT[1024] = {0x02, 0, 0, 0x00, 0x01, 0xc1, 0, 0, 0, 0, 0xf0, 0};
	int nLength = 12;
	int nCount;

	bPMT[8] = 0xe0 | (BYTE)(video.nPID >> 8);
	bPMT[9] = (BYTE)video.nPID;
	nLength += AddStream(bPMT + nLength, &video);
	if (audio.nPID)
		nLength += AddStream(bPMT + nLength, &audio);
	nCount = MakePackets(pOutput, 0, bPAT, 12, pnPATContinuity);
	return nCount + MakePackets(pOutput + nCount * 188, PLAYER_PMT_PID, bPMT, nLength, pnPMTContinuity);
}

static DWORD WINAPI WriterThread(LPVOID lpv)
{
	BYTE * pWrite = LocalAlloc(LMEM_FIXED, (WRITE_PACKETS + 8) * 188);
	int nPATContinuity = 0, nPMTContinuity = 0;
	int nSinceTables = TABLE_INTERVAL;

	while (pWrite != NULL && !fStopWriter)
	{
		int nCount = 0, nTake;
		DWORD dwWritten;

		if (nSinceTables >= TABLE_INTERVAL)
		{
			nCount = MakeTables(pWrite, &nPATContinuity, &nPMTContinuity);
			nSinceTables = 0;
		}
		EnterCriticalSection(&csBuffer);
		nTake = min(min(nPackets, WRITE_PACKETS), BUFFER_PACKETS - nFirstPacket);
		if (nTake)
		{
			memcpy(pWrite + nCount * 188, pBuffer + nFirstPacket * 188, nTake * 188);
			nFirstPacket = (nFirstPacket + nTake) % BUFFER_PACKETS;
			nPackets -= nTake;
		}
		LeaveCriticalSection(&csBuffer);
		nSinceTables += nTake;
		nCount += nTake;
		if (nCount && !WriteFile(hPipe, pWrite, nCount * 188, &dwWritten, NULL))
			break;						// the player has ended
		if (nTake < WRITE_PACKETS)
			Sleep(10);
	}
	LocalFree(pWrite);
	return 0;
}

/////////////////////////////////////////////////////////////////////////////
// The player

static BOOL FindPlayer(char * szPath, int nSize)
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

// The label for the command line of mpv, where $ and \ have a meaning
static void AppendLabel(WCHAR * szCommand, int nSize)
{
	WCHAR * szLabel = Mixed_ToWide(szVideoLabel, -1);
	WCHAR * pInput = szLabel;
	int nLength = lstrlenW(szCommand);

	if (szLabel == NULL)
		return;
	for ( ; *pInput && nLength < nSize - 3; pInput++)
	{
		if (*pInput == '"')
			szCommand[nLength++] = '\'';
		else if (*pInput == '\\')
			szCommand[nLength++] = '/';
		else if (*pInput >= ' ')
		{
			if (*pInput == '$')
				szCommand[nLength++] = '$';
			szCommand[nLength++] = *pInput;
		}
	}
	szCommand[nLength] = '\0';
	LocalFree(szLabel);
}

static BOOL StartPlayerProcess()
{
	static SECURITY_ATTRIBUTES sa = {sizeof(sa), NULL, TRUE};
	STARTUPINFOEXW si;
	PROCESS_INFORMATION pi;
	WCHAR szCommand[4096];
	WCHAR * pEnvironment;
	char szPath[MAX_PATH];
	HANDLE hRead = NULL, hNull;
	HANDLE hInherit[2];
	SIZE_T nListSize = 0;
	BOOL fOK = FALSE;
	DWORD dwThreadID;

	if (!FindPlayer(szPath, sizeof(szPath)))
		return FALSE;
	if (!CreatePipe(&hRead, &hPipe, &sa, 256 * 1024))
		return FALSE;
	SetHandleInformation(hPipe, HANDLE_FLAG_INHERIT, 0);
	hNull = CreateFile("NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);

	// "fast" matters: without a graphics card (remote desktop) the default takes 9 processor cores instead of a quarter of one.
	// Not waiting for the display: remote desktop has 32 pictures a second and each one of the video would wait for two of them.
	// Deinterlacing only treats pictures that are marked as interlaced, and shows each field (50 or 60 pictures a second).
	// The streams are known from our PMT, looking for more only takes time
	_snwprintf(szCommand, 4095,
		L"\"%S\" --no-config --no-terminal --wid=%u --profile=fast --vo=gpu,gpu-next --hwdec=auto-safe --d3d11-sync-interval=0 --deinterlace=auto"
		L" --demuxer=lavf --demuxer-lavf-format=mpegts --demuxer-lavf-probe-info=nostreams --demuxer-lavf-analyzeduration=0.1 --demuxer-lavf-probesize=65536"
		L" --idle=no --keep-open=no --osc=no --load-scripts=no --ytdl=no --sid=no --input-default-bindings=no --input-cursor=no --input-media-keys=no"
		L" --media-controls=no --stop-screensaver=no --cursor-autohide=no %s"
		L" --osd-level=1 --osd-scale-by-window=no --osd-font-size=13 --osd-margin-x=3 --osd-margin-y=1 --osd-border-size=1 --osd-color=#FFFFFF --osd-msg1=\"",
		szPath, (unsigned)(UINT_PTR)hWndVideo, audio.nPID ? L"--audio-client-name=TSReader" : L"--aid=no");
	szCommand[4095] = '\0';
	AppendLabel(szCommand, 4080);
#ifdef LIVEVIDEO_TRACE					// for tests: the player writes a log and answers questions
	_snwprintf(szCommand + lstrlenW(szCommand), 4095 - lstrlenW(szCommand),
		L"\" --msg-level=all=v --log-file=live%u_%u.log --input-ipc-server=\"\\\\.\\pipe\\TSReaderLive%u", GetCurrentProcessId(), GetTickCount(), GetCurrentProcessId());
#endif LIVEVIDEO_TRACE
	lstrcatW(szCommand, L"\" -- -");

	// Only these handles go to the player, not the ones of recordings and pipes
	hInherit[0] = hRead;
	hInherit[1] = hNull;
	memset(&si, 0, sizeof(si));
	si.StartupInfo.cb = sizeof(si);
	si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
	si.StartupInfo.hStdInput = hRead;
	si.StartupInfo.hStdOutput = si.StartupInfo.hStdError = hNull;
	InitializeProcThreadAttributeList(NULL, 1, 0, &nListSize);
	si.lpAttributeList = LocalAlloc(LPTR, nListSize);
	pEnvironment = MakeEnvironment();
	if (si.lpAttributeList != NULL && InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &nListSize))
	{
		if (UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, hInherit, sizeof(hInherit), NULL, NULL))
		{
			// Below normal: receiving comes first
			fOK = CreateProcessW(NULL, szCommand, NULL, NULL, TRUE,
				                 CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT | BELOW_NORMAL_PRIORITY_CLASS,
				                 pEnvironment, NULL, &si.StartupInfo, &pi);
		}
		DeleteProcThreadAttributeList(si.lpAttributeList);
	}
	LocalFree(si.lpAttributeList);
	LocalFree(pEnvironment);
	CloseHandle(hRead);
	CloseHandle(hNull);
	if (!fOK)
	{
		CloseHandle(hPipe);
		hPipe = NULL;
		return FALSE;
	}

	// The player ends with TSReader, however that ends
	if (hJob == NULL)
	{
		JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {0};

		hJob = CreateJobObject(NULL, NULL);
		limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
		SetInformationJobObject(hJob, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
	}
	AssignProcessToJobObject(hJob, pi.hProcess);
	ResumeThread(pi.hThread);
	CloseHandle(pi.hThread);
	hPlayer = pi.hProcess;
	nPictureTicks = 0;
	fStopWriter = FALSE;
	hWriterThread = CreateThread(NULL, 0, WriterThread, NULL, 0, &dwThreadID);
	return TRUE;
}

static void StopPlayerProcess()
{
	ShowWindow(hWndVideo, SW_HIDE);
	fStopWriter = TRUE;
	if (hPlayer != NULL)
	{
		TerminateProcess(hPlayer, 0);	// nothing to save; a write to the pipe ends with it
		WaitForSingleObject(hPlayer, 1000);
	}
	if (hWriterThread != NULL)
	{
		WaitForSingleObject(hWriterThread, INFINITE);
		CloseHandle(hWriterThread);
		hWriterThread = NULL;
	}
	if (hPipe != NULL)
	{
		CloseHandle(hPipe);
		hPipe = NULL;
	}
	if (hPlayer != NULL)
	{
		CloseHandle(hPlayer);
		hPlayer = NULL;
	}
}

// Lets the parser thread collect the packets of "video" and "audio"
static void Arm()
{
	EnterCriticalSection(&csBuffer);
	if (pBuffer == NULL)
		pBuffer = VirtualAlloc(NULL, BUFFER_PACKETS * 188, MEM_COMMIT, PAGE_READWRITE);
	nFirstPacket = nPackets = 0;
	fStarted = fSkipping = FALSE;
	nClearPackets = 0;
	dwLastClear = GetTickCount();
	InterlockedExchange(&nTapAudioPID, audio.nPID ? audio.nPID : -1);
	InterlockedExchange(&nTapVideoPID, video.nPID);
	LeaveCriticalSection(&csBuffer);
	fArmed = TRUE;
}

static void Disarm()
{
	EnterCriticalSection(&csBuffer);
	InterlockedExchange(&nTapVideoPID, -1);
	InterlockedExchange(&nTapAudioPID, -1);
	LeaveCriticalSection(&csBuffer);
	StopPlayerProcess();
	EnterCriticalSection(&csBuffer);
	if (pBuffer != NULL)
		VirtualFree(pBuffer, 0, MEM_RELEASE);
	pBuffer = NULL;
	nPackets = 0;
	LeaveCriticalSection(&csBuffer);
	fArmed = FALSE;
}

/////////////////////////////////////////////////////////////////////////////
// What to play

static BOOL IsVideoType(int nStreamType)
{
	switch (nStreamType)
	{
	case 0x01:	// MPEG-1
	case 0x02:	// MPEG-2
	case 0x10:	// MPEG-4
	case 0x1b:	// H.264
	case 0x24:	// H.265
	case 0x80:	// DCII
	case 0xea:	// VC-1
		return TRUE;
	}
	return FALSE;
}

static BOOL IsAudio(int nPMTIndex, int nESIndex)
{
	switch (v->pat.pmt[nPMTIndex].es[nESIndex].nStreamType)
	{
	case 0x03:	// MPEG-1
	case 0x04:	// MPEG-2
	case 0x0f:	// AAC
	case 0x11:	// AAC, LATM
	case 0x81:	// AC-3
	case 0x87:	// E-AC-3
		return TRUE;
	case 0x06:
		return IsAC3AudioStream(nPMTIndex, nESIndex) || IsEAC3AudioStream(nPMTIndex, nESIndex) || IsDTSAudioStream(nPMTIndex, nESIndex);
	}
	return FALSE;
}

static void CopyStream(LIVESTREAM * pStream, int nPMTIndex, int nESIndex)
{
	static const BYTE bEAC3[] = {0x7a, 0x01, 0x00};
	PESLIST pES = &v->pat.pmt[nPMTIndex].es[nESIndex];
	int nOffset = 0;

	memset(pStream, 0, sizeof(LIVESTREAM));
	pStream->nPID = pES->nESPID;
	pStream->nStreamType = pES->nStreamType;
	if (pStream->nStreamType == 0x80)
		pStream->nStreamType = 0x02;	// DCII video is MPEG-2, the player takes 0x80 for sound
	if (pStream->nStreamType == 0x87)	// the DVB way to say E-AC-3
	{
		pStream->nStreamType = 0x06;
		memcpy(pStream->bDescriptors, bEAC3, sizeof(bEAC3));
		pStream->nDescriptorsLength = sizeof(bEAC3);
	}
	while (pES->pDescriptors != NULL && nOffset + 2 <= pES->nDescriptorsLength)
	{
		int nLength = 2 + pES->pDescriptors[nOffset + 1];

		if (nOffset + nLength > pES->nDescriptorsLength)
			break;
		if (pES->pDescriptors[nOffset] != 0x09 && pStream->nDescriptorsLength + nLength <= MAX_ES_DESCRIPTORS)	// not CA: it's clear now
		{
			memcpy(pStream->bDescriptors + pStream->nDescriptorsLength, pES->pDescriptors + nOffset, nLength);
			pStream->nDescriptorsLength += nLength;
		}
		nOffset += nLength;
	}
}

// The streams for the selection. FALSE if there's nothing to play
static BOOL GetWantedStreams(LIVESTREAM * pVideo, LIVESTREAM * pAudio)
{
	int nVideo = -1, nAudio = -1;
	int i;

	memset(pVideo, 0, sizeof(LIVESTREAM));
	memset(pAudio, 0, sizeof(LIVESTREAM));
	if (!v->fLiveVideo || v->fIPDVBMode)
		return FALSE;
	EnterCriticalSection(&csSelection);
	if (nSelectedPMTIndex != -1)
	{
		for (i = 0; i < MAX_ESLIST_ENTRIES; i++)
		{
			PESLIST pES = &v->pat.pmt[nSelectedPMTIndex].es[i];

			if (pES->nESPID == 0)
				break;
			if (IsVideoType(pES->nStreamType) && (nVideo == -1 || pES->nESPID == nSelectedPID))
				nVideo = i;
			else if (IsAudio(nSelectedPMTIndex, i) && (nAudio == -1 || pES->nESPID == nSelectedPID))
				nAudio = i;
		}
		if (nVideo != -1)
			CopyStream(pVideo, nSelectedPMTIndex, nVideo);
		if (nAudio != -1 && v->fLiveVideoSound)
			CopyStream(pAudio, nSelectedPMTIndex, nAudio);
	}
	LeaveCriticalSection(&csSelection);
	return nVideo != -1;
}

static void ShowVideo()
{
	RECT rc;

	if (hPlayer == NULL || nPictureTicks < 2 || !fPlaced)
	{
		if (IsWindowVisible(hWndVideo))
			ShowWindow(hWndVideo, SW_HIDE);
		return;
	}
	GetWindowRect(hWndVideo, &rc);
	MapWindowPoints(NULL, v->hDlgSIParser, (POINT *)&rc, 2);
	// The dialog brings its frame to the front when it's resized, which would cover the video
	if (!IsWindowVisible(hWndVideo) || !EqualRect(&rc, &rcVideo) || GetWindow(hWndVideo, GW_HWNDPREV) != NULL)
		SetWindowPos(hWndVideo, HWND_TOP, rcVideo.left, rcVideo.top, rcVideo.right - rcVideo.left, rcVideo.bottom - rcVideo.top,
			         SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

// Compares what should be played with what is. By timer and after changes
static void Check()
{
	LIVESTREAM newVideo, newAudio;
	BOOL fWanted = GetWantedStreams(&newVideo, &newAudio);

	if (fArmed && (!fWanted || memcmp(&newVideo, &video, sizeof(video)) || memcmp(&newAudio, &audio, sizeof(audio))))
		Disarm();
	if (!fWanted)
	{
		KillTimer(hWndVideo, 1);
		return;
	}
	if (!fArmed)
	{
		if (nPlayerErrors >= MAX_PLAYER_ERRORS)
			return;
		memcpy(&video, &newVideo, sizeof(video));
		memcpy(&audio, &newAudio, sizeof(audio));
		Arm();
	}
	if (hPlayer == NULL)
	{
		if (fStarted && nClearPackets >= CLEAR_PACKETS && !StartPlayerProcess())
		{
			nPlayerErrors = MAX_PLAYER_ERRORS;
			Disarm();
		}
	}
	else if (WaitForSingleObject(hPlayer, 0) == WAIT_OBJECT_0)
	{
		OutputDebugString("TSReader: the live video player has ended by itself\n");
		nPlayerErrors++;
		Disarm();
	}
	else if (GetTickCount() - dwLastClear > NO_DATA_TIME)
		Disarm();						// scrambled or no signal: the next check waits for the first packet again
	else if (GetWindow(hWndVideo, GW_CHILD) != NULL)
	{
		if (nPictureTicks < 40)
			nPictureTicks++;
		if (nPictureTicks == 40)
			nPlayerErrors = 0;			// it has worked for ten seconds
	}
	ShowVideo();
}

/////////////////////////////////////////////////////////////////////////////
// The window

// Thumbnails of the programs from nFirst to nLast
static int CountThumbnails(int nFirst, int nLast)
{
	int nCount = 0;
	int nPMTIndex, nESIndex;

	for (nPMTIndex = nFirst; nPMTIndex <= nLast && nPMTIndex < MAX_PAT_ENTRIES; nPMTIndex++)
	{
		for (nESIndex = 0; nESIndex < MAX_ESLIST_ENTRIES && v->pat.pmt[nPMTIndex].es[nESIndex].nESPID != 0; nESIndex++)
		{
			if (v->pat.pmt[nPMTIndex].es[nESIndex].pRGBVideoFrame != NULL)
				nCount++;
		}
	}
	return nCount;
}

// Scrolls the thumbnails to the selected program, if it has one
static void ScrollToThumbnail()
{
	int nCount;

	if (nSelectedPMTIndex == -1 || CountThumbnails(nSelectedPMTIndex, nSelectedPMTIndex) == 0)
		return;
	nCount = CountThumbnails(0, nSelectedPMTIndex - 1);
	if (nCount == v->nThumbnailScrollOffset)
		return;
	v->nThumbnailScrollOffset = nCount;
	SetScrollPos(GetDlgItem(v->hDlgSIParser, IDC_SCROLL_THUMBNAILS), SB_CTL, nCount, TRUE);
	UpdateVideoPix(v->hDlgSIParser);
}

static LRESULT CALLBACK VideoWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	switch (uMsg)
	{
	case WM_TIMER:
		Check();
		return 0;
	case WM_SCROLLTOTHUMBNAIL:
		ScrollToThumbnail();
		return 0;
	}
	return DefWindowProc(hWnd, uMsg, wParam, lParam);
}

static BOOL Initialise()
{
	WNDCLASS wc = {0};

	if (!fInitialised)
	{
		InitializeCriticalSection(&csSelection);
		InitializeCriticalSection(&csBuffer);
		wc.lpfnWndProc = VideoWndProc;
		wc.hInstance = v->hInstance;
		wc.hbrBackground = GetStockObject(BLACK_BRUSH);
		wc.lpszClassName = "TSReaderLiveVideo";
		RegisterClass(&wc);
		fInitialised = TRUE;
	}
	// Disabled, so that clicks on the video go to the dialog like those on the thumbnails
	if (hWndVideo == NULL && v->hDlgSIParser != NULL)
		hWndVideo = CreateWindowEx(WS_EX_NOPARENTNOTIFY, "TSReaderLiveVideo", "", WS_CHILD | WS_DISABLED | WS_CLIPSIBLINGS | WS_CLIPCHILDREN,
			                       0, 0, 16, 16, v->hDlgSIParser, NULL, v->hInstance, NULL);
	return hWndVideo != NULL;
}

void LiveVideo_Select(int nPMTIndex, int nPID)
{
	if (!Initialise())
		return;
	EnterCriticalSection(&csSelection);
	nSelectedPMTIndex = nPMTIndex;
	nSelectedPID = nPID;
	LeaveCriticalSection(&csSelection);
	fScrollToThumbnail = TRUE;
	szVideoLabel[0] = '\0';
	nPlayerErrors = 0;
	if (v->fLiveVideo)
	{
		Check();
		SetTimer(hWndVideo, 1, CHECK_INTERVAL, NULL);
	}
}

void LiveVideo_NewMux()
{
	if (!fInitialised)
		return;
	EnterCriticalSection(&csSelection);
	nSelectedPMTIndex = -1;
	LeaveCriticalSection(&csSelection);
	EnterCriticalSection(&csBuffer);
	InterlockedExchange(&nTapVideoPID, -1);
	InterlockedExchange(&nTapAudioPID, -1);
	LeaveCriticalSection(&csBuffer);
	PostMessage(hWndVideo, WM_TIMER, 1, 0);
}

void LiveVideo_BeginLayout()
{
	fPlaced = FALSE;
}

void LiveVideo_Thumbnail(int nPMTIndex, int nESIndex, const RECT * prc, char * szLabel)
{
	if (!v->fLiveVideo || nPMTIndex != nSelectedPMTIndex || prc->right <= prc->left || prc->bottom <= prc->top)
		return;
	if (v->pat.pmt[nPMTIndex].es[nESIndex].nESPID != video.nPID)
		return;
	rcVideo = *prc;
	lstrcpyn(szVideoLabel, szLabel, sizeof(szVideoLabel));
	fPlaced = TRUE;
}

void LiveVideo_EndLayout()
{
	if (hWndVideo == NULL || !v->fLiveVideo)
		return;
	if (!fPlaced && fScrollToThumbnail)
		PostMessage(hWndVideo, WM_SCROLLTOTHUMBNAIL, 0, 0);
	fScrollToThumbnail = FALSE;
	if (!fPlaced && nSelectedPMTIndex != -1 && CountThumbnails(0, MAX_PAT_ENTRIES - 1) == 0)
	{
		// None yet, or they are off: at the place of the first one
		int nSourceHeight = 1080, nWidth, nHeight, nAreaWidth, nAreaHeight;

		GetNewThumbnailSize(&nSourceHeight, 1920, &nHeight, &nWidth, -1);
		GetVideoArea((int *)&rcVideo.left, (int *)&rcVideo.top, &nAreaWidth, &nAreaHeight);
		if (nWidth > nAreaWidth)
		{
			nHeight = nHeight * nAreaWidth / nWidth;
			nWidth = nAreaWidth;
		}
		rcVideo.right = rcVideo.left + nWidth;
		rcVideo.bottom = rcVideo.top + nHeight;
		GetThumbnailLabel(nSelectedPMTIndex, szVideoLabel);
		fPlaced = TRUE;
	}
	ShowVideo();
}

// The controls of the dialog have been moved
void LiveVideo_Resized()
{
	if (hWndVideo != NULL)
		ShowVideo();
}

void LiveVideo_ExcludeClip(HDC hDC)
{
	if (hWndVideo != NULL && IsWindowVisible(hWndVideo))
		ExcludeClipRect(hDC, rcVideo.left, rcVideo.top, rcVideo.right, rcVideo.bottom);
}

BOOL LiveVideo_Enable(HWND hWnd, BOOL fEnable)
{
	char szPath[MAX_PATH];

	if (fEnable && !FindPlayer(szPath, sizeof(szPath)))
	{
		MessageBox(hWnd, "Live video needs the free player mpv, which wasn't found.\n\nCreate a folder \"mpv\" in the folder of TSReader and put mpv.exe in it. "
			       "The builds for Windows are on https://mpv.io/installation/", gszAppName, MB_ICONINFORMATION);
		return FALSE;
	}
	if (Initialise())
	{
		nPlayerErrors = 0;
		fScrollToThumbnail = TRUE;
		Check();
		if (v->fLiveVideo)
			SetTimer(hWndVideo, 1, CHECK_INTERVAL, NULL);
		UpdateVideoPix(v->hDlgSIParser);
	}
	return TRUE;
}

void LiveVideo_Close()
{
	if (hWndVideo == NULL)
		return;
	KillTimer(hWndVideo, 1);
	EnterCriticalSection(&csSelection);
	nSelectedPMTIndex = -1;
	LeaveCriticalSection(&csSelection);
	Disarm();
	DestroyWindow(hWndVideo);
	hWndVideo = NULL;
}
#endif PRO
