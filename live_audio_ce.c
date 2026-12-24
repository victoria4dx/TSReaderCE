// live_audio_ce.c - sound for the live video: Dolby E and pairs of channels that belong together (TSReader CE)
//
// Phase aligned pairs: some encoders send 5.1 as three stereo pairs in MPEG layer II with common time stamps, and the
// receiver puts them together. A shift of a few samples between the pairs is audible as soon as channels are mixed, so
// they are decoded here and each frame goes to its place on a common time line. A lost frame is silence in its pair and
// doesn't move the others.
#ifdef PRO
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include "mad.h"
#include "live_audio_ce.h"

/////////////////////////////////////////////////////////////////////////////
// SMPTE 302M and Dolby E

static BYTE Reverse(BYTE b)
{
	b = (BYTE)((b & 0xf0) >> 4 | (b & 0x0f) << 4);
	b = (BYTE)((b & 0xcc) >> 2 | (b & 0x33) << 2);
	return (BYTE)((b & 0xaa) >> 1 | (b & 0x55) << 1);
}

// Sample nIndex of SMPTE 302M, with nBits
static DWORD Get302M(const BYTE * pData, int nIndex, int nBits)
{
	const BYTE * p = pData + nIndex / 2 * (nBits == 16 ? 5 : nBits == 20 ? 6 : 7);

	switch (nBits)
	{
	case 16:
		if (nIndex & 1)
			return (Reverse(p[4] & 0xf0) << 12 | Reverse(p[3]) << 4 | Reverse(p[2]) >> 4) & 0xffff;
		return Reverse(p[1]) << 8 | Reverse(p[0]);
	case 20:
		if (nIndex & 1)
			p += 3;
		return Reverse(p[2] & 0xf0) << 16 | Reverse(p[1]) << 8 | Reverse(p[0]);
	}
	if (nIndex & 1)
		return Reverse(p[6] & 0xf0) << 20 | Reverse(p[5]) << 12 | Reverse(p[4]) << 4 | Reverse(p[3] & 0x0f) >> 4;
	return Reverse(p[2]) << 16 | Reverse(p[1]) << 8 | Reverse(p[0]);
}

int LiveAudio_Probe302M(const BYTE * pPayload, int nLength, int * pnChannels, int * pnConfiguration)
{
	int nSize, nBits, nSamples, i;
	DWORD dwPa, dwPb, dwSync;

	if (nLength < 4)
		return LIVEAUDIO_UNKNOWN;
	nSize = pPayload[0] << 8 | pPayload[1];
	*pnChannels = ((pPayload[2] >> 6) + 1) * 2;
	nBits = 16 + 4 * (pPayload[3] >> 4 & 3);
	if (nSize == 0 || nSize > nLength - 4 || nBits > 24)
		return LIVEAUDIO_UNKNOWN;
	if (*pnChannels != 2)
		return LIVEAUDIO_PCM;
	pPayload += 4;
	nSamples = nSize / (nBits == 16 ? 5 : nBits == 20 ? 6 : 7) * 2;
	dwPa = nBits == 16 ? 0xf872 : nBits == 20 ? 0x6f872 : 0x96f872;	// SMPTE 337
	dwPb = nBits == 16 ? 0x4e1f : nBits == 20 ? 0x54e1f : 0xa54e1f;
	dwSync = nBits == 16 ? 0x078e : nBits == 20 ? 0x0788e : 0x07888e;	// Dolby E, the lowest bit says that there's a key
	for (i = 0; i + 8 < nSamples; i++)
	{
		DWORD dwKey, dwFirst, dwSecond;
		int nMetadata = i + 5;

		if (Get302M(pPayload, i, nBits) != dwPa || Get302M(pPayload, i + 1, nBits) != dwPb)
			continue;
		if ((Get302M(pPayload, i + 2, nBits) >> (nBits - 16) & 0x1f) != 28)	// data type
			continue;
		if ((Get302M(pPayload, i + 4, nBits) & ~1u) != dwSync)
			continue;
		dwKey = Get302M(pPayload, i + 4, nBits) & 1 ? Get302M(pPayload, nMetadata++, nBits) : 0;
		dwFirst = Get302M(pPayload, nMetadata, nBits) ^ dwKey;
		dwSecond = Get302M(pPayload, nMetadata + 1, nBits) ^ dwKey;
		// After 4 bits of revision and 10 of size
		if (nBits == 16)
			*pnConfiguration = (dwFirst & 3) << 4 | dwSecond >> 12;
		else
			*pnConfiguration = dwFirst >> (nBits - 20) & 0x3f;
		return LIVEAUDIO_DOLBY_E;
	}
	return LIVEAUDIO_PCM;
}

