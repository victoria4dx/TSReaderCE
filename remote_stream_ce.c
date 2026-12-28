// remote_stream_ce.c - the selected program as a small stream for the app (TSReader CE)
//
// mpv is the encoder: it gets a transport stream with one video and one sound through its standard input and writes H.264 and
// AAC to its standard output. Every stream that is open has a player of its own.
//
// The parser thread only copies the packets to a ring, one thread writes them to the player (the feeder), another one takes
// what comes out of it (the reader) and puts it in a queue for the caller. The feeder and the reader may wait for the player, the
// parser and the caller never do. One thread for all streams (the control thread) decides what is played, starts and ends
// the players and notices when one hangs. Only this thread and those that call RemoteStream_Select() read the PMTs.
//
// In the original quality there's no encoder for the video: another feeder puts the packets into the queue as they are. Sound that the
// device can't play (Dolby E and others) goes through a player that only makes AAC of it. It keeps the time stamps, so both fit together.
//
// The player doesn't survive everything a transponder does, so it's often started again. What was measured with mpv 0.42:
// time stamps that go back, even by 0.3 s, or forward by 12 s: it stops reading for good and needs four processor cores for it.
// Forward by 5 s: no problem, like the overflow of the time stamps. Sound in the PMT that never comes: no output at all
#ifdef PRO
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include "TSReader.h"
#include "charset_257.h"
#include "live_video_ce.h"
#include "player_ce.h"
#include "TSReader_Remote/json_ce.h"
#include "remote_stream_ce.h"

extern PVARIABLES v;

void DecodeStreamType(int nStreamType, char * szStreamTypeEnglish, int nPMTIndex, int nESIndex);

#define MAX_SLOTS 8						// the open streams and those that are just being closed
#define MAX_TRACKS 32
#define RING_PACKETS 65536				// 12 MB: a second of the fastest video, several of the usual ones
#define WRITE_PACKETS 348				// for one write, about 64 KB
#define TABLE_INTERVAL 250				// packets between two PATs and PMTs
#define CHECK_INTERVAL 100				// ms
#define CLEAR_PACKETS 100				// one after the other make it clear: scrambled video has a clear packet now and then
#define QUEUE_TIME 1500					// ms of data for the caller
#define QUEUE_BYTES (4 * 1024 * 1024)
#define QUEUE_BYTES_ORIGINAL (16 * 1024 * 1024)
#define FORMAT_WAIT 3000				// ms to find the format of the video
#define FORMAT_BYTES 4096				// at the beginning of a picture, there it is
#define QUEUE_EVENTS 100
#define NO_DATA_TIME 2500				// ms without clear packets until the player is stopped
#define MESSAGE_TIME 1500				// ms without a player until the user is told why
#define MESSAGE_SOON 300				// the same when it's clear at once, a source may send in bursts
#define STOPPED_TIME 8000				// ms for the source to come back before it's called "no signal"
#define SELECT_TIME 3000				// ms for a program to be selected when it's back
#define SOUND_WAIT 700					// ms after the video until it starts without sound
#define SOUND_LOST 2000					// ms without sound until the video goes on alone
#define PROBE_WAIT 2000					// ms to find out what SMPTE 302M carries
#define PROBE_INTERVAL 1000
#define FIRST_OUTPUT_TIME 8000			// ms until a player that has never written anything is given up
#define OUTPUT_TIME 5000				// ms without output although pictures go in
#define BEHIND_TIME 2000				// ms the player may be behind the parser
#define MAX_BACK_REORDER 250			// ms: time stamps of pictures that are only there in the order of display
#define MAX_FORWARD 4000				// ms
#define MAX_GAP 9000					// ms, also when nothing was sent for that long
#define MAX_FAILURES 3					// starts one after the other
#define MAX_JUMPS 5
#define RETRY_TIME 15000				// ms after that
#define WORKED_TIME 10000				// ms until failures are forgotten
#define SOUND_RETRY_TIME 30000			// ms

#define TABLES_LENGTH (2 * 188)
#define TABLES_LENGTH_DIRECT (3 * 188)	// with the packet that marks the picture as one to begin with
#define VIDEO 0
#define SOUND 1

typedef struct tagQUALITY
{
	int nHeight;						// 0: no video. Never more than the original has
	int nVideoKbit, nSoundKbit;
	int nKeyFrames;						// pictures from one to the next: what is dropped for a slow connection ends with one
	BOOL fFields;						// interlaced video: a picture for each field, or for both together
} QUALITY;

static const QUALITY quality[] = {{1080, 6000, 128, 60, TRUE}, {720, 3000, 128, 60, TRUE}, {480, 1200, 96, 50, FALSE}, {360, 600, 64, 50, FALSE}, {0, 0, 128, 0, FALSE},
	{1080, 12000, 320, 60, TRUE}};	// the original, for what the device can't play

typedef struct tagTRACK
{
	int nPID;
	char szName[64];
	char szLanguage[8];
} TRACK;

typedef struct tagTRACKS
{
	int nTracks;
	TRACK track[MAX_TRACKS];
} TRACKS;

// What a stream should play. Everything that isn't used is 0, so that two of them can be compared
typedef struct tagPLAY
{
	int nProgram;						// 0: nothing
	int nMux;
	int nQuality;
	DWORD dwDecoders;					// only for the original quality
	LIVESTREAM stream[2];				// VIDEO and SOUND
	BOOL f302M;
} PLAY;

// One of the PIDs the parser thread collects
typedef struct tagTAP
{
	int nPID;							// 0: none
	int nClear;							// packets since the last scrambled one
	DWORD dwFirstClear, dwLastClear;
	BOOL fScrambled;					// there was one
	DWORD dwLastScrambled;
	volatile LONG nStarts;				// PES packets
} TAP;

// Data or an event for the caller
typedef struct tagNODE
{
	struct tagNODE * pNext;
	BYTE bType;
	BOOL fKey;							// begins with a key frame. A PAT and a PMT are in front of it, nTaken leaves them out
	DWORD dwTime;
	int nLength, nTaken;
	BYTE b[1];
} NODE;

typedef struct tagFORMAT
{
	int nChroma, nBits;					// 0: not known. 1: 4:2:0, 2: 4:2:2, 3: 4:4:4
	int nWidth, nHeight;
	double dAspect;
} FORMAT;

typedef struct tagLIST
{
	NODE * pFirst, * pLast;
} LIST;

typedef struct tagENCODER
{
	REMOTESTREAM * p;
	LIVESTREAM stream[2];				// nPID 0: without
	LIVESOUND sound;					// options of the player for it
	int nMain;							// VIDEO, or SOUND if there's no video
	BOOL fDirect;						// the packets of nMain go out as they are
	BOOL fConvert;						// there's a player. With fDirect only for the sound
	int nPMTPID;						// not used by the others
	int nProgram;
	char szName[512];					// UTF-8

	HANDLE hProcess, hInput, hOutput;	// our ends of the pipes
	HANDLE hThread[2];
	volatile BOOL fStop;
	DWORD dwStarted;

	// From the feeder
	volatile BOOL fJump;				// it has ended before a jump of the time stamps, the rest is for the next player
	volatile BOOL fBehind;				// it was too slow

	// From the reader
	volatile BOOL fOutput;				// anything at all
	volatile BOOL fBad;					// not a transport stream
	volatile BOOL fAnnounced;			// the event "start" is in the queue
	volatile DWORD dwLastOutput;
	volatile LONG nStartsAtOutput;		// what had come in by then
	volatile DWORD dwLastSound;			// with fDirect and fConvert

	// Only for the reader
	LIST pending;						// until the size of the pictures is known
	DWORD dwFirstOutput;
	int nOutputPMTPID, nOutputVideoPID;
	BYTE bTables[TABLES_LENGTH_DIRECT];	// the last PAT and PMT
	BYTE bHeader[2048];					// beginning of the first picture
	int nHeader;
	BOOL fInHeader;
	int nWidth, nHeight;
	double dAspect;
} ENCODER;

struct tagREMOTESTREAM
{
	// lockState
	BOOL fClosed;
	int nQuality, nAudioPID;
	DWORD dwDecoders;
	int nAudioProgram;					// the program the choice is for, -1: the next one that is selected
	int nWishes;						// changes with each one

	// Of the control thread
	PLAY play;
	int nSeenWishes, nSeenSelections;
	int nDifferent;						// checks in which the PMT looked different
	ENCODER * pEncoder;
	DWORD dwIdle;						// since when there's no player
	int nFailures, nJumps;
	DWORD dwLastFailure;
	BOOL fNoSound, fSoundRetried;		// the player may have failed because of it
	BOOL fShowAll;						// also pictures the decoder isn't sure about
	int nThreads;						// of the decoder

	// lockRing
	TAP tap[2];
	BOOL fArmed;
	BYTE * pRing;
	DWORD * pTimes;						// when each packet came
	int nFirst, nPackets;
	BOOL fSkipping;						// the ring was full
	SOUNDPROBE probe;

	// lockQueue
	SRWLOCK lockQueue;
	HANDLE hEvent;
	LIST queue;
	int nBytes, nEvents;
	int nMaxBytes;
	BOOL fWaitForKey;
	DWORD dwDropped;					// packets, for the test
	TRACKS tracks;
	char szWaiting[128];				// the last event was this one
};

// What is selected in the window
static SRWLOCK lockState = SRWLOCK_INIT;	// also held while a PMT is read, but then never for long: other threads wait for it
static int nSelectedPMTIndex = -1;
static int nSelectedProgram, nSelectedPID;
static char szSelectedName[512];
static int nSelections;					// changes with each one
static int nMux;
static BOOL fStopped;
static DWORD dwStopped;
static REMOTESTREAM * pSlot[MAX_SLOTS];
static volatile LONG nOpen;
static HANDLE hWake, hControlThread;

// For the parser thread
static SRWLOCK lockRing = SRWLOCK_INIT;
static volatile BYTE bTap[8192];		// how many streams want this PID
static volatile LONG nReceived;			// packets of any PID while a stream is open
static BOOL fReceiving;					// there were some lately

static void StartTest();

/////////////////////////////////////////////////////////////////////////////
// The queue for the caller

static void Append(LIST * pList, NODE * pNode)
{
	pNode->pNext = NULL;
	if (pList->pLast != NULL)
		pList->pLast->pNext = pNode;
	else
		pList->pFirst = pNode;
	pList->pLast = pNode;
}

static NODE * TakeFirst(LIST * pList)
{
	NODE * pNode = pList->pFirst;

	if (pNode != NULL)
	{
		pList->pFirst = pNode->pNext;
		if (pList->pFirst == NULL)
			pList->pLast = NULL;
	}
	return pNode;
}

static void FreeList(LIST * pList)
{
	NODE * pNode;

	while ((pNode = TakeFirst(pList)) != NULL)
		free(pNode);
}

// Inside lockQueue, like the next three. Drops the data in front of pUntil (NULL: all of it). The events stay
static void DropData(REMOTESTREAM * p, const NODE * pUntil)
{
	LIST kept = {0};
	NODE * pNode;

	while (p->queue.pFirst != pUntil && (pNode = TakeFirst(&p->queue)) != NULL)
	{
		if (pNode->bType == 'J')
		{
			Append(&kept, pNode);
			continue;
		}
		p->nBytes -= pNode->nLength - pNode->nTaken;
		p->dwDropped += (pNode->nLength - pNode->nTaken) / 188;
		free(pNode);
	}
	if (kept.pFirst != NULL)
	{
		kept.pLast->pNext = p->queue.pFirst;
		p->queue.pFirst = kept.pFirst;
		if (p->queue.pLast == NULL)
			p->queue.pLast = kept.pLast;
	}
}

