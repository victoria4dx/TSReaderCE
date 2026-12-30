// blindscan_ce.c - finds the transponders of a satellite and what they carry, see blindscan_ce.h
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <math.h>
#include "TSReader.h"
#include "resource.h"
#include "charset_257.h"
#include "source_257.h"
#include "tuner_ce.h"
#include "signal_ce.h"
#include "record_ce.h"
#include "positioner_ce.h"
#include "blindscan_ce.h"
#include "arcscan_ce.h"
#include "arclink_ce.h"

extern PVARIABLES v;
extern BOOL (* ParseSourceModuleCommandLine)(PSOURCESTRUCT ss, char * szCommandLine, BOOL fQuiet);
extern char gszAppName[];
extern BOOL (* Init)(PSOURCESTRUCT ss);
void RestartTSReader_Stop(HWND hWnd);
void RestartTSReader_Start(HWND hWnd);
void SaveManualChannels(HWND hDlg);
void UpdateMainStatusText(char * szStatus);
void ValidateWindowXY(int * nX, int * nY);
BOOL myGetSaveFileName(OPENFILENAME * pofn);
void __cdecl SourceHelper_CalculateSwitchParameters(int nFrequency, int nPolarity, int nDiSEqCInput, int * nLOF, BOOL * f22KHz, int * nVoltage);

#define MAX_ITEMS 1000
#define MAX_SEGMENTS 4					// two polarities and two bands
#define FIRST_IF 950					// MHz after the LNB, what the tuners can receive
#define LAST_IF 2150

typedef struct tagSEGMENT				// a part of the range with the same settings of the LNB
{
	int nPolarity, nVoltage, n22KHz, nLNBFrequency, nInput;
	int nFrom, nTo;						// MHz
} SEGMENT;

static SCANSTATE state;					// with csState, nPhase etc. are written by the thread
static CRITICAL_SECTION csState;
static SEGMENT segment[MAX_SEGMENTS];
static int nSegments;
static HANDLE hScanThread;
static LONG nScanID;
static int nPass;						// 1: again, see ScanThread()
static BOOL fAgain[MAX_SEGMENTS];
static int nFirstPercent, nPercents;	// this part of the whole scan
static volatile BOOL fAbort;
static BOOL fHolding;					// the source belongs to the scan
static int nTuneAfter = -1;				// item to tune when the thread has ended
static struct { SOURCESTRUCT ss; int nPolarity; BOOL fLocked; } before;	// only the tuning is used
static BOOL fArc;						// ArcScan_Run() does the work
static BOOL fSignalOnly;				// no services, only what is needed to find the strongest one
static BOOL fTuneItemAfter;				// itemAfter, if nTuneAfter isn't set
static SCANITEM itemAfter;
static int nMotorFrequency;				// MHz, tuned by BlindScan_TuneForMotor() with segmentMotor and nothing else since. 0: no
static SEGMENT segmentMotor;

static void InitState()
{
	static LONG lInit = 0;

	if (InterlockedCompareExchange(&lInit, 1, 0) == 0)
	{
		InitializeCriticalSection(&csState);
		InterlockedExchange(&lInit, 2);
	}
	while (lInit != 2)
		Sleep(1);
}

SCANSTATE * BlindScan_Lock()
{
	InitState();
	EnterCriticalSection(&csState);
	return &state;
}

void BlindScan_Unlock()
{
	LeaveCriticalSection(&csState);
}

BOOL BlindScan_IsActive()
{
	return hScanThread != NULL;
}

char * BlindScan_ErrorText(int nError)
{
	static char * szText[] = {"", "This tuner can't search for transponders by itself. It works with the BDA source modules of the TBS cards whose driver has a blindscan (6903, 6904SE and 6908).",
		"The source has to be open for a scan.", "The source is being tuned at the moment.", "A recording is running. The scan would end it.",
		"The tuner can't receive this range with the LNB that is set for it.", "This transponder isn't in the list any more.", "The scan couldn't be started.",
		"The power for the LNB is switched off in the settings of this input. The search of the tuner always switches it on, so there's no scan here.",
		"Another window of TSReader is open. Close it before the scan."};

	return szText[nError >= 0 && nError < sizeof(szText) / sizeof(szText[0]) ? nError : SCAN_ERROR];
}

// ---- Tuning ----

static void SaveTuning()
{
	TUNERSIGNAL signal;

	Signal_GetDetails(&signal);
	before.fLocked = v->fRunning && signal.fLock && signal.s.fLocked;
	before.ss.nFrequency = v->ss.nFrequency;
	before.ss.nPolarity = v->ss.nPolarity;
	before.ss.nSymbolRate = v->ss.nSymbolRate;
	before.ss.nLNBFrequency = v->ss.nLNBFrequency;
	before.ss.n22KHz = v->ss.n22KHz;
	before.ss.nDiSEqCInput = v->ss.nDiSEqCInput;
	before.ss.nADVModulationMode = v->ss.nADVModulationMode;
	before.ss.nCodeRate = v->ss.nCodeRate;
	before.ss.nUDPMulticastPort = v->ss.nUDPMulticastPort;
	before.nPolarity = v->nPolarity;
}

static void RestoreTuning()
{
	v->ss.nFrequency = before.ss.nFrequency;
	v->ss.nPolarity = before.ss.nPolarity;
	v->ss.nSymbolRate = before.ss.nSymbolRate;
	v->ss.nLNBFrequency = before.ss.nLNBFrequency;
	v->ss.n22KHz = before.ss.n22KHz;
	v->ss.nDiSEqCInput = before.ss.nDiSEqCInput;
	v->ss.nADVModulationMode = before.ss.nADVModulationMode;
	v->ss.nCodeRate = before.ss.nCodeRate;
	v->ss.nUDPMulticastPort = before.ss.nUDPMulticastPort;
	v->nPolarity = before.nPolarity;
}

static void SetTuning(int nFrequency, int nPolarity, int nSymbolRate, int nInput, int nLNBFrequency, int n22KHz, int nVoltage, int nStandard)
{
	v->nPolarity = nPolarity;
	v->ss.nFrequency = nFrequency;
	v->ss.nPolarity = nVoltage;
	v->ss.nSymbolRate = nSymbolRate;
	v->ss.nDiSEqCInput = nInput;
	v->ss.nLNBFrequency = nLNBFrequency;
	v->ss.n22KHz = n22KHz;
	// The code rate is the one for "auto" in the list of the tuning dialog
	switch (nStandard)
	{
	case SOURCE_STANDARD_DVBS:
		v->ss.nADVModulationMode = ADV_MOD_DVB_QPSK;
		v->ss.nCodeRate = 5;
		break;
	case SOURCE_STANDARD_DSS:
		v->ss.nADVModulationMode = ADV_MOD_DSS_QPSK;
		v->ss.nCodeRate = 2;
		break;
	case SOURCE_STANDARD_DVBS2:
	case SOURCE_STANDARD_DVBS2X:
		v->ss.nADVModulationMode = ADV_MOD_DVBS2;
		v->ss.nCodeRate = 11;
		break;
	}
	if (nStandard != 0 && (v->dwSourceCapabilities & CAPABILITIES_PLP))
		v->ss.nUDPMulticastPort = SINGLE_STREAM;
}

// What belongs to a frequency: from the settings of the switch input, or what has been typed into the tuning dialog
static void GetLNB(int nFrequency, int nPolarity, int nInput, int * pnLNBFrequency, int * pn22KHz, int * pnVoltage)
{
	int nLNB = v->ss.nLNBFrequency, n22KHz = v->ss.n22KHz, nVoltage = v->ss.nPolarity;
	BOOL fTyped = TRUE;

	if (nInput >= 1 && nInput <= MAX_SWITCH_PARAMETERS)
	{
		if (nInput == v->ss.nDiSEqCInput)
			SourceHelper_CalculateSwitchParameters(v->ss.nFrequency, v->nPolarity, nInput - 1, &nLNB, &n22KHz, &nVoltage);
		fTyped = nInput == v->ss.nDiSEqCInput && nLNB != v->ss.nLNBFrequency;
	}
	*pnLNBFrequency = v->ss.nLNBFrequency;
	*pn22KHz = v->ss.n22KHz;
	*pnVoltage = v->ss.nPolarity == v->nPolarity || v->ss.nPolarity > 1 ? nPolarity : v->ss.nPolarity;
	if (!fTyped)
		SourceHelper_CalculateSwitchParameters(nFrequency, nPolarity, nInput - 1, pnLNBFrequency, pn22KHz, pnVoltage);
}

static BOOL fQuietTuning;

void Retune_SetQuiet(BOOL fQuiet)
{
	fQuietTuning = fQuiet;
}

void Retune(int nFrequency, int nPolarity, int nSymbolRate, int nInput, int nLNBFrequency, int n22KHz, int nVoltage, int nStandard)
{
	HWND hWnd = v->hWndMainWindow;

	if (nInput == -1)
		nInput = v->ss.nDiSEqCInput;
	Record_Stop();						// it would go on with the PIDs of the old transponder
	RestartTSReader_Stop(hWnd);
	if (nLNBFrequency == RETUNE_AUTO_LNB)
		GetLNB(nFrequency, nPolarity, nInput, &nLNBFrequency, &n22KHz, &nVoltage);
	SetTuning(nFrequency, nPolarity, nSymbolRate, nInput, nLNBFrequency, n22KHz, nVoltage, nStandard);
	v->nDiSEqCPosition = -1;			// the dish stays where it is
	v->fSkipTuneDialog = TRUE;
	if (fQuietTuning)					// as with the control server: when it fails nothing runs, and the tuning dialog doesn't come up
		v->ss.fQuietMode = v->fTuneFromControlServer = TRUE;
	RestartTSReader_Start(hWnd);
}

void Retune_First()
{
	int nLNBFrequency, n22KHz, nVoltage;

	v->ss.nPolarity = v->nPolarity;		// the voltage isn't stored
	GetLNB(v->ss.nFrequency, v->nPolarity, v->ss.nDiSEqCInput, &nLNBFrequency, &n22KHz, &nVoltage);
	v->ss.nLNBFrequency = nLNBFrequency;
	v->ss.n22KHz = n22KHz;
	v->ss.nPolarity = nVoltage;
	v->nDiSEqCPosition = -1;			// the dish stays where it is
	v->fSkipTuneDialog = TRUE;
}

BOOL Retune_Again()
{
	HWND hWnd = v->hWndMainWindow;
	// The modules for files open them in the function for the dialog. With parameters it doesn't come up
	BOOL fFile = strstr(v->szSourceName, "File") != NULL;
	static char szParameters[1024];

	lstrcpyn(szParameters, v->szSourceParametersPtr != NULL ? v->szSourceParametersPtr : "", sizeof(szParameters));
	if (fFile && szParameters[strspn(szParameters, " ")] == '\0')
		return FALSE;
	Record_Stop();
	RestartTSReader_Stop(hWnd);
	v->nDiSEqCPosition = -1;
	v->fSkipTuneDialog = !fFile || !ParseSourceModuleCommandLine(&v->ss, szParameters, TRUE);
	if (fQuietTuning)
		v->ss.fQuietMode = v->fTuneFromControlServer = TRUE;
	RestartTSReader_Start(hWnd);
	return TRUE;
}

static void TuneThis(SCANITEM item)
{
	Signal_SetKnownType((item.nFrequency + 500) / 1000, item.nPolarity, (item.dwSymbolRate + 500) / 1000, item.nStandard, item.nModulation, item.nCodeRate);
	Retune((item.nFrequency + 500) / 1000, item.nPolarity, (item.dwSymbolRate + 500) / 1000, item.nSwitchInput, item.nLNBFrequency, item.n22KHz, item.nVoltage, item.nStandard);
}