// Channels of the programs of each configuration
static const char * szDolbyE[] =
{
	"62", "611", "44", "422", "4211", "41111", "2222", "22211", "221111", "2111111", "11111111",
	"6", "42", "411", "222", "2211", "21111", "111111", "4", "22", "211", "1111", "8", "8"
};

int LiveAudio_DolbyEPrograms(int nConfiguration)
{
	if (nConfiguration < 0 || nConfiguration >= sizeof(szDolbyE) / sizeof(szDolbyE[0]))
		return 0;
	return (int)strlen(szDolbyE[nConfiguration]);
}

BOOL LiveAudio_DolbyEProgram(int nConfiguration, int nProgram, int * pnFirst, int * pnCount)
{
	int i;

	if (nProgram < 0 || nProgram >= LiveAudio_DolbyEPrograms(nConfiguration))
		return FALSE;
	*pnFirst = 0;
	for (i = 0; i < nProgram; i++)
		*pnFirst += szDolbyE[nConfiguration][i] - '0';
	*pnCount = szDolbyE[nConfiguration][nProgram] - '0';
	return TRUE;
}

/////////////////////////////////////////////////////////////////////////////
// Pairs

#define FRAME_SAMPLES 1152
#define MAX_FRAME 1732					// 384 kbit/s with 32 kHz and padding, rounded up
#define RING_SAMPLES 65536				// 1.4 s
#define MAX_LAG 24000					// samples that a pair may be late, then it's silent
#define SAME_GRID 96					// 2 ms: closer than this the frames of two pairs mean the same moment
#define NO_PTS (-1)
#define MAX_PTS 4

typedef struct tagLIVEPAIR
{
	struct mad_stream stream;
	struct mad_frame frame;
	struct mad_synth synth;
	BYTE bES[8192];
	int nES;
	BOOL fInPES;						// since the last lost packet a PES packet has begun
	int nContinuity;
	int nPTSCount;						// time stamps that wait for their frames
	__int64 lnPTS[MAX_PTS];
	int nPTSOffset[MAX_PTS];			// each belongs to the first frame that begins there or later in bES
	BOOL fPlaced;
	__int64 lnNext;						// where the next frame belongs, in samples
} LIVEPAIR;

struct tagLIVEMIXER
{
	int nPairs, nOutputPID, nContinuity;
	LIVEMIXER_OUTPUT Output;
	void * pContext;
	BOOL fFailed;
	int nFrames, nOtherRates;
	LIVEPAIR pair[MAX_LIVE_PAIRS];
	BOOL fStarted;
	__int64 lnLastPTS;					// without the overflow after 26 hours
	__int64 lnOutput;					// first sample that isn't written yet
	int nRing[RING_SAMPLES][MAX_LIVE_PAIRS * 2];
	BYTE bOutput[4 + 32 + FRAME_SAMPLES * MAX_LIVE_PAIRS * 7];
};

LIVEMIXER * LiveMixer_Create(int nPairs, int nOutputPID, LIVEMIXER_OUTPUT Output, void * pContext)
{
	LIVEMIXER * m = VirtualAlloc(NULL, sizeof(LIVEMIXER), MEM_COMMIT, PAGE_READWRITE);
	int i;

	if (m == NULL)
		return NULL;
	m->nPairs = nPairs;
	m->nOutputPID = nOutputPID;
	m->Output = Output;
	m->pContext = pContext;
	for (i = 0; i < nPairs; i++)
	{
		mad_stream_init(&m->pair[i].stream);
		mad_frame_init(&m->pair[i].frame);
		mad_synth_init(&m->pair[i].synth);
		m->pair[i].nContinuity = -1;
	}
	return m;
}