static void AddData(REMOTESTREAM * p, NODE * pNode)
{
	NODE * pOldest, * pKey = NULL;

	if (p->fWaitForKey && !pNode->fKey)
	{
		p->dwDropped += pNode->nLength / 188;
		free(pNode);
		return;
	}
	if (p->fWaitForKey)
		pNode->nTaken = 0;				// the app may not have got the tables yet
	p->fWaitForKey = FALSE;
	Append(&p->queue, pNode);
	p->nBytes += pNode->nLength - pNode->nTaken;
	SetEvent(p->hEvent);

	for (pOldest = p->queue.pFirst; pOldest->bType != 'D'; pOldest = pOldest->pNext)
		;
	if (pNode->dwTime - pOldest->dwTime <= QUEUE_TIME && p->nBytes <= p->nMaxBytes)
		return;
	// The caller is too slow. It goes on with the last key frame there is, or with the next one that comes
	for (pNode = pOldest->pNext; pNode != NULL; pNode = pNode->pNext)
	{
		if (pNode->fKey)
			pKey = pNode;
	}
	DropData(p, pKey);
	if (pKey == NULL)
		p->fWaitForKey = TRUE;
	else
	{
		p->nBytes += pKey->nTaken;
		pKey->nTaken = 0;
	}
}

static void AddEvent(REMOTESTREAM * p, JSONWRITER * pWriter)
{
	int nLength;
	char * szText = JsonW_Detach(pWriter, &nLength);
	NODE * pNode = szText != NULL && nLength <= REMOTE_STREAM_FRAME ? calloc(1, sizeof(NODE) + nLength) : NULL;

	if (pNode != NULL)
	{
		pNode->bType = 'J';
		pNode->nLength = nLength;
		memcpy(pNode->b, szText, nLength);
		Append(&p->queue, pNode);
		p->nEvents++;
		SetEvent(p->hEvent);
	}
	free(szText);
}

static void BeginEvent(JSONWRITER * pWriter, const char * szState)
{
	JsonW_Init(pWriter, REMOTE_STREAM_FRAME);
	JsonW_Object(pWriter, NULL);
	JsonW_String(pWriter, "event", "stream");
	JsonW_String(pWriter, "state", szState);
}

static void AddTracksEvent(REMOTESTREAM * p, const ENCODER * e)
{
	JSONWRITER w;
	int i;

	BeginEvent(&w, "audio");
	JsonW_Int(&w, "audio", e->stream[SOUND].nPID);
	JsonW_Array(&w, "tracks");
	for (i = 0; i < p->tracks.nTracks; i++)
	{
		JsonW_Object(&w, NULL);
		JsonW_Int(&w, "pid", p->tracks.track[i].nPID);
		JsonW_String(&w, "name", p->tracks.track[i].szName);
		JsonW_String(&w, "language", p->tracks.track[i].szLanguage);
		JsonW_EndObject(&w);
	}
	JsonW_EndArray(&w);
	JsonW_EndObject(&w);
	AddEvent(p, &w);
}

// The caller gets it once, until something else has happened
static void Waiting(REMOTESTREAM * p, const char * szMessage)
{
	AcquireSRWLockExclusive(&p->lockQueue);
	if (strcmp(p->szWaiting, szMessage) != 0)
	{
		JSONWRITER w;

		lstrcpyn(p->szWaiting, szMessage, sizeof(p->szWaiting));
		BeginEvent(&w, "waiting");
		JsonW_String(&w, "message", szMessage);
		JsonW_EndObject(&w);
		AddEvent(p, &w);
	}
	ReleaseSRWLockExclusive(&p->lockQueue);
}

/////////////////////////////////////////////////////////////////////////////
// Parser thread

static void TakePacket(REMOTESTREAM * p, int nPID, const BYTE * pPacket)
{
	DWORD dwNow = GetTickCount();
	int nIndex = nPID == p->tap[VIDEO].nPID ? VIDEO : SOUND;
	TAP * t = &p->tap[nIndex];
	BOOL fStart = pPacket[1] & 0x40;
	int nPosition;

	if (t->nPID != nPID || pPacket[1] & 0x80)	// with errors: a wrong time stamp would stop the player
		return;
	if (pPacket[3] & 0xc0)				// still scrambled
	{
		t->nClear = 0;
		t->fScrambled = TRUE;
		t->dwLastScrambled = dwNow;
		return;
	}
	if (t->nClear++ == 0)
		t->dwFirstClear = dwNow;
	t->dwLastClear = dwNow;
	if (fStart)
		t->nStarts++;
	if (nIndex == SOUND && p->probe.nPID)
		LiveVideo_ProbePacket(&p->probe, pPacket);

	if (p->fSkipping && p->nPackets < RING_PACKETS / 4 && fStart && (nIndex == VIDEO || p->tap[VIDEO].nPID == 0))
		p->fSkipping = FALSE;
	if (p->nPackets == RING_PACKETS)
	{
		if (p->pEncoder == NULL)		// the newest packets are the useful ones
			p->nPackets = 0;
		else
			p->fSkipping = TRUE;
	}
	if (p->fSkipping)
		return;
	nPosition = (p->nFirst + p->nPackets++) % RING_PACKETS;
	memcpy(p->pRing + nPosition * 188, pPacket, 188);
	p->pTimes[nPosition] = dwNow;
}

void RemoteStream_Packet(int nPID, const BYTE * pPacket)
{
	int i;

	if (nOpen == 0)
		return;
	nReceived++;
	if (nPID < 0 || nPID >= sizeof(bTap) || bTap[nPID] == 0)
		return;
	AcquireSRWLockExclusive(&lockRing);
	for (i = 0; i < MAX_SLOTS; i++)
	{
		if (pSlot[i] != NULL && pSlot[i]->fArmed)
			TakePacket(pSlot[i], nPID, pPacket);
	}
	ReleaseSRWLockExclusive(&lockRing);
}

/////////////////////////////////////////////////////////////////////////////
// The feeder

typedef struct tagCLOCK
{
	BOOL fValid, fDecodingTimes;
	__int64 nTime;						// of the last PES packet, in 90 kHz
	DWORD dwArrived;
} CLOCK;

static __int64 GetTimeStamp(const BYTE * p)
{
	return (__int64)(p[0] >> 1 & 7) << 30 | p[1] << 22 | (p[2] >> 1) << 15 | p[3] << 7 | p[4] >> 1;
}

// Whether the time stamps of a stream go on in a way the player can't take
static BOOL IsJump(CLOCK * c, const BYTE * pPacket, DWORD dwArrived)
{
	int nStart = 4 + (pPacket[3] & 0x20 ? 1 + pPacket[4] : 0);
	const BYTE * p = pPacket + nStart;
	BOOL fDecodingTime;
	__int64 nTime, nStep;
	int nSilence;

	if (!(pPacket[1] & 0x40) || !(pPacket[3] & 0x10) || nStart + 19 > 188 || p[0] || p[1] || p[2] != 1 || !(p[7] & 0x80))
		return FALSE;
	fDecodingTime = (p[7] & 0xc0) == 0xc0;
	nTime = GetTimeStamp(p + (fDecodingTime ? 14 : 9));
	if (fDecodingTime)
		c->fDecodingTimes = TRUE;
	nStep = (nTime - c->nTime) & 0x1ffffffffLL;	// they have 33 bits, the overflow isn't a jump
	if (nStep >= 0x100000000LL)
		nStep -= 0x200000000LL;
	nStep /= 90;
	nSilence = (int)(dwArrived - c->dwArrived);
	if (c->fValid)
	{
		if (nStep < (c->fDecodingTimes ? 0 : -MAX_BACK_REORDER) || nStep > MAX_GAP || nStep > MAX_FORWARD && nStep - nSilence > MAX_FORWARD / 2)
			return TRUE;
	}
	c->fValid = TRUE;
	c->nTime = nTime;
	c->dwArrived = dwArrived;
	return FALSE;
}

static DWORD WINAPI FeederThread(LPVOID lpv)
{
	ENCODER * e = lpv;
	REMOTESTREAM * p = e->p;
	BYTE * pTake = malloc(WRITE_PACKETS * 188);
	DWORD * pTimes = malloc(WRITE_PACKETS * sizeof(DWORD));
	BYTE * pWrite = malloc((WRITE_PACKETS + WRITE_PACKETS / TABLE_INTERVAL * 8 + 16) * 188);
	CLOCK clock[2] = {0};
	int nSinceTables = TABLE_INTERVAL;	// they come first, or the player doesn't find the video
	int nPATContinuity = 0, nPMTContinuity = 0;
	BOOL fBegun = FALSE;

	while (pTake != NULL && pTimes != NULL && pWrite != NULL && !e->fStop && !e->fJump)
	{
		DWORD dwWritten;
		int nWrite = 0;
		int nTake, i;

		AcquireSRWLockExclusive(&lockRing);
		nTake = min(min(p->nPackets, WRITE_PACKETS), RING_PACKETS - p->nFirst);
		if (nTake)
		{
			memcpy(pTake, p->pRing + p->nFirst * 188, nTake * 188);
			memcpy(pTimes, p->pTimes + p->nFirst, nTake * sizeof(DWORD));
			p->nFirst = (p->nFirst + nTake) % RING_PACKETS;
			p->nPackets -= nTake;
			// Too slow for this video. What is left is dropped: the app should show what happens now
			if (GetTickCount() - pTimes[0] > BEHIND_TIME && e->fAnnounced && GetTickCount() - e->dwStarted > WORKED_TIME / 2)
			{
				nTake = 0;
				p->nPackets = 0;
				fBegun = FALSE;
				e->fBehind = TRUE;
			}
		}
		ReleaseSRWLockExclusive(&lockRing);

		for (i = 0; i < nTake; i++)
		{
			const BYTE * pPacket = pTake + i * 188;
			int nPID = (pPacket[1] & 0x1f) << 8 | pPacket[2];
			int nIndex = nPID == e->stream[VIDEO].nPID ? VIDEO : SOUND;

			if (nPID != e->stream[nIndex].nPID)
				continue;
			if (!fBegun && !(nIndex == e->nMain && pPacket[1] & 0x40))
				continue;
			fBegun = TRUE;
			if (IsJump(&clock[nIndex], pPacket, pTimes[i]))
			{
				// The next player begins here
				AcquireSRWLockExclusive(&lockRing);
				if (p->nPackets + nTake - i <= RING_PACKETS)
				{
					p->nFirst = (p->nFirst + RING_PACKETS - (nTake - i)) % RING_PACKETS;
					p->nPackets += nTake - i;
				}
				ReleaseSRWLockExclusive(&lockRing);
				e->fJump = TRUE;
				break;
			}
			if (nSinceTables >= TABLE_INTERVAL)
			{
				nWrite += LiveVideo_MakeTables(pWrite + nWrite * 188, e->nPMTPID, e->stream[VIDEO].nPID ? &e->stream[VIDEO] : NULL,
					                           e->stream[SOUND].nPID ? &e->stream[SOUND] : NULL, &nPATContinuity, &nPMTContinuity);
				nSinceTables = 0;
			}
			memcpy(pWrite + nWrite++ * 188, pPacket, 188);
			nSinceTables++;
		}
		if (e->fJump || nWrite && !WriteFile(e->hInput, pWrite, nWrite * 188, &dwWritten, NULL))
			break;						// or the player has ended
		if (nTake < WRITE_PACKETS)
			Sleep(10);
	}
	free(pTake);
	free(pTimes);
	free(pWrite);
	SetEvent(hWake);
	return 0;
}