static void TuneItem(int nItem)
{
	SCANITEM item;

	BlindScan_Lock();
	item = state.pItems[nItem];
	BlindScan_Unlock();
	TuneThis(item);
}

// ---- The thread ----

static void SetProgress(int nPhase, int nPercent, char * szMessage)
{
	BlindScan_Lock();
	state.nPhase = nPhase;
	state.nPercent = max(state.nPercent, min(100, nFirstPercent + nPercent * nPercents / 100));
	if (szMessage != NULL)
		lstrcpyn(state.szMessage, szMessage, sizeof(state.szMessage));
	BlindScan_Unlock();
}

char BlindScan_PolarityLetter(int nPolarity)
{
	return nPolarity == SCAN_VERTICAL ? 'V' : 'H';
}

// The buffers are filled one after the other in a ring. nBuffer is the next one to read
static int nBuffer;

static void (* TakePackets)(BYTE * pData, int nLength);

static int TakeBuffer(PSI * pPSI)		// returns its size, 0: there is none
{
	BOOL fReady;
	int nSize;

	EnterCriticalSection(&v->ss.csTSBuffersInUse);
	fReady = v->ss.nTSBuffersInUse > 0;
	if (fReady)
		v->ss.nTSBuffersInUse--;
	LeaveCriticalSection(&v->ss.csTSBuffersInUse);
	if (!fReady)
		return 0;
	nSize = max(1, min(v->ss.tsb[nBuffer].nSize, TS_BUFFER_SIZE));
	if (pPSI != NULL)
		Psi_Packets(pPSI, v->ss.tsb[nBuffer].pData, nSize);
	if (TakePackets != NULL)
		TakePackets(v->ss.tsb[nBuffer].pData, nSize);
	nBuffer = (nBuffer + 1) % MAX_TS_BUFFERS;
	return nSize;
}

static void Wait(DWORD dwTime)
{
	DWORD dwStart = GetTickCount();

	while (!fAbort && GetTickCount() - dwStart < dwTime)
	{
		while (TakeBuffer(NULL))
			;
		Sleep(20);
	}
}

// Returns the text of an error, or NULL
static char * TuneTuner(SEGMENT * p, int nFrequency, int nSymbolRate, int nStandard, int * pnResult)
{
	static char szError[256];
	int i;

	nMotorFrequency = 0;
	Tuner_Close();
	SetTuning(nFrequency, p->nPolarity, nSymbolRate, p->nInput, p->nLNBFrequency, p->n22KHz, p->nVoltage, nStandard);
	*pnResult = Source_TuneQuietly(szError, sizeof(szError));
	if (*pnResult == TUNE_FAILED)
		return szError[0] != '\0' ? szError : "The source module couldn't tune.";
	for (i = 0; !Tuner_Open(); i++)
	{
		if (i == 10 || fAbort)
			return "The tuner doesn't answer.";
		Wait(500);
	}
	return NULL;
}

// One with a lock or without a check yet comes first, otherwise the nearest one. nTolerance: kHz, for the same symbol rate
static int FindKnown(SCANITEM * pNew, int nTolerance)
{
	int i, nKnown = -1, nNearest = 0;

	for (i = 0; i < state.nItems; i++)
	{
		SCANITEM * p = &state.pItems[i];
		int nDistance = abs(p->nFrequency - pNew->nFrequency);		// kHz

		// The driver sometimes finds the same one again a bit beside it, up to 1 MHz. Two with the same symbol rate can't be that close
		if (p->nPolarity != pNew->nPolarity || (nDistance * 3 >= (int)(max(p->dwSymbolRate, pNew->dwSymbolRate) / 1000) &&
			(nDistance >= max(nTolerance, (int)(pNew->dwSymbolRate / 1000) * 3 / 5) || abs((int)(p->dwSymbolRate - pNew->dwSymbolRate)) >= (int)(pNew->dwSymbolRate / 50))))
			continue;
		if (p->nState != SCAN_ITEM_DONE || p->fLocked)
			return i;
		if (nKnown == -1 || nDistance < nNearest)
		{
			nKnown = i;
			nNearest = nDistance;
		}
	}
	return nKnown;
}

static void AddCarrier(SEGMENT * p, PSOURCECARRIER pCarrier, int nTolerance)
{
	SCANITEM item = {0};
	int nIF = pCarrier->dwFrequency, nLNB = p->nLNBFrequency * 1000, nKnown;

	item.nFrequency = nLNB > p->nTo * 1000 ? nLNB - nIF : nLNB + nIF;
	item.nPolarity = p->nPolarity;
	item.dwSymbolRate = pCarrier->dwSymbolRate;
	item.nStandard = pCarrier->nStandard;
	item.nModulation = pCarrier->nModulation;
	item.nCodeRate = pCarrier->nCodeRate;
	item.nSwitchInput = p->nInput;
	item.nLNBFrequency = p->nLNBFrequency;
	item.n22KHz = p->n22KHz;
	item.nVoltage = p->nVoltage;
	item.psi.nTransportStreamID = item.psi.nOriginalNetworkID = -1;
	BlindScan_Lock();
	nKnown = FindKnown(&item, nTolerance);
	if (nKnown == -1 && state.nItems < MAX_ITEMS)
	{
		state.pItems[state.nItems++] = item;
		state.nVersion++;
	}
	else if (nKnown != -1)
	{
		SCANITEM * pKnown = &state.pItems[nKnown];

		// Without a lock the numbers may have been wrong the first time. It keeps the old ones until these have been checked
		if (pKnown->nState == SCAN_ITEM_DONE && !pKnown->fLocked && ((pKnown->nFrequency + 500) / 1000 != (item.nFrequency + 500) / 1000 ||
			(pKnown->dwSymbolRate + 500) / 1000 != (item.dwSymbolRate + 500) / 1000 || pKnown->nStandard != item.nStandard))
		{
			pKnown->again.fSet = TRUE;
			pKnown->again.nFrequency = item.nFrequency;
			pKnown->again.dwSymbolRate = item.dwSymbolRate;
			pKnown->again.nStandard = item.nStandard;
		}
	}
	BlindScan_Unlock();
}

#define CHECK_PERCENT 40				// from here on they are tuned one by one
static int nFastItems;					// so many of the list are from Tuner_FastSearch()

static void ReadSignal(SCANITEM * pItem, BOOL fTuned)
{
	TUNERSIGNAL signal = {0};

	Tuner_Read(&signal, TRUE, NULL);
	pItem->fLocked = signal.fLock ? signal.s.fLocked : fTuned;
	if (pItem->fLocked && signal.fRough && signal.s.nStandard == 0)
		Tuner_SetType(&signal, pItem->nStandard, pItem->nModulation, pItem->nCodeRate);
	pItem->fLevel = signal.fLevel;
	pItem->nRF = signal.s.nRF;
	pItem->dSNR = signal.s.dSNR;
	pItem->fRough = signal.fRough;
	pItem->fSNR = Tuner_KnowsSNR(&signal);		// without a lock too, if the receiver follows the carrier
	if (pItem->fLocked && signal.s.nStandard != 0)
	{
		pItem->nStandard = signal.s.nStandard;
		pItem->nModulation = signal.s.nModulation;
		pItem->nCodeRate = signal.s.nCodeRate;
	}
}

#define LOCK_TIME 2500					// ms, twice as much for low symbol rates
#define NO_PACKETS_TIME 2500			// locked, but there is no transport stream in it
#define TABLES_TIME 8000
#define RATE_TIME 1200					// so long at least, for the bit rate and until the SNR has settled
#define NO_NAMES_TIME 2500				// all PIDs are known, but not a single name has come: they are sent every 2 s
#define FAST_LOCK_TIME 1500				// the search has just had it, and with these numbers it takes less than 0.3 s
#define FAST_RATE_TIME 700
#define OLD_BYTES (96256 + TS_BUFFER_SIZE)	// what the driver and the source module may still have of the last transponder

static void BeginItem(int nItem, SCANITEM * pItem, SEGMENT * p, int nPercent)
{
	char szMessage[128];

	BlindScan_Lock();
	state.pItems[nItem].nState = SCAN_ITEM_CHECKING;
	state.nVersion++;
	*pItem = state.pItems[nItem];
	if (pItem->again.fSet)
	{
		pItem->nFrequency = pItem->again.nFrequency;
		pItem->dwSymbolRate = pItem->again.dwSymbolRate;
		pItem->nStandard = pItem->again.nStandard;
		pItem->nModulation = pItem->nCodeRate = 0;
		pItem->fLevel = pItem->fSNR = FALSE;
		memset(&pItem->psi, 0, sizeof(pItem->psi));
		pItem->psi.nTransportStreamID = pItem->psi.nOriginalNetworkID = -1;
	}
	sprintf(szMessage, "Checking %d of %d: %.1f MHz %c", nItem + 1, state.nItems, pItem->nFrequency / 1000.0, BlindScan_PolarityLetter(pItem->nPolarity));
	SetProgress(SCAN_CHECK, nPercent, szMessage);
	BlindScan_Unlock();

	p->nPolarity = pItem->nPolarity;
	p->nVoltage = pItem->nVoltage;
	p->n22KHz = pItem->n22KHz;
	p->nLNBFrequency = pItem->nLNBFrequency;
	p->nInput = pItem->nSwitchInput;
}

static void EndItem(int nItem, SCANITEM * pItem, int nState)
{
	pItem->nState = nState;
	BlindScan_Lock();
	if (pItem->again.fSet && nState != SCAN_ITEM_DONE)
	{
		LocalFree(pItem->psi.pServices);
		state.pItems[nItem].nState = SCAN_ITEM_DONE;	// what was known before is still right
	}
	else
	{
		LocalFree(state.pItems[nItem].psi.pServices);
		state.pItems[nItem] = *pItem;
	}
	state.pItems[nItem].again.fSet = FALSE;
	state.nVersion++;
	BlindScan_Unlock();
	if (fArc && !fSignalOnly && nState == SCAN_ITEM_DONE)
		ArcScan_ItemDone(nItem, pItem);
}

// One that the user doesn't want to see isn't tuned
static BOOL fCheckingFast;				// CheckFast() is at it

static BOOL SkipItem(int nItem)
{
	SCANITEM * p = &state.pItems[nItem];

	// To find the strongest one, those that the chip couldn't receive aren't needed. The driver would take 25 s for each of them
	if (fSignalOnly && nItem < nFastItems)
	{
		SCANITEM item;

		return p->nState != SCAN_ITEM_FOUND || (BlindScan_GetStrongest(&item) && item.fLocked && !fCheckingFast);
	}
	if (!fArc || fSignalOnly || (p->nState != SCAN_ITEM_FOUND && !p->again.fSet) || (!p->fIgnored && !ArcScan_IsIgnored(p)))
		return FALSE;
	BlindScan_Lock();
	p->nState = SCAN_ITEM_DONE;
	p->fIgnored = TRUE;
	p->again.fSet = FALSE;
	state.nVersion++;
	BlindScan_Unlock();
	return TRUE;
}

#define SIGNAL_SETTLE 250				// ms

static void ReadOnlySignal(SCANITEM * pItem)
{
	int i;

	for (i = 0; i < 3 && !fAbort; i++)
	{
		Wait(SIGNAL_SETTLE);			// the first one after the lock is too low
		ReadSignal(pItem, TRUE);
	}
}

static double ExactTime()				// ms
{
	LARGE_INTEGER liNow, liFrequency;

	QueryPerformanceCounter(&liNow);
	QueryPerformanceFrequency(&liFrequency);
	return liNow.QuadPart * 1000.0 / liFrequency.QuadPart;
}