void LiveMixer_Free(LIVEMIXER * m)
{
	int i;

	if (m == NULL)
		return;
	for (i = 0; i < m->nPairs; i++)
	{
		mad_synth_finish(&m->pair[i].synth);
		mad_frame_finish(&m->pair[i].frame);
		mad_stream_finish(&m->pair[i].stream);
	}
	VirtualFree(m, 0, MEM_RELEASE);
}

BOOL LiveMixer_Unsupported(LIVEMIXER * m)
{
	return m->nFrames == 0 && m->nOtherRates > 100;
}

// The next FRAME_SAMPLES of all pairs as a PES packet
static void WriteBlock(LIVEMIXER * m)
{
	int nPayload = FRAME_SAMPLES * m->nPairs * 7;
	int nLength = 14 + 4 + nPayload;
	__int64 lnPTS = m->lnOutput * 15 / 8;
	BYTE * p = m->bOutput;
	int nOffset = 0;
	int i, j;

	p[0] = p[1] = 0;
	p[2] = 1;
	p[3] = 0xbd;
	p[4] = (BYTE)((nLength - 6) >> 8);
	p[5] = (BYTE)(nLength - 6);
	p[6] = 0x84;
	p[7] = 0x80;
	p[8] = 5;
	p[9] = (BYTE)(0x21 | (lnPTS >> 29 & 0x0e));
	p[10] = (BYTE)(lnPTS >> 22);
	p[11] = (BYTE)(lnPTS >> 14 | 1);
	p[12] = (BYTE)(lnPTS >> 7);
	p[13] = (BYTE)(lnPTS << 1 | 1);
	p[14] = (BYTE)(nPayload >> 8);
	p[15] = (BYTE)nPayload;
	p[16] = (BYTE)((m->nPairs - 1) << 6);
	p[17] = 0x20;						// 24 bit
	p += 18;
	for (i = 0; i < FRAME_SAMPLES; i++)
	{
		int * pRing = m->nRing[(m->lnOutput + i) & (RING_SAMPLES - 1)];

		for (j = 0; j < m->nPairs; j++, p += 7)
		{
			DWORD dwLeft = (DWORD)pRing[j * 2], dwRight = (DWORD)pRing[j * 2 + 1];

			p[0] = Reverse((BYTE)dwLeft);
			p[1] = Reverse((BYTE)(dwLeft >> 8));
			p[2] = Reverse((BYTE)(dwLeft >> 16));
			p[3] = Reverse((BYTE)((dwRight & 0x0f) << 4));
			p[4] = Reverse((BYTE)(dwRight >> 4));
			p[5] = Reverse((BYTE)(dwRight >> 12));
			p[6] = Reverse((BYTE)(dwRight >> 20 & 0x0f));
		}
		memset(pRing, 0, sizeof(m->nRing[0]));
	}
	m->lnOutput += FRAME_SAMPLES;

	while (nOffset < nLength && !m->fFailed)
	{
		BYTE bPacket[188];
		int nCopy = min(184, nLength - nOffset);

		bPacket[0] = 0x47;
		bPacket[1] = (BYTE)((nOffset == 0 ? 0x40 : 0) | m->nOutputPID >> 8);
		bPacket[2] = (BYTE)m->nOutputPID;
		bPacket[3] = (BYTE)((nCopy < 184 ? 0x30 : 0x10) | (m->nContinuity++ & 0x0f));
		if (nCopy < 184)
		{
			bPacket[4] = (BYTE)(183 - nCopy);
			if (nCopy < 183)
			{
				memset(bPacket + 5, 0xff, 183 - nCopy);
				bPacket[5] = 0;
			}
		}
		memcpy(bPacket + 188 - nCopy, m->bOutput + nOffset, nCopy);
		nOffset += nCopy;
		if (!m->Output(m->pContext, bPacket))
			m->fFailed = TRUE;
	}
}

static void WriteReady(LIVEMIXER * m)
{
	while (m->fStarted && !m->fFailed)
	{
		__int64 lnFirst = 0, lnLast = 0;
		int i;

		for (i = 0; i < m->nPairs; i++)
		{
			__int64 lnEnd = m->pair[i].fPlaced ? m->pair[i].lnNext : m->lnOutput;

			if (i == 0 || lnEnd < lnFirst)
				lnFirst = lnEnd;
			if (i == 0 || lnEnd > lnLast)
				lnLast = lnEnd;
		}
		if (lnFirst - m->lnOutput < FRAME_SAMPLES && lnLast - m->lnOutput < MAX_LAG)
			break;
		WriteBlock(m);
	}
}

