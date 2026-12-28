// signal_ce.c - details of the satellite signal: SNR, modulation, minimum SNR, alarm when the lock is lost
//
// What the tuner tells (tuner_ce.c) for the General Information. Also without a lock: that's when the level matters most
#include <windows.h>
#include <commctrl.h>
#include <mmsystem.h>
#include <stdio.h>
#include <math.h>
#include "TSReader.h"
#include "source_257.h"
#include "tuner_ce.h"
#include "signal_ce.h"

extern PVARIABLES v;
extern BOOL (* GetSignalString)(char * szString);

static TUNERSIGNAL details;		// read and written as a whole in csDetails
static SRWLOCK csDetails = SRWLOCK_INIT;

// The drivers of the TBS cards need up to a second for an answer, and seconds while they search for a lock, so a thread asks them.
// In the thread of the window it stopped the parser too: the input buffer filled up and packets were lost. It runs between Signal_Start()
// and Signal_Detach(), which waits for it: the module isn't closed while a question is being answered
#define READ_INTERVAL 2000			// ms between two questions
#define TYPE_INTERVAL 10			// the modulation is asked every tenth time, it hardly ever changes
static HANDLE hThread, hStop;
static BOOL fNothingToRead;			// this source doesn't tell anything
static volatile int nCanScan = -1;	// as Signal_CanScan() returns it

// The type of a transponder that the blind scan has found, for the tuners that don't tell it: the driver of the TBS 6904SE
// answers with zeros
static struct { int nFrequency, nPolarity, nSymbolRate, nStandard, nModulation, nCodeRate; } known;

void Signal_Detach()
{
	BOOL fEnded = TRUE;

	if (hThread != NULL)
	{
		SetEvent(hStop);
		fEnded = WaitForSingleObject(hThread, 10000) == WAIT_OBJECT_0;
		CloseHandle(hThread);
		hThread = NULL;
		if (!fEnded)
		{
			// The driver hangs. Better lose the event and the reference than take them away from the thread
			OutputDebugString("TSReader: The tuner doesn't answer\n");
			hStop = NULL;
			Tuner_Abandon();
		}
	}
	Tuner_Close();
	Tuner_ForgetGraph();
	fNothingToRead = FALSE;
	nCanScan = -1;
	AcquireSRWLockExclusive(&csDetails);
	memset(&details, 0, sizeof(details));
	ReleaseSRWLockExclusive(&csDetails);
}

void Signal_SetKnownType(int nFrequency, int nPolarity, int nSymbolRate, int nStandard, int nModulation, int nCodeRate)
{
	known.nFrequency = nFrequency;
	known.nPolarity = nPolarity;
	known.nSymbolRate = nSymbolRate;
	known.nStandard = nStandard;
	known.nModulation = nModulation;
	known.nCodeRate = nCodeRate;
}

// The type of a transponder by its bit rate. It counts when three measurements one after the other agree, so lost packets don't
// matter, and until the lock is lost
typedef struct tagTYPESEARCH
{
	double dSum;					// v->dDisplayMuxRate and v->nMuxRateCounter at the start of this measurement
	int nCount;
	double dBits;					// per symbol, of the last one
	int nAgree;						// how many before the last one had the same result
	struct { int nStandard, nModulation, nCodeRate; } last, found;
} TYPESEARCH;
#define RATE_READINGS 30			// one for each PCR

static void FindType(TUNERSIGNAL * p, TYPESEARCH * t)
{
	double dSum;
	int nCount;

	EnterCriticalSection(&v->ss.csPIDCounter);
	dSum = v->dDisplayMuxRate;
	nCount = v->nMuxRateCounter;
	LeaveCriticalSection(&v->ss.csPIDCounter);
	if (t->nCount == 0 || nCount < t->nCount)
	{
		t->dSum = dSum;
		t->nCount = nCount;
	}
	else if (nCount - t->nCount >= RATE_READINGS && v->ss.nSymbolRate > 0)
	{
		double dBits = (dSum - t->dSum) / (nCount - t->nCount) * 8.0 / (v->ss.nSymbolRate * 1000.0);
		TYPESEARCH next = {dSum, nCount, dBits};

		Tuner_FindType(dBits, &next.last.nStandard, &next.last.nModulation, &next.last.nCodeRate);
		if (fabs(dBits - t->dBits) < dBits * 0.0005 && memcmp(&next.last, &t->last, sizeof(next.last)) == 0)
			next.nAgree = t->nAgree + 1;
		next.found = next.nAgree >= 2 ? next.last : t->found;
		*t = next;
	}
	if (t->found.nStandard != 0)
		Tuner_SetType(p, t->found.nStandard, t->found.nModulation, t->found.nCodeRate);
}

