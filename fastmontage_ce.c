// fastmontage_ce.c - the same as fastscan_ce.c for the cards with an M88RS6060, see fastscan_ce.h
//
// This chip can measure a whole spectrum: 64 MHz at once in steps of 0.1875 MHz, within some 50 ms. The driver uses that too, but then
// it tries a lot of symbol rates for everything it sees, one after the other. Here the width at half the power gives the symbol rate,
// and the receiver finds the exact one itself.
//
// Each tuner has a chip of its own. What is written here is what the driver writes when it searches or tunes, in the same order
#include <windows.h>
#include <mmsystem.h>
#include <math.h>
#include "fastscan_ce.h"

#define CHIP_RECEIVER 0xD2
#define CHIP_TUNER 0x58					// in the same case, but only reached through the receiver
#define CRYSTAL 27.0					// MHz

// Registers of the receiver
#define RUN 0x00						// also the number of the chip when it's read. 1: stands still
#define CHIP_ID 0xE2					// without the lowest bit
#define VERSION 0x02					// only before a search
#define TO_TUNER 0x03					// what comes next goes to the tuner
#define POWER 0x06
#define RESET 0x07
#define STANDARD 0x08					// bit 3: DVB-S2
#define LOCK 0x0D
#define PLS_CODE 0x19					// type, long or short frames, pilots
#define OFFSET 0x5E						// two registers, low one first
#define SYMBOLRATE 0x61					// two registers, low one first
#define MEASURED_RATE 0x6D				// two registers, low one first
#define FFT_CONTROL 0x9A
#define FFT_DATA 0x9B
#define CONTROLLER 0xB2					// 1: the small processor in the chip leaves the receiver alone
#define TIMING 0xB3						// how far it has come, bit 7: it has given up

#define FFT_SIZE 480					// words, not all of them are used
#define FFT_CENTRE 224					// the tuned frequency
#define FFT_READ 64						// bytes at once, more than one byte comes from the same register
#define HALF 160						// steps on both sides of the tuned frequency that can be used
#define OVERLAP 16
#define FIRST_LO 950.0
#define LAST_LO 2150.0
#define DRIVER_TIME 900					// ms, see LetDriverTune()
#define SETTLE 15						// ms, the level control

#ifndef FAST_TRACE
#define FAST_TRACE(x)
#endif

// ---- Registers ----

static double Now()						// ms
{
	static LARGE_INTEGER liFrequency;
	LARGE_INTEGER li;

	if (liFrequency.QuadPart == 0)
		QueryPerformanceFrequency(&liFrequency);
	QueryPerformanceCounter(&li);
	return li.QuadPart * 1000.0 / liFrequency.QuadPart;
}

static BOOL Stopped(FASTCHIP * p)
{
	return (p->pfStop != NULL && *p->pfStop) || (p->hStop != NULL && WaitForSingleObject(p->hStop, 0) == WAIT_OBJECT_0) || p->nErrors > 5;
}

static BOOL Transfer(FASTCHIP * p, BYTE bChip, const BYTE * pWrite, int nWrite, BYTE * pRead, int nRead)
{
	if (p->Transfer(p->pContext, bChip, pWrite, nWrite, pRead, nRead))
	{
		p->nErrors = 0;
		return TRUE;
	}
	p->nErrors++;
	if (nRead > 0)
		memset(pRead, 0, nRead);
	return FALSE;
}

static int Get(FASTCHIP * p, int nRegister)
{
	BYTE bRegister = (BYTE)nRegister, b = 0;

	Transfer(p, CHIP_RECEIVER, &bRegister, 1, &b, 1);
	return b;
}

static void Put(FASTCHIP * p, int nRegister, int nValue)
{
	BYTE b[2];

	b[0] = (BYTE)nRegister;
	b[1] = (BYTE)nValue;
	Transfer(p, CHIP_RECEIVER, b, 2, NULL, 0);
}

static int Get16(FASTCHIP * p, int nRegister)
{
	int nLow = Get(p, nRegister);

	return Get(p, nRegister + 1) << 8 | nLow;
}

static void Put16(FASTCHIP * p, int nRegister, int nValue)
{
	Put(p, nRegister + 1, nValue >> 8 & 0xFF);
	Put(p, nRegister, nValue & 0xFF);
}