/////////////////////////////////////////////////////////////////////////////
// The reader

typedef struct tagBITS
{
	const BYTE * p;
	int nBits, nAt;						// after the end there are zeros
} BITS;

static int GetBits(BITS * b, int nCount)
{
	int nValue = 0;

	for ( ; nCount > 0; nCount--, b->nAt++)
		nValue = nValue << 1 | (b->nAt < b->nBits ? b->p[b->nAt / 8] >> (7 - b->nAt % 8) & 1 : 0);
	return nValue;
}

static int GetExpGolomb(BITS * b)
{
	int nZeros = 0;

	while (b->nAt < b->nBits && GetBits(b, 1) == 0)
		nZeros++;
	return nZeros > 24 ? 0 : (1 << nZeros) - 1 + GetBits(b, nZeros);
}

// Sequence parameter set of H.264, without the byte with the type
static void ReadSequence(FORMAT * pFormat, const BYTE * pData, int nLength)
{
	static const BYTE bRatio[17][2] = {{1, 1}, {1, 1}, {12, 11}, {10, 11}, {16, 11}, {40, 33}, {24, 11}, {20, 11}, {32, 11}, {80, 33}, {18, 11}, {15, 11}, {64, 33}, {160, 99}, {4, 3}, {3, 2}, {2, 1}};
	BYTE bSequence[256];
	BITS b = {bSequence};
	int nProfile, nFormat = 1, nWidth, nHeight, nFrame, nCount, i, j;
	double dRatio = 1;
	int nChromaBits;

	pFormat->nChroma = 1;
	pFormat->nBits = 8;
	for (i = 0; i < nLength && b.nBits < sizeof(bSequence) * 8; i++)
	{
		if (i >= 2 && pData[i] == 3 && pData[i - 1] == 0 && pData[i - 2] == 0)
			continue;					// keeps 00 00 01 out of the data
		bSequence[b.nBits / 8] = pData[i];
		b.nBits += 8;
	}
	nProfile = GetBits(&b, 8);
	GetBits(&b, 16);
	GetExpGolomb(&b);
	if (nProfile == 100 || nProfile == 110 || nProfile == 122 || nProfile == 244)
	{
		pFormat->nChroma = nFormat = GetExpGolomb(&b);
		if (nFormat == 3)
			GetBits(&b, 1);
		pFormat->nBits = 8 + GetExpGolomb(&b);
		nChromaBits = 8 + GetExpGolomb(&b);	// max() would read it twice
		pFormat->nBits = max(pFormat->nBits, nChromaBits);
		GetBits(&b, 1);
		if (GetBits(&b, 1))
		{
			for (i = 0; i < (nFormat == 3 ? 12 : 8); i++)
			{
				int nLast = 8, nNext = 8;

				if (!GetBits(&b, 1))
					continue;
				for (j = 0; j < (i < 6 ? 16 : 64); j++)
				{
					if (nNext != 0)
					{
						int nCode = GetExpGolomb(&b);

						nNext = (nLast + (nCode & 1 ? (nCode + 1) / 2 : -(nCode / 2))) & 255;
					}
					if (nNext != 0)
						nLast = nNext;
				}
			}
		}
	}
	GetExpGolomb(&b);
	i = GetExpGolomb(&b);
	if (i == 0)
		GetExpGolomb(&b);
	else if (i == 1)
	{
		GetBits(&b, 1);
		GetExpGolomb(&b);
		GetExpGolomb(&b);
		nCount = GetExpGolomb(&b);
		for (i = 0; i < nCount && i < 256; i++)
			GetExpGolomb(&b);
	}
	GetExpGolomb(&b);
	GetBits(&b, 1);
	nWidth = (GetExpGolomb(&b) + 1) * 16;
	nHeight = (GetExpGolomb(&b) + 1) * 16;
	nFrame = GetBits(&b, 1);
	if (!nFrame)
	{
		nHeight *= 2;
		GetBits(&b, 1);
	}
	GetBits(&b, 1);
	if (GetBits(&b, 1))					// what is cut off
	{
		int nX = nFormat == 1 || nFormat == 2 ? 2 : 1;
		int nY = (nFormat == 1 ? 2 : 1) * (nFrame ? 1 : 2);

		nWidth -= GetExpGolomb(&b) * nX;
		nWidth -= GetExpGolomb(&b) * nX;
		nHeight -= GetExpGolomb(&b) * nY;
		nHeight -= GetExpGolomb(&b) * nY;
	}
	if (GetBits(&b, 1) && GetBits(&b, 1))
	{
		int nRatio = GetBits(&b, 8);

		if (nRatio == 255)
		{
			int nX = GetBits(&b, 16), nY = GetBits(&b, 16);

			if (nX && nY)
				dRatio = (double)nX / nY;
		}
		else if (nRatio < 17)
			dRatio = (double)bRatio[nRatio][0] / bRatio[nRatio][1];
	}
	if (nWidth > 0 && nHeight > 0 && nWidth <= 8192 && nHeight <= 8192)
	{
		pFormat->nWidth = nWidth;
		pFormat->nHeight = nHeight;
		pFormat->dAspect = nWidth * dRatio / nHeight;
	}
}

// The same of HEVC, without the two bytes with the type. The shape of the pixels comes much later in it, the device finds that itself
static void ReadSequenceHEVC(FORMAT * pFormat, const BYTE * pData, int nLength)
{
	BYTE bSequence[128];
	BITS b = {bSequence};
	int nSubLayers, nPresent[8], nWidth, nHeight, nChromaBits, i;

	for (i = 0; i < nLength && b.nBits < sizeof(bSequence) * 8; i++)
	{
		if (i >= 2 && pData[i] == 3 && pData[i - 1] == 0 && pData[i - 2] == 0)
			continue;
		bSequence[b.nBits / 8] = pData[i];
		b.nBits += 8;
	}
	GetBits(&b, 4);
	nSubLayers = GetBits(&b, 3);
	GetBits(&b, 1);
	b.nAt += 96;						// profile and level
	for (i = 0; i < nSubLayers; i++)
		nPresent[i] = GetBits(&b, 2);
	if (nSubLayers > 0)
		b.nAt += (8 - nSubLayers) * 2;
	for (i = 0; i < nSubLayers; i++)
		b.nAt += (nPresent[i] & 2 ? 88 : 0) + (nPresent[i] & 1 ? 8 : 0);
	GetExpGolomb(&b);
	pFormat->nChroma = GetExpGolomb(&b);
	if (pFormat->nChroma == 3)
		GetBits(&b, 1);
	nWidth = GetExpGolomb(&b);
	nHeight = GetExpGolomb(&b);
	if (GetBits(&b, 1))					// what is cut off
	{
		int nX = pFormat->nChroma == 1 || pFormat->nChroma == 2 ? 2 : 1, nY = pFormat->nChroma == 1 ? 2 : 1;

		nWidth -= GetExpGolomb(&b) * nX;
		nWidth -= GetExpGolomb(&b) * nX;
		nHeight -= GetExpGolomb(&b) * nY;
		nHeight -= GetExpGolomb(&b) * nY;
	}
	pFormat->nBits = 8 + GetExpGolomb(&b);
	nChromaBits = 8 + GetExpGolomb(&b);	// max() would read it twice
	pFormat->nBits = max(pFormat->nBits, nChromaBits);
	if (nWidth > 0 && nHeight > 0 && nWidth <= 8192 && nHeight <= 8192)
	{
		pFormat->nWidth = nWidth;
		pFormat->nHeight = nHeight;
		pFormat->dAspect = (double)nWidth / nHeight;
	}
}

static BOOL IsMPEG2(int nStreamType)
{
	return nStreamType == 0x01 || nStreamType == 0x02;
}

// Looks for the format in the beginning of a picture. FALSE if it isn't there
static BOOL ReadFormat(int nStreamType, const BYTE * p, int nLength, FORMAT * pFormat)
{
	static const double dShape[] = {0, 0, 4.0 / 3, 16.0 / 9, 2.21};
	int i, j;

	memset(pFormat, 0, sizeof(FORMAT));
	for (i = 0; i + 12 < nLength; i++)
	{
		if (p[i] || p[i + 1] || p[i + 2] != 1)
			continue;
		if (IsMPEG2(nStreamType))
		{
			if (p[i + 3] == 0xb3)
			{
				pFormat->nWidth = p[i + 4] << 4 | p[i + 5] >> 4;
				pFormat->nHeight = (p[i + 5] & 0x0f) << 8 | p[i + 6];
				pFormat->nChroma = 1;
				pFormat->nBits = 8;
				j = p[i + 7] >> 4;
				if (pFormat->nWidth == 0 || pFormat->nHeight == 0)
					return FALSE;
				pFormat->dAspect = j >= 2 && j <= 4 ? dShape[j] : (double)pFormat->nWidth / pFormat->nHeight;
				if (nStreamType == 0x01)
					return TRUE;
			}
			else if (p[i + 3] == 0xb5 && p[i + 4] >> 4 == 1 && pFormat->nWidth)
			{
				pFormat->nChroma = p[i + 5] >> 1 & 3;
				return TRUE;
			}
			continue;
		}
		if (nStreamType == 0x1b ? (p[i + 3] & 0x1f) != 7 : (p[i + 3] >> 1 & 0x3f) != 33)
			continue;
		for (j = i + 5; j + 2 < nLength && !(p[j] == 0 && p[j + 1] == 0 && p[j + 2] <= 1); j++)
			;
		if (nStreamType == 0x1b)
			ReadSequence(pFormat, p + i + 4, j - i - 4);
		else
			ReadSequenceHEVC(pFormat, p + i + 5, j - i - 5);
		return pFormat->nWidth > 0;
	}
	return FALSE;
}

// Where the data of a PES packet begins in its first packet, 188 if it isn't in there
static int GetPayload(const BYTE * pPacket)
{
	int nStart = 4 + (pPacket[3] & 0x20 ? 1 + pPacket[4] : 0);

	if (!(pPacket[3] & 0x10) || nStart + 9 > 188 || pPacket[nStart] || pPacket[nStart + 1] || pPacket[nStart + 2] != 1)
		return 188;
	return min(nStart + 9 + pPacket[nStart + 8], 188);
}

// Whether a decoder can begin with this picture. Many programs don't mark it, but then the sequence comes in front of it
static BOOL IsKeyPicture(int nStreamType, const BYTE * pPacket)
{
	int i = GetPayload(pPacket);

	if (pPacket[3] & 0x20 && pPacket[4] && pPacket[5] & 0x40)
		return TRUE;
	for ( ; i + 3 < 188; i++)
	{
		int nType = pPacket[i + 3];

		if (pPacket[i] || pPacket[i + 1] || pPacket[i + 2] != 1)
			continue;
		if (IsMPEG2(nStreamType))
		{
			if (nType == 0xb3)
				return TRUE;
		}
		else if (nStreamType == 0x1b)
		{
			if ((nType & 0x1f) == 7 || (nType & 0x1f) == 5)
				return TRUE;
		}
		else if ((nType >> 1 & 0x3f) >= 32 && (nType >> 1 & 0x3f) <= 33 || (nType >> 1 & 0x3f) >= 16 && (nType >> 1 & 0x3f) <= 21)
			return TRUE;
	}
	return FALSE;
}