static DWORD WINAPI ReadThread(LPVOID lpv)
{
	HANDLE hStopThis = (HANDLE)lpv;
	TUNERSIGNAL d = {0};
	TYPESEARCH search = {0};
	int i;

	CoInitializeEx(NULL, COINIT_MULTITHREADED);
	// It may take a moment until the graph is complete
	for (i = 0; !Tuner_Open(); i++)
	{
		if (i == 5 || WaitForSingleObject(hStopThis, 1000) == WAIT_OBJECT_0)
		{
			OutputDebugString("TSReader: Tuner doesn't report its SNR\n");
			if (i == 5)
				nCanScan = 0;
			CoUninitialize();
			return 0;
		}
	}
	nCanScan = Tuner_CanScan();
	for (i = 0; WaitForSingleObject(hStopThis, 0) != WAIT_OBJECT_0; i++)
	{
		if (Tuner_Read(&d, i % TYPE_INTERVAL == 0, hStopThis) && i == 0)
			OutputDebugString("TSReader: Tuner reports its SNR\n");
		if (WaitForSingleObject(hStopThis, 0) == WAIT_OBJECT_0)
			break;					// only a part of it, and maybe another source is open by now
		if (!d.fLock || !d.s.fLocked)
			memset(&search, 0, sizeof(search));
		else if (d.s.nStandard == 0 && (v->dwSourceCapabilities & CAPABILITIES_POWER) && !Tuner_IsStreamReader())
		{
			if (known.nStandard != 0 && known.nFrequency == v->ss.nFrequency && known.nPolarity == v->nPolarity && known.nSymbolRate == v->ss.nSymbolRate)
				Tuner_SetType(&d, known.nStandard, known.nModulation, known.nCodeRate);
			else
				FindType(&d, &search);
		}
		AcquireSRWLockExclusive(&csDetails);
		details = d;
		ReleaseSRWLockExclusive(&csDetails);
		if (WaitForSingleObject(hStopThis, Tuner_IsStreamReader() ? 1000 : READ_INTERVAL) == WAIT_OBJECT_0)
			break;
	}
	CoUninitialize();
	return 0;
}

void Signal_Start()
{
	DWORD dwID;

	if (hThread != NULL || fNothingToRead)
		return;
	if (!Tuner_MayTell())
	{
		fNothingToRead = TRUE;
		return;
	}
	if (hStop == NULL)
		hStop = CreateEvent(NULL, TRUE, FALSE, NULL);
	ResetEvent(hStop);
	hThread = CreateThread(NULL, 0, ReadThread, hStop, 0, &dwID);
	if (hThread == NULL)
		fNothingToRead = TRUE;
	else
		SetThreadPriority(hThread, THREAD_PRIORITY_BELOW_NORMAL);
}

int Signal_CanScan()
{
	return fNothingToRead ? 0 : nCanScan;
}

void Signal_GetDetails(TUNERSIGNAL * p)
{
	AcquireSRWLockShared(&csDetails);
	*p = details;
	ReleaseSRWLockShared(&csDetails);
}

BOOL Signal_FormatLock(char * szOutput)
{
	TUNERSIGNAL d;

	Signal_GetDetails(&d);
	if (!d.fLock || Tuner_IsStreamReader())
		return FALSE;
	sprintf(szOutput, "%s Quality %d%% Signal %d%%", d.s.fLocked ? "Locked" : "Unlocked", d.s.nQuality, d.s.nStrength);
	return TRUE;
}