// It's locked: reads the services, the bit rate and the signal. nOld: bytes to leave out at the beginning. FALSE: no packets
static BOOL ReadItem(SCANITEM * pItem, PSI * pPSI, int nOld, DWORD dwRateTime)
{
	int nSlow = pItem->dwSymbolRate < 5000000 && dwRateTime == RATE_TIME ? 2 : 1;
	DWORD dwStart = GetTickCount(), dwOldTime = (DWORD)(3.0 * nOld * 8000 / max(500000, pItem->dwSymbolRate));	// some have less than one bit per symbol
	double dFirst = 0, dLast = 0;		// ms
	BOOL fSkip = TRUE;
	SCANITEM last;
	int i;

	while (!fAbort)
	{
		DWORD dwNow;
		int nSize;

		while ((nSize = TakeBuffer(fSkip ? NULL : pPSI)) > 0)
		{
			dLast = ExactTime();
			if (fSkip)
				nOld -= nSize;
		}
		dwNow = GetTickCount();
		// Some buffers come at once, so the time counts from the end of them
		if (fSkip && dLast > 0 && nOld <= 0)
		{
			fSkip = FALSE;
			dFirst = dLast;
			dwStart = dwNow;
		}
		if (fSkip ? dwNow - dwStart > NO_PACKETS_TIME * nSlow + dwOldTime : dwNow - dwStart > (DWORD)TABLES_TIME * nSlow)
			break;
		if (!fSkip && dwNow - dwStart > dwRateTime && (Psi_IsComplete(pPSI) || (dwNow - dwStart > (DWORD)NO_NAMES_TIME && Psi_HasPIDs(pPSI) && !Psi_HasNames(pPSI))))
			break;
		Sleep(10);
	}
	if (!fSkip && dLast - dFirst > 200)
		pItem->dwBitrate = (DWORD)(Psi_GetPacketCount(pPSI) * 188.0 * 8 * 1000 / (dLast - dFirst));
	last = *pItem;
	for (i = 0; i < 6 && !fAbort && (i == 0 || !last.fLocked); i++)
	{
		if (i > 0)
			Wait(100);
		ReadSignal(&last, TRUE);		// the first one after the lock is too low
	}
	if (last.fLevel && (last.fLocked || last.fSNR))
	{
		last.fLocked = last.fLocked || pItem->fLocked;	// it was locked, also when there's a short dropout just now
		*pItem = last;
	}
	Psi_GetResult(pPSI, &pItem->psi);
	return !fSkip && Psi_GetPacketCount(pPSI) > 0;
}

static char * CheckItem(int nItem)
{
	SCANITEM item;
	SEGMENT s;
	PSI * pPSI;
	char * szError = NULL;
	int nResult = TUNE_NOT_LOCKED, nTry, nSlow;

	BeginItem(nItem, &item, &s, CHECK_PERCENT + nItem * (100 - CHECK_PERCENT) / state.nItems);
	nSlow = item.dwSymbolRate < 5000000 ? 2 : 1;
	pPSI = Psi_Open();
	if (pPSI == NULL)
		return "There isn't enough memory.";

	for (nTry = 0; nTry < 2 && !item.fLocked && !fAbort && szError == NULL; nTry++)
	{
		DWORD dwStart;

		szError = TuneTuner(&s, (item.nFrequency + 500) / 1000, (item.dwSymbolRate + 500) / 1000, item.nStandard, &nResult);
		dwStart = GetTickCount();
		while (szError == NULL && !fAbort)
		{
			ReadSignal(&item, nResult == TUNE_LOCKED);
			if (item.fLocked || GetTickCount() - dwStart > (DWORD)LOCK_TIME * nSlow)
				break;
			Wait(250);
		}
	}
	if (item.fLocked && szError == NULL && !fAbort)
	{
		if (fSignalOnly)
			ReadOnlySignal(&item);
		else
		{
			Wait(100);					// the packets of the last transponder that are still on their way
			if (ReadItem(&item, pPSI, 1, RATE_TIME) && fArc)
				ArcScan_Grab(&item);
		}
	}
	Psi_Close(pPSI);
	EndItem(nItem, &item, fAbort || szError != NULL ? SCAN_ITEM_FOUND : SCAN_ITEM_DONE);
	return szError;
}

static BOOL IsOfSegment(SCANITEM * pItem, SEGMENT * p)
{
	return pItem->nPolarity == p->nPolarity && pItem->nVoltage == p->nVoltage && pItem->n22KHz == p->n22KHz && pItem->nLNBFrequency == p->nLNBFrequency;
}

// The ones that have just been found by SearchFast(), without a new filter graph for each of them. What can't be received this
// way stays SCAN_ITEM_FOUND and gets its turn with CheckItem()
static char * CheckFast(int nSegment)
{
	BOOL fPackets = FALSE;
	int i;

	fCheckingFast = TRUE;
	for (i = 0; i < nFastItems && !fAbort; i++)
	{
		SCANITEM item;
		SEGMENT s;
		PSI * pPSI;
		SOURCECARRIER carrier = {0};
		BOOL fDone = FALSE;

		if (state.pItems[i].nState != SCAN_ITEM_FOUND || !IsOfSegment(&state.pItems[i], &segment[nSegment]) || SkipItem(i))
			continue;
		if ((pPSI = Psi_Open()) == NULL)
			return "There isn't enough memory.";
		BeginItem(i, &item, &s, (nSegment * 100 + CHECK_PERCENT + i * (100 - CHECK_PERCENT) / nFastItems) / nSegments);
		carrier.dwFrequency = abs(item.nFrequency - item.nLNBFrequency * 1000);
		carrier.dwSymbolRate = item.dwSymbolRate;
		if (Tuner_FastLock(&carrier, FAST_LOCK_TIME))
		{
			while (TakeBuffer(NULL))
				;
			item.fLocked = TRUE;		// the driver only says that a moment later
			if (fSignalOnly)
			{
				ReadOnlySignal(&item);
				fDone = TRUE;
			}
			else if (Tuner_FastIsWeak())	// nothing can be read, and the driver can't do more: only the level
			{
				item.fLocked = FALSE;
				ReadSignal(&item, FALSE);
				item.fLocked = FALSE;
				fDone = item.fLevel;
			}
			else if (ReadItem(&item, pPSI, OLD_BYTES, FAST_RATE_TIME))
			{
				fPackets = fDone = TRUE;
				if (fArc)
					ArcScan_Grab(&item);
			}
			else if (Tuner_FastTooWeak())
			{
				item.fLocked = FALSE;	// the driver can't do more with it, and it would take 25 s
				fDone = item.fLevel;
			}
			else
				fDone = item.fLevel && fPackets && item.dwSymbolRate >= 5000000;	// packets come this way, but this one doesn't have any
		}
		Psi_Close(pPSI);
		if (fDone && !fAbort)
			EndItem(i, &item, SCAN_ITEM_DONE);
		else
		{
			BlindScan_Lock();
			LocalFree(item.psi.pServices);
			state.pItems[i].nState = SCAN_ITEM_FOUND;
			state.nVersion++;
			BlindScan_Unlock();
		}
	}
	fCheckingFast = FALSE;
	Tuner_FastClose();
	return NULL;
}

#define FIRST_PASS_PERCENT 60
#define SEARCH_FIXED_TIME 4000			// ms, measured with a TBS 6904SE: 11 s for 100 MHz, 31 to 35 s for 500 MHz
#define SEARCH_TIME_PER_MHZ 62
#define SEARCH_MAXIMUM_TIME 900000

// What isn't seen as a whole at the end of the range is left out by the driver of the 6904SE, that's up to 32 MHz. Its list of what it wants
// to try has 200 places, without a check
#define SEARCH_MARGIN 36				// MHz
#define SEARCH_PIECE 500

static int nSearching;					// the segment

static void FastFound(PSOURCECARRIER pCarrier, double dDone)
{
	while (TakeBuffer(NULL))
		;
	if (pCarrier != NULL)
	{
		AddCarrier(&segment[nSearching], pCarrier, 0);
		nFastItems = state.nItems;
	}
	SetProgress(SCAN_SEARCH, (int)((nSearching * 100 + dDone * CHECK_PERCENT) / nSegments), NULL);
}

// The tuner is tuned to nFrequency. FALSE: not possible with this tuner, or something is wrong
// The other tuners of the card may be searching for another TSReader, see arclink_ce.c. FALSE: stopped
static BOOL WaitForCard()
{
	char szMessage[sizeof(state.szMessage)];
	BOOL fWaited = FALSE;

	while (!Tuner_BeginSearch(0))
	{
		if (!fWaited)
		{
			BlindScan_Lock();
			strcpy(szMessage, state.szMessage);
			BlindScan_Unlock();
			BlindScan_SetText("Waiting for the search of another tuner of this card");
		}
		fWaited = TRUE;
		if (fAbort)
			return FALSE;
		Wait(50);
	}
	if (fWaited)
		BlindScan_SetText(szMessage);
	return TRUE;
}

static BOOL SearchFast(int nSegment, int nFrequency, int nSymbolRate, int nFirstIF, int nLastIF, BOOL fLocked)
{
	int nFound;

	if (!Tuner_FastOpen(abs(nFrequency - segment[nSegment].nLNBFrequency) * 1000, nSymbolRate * 1000, &fAbort))
		return FALSE;
	nSearching = nSegment;
	if (!WaitForCard())
		return TRUE;
	nFound = Tuner_FastSearch(nFirstIF * 1000, nLastIF * 1000, FastFound);
	Tuner_EndSearch();
	if (fAbort || nFound > 0 || (nFound == 0 && !fLocked))
		return TRUE;
	Tuner_FastClose();					// there is one at least, it has just been received
	return FALSE;
}

// With the search of the driver. nFirst, nLast: a part of the whole range, in MHz after the LNB. dwStart: of the first part
static char * SearchPiece(int nSegment, int nFirst, int nLast, int nFirstIF, int nLastIF, DWORD dwStart)
{
	SEGMENT * p = &segment[nSegment];
	SOURCECARRIER * pCarriers;
	BOOL fDone = FALSE;
	DWORD dwPieceStart, dwExpected = SEARCH_FIXED_TIME + (nLastIF - nFirstIF) * SEARCH_TIME_PER_MHZ;
	char * szError = NULL;
	int nSeen = 0, nErrors = 0, nPosition = 0;

	while (Tuner_ScanRest() > 0 && !fAbort)
		Wait(100);
	if (fAbort)
		return NULL;
	pCarriers = LocalAlloc(LPTR, 200 * sizeof(SOURCECARRIER));
	if (pCarriers == NULL)
		return "There isn't enough memory.";
	if (!Tuner_ScanStart(p->nVoltage, p->n22KHz, nFirst * 1000, min(LAST_IF, nLast + SEARCH_MARGIN) * 1000))
	{
		LocalFree(pCarriers);
		return "The tuner didn't accept the scan.";
	}
	dwPieceStart = GetTickCount();
	while (!fDone && !fAbort && GetTickCount() - dwPieceStart < SEARCH_MAXIMUM_TIME)
	{
		int nCount, nTime;

		Wait(500);
		nCount = Tuner_ScanGet(pCarriers, 200, &fDone);
		if (nCount < 0 && ++nErrors > 10)
		{
			szError = "The tuner doesn't answer any more.";
			break;
		}
		if (nCount >= 0)
			nErrors = 0;
		for (; nSeen < nCount; nSeen++)
		{
			int nIF = pCarriers[nSeen].dwFrequency / 1000;

			if (nIF < nFirstIF - 1 || nIF > nLastIF)
				continue;
			AddCarrier(p, &pCarriers[nSeen], 0);
			nPosition = max(nPosition, (nIF - nFirstIF) * 95 / (nLastIF - nFirstIF));
		}
		nTime = (int)min(95, (GetTickCount() - dwStart) / (dwExpected / 100));
		SetProgress(SCAN_SEARCH, (nSegment * 100 + min(95, max(nTime, nPosition))) * CHECK_PERCENT / 100 / nSegments, NULL);
	}
	Tuner_ScanStop();
	LocalFree(pCarriers);
	return szError;
}

