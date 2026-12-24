// dolbye_ce.c - which streams with SMPTE 302M carry Dolby E instead of PCM (TSReader CE)
//
// The PMT says the same for both, so the parser thread looks into a few PES packets of each of these streams from time to time.
#ifdef PRO

#include <windows.h>
#include <commctrl.h>
#include "TSReader.h"
#include "live_audio_ce.h"
#include "dolbye_ce.h"

extern PVARIABLES v;

#define MAX_STREAMS		32
#define PCM_PACKETS		8					// without the start of a frame: PCM. A frame may be longer than a PES packet
#define PCM_ROUNDS		3					// Dolby E isn't gone because of a short gap
#define LOOK_INTERVAL	2000				// ms
#define FORGET_INTERVAL	5000				// for PIDs that carry something else, the PMT may change

typedef struct tagSTREAM302M
{
	int nPID;								// 0: free
	BOOL fDolbyE;
	BOOL fWaiting;							// until dwNext
	DWORD dwNext;
	int nPCMPackets, nPCMRounds;
	BOOL fInPES;
	int nLength;
	BYTE bPES[16384];
} STREAM302M;

#define PID_UNKNOWN		0
#define PID_OTHER		1
#define PID_STREAM		2					// and above: index into stream[]

static SRWLOCK lock = SRWLOCK_INIT;			// for all of these
static STREAM302M stream[MAX_STREAMS];
static int nStreams;
static BYTE bPID[8192];
static DWORD dwForget;

static BOOL MayBe302M(PESLIST pES)
{
	int nOffset = 0;

	if (pES->nStreamType == 0x83)
		return TRUE;
	if (pES->nStreamType != 0x06 && pES->nStreamType < 0x80)
		return FALSE;
	while (pES->pDescriptors != NULL && nOffset + 6 <= pES->nDescriptorsLength)
	{
		if (pES->pDescriptors[nOffset] == 0x05 && pES->pDescriptors[nOffset + 1] >= 4 && memcmp(pES->pDescriptors + nOffset + 2, "BSSD", 4) == 0)
			return TRUE;
		nOffset += 2 + pES->pDescriptors[nOffset + 1];
	}
	return FALSE;
}

// A PES packet starts on a PID that hasn't been looked at
static void NewPID(int nPID)
{
	int i, j;

	for (i = 0; i < MAX_PAT_ENTRIES && v->pat.pmt[i].nPMTPID != 0; i++)
	{
		for (j = 0; j < MAX_ESLIST_ENTRIES && v->pat.pmt[i].es[j].nESPID != 0; j++)
		{
			if (v->pat.pmt[i].es[j].nESPID != nPID)
				continue;
			bPID[nPID] = PID_OTHER;				// it stays unknown if its PMT hasn't come yet
			if (nStreams < MAX_STREAMS && MayBe302M(&v->pat.pmt[i].es[j]))
			{
				memset(&stream[nStreams], 0, sizeof(STREAM302M));
				stream[nStreams].nPID = nPID;
				bPID[nPID] = PID_STREAM + nStreams++;
				return;
			}
		}
	}
}

// Returns TRUE if the stream has changed from one kind to the other
static BOOL LookAtPES(STREAM302M * s)
{
	int nChannels, nConfiguration;
	int nKind = LIVEAUDIO_UNKNOWN;
	BOOL fBefore = s->fDolbyE;

	if (s->nLength > 9 && s->bPES[8] + 9 < s->nLength)
		nKind = LiveAudio_Probe302M(s->bPES + 9 + s->bPES[8], s->nLength - 9 - s->bPES[8], &nChannels, &nConfiguration);
	if (nKind == LIVEAUDIO_DOLBY_E)
	{
		s->fDolbyE = TRUE;
		s->nPCMRounds = 0;
	}
	else if (nKind == LIVEAUDIO_UNKNOWN || ++s->nPCMPackets < PCM_PACKETS)
		return FALSE;
	else if (++s->nPCMRounds >= PCM_ROUNDS)
		s->fDolbyE = FALSE;
	s->nPCMPackets = 0;
	s->fWaiting = TRUE;
	s->dwNext = GetTickCount() + LOOK_INTERVAL;
	return s->fDolbyE != fBefore;
}

void DolbyE_Packet(int nPID, const BYTE * pPacket)
{
	BOOL fStart = pPacket[1] & 0x40;
	int nStart = 4;
	BOOL fChanged = FALSE;

	if (nPID < 0 || nPID >= sizeof(bPID) || bPID[nPID] < PID_STREAM && !fStart)
		return;
	if (pPacket[3] & 0xc0 || !(pPacket[3] & 0x10))		// scrambled or without payload
		return;
	if (pPacket[3] & 0x20)
		nStart += 1 + pPacket[4];
	if (nStart >= 188 - 9)
		return;

	AcquireSRWLockExclusive(&lock);
	if (bPID[nPID] < PID_STREAM)
	{
		if (GetTickCount() - dwForget > FORGET_INTERVAL)
		{
			int i;

			dwForget = GetTickCount();
			for (i = 0; i < sizeof(bPID); i++)
			{
				if (bPID[i] == PID_OTHER)
					bPID[i] = PID_UNKNOWN;
			}
		}
		// private_stream_1
		if (bPID[nPID] == PID_UNKNOWN && pPacket[nStart] == 0 && pPacket[nStart + 1] == 0 && pPacket[nStart + 2] == 1 && pPacket[nStart + 3] == 0xbd)
			NewPID(nPID);
	}
	if (bPID[nPID] >= PID_STREAM)
	{
		STREAM302M * s = &stream[bPID[nPID] - PID_STREAM];

		if (s->fWaiting && fStart && (int)(GetTickCount() - s->dwNext) >= 0)
			s->fWaiting = s->fInPES = FALSE;
		if (!s->fWaiting && fStart)
		{
			if (s->fInPES)
				fChanged = LookAtPES(s);
			s->nLength = 0;
			s->fInPES = !s->fWaiting;
		}
		if (!s->fWaiting && s->fInPES)
		{
			int nCopy = min(188 - nStart, (int)sizeof(s->bPES) - s->nLength);

			memcpy(s->bPES + s->nLength, pPacket + nStart, nCopy);
			s->nLength += nCopy;
		}
	}
	ReleaseSRWLockExclusive(&lock);
	if (fChanged)
		PostMessage(v->hDlgSIParser, WM_USER + 9, 0, nPID);
}

void DolbyE_NewMux()
{
	AcquireSRWLockExclusive(&lock);
	memset(bPID, 0, sizeof(bPID));
	memset(stream, 0, sizeof(stream));
	nStreams = 0;
	ReleaseSRWLockExclusive(&lock);
}

BOOL DolbyE_IsStream(int nPMTIndex, int nESIndex)
{
	int nPID;
	BOOL fDolbyE;

	if (nPMTIndex < 0 || nPMTIndex >= MAX_PAT_ENTRIES || nESIndex < 0 || nESIndex >= MAX_ESLIST_ENTRIES)
		return FALSE;
	nPID = v->pat.pmt[nPMTIndex].es[nESIndex].nESPID;
	if (nPID <= 0 || nPID >= sizeof(bPID) || !MayBe302M(&v->pat.pmt[nPMTIndex].es[nESIndex]))
		return FALSE;
	AcquireSRWLockExclusive(&lock);
	fDolbyE = bPID[nPID] >= PID_STREAM && stream[bPID[nPID] - PID_STREAM].fDolbyE;
	ReleaseSRWLockExclusive(&lock);
	return fDolbyE;
}

#endif PRO
