// live_video_ce.c - live video in place of thumbnails (TSReader CE)
//
// The player is mpv, a program of its own that draws in a window on top of the thumbnail. It gets a transport stream
// with only one video (and the sound, if wanted) through a pipe to its standard input. The parser thread just copies the
// packets to a buffer and another thread writes the pipe: when the player is slow or hangs, packets for it are dropped
// and nothing else has to wait. For the selected program there's one player, for all of them one for each thumbnail that
// is on the screen. Only the selected program has sound.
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
#include "live_audio_ce.h"
#include "live_video_ce.h"

extern PVARIABLES v;
extern char gszAppName[];

void UpdateVideoPix(HWND hDlg);
void GetThumbnailLabel(int nPMTIndex, char * szLabel);

#define MAX_PLAYERS 32
#define MAX_PLACES 128
#define MAX_PROBES 12
#define BUFFER_PACKETS 65536			// 12 MB: a second of the fastest video, several of the usual ones
#define BUFFER_PACKETS_ALL 16384		// with a player for each thumbnail
#define WRITE_PACKETS 348				// for one write, about 64 KB
#define TABLE_INTERVAL 250				// packets between two PATs and PMTs
#define CHECK_INTERVAL 250				// ms
#define NO_DATA_TIME 4000				// ms without clear video until the thumbnail comes back
#define CLEAR_PACKETS 100				// one after the other make it clear: scrambled video has a clear packet now and then
#define MAX_PLAYER_ERRORS 3				// starts that fail before it's left alone until the next selection
#define MAX_STARTS 2					// players that are started in one check, so that the window doesn't wait for all of them
#define MAX_ES_DESCRIPTORS 200
#define PROBE_WAIT 2000					// ms to find out what the sound is before the video starts anyway
#define PROBE_INTERVAL 1000				// ms between two looks, as a feed can change between Dolby E and PCM
#define WM_SCROLLTOTHUMBNAIL (WM_APP + 1)

typedef struct tagLIVESTREAM
{
	int nPID;							// 0: none
	int nStreamType;					// as the player needs it
	int nDescriptorsLength;
	BYTE bDescriptors[MAX_ES_DESCRIPTORS];
} LIVESTREAM;

typedef struct tagLIVESOUND
{
	int nStreams;						// 0: no sound. More than one: pairs that are put together
	LIVESTREAM stream[MAX_LIVE_PAIRS];
	BOOL f302M;
	char szFilter[128];					// of the player, which channels to take
} LIVESOUND;

// What the user wants to hear of a program
typedef struct tagSOUNDCHOICE
{
	int nPID;							// 0: the first track
	int nProgram;						// of Dolby E
	int nPairs;							// put these together
	int nPairPID[MAX_LIVE_PAIRS];
} SOUNDCHOICE;

typedef struct tagLIVEPLAYER
{
	BOOL fUsed;
	int nPMTIndex;
	LIVESTREAM video;
	LIVESOUND sound;
	LIVESTREAM mixed;					// the track that replaces the pairs
	int nPMTPID;						// not used by another stream of the player

	// Packets between the parser thread and the thread that writes the pipe
	BOOL fArmed;
	BYTE * pBuffer;
	int nBufferPackets, nFirstPacket, nPackets;
	BOOL fStarted;						// a clear packet that begins a picture has come
	BOOL fSkipping;						// the buffer was full
	int nClearPackets;					// of the video since the last scrambled one
	DWORD dwLastClear, dwArmed;

	HWND hWnd;
	HANDLE hProcess, hPipe, hWriterThread;
	volatile BOOL fStopWriter;
	volatile BOOL fMixUnsupported;
	int nErrors;
	int nPictureTicks;					// checks since the player has a window
	BOOL fPlaced;
	RECT rc;
	char szLabel[1024];					// mixed text

	// Of the thread that writes
	BYTE * pWrite;
	int nWrite, nSinceTables, nPATContinuity, nPMTContinuity;
	BOOL fWriteFailed;
} LIVEPLAYER;

// A video of the multiplex: a thumbnail that is on the screen, or one that has no thumbnail
typedef struct tagPLACE
{
	int nPMTIndex, nPID;
	BOOL fThumbnail;
	RECT rc;
	char szLabel[1024];
} PLACE;

typedef struct tagWANTED
{
	int nPMTIndex;
	LIVESTREAM video;
	LIVESOUND sound;
	BOOL fWait;							// what the sound is isn't known yet
	BOOL fDone;
} WANTED;

typedef struct tagSOUNDPROBE
{
	int nPID;							// 0: free
	BOOL fCollect, fInPES;
	int nLength;
	BYTE bPES[16384];
	int nWithoutFrame;
	int nKind, nChannels, nConfiguration;	// LIVEAUDIO_UNKNOWN: not known yet
	DWORD dwCreated, dwLast;
	BOOL fWanted;
} SOUNDPROBE;

// What is selected
static int nSelectedPMTIndex = -1;
static int nSelectedPID;
static BOOL fScrollToThumbnail;
static SOUNDCHOICE choice[MAX_PAT_ENTRIES];
static int nMux;						// changes with each one
static DWORD dwNewMux;
static CRITICAL_SECTION csSelection;	// also held while the PMT is read, as LiveVideo_NewMux() comes from another thread

// Where the thumbnails are, and the free places behind them
static PLACE place[MAX_PLACES];
static int nPlaces;
static RECT rcFree[MAX_PLAYERS];
static int nFree;

static LIVEPLAYER player[MAX_PLAYERS];
static SOUNDPROBE probe[MAX_PROBES];
static HANDLE hJob;
static HWND hWndControl;				// not visible, for the timer
static BOOL fTimer;

static CRITICAL_SECTION csBuffer;		// for the buffers, the probes and bTap
#define TAP_PLAYER 1
#define TAP_PROBE 2
static volatile BYTE bTap[8192];		// what the parser thread has to look at

static BOOL fInitialised;

/////////////////////////////////////////////////////////////////////////////
// Parser thread

static void PlayerPacket(LIVEPLAYER * p, int nPID, const BYTE * pPacket)
{
	BOOL fVideo = nPID == p->video.nPID;
	int i;

	if (!fVideo)
	{
		for (i = 0; i < p->sound.nStreams && p->sound.stream[i].nPID != nPID; i++)
			;
		if (i == p->sound.nStreams)
			return;
	}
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
	if (p->pBuffer != NULL)
	{
		BOOL fPictureStart = fVideo && (pPacket[1] & 0x40);

		if (fVideo && ++p->nClearPackets >= CLEAR_PACKETS)
			p->dwLastClear = GetTickCount();
		if (!p->fStarted && fPictureStart)
			p->fStarted = TRUE;
		if (p->fSkipping && p->nPackets < p->nBufferPackets / 4 && fPictureStart)
			p->fSkipping = FALSE;
		if (p->nPackets == p->nBufferPackets)
		{
			if (p->hProcess == NULL)	// it's being started: the newest packets are the useful ones
			{
				p->nFirstPacket = p->nPackets = 0;
				p->fStarted = fPictureStart;
			}
			else
				p->fSkipping = TRUE;
		}
		if (p->fStarted && !p->fSkipping)
		{
			memcpy(p->pBuffer + ((p->nFirstPacket + p->nPackets) % p->nBufferPackets) * 188, pPacket, 188);
			p->nPackets++;
		}
	}
}

// Finds out whether SMPTE 302M carries Dolby E
static void ProbePacket(SOUNDPROBE * p, const BYTE * pPacket)
{
	int nStart = 4;

	if (!p->fCollect || pPacket[3] & 0xc0 || !(pPacket[3] & 0x10))
		return;
	if (pPacket[3] & 0x20)
		nStart += 1 + pPacket[4];
	if (nStart >= 188)
		return;
	if (pPacket[1] & 0x40)
	{
		if (p->fInPES && p->nLength > 9 && p->bPES[8] + 9 < p->nLength)
		{
			int nChannels = 0, nConfiguration = 0;
			int nKind = LiveAudio_Probe302M(p->bPES + 9 + p->bPES[8], p->nLength - 9 - p->bPES[8], &nChannels, &nConfiguration);

			// A frame may begin in the next packet
			if (nKind == LIVEAUDIO_DOLBY_E || nKind == LIVEAUDIO_PCM && ++p->nWithoutFrame >= 4)
			{
				p->nChannels = nChannels;
				p->nConfiguration = nConfiguration;
				p->nKind = nKind;
				p->fCollect = FALSE;
				return;
			}
		}
		p->nLength = 0;
		p->fInPES = TRUE;
	}
	if (p->fInPES)
	{
		int nCopy = min(188 - nStart, (int)sizeof(p->bPES) - p->nLength);

		memcpy(p->bPES + p->nLength, pPacket + nStart, nCopy);
		p->nLength += nCopy;
	}
}