static int Clip24(mad_fixed_t sample)
{
	sample += 1 << (MAD_F_FRACBITS - 24);
	if (sample >= MAD_F_ONE)
		sample = MAD_F_ONE - 1;
	else if (sample < -MAD_F_ONE)
		sample = -MAD_F_ONE;
	return (int)(sample >> (MAD_F_FRACBITS - 23));
}

// Decodes a frame and puts it at its place. lnPTS: NO_PTS when it follows the one before
static void DecodeFrame(LIVEMIXER * m, int nPair, const BYTE * pFrame, int nLength, __int64 lnPTS)
{
	LIVEPAIR * p = &m->pair[nPair];
	BYTE bBuffer[MAX_FRAME + 4 + MAD_BUFFER_GUARD];
	struct mad_pcm * pcm = &p->synth.pcm;
	int i;

	if (lnPTS != NO_PTS)
	{
		__int64 lnPlace;

		if (m->lnLastPTS != 0)			// 33 bits: the closest one to the last
			lnPTS = m->lnLastPTS + ((((lnPTS - m->lnLastPTS) & 0x1ffffffffLL) ^ 0x100000000LL) - 0x100000000LL);
		lnPlace = (lnPTS * 8 + 7) / 15;
		if (m->fStarted && (lnPlace < m->lnOutput - 48000 || lnPlace > m->lnOutput + RING_SAMPLES + 48000))
		{
			// The time has jumped: begin again
			memset(m->nRing, 0, sizeof(m->nRing));
			m->fStarted = FALSE;
			for (i = 0; i < m->nPairs; i++)
				m->pair[i].fPlaced = FALSE;
		}
		m->lnLastPTS = lnPTS;
		if (!p->fPlaced || lnPlace > p->lnNext + SAME_GRID || lnPlace < p->lnNext - SAME_GRID)
		{
			for (i = 0; i < m->nPairs; i++)	// the time stamps are rounded: take the place of the other pairs
			{
				if (i != nPair && m->pair[i].fPlaced)
				{
					__int64 lnDifference = lnPlace - m->pair[i].lnNext;
					__int64 lnFrames = (lnDifference + (lnDifference < 0 ? -FRAME_SAMPLES / 2 : FRAME_SAMPLES / 2)) / FRAME_SAMPLES;
					__int64 lnRest = lnDifference - lnFrames * FRAME_SAMPLES;

					if (lnRest > -SAME_GRID && lnRest < SAME_GRID)
					{
						lnPlace -= lnRest;
						break;
					}
				}
			}
			p->lnNext = lnPlace;
			p->fPlaced = TRUE;
		}
		if (!m->fStarted)
		{
			m->lnOutput = p->lnNext;
			m->fStarted = TRUE;
		}
	}
	else if (!p->fPlaced)
		return;

	memcpy(bBuffer, pFrame, nLength);
	memcpy(bBuffer + nLength, pFrame, 4);	// the decoder looks for the next header
	memset(bBuffer + nLength + 4, 0, MAD_BUFFER_GUARD);
	mad_stream_buffer(&p->stream, bBuffer, nLength + 4 + MAD_BUFFER_GUARD);
	p->stream.error = MAD_ERROR_NONE;
	if (mad_frame_decode(&p->frame, &p->stream) == 0)
	{
		mad_synth_frame(&p->synth, &p->frame);
		for (i = 0; i < pcm->length; i++)
		{
			__int64 lnSample = p->lnNext + i;

			if (lnSample >= m->lnOutput && lnSample < m->lnOutput + RING_SAMPLES)
			{
				int * pRing = m->nRing[lnSample & (RING_SAMPLES - 1)];

				pRing[nPair * 2] = Clip24(pcm->samples[0][i]);
				pRing[nPair * 2 + 1] = Clip24(pcm->samples[pcm->channels == 2 ? 1 : 0][i]);
			}
		}
	}
	p->lnNext += FRAME_SAMPLES;			// also a broken frame takes its time
}