static char * SearchSegment(int nSegment)
{
	SEGMENT * p = &segment[nSegment];
	DWORD dwStart;
	char szMessage[128], * szError = NULL;
	BOOL fLocked, fInside;
	int i, nFirstIF, nLastIF, nResult, nFrequency = before.ss.nFrequency, nSymbolRate = before.ss.nSymbolRate, nStandard = 0;

	sprintf(szMessage, "Searching %d - %d MHz %c%s", p->nFrom, p->nTo, BlindScan_PolarityLetter(p->nPolarity), nPass > 0 ? " again for missed ones" : "");
	SetProgress(SCAN_SEARCH, nSegment * CHECK_PERCENT / nSegments, szMessage);

	RestoreTuning();
	// Switches the LNB and the DiSEqC input. The transponder from before locks at once, also when it's outside of the range. Where
	// there is nothing it takes some 10 s
	if (fArc || before.nPolarity != p->nPolarity || before.ss.nPolarity != p->nVoltage || before.ss.nLNBFrequency != p->nLNBFrequency || before.ss.n22KHz != p->n22KHz)
	{
		nFrequency = (p->nFrom + p->nTo) / 2;
		nSymbolRate = 27500;
		nStandard = SOURCE_STANDARD_DVBS2;
	}
	if (nMotorFrequency == nFrequency && segmentMotor.nPolarity == p->nPolarity && segmentMotor.nVoltage == p->nVoltage && segmentMotor.n22KHz == p->n22KHz &&
		segmentMotor.nLNBFrequency == p->nLNBFrequency)
	{
		SetTuning(nFrequency, p->nPolarity, nSymbolRate, p->nInput, p->nLNBFrequency, p->n22KHz, p->nVoltage, nStandard);
		nResult = TUNE_NOT_LOCKED;		// it has just been tuned there for the motor
		nMotorFrequency = 0;
	}
	else
		szError = TuneTuner(p, nFrequency, nSymbolRate, nStandard, &nResult);
	if (szError != NULL || fAbort)
		return szError;
	if (!Tuner_CanScan())
		return BlindScan_ErrorText(SCAN_NOT_SUPPORTED);

	nFirstIF = p->nLNBFrequency > p->nTo ? p->nLNBFrequency - p->nTo : p->nFrom - p->nLNBFrequency;
	nLastIF = nFirstIF + p->nTo - p->nFrom;
	// The module only looks once, too early, and often says that it isn't locked. Asking the driver takes seconds
	fLocked = nResult == TUNE_LOCKED || (before.fLocked && nStandard == 0);
	fInside = nFrequency >= p->nFrom && nFrequency <= p->nTo;
	if (nPass == 0 && SearchFast(nSegment, nFrequency, nSymbolRate, nFirstIF, nLastIF, fLocked && fInside))
		return CheckFast(nSegment);
	dwStart = GetTickCount();
	while (!fLocked && fInside && nStandard == 0 && !fAbort && GetTickCount() - dwStart < 1500)
	{
		SCANITEM item = {0};

		Wait(100);
		ReadSignal(&item, FALSE);
		fLocked = item.fLocked;
	}
	if (fAbort)
		return NULL;
	if (nPass == 0)
	{
		fAgain[nSegment] = TRUE;
		if (nPercents == 100)
		{
			nFirstPercent = min(FIRST_PASS_PERCENT - 10, state.nPercent);	// SearchFast() may have got somewhere
			nPercents = FIRST_PASS_PERCENT - nFirstPercent;
		}
	}
	dwStart = GetTickCount();
	for (i = nFirstIF; i < nLastIF && szError == NULL && !fAbort; i += SEARCH_PIECE)
	{
		if (WaitForCard())
		{
			szError = SearchPiece(nSegment, i, min(nLastIF, i + SEARCH_PIECE), nFirstIF, nLastIF, dwStart);
			Tuner_EndSearch();
		}
	}
	if (fLocked && fInside && nStandard == 0 && szError == NULL && !fAbort)
	{
		SOURCECARRIER carrier = {0};		// it has just been received, so it's there, also when the search has missed it

		carrier.dwFrequency = abs(nFrequency - p->nLNBFrequency) * 1000;
		carrier.dwSymbolRate = nSymbolRate * 1000;
		carrier.nStandard = before.ss.nADVModulationMode == ADV_MOD_DVB_QPSK ? SOURCE_STANDARD_DVBS : before.ss.nADVModulationMode == ADV_MOD_DSS_QPSK ? SOURCE_STANDARD_DSS : SOURCE_STANDARD_DVBS2;
		AddCarrier(p, &carrier, 3000);	// this number is rounded, and maybe it was typed in
	}
	return szError;
}

static char * SearchAndCheck()
{
	char * szError = NULL, * szCheckError = NULL;
	int i;

	for (i = 0; i < nSegments && szError == NULL && !fAbort; i++)
		if (nPass == 0 || fAgain[i])
			szError = SearchSegment(i);
	// What the second pass has found so far is checked in any case
	for (i = 0; i < state.nItems && (szError == NULL || nPass > 0) && szCheckError == NULL && !fAbort; i++)
		if ((state.pItems[i].nState == SCAN_ITEM_FOUND || state.pItems[i].again.fSet) && !SkipItem(i))
			szCheckError = CheckItem(i);
	return szCheckError != NULL ? szCheckError : szError;
}

// The whole search of what the dish looks at
static char * SearchAll(char ** pszSecondError)
{
	char * szError;
	int i;

	nFastItems = nPass = nFirstPercent = 0;
	nPercents = 100;
	memset(fAgain, 0, sizeof(fAgain));
	szError = SearchAndCheck();
	// The search of the drivers misses some, with the TBS 6904SE one of ten also when they are strong, but others the next time. The
	// list is complete enough to be used until then, also when there's an error here
	for (i = 0; i < nSegments && !fAgain[i]; i++)
		;
	if (i < nSegments && szError == NULL && !fAbort && !fSignalOnly)
	{
		nPass = 1;
		nFirstPercent = max(FIRST_PASS_PERCENT, state.nPercent);
		nPercents = 100 - nFirstPercent;
		*pszSecondError = SearchAndCheck();
	}
	nFirstPercent = 0;
	nPercents = 100;
	return szError;
}

static void MakeSegments(int nFrom, int nTo, int nPolarity);

// ---- For ArcScan_Run() ----

BOOL BlindScan_IsStopping()
{
	return fAbort;
}

void BlindScan_Wait(DWORD dwTime)
{
	Wait(dwTime);
}

void BlindScan_Clear()
{
	int i;

	BlindScan_Lock();
	for (i = 0; i < state.nItems; i++)
		LocalFree(state.pItems[i].psi.pServices);
	memset(state.pItems, 0, state.nItems * sizeof(SCANITEM));
	state.nItems = state.nPercent = 0;
	state.nVersion++;
	BlindScan_Unlock();
}

void BlindScan_SetText(char * szText)
{
	BlindScan_Lock();
	lstrcpyn(state.szMessage, szText, sizeof(state.szMessage));
	BlindScan_Unlock();
}

char * BlindScan_TuneForMotor()
{
	SEGMENT s;
	char * szError;
	int nResult, nFrequency;

	RestoreTuning();					// MakeSegments() looks at it
	MakeSegments(state.nFrom, state.nTo, SCAN_HORIZONTAL);
	if (nSegments == 0)
		MakeSegments(state.nFrom, state.nTo, SCAN_VERTICAL);
	if (nSegments == 0)
		return BlindScan_ErrorText(SCAN_BAD_RANGE);
	s = segment[0];
	nFrequency = (s.nFrom + s.nTo) / 2;
	s.nVoltage = 1;
	szError = TuneTuner(&s, nFrequency, 27500, SOURCE_STANDARD_DVBS2, &nResult);
	if (szError == NULL)
	{
		segmentMotor = s;
		nMotorFrequency = nFrequency;
	}
	return szError;
}

char * BlindScan_SearchHere(int nPolarity, BOOL fOnlySignal)
{
	char * szError, * szSecondError = NULL;
	int i, j;

	BlindScan_Clear();
	RestoreTuning();
	MakeSegments(state.nFrom, state.nTo, nPolarity);
	// The ones with 18 V first: that's what the tuner has for the motor
	for (i = 1; i < nSegments; i++)
	{
		SEGMENT s = segment[i];

		for (j = i; j > 0 && s.nVoltage > segment[j - 1].nVoltage; j--)
			segment[j] = segment[j - 1];
		segment[j] = s;
	}
	fSignalOnly = fOnlySignal;
	szError = SearchAll(&szSecondError);
	fSignalOnly = FALSE;
	return szError;
}

BOOL BlindScan_GetStrongest(SCANITEM * pItem)
{
	int i, nBest = -1;

	BlindScan_Lock();
	for (i = 0; i < state.nItems; i++)
	{
		SCANITEM * p = &state.pItems[i], * pBest = &state.pItems[max(0, nBest)];

		if (p->fSNR && p->nState == SCAN_ITEM_DONE && (nBest == -1 || (p->fLocked && !pBest->fLocked) || (p->fLocked == pBest->fLocked && p->dSNR > pBest->dSNR)))
			nBest = i;
	}
	if (nBest != -1)
	{
		*pItem = state.pItems[nBest];
		memset(&pItem->psi, 0, sizeof(pItem->psi));
	}
	BlindScan_Unlock();
	return nBest != -1;
}

char * BlindScan_TuneTo(const SCANITEM * pItem, BOOL fMotor)
{
	SEGMENT s = {0};
	SCANITEM item = *pItem;
	DWORD dwStart;
	char * szError;
	int nResult;

	s.nPolarity = item.nPolarity;
	s.nVoltage = fMotor ? 1 : item.nVoltage;
	s.n22KHz = item.n22KHz;
	s.nLNBFrequency = item.nLNBFrequency;
	s.nInput = item.nSwitchInput;
	szError = TuneTuner(&s, (item.nFrequency + 500) / 1000, (item.dwSymbolRate + 500) / 1000, item.nStandard, &nResult);
	dwStart = GetTickCount();
	while (szError == NULL && !fAbort && !(fMotor && item.nVoltage != 1) && GetTickCount() - dwStart < LOCK_TIME * 2)
	{
		ReadSignal(&item, nResult == TUNE_LOCKED);
		if (item.fLocked && item.fSNR)
			break;
		Wait(250);
	}
	return szError;
}

BOOL BlindScan_ReadSNR(double * pdSNR, BOOL * pfRough)
{
	TUNERSIGNAL signal = {0};

	Tuner_Read(&signal, FALSE, NULL);
	*pdSNR = signal.s.dSNR;
	*pfRough = signal.fRough;
	return Tuner_KnowsSNR(&signal);
}

int BlindScan_TakePackets(void (* Take)(BYTE * pData, int nLength))
{
	int nSize;

	TakePackets = Take;
	nSize = TakeBuffer(NULL);
	TakePackets = NULL;
	return nSize;
}

void BlindScan_TuneAfter(const SCANITEM * pItem)
{
	fTuneItemAfter = pItem != NULL;
	if (pItem != NULL)
		itemAfter = *pItem;
}