// The format of the video that waits in the ring
static BOOL FindFormat(REMOTESTREAM * p, FORMAT * pFormat)
{
	BYTE * pPicture = malloc(FORMAT_BYTES);
	int nType = p->play.stream[VIDEO].nStreamType, nHave = 0, i;
	BOOL fFound = FALSE, fIn = FALSE;

	memset(pFormat, 0, sizeof(FORMAT));
	if (pPicture == NULL)
		return FALSE;
	AcquireSRWLockExclusive(&lockRing);
	for (i = 0; i < p->nPackets && !fFound; i++)
	{
		const BYTE * pPacket = p->pRing + (p->nFirst + i) % RING_PACKETS * 188;
		int nStart, nCopy;

		if (((pPacket[1] & 0x1f) << 8 | pPacket[2]) != p->play.stream[VIDEO].nPID || !(pPacket[3] & 0x10))
			continue;
		if (pPacket[1] & 0x40)
		{
			fFound = nHave > 0 && ReadFormat(nType, pPicture, nHave, pFormat);
			if (fFound)
				break;
			fIn = TRUE;
			nHave = 0;
			nStart = GetPayload(pPacket);
		}
		else
			nStart = 4 + (pPacket[3] & 0x20 ? 1 + pPacket[4] : 0);
		if (!fIn || nStart >= 188 || nHave == FORMAT_BYTES)
			continue;
		nCopy = min(188 - nStart, FORMAT_BYTES - nHave);
		memcpy(pPicture + nHave, pPacket + nStart, nCopy);
		nHave += nCopy;
	}
	if (!fFound && nHave == FORMAT_BYTES)
		fFound = ReadFormat(nType, pPicture, nHave, pFormat);
	ReleaseSRWLockExclusive(&lockRing);
	free(pPicture);
	return fFound;
}

static BOOL CanPlayVideo(DWORD dwDecoders, int nStreamType, const FORMAT * f)
{
	if (f->nChroma == 0 || f->nChroma == 3 || f->nBits > 10)
		return FALSE;
	switch (nStreamType)
	{
	case 0x01:
	case 0x02:
		return dwDecoders & DECODER_MPEG2 && f->nChroma == 1;
	case 0x1b:
		return dwDecoders & (f->nChroma == 2 ? DECODER_H264_422 : f->nBits > 8 ? DECODER_H264_10 : DECODER_H264);
	case 0x24:
		return dwDecoders & (f->nBits > 8 ? DECODER_HEVC_10 : DECODER_HEVC) && f->nChroma == 1;
	}
	return FALSE;
}

static BOOL HasDescriptor(const LIVESTREAM * s, int nTag)
{
	int i;

	for (i = 0; i + 2 <= s->nDescriptorsLength; i += 2 + s->bDescriptors[i + 1])
	{
		if (s->bDescriptors[i] == nTag)
			return TRUE;
	}
	return FALSE;
}

static BOOL CanPlaySound(const PLAY * pPlay)
{
	const LIVESTREAM * s = &pPlay->stream[SOUND];

	if (pPlay->f302M)
		return FALSE;
	switch (s->nStreamType)
	{
	case 0x03:
	case 0x04:
		return pPlay->dwDecoders & DECODER_MP2;
	case 0x0f:
	case 0x11:
		return pPlay->dwDecoders & DECODER_AAC;
	case 0x81:
		return pPlay->dwDecoders & DECODER_AC3;
	case 0x06:
		return HasDescriptor(s, 0x6a) ? pPlay->dwDecoders & DECODER_AC3 : HasDescriptor(s, 0x7a) ? pPlay->dwDecoders & DECODER_EAC3 : FALSE;
	}
	return FALSE;
}

// Only what tells the kind of the sound: the PMT has to fit into one packet
static void ShortenDescriptors(LIVESTREAM * s)
{
	LIVESTREAM old = *s;
	int i;

	s->nDescriptorsLength = 0;
	memset(s->bDescriptors, 0, sizeof(s->bDescriptors));
	for (i = 0; i + 2 <= old.nDescriptorsLength && old.nStreamType == 0x06; i += 2 + old.bDescriptors[i + 1])
	{
		int nTag = old.bDescriptors[i], nLength = 2 + old.bDescriptors[i + 1];

		if ((nTag == 0x6a || nTag == 0x7a) && i + nLength <= old.nDescriptorsLength && s->nDescriptorsLength + nLength <= 40)
		{
			memcpy(s->bDescriptors + s->nDescriptorsLength, old.bDescriptors + i, nLength);
			s->nDescriptorsLength += nLength;
		}
	}
}

// Looks for the size of the pictures in the first one
static void AddHeader(ENCODER * e, const BYTE * pData, int nLength)
{
	int i, j;

	nLength = min(nLength, (int)sizeof(e->bHeader) - e->nHeader);
	memcpy(e->bHeader + e->nHeader, pData, nLength);
	e->nHeader += nLength;
	for (i = 0; i + 4 < e->nHeader; i++)
	{
		if (e->bHeader[i] || e->bHeader[i + 1] || e->bHeader[i + 2] != 1 || (e->bHeader[i + 3] & 0x1f) != 7)
			continue;
		for (j = i + 4; j + 2 < e->nHeader; j++)
		{
			if (e->bHeader[j] == 0 && e->bHeader[j + 1] == 0 && e->bHeader[j + 2] <= 1)
			{
				FORMAT format = {0};

				ReadSequence(&format, e->bHeader + i + 4, j - i - 4);
				e->nWidth = format.nWidth;
				e->nHeight = format.nHeight;
				e->dAspect = format.dAspect;
				return;
			}
		}
	}
}

// Everything up to now is from this player, the events "start" and "audio" go in front of it
static void Announce(ENCODER * e)
{
	REMOTESTREAM * p = e->p;
	JSONWRITER w;
	NODE * pNode;

	AcquireSRWLockExclusive(&p->lockQueue);
	DropData(p, NULL);					// from the last player, the app begins again anyway
	p->fWaitForKey = FALSE;
	if (p->nEvents > QUEUE_EVENTS)		// nobody has asked for a long time
	{
		FreeList(&p->queue);
		p->nEvents = 0;
	}
	BeginEvent(&w, "start");
	JsonW_Int(&w, "program", e->nProgram);
	JsonW_String(&w, "name", e->szName);
	JsonW_Int(&w, "width", e->nWidth);
	JsonW_Int(&w, "height", e->nHeight);
	if (e->nHeight)
		JsonW_Number(&w, "aspect", e->dAspect, 4);
	JsonW_EndObject(&w);
	AddEvent(p, &w);
	AddTracksEvent(p, e);
	p->szWaiting[0] = '\0';
	e->fAnnounced = TRUE;
	while ((pNode = TakeFirst(&e->pending)) != NULL)
		AddData(p, pNode);
	ReleaseSRWLockExclusive(&p->lockQueue);
}

static void AddOutput(ENCODER * e, const BYTE * pPackets, int nPackets, BOOL fKey)
{
	int nTables = fKey ? e->fDirect ? TABLES_LENGTH_DIRECT : TABLES_LENGTH : 0;
	NODE * pNode;

	if (nPackets == 0)
		return;
	pNode = malloc(sizeof(NODE) + nTables + nPackets * 188);
	if (pNode == NULL)
		return;
	memset(pNode, 0, sizeof(NODE));
	pNode->bType = 'D';
	pNode->fKey = fKey;
	pNode->dwTime = GetTickCount();
	pNode->nLength = nTables + nPackets * 188;
	pNode->nTaken = nTables;
	if (e->fDirect && fKey)
	{
		// There are no others in between, and the app needs them where it begins again
		pNode->nTaken = 0;
		e->bTables[3] = e->bTables[3] & 0xf0 | (e->bTables[3] + 1) & 0x0f;
		e->bTables[188 + 3] = e->bTables[188 + 3] & 0xf0 | (e->bTables[188 + 3] + 1) & 0x0f;
	}
	memcpy(pNode->b, e->bTables, nTables);
	memcpy(pNode->b + nTables, pPackets, nPackets * 188);
	if (!e->fAnnounced)
	{
		Append(&e->pending, pNode);
		return;
	}
	AcquireSRWLockExclusive(&e->p->lockQueue);
	AddData(e->p, pNode);
	ReleaseSRWLockExclusive(&e->p->lockQueue);
}

// Whole packets from the player
static void ReadOutput(ENCODER * e, const BYTE * pPackets, int nPackets)
{
	BOOL fKey = FALSE, fSoundStart = FALSE;
	int nFrom = 0;
	int i;

	for (i = 0; i < nPackets && !e->fBad; i++)
	{
		const BYTE * p = pPackets + i * 188;
		int nPID = (p[1] & 0x1f) << 8 | p[2];
		BOOL fStart = p[1] & 0x40;
		int nStart = 4 + (p[3] & 0x20 ? 1 + p[4] : 0);

		if (p[0] != 0x47)
			e->fBad = TRUE;
		else if (nPID == 0 && fStart)
		{
			memcpy(e->bTables, p, 188);
			e->nOutputPMTPID = (p[nStart + 11] & 0x1f) << 8 | p[nStart + 12];
		}
		else if (nPID == e->nOutputPMTPID && fStart && nPID)
		{
			const BYTE * pSection = p + nStart + 1;
			int nEnd = min(3 + ((pSection[1] & 0x0f) << 8 | pSection[2]) - 4, 188 - nStart - 1);
			int nOffset = 12 + ((pSection[10] & 0x0f) << 8 | pSection[11]);

			memcpy(e->bTables + 188, p, 188);
			for ( ; nOffset + 5 <= nEnd; nOffset += 5 + ((pSection[nOffset + 3] & 0x0f) << 8 | pSection[nOffset + 4]))
			{
				if (pSection[nOffset] == 0x1b)
					e->nOutputVideoPID = (pSection[nOffset + 1] & 0x1f) << 8 | pSection[nOffset + 2];
			}
		}
		else if (nPID == e->nOutputVideoPID && nPID || e->nMain == SOUND && nPID && fStart && nStart + 4 < 188 && (p[nStart + 3] & 0xe0) == 0xc0)
		{
			BOOL fVideo = nPID == e->nOutputVideoPID;

			// The player marks key frames as places where a decoder can begin. With sound alone that's any PES packet
			if (fStart && (!fVideo || p[3] & 0x20 && p[4] && p[5] & 0x40))
			{
				AddOutput(e, pPackets + nFrom * 188, i - nFrom, fKey);
				nFrom = i;
				fKey = TRUE;
			}
			if (fVideo && e->nHeight == 0 && !e->fAnnounced && nStart < 188)
			{
				if (fStart)
					e->nHeader = 0;
				AddHeader(e, p + nStart, 188 - nStart);
			}
			if (!fVideo)
				fSoundStart = TRUE;
		}
	}
	AddOutput(e, pPackets + nFrom * 188, nPackets - nFrom, fKey);
	// Without a picture for so long there's only sound for the moment
	if (!e->fAnnounced && (e->nHeight || fSoundStart || GetTickCount() - e->dwFirstOutput > 3000))
		Announce(e);
}