BOOL Signal_FormatSNR(char * szOutput)
{
	TUNERSIGNAL d;
	char szSNR[32];

	Signal_GetDetails(&d);
	if (!d.fLevel)
		return FALSE;
	if (Tuner_KnowsSNR(&d))
		strcat(Tuner_FormatNumber(d.s.dSNR, d.fRough, szSNR), "dB");
	else
		strcpy(szSNR, "n/a");
	sprintf(szOutput, "RF:%s%ddBm SNR:%s", d.fRough ? "~" : "", d.s.nRF, szSNR);
	if (d.fLock && !d.s.fLocked)
		strcat(szOutput, " (no lock)");
	else if (!d.fRough)
		sprintf(szOutput + strlen(szOutput), " BER:%.7f", d.s.dBER);
	return TRUE;
}

BOOL Signal_FormatType(char * szOutput)
{
	TUNERSIGNAL d;

	Signal_GetDetails(&d);
	if (!Tuner_FormatType(d.s.nStandard, d.s.nModulation, d.s.nCodeRate, szOutput))
		return FALSE;
	if (d.s.nCodeRate != 0)
		strcat(szOutput, " FEC");
	return TRUE;
}

BOOL Signal_FormatMinimum(char * szOutput)
{
	TUNERSIGNAL d;
	double dMinimum;
	char szMargin[32];

	Signal_GetDetails(&d);
	if (!d.fLevel)
		return FALSE;
	if (Tuner_GetMinimum(d.s.nStandard, d.s.nModulation, d.s.nCodeRate, &dMinimum))
		sprintf(szOutput, "Min SNR: %.1fdB Margin: %sdB", dMinimum, Tuner_FormatNumber(Tuner_GetMargin(d.s.dSNR, dMinimum, d.fRough), d.fRough, szMargin));
	else
		strcpy(szOutput, "Min SNR: n/a");
	return TRUE;
}

// ---- Alarm ----
#define ALARM_SECONDS 2				// a shorter loss doesn't matter

static BOOL fWasLocked, fAlarm;
static int nLostSeconds;

void Signal_AlarmSeen()
{
	nLostSeconds = 0;
	if (fAlarm)
	{
		fAlarm = FALSE;
		PlaySound(NULL, NULL, 0);
		OutputDebugString("TSReader: Lock alarm off\n");
	}
}

void Signal_StopAlarm()
{
	fWasLocked = FALSE;
	Signal_AlarmSeen();
}

// What the module says, which has a second look before it gives up: 1 locked, 0 not locked, -1 nothing about it
static int GetLock()
{
	char szSignal[256] = {0};

	if (GetSignalString != NULL)
		GetSignalString(szSignal);
	strlwr(szSignal);
	if (strstr(szSignal, "unlocked") != NULL || strstr(szSignal, "no lock") != NULL || strstr(szSignal, "not locked") != NULL || strstr(szSignal, "no signal") != NULL)
		return 0;
	return strstr(szSignal, "locked") != NULL ? 1 : -1;
}

static BOOL IsLocked(int nLock)
{
	static DWORD64 lnLastPackets;
	BOOL fData = v->lnTotalTSPackets != lnLastPackets;

	lnLastPackets = v->lnTotalTSPackets;
	if (nLock == 0)
		return FALSE;
	if (nLock == 1)
	{
		fWasLocked = TRUE;			// only a source that has a lock can lose it: files and networks never get here
		return TRUE;
	}
	return fData;
}

void Signal_Tick()
{
	char szFile[MAX_PATH + 32];
	int nLock;

	if (!v->fRunning)
		return;
	Source_ReadSignal();
	nLock = GetLock();
	if (!v->fSignalLockAlarm)
	{
		Signal_StopAlarm();
		return;
	}
	if (IsLocked(nLock) || !fWasLocked)
	{
		Signal_AlarmSeen();
		return;
	}
	if (++nLostSeconds < ALARM_SECONDS)
		return;
	if (!fAlarm)
		OutputDebugString("TSReader: Signal lock lost - lock alarm on\n");
	fAlarm = TRUE;
	// Every second, in case the siren of the archiver has ended it; does nothing while it sounds. Without the file it's
	// the default sound of Windows
	SourceHelper_GetTSReaderEXEDirectory(v->hInstance, szFile, MAX_PATH);
	lstrcat(szFile, "\\archive-siren.wav");
	if (PlaySound(szFile, NULL, SND_FILENAME | SND_ASYNC | SND_LOOP | SND_NOSTOP))
		OutputDebugString("TSReader: Siren started\n");
}