// Length of a frame, 0 if this isn't one
static int GetFrameLength(LIVEMIXER * m, const BYTE * p)
{
	static const int nRates[] = {0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384, 0};

	if (p[0] != 0xff || (p[1] & 0xfe) != 0xfc || nRates[p[2] >> 4] == 0 || (p[2] >> 2 & 3) == 3)
		return 0;						// only MPEG-1 layer II
	if ((p[2] >> 2 & 3) != 1)
	{
		m->nOtherRates++;
		return 0;
	}
	return nRates[p[2] >> 4] * 3 + (p[2] >> 1 & 1);
}

static void TakeFrames(LIVEMIXER * m, int nPair)
{
	LIVEPAIR * p = &m->pair[nPair];
	int nOffset = 0;
	int i;

	while (nOffset + 4 <= p->nES)
	{
		int nLength = GetFrameLength(m, p->bES + nOffset);
		__int64 lnPTS = NO_PTS;

		if (nLength == 0)
		{
			nOffset++;
			continue;
		}
		if (nOffset + nLength + 4 > p->nES)
			break;
		if (GetFrameLength(m, p->bES + nOffset + nLength) == 0)
		{
			nOffset++;					// only looks like a header
			continue;
		}
		while (p->nPTSCount && nOffset >= p->nPTSOffset[0])
		{
			lnPTS = p->lnPTS[0];
			p->nPTSCount--;
			memmove(p->lnPTS, p->lnPTS + 1, p->nPTSCount * sizeof(p->lnPTS[0]));
			memmove(p->nPTSOffset, p->nPTSOffset + 1, p->nPTSCount * sizeof(p->nPTSOffset[0]));
		}
		m->nFrames++;
		DecodeFrame(m, nPair, p->bES + nOffset, nLength, lnPTS);
		nOffset += nLength;
	}
	memmove(p->bES, p->bES + nOffset, p->nES - nOffset);
	p->nES -= nOffset;
	for (i = 0; i < p->nPTSCount; i++)
		p->nPTSOffset[i] = max(0, p->nPTSOffset[i] - nOffset);
}

BOOL LiveMixer_Packet(LIVEMIXER * m, int nPair, const BYTE * pPacket)
{
	LIVEPAIR * p = &m->pair[nPair];
	int nStart = 4;
	int nContinuity = pPacket[3] & 0x0f;

	if (!(pPacket[3] & 0x10) || pPacket[1] & 0x80)
		return !m->fFailed;
	if (pPacket[3] & 0x20)
		nStart += 1 + pPacket[4];
	if (nStart >= 188)
		return !m->fFailed;
	if (nContinuity == p->nContinuity)	// sent twice
		return !m->fFailed;
	if (p->nContinuity != -1 && nContinuity != ((p->nContinuity + 1) & 0x0f))
	{
		p->fInPES = FALSE;				// the frame it was in is lost. The next time stamp says where to go on
		p->nES = p->nPTSCount = 0;
	}
	p->nContinuity = nContinuity;
	if (pPacket[1] & 0x40)
	{
		const BYTE * pPES = pPacket + nStart;

		p->fInPES = FALSE;
		if (nStart + 14 > 188 || pPES[0] != 0 || pPES[1] != 0 || pPES[2] != 1)
			return !m->fFailed;
		nStart += 9 + pPES[8];
		if (nStart > 188)
			return !m->fFailed;
		if (pPES[7] & 0x80 && p->nPTSCount < MAX_PTS)
		{
			p->nPTSOffset[p->nPTSCount] = p->nES;
			p->lnPTS[p->nPTSCount++] = (__int64)(pPES[9] >> 1 & 7) << 30 | (__int64)pPES[10] << 22 | (__int64)(pPES[11] >> 1) << 15 | pPES[12] << 7 | pPES[13] >> 1;
		}
		p->fInPES = TRUE;
	}
	if (!p->fInPES)
		return !m->fFailed;
	if (p->nES + 188 - nStart > sizeof(p->bES))
		p->nES = p->nPTSCount = 0;
	memcpy(p->bES + p->nES, pPacket + nStart, 188 - nStart);
	p->nES += 188 - nStart;
	TakeFrames(m, nPair);
	WriteReady(m);
	return !m->fFailed;
}
#endif PRO