static DWORD WINAPI ScanThread(LPVOID lpv)
{
	char * szError, * szSecondError = NULL, szMessage[160];

	CoInitializeEx(NULL, COINIT_MULTITHREADED);
	nBuffer = nMotorFrequency = 0;
	if (fArc)
		before.fLocked = FALSE;			// the dish leaves it
	szError = fArc ? ArcScan_Run() : SearchAll(&szSecondError);
	Positioner_StopAgain();
	Tuner_Close();
	CoUninitialize();
	if (fArc)
		ArcScan_GetResult(szMessage, sizeof(szMessage), szError);
	else if (fAbort)
		sprintf(szMessage, "Stopped - %d transponder%s", state.nItems, state.nItems == 1 ? "" : "s");
	else if (szSecondError != NULL)
	{
		_snprintf(szMessage, sizeof(szMessage), "%d transponder%s found. The second search failed: %s", state.nItems, state.nItems == 1 ? "" : "s", szSecondError);
		szMessage[sizeof(szMessage) - 1] = '\0';
	}
	else if (szError == NULL)
		sprintf(szMessage, "%d transponder%s found", state.nItems, state.nItems == 1 ? "" : "s");
	else
		lstrcpyn(szMessage, szError, sizeof(szMessage));
	SetProgress(fAbort ? SCAN_STOPPED : szError != NULL ? SCAN_FAILED : SCAN_DONE, 100, szMessage);
	PostMessage(v->hWndMainWindow, WM_BLINDSCAN, (WPARAM)lpv, 0);
	return 0;
}

// ---- Start and end ----

int BlindScan_IsSupported()
{
	int nCanScan;

	if ((v->dwSourceCapabilities & CAPABILITIES_POWER) == 0)
		return SCAN_NOT_SUPPORTED;
	if (BlindScan_IsActive())
		return SCAN_OK;
	if (!v->fRunning)
		return SCAN_NOT_RUNNING;
	nCanScan = Signal_CanScan();
	return nCanScan == 1 ? SCAN_OK : nCanScan == 0 ? SCAN_NOT_SUPPORTED : SCAN_BUSY;
}

static void AddSegment(int nFrom, int nTo, int nPolarity)
{
	SEGMENT * p = &segment[nSegments];

	if (nFrom >= nTo || nSegments == MAX_SEGMENTS)
		return;
	p->nPolarity = nPolarity;
	p->nInput = v->ss.nDiSEqCInput;
	GetLNB((nFrom + nTo) / 2, nPolarity, p->nInput, &p->nLNBFrequency, &p->n22KHz, &p->nVoltage);
	// What the tuner can receive with this LNB. If its frequency is above the band, as with C band, it's the other way round
	if (p->nLNBFrequency > nTo)
	{
		p->nFrom = max(nFrom, p->nLNBFrequency - LAST_IF);
		p->nTo = min(nTo, p->nLNBFrequency - FIRST_IF);
	}
	else
	{
		p->nFrom = max(nFrom, p->nLNBFrequency + FIRST_IF);
		p->nTo = min(nTo, p->nLNBFrequency + LAST_IF);
	}
	if (p->nTo - p->nFrom >= 5)
		nSegments++;
}

static void MakeSegments(int nFrom, int nTo, int nPolarity)
{
	int nInput = v->ss.nDiSEqCInput, nSplit = 0, i;

	if (nInput >= 1 && nInput <= MAX_SWITCH_PARAMETERS)
		nSplit = v->sp[nInput - 1].nSwitchFrequency;
	nSegments = 0;
	for (i = SCAN_VERTICAL; i <= SCAN_HORIZONTAL; i++)
	{
		if (nPolarity != SCAN_BOTH && nPolarity != i)
			continue;
		if (nSplit > nFrom && nSplit < nTo)
		{
			AddSegment(nFrom, nSplit, i);
			AddSegment(nSplit, nTo, i);
		}
		else
			AddSegment(nFrom, nTo, i);
	}
}

// The usual band for the LNB in use
void BlindScan_GetRangeOfLNB(int nLNB, int * pnFrom, int * pnTo)
{
	if (nLNB == 10750)
		*pnFrom = 11700, *pnTo = 12200;
	else if (nLNB == 9750 || nLNB == 10600)
		*pnFrom = 10700, *pnTo = 12750;
	else if (nLNB > 5000 && nLNB < 6000)
		*pnFrom = nLNB - 1450, *pnTo = nLNB - FIRST_IF;
	else
		*pnFrom = nLNB + FIRST_IF, *pnTo = nLNB + 1450;
}

void BlindScan_GetRange(int * pnFrom, int * pnTo)
{
	*pnFrom = v->nBlindScanFrom;
	*pnTo = v->nBlindScanTo;
	MakeSegments(*pnFrom, *pnTo, SCAN_BOTH);
	if (*pnFrom <= 0 || *pnTo <= *pnFrom || nSegments == 0)		// none yet, or for another LNB
		BlindScan_GetRangeOfLNB(v->ss.nLNBFrequency, pnFrom, pnTo);
}

static void CALLBACK StatusTimer(HWND hWnd, UINT uMsg, UINT_PTR nID, DWORD dwTime)
{
	char szText[200];

	if (!BlindScan_IsActive())
	{
		KillTimer(hWnd, nID);
		return;
	}
	if (fArc)
	{
		int nPercent;

		strcpy(szText, "Belt scan: ");
		ArcScan_GetStatus(szText + strlen(szText), sizeof(szText) - 16, &nPercent);
	}
	else
	{
		BlindScan_Lock();
		sprintf(szText, "Blindscan: %s (%d%%)", state.szMessage, state.nPercent);
		BlindScan_Unlock();
	}
	UpdateMainStatusText(szText);
}

#define TIMER_STATUS 0x5343

static int StartScan(int nFrom, int nTo, int nPolarity, BOOL fForce, BOOL fForArc)
{
	int nResult = BlindScan_IsSupported(), nLastFrom, nLastTo, i;
	BOOL fOpened, fQuiet = v->ss.fQuietMode;
	DWORD dwID;

	if (nResult != SCAN_OK)
		return nResult;
	if (BlindScan_IsActive() || Source_IsOpening() || Source_IsBusy() || v->hSource == NULL)
		return SCAN_BUSY;
	if (!IsWindowEnabled(v->hWndMainWindow))
		return SCAN_WINDOW_OPEN;		// the one of the positioner could move the dish during the scan
	BlindScan_GetRange(&nLastFrom, &nLastTo);
	if (nFrom <= 0)
		nFrom = nLastFrom;
	if (nTo <= 0)
		nTo = nLastTo;
	if (nPolarity < 0)
		nPolarity = v->nBlindScanPolarity >= SCAN_VERTICAL && v->nBlindScanPolarity <= SCAN_BOTH ? v->nBlindScanPolarity : v->nPolarity;
	if (nPolarity > SCAN_BOTH || nFrom >= nTo || nTo > 50000)
		return SCAN_BAD_RANGE;
	MakeSegments(nFrom, nTo, nPolarity);
	if (nSegments == 0)
		return SCAN_BAD_RANGE;
	for (i = 0; i < nSegments; i++)
		if (segment[i].nVoltage != 0 && segment[i].nVoltage != 1)
			return SCAN_NO_POWER;		// somebody else powers the LNB, better don't do it as well
	if (!fForce && Record_IsActive())
		return SCAN_RECORDING;

	BlindScan_Lock();
	for (i = 0; i < state.nItems; i++)
		LocalFree(state.pItems[i].psi.pServices);
	if (state.pItems == NULL)
		state.pItems = LocalAlloc(LPTR, MAX_ITEMS * sizeof(SCANITEM));
	state.nItems = 0;
	state.nVersion++;
	BlindScan_Unlock();
	if (state.pItems == NULL)
		return SCAN_ERROR;
	state.nFrom = nFrom;
	state.nTo = nTo;
	state.nPolarity = nPolarity;
	if (!fForArc)
	{
		v->nBlindScanFrom = nFrom;
		v->nBlindScanTo = nTo;
		v->nBlindScanPolarity = nPolarity;
	}
	fArc = fForArc;
	fTuneItemAfter = fSignalOnly = FALSE;

	Record_Stop();
	SaveTuning();
	RestartTSReader_Stop(v->hWndMainWindow);
	v->fRunning = FALSE;
	if (fQuietTuning)
		v->ss.fQuietMode = TRUE;		// nobody is at this PC
	fOpened = Init(&v->ss);				// it stays suspended: the main window doesn't ask it for the signal
	v->ss.fQuietMode = fQuiet;
	if (!fOpened)
		Tuner_ForgetGraph();			// the module has released it
	Source_SetClosed(FALSE);
	fHolding = TRUE;
	fAbort = FALSE;
	nTuneAfter = -1;
	state.nPercent = nFirstPercent = 0;
	nPercents = 100;
	SetProgress(SCAN_SEARCH, 0, "Opening the tuner");
	state.fActive = TRUE;
	hScanThread = !fOpened ? NULL : CreateThread(NULL, 0, ScanThread, (LPVOID)InterlockedIncrement(&nScanID), 0, &dwID);
	if (hScanThread == NULL)
	{
		state.fActive = FALSE;
		SetProgress(SCAN_FAILED, 0, BlindScan_ErrorText(SCAN_ERROR));
		Retune(before.ss.nFrequency, before.nPolarity, before.ss.nSymbolRate, before.ss.nDiSEqCInput, before.ss.nLNBFrequency, before.ss.n22KHz, before.ss.nPolarity, 0);
		return SCAN_ERROR;
	}
	Source_SetRestarting(FALSE);
	SetTimer(v->hWndMainWindow, TIMER_STATUS, 500, StatusTimer);
	return SCAN_OK;
}

int BlindScan_Start(int nFrom, int nTo, int nPolarity, BOOL fForce)
{
	return StartScan(nFrom, nTo, nPolarity, fForce, FALSE);
}

int BlindScan_StartArc(int nFrom, int nTo, int nPolarity, BOOL fForce)
{
	return StartScan(nFrom, nTo, nPolarity, fForce, TRUE);
}

void BlindScan_Stop()
{
	if (!BlindScan_IsActive())
		return;
	fAbort = TRUE;
	BlindScan_Lock();
	strcpy(state.szMessage, "Stopping");
	BlindScan_Unlock();
}

BOOL BlindScan_Release()
{
	HANDLE hThread;

	BlindScan_Lock();
	hThread = hScanThread;
	hScanThread = NULL;
	BlindScan_Unlock();
	if (hThread != NULL)
	{
		fAbort = TRUE;
		// Its Tune() may send messages to the window
		while (MsgWaitForMultipleObjects(1, &hThread, FALSE, INFINITE, QS_SENDMESSAGE) == WAIT_OBJECT_0 + 1)
		{
			MSG msg;

			PeekMessage(&msg, NULL, WM_NULL, WM_NULL, PM_NOREMOVE | PM_QS_SENDMESSAGE);
		}
		CloseHandle(hThread);
		state.fActive = FALSE;
	}
	if (!fHolding)
		return FALSE;
	fHolding = FALSE;
	RestoreTuning();
	return TRUE;
}

void BlindScan_Done(WPARAM wParam)
{
	int nItem = nTuneAfter;

	if (hScanThread == NULL || (LONG)wParam != nScanID)
		return;							// the source has been taken for something else meanwhile
	if (ArcLink_IsTuner())
	{
		ArcScan_Ended();				// the program ends soon, there's nothing to tune
		return;
	}
	nTuneAfter = -1;
	if (nItem >= 0 && nItem < state.nItems)
		TuneItem(nItem);
	else if (fTuneItemAfter)
		TuneThis(itemAfter);
	else
		Retune(before.ss.nFrequency, before.nPolarity, before.ss.nSymbolRate, before.ss.nDiSEqCInput, before.ss.nLNBFrequency, before.ss.n22KHz, before.ss.nPolarity, 0);
	if (fArc)
		ArcScan_Ended();
}

int BlindScan_Tune(int nItem, BOOL fForce)
{
	if (nItem < 0 || nItem >= state.nItems)
		return SCAN_BAD_ITEM;
	if (BlindScan_IsActive())
	{
		nTuneAfter = nItem;
		BlindScan_Stop();
		return SCAN_OK;
	}
	if (Source_IsOpening() || Source_IsBusy())
		return SCAN_BUSY;
	if (!fForce && Record_IsActive())
		return SCAN_RECORDING;
	TuneItem(nItem);
	return SCAN_OK;
}