static int GetTuner(FASTCHIP * p, int nRegister)
{
	BYTE bRegister = (BYTE)nRegister, b = 0;

	Put(p, TO_TUNER, 0x12);
	Transfer(p, CHIP_TUNER, &bRegister, 1, &b, 1);
	return b;
}

static void PutTuner(FASTCHIP * p, int nRegister, int nValue)
{
	BYTE b[2];

	Put(p, TO_TUNER, 0x11);
	b[0] = (BYTE)nRegister;
	b[1] = (BYTE)nValue;
	Transfer(p, CHIP_TUNER, b, 2, NULL, 0);
}

BOOL Montage_IsChip(FASTCHIP * p)
{
	return (Get(p, RUN) & 0xFE) == CHIP_ID && p->nErrors == 0;
}

// ---- Tuning ----

// The clock of the converter: 96 MHz, or another one if a multiple of it is in the way at this frequency
static void SetClock(FASTCHIP * p, double dFrequency, double dSymbolRate, BOOL fSpectrum)
{
	static const struct { int nClock, nTuner, nReceiver; } clock[] = {{96, 0x60, 0x44}, {93, 0x5C, 0x42}, {99, 0x64, 0x46}};
	int nFrequency = (int)(dFrequency + 0.5), nBest = 0, nFarthest = 0, i;

	if (!fSpectrum && dSymbolRate >= 46.0)
		nBest = 2;
	else if (!fSpectrum)
		for (i = 0; i < 3; i++)
		{
			int nDistance = nFrequency % clock[i].nClock;

			nDistance = min(nDistance, clock[i].nClock - nDistance);
			if (nDistance > nFarthest)
			{
				nFarthest = nDistance;
				nBest = i;
			}
		}
	Put(p, POWER, 0xE0);
	PutTuner(p, 0x15, GetTuner(p, 0x15) & 0xFE);
	PutTuner(p, 0x16, clock[nBest].nTuner);
	PutTuner(p, 0x17, 0xC1);
	PutTuner(p, 0x17, 0x81);
	Sleep(5);
	Put(p, 0xA0, clock[nBest].nReceiver);
	// 144 MHz for the transport stream
	PutTuner(p, 0x1D, (GetTuner(p, 0x1D) & 0xFC) | 0x81);
	PutTuner(p, 0x1E, 0);
	PutTuner(p, 0x1F, 0);
	Sleep(1);
	Put(p, POWER, 0);
	Sleep(10);
	p->dClock = clock[nBest].nClock;
}

// To whole MHz. dWidth: what has to get through the filter
static void SetFrequency(FASTCHIP * p, double dFrequency, double dWidth)
{
	int nFrequency = (int)(max(FIRST_LO, min(LAST_LO, dFrequency)) + 0.5), nFilter = (int)(dWidth * 9 / 14 + 2), i;
	struct { int nDivider, nMode, nReference; } path[2];

	path[0].nDivider = nFrequency >= 1550 ? 2 : nFrequency >= 1070 ? 3 : 4;
	path[1].nDivider = nFrequency >= 1380 ? 2 : nFrequency >= 1070 ? 3 : 4;
	PutTuner(p, 0x5B, 0x4C);
	PutTuner(p, 0x5C, 0x54);
	PutTuner(p, 0x60, 0x4B);
	PutTuner(p, 0x41, 0x82);
	for (i = 0; i < 2; i++)
	{
		int n;

		path[i].nMode = path[i].nDivider == 2 ? 0x00 : path[i].nDivider == 3 ? 0x10 : 0x40;
		path[i].nReference = path[i].nDivider == 3 ? 10 : 19;
		n = (nFrequency * path[i].nDivider * (path[i].nReference + 8) / (int)CRYSTAL - 1024) / 2;
		PutTuner(p, 0x27 + 2 * i, (n >> 8 & 0x0F) + path[i].nMode);
		PutTuner(p, 0x28 + 2 * i, n & 0xFF);
	}
	PutTuner(p, 0x36, path[0].nReference);
	PutTuner(p, 0x39, path[1].nReference);
	PutTuner(p, 0x3D, GetTuner(p, 0x3D) & 0x7F);
	PutTuner(p, 0x2C, path[0].nReference == 19 ? 2 : 0);
	PutTuner(p, 0x40, max(6, min(43, nFilter)));
	PutTuner(p, 0x00, 1);
	PutTuner(p, 0x00, 0);
	p->dLO = nFrequency;
}

