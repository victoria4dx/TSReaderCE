// fastscan_ce.c - searches the transponders with the receiver chip of the tuner itself, see fastscan_ce.h
//
// The driver's own search tries to lock everywhere, one step after the other. This one looks first: the receiver measures the
// level in a narrow part of the band, 2 ms for each step of 0.5 MHz, and the transponders can be seen in that. The width at half
// the power is the symbol rate. So the receiver only has to be told to lock where there is something, and with nearly the right
// numbers it takes some 50 ms.
//
// The chips have two halves, for two tuners of the card. Only the registers of the own half are written
#include <windows.h>
#include <mmsystem.h>
#include <math.h>
#include "fastscan_ce.h"

#define CHIP_RECEIVER 0xD0				// STV0910
#define CHIP_TUNER 0xC0					// STV6120
#define CRYSTAL 30.0					// MHz, of both

// Registers of the STV0910. The ones of a half: F400 to F5FF for the first one, F200 to F3FF for the second one
#define REG_ID 0xF100
#define CHIP_ID 0x51
#define REG_PLL 0xF1B3					// three registers
#define REG_TSTTSRS 0xFF6D				// one bit for each half, set: DVB-S doesn't get through
#define AGCIQIN1 0x00E
#define DEMOD 0x010
#define DMDMODCOD 0x011
#define DSTATUS 0x012
#define DMDCFGMD 0x014
#define DMDISTATE 0x016
#define DMDSTATE 0x01B
#define DMDCFG4 0x01F
#define AGC2O 0x02C
#define AGC2REF 0x02D
#define AGC2I1 0x036
#define CARCFG 0x038
#define BCLC 0x03A
#define CARFREQ 0x03D
#define CARHDR 0x03E
#define CFRUP1 0x042
#define CFRLOW1 0x046
#define CFRINIT1 0x048
#define CFR2 0x04C
#define SFRINIT1 0x05E
#define SFRUP1 0x060
#define SFRLOW1 0x062
#define SFR3 0x064
#define TMGREG2 0x068
#define HAS_CARRIER 0xE0				// in DSTATUS: the carrier, and the symbols twice
#define NOSDATA 0x080
#define NOSHEADER 0x084
#define PLROOT2 0x0AC
#define VITSCALE 0x132
#define FECM 0x133
#define VTH12 0x134
#define PRVIT 0x13C
#define VSTATUSVIT 0x13E
#define PDELCTRL1 0x150
#define PDELSTATUS1 0x169
#define TSCFGH 0x172

#define CFGMD_LOCK 0xC9					// DVB-S2 and DVB-S, finds the frequency and the symbol rate
#define CFGMD_LEVEL 0xC1

#ifndef FAST_TRACE
#define FAST_TRACE(x)
#endif

#define FIRST_LO 940.0
#define LAST_LO 2160.0
#define STEP 0.5						// MHz
#define WINDOW 20.0						// MHz on both sides of the tuned frequency
#define OVERLAP 2.0
#define BORDER 40.0						// also looked at outside of the range, for the transponders at its ends
#define NARROW 7.5						// MHz, these are looked at more closely
#define GROUP 12.0						// this may be some narrow ones beside each other
#define FINE 4.0						// needs small steps
#define NARROWEST 0.8
#define MAX_CANDIDATES 2048				// with those from closer looks: a band full of narrow ones has hundreds
#define MAX_BINS 8192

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