int BlindScan_CanTune(BOOL fForce)
{
	int nResult = BlindScan_IsSupported();

	if (nResult != SCAN_OK)
		return nResult;
	if (BlindScan_IsActive() || Source_IsOpening() || Source_IsBusy())
		return SCAN_BUSY;
	return !fForce && Record_IsActive() ? SCAN_RECORDING : SCAN_OK;
}

int BlindScan_TuneFound(const SCANITEM * pItem, BOOL fForce)
{
	int nResult = BlindScan_CanTune(fForce);

	if (nResult == SCAN_OK)
		TuneThis(*pItem);
	return nResult;
}

void BlindScan_TuneFirst(const SCANITEM * p)
{
	Signal_SetKnownType((p->nFrequency + 500) / 1000, p->nPolarity, (p->dwSymbolRate + 500) / 1000, p->nStandard, p->nModulation, p->nCodeRate);
	SetTuning((p->nFrequency + 500) / 1000, p->nPolarity, (p->dwSymbolRate + 500) / 1000, p->nSwitchInput, p->nLNBFrequency, p->n22KHz, p->nVoltage, p->nStandard);
	v->nDiSEqCPosition = -1;			// the dish stays where it is
	v->fSkipTuneDialog = TRUE;
}

// ---- The window ----

static HWND hDlgScan;
static int nShownVersion, nShownItem, nSortColumn, nShownDetails;	// nShownDetails: state of the item in the details
static BOOL fSortDown;

enum { COLUMN_FREQUENCY, COLUMN_POLARITY, COLUMN_SYMBOL_RATE, COLUMN_TYPE, COLUMN_SNR, COLUMN_MARGIN, COLUMN_LEVEL, COLUMN_BITRATE, COLUMN_SERVICES, COLUMN_NETWORK, COLUMNS };
static struct { char * szTitle; int nWidth, nFormat; } column[COLUMNS] = {{"Frequency", 74, LVCFMT_LEFT}, {"Pol", 32, LVCFMT_LEFT}, {"Symbol Rate", 76, LVCFMT_RIGHT},
	{"Type", 122, LVCFMT_LEFT}, {"SNR", 58, LVCFMT_RIGHT}, {"Margin", 58, LVCFMT_RIGHT}, {"Level", 62, LVCFMT_RIGHT}, {"Bit Rate", 78, LVCFMT_RIGHT},
	{"Services", 230, LVCFMT_LEFT}, {"Network", 110, LVCFMT_LEFT}};

void BlindScan_ServiceName(PSISERVICE * p, char * szOutput, int nOutputSize)
{
	if (p->szName[0] != '\0')
		Text_Copy(szOutput, nOutputSize, p->szName);
	else
		_snprintf(szOutput, nOutputSize, "Program %d", p->nProgram);
}

static BOOL GetMargin(SCANITEM * p, double * pdMargin)
{
	double dMinimum;

	if (!p->fSNR || !Tuner_GetMinimum(p->nStandard, p->nModulation, p->nCodeRate, &dMinimum))
		return FALSE;
	*pdMargin = Tuner_GetMargin(p->dSNR, dMinimum, p->fRough);
	return TRUE;
}

static void FormatColumn(SCANITEM * p, int nColumn, char * szText, int nTextSize)
{
	double dMargin;
	int i;

	szText[0] = '\0';
	switch (nColumn)
	{
	case COLUMN_FREQUENCY:
		sprintf(szText, "%.1f", p->nFrequency / 1000.0);
		break;
	case COLUMN_POLARITY:
		sprintf(szText, "%c", BlindScan_PolarityLetter(p->nPolarity));
		break;
	case COLUMN_SYMBOL_RATE:
		sprintf(szText, "%u", (p->dwSymbolRate + 500) / 1000);
		break;
	case COLUMN_TYPE:
		Tuner_FormatType(p->nStandard, p->nModulation, p->nCodeRate, szText);
		break;
	case COLUMN_SNR:
		if (p->fSNR)
			strcat(Tuner_FormatNumber(p->dSNR, p->fRough, szText), " dB");
		else if (p->nState == SCAN_ITEM_DONE && !p->fLocked)
			strcpy(szText, "no lock");
		break;
	case COLUMN_MARGIN:
		if (GetMargin(p, &dMargin))
			strcat(Tuner_FormatNumber(dMargin, p->fRough, szText), " dB");
		break;
	case COLUMN_LEVEL:
		if (p->fLevel)
			sprintf(szText, "%s%d dBm", p->fRough ? "~" : "", p->nRF);
		break;
	case COLUMN_BITRATE:
		if (p->dwBitrate > 0)
			sprintf(szText, "%.2f Mbps", p->dwBitrate / 1e6);
		break;
	case COLUMN_SERVICES:
		if (p->fIgnored)
		{
			strcpy(szText, "ignored in the belt scan");
			break;
		}
		if (p->nState == SCAN_ITEM_CHECKING)
			strcpy(szText, "checking...");
		else if (p->nState == SCAN_ITEM_DONE && !p->fLocked && p->fSNR)
			strcpy(szText, GetMargin(p, &dMargin) && dMargin > 0.5 ? "no lock, it can't be decoded" : "no lock, the signal is too weak");
		else if (p->nState == SCAN_ITEM_DONE && p->fLocked && p->psi.nServices == 0)
			strcpy(szText, p->dwBitrate > 0 ? "none" : "no transport stream");
		for (i = 0; i < p->psi.nServices; i++)
		{
			char szName[128];

			BlindScan_ServiceName(&p->psi.pServices[i], szName, sizeof(szName));
			if (strlen(szText) + strlen(szName) + 16 > (size_t)nTextSize)
			{
				strcat(szText, " ...");
				break;
			}
			if (i == 0)
				sprintf(szText, "%d: ", p->psi.nServices);
			else
				strcat(szText, ", ");
			strcat(szText, szName);
		}
		break;
	case COLUMN_NETWORK:
		Text_Copy(szText, nTextSize, p->psi.szNetwork);
		break;
	}
}

static int CALLBACK CompareItems(LPARAM lParam1, LPARAM lParam2, LPARAM lParamSort)
{
	SCANITEM * p1 = &state.pItems[lParam1], * p2 = &state.pItems[lParam2];
	double d = 0, d1 = -1000, d2 = -1000;
	int nResult;

	switch (nSortColumn)
	{
	case COLUMN_POLARITY:
		d = p2->nPolarity - p1->nPolarity;
		break;
	case COLUMN_SYMBOL_RATE:
		d = (double)p1->dwSymbolRate - p2->dwSymbolRate;
		break;
	case COLUMN_TYPE:
		d = (p1->nStandard * 10000 + p1->nModulation * 100 + p1->nCodeRate) - (p2->nStandard * 10000 + p2->nModulation * 100 + p2->nCodeRate);
		break;
	case COLUMN_SNR:
		d = (p1->fSNR ? p1->dSNR : -100.0) - (p2->fSNR ? p2->dSNR : -100.0);
		break;
	case COLUMN_MARGIN:
		GetMargin(p1, &d1);
		GetMargin(p2, &d2);
		d = d1 - d2;
		break;
	case COLUMN_LEVEL:
		d = (p1->fLevel ? p1->nRF : -1000) - (p2->fLevel ? p2->nRF : -1000);
		break;
	case COLUMN_BITRATE:
		d = (double)p1->dwBitrate - p2->dwBitrate;
		break;
	case COLUMN_SERVICES:
		d = p1->psi.nServices - p2->psi.nServices;
		break;
	case COLUMN_NETWORK:
		d = strcmp(p1->psi.szNetwork, p2->psi.szNetwork);
		break;
	}
	nResult = d > 0 ? 1 : d < 0 ? -1 : 0;
	if (fSortDown)
		nResult = -nResult;
	return nResult != 0 ? nResult : p1->nFrequency != p2->nFrequency ? (p1->nFrequency > p2->nFrequency) != (fSortDown && nSortColumn == COLUMN_FREQUENCY) ? 1 : -1 : p2->nPolarity - p1->nPolarity;
}

static void SetListText(HWND hWndList, int nRow, int nColumn, char * szText)
{
	WCHAR szOld[512] = {0}, * szNew = Mixed_ToWide(szText, -1);
	LVITEMW lvi = {0};

	if (szNew == NULL)
		return;
	lvi.iSubItem = nColumn;
	lvi.pszText = szOld;
	lvi.cchTextMax = 512;
	SendMessage(hWndList, LVM_GETITEMTEXTW, nRow, (LPARAM)&lvi);
	if (wcscmp(szOld, szNew) != 0)		// without this it flickers
	{
		lvi.pszText = szNew;
		SendMessage(hWndList, LVM_SETITEMTEXTW, nRow, (LPARAM)&lvi);
	}
	LocalFree(szNew);
}

static int GetSelectedItem()
{
	HWND hWndList = GetDlgItem(hDlgScan, IDC_SCAN_LIST);
	LVITEM lvi = {0};

	lvi.iItem = ListView_GetNextItem(hWndList, -1, LVNI_SELECTED);
	lvi.mask = LVIF_PARAM;
	return lvi.iItem != -1 && ListView_GetItem(hWndList, &lvi) ? (int)lvi.lParam : -1;
}

static HTREEITEM AddLine(HWND hWndTree, HTREEITEM hParent, char * szText, BOOL fBold)
{
	TV_INSERTSTRUCT tvins = {0};

	tvins.hParent = hParent;
	tvins.hInsertAfter = TVI_LAST;
	tvins.item.mask = TVIF_TEXT | TVIF_STATE;
	tvins.item.stateMask = TVIS_BOLD;
	tvins.item.state = fBold ? TVIS_BOLD : 0;
	tvins.item.pszText = szText;
	return Mixed_InsertTreeItem(hWndTree, &tvins);
}

void BlindScan_FormatItem(SCANITEM * p, const char * szServices, char * szOutput, int nOutputSize)
{
	static int nColumns[] = {COLUMN_TYPE, COLUMN_SNR, COLUMN_MARGIN, COLUMN_LEVEL, COLUMN_BITRATE};
	char szText[256], szAll[1024];
	int i;

	sprintf(szAll, "%.1f MHz %c  %u", p->nFrequency / 1000.0, BlindScan_PolarityLetter(p->nPolarity), (p->dwSymbolRate + 500) / 1000);
	if (p->nState == SCAN_ITEM_DONE && !p->fLocked)
		strcat(szAll, "  no lock");
	if (szServices[0] != '\0')
		_snprintf(szAll + strlen(szAll), 512, "  -  %s  -", szServices);
	szAll[511] = '\0';
	for (i = 0; i < sizeof(nColumns) / sizeof(nColumns[0]); i++)
	{
		if (nColumns[i] == COLUMN_SNR && !p->fSNR)
			continue;
		FormatColumn(p, nColumns[i], szText, sizeof(szText));
		if (szText[0] != '\0')
			sprintf(szAll + strlen(szAll), "  %s%s", nColumns[i] == COLUMN_SNR ? "SNR " : nColumns[i] == COLUMN_MARGIN ? "margin " : "", szText);
	}
	lstrcpyn(szOutput, szAll, nOutputSize);
}