static void Stand(FASTCHIP * p)
{
	Put(p, CONTROLLER, 1);
	Put(p, RUN, 1);
}

static void Run(FASTCHIP * p)
{
	Put(p, RUN, 0);
	Put(p, CONTROLLER, 0);
}

static void Restart(FASTCHIP * p)
{
	Stand(p);
	Sleep(1);
	Run(p);
}

// ---- Spectrum ----

// Levels in dB of 2 * HALF + 1 steps, the tuned frequency is in the middle
BOOL Montage_ReadWindow(FASTCHIP * p, double dFrequency, float * pLevel)
{
	BYTE data[2 * FFT_SIZE], bData = FFT_DATA;
	int i, nTry;

	Stand(p);
	Put(p, 0x4A, 0x00);
	Put(p, 0x4D, Get(p, 0x4D) | 0x91);
	Put(p, 0x90, Get(p, 0x90) | 0x73);
	Put(p, 0x91, 0x42);
	Put(p, 0x92, 0x01);
	Put(p, 0x97, 0xB3);
	Put(p, 0x99, 0x1C);
	Put(p, 0x4B, 0x04);
	Put(p, 0x56, 0x01);
	Put(p, 0xA0, 0x44);
	Put(p, STANDARD, 0x83);
	Put(p, 0x70, 0x00);
	Put(p, 0x4D, Get(p, 0x4D) & 0xFD);
	Put(p, 0x30, 0x88);
	Run(p);
	if (p->dClock != 96)
		SetClock(p, dFrequency, 0, TRUE);
	SetFrequency(p, dFrequency, 45);
	Put16(p, OFFSET, 0);
	Put(p, 0x90, 0x70);
	Sleep(SETTLE);
	for (nTry = 0; (Get(p, LOCK) & 1) == 0; nTry++)	// the level control
	{
		if (nTry == 100 || Stopped(p))
			return FALSE;
		Sleep(5);
	}
	Put(p, FFT_CONTROL, 0x80);
	for (nTry = 0; (Get(p, FFT_CONTROL) & 0x80) != 0; nTry++)
	{
		if (nTry == 100 || Stopped(p))
			return FALSE;
		Sleep(2);
	}
	Put(p, FFT_CONTROL, 0x40);
	for (i = 0; i < 2 * FFT_SIZE && !Stopped(p); i += FFT_READ)
		Transfer(p, CHIP_RECEIVER, &bData, 1, data + i, FFT_READ);
	Put(p, FFT_CONTROL, 0x20);
	for (i = 0; i < 4; i++)
		Get(p, FFT_DATA);
	for (i = 0; i <= 2 * HALF; i++)
	{
		const BYTE * pData = data + 2 * (FFT_CENTRE - HALF + i);

		pLevel[i] = (float)(10.0 * log10(max(1, pData[1] << 8 | pData[0])));
	}
	return !Stopped(p);
}
// The same as ReadSpectrum() in fastscan_ce.c
BOOL Montage_ReadSpectrum(FASTCHIP * p, double dFirst, int nCount, float * pLevel, void (* Progress)(void * pContext, double dDone), void * pContext)
{
	float level[2 * HALF + 2];
	int nDone = 0;

	while (nDone < nCount && !Stopped(p))
	{
		int nFrom = max(0, nDone - OVERLAP), nTo, i;
		double dFrequency = floor(max(FIRST_LO, min(LAST_LO, dFirst + (nFrom + HALF - 1) * MONTAGE_STEP)) + 0.5), dSum = 0;

		// Outside of what the tuner can be tuned to the window ends later or begins earlier
		if (!Montage_ReadWindow(p, dFrequency, level))
			return FALSE;
		level[2 * HALF + 1] = level[2 * HALF];
		nTo = min(nCount, (int)((dFrequency - dFirst) / MONTAGE_STEP) + HALF);
		if (nTo <= nDone)
			nTo = nCount;
		for (i = nFrom; i < nTo; i++)
		{
			double d = max(0, min(2 * HALF, (dFirst + i * MONTAGE_STEP - dFrequency) / MONTAGE_STEP + HALF));	// between two steps
			float f = level[(int)d] + (float)(d - (int)d) * (level[(int)d + 1] - level[(int)d]);

			if (i < nDone)
				dSum += (pLevel[i] - f) / (nDone - nFrom);	// the gain isn't the same for both
			else
				pLevel[i] = f + (float)dSum;
		}
		nDone = nTo;
		if (Progress != NULL)
			Progress(pContext, (double)nDone / nCount);
	}
	return !Stopped(p);
}