static void Pause(double dTime)			// ms
{
	double dEnd = Now() + dTime;

	if (dTime >= 2.0)
		Sleep((DWORD)(dTime - 1.0));
	while (Now() < dEnd)
		;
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

static BOOL ReadRegister(FASTCHIP * p, int nRegister, BYTE * pData, int nCount)
{
	BYTE b[2];

	b[0] = (BYTE)(nRegister >> 8);
	b[1] = (BYTE)nRegister;
	return Transfer(p, CHIP_RECEIVER, b, 2, pData, nCount);
}

static BOOL WriteRegister(FASTCHIP * p, int nRegister, const BYTE * pData, int nCount)
{
	BYTE b[16];

	b[0] = (BYTE)(nRegister >> 8);
	b[1] = (BYTE)nRegister;
	memcpy(b + 2, pData, nCount);
	return Transfer(p, CHIP_RECEIVER, b, nCount + 2, NULL, 0);
}

static int Get(FASTCHIP * p, int nRegister)
{
	BYTE b = 0;

	ReadRegister(p, p->nBase + nRegister, &b, 1);
	return b;
}

static int Get16(FASTCHIP * p, int nRegister)
{
	BYTE b[2] = {0};

	ReadRegister(p, p->nBase + nRegister, b, 2);
	return b[0] << 8 | b[1];
}

static void Put(FASTCHIP * p, int nRegister, int nValue)
{
	BYTE b = (BYTE)nValue;

	WriteRegister(p, p->nBase + nRegister, &b, 1);
}

static void Put16(FASTCHIP * p, int nRegister, int nValue)
{
	BYTE b[2];

	b[0] = (BYTE)(nValue >> 8);
	b[1] = (BYTE)nValue;
	WriteRegister(p, p->nBase + nRegister, b, 2);
}

// Offsets and symbol rates are parts of the clock of the chip
static int Units(FASTCHIP * p, double dMHz)
{
	return max(-32767, min(32767, (int)floor(dMHz * 65536.0 / p->dClock + 0.5)));
}

// What is changed here and has to get its old value again
static struct { short nRegister, nCount; } saved[] = {{DEMOD, 1}, {DMDCFGMD, 1}, {AGC2O, 1}, {AGC2REF, 1}, {CARCFG, 1}, {BCLC, 1}, {CARFREQ, 1}, {CARHDR, 1},
	{CFRUP1, 2}, {CFRLOW1, 2}, {CFRINIT1, 2}, {SFRINIT1, 2}, {SFRUP1, 2}, {SFRLOW1, 2}, {PLROOT2, 3}, {DMDCFG4, 1}, {VITSCALE, 1}, {FECM, 1}, {VTH12, 4}, {VTH12 + 4, 2}, {PRVIT, 1},
	{PDELCTRL1, 1}};
#define SAVED (sizeof(saved) / sizeof(saved[0]))

// What a half of the STV6120 is tuned to, in MHz
static double ReadTuner(FASTCHIP * p, int nPath, double * pdOscillator)
{
	BYTE b[5] = {0}, bRegister = nPath == 0 ? 0x0C : 0x02;
	double dRatio;

	if (!Transfer(p, CHIP_TUNER, &bRegister, 1, b, 4))
		return 0;
	bRegister += 4;
	if (!Transfer(p, CHIP_TUNER, &bRegister, 1, b + 4, 1))
		return 0;
	dRatio = (b[0] | (b[1] & 1) << 8) + (b[1] >> 1 | b[2] << 7 | (b[3] & 7) << 15) / 262144.0;
	if (pdOscillator != NULL)
		*pdOscillator = dRatio * CRYSTAL / 2;
	return dRatio * CRYSTAL / 2 / (2 << (b[4] >> 5 & 3));
}

BOOL Fast_Open(FASTCHIP * p, double dFrequency, double dSymbolRate)
{
	BYTE b[4] = {0};
	BYTE * pData = p->bSaved;
	int i;

	p->fOpen = FALSE;
	p->nErrors = 0;
	if (p->fMontage)
		return Montage_Open(p);
	p->nBase = p->nPath == 0 ? 0xF400 : 0xF200;
	if (!ReadRegister(p, REG_ID, b, 1) || b[0] != CHIP_ID)
		return FALSE;
	if (!ReadRegister(p, REG_PLL, b, 3) || (b[0] & 7) == 0 || (b[2] & 0x3F) == 0)
		return FALSE;
	p->dClock = CRYSTAL * b[1] / (b[2] & 0x3F) / (b[0] & 7);
	if (p->dClock < 100.0 || p->dClock > 150.0)
		return FALSE;
	// The other half may be receiving something for somebody else. So this one has to be tuned as the source module has done it
	if (fabs(ReadTuner(p, p->nPath, NULL) - dFrequency) > 6.0 || abs(Get16(p, SFRINIT1) - Units(p, dSymbolRate)) > 2 + Units(p, dSymbolRate) / 50)
		return FALSE;
	for (i = 0; i < SAVED; i++)
	{
		if (!ReadRegister(p, p->nBase + saved[i].nRegister, pData, saved[i].nCount))
			return FALSE;
		pData += saved[i].nCount;
	}
	// Nothing of a certain stream or a scrambled frame header
	Put(p, PDELCTRL1, Get(p, PDELCTRL1) & ~0x21);
	b[0] = b[1] = 0;
	b[2] = 1;
	WriteRegister(p, p->nBase + PLROOT2, b, 3);
	// Both halves have a bit in this one, so it's only written if it has to be. The driver sets it again with the next tuning
	ReadRegister(p, REG_TSTTSRS, b, 1);
	if (b[0] & (1 << p->nPath))
	{
		b[0] &= ~(1 << p->nPath);
		WriteRegister(p, REG_TSTTSRS, b, 1);
	}
	timeBeginPeriod(1);
	p->fOpen = TRUE;
	return TRUE;
}

void Fast_Close(FASTCHIP * p)
{
	BYTE * pData = p->bSaved;
	int i;

	if (!p->fOpen)
		return;
	p->fOpen = FALSE;
	p->nErrors = 0;
	if (p->fMontage)
	{
		Montage_Close(p);
		return;
	}
	Put(p, DMDISTATE, 0x5C);			// stops it
	for (i = 0; i < SAVED; i++)
	{
		WriteRegister(p, p->nBase + saved[i].nRegister, pData, saved[i].nCount);
		pData += saved[i].nCount;
	}
	timeEndPeriod(1);
}

// ---- STV6120 ----

// The filter lets through 5 + nFilter MHz on both sides, up to 36 MHz. The driver opens the way to this chip for each access
static BOOL SetTuner(FASTCHIP * p, double dFrequency, int nFilter)
{
	static double dLimit[] = {2472, 2700, 3021, 3387, 3845, 4394};	// MHz of the oscillator
	static BYTE bCurrent[] = {0, 1, 2, 3, 5, 6, 7};
	int nDivider, nFirst = p->nPath == 0 ? 0x0C : 0x02, nInteger, nFraction, i, nTry;	// both halves have the same registers
	double dOther = 0, dRatio;
	BYTE b[6], bStatus = 0xFF;

	dFrequency = max(FIRST_LO, min(LAST_LO, dFrequency));
	nDivider = dFrequency <= 1190.0 ? 4 : 2;
	// The oscillators of the two halves disturb each other when they are at nearly the same frequency
	if (ReadTuner(p, 1 - p->nPath, &dOther) > 0 && fabs(dOther / nDivider - dFrequency) < 2.0)
		dFrequency = dOther / nDivider + (dFrequency < dOther / nDivider ? -2.0 : 2.0);
	dRatio = dFrequency * nDivider / (CRYSTAL / 2);
	nInteger = (int)dRatio;
	nFraction = min(262143, (int)((dRatio - nInteger) * 262144.0 + 0.5));
	for (i = 0; i < 6 && dFrequency * nDivider > dLimit[i]; i++)
		;
	b[0] = (BYTE)nFirst;
	b[1] = (BYTE)nInteger;
	b[2] = (BYTE)((nFraction & 0x7F) << 1 | (nInteger >> 8 & 1));
	b[3] = (BYTE)(nFraction >> 7);
	b[4] = (BYTE)(bCurrent[i] << 4 | 0x08 | nFraction >> 15);
	b[5] = (BYTE)((nDivider == 4 ? 0x20 : 0) | max(0, min(31, nFilter)));
	if (!Transfer(p, CHIP_TUNER, b, 6, NULL, 0))
		return FALSE;
	p->dLO = (nInteger + nFraction / 262144.0) * (CRYSTAL / 2) / nDivider;
	b[0] = (BYTE)(nFirst + 6);
	b[1] = 0x0E;						// adjusts the oscillator and the filter
	if (!Transfer(p, CHIP_TUNER, b, 2, NULL, 0))
		return FALSE;
	for (nTry = 0; nTry < 20; nTry++)
	{
		if (!Transfer(p, CHIP_TUNER, b, 1, &bStatus, 1))
			return FALSE;
		if ((bStatus & 0x07) == 0x01)	// ready, and it's locked
			return TRUE;
	}
	return FALSE;
}

// ---- Spectrum ----

// The receiver as a level meter for a band of this width. A fast level control, else each step would take 5 ms more
static void StartMeter(FASTCHIP * p, double dWidth)
{
	Put(p, DMDISTATE, 0x5C);
	Put(p, DMDCFGMD, CFGMD_LEVEL);
	Put(p, CARCFG, 0x06);
	Put(p, BCLC, 0);
	Put(p, CARFREQ, 0);
	Put(p, AGC2REF, 0x38);
	Put(p, AGC2O, 0x5E);
	Put16(p, SFRINIT1, Units(p, dWidth));
}

// dB, only good for comparing with others. dOffset: MHz from the tuned frequency
static float ReadLevel(FASTCHIP * p, double dOffset, double dWait)
{
	int nGain;

	Put16(p, CFRINIT1, Units(p, dOffset));
	Put(p, DMDISTATE, 0x18);
	if (dWait > 0)
		Pause(dWait);
	nGain = Get16(p, AGC2I1);
	return (float)(-20.0 * log10(max(1, nGain) / 3000.0));
}

static int CompareLevels(const void * p1, const void * p2)
{
	float f1 = *(const float *)p1, f2 = *(const float *)p2;

	return f1 < f2 ? -1 : f1 > f2;
}

static float Median(const float * pLevel, int nFrom, int nTo)
{
	float f[512];
	int i, nCount = 0, nStep = (nTo - nFrom) / 512 + 1;

	for (i = nFrom; i <= nTo; i += nStep)
		f[nCount++] = pLevel[i];
	qsort(f, nCount, sizeof(float), CompareLevels);
	return f[nCount / 2];
}

#define OUTLIER 2.5						// dB
#define ROUGH 1.0						// dB, usually it's 0.6
#define PART 20							// steps

// Something that is only there for a moment doesn't count, for example a transmitter nearby: where neighbouring steps are very
// different everything is measured twice more, elsewhere only what stands out
static void CalmDown(FASTCHIP * p, float * pLevel, int nCount, double dFirst)
{
	float sweep[2 * (int)(WINDOW / STEP) + 1][3], f[PART];
	BOOL fAgain[2 * (int)(WINDOW / STEP) + 1];
	int i, j, nFrom;

	for (nFrom = 0; nFrom < nCount; nFrom += PART)
	{
		int nTo = min(nCount, nFrom + PART), n = 0;
		BOOL fRough;

		for (i = max(1, nFrom); i < min(nCount - 1, nTo); i++)
			f[n++] = (float)fabs(pLevel[i] - (pLevel[i - 1] + pLevel[i + 1]) / 2);
		fRough = n > 4 && Median(f, 0, n - 1) > ROUGH;
		for (i = nFrom; i < nTo; i++)
			fAgain[i] = fRough || fabs(pLevel[i] - Median(pLevel, max(0, i - 2), min(nCount - 1, i + 2))) > OUTLIER;
	}
	for (i = 0; i < nCount; i++)
		sweep[i][0] = pLevel[i];
	for (j = 1; j < 3; j++)				// not at once, as such a thing takes some time
		for (i = 0; i < nCount && !Stopped(p); i++)
			if (fAgain[i])
				sweep[i][j] = ReadLevel(p, dFirst + i * STEP - p->dLO, 0);
	for (i = 0; i < nCount && !Stopped(p); i++)
		if (fAgain[i])
			pLevel[i] = Median(sweep[i], 0, 2);
}

// Fills pLevel from dFirst on. The tuned frequency moves on, and with it the gain of the STV6120, so the parts are made to fit
static BOOL ReadSpectrum(FASTCHIP * p, double dFirst, int nCount, float * pLevel, void (* Progress)(void * pContext, double dDone), void * pContext)
{
	int nWindow = (int)(2 * WINDOW / STEP), nOverlap = (int)(OVERLAP / STEP), nDone = 0;
	float level[2 * (int)(WINDOW / STEP) + 1];

	while (nDone < nCount && !Stopped(p))
	{
		int nFrom = max(0, nDone - nOverlap), nTo = min(nCount, nDone + nWindow - nOverlap), i;
		double dSum = 0;

		if (!SetTuner(p, dFirst + (nFrom + nTo - 1) / 2.0 * STEP, 31))
			return FALSE;
		StartMeter(p, STEP);
		Pause(8);						// the level control of the STV6120
		ReadLevel(p, dFirst + nFrom * STEP - p->dLO, 5);
		for (i = nFrom; i < nTo && !Stopped(p); i++)
			level[i - nFrom] = ReadLevel(p, dFirst + i * STEP - p->dLO, 0);
		CalmDown(p, level, nTo - nFrom, dFirst + nFrom * STEP);
		for (i = nFrom; i < nDone; i++)
			dSum += (pLevel[i] - level[i - nFrom]) / (nDone - nFrom);
		for (i = nDone; i < nTo; i++)
			pLevel[i] = level[i - nFrom] + (float)dSum;
		nDone = nTo;
		if (Progress != NULL)
			Progress(pContext, (double)nDone / nCount);
	}
	return !Stopped(p);
}

#define PROMINENCE 2.5f					// dB from the gap between two carriers up to the level of the lower one
#define FINE_PROMINENCE 3.5f			// and in small steps too
#define WIDE_PROMINENCE 4.0f			// the noise makes the level of a wide carrier uneven
#define WIDE 8.0						// MHz
#define HEIGHT 3.0f						// dB, less than that can't be received anyway
#define LEVEL_STEP 0.5f

typedef struct tagFINDER
{
	const float * pLevel;				// smoothed
	int nCount;
	double dFirst, dStep;
	FASTCANDIDATE * pCandidates;
	int nFound, nMaximum;
} FINDER;

static float Power(float fLevel)
{
	return (float)pow(10.0, fLevel / 10.0);
}

// Where the level crosses fEdge between nInside and nValley, in bins. Seen from the valley, as the noise makes holes into the hill
static double Crossing(FINDER * f, int nInside, int nValley, float fEdge)
{
	int nDirection = nValley < nInside ? 1 : -1, i;

	for (i = nValley; i != nInside && f->pLevel[i] < fEdge; i += nDirection)
		;
	if (i == nValley)
		return i;
	return i - nDirection * (f->pLevel[i] - fEdge) / max(0.01, f->pLevel[i] - f->pLevel[i - nDirection]);
}

// The same more exactly: how much power there is between nValley and the flat part that begins at nFlat, against the level there.
// The valley can be far away where nothing is beside the carrier, and all the noise up to there would count too. So it's not more than
// nMost away from the flat part, and the level there is the average of some steps
static double Edge(FINDER * f, int nValley, int nFlat, int nFlatWidth, int nMost)
{
	int nDirection = nValley < nFlat ? 1 : -1, nSteps, i;
	double dNoise = 0, dFlat = 0, dSum = 0;

	nSteps = min(8, max(0, abs(nFlat - nValley) - nMost) + 1);
	if (abs(nFlat - nValley) > nMost)
		nValley = nFlat - nDirection * nMost;
	for (i = 0; i < nSteps; i++)
		dNoise += Power(f->pLevel[nValley - i * nDirection]) / nSteps;

	for (i = 0; i < nFlatWidth; i++)
		dFlat += Power(f->pLevel[nFlat + i * nDirection]) / nFlatWidth;
	if (dFlat <= dNoise)
		return nValley;
	for (i = nValley; i != nFlat; i += nDirection)
		dSum += max(0, min(1.2, (Power(f->pLevel[i]) - dNoise) / (dFlat - dNoise)));
	return nFlat - nDirection * (dSum + 0.5);
}

// nFrom to nTo is a hill that isn't divided any more, with what is around it. It starts at fBase
static void AddCandidate(FINDER * f, int nFrom, int nTo, float fBase)
{
	float fPeak = -1000, fTopLeft, fTopRight;
	int i, nPeak = nFrom, nLeft, nRight, nTry;
	double dLeft = 0, dRight = 0;

	for (i = nFrom; i <= nTo; i++)
		if (f->pLevel[i] > fPeak)
		{
			fPeak = f->pLevel[i];
			nPeak = i;
		}
	if (fPeak - fBase < HEIGHT || f->nFound == f->nMaximum)
		return;
	// The lowest level on each side, but not beyond the next hill
	nLeft = nRight = nPeak;
	for (i = nPeak; i >= max(0, nFrom - 6); i--)
		if (f->pLevel[i] < f->pLevel[nLeft])
			nLeft = i;
	for (i = nPeak; i <= min(f->nCount - 1, nTo + 6); i++)
		if (f->pLevel[i] < f->pLevel[nRight])
			nRight = i;
	// It may be higher at one end than at the other, so each edge is compared with what is beside it
	fTopLeft = fTopRight = fPeak - 1;
	for (nTry = 0; nTry < 4; nTry++)
	{
		int nQuarter, nSlope;

		dLeft = Crossing(f, nPeak, nLeft, 10.0f * (float)log10((Power(fTopLeft) + Power(f->pLevel[nLeft])) / 2));
		dRight = Crossing(f, nPeak, nRight, 10.0f * (float)log10((Power(fTopRight) + Power(f->pLevel[nRight])) / 2));
		nSlope = (int)((dRight - dLeft) * 0.1);
		nQuarter = (int)((dRight - dLeft) * 0.25);
		i = min(nPeak, (int)ceil(dLeft) + nSlope);
		fTopLeft = Median(f->pLevel, i, max(i, min((int)dRight, i + nQuarter)));
		i = max(nPeak, (int)dRight - nSlope);
		fTopRight = Median(f->pLevel, min(i, max((int)ceil(dLeft), i - nQuarter)), i);
	}
	i = (int)((dRight - dLeft) * 0.2 + 0.5);
	if (i >= 2)
	{
		int nFirst = (int)ceil(dLeft) + i, nLast = (int)dRight - i, nFlat = max(1, (nLast - nFirst + 1) / 3);
		int nMost = i + (int)((dRight - dLeft) * 0.3) + 3;	// more than the slope with 35 % roll-off

		dLeft = Edge(f, nLeft, nFirst, nFlat, nMost);
		dRight = Edge(f, nRight, nLast, nFlat, nMost);
	}
	f->pCandidates[f->nFound].dFrequency = f->dFirst + (dLeft + dRight) / 2 * f->dStep;
	f->pCandidates[f->nFound].dWidth = (dRight - dLeft) * f->dStep;
	f->pCandidates[f->nFound].dLevel = (fTopLeft + fTopRight) / 2;
	f->pCandidates[f->nFound].dHeight = (fTopLeft + fTopRight) / 2 - max(f->pLevel[nLeft], f->pLevel[nRight]);
	f->nFound++;
}

// The highest level that three steps beside each other have. A single one can be noise
static float Top(FINDER * f, int nFrom, int nTo)
{
	float fTop = -1000;
	int i;

	for (i = nFrom; i <= nTo; i++)
	{
		int nFirst = min(i, max(nFrom, nTo - 2)), nLast = min(nTo, nFirst + 2);
		float fLowest = min(f->pLevel[nFirst], min(f->pLevel[(nFirst + nLast) / 2], f->pLevel[nLast]));

		fTop = max(fTop, fLowest);
	}
	return fTop;
}

// Raises the level until what is above it falls into several parts, each of them is examined in the same way then
static void Divide(FINDER * f, int nFrom, int nTo, float fBase)
{
	int nBegin = nFrom, nEnd = nTo;		// of the hill
	float fLevel = fBase;

	for (;;)
	{
		int nParts = 0, nStart = -1, nFirst[2] = {0}, nLast[2] = {0}, i;

		fLevel += LEVEL_STEP;
		for (i = nFrom; i <= nTo + 1; i++)
		{
			BOOL fAbove = i <= nTo && f->pLevel[i] > fLevel;

			if (fAbove && nStart < 0)
				nStart = i;
			else if (!fAbove && nStart >= 0)
			{
				if (Top(f, nStart, i - 1) - fLevel >= ((i - nStart) * f->dStep > WIDE ? WIDE_PROMINENCE : f->dStep < 0.2 ? FINE_PROMINENCE : PROMINENCE))
				{
					nFirst[min(nParts, 1)] = nStart;
					nLast[min(nParts, 1)] = i - 1;
					if (nParts == 1)			// there are at least two: this one, and all that comes after the first one
						nLast[1] = nTo;
					nParts++;
				}
				nStart = -1;
			}
			if (nParts == 2)
				break;
		}
		if (nParts == 0)
		{
			AddCandidate(f, nBegin, nEnd, fBase);
			return;
		}
		if (nParts == 2)
		{
			Divide(f, nFirst[0], nLast[0], fLevel);
			Divide(f, nFirst[1], nLast[1], fLevel - LEVEL_STEP);
			return;
		}
		nFrom = nFirst[0];
		nTo = nLast[0];
	}
}

// A gap between two transponders has slopes. A single low step doesn't, so it's only a mistake
static float WithoutHole(const float * pLevel, int nCount, int i, double dStep)
{
	float fBeside;

	if (dStep < STEP || i < 3 || i >= nCount - 3)
		return pLevel[i];
	fBeside = min(pLevel[i - 1], pLevel[i + 1]);
	if (pLevel[i] > fBeside - 2.5f || fBeside < max(min(pLevel[i - 2], pLevel[i - 3]), min(pLevel[i + 2], pLevel[i + 3])) - 2.0f)
		return pLevel[i];
	return (pLevel[i - 1] + pLevel[i + 1]) / 2;
}

int Fast_FindCarriers(const float * pLevel, int nCount, double dFirst, double dStep, FASTCANDIDATE * pCandidates, int nMaximum)
{
	FINDER f = {0};
	float * pSmooth, fLowest = 1000;
	int i;

	if (nCount < 3 || (pSmooth = LocalAlloc(LPTR, nCount * sizeof(float))) == NULL)
		return 0;
	for (i = 0; i < nCount; i++)
	{
		pSmooth[i] = (WithoutHole(pLevel, nCount, max(0, i - 1), dStep) + 2 * WithoutHole(pLevel, nCount, i, dStep) + WithoutHole(pLevel, nCount, min(nCount - 1, i + 1), dStep)) / 4;
		fLowest = min(fLowest, pSmooth[i]);
	}
	f.pLevel = pSmooth;
	f.nCount = nCount;
	f.dFirst = dFirst;
	f.dStep = dStep;
	f.pCandidates = pCandidates;
	f.nMaximum = nMaximum;
	Divide(&f, 0, nCount - 1, fLowest - LEVEL_STEP);
	LocalFree(pSmooth);
	return f.nFound;
}

// ---- Lock ----

static void PrepareLock(FASTCHIP * p)
{
	Put(p, DMDISTATE, 0x5C);
	Put(p, DEMOD, 0x00);				// any roll-off
	Put(p, DMDCFGMD, CFGMD_LOCK);
	Put(p, AGC2O, 0x5B);
	Put(p, CARCFG, 0x46);
	Put(p, BCLC, 0x1A);
	Put(p, CARFREQ, 0x79);
	Put(p, CARHDR, 0x1C);
	Put(p, FECM, 0x00);
	Put(p, PRVIT, 0x2F);				// all code rates of DVB-S
	Put(p, DMDCFG4, Get(p, DMDCFG4) | 0x80);	// these two help with DVB-S at low symbol rates
	Put(p, VITSCALE, Get(p, VITSCALE) | 0x02);
}

// For DVB-S: how good the signal has to be for each code rate. The more noise the lower
static void SetThresholds(FASTCHIP * p, int nNoise)
{
	static const BYTE bHighest[] = {0xD7, 0x85, 0x58, 0x3A, 0x34, 0x28};
	double d = max(5, min(250, exp((nNoise - 2370) * 0.00086)));
	BYTE b[6];
	int i;

	for (i = 0; i < 6; i++)
		b[i] = min(bHighest[i], (BYTE)d);
	WriteRegister(p, p->nBase + VTH12, b, 6);
}

// dRange: MHz the frequency may be off. dTolerance: part of the symbol rate. dTime: negative if the symbol rate is nearly right
static BOOL TryLock(FASTCHIP * p, double dFrequency, double dRange, double dSymbolRate, double dTolerance, double dTime)
{
	double dOffset = dFrequency - p->dLO, dStart;
	int nSymbolRate = Units(p, dSymbolRate);

	Put(p, DMDISTATE, 0x5C);
	Put16(p, SFRINIT1, nSymbolRate);
	Put16(p, SFRUP1, Units(p, dSymbolRate * (1 + dTolerance)));
	Put16(p, SFRLOW1, Units(p, dSymbolRate * (1 - dTolerance)));
	Put16(p, CFRUP1, Units(p, dOffset + dRange));
	Put16(p, CFRLOW1, Units(p, dOffset - dRange));
	Put16(p, CFRINIT1, Units(p, dOffset));
	Put(p, DMDISTATE, 0x1F);
	Put(p, DMDISTATE, dTime > 0 ? 0x00 : 0x15);
	SetThresholds(p, 0xFFFF);
	p->fTiming = FALSE;
	dStart = Now();
	while (!Stopped(p) && Now() - dStart < fabs(dTime))
	{
		int nState = Get(p, DMDSTATE);

		if ((nState & 0x60) != 0 || (nState & 0x1F) == 0x09)
			p->fTiming = TRUE;
		if (dTime > 400 && !p->fTiming && Now() - dStart > dTime * 0.45)
			return FALSE;				// that can be seen early
		if ((nState & 0x60) >= 0x40 && (Get(p, DSTATUS) & 0x08))
		{
			p->fDVBS2 = (nState & 0x60) == 0x40;
			return TRUE;
		}
		if ((nState & 0x60) != 0x40)
			SetThresholds(p, Get16(p, NOSDATA));
		else
			Pause(1.5);
	}
	return FALSE;
}

static double ReadSymbolRate(FASTCHIP * p)
{
	BYTE b[4] = {0};
	double dSymbolRate;
	int nTiming;

	ReadRegister(p, p->nBase + SFR3, b, 4);
	dSymbolRate = ((DWORD)b[0] << 24 | b[1] << 16 | b[2] << 8 | b[3]) * p->dClock / 4294967296.0;
	ReadRegister(p, p->nBase + TMGREG2, b, 3);	// what it corrects at the moment
	nTiming = b[0] << 16 | b[1] << 8 | b[2];
	if (nTiming & 0x800000)
		nTiming -= 0x1000000;
	return dSymbolRate * (1 + nTiming / 536870912.0);
}

static void ReadCarrier(FASTCHIP * p, FASTCARRIER * pCarrier)
{
	BYTE b[4] = {0};
	double dLast, dSymbolRate = ReadSymbolRate(p);
	int nOffset, i;

	for (i = 0; i < 10; i++)			// the measured values become exact in the first moments
	{
		Pause(6);
		dLast = dSymbolRate;
		dSymbolRate = ReadSymbolRate(p);
		if (fabs(dSymbolRate - dLast) < dSymbolRate * 0.0002)
			break;
	}
	pCarrier->dSymbolRate = (dSymbolRate + dLast) / 2;
	ReadRegister(p, p->nBase + CFR2, b, 3);
	nOffset = b[0] << 16 | b[1] << 8 | b[2];
	if (nOffset & 0x800000)
		nOffset -= 0x1000000;
	pCarrier->dFrequency = p->dLO + nOffset * p->dClock / 16777216.0;
	pCarrier->fDVBS2 = p->fDVBS2;		// it may have lost the lock since then
	pCarrier->nMODCOD = pCarrier->fDVBS2 ? Get(p, DMDMODCOD) >> 2 & 0x1F : 0;
}

// The width of the filter of the STV6120 for a symbol rate
static int FilterFor(double dSymbolRate)
{
	return max(19, min(31, (int)(dSymbolRate * 0.68 - 2)));
}

// Everything before TryLock()
static BOOL Prepare(FASTCHIP * p, double dFrequency, double dWidth)
{
	if (p->fMontage)
		return !Stopped(p);				// Montage_TryLock() does it all
	if (!SetTuner(p, dFrequency, FilterFor(dWidth)))
		return FALSE;
	Pause(4);
	PrepareLock(p);
	return TRUE;
}

// ---- Search ----

#define MAX_AGAIN 32
#define FULL_TRIES 6
#define JOIN 4							// so many neighbours at most
#define MAX_JOINED 16					// tries that failed in one round

typedef struct tagSEARCH
{
	void (* Found)(void * pContext, const FASTCARRIER * pCarrier, double dDone);
	void * pContext;
	FASTCANDIDATE candidate[MAX_CANDIDATES], tried[MAX_CANDIDATES];
	int nTry[MAX_CANDIDATES];			// 0: was looked at more closely, 1: in small steps, 2: a quick try to receive it, 3: with everything
	FASTCARRIER carrier[MAX_CANDIDATES];
	int nClose[MAX_CANDIDATES];			// 1: has been looked at more closely, 2: in small steps
	FASTCANDIDATE again[MAX_AGAIN];		// not received although it can be seen well
	int nCandidates, nTried, nCarriers, nAgain;
	int nSpectrum;						// the first candidates, those from the spectrum. The ones from closer looks come after them
	float level[MAX_BINS];
} SEARCH;

#define SPECTRUM_PART 0.35				// of the time
#define ROUNDS 3
#define SWEEPS 3
#define FAINT 2.5						// dB, not worth a try
#define CLEAR 4.5						// DVB-S needs that much
#define GOOD 5.0						// there must be something
#define HIGH 10.0						// there is something

static void SpectrumProgress(void * pContext, double dDone)
{
	SEARCH * s = pContext;

	s->Found(s->pContext, NULL, dDone * SPECTRUM_PART);
}

// The end of a carrier: the lowest level where its slope must be over. Another one may begin at once
static int CarrierEnd(const float * pLevel, int nCount, double dCenter, double dSymbolRate)
{
	int nFirst = (int)floor(dCenter + dSymbolRate * 0.54 + 0.5), nLast = (int)floor(dCenter + dSymbolRate * 0.70 + 0.5), nEnd, i;

	nFirst = max(0, min(nCount - 1, nFirst));
	nLast = max(0, min(nCount - 1, nLast));
	nEnd = nFirst;
	for (i = nFirst; ; i += nLast > nFirst ? 1 : -1)
	{
		if (pLevel[i] < pLevel[nEnd])
			nEnd = i;
		if (i == nLast || pLevel[i] > pLevel[nEnd] + 3.0f)
			break;						// that's the other one
	}
	return nEnd;
}

// Takes what has been found out of the spectrum, so that weaker ones beside it can be seen. Where two of them are beside each other
// what is between them has to go too
static void RemoveCarriers(SEARCH * s, float * pLevel, int nCount, double dFirst, double dStep)
{
	BYTE bRemove[MAX_BINS] = {0};
	float fLowest = 1000;
	int i, j;

	for (i = 0; i < nCount; i++)
		fLowest = min(fLowest, pLevel[i]);
	for (i = 0; i < s->nCarriers; i++)
	{
		double dCenter = (s->carrier[i].dFrequency - dFirst) / dStep, dSymbolRate = s->carrier[i].dSymbolRate / dStep;
		int nFrom = CarrierEnd(pLevel, nCount, dCenter, -dSymbolRate), nTo = CarrierEnd(pLevel, nCount, dCenter, dSymbolRate);

		for (j = nFrom; j <= nTo && nFrom < nTo; j++)
			bRemove[j] = 1;
	}
	for (i = 0; i < nCount; i++)
	{
		int nTo = i;
		float fFrom, fTo;

		if (!bRemove[i])
			continue;
		for (j = i; j < min(nCount, nTo + 3); j++)
			if (bRemove[j])
				nTo = j;
		fFrom = i == 0 ? fLowest : pLevel[i];
		fTo = nTo == nCount - 1 ? fLowest : pLevel[nTo];
		for (j = i; j <= nTo; j++)
			pLevel[j] = fFrom + (fTo - fFrom) * (j - i) / max(1, nTo - i);
		i = nTo;
	}
}

#define CLOSE_BINS 640

// Some steps aren't enough to see how wide a narrow one is, or whether it's more than one. For a wide one that couldn't be
// received there may have been something in the way, so it's measured several times. What there is comes to the end of the list
// fBlock: it can't be received, so it may be a block of narrow ones
static void LookCloser(FASTCHIP * p, SEARCH * s, const FASTCANDIDATE * pCandidate, BOOL fBlock)
{
	BOOL fFine = pCandidate->dWidth < FINE || fBlock, fNarrow = pCandidate->dWidth < GROUP;
	double dStep = fFine ? 0.125 : fNarrow ? 0.25 : STEP, dRange = min(34, pCandidate->dWidth / 2 + (fNarrow || fBlock ? 3 : 8)), dFirst = pCandidate->dFrequency - dRange;
	float level[CLOSE_BINS], sweep[CLOSE_BINS][SWEEPS];
	int nCount = min(CLOSE_BINS, (int)(2 * dRange / dStep) + 1), nSweeps = fFine ? 1 : SWEEPS, nOld = s->nCandidates, i, j;

	StartMeter(p, 2 * min(dStep, 0.25));
	ReadLevel(p, dFirst - p->dLO, 5);
	for (j = 0; j < nSweeps; j++)
		for (i = 0; i < nCount && !Stopped(p); i++)
			sweep[i][j] = ReadLevel(p, dFirst + i * dStep - p->dLO, fFine ? 1 : 0);
	if (Stopped(p))
		return;
	for (i = 0; i < nCount; i++)
		level[i] = Median(sweep[i], 0, nSweeps - 1);
	FAST_TRACE(("    look at %.3f, %.2f wide, %.1f high, %d steps%s\n", pCandidate->dFrequency, pCandidate->dWidth, pCandidate->dHeight, nCount * nSweeps, fBlock ? ", block" : fFine ? ", fine" : ""));
	RemoveCarriers(s, level, nCount, dFirst, dStep);
	s->nCandidates += Fast_FindCarriers(level, nCount, dFirst, dStep, &s->candidate[nOld], MAX_CANDIDATES - nOld);
	for (i = nOld; i < s->nCandidates; i++)
		s->nClose[i] = fFine ? 2 : 1;
}

static BOOL IsTaken(SEARCH * s, double dFrequency)
{
	int i;

	for (i = 0; i < s->nCarriers; i++)
		if (fabs(s->carrier[i].dFrequency - dFrequency) < s->carrier[i].dSymbolRate / 2)
			return TRUE;
	return FALSE;
}

// Whether there was nothing with nearly the same numbers
static BOOL WasTried(SEARCH * s, const FASTCANDIDATE * c, int nTry)
{
	double dTolerance = nTry <= 1 ? 0.25 : 0.05;
	int i;

	for (i = 0; i < s->nTried; i++)
		if ((nTry <= 1 ? s->nTry[i] == nTry : s->nTry[i] >= nTry) && fabs(s->tried[i].dFrequency - c->dFrequency) < c->dWidth * dTolerance && fabs(s->tried[i].dWidth / c->dWidth - 1) < dTolerance)
			return TRUE;
	return FALSE;
}

// Something weak that can't be received may look different each time. So there are only some full tries at one place. Those with
// much narrower ones don't count: they may have been pieces of this one
static BOOL IsHopeless(SEARCH * s, const FASTCANDIDATE * c)
{
	int i, n = 0;

	for (i = 0; i < s->nTried; i++)
		if (s->nTry[i] >= 3 && s->tried[i].dWidth > c->dWidth * 0.6 && fabs(s->tried[i].dFrequency - c->dFrequency) < c->dWidth / 2)
			n++;
	return n >= FULL_TRIES;
}

static void AddTried(SEARCH * s, const FASTCANDIDATE * c, int nTry)
{
	if (s->nTried == MAX_CANDIDATES)
		return;
	s->nTry[s->nTried] = nTry;
	s->tried[s->nTried++] = *c;
}

// The M88RS6060 finds the symbol rate within some percent. fTiming: it has seen one
static BOOL LockMontage(FASTCHIP * p, const FASTCANDIDATE * c, int nTry)
{
	static const double dFactor[] = {1, 0.94, 1.06, 0.97, 1.03};
	BOOL fTiming = FALSE;
	int i;

	p->fTiming = FALSE;
	if (c->dWidth > 60)
		return FALSE;
	for (i = 0; i < (nTry == 4 ? 5 : c->dHeight >= GOOD ? 3 : 1) && !Stopped(p); i++)
		if (Montage_TryLock(p, c->dFrequency, c->dWidth * dFactor[i], FALSE, FALSE, 300 + 2000 / c->dWidth))
			return TRUE;
		else
			fTiming |= p->fTiming;
	p->fTiming = fTiming;
	return FALSE;
}

// The receiver may look for the symbol rate itself, that mostly works at once. If it doesn't: with the right one within a percent
// it only needs a moment, and DVB-S too, so the ones around the width are tried
// nTry: 2: only the quick way if it's narrow, 3: with the symbol rates around the width, 4: also with those further away
static BOOL LockCandidate(FASTCHIP * p, const FASTCANDIDATE * c, int nTry)
{
	double dRange = max(0.7, min(5, c->dWidth / 6)), dShort = 20 + 350 / c->dWidth;
	int nSteps = c->dWidth < 5 ? 0 : c->dWidth < GROUP ? 11 : 17, i;
	BOOL fTiming;

	if (p->fMontage)
		return LockMontage(p, c, nTry);
	if (TryLock(p, c->dFrequency, dRange, c->dWidth, 0.25, c->dWidth > 5 ? 250 : 900))
		return TRUE;
	fTiming = p->fTiming;
	if (nTry == 2 || (!fTiming && c->dHeight < CLEAR))
		return FALSE;
	if (nTry == 4)
		nSteps = nSteps * 9 / 5;
	for (i = 0; i < nSteps && !Stopped(p); i++)
	{
		if (TryLock(p, c->dFrequency, dRange, c->dWidth * (1.007 + (i & 1 ? 1 : -1) * ((i + 1) / 2) * 0.007), 0.03, -dShort))
			return TRUE;
		fTiming |= p->fTiming;
	}
	// If it has never seen anything like a symbol rate there is nothing
	return fTiming && !Stopped(p) && TryLock(p, c->dFrequency, max(1.0, min(10, c->dWidth / 3)), c->dWidth * 0.9, 0.5, 500);
}

// It's locked
// FALSE: the lock was lost while the numbers were read, so they may be anything
static BOOL AddCarrier(FASTCHIP * p, SEARCH * s, double dStart, double dStop, double dDone)
{
	FASTCARRIER carrier;
	BYTE bID = 0;

	if (p->fMontage)
		Montage_ReadCarrier(p, &carrier);
	else
		ReadCarrier(p, &carrier);
	FAST_TRACE(("LOCKED %.3f %.3f %s\n", carrier.dFrequency, carrier.dSymbolRate, carrier.fDVBS2 ? "S2" : "S"));
	// Looking for the symbol rate, the M88RS6060 loses a weak one again. With the right one it doesn't
	if (p->fMontage ? (!Montage_IsLocked(p, FALSE) && !Montage_TryLock(p, carrier.dFrequency, carrier.dSymbolRate, TRUE, FALSE, 800)) || !Montage_IsChip(p) : (Get(p, DMDSTATE) & 0x60) < 0x40 || (Get(p, DSTATUS) & 0x08) == 0 || !ReadRegister(p, REG_ID, &bID, 1) || bID != CHIP_ID)
		return FALSE;					// the last one: a chip that doesn't answer any more seems to be locked
	if (carrier.dSymbolRate < NARROWEST * 0.8 || carrier.dSymbolRate > 80 || IsTaken(s, carrier.dFrequency) || s->nCarriers == MAX_CANDIDATES)
		return TRUE;
	s->carrier[s->nCarriers++] = carrier;
	if (carrier.dFrequency >= dStart - 1 && carrier.dFrequency <= dStop + 1)
		s->Found(s->pContext, &carrier, dDone);
	return TRUE;
}

// With a weak DVB-S signal it's a matter of luck
static void TryAgain(FASTCHIP * p, SEARCH * s, const FASTCANDIDATE * c, double dStart, double dStop)
{
	if (IsTaken(s, c->dFrequency) || !Prepare(p, c->dFrequency, c->dWidth * 1.15))
		return;
	if (LockCandidate(p, c, 4))
		AddCarrier(p, s, dStart, dStop, 1.0);
}

static void AddAgain(SEARCH * s, const FASTCANDIDATE * c)
{
	int i;

	for (i = 0; i < s->nAgain; i++)
		if (fabs(s->again[i].dFrequency - c->dFrequency) < c->dWidth * 0.02 && fabs(s->again[i].dWidth / c->dWidth - 1) < 0.02)
			return;
	if (c->dHeight >= GOOD && s->nAgain < MAX_AGAIN)
		s->again[s->nAgain++] = *c;
}

static void CheckCandidate(FASTCHIP * p, SEARCH * s, int nCandidate, double dStart, double dStop, double dDone)
{
	FASTCANDIDATE c = s->candidate[nCandidate];
	BOOL fLocked, fLook;
	int nTry;

	if (c.dFrequency < dStart - 1 - c.dWidth / 4 || c.dFrequency > dStop + 1 + c.dWidth / 4 || IsTaken(s, c.dFrequency))
		return;
	fLook = s->nClose[nCandidate] == 0 ? c.dWidth < NARROW || c.dHeight < FAINT : s->nClose[nCandidate] == 1 && c.dWidth < FINE;
	nTry = fLook ? c.dWidth < FINE : s->nClose[nCandidate] || c.dWidth >= GROUP ? 3 : 2;
	if (!fLook && (c.dWidth < NARROWEST || c.dHeight < FAINT))
		return;
	if (WasTried(s, &c, nTry))
	{
		if (s->nClose[nCandidate] && !fLook)	// it looks the same from closer
		{
			if (s->nClose[nCandidate] == 1 && SetTuner(p, c.dFrequency, FilterFor(c.dWidth * 1.15)))
			{
				Pause(4);
				LookCloser(p, s, &c, TRUE);
			}
			if (!p->fMontage)
				AddAgain(s, &c);
		}
		return;
	}
	if (nTry >= 3 && IsHopeless(s, &c))
		return;
	AddTried(s, &c, nTry);
	if (fLook)
	{
		if (!SetTuner(p, c.dFrequency, FilterFor(c.dWidth * 1.15)))
			return;
		Pause(4);
		LookCloser(p, s, &c, FALSE);
		return;
	}
	FAST_TRACE(("    candidate %.3f, %.2f wide, %.1f high%s\n", c.dFrequency, c.dWidth, c.dHeight, s->nClose[nCandidate] ? ", closer" : ""));
	if (!Prepare(p, c.dFrequency, c.dWidth * 1.15))
		return;
	fLocked = LockCandidate(p, &c, nTry);
	if (!fLocked && s->nClose[nCandidate] < 2)
		LookCloser(p, s, &c, s->nClose[nCandidate] == 1);
	if (!fLocked && p->fMontage && !p->fTiming)
		return;							// no better the next time
	if (!fLocked && (s->nClose[nCandidate] || (nTry == 3 && c.dHeight >= HIGH)))
		AddAgain(s, &c);
	if (fLocked && !Stopped(p) && !AddCarrier(p, s, dStart, dStop, dDone))
		AddAgain(s, &c);
}

// A pulse from a transmitter on the ground can make a gap in the spectrum of a wide one. So neighbours that can't be received are
// tried together: the outer ends are right
static void TryTogether(FASTCHIP * p, SEARCH * s, double dStart, double dStop, double dDone)
{
	int nCount = s->nSpectrum, nFailed = 0, i, j, k;	// these are sorted

	for (i = 0; i < nCount; i++)
	{
		FASTCANDIDATE c = s->candidate[i];
		double dFrom = c.dFrequency - c.dWidth / 2, dTo = c.dFrequency + c.dWidth / 2;

		// In a band full of those that can't be received this would take minutes
		for (j = i + 1; j < min(nCount, i + JOIN) && nFailed < MAX_JOINED && !Stopped(p); j++)
		{
			const FASTCANDIDATE * pNext = &s->candidate[j];
			double dGap = pNext->dFrequency - pNext->dWidth / 2 - dTo;

			dTo = pNext->dFrequency + pNext->dWidth / 2;
			c.dFrequency = (dFrom + dTo) / 2;
			c.dWidth = dTo - dFrom;
			c.dHeight = max(c.dHeight, pNext->dHeight);
			for (k = 0; k < s->nCarriers && (s->carrier[k].dFrequency < dFrom || s->carrier[k].dFrequency > dTo); k++)
				;
			if (k < s->nCarriers || dGap > c.dWidth * 0.35 || c.dWidth > 65)
				break;
			if (c.dWidth < 5 || c.dHeight < FAINT || c.dFrequency < dStart - 1 || c.dFrequency > dStop + 1 || WasTried(s, &c, 3) || IsHopeless(s, &c))
				continue;
			AddTried(s, &c, 3);
			if (!Prepare(p, c.dFrequency, c.dWidth * 1.15))
				return;
			FAST_TRACE(("    together %.3f, %.2f wide, %.1f high\n", c.dFrequency, c.dWidth, c.dHeight));
			if (!LockCandidate(p, &c, 3) || !AddCarrier(p, s, dStart, dStop, dDone))
				nFailed++;
			s->Found(s->pContext, NULL, dDone);
		}
	}
}

static int CompareCandidates(const void * p1, const void * p2)
{
	double d1 = ((const FASTCANDIDATE *)p1)->dFrequency, d2 = ((const FASTCANDIDATE *)p2)->dFrequency;

	return d1 < d2 ? -1 : d1 > d2;
}

int Fast_Search(FASTCHIP * p, double dStart, double dStop, void (* Found)(void * pContext, const FASTCARRIER * pCarrier, double dDone), void * pContext)
{
	double dFirst = max(FIRST_LO - WINDOW, dStart - BORDER), dLast = min(LAST_LO + WINDOW, dStop + BORDER);
	double dStep = p->fMontage ? MONTAGE_STEP : STEP;
	int nCount = (int)((dLast - dFirst) / dStep) + 1, nResult = -1, nRound, nPass, nDone, nBefore, i, j;
	SEARCH * s;
	BYTE bID;

	if (!p->fOpen || dStart >= dStop || nCount > MAX_BINS || (s = LocalAlloc(LPTR, sizeof(SEARCH))) == NULL)
		return -1;
	s->Found = Found;
	s->pContext = pContext;
	if ((p->fMontage ? Montage_ReadSpectrum : ReadSpectrum)(p, dFirst, nCount, s->level, SpectrumProgress, s))
	{
		// The second and the third time without what has been found so far
		for (nRound = nBefore = 0; nRound < ROUNDS && (nRound == 0 || s->nCarriers > nBefore) && !Stopped(p); nRound++)
		{
			nBefore = s->nCarriers;
			for (i = 0; i < s->nTried; i++)
				if (s->nTry[i] <= 1)
					s->nTry[i] = -1;	// without its neighbour it looks different
			RemoveCarriers(s, s->level, nCount, dFirst, dStep);
			s->nCandidates = s->nSpectrum = Fast_FindCarriers(s->level, nCount, dFirst, dStep, s->candidate, MAX_CANDIDATES);
			for (i = 0; i < MAX_CANDIDATES; i++)
				s->nClose[i] = p->fMontage ? 2 : 0;	// the steps of the M88RS6060 are fine enough
			qsort(s->candidate, s->nCandidates, sizeof(FASTCANDIDATE), CompareCandidates);
			// The clear ones first, also those from closer looks. The weak ones take the longest, and most of them can't be received
			for (nPass = nDone = 0; nPass < 2; nPass++)
			{
				int nNew = nPass == 0 ? MAX_CANDIDATES : s->nCandidates;

				for (i = 0; i < s->nCandidates && !Stopped(p); i++)
				{
					double dDone;

					if (i < nNew && (s->candidate[i].dHeight >= GOOD) != (nPass == 0))
						continue;
					dDone = nRound == 0 ? SPECTRUM_PART + (0.95 - SPECTRUM_PART) * ++nDone / s->nCandidates : 0.95 + 0.05 * (nRound - 1) / (ROUNDS - 1);
					CheckCandidate(p, s, i, dStart, dStop, dDone);
					Found(pContext, NULL, dDone);
				}
			}
			TryTogether(p, s, dStart, dStop, 0.95);
		}
		for (i = 0; i < s->nAgain && !Stopped(p); i++)
			TryAgain(p, s, &s->again[i], dStart, dStop);
		for (i = j = 0; i < s->nCarriers; i++)
			if (s->carrier[i].dFrequency >= dStart - 1 && s->carrier[i].dFrequency <= dStop + 1)
				j++;
		// The driver doesn't say when the chip doesn't answer any more
		if (p->nErrors <= 5 && (p->fMontage ? Montage_IsChip(p) : ReadRegister(p, REG_ID, &bID, 1) && bID == CHIP_ID))
			nResult = j;
	}
	LocalFree(s);
	return nResult;
}

BOOL Fast_Lock(FASTCHIP * p, FASTCARRIER * pCarrier, DWORD dwTime)
{
	double dStart = Now();
	BOOL fExact = TRUE;

	if (!p->fOpen || !Prepare(p, pCarrier->dFrequency, pCarrier->dSymbolRate))
		return FALSE;
	if (p->fMontage)
	{
		// Without packets it's too weak: the driver can't do more with it
		if (!Montage_TryLock(p, pCarrier->dFrequency, pCarrier->dSymbolRate, TRUE, TRUE, dwTime) && (Stopped(p) || !Montage_IsLocked(p, FALSE)))
			return FALSE;
		Montage_ReadCarrier(p, pCarrier);
		p->fWeak = Montage_IsWeak(p);
		Montage_StartPackets(p, pCarrier);
		return TRUE;
	}
	while (!Stopped(p) && Now() - dStart < dwTime)
	{
		// With the exact symbol rate it's faster. If that doesn't work the receiver may look for itself
		if (TryLock(p, pCarrier->dFrequency, max(0.5, min(2, pCarrier->dSymbolRate / 8)), pCarrier->dSymbolRate, fExact ? 0.01 : 0.05, fExact ? -(dwTime / 3.0) : dwTime / 3.0))
		{
			BYTE b;

			ReadCarrier(p, pCarrier);
			b = (BYTE)Get(p, TSCFGH);		// the transport stream begins again with a whole packet
			Put(p, TSCFGH, b | 0x01);
			Put(p, TSCFGH, b & ~0x01);
			return TRUE;
		}
		fExact = !fExact;
	}
	return FALSE;
}

// ---- Signal ----

typedef struct tagVALUEDB
{
	WORD wValue;
	float fdB;
} VALUEDB;

// wValue goes up
static double Interpolate(const VALUEDB * p, int nCount, double dValue)
{
	int i;

	if (dValue <= p[0].wValue)
		return p[0].fdB;
	for (i = 1; i < nCount; i++)
		if (dValue <= p[i].wValue)
			return p[i - 1].fdB + (p[i].fdB - p[i - 1].fdB) * (dValue - p[i - 1].wValue) / (p[i].wValue - p[i - 1].wValue);
	return p[nCount - 1].fdB;
}

BOOL Fast_ReadSignal(FASTCHIP * p, double * pdLevel, double * pdSNR, BOOL * pfSNR)
{
	// What the tuner amplifies with this level control
	static const VALUEDB gain[] = {{18700, 73.7f}, {23400, 72.1f}, {26300, 69.9f}, {28700, 66.5f}, {31100, 61.0f}, {33000, 55.0f}, {35300, 45.8f}, {36100, 42.4f},
		{38000, 33.6f}, {39500, 28.0f}, {41300, 21.9f}, {43300, 16.4f}, {44900, 12.9f}, {48200, 9.8f}, {65500, 8.8f}};
	static const VALUEDB noiseS[] = {{1213, 22}, {1862, 18}, {2733, 14.5f}, {3406, 12.5f}, {4236, 10.5f}, {5224, 8.5f}, {6330, 6.5f}, {7405, 4.5f}, {8366, 2.5f}, {9105, 0.5f}, {9242, 0}};
	static const VALUEDB noiseS2[] = {{1212, 22}, {1825, 18}, {2670, 14.5f}, {3315, 12.5f}, {4210, 10.5f}, {5200, 8.5f}, {6320, 6.5f}, {7800, 4.5f}, {9390, 2.5f}, {11080, 0.5f},
		{12760, -1.5f}, {13950, -3}};
	BYTE bID = 0, bGain = 0, bRegister = p->nPath == 0 ? 0x0B : 0x01;
	int nState, nNoise = 0, nLevel, i;

	p->nErrors = 0;
	p->nBase = p->nPath == 0 ? 0xF400 : 0xF200;
	*pfSNR = FALSE;
	*pdSNR = 0;
	if (!ReadRegister(p, REG_ID, &bID, 1) || bID != CHIP_ID || !Transfer(p, CHIP_TUNER, &bRegister, 1, &bGain, 1))
		return FALSE;
	nLevel = Get16(p, AGCIQIN1);
	*pdLevel = -0.52 - Interpolate(gain, sizeof(gain) / sizeof(gain[0]), nLevel) - ((bGain & 0x0F) * 2 - 12);
	nState = Get(p, DMDSTATE) & 0x60;
	if (nState >= 0x40 && (Get(p, DSTATUS) & 0x08))
	{
		for (i = 0; i < 8; i++)
			nNoise += Get16(p, nState == 0x40 ? NOSHEADER : NOSDATA);
		*pdSNR = nState == 0x40 ? Interpolate(noiseS2, sizeof(noiseS2) / sizeof(noiseS2[0]), nNoise / 8.0) : Interpolate(noiseS, sizeof(noiseS) / sizeof(noiseS[0]), nNoise / 8.0);
		*pfSNR = (Get(p, DMDSTATE) & 0x60) == nState && (Get(p, DSTATUS) & 0x08) != 0;	// still
	}
	else
	{
		// With a signal that is too weak for a lock the receiver tries again and again, but in between it has the carrier and the symbols.
		// Without a signal that never happens. Only reads, as this must not disturb it: the lock may come back at any time
		int nGood = 0, nSum = 0;

		for (i = 0; i < 40 && nGood < 8 && !Stopped(p); i++)
		{
			if ((Get(p, DSTATUS) & HAS_CARRIER) == HAS_CARRIER && (Get(p, DMDSTATE) & 0x60) != 0x40)
			{
				nNoise = Get16(p, NOSDATA);
				if ((Get(p, DSTATUS) & HAS_CARRIER) == HAS_CARRIER)
				{
					nGood++;
					nSum += nNoise;
				}
			}
			Pause(5);
		}
		if (nGood == 8)
		{
			*pdSNR = Interpolate(noiseS, sizeof(noiseS) / sizeof(noiseS[0]), nSum / 8.0);
			*pfSNR = TRUE;
		}
	}
	return p->nErrors == 0;
}

BOOL Fast_IsFollowing(FASTCHIP * p, BOOL * pfDecodes)
{
	int nState;

	if (p->fMontage)
	{
		*pfDecodes = Montage_IsLocked(p, TRUE);
		return *pfDecodes || Montage_IsLocked(p, FALSE);
	}
	p->nBase = p->nPath == 0 ? 0xF400 : 0xF200;
	*pfDecodes = FALSE;
	nState = Get(p, DMDSTATE) & 0x60;
	if (nState < 0x40 || (Get(p, DSTATUS) & 0x08) == 0)
		return FALSE;
	*pfDecodes = nState == 0x40 ? (Get(p, PDELSTATUS1) & 0x02) != 0 : (Get(p, VSTATUSVIT) & 0x08) != 0;
	return p->nErrors == 0;
}