void LiveVideo_Packet(int nPID, const BYTE * pPacket)
{
	int i;

	if (nPID < 0 || nPID >= sizeof(bTap) || bTap[nPID] == 0)
		return;
	EnterCriticalSection(&csBuffer);
	if (bTap[nPID] & TAP_PROBE)
	{
		for (i = 0; i < MAX_PROBES; i++)
		{
			if (probe[i].nPID == nPID)
				ProbePacket(&probe[i], pPacket);
		}
	}
	if (bTap[nPID] & TAP_PLAYER)
	{
		for (i = 0; i < MAX_PLAYERS; i++)
		{
			if (player[i].fArmed)
				PlayerPacket(&player[i], nPID, pPacket);
		}
	}
	LeaveCriticalSection(&csBuffer);
}

// After a change of players or probes, inside csBuffer
static void SetTaps()
{
	static BYTE bNew[sizeof(bTap)];
	int i, j;

	memset(bNew, 0, sizeof(bNew));
	for (i = 0; i < MAX_PLAYERS; i++)
	{
		if (!player[i].fArmed)
			continue;
		bNew[player[i].video.nPID] |= TAP_PLAYER;
		for (j = 0; j < player[i].sound.nStreams; j++)
			bNew[player[i].sound.stream[j].nPID] |= TAP_PLAYER;
	}
	for (i = 0; i < MAX_PROBES; i++)
	{
		if (probe[i].nPID)
			bNew[probe[i].nPID] |= TAP_PROBE;
	}
	// The parser thread looks at it at any time and must not miss packets of the others
	for (i = 0; i < sizeof(bNew); i++)
	{
		if (bTap[i] != bNew[i])
			bTap[i] = bNew[i];
	}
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
static int MakeTables(LIVEPLAYER * p, BYTE * pOutput)
{
	BYTE bPAT[16] = {0x00, 0, 0, 0x00, 0x01, 0xc1, 0, 0, 0x00, 0x01, 0xe0 | (BYTE)(p->nPMTPID >> 8), (BYTE)p->nPMTPID};
	BYTE bPMT[1024] = {0x02, 0, 0, 0x00, 0x01, 0xc1, 0, 0, 0, 0, 0xf0, 0};
	int nLength = 12;
	int nCount;

	bPMT[8] = 0xe0 | (BYTE)(p->video.nPID >> 8);
	bPMT[9] = (BYTE)p->video.nPID;
	nLength += AddStream(bPMT + nLength, &p->video);
	if (p->sound.nStreams > 1)
		nLength += AddStream(bPMT + nLength, &p->mixed);
	else if (p->sound.nStreams)
		nLength += AddStream(bPMT + nLength, &p->sound.stream[0]);
	nCount = MakePackets(pOutput, 0, bPAT, 12, &p->nPATContinuity);
	return nCount + MakePackets(pOutput + nCount * 188, p->nPMTPID, bPMT, nLength, &p->nPMTContinuity);
}

static BOOL WriteOut(LIVEPLAYER * p)
{
	DWORD dwWritten;

	if (p->nWrite && !WriteFile(p->hPipe, p->pWrite, p->nWrite * 188, &dwWritten, NULL))
		p->fWriteFailed = TRUE;			// the player has ended
	p->nWrite = 0;
	return !p->fWriteFailed;
}

static BOOL WritePacket(void * pContext, const BYTE * pPacket)
{
	LIVEPLAYER * p = pContext;

	if (p->nSinceTables >= TABLE_INTERVAL)
	{
		p->nWrite += MakeTables(p, p->pWrite + p->nWrite * 188);
		p->nSinceTables = 0;
	}
	memcpy(p->pWrite + p->nWrite * 188, pPacket, 188);
	p->nWrite++;
	p->nSinceTables++;
	return p->nWrite < WRITE_PACKETS || WriteOut(p);
}

static DWORD WINAPI WriterThread(LPVOID lpv)
{
	LIVEPLAYER * p = lpv;
	BYTE * pTake = LocalAlloc(LMEM_FIXED, WRITE_PACKETS * 188);
	LIVEMIXER * pMixer = NULL;

	p->pWrite = LocalAlloc(LMEM_FIXED, (WRITE_PACKETS + 16) * 188);
	p->nWrite = p->nPATContinuity = p->nPMTContinuity = 0;
	p->nSinceTables = TABLE_INTERVAL;
	p->fWriteFailed = FALSE;
	if (p->sound.nStreams > 1)
		pMixer = LiveMixer_Create(p->sound.nStreams, p->mixed.nPID, WritePacket, p);
	while (pTake != NULL && p->pWrite != NULL && !p->fStopWriter && !p->fWriteFailed)
	{
		int nTake, i, j;

		EnterCriticalSection(&csBuffer);
		nTake = min(min(p->nPackets, WRITE_PACKETS), p->nBufferPackets - p->nFirstPacket);
		if (nTake)
		{
			memcpy(pTake, p->pBuffer + p->nFirstPacket * 188, nTake * 188);
			p->nFirstPacket = (p->nFirstPacket + nTake) % p->nBufferPackets;
			p->nPackets -= nTake;
		}
		LeaveCriticalSection(&csBuffer);
		for (i = 0; i < nTake && !p->fWriteFailed; i++)
		{
			BYTE * pPacket = pTake + i * 188;
			int nPID = (pPacket[1] & 0x1f) << 8 | pPacket[2];

			for (j = 0; pMixer != NULL && j < p->sound.nStreams; j++)
			{
				if (p->sound.stream[j].nPID == nPID)
				{
					LiveMixer_Packet(pMixer, j, pPacket);
					break;
				}
			}
			if (pMixer == NULL || j == p->sound.nStreams)
				WritePacket(p, pPacket);
		}
		WriteOut(p);
		if (pMixer != NULL && LiveMixer_Unsupported(pMixer))
			p->fMixUnsupported = TRUE;
		if (nTake < WRITE_PACKETS)
			Sleep(10);
	}
	LiveMixer_Free(pMixer);
	LocalFree(p->pWrite);
	LocalFree(pTake);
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
static void AppendLabel(WCHAR * szCommand, int nSize, char * szMixed)
{
	WCHAR * szLabel = Mixed_ToWide(szMixed, -1);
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

static BOOL StartPlayerProcess(LIVEPLAYER * p)
{
	static SECURITY_ATTRIBUTES sa = {sizeof(sa), NULL, TRUE};
	STARTUPINFOEXW si;
	PROCESS_INFORMATION pi;
	WCHAR szCommand[4096];
	WCHAR szSound[256];
	WCHAR * pEnvironment;
	char szPath[MAX_PATH];
	HANDLE hRead = NULL, hNull;
	HANDLE hInherit[2];
	SIZE_T nListSize = 0;
	BOOL fOK = FALSE;
	DWORD dwThreadID;

	if (!FindPlayer(szPath, sizeof(szPath)))
		return FALSE;
	if (!CreatePipe(&hRead, &p->hPipe, &sa, 256 * 1024))
		return FALSE;
	SetHandleInformation(p->hPipe, HANDLE_FLAG_INHERIT, 0);
	hNull = CreateFile("NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);

	if (p->sound.nStreams == 0)
		lstrcpyW(szSound, L"--aid=no");
	else
	{
		// Dolby E in SMPTE 302M is decoded, without this option it could be loud noise in other versions of the player
		lstrcpyW(szSound, L"--audio-client-name=TSReader");
		if (p->sound.f302M)
			lstrcatW(szSound, L" --ad-lavc-o=non_pcm_mode=decode_drop");
		if (p->sound.szFilter[0])
			_snwprintf(szSound + lstrlenW(szSound), 128 + 20, L" --af=lavfi=[%S]", p->sound.szFilter);
	}

	// "fast" matters: without a graphics card (remote desktop) the default takes 9 processor cores instead of a quarter of one.
	// Not waiting for the display: remote desktop has 32 pictures a second and each one of the video would wait for two of them.
	// Deinterlacing only treats pictures that are marked as interlaced, and shows each field (50 or 60 pictures a second).
	// The streams are known from our PMT, looking for more only takes time
	_snwprintf(szCommand, 4095,
		L"\"%S\" --no-config --no-terminal --wid=%u --profile=fast --vo=gpu,gpu-next --hwdec=auto-safe%s --d3d11-sync-interval=0 --deinterlace=auto"
		L" --demuxer=lavf --demuxer-lavf-format=mpegts --demuxer-lavf-probe-info=nostreams --demuxer-lavf-analyzeduration=0.1 --demuxer-lavf-probesize=65536"
		L" --idle=no --keep-open=no --osc=no --load-scripts=no --ytdl=no --sid=no --input-default-bindings=no --input-cursor=no --input-media-keys=no"
		L" --media-controls=no --stop-screensaver=no --cursor-autohide=no %s"
		L" --osd-level=1 --osd-scale-by-window=no --osd-font-size=13 --osd-margin-x=3 --osd-margin-y=1 --osd-border-size=1 --osd-color=#FFFFFF --osd-msg1=\"",
		szPath, (unsigned)(UINT_PTR)p->hWnd, v->fLiveVideoAll ? L" --vd-lavc-threads=4" : L"", szSound);
	szCommand[4095] = '\0';
	AppendLabel(szCommand, 4080, p->szLabel);
#ifdef LIVEVIDEO_TRACE					// for tests: the player writes a log and answers questions
	_snwprintf(szCommand + lstrlenW(szCommand), 4095 - lstrlenW(szCommand),
		p == player ? L"\" --msg-level=all=v --log-file=live%u_%u.log --input-ipc-server=\"\\\\.\\pipe\\TSReaderLive%u"
		            : L"\" --msg-level=all=v --log-file=live%u_%u.log --input-ipc-server=\"\\\\.\\pipe\\TSReaderLive%u_%d",
		GetCurrentProcessId(), GetTickCount(), GetCurrentProcessId(), (int)(p - player));
	if (p->sound.nStreams && GetEnvironmentVariableW(L"TSREADER_LIVE_WAV", szSound, 200))
		_snwprintf(szCommand + lstrlenW(szCommand), 4095 - lstrlenW(szCommand), L"\" --ao=pcm --ao-pcm-file=\"%s_%u.wav", szSound, GetTickCount());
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
		CloseHandle(p->hPipe);
		p->hPipe = NULL;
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
	p->hProcess = pi.hProcess;
	p->nPictureTicks = 0;
	p->fStopWriter = FALSE;
	p->hWriterThread = CreateThread(NULL, 0, WriterThread, p, 0, &dwThreadID);
	return TRUE;
}

static void StopPlayerProcess(LIVEPLAYER * p)
{
	if (p->hWnd != NULL)
		ShowWindow(p->hWnd, SW_HIDE);
	p->fStopWriter = TRUE;
	if (p->hProcess != NULL)
	{
		TerminateProcess(p->hProcess, 0);	// nothing to save; a write to the pipe ends with it
		WaitForSingleObject(p->hProcess, 1000);
	}
	if (p->hWriterThread != NULL)
	{
		WaitForSingleObject(p->hWriterThread, INFINITE);
		CloseHandle(p->hWriterThread);
		p->hWriterThread = NULL;
	}
	if (p->hPipe != NULL)
	{
		CloseHandle(p->hPipe);
		p->hPipe = NULL;
	}
	if (p->hProcess != NULL)
	{
		CloseHandle(p->hProcess);
		p->hProcess = NULL;
	}
}

// Lets the parser thread collect the packets for a player
static void Arm(LIVEPLAYER * p)
{
	int nPID = 0x1f00;
	int i;

	// Two PIDs that no stream has
	for (i = 0; i < 2; i++, nPID++)
	{
		int j;

		for (j = -1; j < p->sound.nStreams; j++)
		{
			if (nPID == (j == -1 ? p->video.nPID : p->sound.stream[j].nPID))
			{
				nPID++;
				j = -2;
			}
		}
		if (i == 0)
			p->nPMTPID = nPID;
		else
		{
			static const BYTE b302M[] = {0x05, 0x04, 'B', 'S', 'S', 'D'};

			memset(&p->mixed, 0, sizeof(p->mixed));
			p->mixed.nPID = nPID;
			p->mixed.nStreamType = 0x06;
			memcpy(p->mixed.bDescriptors, b302M, sizeof(b302M));
			p->mixed.nDescriptorsLength = sizeof(b302M);
		}
	}
	EnterCriticalSection(&csBuffer);
	p->nBufferPackets = v->fLiveVideoAll ? BUFFER_PACKETS_ALL : BUFFER_PACKETS;
	p->pBuffer = VirtualAlloc(NULL, p->nBufferPackets * 188, MEM_COMMIT, PAGE_READWRITE);
	p->nFirstPacket = p->nPackets = 0;
	p->fStarted = p->fSkipping = FALSE;
	p->nClearPackets = 0;
	p->dwArmed = p->dwLastClear = GetTickCount();
	p->fMixUnsupported = FALSE;
	p->fArmed = TRUE;
	SetTaps();
	LeaveCriticalSection(&csBuffer);
}

static void Disarm(LIVEPLAYER * p)
{
	if (!p->fArmed)
		return;
	EnterCriticalSection(&csBuffer);
	p->fArmed = FALSE;
	SetTaps();
	LeaveCriticalSection(&csBuffer);
	StopPlayerProcess(p);
	if (p->pBuffer != NULL)
		VirtualFree(p->pBuffer, 0, MEM_RELEASE);
	p->pBuffer = NULL;
	p->nPackets = 0;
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

static BOOL HasRegistration(PESLIST pES, char * szFormat)
{
	int nOffset = 0;

	while (pES->pDescriptors != NULL && nOffset + 6 <= pES->nDescriptorsLength)
	{
		if (pES->pDescriptors[nOffset] == 0x05 && pES->pDescriptors[nOffset + 1] >= 4 && memcmp(pES->pDescriptors + nOffset + 2, szFormat, 4) == 0)
			return TRUE;
		nOffset += 2 + pES->pDescriptors[nOffset + 1];
	}
	return FALSE;
}

static BOOL Is302M(PESLIST pES)
{
	return (pES->nStreamType == 0x06 || pES->nStreamType >= 0x80) && HasRegistration(pES, "BSSD");
}

static BOOL IsPair(PESLIST pES)
{
	return pES->nStreamType == 0x03 || pES->nStreamType == 0x04;
}

static BOOL IsAudio(int nPMTIndex, int nESIndex)
{
	PESLIST pES = &v->pat.pmt[nPMTIndex].es[nESIndex];

	switch (pES->nStreamType)
	{
	case 0x03:	// MPEG-1
	case 0x04:	// MPEG-2
	case 0x0f:	// AAC
	case 0x11:	// AAC, LATM
	case 0x81:	// AC-3
	case 0x87:	// E-AC-3
		return TRUE;
	case 0x06:
		return Is302M(pES) || IsAC3AudioStream(nPMTIndex, nESIndex) || IsEAC3AudioStream(nPMTIndex, nESIndex) || IsDTSAudioStream(nPMTIndex, nESIndex);
	}
	return Is302M(pES);
}

static void CopyStream(LIVESTREAM * pStream, int nPMTIndex, int nESIndex)
{
	static const BYTE bEAC3[] = {0x7a, 0x01, 0x00};
	PESLIST pES = &v->pat.pmt[nPMTIndex].es[nESIndex];
	int nOffset = 0;

	memset(pStream, 0, sizeof(LIVESTREAM));
	pStream->nPID = pES->nESPID;
	pStream->nStreamType = pES->nStreamType;
	if (Is302M(pES))
		pStream->nStreamType = 0x06;	// some encoders use other types. The descriptor tells the player
	else if (pStream->nStreamType == 0x80)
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

// Whether this mpv can decode Dolby E, or at least keeps quiet about it. Older ones would play it as loud noise
static BOOL KnowsDolbyE()
{
	static int nKnows = -1;
	char szPath[MAX_PATH];
	HANDLE hFile, hMapping;

	if (nKnows != -1)
		return nKnows;
	if (!FindPlayer(szPath, sizeof(szPath)))
		return FALSE;
	nKnows = 0;
	hFile = CreateFile(szPath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	if (hFile == INVALID_HANDLE_VALUE)
		return FALSE;
	hMapping = CreateFileMapping(hFile, NULL, PAGE_READONLY, 0, 0, NULL);
	if (hMapping != NULL)
	{
		const char * pFile = MapViewOfFile(hMapping, FILE_MAP_READ, 0, 0, 0);
		const char * pEnd = pFile + GetFileSize(hFile, NULL) - 16;
		const char * p = pFile;

		while (pFile != NULL && p < pEnd && (p = memchr(p, 'n', pEnd - p)) != NULL)
		{
			if (memcmp(p, "non_pcm_mode", 12) == 0)
			{
				nKnows = 1;
				break;
			}
			p++;
		}
		if (pFile != NULL)
			UnmapViewOfFile(pFile);
		CloseHandle(hMapping);
	}
	CloseHandle(hFile);
	return nKnows;
}

// What is known about a stream with SMPTE 302M. FALSE if nothing yet
static BOOL GetProbe(int nPID, int * pnKind, int * pnConfiguration)
{
	SOUNDPROBE * pFound = NULL;
	int i;

	*pnKind = LIVEAUDIO_UNKNOWN;
	*pnConfiguration = -1;
	EnterCriticalSection(&csBuffer);
	for (i = 0; i < MAX_PROBES; i++)
	{
		if (probe[i].nPID == nPID)
			pFound = &probe[i];
	}
	if (pFound != NULL)
	{
		*pnKind = pFound->nKind;
		*pnConfiguration = pFound->nConfiguration;
	}
	LeaveCriticalSection(&csBuffer);
	return *pnKind != LIVEAUDIO_UNKNOWN || pFound == NULL || GetTickCount() - pFound->dwCreated > PROBE_WAIT;
}

// Looks at the streams with SMPTE 302M of a program
static void WantProbes(int nPMTIndex)
{
	int i, j;

	for (i = 0; i < MAX_ESLIST_ENTRIES && v->pat.pmt[nPMTIndex].es[i].nESPID != 0; i++)
	{
		PESLIST pES = &v->pat.pmt[nPMTIndex].es[i];
		SOUNDPROBE * pFound = NULL;

		if (!Is302M(pES))
			continue;
		for (j = 0; j < MAX_PROBES; j++)
		{
			if (probe[j].nPID == pES->nESPID)
				pFound = &probe[j];
		}
		for (j = 0; j < MAX_PROBES && pFound == NULL; j++)
		{
			if (probe[j].nPID == 0)
			{
				pFound = &probe[j];
				EnterCriticalSection(&csBuffer);
				memset(pFound, 0, sizeof(SOUNDPROBE));
				pFound->nPID = pES->nESPID;
				pFound->dwCreated = GetTickCount();
				SetTaps();
				LeaveCriticalSection(&csBuffer);
			}
		}
		if (pFound == NULL)
			return;
		pFound->fWanted = TRUE;
		if (!pFound->fCollect && (pFound->dwLast == 0 || GetTickCount() - pFound->dwLast > PROBE_INTERVAL))
		{
			EnterCriticalSection(&csBuffer);
			pFound->fInPES = FALSE;
			pFound->nLength = pFound->nWithoutFrame = 0;
			pFound->fCollect = TRUE;
			pFound->dwLast = GetTickCount();
			LeaveCriticalSection(&csBuffer);
		}
	}
}

static int FindES(int nPMTIndex, int nPID)
{
	int i;

	for (i = 0; i < MAX_ESLIST_ENTRIES && v->pat.pmt[nPMTIndex].es[i].nESPID != 0; i++)
	{
		if (v->pat.pmt[nPMTIndex].es[i].nESPID == nPID)
			return i;
	}
	return -1;
}

// The track that is played when the user has chosen nothing else
static int FirstAudio(int nPMTIndex)
{
	int i;

	for (i = 0; i < MAX_ESLIST_ENTRIES && v->pat.pmt[nPMTIndex].es[i].nESPID != 0; i++)
	{
		if (IsAudio(nPMTIndex, i))
			return i;
	}
	return -1;
}

static const char * GetChannelLayout(int nChannels)
{
	return nChannels == 1 ? "mono" : nChannels == 2 ? "stereo" : nChannels == 4 ? "4.0" : nChannels == 6 ? "5.1" : "7.1";
}

// The sound of the selected program. FALSE if it isn't known yet what it is
static BOOL GetSound(int nPMTIndex, LIVESOUND * pSound)
{
	SOUNDCHOICE * pChoice = &choice[nPMTIndex];
	int nES, nKind, nConfiguration, nProgram, nFirst, nCount, i;

	memset(pSound, 0, sizeof(LIVESOUND));
	if (pChoice->nPairs > 1)
	{
		for (i = 0; i < pChoice->nPairs; i++)
		{
			nES = FindES(nPMTIndex, pChoice->nPairPID[i]);
			if (nES == -1 || !IsPair(&v->pat.pmt[nPMTIndex].es[nES]))
				break;
			CopyStream(&pSound->stream[i], nPMTIndex, nES);
		}
		if (i == pChoice->nPairs)
		{
			pSound->nStreams = i;
			// Six channels are 5.1 for the player anyway. The last pair of 7.1 is the one in the back
			if (i == 2)
				lstrcpy(pSound->szFilter, "pan=5.1|c0=c0|c1=c1|c2=c2|c3=c3");
			else if (i == 4)
				lstrcpy(pSound->szFilter, "pan=7.1|c0=c0|c1=c1|c2=c2|c3=c3|c4=c6|c5=c7|c6=c4|c7=c5");
			return TRUE;
		}
		memset(pSound, 0, sizeof(LIVESOUND));
	}

	nES = pChoice->nPID ? FindES(nPMTIndex, pChoice->nPID) : -1;
	if (nES == -1 || !IsAudio(nPMTIndex, nES))
		nES = FirstAudio(nPMTIndex);
	if (nES == -1)
		return TRUE;
	CopyStream(&pSound->stream[0], nPMTIndex, nES);
	pSound->nStreams = 1;
	if (!Is302M(&v->pat.pmt[nPMTIndex].es[nES]))
		return TRUE;
	if (!GetProbe(pSound->stream[0].nPID, &nKind, &nConfiguration))
		return FALSE;
	pSound->f302M = KnowsDolbyE();
	if (nKind != LIVEAUDIO_DOLBY_E)
		return TRUE;
	if (!pSound->f302M)
	{
		memset(pSound, 0, sizeof(LIVESOUND));
		return TRUE;
	}
	nProgram = pChoice->nProgram < LiveAudio_DolbyEPrograms(nConfiguration) ? pChoice->nProgram : 0;
	if (LiveAudio_DolbyEPrograms(nConfiguration) > 1 && LiveAudio_DolbyEProgram(nConfiguration, nProgram, &nFirst, &nCount))
	{
		wsprintf(pSound->szFilter, "pan=%s", GetChannelLayout(nCount));
		for (i = 0; i < nCount; i++)
			wsprintf(pSound->szFilter + lstrlen(pSound->szFilter), "|c%d=c%d", i, nFirst + i);
	}
	return TRUE;
}

static void AddWanted(WANTED * pWanted, int * pnWanted, int nPMTIndex, int nES)
{
	WANTED * w;
	int i;

	for (i = 0; i < *pnWanted; i++)
	{
		if (pWanted[i].nPMTIndex == nPMTIndex && pWanted[i].video.nPID == v->pat.pmt[nPMTIndex].es[nES].nESPID)
			return;
	}
	if (*pnWanted == MAX_PLAYERS)
		return;
	w = &pWanted[(*pnWanted)++];
	memset(w, 0, sizeof(WANTED));
	w->nPMTIndex = nPMTIndex;
	CopyStream(&w->video, nPMTIndex, nES);
}

// All that should be played, the selected program first
static int GetWanted(WANTED * pWanted)
{
	int nWanted = 0;
	int i;

	for (i = 0; i < MAX_PROBES; i++)
		probe[i].fWanted = FALSE;
	EnterCriticalSection(&csSelection);
	if (v->fLiveVideo && !v->fIPDVBMode)
	{
		if (nSelectedPMTIndex != -1)
		{
			int nVideo = -1;

			for (i = 0; i < MAX_ESLIST_ENTRIES && v->pat.pmt[nSelectedPMTIndex].es[i].nESPID != 0; i++)
			{
				PESLIST pES = &v->pat.pmt[nSelectedPMTIndex].es[i];

				if (IsVideoType(pES->nStreamType) && (nVideo == -1 || pES->nESPID == nSelectedPID))
					nVideo = i;
			}
			if (nVideo != -1)
			{
				AddWanted(pWanted, &nWanted, nSelectedPMTIndex, nVideo);
				WantProbes(nSelectedPMTIndex);
				if (v->fLiveVideoSound)
					pWanted[0].fWait = !GetSound(nSelectedPMTIndex, &pWanted[0].sound);
			}
		}
		for (i = 0; i < nPlaces && v->fLiveVideoAll; i++)
		{
			int nES = FindES(place[i].nPMTIndex, place[i].nPID);

			if (nES != -1 && IsVideoType(v->pat.pmt[place[i].nPMTIndex].es[nES].nStreamType))
			{
				AddWanted(pWanted, &nWanted, place[i].nPMTIndex, nES);
				WantProbes(place[i].nPMTIndex);	// for the menu
			}
		}
	}
	LeaveCriticalSection(&csSelection);
	for (i = 0; i < MAX_PROBES; i++)
	{
		if (probe[i].nPID && !probe[i].fWanted)
		{
			EnterCriticalSection(&csBuffer);
			probe[i].nPID = 0;
			SetTaps();
			LeaveCriticalSection(&csBuffer);
		}
	}
	return nWanted;
}

/////////////////////////////////////////////////////////////////////////////
// The windows

// Only windows with video are in front of it
static BOOL IsInFront(HWND hWnd)
{
	while ((hWnd = GetWindow(hWnd, GW_HWNDPREV)) != NULL)
	{
		int i;

		for (i = 0; i < MAX_PLAYERS && player[i].hWnd != hWnd; i++)
			;
		if (i == MAX_PLAYERS)
			return FALSE;
	}
	return TRUE;
}

static PLACE * FindPlace(LIVEPLAYER * p)
{
	int i;

	for (i = 0; i < nPlaces; i++)
	{
		if (place[i].nPMTIndex == p->nPMTIndex && place[i].nPID == p->video.nPID)
			return &place[i];
	}
	return NULL;
}

static void ShowVideo()
{
	int nNextFree = 0;
	int i;

	EnterCriticalSection(&csSelection);
	for (i = 0; i < MAX_PLAYERS; i++)
	{
		LIVEPLAYER * p = &player[i];
		PLACE * pPlace;
		RECT rc;

		if (p->hWnd == NULL)
			continue;
		p->fPlaced = FALSE;
		pPlace = p->fUsed ? FindPlace(p) : NULL;
		if (pPlace != NULL)
		{
			lstrcpyn(p->szLabel, pPlace->szLabel, sizeof(p->szLabel));
			if (pPlace->fThumbnail)
			{
				p->rc = pPlace->rc;
				p->fPlaced = TRUE;
			}
			else if (p->hProcess != NULL && nNextFree < nFree)
			{
				p->rc = rcFree[nNextFree++];
				p->fPlaced = TRUE;
			}
		}
		if (p->hProcess == NULL || p->nPictureTicks < 2 || !p->fPlaced)
		{
			if (IsWindowVisible(p->hWnd))
				ShowWindow(p->hWnd, SW_HIDE);
			continue;
		}
		GetWindowRect(p->hWnd, &rc);
		MapWindowPoints(NULL, v->hDlgSIParser, (POINT *)&rc, 2);
		// The dialog brings its frame to the front when it's resized, which would cover the video
		if (!IsWindowVisible(p->hWnd) || !EqualRect(&rc, &p->rc) || !IsInFront(p->hWnd))
			SetWindowPos(p->hWnd, HWND_TOP, p->rc.left, p->rc.top, p->rc.right - p->rc.left, p->rc.bottom - p->rc.top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
	}
	LeaveCriticalSection(&csSelection);
}

// Videos without a thumbnail, as the decoder for these doesn't know all formats
static void AddWithoutThumbnail()
{
	int nPMTIndex, i;

	EnterCriticalSection(&csSelection);
	for (i = nPlaces - 1; i >= 0 && !place[i].fThumbnail; i--)
		nPlaces--;
	if (GetTickCount() - dwNewMux > 1000)
	{
		for (nPMTIndex = 0; nPMTIndex < MAX_PAT_ENTRIES && v->pat.pmt[nPMTIndex].nPMTPID != 0; nPMTIndex++)
		{
			for (i = 0; i < MAX_ESLIST_ENTRIES && v->pat.pmt[nPMTIndex].es[i].nESPID != 0; i++)
			{
				PESLIST pES = &v->pat.pmt[nPMTIndex].es[i];

				if (!IsVideoType(pES->nStreamType) || pES->pRGBVideoFrame != NULL || nPlaces == MAX_PLACES)
					continue;
				place[nPlaces].nPMTIndex = nPMTIndex;
				place[nPlaces].nPID = pES->nESPID;
				place[nPlaces].fThumbnail = FALSE;
				GetThumbnailLabel(nPMTIndex, place[nPlaces].szLabel);
				nPlaces++;
			}
		}
	}
	LeaveCriticalSection(&csSelection);
}

// Compares what should be played with what is. By timer and after changes
static void Check()
{
	static WANTED wanted[MAX_PLAYERS];
	BOOL fStop[MAX_PLAYERS] = {0};
	int nWanted, nStarts = 0, nWithoutThumbnail = 0;
	int i, j;

	if (v->fLiveVideo && v->fLiveVideoAll)
		AddWithoutThumbnail();
	nWanted = GetWanted(wanted);

	for (i = 0; i < MAX_PLAYERS; i++)
	{
		LIVEPLAYER * p = &player[i];

		if (!p->fUsed)
			continue;
		if (p->fMixUnsupported)
		{
			// Can't be put together: the first pair alone
			p->fMixUnsupported = FALSE;
			choice[p->nPMTIndex].nPairs = 0;
			choice[p->nPMTIndex].nPID = p->sound.stream[0].nPID;
		}
		for (j = 0; j < nWanted; j++)
		{
			if (wanted[j].nPMTIndex == p->nPMTIndex && memcmp(&wanted[j].video, &p->video, sizeof(p->video)) == 0)
				break;
		}
		if (j == nWanted)
		{
			fStop[i] = TRUE;
			p->fUsed = FALSE;
			continue;
		}
		wanted[j].fDone = TRUE;
		if (!wanted[j].fWait && memcmp(&wanted[j].sound, &p->sound, sizeof(p->sound)))
			fStop[i] = TRUE;
	}
	// First all at once and then wait for each, that's quicker
	for (i = 0; i < MAX_PLAYERS; i++)
	{
		if (fStop[i] && player[i].hProcess != NULL)
		{
			player[i].fStopWriter = TRUE;
			ShowWindow(player[i].hWnd, SW_HIDE);
			TerminateProcess(player[i].hProcess, 0);
		}
	}
	for (i = 0; i < MAX_PLAYERS; i++)
	{
		if (!fStop[i])
			continue;
		Disarm(&player[i]);
		for (j = 0; j < nWanted && player[i].fUsed; j++)
		{
			if (wanted[j].nPMTIndex == player[i].nPMTIndex && wanted[j].video.nPID == player[i].video.nPID)
				memcpy(&player[i].sound, &wanted[j].sound, sizeof(player[i].sound));
		}
	}
	for (j = 0; j < nWanted; j++)
	{
		if (wanted[j].fDone || wanted[j].fWait)
			continue;
		for (i = 0; i < MAX_PLAYERS && player[i].fUsed; i++)
			;
		if (i == MAX_PLAYERS)
			break;
		// Disabled, so that clicks on the video go to the dialog like those on the thumbnails
		if (player[i].hWnd == NULL)
			player[i].hWnd = CreateWindowEx(WS_EX_NOPARENTNOTIFY, "TSReaderLiveVideo", "", WS_CHILD | WS_DISABLED | WS_CLIPSIBLINGS | WS_CLIPCHILDREN,
				                            0, 0, 16, 16, v->hDlgSIParser, NULL, v->hInstance, NULL);
		if (player[i].hWnd == NULL)
			break;
		player[i].nPMTIndex = wanted[j].nPMTIndex;
		memcpy(&player[i].video, &wanted[j].video, sizeof(player[i].video));
		memcpy(&player[i].sound, &wanted[j].sound, sizeof(player[i].sound));
		player[i].nErrors = 0;
		player[i].szLabel[0] = '\0';
		player[i].fUsed = TRUE;
	}

	for (i = 0; i < MAX_PLAYERS; i++)
	{
		LIVEPLAYER * p = &player[i];
		PLACE * pPlace;
		BOOL fSelected;

		if (!p->fUsed || p->nErrors >= MAX_PLAYER_ERRORS)
			continue;
		if (!p->fArmed)
			Arm(p);
		pPlace = FindPlace(p);
		fSelected = p->nPMTIndex == nSelectedPMTIndex;
		if (pPlace != NULL && !pPlace->fThumbnail && p->hProcess != NULL)
			nWithoutThumbnail++;
		if (p->hProcess == NULL)
		{
			if (!p->fStarted || p->nClearPackets < CLEAR_PACKETS || nStarts == MAX_STARTS)
				continue;
			if (!fSelected && pPlace != NULL && !pPlace->fThumbnail && nWithoutThumbnail >= nFree)
				continue;				// there would be no place for it
			if (pPlace != NULL)
				lstrcpyn(p->szLabel, pPlace->szLabel, sizeof(p->szLabel));
			else
				GetThumbnailLabel(p->nPMTIndex, p->szLabel);
			nStarts++;
			if (!StartPlayerProcess(p))
			{
				p->nErrors = MAX_PLAYER_ERRORS;
				Disarm(p);
			}
		}
		else if (WaitForSingleObject(p->hProcess, 0) == WAIT_OBJECT_0)
		{
			OutputDebugString("TSReader: a live video player has ended by itself\n");
			p->nErrors++;
			Disarm(p);
		}
		else if (GetTickCount() - p->dwLastClear > NO_DATA_TIME)
			Disarm(p);					// scrambled or no signal: the next check waits for the first packet again
		else if (GetWindow(p->hWnd, GW_CHILD) != NULL)
		{
			if (p->nPictureTicks < 40)
				p->nPictureTicks++;
			if (p->nPictureTicks == 40)
				p->nErrors = 0;			// it has worked for ten seconds
		}
	}
	ShowVideo();
	if (nWanted == 0 && !(v->fLiveVideo && v->fLiveVideoAll) && fTimer)
	{
		KillTimer(hWndControl, 1);
		fTimer = FALSE;
	}
}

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

static LRESULT CALLBACK ControlWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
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
		wc.lpfnWndProc = DefWindowProc;
		wc.hInstance = v->hInstance;
		wc.hbrBackground = GetStockObject(BLACK_BRUSH);
		wc.lpszClassName = "TSReaderLiveVideo";
		RegisterClass(&wc);
		wc.lpfnWndProc = ControlWndProc;
		wc.lpszClassName = "TSReaderLiveControl";
		RegisterClass(&wc);
		fInitialised = TRUE;
	}
	if (hWndControl == NULL && v->hDlgSIParser != NULL)
		hWndControl = CreateWindow("TSReaderLiveControl", "", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, v->hInstance, NULL);
	return hWndControl != NULL;
}

static void StartTimer()
{
	if (!fTimer && v->fLiveVideo)
		fTimer = SetTimer(hWndControl, 1, CHECK_INTERVAL, NULL) != 0;
}

static void ForgetErrors()
{
	int i;

	for (i = 0; i < MAX_PLAYERS; i++)
		player[i].nErrors = 0;
}

void LiveVideo_Select(int nPMTIndex, int nPID)
{
	int nES;

	if (!Initialise())
		return;
	EnterCriticalSection(&csSelection);
	nSelectedPMTIndex = nPMTIndex;
	nSelectedPID = nPID;
	nES = nPID ? FindES(nPMTIndex, nPID) : -1;
	if (nES != -1 && IsAudio(nPMTIndex, nES))
	{
		memset(&choice[nPMTIndex], 0, sizeof(SOUNDCHOICE));
		choice[nPMTIndex].nPID = nPID;
	}
	LeaveCriticalSection(&csSelection);
	fScrollToThumbnail = TRUE;
	ForgetErrors();
	if (v->fLiveVideo)
	{
		Check();
		StartTimer();
	}
}

void LiveVideo_NewMux()
{
	if (!fInitialised)
		return;
	EnterCriticalSection(&csSelection);
	nSelectedPMTIndex = -1;
	nPlaces = 0;
	memset(choice, 0, sizeof(choice));
	nMux++;
	dwNewMux = GetTickCount();
	LeaveCriticalSection(&csSelection);
	EnterCriticalSection(&csBuffer);
	memset(probe, 0, sizeof(probe));
	memset((void *)bTap, 0, sizeof(bTap));
	LeaveCriticalSection(&csBuffer);
	PostMessage(hWndControl, WM_TIMER, 1, 0);
}

void LiveVideo_BeginLayout()
{
	if (v->fLiveVideo && v->fLiveVideoAll && Initialise())
		StartTimer();
	nPlaces = 0;
}

void LiveVideo_Thumbnail(int nPMTIndex, int nESIndex, const RECT * prc, char * szLabel)
{
	if (!v->fLiveVideo || !fInitialised || prc->right <= prc->left || prc->bottom <= prc->top)
		return;
	EnterCriticalSection(&csSelection);
	if (nPlaces < MAX_PLACES && GetTickCount() - dwNewMux > 1000)
	{
		place[nPlaces].nPMTIndex = nPMTIndex;
		place[nPlaces].nPID = v->pat.pmt[nPMTIndex].es[nESIndex].nESPID;
		place[nPlaces].fThumbnail = TRUE;
		place[nPlaces].rc = *prc;
		lstrcpyn(place[nPlaces].szLabel, szLabel, sizeof(place[nPlaces].szLabel));
		nPlaces++;
	}
	LeaveCriticalSection(&csSelection);
}

// x, y: the next place in the area of the thumbnails, nRowHeight: of the thumbnails in the row at y
void LiveVideo_EndLayout(int x, int y, int nRowHeight, BOOL fOutOfRoom)
{
	int nSourceHeight = 1080, nWidth, nHeight, xArea, yArea, nAreaWidth, nAreaHeight;
	BOOL fSelectedPlaced = FALSE;
	int i;

	if (hWndControl == NULL || !v->fLiveVideo)
		return;
	for (i = 0; i < nPlaces; i++)
	{
		if (place[i].nPMTIndex == nSelectedPMTIndex)
			fSelectedPlaced = TRUE;
	}
	if (!fSelectedPlaced && fScrollToThumbnail)
		PostMessage(hWndControl, WM_SCROLLTOTHUMBNAIL, 0, 0);
	fScrollToThumbnail = FALSE;

	// What is left has room for videos without a thumbnail
	GetNewThumbnailSize(&nSourceHeight, 1920, &nHeight, &nWidth, -1);
	GetVideoArea(&xArea, &yArea, &nAreaWidth, &nAreaHeight);
	if (nWidth > nAreaWidth)
	{
		nHeight = nHeight * nAreaWidth / nWidth;
		nWidth = nAreaWidth;
	}
	nFree = 0;
	while (!fOutOfRoom && nFree < MAX_PLAYERS)
	{
		if (v->fThumbnailsRightToLeft && x > 0 && x + nWidth > nAreaWidth)
		{
			x = 0;
			y += nRowHeight + 1;
			nRowHeight = 0;
		}
		else if (!v->fThumbnailsRightToLeft && y > 0 && y + nHeight > nAreaHeight)
		{
			y = 0;
			x += nWidth + 3;
		}
		if ((x > 0 && x + nWidth > nAreaWidth) || (y > 0 && y + nHeight > nAreaHeight))
			break;
		SetRect(&rcFree[nFree++], xArea + x, yArea + y, xArea + x + nWidth, yArea + y + nHeight);
		if (v->fThumbnailsRightToLeft)
		{
			x += nWidth + 3;
			nRowHeight = max(nRowHeight, nHeight);
		}
		else
			y += nHeight + 1;
	}
	AddWithoutThumbnail();
	ShowVideo();
}

// The controls of the dialog have been moved
void LiveVideo_Resized()
{
	if (hWndControl != NULL)
		ShowVideo();
}

void LiveVideo_ExcludeClip(HDC hDC)
{
	int i;

	for (i = 0; i < MAX_PLAYERS; i++)
	{
		if (player[i].hWnd != NULL && IsWindowVisible(player[i].hWnd))
			ExcludeClipRect(hDC, player[i].rc.left, player[i].rc.top, player[i].rc.right, player[i].rc.bottom);
	}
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
		ForgetErrors();
		fScrollToThumbnail = TRUE;
		Check();
		StartTimer();
		UpdateVideoPix(v->hDlgSIParser);
	}
	return TRUE;
}

void LiveVideo_Close()
{
	int i;

	if (hWndControl == NULL)
		return;
	KillTimer(hWndControl, 1);
	fTimer = FALSE;
	EnterCriticalSection(&csSelection);
	nSelectedPMTIndex = -1;
	nPlaces = 0;
	LeaveCriticalSection(&csSelection);
	for (i = 0; i < MAX_PLAYERS; i++)
	{
		if (player[i].hProcess != NULL)
			TerminateProcess(player[i].hProcess, 0);
	}
	for (i = 0; i < MAX_PLAYERS; i++)
	{
		Disarm(&player[i]);
		if (player[i].hWnd != NULL)
			DestroyWindow(player[i].hWnd);
		player[i].hWnd = NULL;
		player[i].fUsed = FALSE;
	}
	DestroyWindow(hWndControl);
	hWndControl = NULL;
}

/////////////////////////////////////////////////////////////////////////////
// The menu for the sound

#define MENU_SOUND 1
#define MENU_PLAY_PAIRS 2
#define MENU_FIRST_PAIRS 3
#define MENU_PAIRS_NOW 4
#define MENU_PAIR 100					// + index of the elementary stream
#define MENU_TRACK 1000					// + index of the elementary stream * 8 + program of Dolby E

// The program of the live video at a position in the SI window, -1 if there's none
int LiveVideo_FindAt(int x, int y)
{
	POINT pt = {x, y};
	int i;

	for (i = 0; i < MAX_PLAYERS && v->fLiveVideo; i++)
	{
		if (player[i].fUsed && player[i].fPlaced && PtInRect(&player[i].rc, pt))
			return player[i].nPMTIndex;
	}
	return -1;
}

static const char * GetFormatName(int nPMTIndex, int nES)
{
	switch (v->pat.pmt[nPMTIndex].es[nES].nStreamType)
	{
	case 0x03:
	case 0x04:
		return "MPEG audio";
	case 0x0f:
	case 0x11:
		return "AAC";
	case 0x81:
		return Is302M(&v->pat.pmt[nPMTIndex].es[nES]) ? "PCM" : "Dolby Digital";
	case 0x87:
		return "Dolby Digital Plus";
	}
	if (Is302M(&v->pat.pmt[nPMTIndex].es[nES]))
		return "PCM";
	if (IsEAC3AudioStream(nPMTIndex, nES))
		return "Dolby Digital Plus";
	return IsAC3AudioStream(nPMTIndex, nES) ? "Dolby Digital" : "DTS";
}

static const char * szRole[] = {"front", "center + LFE", "surround", "back"};

// With a space in front of it, or empty
static void GetLanguage(char * szLanguage, int nPMTIndex, int nES)
{
	PESLIST pES = &v->pat.pmt[nPMTIndex].es[nES];
	int nOffset = 0;

	szLanguage[0] = '\0';
	while (pES->pDescriptors != NULL && nOffset + 5 <= pES->nDescriptorsLength)
	{
		if (pES->pDescriptors[nOffset] == 0x0a && pES->pDescriptors[nOffset + 1] >= 3)
		{
			wsprintf(szLanguage, " %.3s", pES->pDescriptors + nOffset + 2);
			return;
		}
		nOffset += 2 + pES->pDescriptors[nOffset + 1];
	}
}

static BOOL SamePairs(const SOUNDCHOICE * pChoice, const SOUNDCHOICE * pOther)
{
	return pChoice->nPairs == pOther->nPairs && memcmp(pChoice->nPairPID, pOther->nPairPID, pChoice->nPairs * sizeof(int)) == 0;
}

// The pairs of a program, those in pChoice checked in the order in which the user has chosen them
static HMENU MakePairMenu(int nPMTIndex, const SOUNDCHOICE * pChoice)
{
	HMENU hMenu = CreatePopupMenu();
	char szText[128];
	int i, j;

	AppendMenu(hMenu, MF_STRING | MF_GRAYED, 0, "Check the pairs in this order: front, center + LFE, surround");
	AppendMenu(hMenu, MF_SEPARATOR, 0, NULL);
	for (i = 0; i < MAX_ESLIST_ENTRIES && v->pat.pmt[nPMTIndex].es[i].nESPID != 0; i++)
	{
		char szLanguage[8];

		if (!IsPair(&v->pat.pmt[nPMTIndex].es[i]))
			continue;
		GetLanguage(szLanguage, nPMTIndex, i);
		for (j = 0; j < pChoice->nPairs && pChoice->nPairPID[j] != v->pat.pmt[nPMTIndex].es[i].nESPID; j++)
			;
		_snprintf(szText, sizeof(szText) - 1, "PID %d%s%s%s", v->pat.pmt[nPMTIndex].es[i].nESPID, szLanguage,
			      j < pChoice->nPairs ? ": " : "", j < pChoice->nPairs ? szRole[j] : "");
		szText[sizeof(szText) - 1] = '\0';
		AppendMenu(hMenu, MF_STRING | (j < pChoice->nPairs ? MF_CHECKED : 0) | (j == pChoice->nPairs && j == MAX_LIVE_PAIRS ? MF_GRAYED : 0), MENU_PAIR + i, szText);
	}
	AppendMenu(hMenu, MF_SEPARATOR, 0, NULL);
	AppendMenu(hMenu, MF_STRING | (pChoice->nPairs < 2 ? MF_GRAYED : 0), MENU_PLAY_PAIRS, "Play the checked pairs together");
	return hMenu;
}

// The first three pairs, for 5.1
static BOOL GetFirstPairs(int nPMTIndex, SOUNDCHOICE * pChoice)
{
	int i;

	memset(pChoice, 0, sizeof(SOUNDCHOICE));
	for (i = 0; i < MAX_ESLIST_ENTRIES && v->pat.pmt[nPMTIndex].es[i].nESPID != 0 && pChoice->nPairs < 3; i++)
	{
		if (IsPair(&v->pat.pmt[nPMTIndex].es[i]))
			pChoice->nPairPID[pChoice->nPairs++] = v->pat.pmt[nPMTIndex].es[i].nESPID;
	}
	return pChoice->nPairs == 3;
}

static void AppendPairs(char * szText, const SOUNDCHOICE * pChoice)
{
	int i;

	for (i = 0; i < pChoice->nPairs; i++)
		wsprintf(szText + lstrlen(szText), "%s%d", i ? " + " : "", pChoice->nPairPID[i]);
}

static void AddTracks(HMENU hMenu, int nPMTIndex)
{
	SOUNDCHOICE * pChoice = &choice[nPMTIndex];
	SOUNDCHOICE first;
	char szText[256];
	int nPairs = 0, nTracks = 0, nCurrent, i, j;

	AppendMenu(hMenu, MF_STRING | (v->fLiveVideoSound ? MF_CHECKED : 0), MENU_SOUND, "Live video with sound");
	AppendMenu(hMenu, MF_SEPARATOR, 0, NULL);
	nCurrent = pChoice->nPID ? FindES(nPMTIndex, pChoice->nPID) : -1;
	if (nCurrent == -1 || !IsAudio(nPMTIndex, nCurrent))
		nCurrent = FirstAudio(nPMTIndex);
	for (i = 0; i < MAX_ESLIST_ENTRIES && v->pat.pmt[nPMTIndex].es[i].nESPID != 0; i++)
	{
		PESLIST pES = &v->pat.pmt[nPMTIndex].es[i];
		int nKind = LIVEAUDIO_UNKNOWN, nConfiguration = -1, nPrograms;
		char szLanguage[8];

		if (!IsAudio(nPMTIndex, i))
			continue;
		nTracks++;
		if (IsPair(pES))
			nPairs++;
		if (Is302M(pES))
			GetProbe(pES->nESPID, &nKind, &nConfiguration);
		nPrograms = nKind == LIVEAUDIO_DOLBY_E ? LiveAudio_DolbyEPrograms(nConfiguration) : 0;
		GetLanguage(szLanguage, nPMTIndex, i);
		for (j = 0; j < max(1, nPrograms); j++)
		{
			BOOL fCurrent = pChoice->nPairs < 2 && i == nCurrent && j == (pChoice->nProgram < nPrograms ? pChoice->nProgram : 0);
			int nFirst, nCount;

			_snprintf(szText, sizeof(szText) - 1, "PID %d%s: %s", pES->nESPID, szLanguage,
				      nKind == LIVEAUDIO_DOLBY_E ? "Dolby E" : GetFormatName(nPMTIndex, i));
			szText[200] = '\0';
			if (nKind == LIVEAUDIO_DOLBY_E && !KnowsDolbyE())
				lstrcat(szText, " (needs a newer mpv)");
			else if (LiveAudio_DolbyEProgram(nConfiguration, j, &nFirst, &nCount))
			{
				if (nPrograms > 1)
					wsprintf(szText + lstrlen(szText), " program %d", j + 1);
				wsprintf(szText + lstrlen(szText), ", %s", GetChannelLayout(nCount));
			}
			AppendMenu(hMenu, MF_STRING, MENU_TRACK + i * 8 + j, szText);
			if (fCurrent)
				CheckMenuRadioItem(hMenu, MENU_TRACK + i * 8 + j, MENU_TRACK + i * 8 + j, MENU_TRACK + i * 8 + j, MF_BYCOMMAND);
		}
	}
	if (nTracks == 0)
		AppendMenu(hMenu, MF_STRING | MF_GRAYED, 0, "No audio track");
	if (nPairs > 1)
	{
		BOOL fFirst = GetFirstPairs(nPMTIndex, &first);

		AppendMenu(hMenu, MF_SEPARATOR, 0, NULL);
		if (pChoice->nPairs > 1 && !(fFirst && SamePairs(pChoice, &first)))
		{
			lstrcpy(szText, "Together: PIDs ");
			AppendPairs(szText, pChoice);
			AppendMenu(hMenu, MF_STRING, MENU_PAIRS_NOW, szText);
			CheckMenuRadioItem(hMenu, MENU_PAIRS_NOW, MENU_PAIRS_NOW, MENU_PAIRS_NOW, MF_BYCOMMAND);
		}
		if (fFirst)
		{
			lstrcpy(szText, "5.1 from PIDs ");
			AppendPairs(szText, &first);
			AppendMenu(hMenu, MF_STRING, MENU_FIRST_PAIRS, szText);
			if (SamePairs(pChoice, &first))
				CheckMenuRadioItem(hMenu, MENU_FIRST_PAIRS, MENU_FIRST_PAIRS, MENU_FIRST_PAIRS, MF_BYCOMMAND);
		}
		AppendMenu(hMenu, MF_POPUP, (UINT_PTR)MakePairMenu(nPMTIndex, pChoice), "Combine pairs to surround sound");
	}
}

static void ToggleSound()
{
	SendMessage(v->hWndMainWindow, WM_COMMAND, ID_SETTINGS_LIVEVIDEOSOUND, 0);
}

// Shows the menu for the live video of a program at a position on the screen. hMore: a popup menu whose items go to the
// end, or NULL. Returns one of these when it was chosen, or 0
int LiveVideo_Menu(HWND hWnd, int nPMTIndex, int x, int y, HMENU hMore)
{
	HMENU hMenu = CreatePopupMenu();
	SOUNDCHOICE newChoice;
	int nCommand, nMenuMux, i, j;
	BOOL fChanged = FALSE;

	EnterCriticalSection(&csSelection);
	nMenuMux = nMux;
	newChoice = choice[nPMTIndex];
	AddTracks(hMenu, nPMTIndex);
	LeaveCriticalSection(&csSelection);
	if (hMore != NULL)
	{
		AppendMenu(hMenu, MF_SEPARATOR, 0, NULL);
		for (i = 0; i < GetMenuItemCount(hMore); i++)
		{
			char szText[128] = {0};
			UINT uState = GetMenuState(hMore, i, MF_BYPOSITION);

			GetMenuString(hMore, i, szText, sizeof(szText), MF_BYPOSITION);
			AppendMenu(hMenu, uState & (MF_SEPARATOR | MF_CHECKED | MF_GRAYED), GetMenuItemID(hMore, i), szText);
		}
	}
	nCommand = TrackPopupMenu(hMenu, TPM_LEFTALIGN | TPM_LEFTBUTTON | TPM_RETURNCMD, x, y, 0, hWnd, NULL);
	DestroyMenu(hMenu);
	if (nCommand == 0 || nCommand >= MENU_TRACK + MAX_ESLIST_ENTRIES * 8)
		return nCommand;
	if (nCommand == MENU_SOUND)
	{
		ToggleSound();
		return 0;
	}
	if (nMenuMux != nMux)
		return 0;

	// Checking a pair closes a menu: it's shown again until the pairs are complete
	while (nCommand >= MENU_PAIR && nCommand < MENU_TRACK)
	{
		int nPID = v->pat.pmt[nPMTIndex].es[nCommand - MENU_PAIR].nESPID;

		for (i = 0; i < newChoice.nPairs && newChoice.nPairPID[i] != nPID; i++)
			;
		if (i < newChoice.nPairs)
		{
			newChoice.nPairs--;
			for (j = i; j < newChoice.nPairs; j++)
				newChoice.nPairPID[j] = newChoice.nPairPID[j + 1];
		}
		else if (newChoice.nPairs < MAX_LIVE_PAIRS)
			newChoice.nPairPID[newChoice.nPairs++] = nPID;
		fChanged = TRUE;
		EnterCriticalSection(&csSelection);
		hMenu = nMenuMux == nMux ? MakePairMenu(nPMTIndex, &newChoice) : NULL;
		LeaveCriticalSection(&csSelection);
		if (hMenu == NULL)
			return 0;
		nCommand = TrackPopupMenu(hMenu, TPM_LEFTALIGN | TPM_LEFTBUTTON | TPM_RETURNCMD, x, y, 0, hWnd, NULL);
		DestroyMenu(hMenu);
	}
	EnterCriticalSection(&csSelection);
	if (nMenuMux != nMux)
	{
		LeaveCriticalSection(&csSelection);
		return 0;
	}
	if (nCommand >= MENU_TRACK)
	{
		memset(&newChoice, 0, sizeof(newChoice));
		newChoice.nPID = v->pat.pmt[nPMTIndex].es[(nCommand - MENU_TRACK) / 8].nESPID;
		newChoice.nProgram = (nCommand - MENU_TRACK) % 8;
	}
	else if (nCommand == MENU_FIRST_PAIRS)
		GetFirstPairs(nPMTIndex, &newChoice);
	else if (nCommand == 0 && fChanged && newChoice.nPairs < 2)
	{
		if (newChoice.nPairs == 1)		// only one left: that's a track of its own
			newChoice.nPID = newChoice.nPairPID[0];
		newChoice.nPairs = 0;
	}
	choice[nPMTIndex] = newChoice;
	LeaveCriticalSection(&csSelection);

	if (!v->fLiveVideoSound)
		ToggleSound();
	if (nPMTIndex != nSelectedPMTIndex)	// like a click on its thumbnail
	{
		HWND hWndTree = GetDlgItem(v->hDlgSIParser, IDC_SI_TREE);

		TreeView_SelectItem(hWndTree, v->pat.pmt[nPMTIndex].hPMTTreeItem);
		TreeView_SelectSetFirstVisible(hWndTree, v->pat.pmt[nPMTIndex].hPMTTreeItem);
	}
	ForgetErrors();
	Check();
	return 0;
}
#endif PRO