// ---- Lock ----

// The first one is for a symbol rate that is only known roughly, the second one for the exact one. Register and value
static const BYTE bRough[][2] = {{0x04, 0x00}, {0x8A, 0x01}, {0x16, 0xA7}, {0x30, 0x88}, {0x4A, 0x80}, {0x4D, 0x91}, {0x63, 0x60}, {0x64, 0x30}, {0x65, 0x40}, {0x68, 0x26},
	{0x69, 0x4C}, {0xAE, 0x09}, {0x22, 0x01}, {0x23, 0x00}, {0x24, 0x00}, {0x27, 0x07}, {0x9C, 0x31}, {0x9D, 0xC1}, {0xC3, 0x10}, {0xC4, 0x08}, {0xC5, 0xF0}, {0xC6, 0x40},
	{0xCB, 0xF4}, {0xCA, 0x00}, {0x85, 0x08}, {0x08, 0x47}, {0xF0, 0x03}, {0xFA, 0x01}, {0xF2, 0x00}, {0xFA, 0x00}, {0xE6, 0x00}, {0xE7, 0x03}, {0x08, 0x43}, {0xE0, 0xF8},
	{0x00, 0x00}, {0xBD, 0x83}, {0xBE, 0xA1}};
static const BYTE bExact[][2] = {{0x04, 0x00}, {0x8A, 0x01}, {0x16, 0xA7}, {0x30, 0x88}, {0x4A, 0x80}, {0x4D, 0x91}, {0xAE, 0x09}, {0x22, 0x01}, {0x23, 0x00}, {0x24, 0x00},
	{0x27, 0x07}, {0x9C, 0x31}, {0x9D, 0xC1}, {0xCB, 0xF4}, {0xCA, 0x00}, {0x7F, 0x04}, {0x78, 0x0C}, {0x85, 0x08}, {0x08, 0x47}, {0xF0, 0x03}, {0xFA, 0x01}, {0xF2, 0x00},
	{0xFA, 0x00}, {0xE6, 0x00}, {0xE7, 0xF3}, {0x08, 0x43}, {0xE0, 0xF8}, {0x00, 0x00}, {0xBD, 0x83}, {0xBE, 0xA1}};

// fDecodes: it also has to get packets. Otherwise it's enough that it has found the frames of DVB-S2
BOOL Montage_IsLocked(FASTCHIP * p, BOOL fDecodes)
{
	int nLock = Get(p, LOCK), nMask = fDecodes ? 0x8F : 0x0F;

	if (nLock == 0xFF)					// while it starts
		return FALSE;
	p->fDVBS2 = (Get(p, STANDARD) & 0x08) != 0;
	return p->fDVBS2 ? (nLock & nMask) == nMask : (nLock & 0xF7) == 0xF7;
}

// Twice, and with a symbol rate that can be the one it was told
static BOOL IsRight(FASTCHIP * p, double dSymbolRate, BOOL fDecodes)
{
	double d;

	if (!Montage_IsLocked(p, fDecodes))
		return FALSE;
	Sleep(10);
	d = Get16(p, MEASURED_RATE) * p->dClock / 65536;
	return Montage_IsLocked(p, FALSE) && fabs(d / dSymbolRate - 1) < 0.35;	// a weak one can't always get the packets
}

// Windows lets the driver tune again to what the source module had asked for, half a second after it sees the first lock. That takes
// the chip away, and even reading a register in the middle of it would lead the driver astray. So it gets the time for that once.
// Finish() returns when the driver doesn't work on the chip any more
static BOOL LetDriverTune(FASTCHIP * p)
{
	int nSymbolRate = Get16(p, SYMBOLRATE);
	double dStart = Now();

	while (Now() - dStart < DRIVER_TIME)
	{
		if (Stopped(p))
			return FALSE;
		Sleep(20);
	}
	if (p->Finish != NULL)
		p->Finish(p->pContext);
	// If it hasn't done that, the lock was too short. There are some without it, so not more than two times
	if (Get16(p, SYMBOLRATE) != nSymbolRate || ++p->nWaited == 2)
		p->fTunedAgain = TRUE;
	FAST_TRACE(("driver: %04X was %04X, %.0f ms\n", Get16(p, SYMBOLRATE), nSymbolRate, Now() - dStart));
	p->dClock = 0;
	return !Stopped(p);
}