void BlindScan_AddServices(HWND hWndTree, HTREEITEM hParent, SCANITEM * p)
{
	HTREEITEM hService;
	char szText[512], szMask[80];
	int i, j;

	sprintf(szMask, "PMT PID %s, PCR PID %s", v->szOutputPIDFlags, v->szOutputPIDFlags);	// decimal or hexadecimal
	for (i = 0; i < p->psi.nServices; i++)
	{
		PSISERVICE * pService = &p->psi.pServices[i];
		static char * szKind[] = {"data", "TV", "radio"};

		BlindScan_ServiceName(pService, szText, 128);
		sprintf(szText + strlen(szText), "  -  program %d, %s%s%s", pService->nProgram, szKind[pService->nKind], pService->fScrambled ? ", scrambled" : "", pService->szProvider[0] != '\0' ? ", " : "");
		strcat(szText, pService->szProvider);
		hService = AddLine(hWndTree, hParent, szText, TRUE);
		sprintf(szText, szMask, pService->nPMTPID, pService->nPCRPID);
		AddLine(hWndTree, hService, pService->fPMT ? szText : "The PIDs haven't been received", FALSE);
		for (j = 0; j < pService->nPIDs; j++)
		{
			strcpy(szText, "PID ");
			sprintf(szText + 4, v->szOutputPIDFlags, pService->pid[j].nPID);
			sprintf(szText + strlen(szText), "  %s", pService->pid[j].szName);
			if (pService->pid[j].szLanguage[0] != '\0')
				sprintf(szText + strlen(szText), " (%s)", pService->pid[j].szLanguage);
			AddLine(hWndTree, hService, szText, FALSE);
		}
		if (hParent == TVI_ROOT && p->psi.nServices <= 40)
			TreeView_Expand(hWndTree, hService, TVE_EXPAND);
	}
}

static void ShowDetails(int nItem)
{
	HWND hWndTree = GetDlgItem(hDlgScan, IDC_SCAN_DETAILS);
	HTREEITEM hFirst;

	SendMessage(hWndTree, WM_SETREDRAW, FALSE, 0);
	TreeView_DeleteAllItems(hWndTree);
	if (nItem >= 0)
		BlindScan_AddServices(hWndTree, TVI_ROOT, &state.pItems[nItem]);
	hFirst = TreeView_GetRoot(hWndTree);
	if (hFirst != NULL)
		TreeView_EnsureVisible(hWndTree, hFirst);
	SendMessage(hWndTree, WM_SETREDRAW, TRUE, 0);
	InvalidateRect(hWndTree, NULL, TRUE);
}

static void UpdateWindow_Scan(HWND hDlg)
{
	HWND hWndList = GetDlgItem(hDlg, IDC_SCAN_LIST);
	char szText[1024], szOld[256];
	int i, nColumn, nSelected;

	BlindScan_Lock();
	if (state.nVersion != nShownVersion)
	{
		nShownVersion = state.nVersion;
		if (ListView_GetItemCount(hWndList) > state.nItems)
			ListView_DeleteAllItems(hWndList);
		while (ListView_GetItemCount(hWndList) < state.nItems)
		{
			LVITEM lvi = {0};

			lvi.mask = LVIF_PARAM;
			lvi.iItem = lvi.lParam = ListView_GetItemCount(hWndList);
			if (ListView_InsertItem(hWndList, &lvi) == -1)
				break;
		}
		for (i = 0; i < ListView_GetItemCount(hWndList); i++)
		{
			LVITEM lvi = {0};

			lvi.mask = LVIF_PARAM;
			lvi.iItem = i;
			if (!ListView_GetItem(hWndList, &lvi) || lvi.lParam >= state.nItems)
				continue;
			for (nColumn = 0; nColumn < COLUMNS; nColumn++)
			{
				FormatColumn(&state.pItems[lvi.lParam], nColumn, szText, 500);
				SetListText(hWndList, i, nColumn, szText);
			}
		}
		ListView_SortItems(hWndList, CompareItems, 0);
		nShownDetails = -1;
	}
	nSelected = GetSelectedItem();
	if (nSelected >= state.nItems)
		nSelected = -1;
	i = nSelected >= 0 ? state.pItems[nSelected].nState : -1;
	if (nSelected != nShownItem || i != nShownDetails)
	{
		if (nSelected != nShownItem || nShownDetails != -1 || i == SCAN_ITEM_DONE || i == -1)
			ShowDetails(nSelected);
		nShownItem = nSelected;
		nShownDetails = i;
	}
	sprintf(szText, "%s%s", state.szMessage, state.fActive && state.nPhase == SCAN_CHECK ? " - double click tunes at once" : "");
	SendDlgItemMessage(hDlg, IDC_SCAN_PROGRESS, PBM_SETPOS, state.nPhase == SCAN_IDLE ? 0 : state.nPercent, 0);
	BlindScan_Unlock();

	GetDlgItemText(hDlg, IDC_SCAN_STATUS, szOld, sizeof(szOld));
	if (strcmp(szOld, szText) != 0)
		SetDlgItemText(hDlg, IDC_SCAN_STATUS, szText);
	i = BlindScan_IsActive();
	if (i != (IsWindowEnabled(GetDlgItem(hDlg, IDC_SCAN_START)) == 0))
	{
		EnableWindow(GetDlgItem(hDlg, IDC_SCAN_START), !i);
		EnableWindow(GetDlgItem(hDlg, IDC_SCAN_FROM), !i);
		EnableWindow(GetDlgItem(hDlg, IDC_SCAN_TO), !i);
		EnableWindow(GetDlgItem(hDlg, IDC_SCAN_POLARITY), !i);
	}
	EnableWindow(GetDlgItem(hDlg, IDC_SCAN_STOP), i && !fAbort);
	EnableWindow(GetDlgItem(hDlg, IDC_SCAN_TUNE), nSelected != -1);
	EnableWindow(GetDlgItem(hDlg, IDC_SCAN_EXPORT), state.nItems > 0);
}

// ---- Export ----

static void WriteCSVText(FILE * pFile, char * szText)
{
	fputc('"', pFile);
	for (; *szText != '\0'; szText++)
	{
		if (*szText == '"')
			fputc('"', pFile);
		if ((BYTE)*szText >= ' ')
			fputc(*szText, pFile);
	}
	fputc('"', pFile);
}

static void WriteCSV(FILE * pFile)
{
	static char * szKind[] = {"data", "TV", "radio"};
	int i, j, n;

	fputs("\xef\xbb\xbf" "Frequency MHz,Polarity,Symbol rate kS/s,Type,Locked,SNR dB,Margin dB,Level dBm,Bit rate bps,TSID,ONID,Network,Program,Service,Provider,Kind,Scrambled,PMT PID,PCR PID,PIDs\n", pFile);
	for (i = 0; i < state.nItems; i++)
	{
		SCANITEM * p = &state.pItems[i];

		for (j = 0; j < max(1, p->psi.nServices); j++)
		{
			char szType[64] = {0};
			double dMargin;

			Tuner_FormatType(p->nStandard, p->nModulation, p->nCodeRate, szType);
			fprintf(pFile, "%.3f,%c,%u,%s,%s,", p->nFrequency / 1000.0, BlindScan_PolarityLetter(p->nPolarity), (p->dwSymbolRate + 500) / 1000, szType, p->nState != SCAN_ITEM_DONE ? "" : p->fLocked ? "yes" : "no");
			if (p->fSNR)
				fprintf(pFile, p->fRough ? "%.0f" : "%.1f", p->dSNR);
			fputc(',', pFile);
			if (GetMargin(p, &dMargin))
				fprintf(pFile, p->fRough ? "%.0f" : "%.1f", dMargin);
			fputc(',', pFile);
			if (p->fLevel)
				fprintf(pFile, "%d", p->nRF);
			fprintf(pFile, ",%u,", p->dwBitrate);
			if (p->psi.nTransportStreamID != -1)
				fprintf(pFile, "%d", p->psi.nTransportStreamID);
			fputc(',', pFile);
			if (p->psi.nOriginalNetworkID != -1)
				fprintf(pFile, "%d", p->psi.nOriginalNetworkID);
			fputc(',', pFile);
			WriteCSVText(pFile, p->psi.szNetwork);
			if (j < p->psi.nServices)
			{
				PSISERVICE * pService = &p->psi.pServices[j];

				fprintf(pFile, ",%d,", pService->nProgram);
				WriteCSVText(pFile, pService->szName);
				fputc(',', pFile);
				WriteCSVText(pFile, pService->szProvider);
				fprintf(pFile, ",%s,%s,%d,%d,\"", szKind[pService->nKind], pService->fScrambled ? "yes" : "no", pService->nPMTPID, pService->nPCRPID);
				for (n = 0; n < pService->nPIDs; n++)
					fprintf(pFile, "%s%d %s%s%s", n > 0 ? "; " : "", pService->pid[n].nPID, pService->pid[n].szName, pService->pid[n].szLanguage[0] != '\0' ? " " : "", pService->pid[n].szLanguage);
				fputs("\"\n", pFile);
			}
			else
				fputs(",,,,,,,,\n", pFile);
		}
	}
}

// A list for the folder Satellites, for the tuning dialog: DVB-S and DVB-S2 have sections of their own there
static void WriteSatelliteList(FILE * pFile, char * szFileName)
{
	SYSTEMTIME st;
	int i, nPosition = atoi(szFileName), nCount, nSection;

	GetLocalTime(&st);
	fprintf(pFile, "[SATTYPE]\n1=%04d\n2=Blindscan %04d-%02d-%02d\n", nPosition > 0 && nPosition < 3600 ? nPosition : 0, st.wYear, st.wMonth, st.wDay);
	for (nSection = 0; nSection < 2; nSection++)
	{
		fputs(nSection == 0 ? "[DVB]\n" : "[ADV]\n", pFile);
		for (i = nCount = 0; i < state.nItems; i++)
		{
			SCANITEM * p = &state.pItems[i];
			char szName[128] = {0}, * szComma;

			if ((p->nState == SCAN_ITEM_DONE && !p->fLocked) || (p->nStandard == SOURCE_STANDARD_DVBS) != (nSection == 0))
				continue;
			if (p->psi.nServices > 0)
				BlindScan_ServiceName(&p->psi.pServices[0], szName, 60);
			while ((szComma = strchr(szName, ',')) != NULL)
				*szComma = ' ';			// ends the name there
			fprintf(pFile, "%d=%d,%c,%u,%s,%s\n", ++nCount, (p->nFrequency + 500) / 1000, BlindScan_PolarityLetter(p->nPolarity), (p->dwSymbolRate + 500) / 1000,
					nSection == 0 ? "00" : "11,8", szName);	// the last field is the name, also when it's empty
		}
		fprintf(pFile, "0=%d\n", nCount);
	}
}

static void Export(HWND hDlg)
{
	OPENFILENAME ofn = {0};
	char szFile[MAX_PATH] = {0}, * szName;
	FILE * pFile;

	ofn.lStructSize = sizeof(ofn);
	ofn.hwndOwner = hDlg;
	ofn.lpstrFile = szFile;
	ofn.nMaxFile = MAX_PATH;
	ofn.lpstrFilter = "Table with services and PIDs (*.csv)\0*.csv\0Satellite list for the tuning dialog (*.ini)\0*.ini\0\0";
	ofn.lpstrTitle = "Export Blindscan";
	ofn.lpstrDefExt = "csv";
	ofn.Flags = OFN_HIDEREADONLY | OFN_OVERWRITEPROMPT | OFN_EXPLORER | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
	if (!GetSaveFileName(&ofn))
		return;
	szName = strrchr(szFile, '\\');
	szName = szName != NULL ? szName + 1 : szFile;
	pFile = fopen(szFile, "w");
	if (pFile == NULL)
	{
		MessageBox(hDlg, "Unable to open output file", gszAppName, MB_ICONSTOP);
		return;
	}
	BlindScan_Lock();
	if (strlen(szName) > 4 && lstrcmpi(szName + strlen(szName) - 4, ".ini") == 0)
		WriteSatelliteList(pFile, szName);
	else
		WriteCSV(pFile);
	BlindScan_Unlock();
	if (ferror(pFile) | fclose(pFile))
		MessageBox(hDlg, "The file couldn't be written completely", gszAppName, MB_ICONSTOP);
}

// ---- Commands ----

