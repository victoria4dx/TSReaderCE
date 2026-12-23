// stats_257.c - statistics about the multiplex, after TSReader 2.8.57: the bit error rate from
// the null packets, the intervals between the PCRs of each PID and the highest data rate.

#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include "TSReader.h"
#include "stats_257.h"

extern PVARIABLES v;

// ------------------------------------------------------------------------------------
// Bit error rate. The multiplexer normally sends the same null packet all the time. Once ten in
// a row are the same, every bit that is different in a later one is an error.

#define NULL_PAYLOAD 184
#define NULL_SAME 10

static BYTE bNullPayload[NULL_PAYLOAD];
static int nNullSame = 0;
static __int64 lnNullBits = 0, lnNullErrors = 0;

// The critical section is the one for the packet counters
void Stats_NullPacket(BYTE * pPacket)
{
	BYTE * pPayload = pPacket + 4;

	EnterCriticalSection(&v->ss.csPIDCounter);
	if (nNullSame == 0)
	{
		memcpy(bNullPayload, pPayload, NULL_PAYLOAD);
		nNullSame = 1;
	}
	else if (nNullSame < NULL_SAME)
	{
		if (memcmp(bNullPayload, pPayload, NULL_PAYLOAD) == 0)
			nNullSame++;
		else
			nNullSame = 0;
		lnNullBits = lnNullErrors = 0;
	}
	else
	{
		lnNullBits += NULL_PAYLOAD * 8;
		if (memcmp(bNullPayload, pPayload, NULL_PAYLOAD) != 0)
		{
			int i;

			for (i = 0; i < NULL_PAYLOAD; i++)
			{
				BYTE bDifferent = bNullPayload[i] ^ pPayload[i];

				for (; bDifferent != 0; bDifferent &= bDifferent - 1)
					lnNullErrors++;
			}
		}
	}
	LeaveCriticalSection(&v->ss.csPIDCounter);
}

BOOL Stats_GetNullBER(double * pdBER)
{
	BOOL fKnown;

	EnterCriticalSection(&v->ss.csPIDCounter);
	fKnown = nNullSame >= NULL_SAME && lnNullBits != 0;
	if (fKnown)
		*pdBER = (double)lnNullErrors / (double)lnNullBits;
	LeaveCriticalSection(&v->ss.csPIDCounter);
	return fKnown;
}

// ------------------------------------------------------------------------------------
// Intervals between PCRs, in ticks of 27 MHz

typedef struct _tagPCRStats
{
	int nCount;
	__int64 lnMin, lnMax;
} PCRSTATS;

static PCRSTATS pcr[8192];

void Stats_PCRInterval(int nPID, __int64 lnInterval, BOOL fDiscontinuity)
{
	PCRSTATS * p = &pcr[nPID & 0x1fff];

	// The PCR starts again at 0 after a day, and when a file is played again
	if (lnInterval <= 0 || fDiscontinuity)
		return;
	EnterCriticalSection(&v->ss.csPIDCounter);
	if (p->nCount == 0 || lnInterval < p->lnMin)
		p->lnMin = lnInterval;
	if (p->nCount == 0 || lnInterval > p->lnMax)
		p->lnMax = lnInterval;
	p->nCount++;
	LeaveCriticalSection(&v->ss.csPIDCounter);
}

static void FormatInterval(char * szText, __int64 lnInterval)
{
	double dSeconds = (double)lnInterval / 27000000.0;

	if (dSeconds >= 1.0)
		sprintf(szText, "%.3f s", dSeconds);
	else if (dSeconds >= 0.001)
		sprintf(szText, "%.3f ms", dSeconds * 1000.0);
	else
		sprintf(szText, "%.3f \xb5s", dSeconds * 1000000.0);
}

char * Stats_FormatPCR(int nPID)
{
	static char szText[256];
	PCRSTATS stats;

	EnterCriticalSection(&v->ss.csPIDCounter);
	stats = pcr[nPID & 0x1fff];
	LeaveCriticalSection(&v->ss.csPIDCounter);
	wsprintf(szText, "Program Clock Reference\r\nPCR count: %d\r\n", stats.nCount == 0 ? 0 : stats.nCount + 1);
	if (stats.nCount != 0)
	{
		char szMin[32], szMax[32];

		FormatInterval(szMin, stats.lnMin);
		FormatInterval(szMax, stats.lnMax);
		wsprintf(szText + lstrlen(szText), "Maximum PCR interval: %s Minimum: %s\r\n", szMax, szMin);
	}
	return szText;
}

// ------------------------------------------------------------------------------------
// Data rate: four seconds the last one, then three seconds the highest one

static double dMaxRate = 0.0;
static int nRateCounter = 0;

void Stats_DataRate(double dRate, char * szText, char ** pszLabel)
{
	if (dRate > dMaxRate)
		dMaxRate = dRate;
	if (++nRateCounter >= 7)
		nRateCounter = 0;
	*pszLabel = nRateCounter > 3 ? "Max per sec.:" : "Last sec.:";
	sprintf(szText, "%.3f Mbit", (nRateCounter > 3 ? dMaxRate : dRate) / 1000.0 / 1000.0);
}

// ------------------------------------------------------------------------------------

// After tuning and with Reset All Counters
void Stats_Reset()
{
	EnterCriticalSection(&v->ss.csPIDCounter);
	nNullSame = 0;
	lnNullBits = lnNullErrors = 0;
	memset(pcr, 0, sizeof(pcr));
	LeaveCriticalSection(&v->ss.csPIDCounter);
	dMaxRate = 0.0;
	nRateCounter = 0;
}

// ------------------------------------------------------------------------------------
// Numbers as 2.8.57 writes them

void Stats_FormatNullBER(char * szOutput, double dBER)
{
	char * pExponent;

	sprintf(szOutput, "%E", dBER);
	pExponent = strchr(szOutput, 'E');
	if (pExponent != NULL && lstrlen(pExponent) == 4)		// E-05: today's C library writes two digits
	{
		memmove(pExponent + 3, pExponent + 2, 3);
		pExponent[2] = '0';
	}
}

void Stats_FormatWithCommas(char * szOutput, double dNumber)
{
	char szDigits[64];
	int i, nLength;

	sprintf(szDigits, "%.0f", dNumber);
	nLength = lstrlen(szDigits);
	for (i = 0; i < nLength; i++)
	{
		if (i != 0 && (nLength - i) % 3 == 0 && szDigits[i - 1] != '-')
			*szOutput++ = ',';
		*szOutput++ = szDigits[i];
	}
	*szOutput = '\0';
}