// The sound the player has made for video in the original quality. It gets the number that is in our PMT
static void ReadSound(ENCODER * e, BYTE * pPackets, int nPackets)
{
	int nUsed = 0, i;

	for (i = 0; i < nPackets && !e->fBad; i++)
	{
		BYTE * p = pPackets + i * 188;
		int nPID = (p[1] & 0x1f) << 8 | p[2], nStart = 4 + (p[3] & 0x20 ? 1 + p[4] : 0);

		if (p[0] != 0x47)
			e->fBad = TRUE;
		if (e->nOutputVideoPID == 0 && p[1] & 0x40 && nStart + 4 < 188 && p[nStart] == 0 && p[nStart + 1] == 0 && p[nStart + 2] == 1 && (p[nStart + 3] & 0xe0) == 0xc0)
			e->nOutputVideoPID = nPID;	// here it's the one of the sound
		if (nPID != e->nOutputVideoPID || nPID == 0 || e->fBad)
			continue;
		p[1] = p[1] & 0xe0 | (BYTE)(e->stream[SOUND].nPID >> 8);
		p[2] = (BYTE)e->stream[SOUND].nPID;
		memmove(pPackets + nUsed++ * 188, p, 188);
	}
	if (nUsed)
		e->dwLastSound = GetTickCount();
	AddOutput(e, pPackets, nUsed, FALSE);
}

static DWORD WINAPI ReaderThread(LPVOID lpv)
{
	ENCODER * e = lpv;
	BYTE * pBuffer = malloc(WRITE_PACKETS * 188);
	int nHave = 0;
	DWORD dwRead;

	while (pBuffer != NULL && !e->fStop && !e->fBad && ReadFile(e->hOutput, pBuffer + nHave, WRITE_PACKETS * 188 - nHave, &dwRead, NULL) && dwRead)
	{
		int nPackets;

		nHave += dwRead;
		nPackets = nHave / 188;
		if (e->fDirect)
			ReadSound(e, pBuffer, nPackets);
		else
		{
			if (!e->fOutput)
				e->dwFirstOutput = GetTickCount();
			e->dwLastOutput = GetTickCount();
			e->nStartsAtOutput = e->p->tap[e->nMain].nStarts;
			e->fOutput = TRUE;
			ReadOutput(e, pBuffer, nPackets);
		}
		nHave -= nPackets * 188;
		memmove(pBuffer, pBuffer + nPackets * 188, nHave);
	}
	free(pBuffer);
	SetEvent(hWake);
	return 0;
}

/////////////////////////////////////////////////////////////////////////////
// The feeder for the original quality

static DWORD WINAPI DirectThread(LPVOID lpv)
{
	ENCODER * e = lpv;
	REMOTESTREAM * p = e->p;
	BYTE * pTake = malloc(WRITE_PACKETS * 188), * pOut = malloc(WRITE_PACKETS * 188);
	BYTE * pWrite = malloc((WRITE_PACKETS + WRITE_PACKETS / TABLE_INTERVAL * 8 + 16) * 188);
	DWORD * pTimes = malloc(WRITE_PACKETS * sizeof(DWORD));
	CLOCK clock[2] = {0};
	int nSinceTables = TABLE_INTERVAL, nPATContinuity = 0, nPMTContinuity = 0;
	BOOL fBegun = FALSE;

	while (pTake != NULL && pOut != NULL && pWrite != NULL && pTimes != NULL && !e->fStop && !e->fJump)
	{
		int nTake, nOut = 0, nWrite = 0, i;
		BOOL fKey = FALSE;
		DWORD dwWritten;

		AcquireSRWLockExclusive(&lockRing);
		nTake = min(min(p->nPackets, WRITE_PACKETS), RING_PACKETS - p->nFirst);
		memcpy(pTake, p->pRing + p->nFirst * 188, nTake * 188);
		memcpy(pTimes, p->pTimes + p->nFirst, nTake * sizeof(DWORD));
		p->nFirst = (p->nFirst + nTake) % RING_PACKETS;
		p->nPackets -= nTake;
		ReleaseSRWLockExclusive(&lockRing);

		for (i = 0; i < nTake; i++)
		{
			const BYTE * pPacket = pTake + i * 188;
			int nPID = (pPacket[1] & 0x1f) << 8 | pPacket[2];
			int nIndex = nPID == e->stream[VIDEO].nPID ? VIDEO : SOUND;
			BOOL fStart = pPacket[1] & 0x40;
			BOOL fKeyHere = nIndex == e->nMain && fStart && (nIndex == SOUND || IsKeyPicture(e->stream[VIDEO].nStreamType, pPacket));

			if (nPID != e->stream[nIndex].nPID || !fBegun && !fKeyHere)
				continue;
			fBegun = TRUE;
			if (IsJump(&clock[nIndex], pPacket, pTimes[i]))
			{
				// The app begins again here
				AcquireSRWLockExclusive(&lockRing);
				if (p->nPackets + nTake - i <= RING_PACKETS)
				{
					p->nFirst = (p->nFirst + RING_PACKETS - (nTake - i)) % RING_PACKETS;
					p->nPackets += nTake - i;
				}
				ReleaseSRWLockExclusive(&lockRing);
				e->fJump = TRUE;
				break;
			}
			if (fKeyHere)
			{
				AddOutput(e, pOut, nOut, fKey);
				nOut = 0;
				fKey = TRUE;
			}
			if (nIndex == SOUND && e->fConvert)
			{
				if (nSinceTables >= TABLE_INTERVAL)
				{
					nWrite += LiveVideo_MakeTables(pWrite + nWrite * 188, e->nPMTPID, NULL, &e->stream[SOUND], &nPATContinuity, &nPMTContinuity);
					nSinceTables = 0;
				}
				memcpy(pWrite + nWrite++ * 188, pPacket, 188);
				nSinceTables++;
			}
			else
				memcpy(pOut + nOut++ * 188, pPacket, 188);
		}
		if (nOut)
		{
			AddOutput(e, pOut, nOut, fKey);
			e->fOutput = TRUE;
			e->dwLastOutput = GetTickCount();
			e->nStartsAtOutput = p->tap[e->nMain].nStarts;
		}
		if (nWrite && !WriteFile(e->hInput, pWrite, nWrite * 188, &dwWritten, NULL))
			break;						// the player has ended
		if (nTake < WRITE_PACKETS)
			Sleep(10);
	}
	free(pTake);
	free(pOut);
	free(pWrite);
	free(pTimes);
	SetEvent(hWake);
	return 0;
}

// The PAT and the PMT for the app, and a packet without data that marks what follows as a place to begin
static BOOL MakeDirectTables(ENCODER * e)
{
	LIVESTREAM stream[2] = {e->stream[VIDEO], e->stream[SOUND]};
	BYTE bTables[8 * 188], * pMark = e->bTables + TABLES_LENGTH;
	int nPID = e->stream[e->nMain].nPID, nPATContinuity = 0, nPMTContinuity = 0;

	ShortenDescriptors(&stream[VIDEO]);
	ShortenDescriptors(&stream[SOUND]);
	if (e->fConvert)
	{
		stream[SOUND].nStreamType = 0x0f;
		stream[SOUND].nDescriptorsLength = 0;
	}
	if (LiveVideo_MakeTables(bTables, e->nPMTPID, stream[VIDEO].nPID ? &stream[VIDEO] : NULL, stream[SOUND].nPID ? &stream[SOUND] : NULL, &nPATContinuity, &nPMTContinuity) != 2)
		return FALSE;
	memcpy(e->bTables, bTables, TABLES_LENGTH);
	memset(pMark, 0xff, 188);
	pMark[0] = 0x47;
	pMark[1] = (BYTE)(nPID >> 8);
	pMark[2] = (BYTE)nPID;
	pMark[3] = 0x20;
	pMark[4] = 183;
	pMark[5] = 0x40;
	return TRUE;
}

/////////////////////////////////////////////////////////////////////////////
// The player

static BOOL StartPlayer(ENCODER * e, int nQuality, int nThreads, BOOL fShowAll)
{
	static SECURITY_ATTRIBUTES sa = {sizeof(sa), NULL, TRUE};
	const QUALITY * q = &quality[nQuality];
	WCHAR szCommand[2048], szVideo[768], szSound[384];
	char szPath[MAX_PATH];
	HANDLE hTheirInput, hTheirOutput;

	if (!Player_Find(szPath, sizeof(szPath)))
		return FALSE;
	if (!CreatePipe(&hTheirInput, &e->hInput, &sa, 256 * 1024))
		return FALSE;
	SetHandleInformation(e->hInput, HANDLE_FLAG_INHERIT, 0);
	if (!CreatePipe(&e->hOutput, &hTheirOutput, &sa, 256 * 1024))
	{
		CloseHandle(hTheirInput);
		return FALSE;
	}
	SetHandleInformation(e->hOutput, HANDLE_FLAG_INHERIT, 0);

	// Two threads: every thread of the decoder holds a picture back, and with one for each core that's half a second.
	// force-cfr=0: the encoder is told 240 pictures a second and would give each of them its share of the bit rate
	if (e->stream[VIDEO].nPID && !e->fDirect)
		_snwprintf(szVideo, 767,
			L"--vd-lavc-threads=%d%s \"--vf=lavfi=[bwdif=mode=%s:parity=auto:deint=interlaced,scale=-2:trunc(min(ih\\,%d)/2)*2,format=yuv420p]\""
			L" --ovc=libx264 --ovcopts=preset=veryfast,tune=zerolatency,threads=4,b=%dk,maxrate=%dk,bufsize=%dk,g=%d,x264opts=force-cfr=0",
			nThreads, fShowAll ? L" --vd-lavc-show-all=yes" : L"", q->fFields ? L"send_field" : L"send_frame", q->nHeight,
			q->nVideoKbit, q->nVideoKbit, q->nVideoKbit / 2, q->nKeyFrames);
	else
		lstrcpyW(szVideo, e->fDirect ? L"--vid=no --orawts=yes --rebase-start-time=no" : L"--vid=no");
	szVideo[767] = '\0';
	if (e->stream[SOUND].nPID)
		_snwprintf(szSound, 383, L"%s%s%S%s --oac=aac --oacopts=b=%dk --audio-channels=%s --audio-samplerate=48000",
			e->sound.f302M ? L"--ad-lavc-o=non_pcm_mode=decode_drop" : L"",
			e->sound.szFilter[0] ? L" --af=lavfi=[" : L"", e->sound.szFilter, e->sound.szFilter[0] ? L"]" : L"", q->nSoundKbit, nQuality == STREAM_ORIGINAL ? L"5.1,stereo" : L"stereo");
	else
		lstrcpyW(szSound, L"--no-audio");
	szSound[383] = '\0';
	// The streams are known from our PMT, looking for more only takes time
	_snwprintf(szCommand, 2047,
		L"\"%S\" --no-config --no-terminal --load-scripts=no --ytdl=no --media-controls=no --sid=no --hwdec=no"
		L" --demuxer=lavf --demuxer-lavf-format=mpegts --demuxer-lavf-probe-info=nostreams --demuxer-lavf-analyzeduration=0.1 --demuxer-lavf-probesize=65536"
		L" %s %s --of=mpegts --ofopts=pes_payload_size=0,flush_packets=1 --o=- -- -",
		szPath, szVideo, szSound);
	szCommand[2047] = '\0';

	e->hProcess = Player_Start(szCommand, hTheirInput, hTheirOutput, BELOW_NORMAL_PRIORITY_CLASS);	// receiving comes first
	CloseHandle(hTheirInput);
	CloseHandle(hTheirOutput);
	return e->hProcess != NULL;
}