static BOOL ConfirmRecording(HWND hDlg)
{
	return MessageBox(hDlg, "A recording is running and would be stopped. Do you want to go on?", gszAppName, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES;
}

static void StartButton(HWND hDlg)
{
	int nFrom = GetDlgItemInt(hDlg, IDC_SCAN_FROM, NULL, FALSE), nTo = GetDlgItemInt(hDlg, IDC_SCAN_TO, NULL, FALSE);
	int nPolarity = SendDlgItemMessage(hDlg, IDC_SCAN_POLARITY, CB_GETCURSEL, 0, 0), nResult;

	if (nFrom <= 0 || nTo <= 0)
		nResult = SCAN_BAD_RANGE;
	else
	{
		if (v->fDirtyManualChannels && BlindScan_IsSupported() == SCAN_OK &&
			MessageBox(hDlg, "Manual channels have not been saved. Would you like to save them now?", gszAppName, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON1) == IDYES)
			SaveManualChannels(hDlg);
		Retune_SetQuiet(FALSE);
		nResult = BlindScan_Start(nFrom, nTo, nPolarity, FALSE);
		if (nResult == SCAN_RECORDING)
		{
			if (!ConfirmRecording(hDlg))
				return;
			nResult = BlindScan_Start(nFrom, nTo, nPolarity, TRUE);
		}
	}
	if (nResult != SCAN_OK)
		MessageBox(hDlg, BlindScan_ErrorText(nResult), gszAppName, MB_ICONINFORMATION);
	UpdateWindow_Scan(hDlg);
}

static void TuneButton(HWND hDlg)
{
	int nItem = GetSelectedItem(), nResult;

	if (nItem == -1)
		return;
	Retune_SetQuiet(FALSE);
	nResult = BlindScan_Tune(nItem, FALSE);
	if (nResult == SCAN_RECORDING)
	{
		if (!ConfirmRecording(hDlg))
			return;
		nResult = BlindScan_Tune(nItem, TRUE);
	}
	if (nResult != SCAN_OK)
		MessageBox(hDlg, BlindScan_ErrorText(nResult), gszAppName, MB_ICONINFORMATION);
}

static void SetupText(HWND hDlg)
{
	char szText[128];

	if (v->ss.nDiSEqCInput >= 1 && v->ss.nDiSEqCInput <= 4)
		sprintf(szText, "MHz     Input %d, LNB %d MHz", v->ss.nDiSEqCInput, v->ss.nLNBFrequency);
	else
		sprintf(szText, "MHz     LNB %d MHz", v->ss.nLNBFrequency);
	SetDlgItemText(hDlg, IDC_SCAN_SETUP, szText);
}

static void LayOut(HWND hDlg)
{
	RECT rc, rcTop, rcButton;
	int nW, nH, nTop, nSplit, nButtons, nMargin;

	GetClientRect(hDlg, &rc);
	GetWindowRect(GetDlgItem(hDlg, IDC_SCAN_STATUS), &rcTop);
	MapWindowPoints(NULL, hDlg, (POINT *)&rcTop, 2);
	GetWindowRect(GetDlgItem(hDlg, IDC_SCAN_TUNE), &rcButton);
	MapWindowPoints(NULL, hDlg, (POINT *)&rcButton, 2);
	nMargin = rcButton.left;
	nW = rc.right - 2 * nMargin;
	nTop = rcTop.bottom + nMargin;
	nButtons = rc.bottom - nMargin - (rcButton.bottom - rcButton.top);
	nH = nButtons - nMargin - nTop;
	if (nW < 50 || nH < 50)
		return;
	nSplit = nH * 58 / 100;
	MoveWindow(GetDlgItem(hDlg, IDC_SCAN_LIST), nMargin, nTop, nW, nSplit - nMargin, TRUE);
	MoveWindow(GetDlgItem(hDlg, IDC_SCAN_DETAILS), nMargin, nTop + nSplit, nW, nH - nSplit, TRUE);
	SetWindowPos(GetDlgItem(hDlg, IDC_SCAN_STATUS), NULL, 0, 0, max(50, rc.right - nMargin - rcTop.left), rcTop.bottom - rcTop.top, SWP_NOMOVE | SWP_NOZORDER);
	SetWindowPos(GetDlgItem(hDlg, IDC_SCAN_TUNE), NULL, nMargin, nButtons, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
	SetWindowPos(GetDlgItem(hDlg, IDC_SCAN_EXPORT), NULL, nMargin * 2 + rcButton.right - rcButton.left, nButtons, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
	SetWindowPos(GetDlgItem(hDlg, IDCANCEL), NULL, rc.right - nMargin - (rcButton.right - rcButton.left), nButtons, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
}

static BOOL CALLBACK ScanDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	switch (uMsg)
	{
	case WM_INITDIALOG:
		{
			HWND hWndList = GetDlgItem(hDlg, IDC_SCAN_LIST);
			HDC hDC = GetDC(hDlg);
			int i, nDPI = GetDeviceCaps(hDC, LOGPIXELSX), nFrom, nTo;

			ReleaseDC(hDlg, hDC);
			hDlgScan = hDlg;
			SendMessage(hDlg, WM_SETICON, ICON_BIG, (LPARAM)v->hDialogIcon);
			ListView_SetExtendedListViewStyle(hWndList, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
			for (i = 0; i < COLUMNS; i++)
			{
				LV_COLUMN lvc = {0};

				lvc.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
				lvc.fmt = column[i].nFormat;
				lvc.cx = MulDiv(column[i].nWidth, nDPI, 96);
				lvc.pszText = column[i].szTitle;
				ListView_InsertColumn(hWndList, i, &lvc);
			}
			Text_SetTreeFont(GetDlgItem(hDlg, IDC_SCAN_DETAILS));	// also makes it narrow
			LayOut(hDlg);
			SendMessage(hWndList, WM_SETFONT, (WPARAM)v->hDetailsFont, TRUE);
			SendDlgItemMessage(hDlg, IDC_SCAN_POLARITY, CB_ADDSTRING, 0, (LPARAM)"V / R");
			SendDlgItemMessage(hDlg, IDC_SCAN_POLARITY, CB_ADDSTRING, 0, (LPARAM)"H / L");
			SendDlgItemMessage(hDlg, IDC_SCAN_POLARITY, CB_ADDSTRING, 0, (LPARAM)"Both");
			SendDlgItemMessage(hDlg, IDC_SCAN_POLARITY, CB_SETCURSEL, v->nBlindScanPolarity >= SCAN_VERTICAL && v->nBlindScanPolarity <= SCAN_BOTH ? v->nBlindScanPolarity : v->nPolarity == 1, 0);
			if (BlindScan_IsActive())
			{
				nFrom = state.nFrom;
				nTo = state.nTo;
			}
			else
				BlindScan_GetRange(&nFrom, &nTo);
			SetDlgItemInt(hDlg, IDC_SCAN_FROM, nFrom, FALSE);
			SetDlgItemInt(hDlg, IDC_SCAN_TO, nTo, FALSE);
			SetupText(hDlg);
			nShownVersion = nShownDetails = -1;
			nShownItem = -2;
			UpdateWindow_Scan(hDlg);
			SetTimer(hDlg, 1, 250, NULL);
		}
		return TRUE;
	case WM_TIMER:
		UpdateWindow_Scan(hDlg);
		return TRUE;
	case WM_SIZE:
		if (wParam != SIZE_MINIMIZED)
			LayOut(hDlg);
		return TRUE;
	case WM_GETMINMAXINFO:
		{
			RECT rc = {0, 0, 330, 160};

			MapDialogRect(hDlg, &rc);
			((MINMAXINFO *)lParam)->ptMinTrackSize.x = rc.right;
			((MINMAXINFO *)lParam)->ptMinTrackSize.y = rc.bottom;
		}
		return TRUE;
	case WM_NOTIFY:
		{
			NMHDR * pHeader = (NMHDR *)lParam;

			if (pHeader->idFrom != IDC_SCAN_LIST)
				break;
			if (pHeader->code == NM_DBLCLK && ((NMITEMACTIVATE *)lParam)->iItem != -1)
				TuneButton(hDlg);
			else if (pHeader->code == LVN_ITEMCHANGED)
				UpdateWindow_Scan(hDlg);
			else if (pHeader->code == LVN_COLUMNCLICK)
			{
				int nColumn = ((NMLISTVIEW *)lParam)->iSubItem;

				// The good ones first with these
				fSortDown = nColumn == nSortColumn ? !fSortDown : nColumn == COLUMN_SNR || nColumn == COLUMN_MARGIN || nColumn == COLUMN_LEVEL || nColumn == COLUMN_BITRATE || nColumn == COLUMN_SERVICES;
				nSortColumn = nColumn;
				BlindScan_Lock();
				ListView_SortItems(pHeader->hwndFrom, CompareItems, 0);
				BlindScan_Unlock();
			}
		}
		return TRUE;
	case WM_COMMAND:
		switch (LOWORD(wParam))
		{
		case IDC_SCAN_START:
			StartButton(hDlg);
			break;
		case IDC_SCAN_STOP:
			BlindScan_Stop();
			UpdateWindow_Scan(hDlg);
			break;
		case IDOK:						// Enter
			if (GetFocus() == GetDlgItem(hDlg, IDC_SCAN_LIST))
				TuneButton(hDlg);
			else if (IsWindowEnabled(GetDlgItem(hDlg, IDC_SCAN_START)))
				StartButton(hDlg);
			break;
		case IDC_SCAN_TUNE:
			TuneButton(hDlg);
			break;
		case IDC_SCAN_EXPORT:
			Export(hDlg);
			break;
		case IDCANCEL:
			SendMessage(hDlg, WM_CLOSE, 0, 0);
			break;
		}
		return TRUE;
	case WM_CLOSE:
		if (!fArc)						// that one has a window of its own
			BlindScan_Stop();			// what has been found stays for the next time
		DestroyWindow(hDlg);
		return TRUE;
	case WM_DESTROY:
		KillTimer(hDlg, 1);
		if (!IsIconic(hDlg) && !IsZoomed(hDlg))
		{
			RECT rc;

			GetWindowRect(hDlg, &rc);
			v->nBlindScanWindowX = rc.left;
			v->nBlindScanWindowY = rc.top;
			v->nBlindScanWindowW = rc.right - rc.left;
			v->nBlindScanWindowH = rc.bottom - rc.top;
		}
		hDlgScan = NULL;
		return TRUE;
	}
	return FALSE;
}

void BlindScan_Show(HWND hWnd)
{
	int nResult = BlindScan_IsSupported();

	if (hDlgScan != NULL)
	{
		if (IsIconic(hDlgScan))
			ShowWindow(hDlgScan, SW_RESTORE);
		SetForegroundWindow(hDlgScan);
		return;
	}
	if (nResult == SCAN_NOT_SUPPORTED)
	{
		MessageBox(hWnd, BlindScan_ErrorText(nResult), gszAppName, MB_ICONINFORMATION);
		return;
	}
	InitState();
	if (CreateDialog(v->hInstance, MAKEINTRESOURCE(IDD_BLIND_SCAN), hWnd, ScanDlgProc) == NULL)
		return;
	if (v->nBlindScanWindowW > 0 && v->nBlindScanWindowH > 0)
	{
		int nX = v->nBlindScanWindowX, nY = v->nBlindScanWindowY;

		ValidateWindowXY(&nX, &nY);
		SetWindowPos(hDlgScan, NULL, nX, nY, v->nBlindScanWindowW, v->nBlindScanWindowH, SWP_NOZORDER);
	}
	ShowWindow(hDlgScan, SW_SHOW);
}

void BlindScan_Close()
{
	if (hDlgScan != NULL)
		DestroyWindow(hDlgScan);
	BlindScan_Release();
}

BOOL BlindScan_DialogMessage(MSG * pMsg)
{
	return hDlgScan != NULL && (pMsg->hwnd == hDlgScan || IsChild(hDlgScan, pMsg->hwnd)) && IsDialogMessage(hDlgScan, pMsg);
}