// fExact: the symbol rate is right. Otherwise the receiver looks for it. fDecodes: it has to get packets. That it sees symbols at all
// takes 15 ms with a wide one and 50 ms with 4 MHz. If it doesn't there is nothing it could receive
BOOL Montage_TryLock(FASTCHIP * p, double dFrequency, double dSymbolRate, BOOL fExact, BOOL fDecodes, double dTime)
{
	int i, nLock, nShift = fExact && dSymbolRate < 5 ? 3 : 0;
	double dStart;

	Put(p, RESET, 0x80);
	Put(p, RESET, 0x00);
	Put(p, 0xF5, 0x00);
	Put(p, CONTROLLER, 1);
	Put(p, RUN, fExact ? 1 : 0);
	SetClock(p, dFrequency, dSymbolRate, FALSE);
	SetFrequency(p, dFrequency + nShift, dSymbolRate);
	for (i = 0; i < (fExact ? sizeof(bExact) : sizeof(bRough)) / 2; i++)
		if (fExact)
			Put(p, bExact[i][0], bExact[i][1]);
		else
			Put(p, bRough[i][0], bRough[i][1]);
	Put(p, 0x4D, Get(p, 0x4D) & 0xFD);
	if (fExact)
	{
		Put(p, 0x08, Get(p, 0x08) & 0x7F);
		Put(p, 0xC9, Get(p, 0xC9) | 0x08);
		Put(p, 0xC3, 0x08);
		Put(p, 0xC8, dSymbolRate <= 3 ? 0x20 : dSymbolRate <= 10 ? 0x10 : 0x06);
		Put(p, 0xC4, 0x08);
		Put(p, 0xC7, 0x00);
	}
	else
	{
		Put(p, 0xC3, 0x08);
		Put(p, 0xC8, 0x02);
		Put(p, 0xC4, 0x04);
		Put(p, 0xC7, dSymbolRate <= 5 ? 0x0B : 0x16);
	}
	Put16(p, SYMBOLRATE, (int)(dSymbolRate * 65536 / p->dClock + 0.5));
	if (fExact)
	{
		Put(p, 0x76, Get(p, 0x76) & 0x7F);
		Put(p, 0x08, Get(p, 0x08) & 0xBB);	// DVB-S and DVB-S2
	}
	else
		Put(p, 0x08, Get(p, 0x08) & 0x3B);
	Put(p, 0xE0, 0xF8);
	if (!fExact && dSymbolRate <= 5)
	{
		Put(p, 0xC0, 0x04);
		Put(p, 0x8A, 0x09);
		Put(p, 0x8B, 0x22);
		Put(p, 0x8C, 0x88);
	}
	Put16(p, OFFSET, (int)floor((p->dLO - dFrequency) * 65536 / p->dClock + 0.5));
	Run(p);
	p->fTiming = FALSE;
	dStart = Now();
	while (!Stopped(p) && Now() - dStart < dTime)
	{
		Sleep(5);
		if (IsRight(p, dSymbolRate, fDecodes))
			return p->fTunedAgain || (LetDriverTune(p) && Montage_TryLock(p, dFrequency, dSymbolRate, fExact, fDecodes, dTime));
		nLock = Get(p, LOCK);
		if (nLock != 0xFF && (nLock & 0x02))
			p->fTiming = TRUE;
		if (!p->fTiming && Now() - dStart > 60 + 700 / dSymbolRate)
			return FALSE;
		FAST_TRACE(("        %3.0f ms: %02X %02X\n", Now() - dStart, Get(p, LOCK), Get(p, TIMING)));
	}
	return FALSE;
}