static void FreeEncoder(ENCODER * e)
{
	int i;

	e->fStop = TRUE;
	if (e->hProcess != NULL)
	{
		TerminateProcess(e->hProcess, 0);	// nothing to save. The threads that wait for its pipes go on then
		WaitForSingleObject(e->hProcess, 1000);
	}
	for (i = 0; i < 2; i++)
	{
		if (e->hThread[i] == NULL)
			continue;
		// Another program that was started in the same moment may have a handle of the pipe: then it isn't closed yet
		while (WaitForSingleObject(e->hThread[i], 500) == WAIT_TIMEOUT)
			CancelSynchronousIo(e->hThread[i]);
		CloseHandle(e->hThread[i]);
	}
	if (e->hInput != NULL)
		CloseHandle(e->hInput);
	if (e->hOutput != NULL)
		CloseHandle(e->hOutput);
	if (e->hProcess != NULL)
		CloseHandle(e->hProcess);
	FreeList(&e->pending);
	free(e);
}

/////////////////////////////////////////////////////////////////////////////
// Control thread

// Lets the parser thread collect the packets, from now on
static BOOL Arm(REMOTESTREAM * p)
{
	int i;

	if (p->pRing == NULL)
	{
		p->pRing = VirtualAlloc(NULL, RING_PACKETS * 188, MEM_COMMIT, PAGE_READWRITE);
		p->pTimes = VirtualAlloc(NULL, RING_PACKETS * sizeof(DWORD), MEM_COMMIT, PAGE_READWRITE);
	}
	if (p->pRing == NULL || p->pTimes == NULL)
		return FALSE;
	AcquireSRWLockExclusive(&lockRing);
	for (i = 0; i < 2 && p->fArmed; i++)
	{
		if (p->tap[i].nPID)
			bTap[p->tap[i].nPID]--;
	}
	memset(p->tap, 0, sizeof(p->tap));
	for (i = 0; i < 2; i++)
	{
		p->tap[i].nPID = p->play.stream[i].nPID;
		if (p->tap[i].nPID)
			bTap[p->tap[i].nPID]++;
	}
	p->nFirst = p->nPackets = 0;
	p->fSkipping = FALSE;
	memset(&p->probe, 0, sizeof(p->probe));
	if (p->play.f302M)
	{
		p->probe.nPID = p->play.stream[SOUND].nPID;
		p->probe.fCollect = TRUE;
		p->probe.dwLast = GetTickCount();
	}
	p->fArmed = TRUE;
	ReleaseSRWLockExclusive(&lockRing);
	return TRUE;
}

static void Disarm(REMOTESTREAM * p)
{
	int i;

	AcquireSRWLockExclusive(&lockRing);
	for (i = 0; i < 2 && p->fArmed; i++)
	{
		if (p->tap[i].nPID)
			bTap[p->tap[i].nPID]--;
	}
	p->fArmed = FALSE;
	ReleaseSRWLockExclusive(&lockRing);
}

static void StopEncoder(REMOTESTREAM * p)
{
	ENCODER * e = p->pEncoder;

	if (e == NULL)
		return;
	AcquireSRWLockExclusive(&lockRing);
	p->pEncoder = NULL;
	ReleaseSRWLockExclusive(&lockRing);
	FreeEncoder(e);
	p->dwIdle = GetTickCount();
}

// The program that is selected, -1 if it isn't there. Inside lockState
static int FindSelected()
{
	int i;

	if (v->pat.pmt[nSelectedPMTIndex].nPMTPID != 0 && v->pat.pmt[nSelectedPMTIndex].nProgramNumber == nSelectedProgram)
		return nSelectedPMTIndex;
	for (i = 0; i < MAX_PAT_ENTRIES && v->pat.pmt[i].nPMTPID != 0; i++)
	{
		if (v->pat.pmt[i].nProgramNumber == nSelectedProgram)
			return i;
	}
	return -1;
}

// Video, sound and tracks of the selected program, inside lockState and v->csThumbnails
static void ReadProgram(REMOTESTREAM * p, int nPMTIndex, PLAY * pPlay, TRACKS * pTracks)
{
	PMT * pPMT = &v->pat.pmt[nPMTIndex];
	int nVideo = -1, nFirst = -1, nSelected = -1, nWished = -1;
	int i;

	if (p->nAudioPID && p->nAudioProgram == -1)
		p->nAudioProgram = nSelectedProgram;
	for (i = 0; i < MAX_ESLIST_ENTRIES && pPMT->es[i].nESPID != 0; i++)
	{
		int nPID = pPMT->es[i].nESPID;
		char szName[256] = {0};
		TRACK * t;

		if (nPID >= sizeof(bTap))
			continue;
		if (LiveVideo_IsVideoType(pPMT->es[i].nStreamType) && (nVideo == -1 || nPID == nSelectedPID))
			nVideo = i;
		if (!LiveVideo_IsAudio(nPMTIndex, i))
			continue;
		if (nFirst == -1)
			nFirst = i;
		if (nPID == nSelectedPID)
			nSelected = i;
		if (nPID == p->nAudioPID && p->nAudioProgram == nSelectedProgram)
			nWished = i;
		if (pTracks->nTracks == MAX_TRACKS)
			continue;
		t = &pTracks->track[pTracks->nTracks++];
		t->nPID = nPID;
		DecodeStreamType(pPMT->es[i].nStreamType, szName, nPMTIndex, i);
		lstrcpyn(t->szName, szName, sizeof(t->szName));
		LiveVideo_GetLanguage(t->szLanguage, nPMTIndex, i);
	}
	pPlay->nProgram = nSelectedProgram;
	pPlay->nMux = nMux;
	pPlay->nQuality = p->nQuality;
	pPlay->dwDecoders = p->nQuality == STREAM_ORIGINAL ? p->dwDecoders : 0;
	if (nVideo != -1 && quality[p->nQuality].nHeight)
		LiveVideo_CopyStream(&pPlay->stream[VIDEO], nPMTIndex, nVideo);
	// The choice of the app comes before the track that is selected in the window
	i = nWished != -1 ? nWished : nSelected != -1 ? nSelected : nFirst;
	if (i != -1)
	{
		LiveVideo_CopyStream(&pPlay->stream[SOUND], nPMTIndex, i);
		pPlay->f302M = LiveVideo_Is302M(nPMTIndex, i);
	}
}

// What the stream should play now. FALSE if the PMTs can't be read at the moment. *pszReason: why there's nothing.
// *pfWanted: somebody has just selected or chosen something, or it's another transponder
static BOOL GetPlay(REMOTESTREAM * p, PLAY * pPlay, TRACKS * pTracks, const char ** pszReason, BOOL * pfWanted)
{
	BOOL fRead = TRUE;

	memset(pPlay, 0, sizeof(PLAY));
	memset(pTracks, 0, sizeof(TRACKS));
	*pszReason = NULL;
	AcquireSRWLockExclusive(&lockState);
	*pfWanted = p->nSeenWishes != p->nWishes || p->nSeenSelections != nSelections || p->play.nProgram && p->play.nMux != nMux;
	if (nSelectedPMTIndex == -1)
	{
		if (fStopped && GetTickCount() - dwStopped < (DWORD)(fReceiving ? SELECT_TIME : STOPPED_TIME))
			*pszReason = "Waiting for the signal";
		else
			*pszReason = fReceiving ? "No program is selected" : "No signal";
	}
	// Whoever has it may be waiting for the window, and the window for RemoteStream_Select()
	else if (!TryEnterCriticalSection(&v->csThumbnails))
		fRead = FALSE;
	else
	{
		int nPMTIndex = FindSelected();

		if (nPMTIndex != -1)
			ReadProgram(p, nPMTIndex, pPlay, pTracks);
		LeaveCriticalSection(&v->csThumbnails);
		if (pPlay->stream[VIDEO].nPID == 0 && pPlay->stream[SOUND].nPID == 0)
		{
			*pszReason = quality[p->nQuality].nHeight ? "This program has no video or sound" : "This program has no sound";
			memset(pPlay, 0, sizeof(PLAY));
		}
	}
	if (fRead)
	{
		p->nSeenWishes = p->nWishes;
		p->nSeenSelections = nSelections;
	}
	ReleaseSRWLockExclusive(&lockState);
	return fRead;
}

static void GetProgramName(char * szName, int nSize)
{
	AcquireSRWLockExclusive(&lockState);
	if (nSelectedPMTIndex != -1 && szSelectedName[0] == '\0')	// the SDT has come later
		Text_Copy(szSelectedName, sizeof(szSelectedName), Text_ShortName(nSelectedProgram));
	Text_Copy(szName, nSize, szSelectedName);
	ReleaseSRWLockExclusive(&lockState);
}

// How the sound has to be decoded. FALSE if it isn't known yet
static BOOL GetSound(REMOTESTREAM * p, LIVESOUND * pSound)
{
	DWORD dwNow = GetTickCount();
	int nKind, nConfiguration;
	DWORD dwFirst;

	memset(pSound, 0, sizeof(LIVESOUND));
	pSound->nStreams = 1;
	if (!p->play.f302M)
		return TRUE;
	AcquireSRWLockExclusive(&lockRing);
	nKind = p->probe.nKind;
	nConfiguration = p->probe.nConfiguration;
	dwFirst = p->tap[SOUND].dwFirstClear;
	if (!p->probe.fCollect && dwNow - p->probe.dwLast > PROBE_INTERVAL)	// a feed can change between Dolby E and PCM
	{
		p->probe.fInPES = FALSE;
		p->probe.nLength = p->probe.nWithoutFrame = 0;
		p->probe.fCollect = TRUE;
		p->probe.dwLast = dwNow;
	}
	ReleaseSRWLockExclusive(&lockRing);
	if (nKind == LIVEAUDIO_UNKNOWN && (int)(dwNow - dwFirst) < PROBE_WAIT)
		return FALSE;
	LiveVideo_SetSound302M(pSound, nKind, nConfiguration, 0);	// nStreams is 0 then if this player would make noise of it
	return TRUE;
}

// pFormat: the video goes out as it is, or the sound if there's no video. NULL: it's converted
static BOOL StartEncoder(REMOTESTREAM * p, BOOL fSound, const LIVESOUND * pSound, const FORMAT * pFormat)
{
	ENCODER * e = calloc(1, sizeof(ENCODER));
	DWORD dwThreadID;

	if (e == NULL)
		return FALSE;
	e->p = p;
	e->stream[VIDEO] = p->play.stream[VIDEO];
	if (fSound)
	{
		e->stream[SOUND] = p->play.stream[SOUND];
		e->sound = *pSound;
	}
	e->nMain = e->stream[VIDEO].nPID ? VIDEO : SOUND;
	for (e->nPMTPID = 0x1f00; e->nPMTPID == e->stream[VIDEO].nPID || e->nPMTPID == e->stream[SOUND].nPID; )
		e->nPMTPID++;
	e->nProgram = p->play.nProgram;
	GetProgramName(e->szName, sizeof(e->szName));
	e->dwStarted = e->dwLastOutput = GetTickCount();
	e->nStartsAtOutput = p->tap[e->nMain].nStarts;
	e->fDirect = pFormat != NULL;
	e->fConvert = !e->fDirect || e->nMain == VIDEO && fSound && !CanPlaySound(&p->play);
	e->dwLastSound = GetTickCount();
	p->nMaxBytes = p->play.nQuality == STREAM_ORIGINAL ? QUEUE_BYTES_ORIGINAL : QUEUE_BYTES;
	if (e->fDirect && !MakeDirectTables(e) || e->fConvert && !StartPlayer(e, p->play.nQuality, p->nThreads, p->fShowAll))
	{
		FreeEncoder(e);
		return FALSE;
	}
	AcquireSRWLockExclusive(&lockRing);
	p->pEncoder = e;
	ReleaseSRWLockExclusive(&lockRing);
	if (e->fDirect)
	{
		e->nWidth = pFormat->nWidth;
		e->nHeight = pFormat->nHeight;
		e->dAspect = pFormat->dAspect;
		Announce(e);					// everything is known already
		p->fWaitForKey = TRUE;
	}
	if (e->fConvert)
		e->hThread[0] = CreateThread(NULL, 0, ReaderThread, e, 0, &dwThreadID);
	e->hThread[1] = CreateThread(NULL, 0, e->fDirect ? DirectThread : FeederThread, e, 0, &dwThreadID);
	return TRUE;
}

static BOOL HasFailed(REMOTESTREAM * p)
{
	return p->nFailures >= MAX_FAILURES || p->nJumps >= MAX_JUMPS;
}

// The player has ended or hangs. The next one may do better without the sound
static void Failed(REMOTESTREAM * p, const char * szWhy)
{
	char szText[128];
	BOOL fOutput = p->pEncoder->fOutput;
	BOOL fSound = p->pEncoder->stream[SOUND].nPID && p->pEncoder->nMain == VIDEO;
	BOOL fDirect = p->pEncoder->fDirect;

	_snprintf(szText, sizeof(szText) - 1, "TSReader: stream for the app: %s\n", szWhy);
	szText[sizeof(szText) - 1] = '\0';
	OutputDebugString(szText);
	StopEncoder(p);
	Arm(p);
	p->nFailures++;
	p->dwLastFailure = GetTickCount();
	if (fDirect)
		p->fNoSound = fSound;			// only the sound can make trouble
	else if (!fOutput)
	{
		p->fNoSound = fSound;
		p->fShowAll = TRUE;				// video without I pictures: the decoder doesn't show anything otherwise
	}
}

static void Watch(REMOTESTREAM * p)
{
	ENCODER * e = p->pEncoder;
	DWORD dwNow = GetTickCount();
	DWORD dwRuns = dwNow - e->dwStarted;
	TAP tap[2];
	LIVESOUND sound;

	AcquireSRWLockExclusive(&lockRing);
	memcpy(tap, p->tap, sizeof(tap));
	ReleaseSRWLockExclusive(&lockRing);
	if (e->fJump)
	{
		StopEncoder(p);					// the ring keeps what came after the jump
		p->nJumps = dwRuns > 3000 ? 1 : p->nJumps + 1;
		p->dwLastFailure = dwNow;
		return;
	}
	if ((int)(dwNow - tap[e->nMain].dwLastClear) > NO_DATA_TIME)
	{
		StopEncoder(p);
		Arm(p);
		p->dwIdle = dwNow - MESSAGE_TIME + MESSAGE_SOON;
		return;
	}
	if (e->fConvert && WaitForSingleObject(e->hProcess, 0) == WAIT_OBJECT_0)
	{
		Failed(p, "the player has ended by itself");
		return;
	}
	if (e->fBad)
	{
		Failed(p, "the output is damaged");
		return;
	}
	// Not when there are just no new pictures: some programs only show one every few seconds
	if ((int)(dwNow - e->dwLastOutput) > (e->fOutput ? OUTPUT_TIME : FIRST_OUTPUT_TIME) && tap[e->nMain].nStarts - e->nStartsAtOutput >= 10)
	{
		Failed(p, e->fOutput ? "the player hangs" : "the player doesn't write anything");
		return;
	}
	if (e->fDirect && e->fConvert && (int)(dwNow - e->dwLastSound) > FIRST_OUTPUT_TIME && (int)(dwNow - tap[SOUND].dwLastClear) < 300)
	{
		Failed(p, "the player doesn't convert the sound");
		return;
	}
	if (e->fBehind)
	{
		e->fBehind = FALSE;
		if (p->nThreads < 8)
		{
			OutputDebugString("TSReader: stream for the app: the player is too slow, it gets more threads\n");
			p->nThreads *= 2;
			StopEncoder(p);
			Arm(p);
			return;
		}
	}
	if (dwRuns > WORKED_TIME && e->fOutput)
		p->nFailures = p->nJumps = 0;

	if (p->play.stream[SOUND].nPID == 0 || e->nMain == SOUND)
		return;
	if (e->stream[SOUND].nPID)
	{
		// The player waits for sound that doesn't come anymore, and the picture with it
		if ((int)(dwNow - tap[SOUND].dwLastClear) > SOUND_LOST)
			StopEncoder(p);
		else if (GetSound(p, &sound) && memcmp(&sound, &e->sound, sizeof(sound)) != 0)
			StopEncoder(p);				// other options for the player
		return;
	}
	if (p->fNoSound && !p->fSoundRetried && dwRuns > SOUND_RETRY_TIME)
	{
		p->fNoSound = FALSE;			// maybe it wasn't because of the sound
		p->fSoundRetried = TRUE;
	}
	if (!p->fNoSound && dwRuns > OUTPUT_TIME && tap[SOUND].nClear >= 20 && (int)(dwNow - tap[SOUND].dwFirstClear) > 1000 && (int)(dwNow - tap[SOUND].dwLastClear) < 300
		&& GetSound(p, &sound) && sound.nStreams)
		StopEncoder(p);					// now with it
}

// There's something to play and no player
static void TryStart(REMOTESTREAM * p)
{
	int nMain = p->play.stream[VIDEO].nPID ? VIDEO : SOUND;
	DWORD dwNow = GetTickCount();
	BOOL fClear, fSound, fDirect = FALSE;
	TAP tap[2];
	LIVESOUND sound;
	FORMAT format = {0};
	char szPath[MAX_PATH];

	if (HasFailed(p))
	{
		if (dwNow - p->dwLastFailure < RETRY_TIME)
		{
			Waiting(p, "This program can't be converted for the app");
			return;
		}
		p->nFailures = MAX_FAILURES - 1;	// one more try
		p->nJumps = MAX_JUMPS - 1;
		Arm(p);
		return;
	}
	AcquireSRWLockExclusive(&lockRing);
	memcpy(tap, p->tap, sizeof(tap));
	ReleaseSRWLockExclusive(&lockRing);
	fClear = tap[nMain].nClear && (int)(dwNow - tap[nMain].dwLastClear) < 1000;
	if (fClear && tap[nMain].nClear < CLEAR_PACKETS)	// few packets are enough if there wasn't any scrambled one for a while
		fClear = tap[nMain].nClear >= (nMain == SOUND ? 10 : 5) && (int)(dwNow - tap[nMain].dwFirstClear) > (nMain == SOUND ? 100 : 1000);
	if (!fClear)
	{
		if ((int)(dwNow - p->dwIdle) < MESSAGE_TIME)
			return;
		if (tap[nMain].fScrambled && (int)(dwNow - tap[nMain].dwLastScrambled) < NO_DATA_TIME)
			Waiting(p, "This program is scrambled");
		else
			Waiting(p, fReceiving ? "This program isn't sending anything" : "No signal");
		return;
	}
	if (!Player_Find(szPath, sizeof(szPath)))
	{
		Waiting(p, "The player mpv is missing on the PC");
		return;
	}
	fSound = p->play.stream[SOUND].nPID && !p->fNoSound;
	if (fSound && nMain == VIDEO && (tap[SOUND].nClear < 3 || (int)(dwNow - tap[SOUND].dwLastClear) > 1000))
	{
		if ((int)(dwNow - tap[VIDEO].dwFirstClear) < SOUND_WAIT)
			return;
		fSound = FALSE;
	}
	memset(&sound, 0, sizeof(sound));
	if (fSound)
	{
		if (!GetSound(p, &sound))
			return;
		if (sound.nStreams == 0)
			fSound = FALSE;
	}
	if (nMain == SOUND && !fSound)
	{
		Waiting(p, "The player on the PC is too old for this sound");
		return;
	}
	if (p->play.nQuality == STREAM_ORIGINAL)
	{
		if (nMain == SOUND)
			fDirect = CanPlaySound(&p->play);
		else if (FindFormat(p, &format))
			fDirect = CanPlayVideo(p->play.dwDecoders, p->play.stream[VIDEO].nStreamType, &format);
		else if ((int)(dwNow - tap[VIDEO].dwFirstClear) < FORMAT_WAIT)
			return;
	}
	if (!StartEncoder(p, fSound, &sound, fDirect ? &format : NULL))
	{
		p->nFailures = MAX_FAILURES;
		p->dwLastFailure = dwNow;
	}
}

static void Check(REMOTESTREAM * p)
{
	PLAY play;
	TRACKS tracks;
	const char * szReason;
	BOOL fWanted, fNewTracks;
	int i;

	for (i = 0; !GetPlay(p, &play, &tracks, &szReason, &fWanted); i++)
	{
		if (i == 5)
			return;						// next time
		Sleep(5);
	}
	if (memcmp(&play, &p->play, sizeof(play)) != 0)
	{
		// The parser may be in the middle of a new version of the PMT
		if (p->pEncoder != NULL && !fWanted && ++p->nDifferent < 3)
			return;
		StopEncoder(p);
		p->play = play;
		p->nFailures = p->nJumps = 0;
		p->fNoSound = p->fSoundRetried = p->fShowAll = FALSE;
		p->nThreads = 2;
		p->dwIdle = GetTickCount();
		if (play.nProgram == 0)
			Disarm(p);
		else
		{
			AcquireSRWLockExclusive(&p->lockQueue);
			DropData(p, NULL);
			ReleaseSRWLockExclusive(&p->lockQueue);
			if (!Arm(p))
			{
				p->play.nProgram = 0;	// tries again
				Waiting(p, "Not enough memory on the PC");
				return;
			}
		}
	}
	else if (fWanted && p->pEncoder == NULL)
		p->dwIdle = GetTickCount();		// its PMT may not have come yet
	p->nDifferent = 0;
	AcquireSRWLockExclusive(&p->lockQueue);
	fNewTracks = memcmp(&tracks, &p->tracks, sizeof(tracks)) != 0;
	p->tracks = tracks;
	if (fNewTracks && p->pEncoder != NULL && p->pEncoder->fAnnounced)
		AddTracksEvent(p, p->pEncoder);
	ReleaseSRWLockExclusive(&p->lockQueue);

	if (play.nProgram == 0)
	{
		// The PMT may just be on its way
		if ((int)(GetTickCount() - p->dwIdle) > (nSelectedPMTIndex == -1 ? MESSAGE_SOON : MESSAGE_TIME))
			Waiting(p, szReason);
		return;
	}
	if (p->pEncoder != NULL)
		Watch(p);
	if (p->pEncoder == NULL)
		TryStart(p);
}

static void Destroy(REMOTESTREAM * p)
{
	StopEncoder(p);
	Disarm(p);
	if (p->pRing != NULL)
		VirtualFree(p->pRing, 0, MEM_RELEASE);
	if (p->pTimes != NULL)
		VirtualFree(p->pTimes, 0, MEM_RELEASE);
	FreeList(&p->queue);
	CloseHandle(p->hEvent);
	free(p);
}