// How fast the packets leave the chip. Too slow and some are missing, too fast and the card doesn't get them
static void SetOutput(FASTCHIP * p, const FASTCARRIER * pCarrier)
{
	static const BYTE bBits[] = {0, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 3, 3, 3, 3, 3, 3, 4, 4, 4, 4, 4, 4, 5, 5, 5, 5, 5, 5, 5, 5};
	static const float fRate[] = {1, 0.25f, 0.334f, 0.4f, 0.5f, 0.6f, 0.667f, 0.75f, 0.8f, 0.834f, 0.889f, 0.9f, 0.6f, 0.667f, 0.75f, 0.834f, 0.889f, 0.9f, 0.667f, 0.75f, 0.8f, 0.834f, 0.889f, 0.9f,
		0.75f, 0.8f, 0.834f, 0.889f, 0.9f, 1, 1, 1};
	int nMODCOD = pCarrier->nMODCOD & 31, nDivider;
	double dRate = pCarrier->dSymbolRate / 8 * (!pCarrier->fDVBS2 ? 1.75 : nMODCOD == 0 ? 5 : bBits[nMODCOD] * fRate[nMODCOD]);	// MB/s

	nDivider = max(8, min(24, (int)((GetTuner(p, 0x16) + 32) * 1.125 / max(6, dRate * 1.05))));
	if (nDivider == 12 || nDivider == 13)	// the driver never uses these
		nDivider = 11;
	if (nDivider == 19 || nDivider == 20)
		nDivider = 18;
	Put(p, 0x9D, Get(p, 0x9D) | 0x08);
	Put(p, 0xFE, (Get(p, 0xFE) & 0xF0) | (nDivider / 2 - 1) >> 2);
	Put(p, 0xEA, ((nDivider / 2 - 1) << 6 & 0xC0) | (nDivider - nDivider / 2 - 1));
}

void Montage_ReadCarrier(FASTCHIP * p, FASTCARRIER * pCarrier)
{
	int nCode = Get(p, PLS_CODE);

	pCarrier->dSymbolRate = Get16(p, MEASURED_RATE) * p->dClock / 65536;
	Put(p, OFFSET - 1, Get(p, OFFSET - 1) & 0xF8);
	pCarrier->dFrequency = p->dLO - (short)Get16(p, OFFSET) * p->dClock / 65536;
	pCarrier->fDVBS2 = p->fDVBS2;
	pCarrier->nMODCOD = p->fDVBS2 && nCode < 128 ? nCode >> 2 : 0;
}

// At the limit the error correction can only cope with some of the frames. Then nothing useful can be read
BOOL Montage_IsWeak(FASTCHIP * p)
{
	int i, nGood = 0;

	for (i = 0; i < 20 && (i < 5 || nGood < i); i++)
	{
		if (Montage_IsLocked(p, TRUE))
			nGood++;
		Sleep(10);
	}
	FAST_TRACE(("weak: %d of %d\n", nGood, i));
	return nGood < i / 2;
}

// Montage_TryLock() with fExact has just found it
void Montage_StartPackets(FASTCHIP * p, const FASTCARRIER * pCarrier)
{
	if (pCarrier->fDVBS2)
	{
		Put(p, 0xCA, (Get(p, 0xCA) & 0xF7) | (Get(p, 0x89) & 0x80) >> 4 | 0x02);
		Put(p, 0xF9, 0x01);
	}
	SetOutput(p, pCarrier);
	FAST_TRACE(("PACKETS %.3f %d: %02X FE %02X EA %02X 9D %02X 16 %02X\n", pCarrier->dFrequency, pCarrier->nMODCOD, Get(p, LOCK), Get(p, 0xFE), Get(p, 0xEA), Get(p, 0x9D), GetTuner(p, 0x16)));
}

BOOL Montage_Open(FASTCHIP * p)
{
	if (!Montage_IsChip(p) || Get(p, VERSION) != 0)
		return FALSE;
	p->dClock = 0;
	p->fTiming = p->fDVBS2 = p->fTunedAgain = FALSE;
	p->nWaited = 0;
	if (Montage_IsLocked(p, FALSE) && !LetDriverTune(p))
		return FALSE;
	timeBeginPeriod(1);
	p->fOpen = TRUE;
	return TRUE;
}

// The next tuning by the driver writes everything again that has been changed here
void Montage_Close(FASTCHIP * p)
{
	Put(p, FFT_CONTROL, 0x20);
	Restart(p);
	timeEndPeriod(1);
}