static DWORD WINAPI ControlThread(LPVOID lpv)
{
	LONG nLastReceived = 0;
	DWORD dwLastReceived = 0;

	for (;;)
	{
		int i;

		WaitForSingleObject(hWake, nOpen ? CHECK_INTERVAL : INFINITE);
		if (nReceived != nLastReceived)
		{
			nLastReceived = nReceived;
			dwLastReceived = GetTickCount();
		}
		fReceiving = GetTickCount() - dwLastReceived < MESSAGE_TIME;
		for (i = 0; i < MAX_SLOTS; i++)
		{
			REMOTESTREAM * p;
			BOOL fClosed;

			AcquireSRWLockExclusive(&lockState);
			p = pSlot[i];
			fClosed = p != NULL && p->fClosed;
			ReleaseSRWLockExclusive(&lockState);
			if (p == NULL)
				continue;
			if (!fClosed)
			{
				Check(p);
				continue;
			}
			AcquireSRWLockExclusive(&lockRing);
			pSlot[i] = NULL;
			ReleaseSRWLockExclusive(&lockRing);
			Destroy(p);
		}
	}
}

/////////////////////////////////////////////////////////////////////////////
// For the caller

static int CheckQuality(int nQuality)
{
	return nQuality < STREAM_1080P || nQuality > STREAM_ORIGINAL ? STREAM_720P : nQuality;
}

REMOTESTREAM * RemoteStream_Open(int nQuality, int nAudioPID, DWORD dwDecoders)
{
	REMOTESTREAM * p = calloc(1, sizeof(REMOTESTREAM));
	DWORD dwThreadID;
	int i;

	if (p == NULL)
		return NULL;
	p->hEvent = CreateEvent(NULL, TRUE, FALSE, NULL);
	p->nQuality = CheckQuality(nQuality);
	p->nAudioPID = max(nAudioPID, 0);
	p->dwDecoders = dwDecoders ? dwDecoders : DECODER_H264 | DECODER_AAC;
	p->nMaxBytes = QUEUE_BYTES;
	p->nAudioProgram = -1;
	p->nWishes = 1;
	p->dwIdle = GetTickCount();
	AcquireSRWLockExclusive(&lockState);
	if (hWake == NULL)
		hWake = CreateEvent(NULL, FALSE, FALSE, NULL);
	if (hControlThread == NULL && hWake != NULL)
		hControlThread = CreateThread(NULL, 0, ControlThread, NULL, 0, &dwThreadID);
	for (i = 0; i < MAX_SLOTS && pSlot[i] != NULL; i++)
		;
	if (p->hEvent != NULL && hControlThread != NULL && nOpen < MAX_REMOTE_STREAMS && i < MAX_SLOTS)
	{
		AcquireSRWLockExclusive(&lockRing);
		pSlot[i] = p;
		ReleaseSRWLockExclusive(&lockRing);
		nOpen++;
		SetEvent(hWake);
	}
	else
	{
		if (p->hEvent != NULL)
			CloseHandle(p->hEvent);
		free(p);
		p = NULL;
	}
	ReleaseSRWLockExclusive(&lockState);
	return p;
}

void RemoteStream_Set(REMOTESTREAM * p, int nQuality, int nAudioPID, DWORD dwDecoders)
{
	AcquireSRWLockExclusive(&lockState);
	if (dwDecoders)
		p->dwDecoders = dwDecoders;
	if (nQuality >= 0)
		p->nQuality = CheckQuality(nQuality);
	if (nAudioPID >= 0)
	{
		p->nAudioPID = nAudioPID;
		p->nAudioProgram = nSelectedPMTIndex != -1 ? nSelectedProgram : -1;
	}
	p->nWishes++;
	ReleaseSRWLockExclusive(&lockState);
	SetEvent(hWake);
}

HANDLE RemoteStream_GetEvent(REMOTESTREAM * p)
{
	return p->hEvent;
}

int RemoteStream_Get(REMOTESTREAM * p, BYTE * pbType, BYTE * pBuffer)
{
	int nLength = 0;
	NODE * pNode;

	AcquireSRWLockExclusive(&p->lockQueue);
	pNode = p->queue.pFirst;
	if (pNode != NULL)
		*pbType = pNode->bType;
	while (pNode != NULL && pNode->bType == *pbType)
	{
		int nCopy = pNode->nLength - pNode->nTaken;

		if (*pbType == 'D')
			nCopy = min(nCopy, REMOTE_STREAM_FRAME / 188 * 188 - nLength);
		memcpy(pBuffer + nLength, pNode->b + pNode->nTaken, nCopy);
		nLength += nCopy;
		pNode->nTaken += nCopy;
		if (*pbType == 'D')
			p->nBytes -= nCopy;
		if (pNode->nTaken < pNode->nLength)
			break;						// the frame is full
		free(TakeFirst(&p->queue));
		pNode = p->queue.pFirst;
		if (*pbType == 'J')
		{
			p->nEvents--;
			break;
		}
	}
	if (p->queue.pFirst == NULL)
		ResetEvent(p->hEvent);
	ReleaseSRWLockExclusive(&p->lockQueue);
	return nLength;
}

void RemoteStream_Close(REMOTESTREAM * p)
{
	if (p == NULL)
		return;
	Disarm(p);
	AcquireSRWLockExclusive(&lockState);
	p->fClosed = TRUE;
	nOpen--;
	ReleaseSRWLockExclusive(&lockState);
	SetEvent(hWake);					// the control thread ends the player and frees the rest
}

int RemoteStream_GetCount()
{
	return nOpen;
}

/////////////////////////////////////////////////////////////////////////////
// For TSReader.c

void RemoteStream_Select(int nPMTIndex, int nPID)
{
	StartTest();
	AcquireSRWLockExclusive(&lockState);
	nSelectedPMTIndex = nPMTIndex;
	nSelectedProgram = v->pat.pmt[nPMTIndex].nProgramNumber;
	nSelectedPID = nPID;
	Text_Copy(szSelectedName, sizeof(szSelectedName), Text_ShortName(nSelectedProgram));
	nSelections++;
	fStopped = FALSE;
	ReleaseSRWLockExclusive(&lockState);
	if (hWake != NULL)
		SetEvent(hWake);
}

// The PMTs aren't touched anymore when this returns
static void Forget(BOOL fStop)
{
	int i;

	AcquireSRWLockExclusive(&lockState);
	nSelectedPMTIndex = -1;
	szSelectedName[0] = '\0';
	nMux++;
	if (fStop)
	{
		fStopped = TRUE;
		dwStopped = GetTickCount();
	}
	for (i = 0; i < MAX_SLOTS; i++)		// the packets of the next transponder aren't for the player that still runs
	{
		if (pSlot[i] != NULL)
			Disarm(pSlot[i]);
	}
	ReleaseSRWLockExclusive(&lockState);
	if (hWake != NULL)
		SetEvent(hWake);
}

void RemoteStream_NewMux()
{
	StartTest();
	Forget(FALSE);
}

void RemoteStream_Stop()
{
	Forget(TRUE);
}

/////////////////////////////////////////////////////////////////////////////
// For re/test/live_remote_stream_test.ps1: with the environment variable TSREADER_STREAM_TEST the streams are opened by the lines of
// that file, which is read again when it gets longer, and what the app would get goes to files next to it. Nothing is
// sent anywhere

typedef struct tagTESTSTREAM
{
	REMOTESTREAM * p;
	HANDLE hThread;
	HANDLE hFile;
	volatile BOOL fStop;
	volatile int nDelay;				// ms after each frame, like a slow connection
} TESTSTREAM;

static void WriteTest(HANDLE hFile, BYTE bType, const BYTE * pData, int nLength)
{
	BYTE bHeader[9];
	DWORD dwTime = GetTickCount(), dwWritten;

	memcpy(bHeader, &dwTime, 4);
	bHeader[4] = bType;
	memcpy(bHeader + 5, &nLength, 4);
	WriteFile(hFile, bHeader, sizeof(bHeader), &dwWritten, NULL);
	WriteFile(hFile, pData, nLength, &dwWritten, NULL);
}

static DWORD WINAPI TestStreamThread(LPVOID lpv)
{
	TESTSTREAM * t = lpv;
	BYTE * pBuffer = malloc(REMOTE_STREAM_FRAME);
	BYTE bType;

	while (!t->fStop)
	{
		int nLength;

		if (WaitForSingleObject(RemoteStream_GetEvent(t->p), 100) != WAIT_OBJECT_0)
			continue;
		nLength = RemoteStream_Get(t->p, &bType, pBuffer);
		if (nLength)
			WriteTest(t->hFile, bType, pBuffer, nLength);
		if (t->nDelay)
		{
			DWORD dwState[3] = {t->p->nBytes, t->p->dwDropped, t->p->nEvents};

			WriteTest(t->hFile, 'Q', (BYTE *)dwState, sizeof(dwState));
			Sleep(t->nDelay);
		}
	}
	free(pBuffer);
	return 0;
}

static DWORD WINAPI TestThread(LPVOID lpv)
{
	static TESTSTREAM test[MAX_REMOTE_STREAMS + 1];
	const char * szFile = lpv;
	long nRead = 0;

	for (;; Sleep(20))
	{
		FILE * f = fopen(szFile, "rb");
		char szLine[128];

		if (f == NULL)
			continue;
		fseek(f, nRead, SEEK_SET);
		while (fgets(szLine, sizeof(szLine), f) != NULL && strchr(szLine, '\n') != NULL)
		{
			char szCommand[16] = {0};
			int n = 0, nFirst = 0, nSecond = 0, nDecoders = 0;
			TESTSTREAM * t;
			DWORD dwThreadID;

			nRead = ftell(f);
			sscanf(szLine, "%15s %d %d %d %i", szCommand, &n, &nFirst, &nSecond, &nDecoders);
			if (n < 0 || n > MAX_REMOTE_STREAMS)
				continue;
			t = &test[n];
			if (strcmp(szCommand, "open") == 0 && t->p == NULL)
			{
				char szOutput[MAX_PATH];

				_snprintf(szOutput, sizeof(szOutput) - 1, "%s.%d", szFile, n);
				szOutput[sizeof(szOutput) - 1] = '\0';
				if (t->hFile == NULL)
					t->hFile = CreateFile(szOutput, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, CREATE_ALWAYS, 0, NULL);
				t->p = RemoteStream_Open(nFirst, nSecond, nDecoders);
				WriteTest(t->hFile, t->p != NULL ? 'O' : 'N', (BYTE *)szLine, lstrlen(szLine));
				t->fStop = FALSE;
				t->nDelay = 0;
				if (t->p != NULL)
					t->hThread = CreateThread(NULL, 0, TestStreamThread, t, 0, &dwThreadID);
				continue;
			}
			if (t->p == NULL)
				continue;
			WriteTest(t->hFile, 'C', (BYTE *)szLine, lstrlen(szLine));
			if (strcmp(szCommand, "set") == 0)
				RemoteStream_Set(t->p, nFirst, nSecond, nDecoders);
			else if (strcmp(szCommand, "delay") == 0)
				t->nDelay = nFirst;
			else if (strcmp(szCommand, "close") == 0)
			{
				t->fStop = TRUE;
				WaitForSingleObject(t->hThread, INFINITE);
				CloseHandle(t->hThread);
				RemoteStream_Close(t->p);
				t->p = NULL;
			}
		}
		fclose(f);
	}
}

static void StartTest()
{
	static LONG nChecked;
	static char szFile[MAX_PATH];
	DWORD dwThreadID;
	DWORD dwLength;

	if (nChecked || InterlockedExchange(&nChecked, 1))
		return;
	dwLength = GetEnvironmentVariable("TSREADER_STREAM_TEST", szFile, sizeof(szFile));
	if (dwLength > 0 && dwLength < sizeof(szFile))
		CloseHandle(CreateThread(NULL, 0, TestThread, szFile, 0, &dwThreadID));
}
#endif PRO
