// signal_ce.c - details of the satellite signal: SNR, modulation, minimum SNR, alarm when the lock is lost
//
// The BDA modules for TBS cards only know "quality" and "signal" in percent. The driver has two more properties with the
// SNR in dB and the modulation; the tuner filter with them is found in the filter graph of the module. The StreamReader
// modules get the same from SignalInfo() of StreamReader.dll. Both only read, nothing is sent to the dish
#define COBJMACROS
#include <windows.h>
#include <commctrl.h>
#include <mmsystem.h>
#include <strmif.h>
#include <stdio.h>
#include <math.h>
#include "TSReader.h"
#include "source_257.h"
#include "signal_ce.h"

extern PVARIABLES v;
void GetSourceInfoLine(int nLine, char * szOutput);

static const GUID guidFilterGraph = {0xe436ebb3, 0x524f, 0x11ce, {0x9f, 0x53, 0x00, 0x20, 0xaf, 0x0b, 0xa7, 0x70}};
static const GUID guidFilterGraphNoThread = {0xe436ebb8, 0x524f, 0x11ce, {0x9f, 0x53, 0x00, 0x20, 0xaf, 0x0b, 0xa7, 0x70}};
static const GUID guidIFilterGraph = {0x56a8689f, 0x0ad4, 0x11ce, {0xb0, 0x3a, 0x00, 0x20, 0xaf, 0x0b, 0xa7, 0x70}};
static const GUID guidIKsPropertySet = {0x31efac30, 0x515c, 0x11d0, {0xa9, 0xaa, 0x00, 0xaa, 0x00, 0x61, 0xbe, 0x93}};

// Property sets of the TBS drivers: PCI(e) cards and USB boxes
static const GUID guidTBS = {0xfaa8f3e5, 0x31d4, 0x4e41, {0x88, 0xef, 0xd9, 0xeb, 0x71, 0x6f, 0x6e, 0xc9}};
static const GUID guidTBSBox = {0xc6efe5eb, 0x855a, 0x4f1b, {0xb7, 0xaa, 0x87, 0xb5, 0xe1, 0xdc, 0x41, 0x13}};
static struct { const GUID * pSet; DWORD dwStatus, dwMediaInfo; } tbs[] = {{&guidTBS, 6, 12}, {&guidTBSBox, 11, 15}};
#define PROPERTY_DWORDS 18

// Standards
#define STANDARD_DVBS 1
#define STANDARD_DVBS2 2
#define STANDARD_DSS 3
#define STANDARD_TURBO 4
static char * szStandard[] = {"", "DVB-S", "DVB-S2", "DSS", "Turbo"};
// Modulations
#define MOD_QPSK 1
#define MOD_8PSK 2
#define MOD_16APSK 3
#define MOD_32APSK 4
static char * szModulation[] = {"", "QPSK", "8PSK", "16APSK", "32APSK"};
// Code rates, numbered as in Microsoft's BinaryConvolutionCodeRate
static char * szFEC[] = {"", "1/2", "2/3", "3/4", "3/5", "4/5", "5/6", "5/11", "7/8", "1/4", "1/3", "2/5", "6/7", "8/9", "9/10"};
#define FEC_COUNT (sizeof(szFEC) / sizeof(szFEC[0]))

// Es/N0 in dB that is needed at least. DVB-S2: table 13 of EN 302 307 (quasi error free, normal frames).
// DVB-S: table 3 of EN 300 421, converted from Eb/N0; these include 0.8 dB for the receiver
static struct { BYTE bStandard, bModulation, bFEC; float fSNR; } minimum[] = {
	{STANDARD_DVBS2, MOD_QPSK, 9, -2.35f}, {STANDARD_DVBS2, MOD_QPSK, 10, -1.24f}, {STANDARD_DVBS2, MOD_QPSK, 11, -0.30f},
	{STANDARD_DVBS2, MOD_QPSK, 1, 1.00f}, {STANDARD_DVBS2, MOD_QPSK, 4, 2.23f}, {STANDARD_DVBS2, MOD_QPSK, 2, 3.10f},
	{STANDARD_DVBS2, MOD_QPSK, 3, 4.03f}, {STANDARD_DVBS2, MOD_QPSK, 5, 4.68f}, {STANDARD_DVBS2, MOD_QPSK, 6, 5.18f},
	{STANDARD_DVBS2, MOD_QPSK, 13, 6.20f}, {STANDARD_DVBS2, MOD_QPSK, 14, 6.42f},
	{STANDARD_DVBS2, MOD_8PSK, 4, 5.50f}, {STANDARD_DVBS2, MOD_8PSK, 2, 6.62f}, {STANDARD_DVBS2, MOD_8PSK, 3, 7.91f},
	{STANDARD_DVBS2, MOD_8PSK, 6, 9.35f}, {STANDARD_DVBS2, MOD_8PSK, 13, 10.69f}, {STANDARD_DVBS2, MOD_8PSK, 14, 10.98f},
	{STANDARD_DVBS2, MOD_16APSK, 2, 8.97f}, {STANDARD_DVBS2, MOD_16APSK, 3, 10.21f}, {STANDARD_DVBS2, MOD_16APSK, 5, 11.03f},
	{STANDARD_DVBS2, MOD_16APSK, 6, 11.61f}, {STANDARD_DVBS2, MOD_16APSK, 13, 12.89f}, {STANDARD_DVBS2, MOD_16APSK, 14, 13.13f},
	{STANDARD_DVBS2, MOD_32APSK, 3, 12.73f}, {STANDARD_DVBS2, MOD_32APSK, 5, 13.64f}, {STANDARD_DVBS2, MOD_32APSK, 6, 14.28f},
	{STANDARD_DVBS2, MOD_32APSK, 13, 15.69f}, {STANDARD_DVBS2, MOD_32APSK, 14, 16.05f},
	{STANDARD_DVBS, MOD_QPSK, 1, 4.1f}, {STANDARD_DVBS, MOD_QPSK, 2, 5.9f}, {STANDARD_DVBS, MOD_QPSK, 3, 6.9f},
	{STANDARD_DVBS, MOD_QPSK, 6, 7.9f}, {STANDARD_DVBS, MOD_QPSK, 8, 8.5f}};

typedef struct tagSIGNALDETAILS
{
	BOOL fSNR;					// the next three are known
	int nRF;					// dBm
	double dSNR;				// dB
	double dBER;
	int nStandard, nModulation, nFEC;	// 0: unknown
} SIGNALDETAILS;

static SIGNALDETAILS details;	// read and written as a whole in csDetails
static SRWLOCK csDetails = SRWLOCK_INIT;

// Of the source module. Not our reference: the graph has to go away when the module closes it. So only the graph made while
// the source is being opened counts (its dialogs make others for a moment), and only until the tuner has been found
static IFilterGraph * pGraph;
static IKsPropertySet * pTuner;	// our reference, only while the source is running
static int nTunerSet;			// index into tbs[]

// The drivers of the TBS cards need about a second for an answer, so a thread asks them.
// In the thread of the window it stopped the parser too: the input buffer filled up and packets were lost. It runs between Signal_Start()
// and Signal_Detach(), which waits for it: the module isn't closed while a question is being answered
#define READ_INTERVAL 2000			// ms between two questions
#define TYPE_INTERVAL 10			// the modulation is asked every tenth time, it hardly ever changes
static HANDLE hThread, hStop;
static volatile BOOL fLocked;		// as the module says. Without a lock the driver takes 5 s for an answer and the module has to wait for it too
static BOOL fNothingToRead;			// the thread has ended because the tuner doesn't tell

// Called instead of CoCreateInstance() by the source module
HRESULT WINAPI Signal_CoCreateInstance(REFCLSID rclsid, LPUNKNOWN pUnkOuter, DWORD dwClsContext, REFIID riid, LPVOID * ppv)
{
	HRESULT hr = CoCreateInstance(rclsid, pUnkOuter, dwClsContext, riid, ppv);

	if (SUCCEEDED(hr) && ppv != NULL && *ppv != NULL && Source_IsOpening() && (IsEqualGUID(rclsid, &guidFilterGraph) || IsEqualGUID(rclsid, &guidFilterGraphNoThread)))
	{
		pGraph = NULL;
		if (SUCCEEDED(IUnknown_QueryInterface((IUnknown *)*ppv, &guidIFilterGraph, (void **)&pGraph)))
			IFilterGraph_Release(pGraph);
	}
	return hr;
}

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
			pTuner = NULL;
		}
	}
	if (pTuner != NULL)
	{
		IKsPropertySet_Release(pTuner);
		pTuner = NULL;
	}
	fNothingToRead = FALSE;
	fLocked = FALSE;
	pGraph = NULL;
	AcquireSRWLockExclusive(&csDetails);
	memset(&details, 0, sizeof(details));
	ReleaseSRWLockExclusive(&csDetails);
}

static BOOL TryObject(IUnknown * pObject)
{
	IKsPropertySet * p;
	int i;

	if (FAILED(IUnknown_QueryInterface(pObject, &guidIKsPropertySet, (void **)&p)))
		return FALSE;
	for (i = 0; i < sizeof(tbs) / sizeof(tbs[0]); i++)
	{
		DWORD dwSupport = 0;

		if (SUCCEEDED(IKsPropertySet_QuerySupported(p, tbs[i].pSet, tbs[i].dwStatus, &dwSupport)) && (dwSupport & KSPROPERTY_SUPPORT_GET))
		{
			pTuner = p;
			nTunerSet = i;
			return TRUE;
		}
	}
	IKsPropertySet_Release(p);
	return FALSE;
}

// The property is at a filter or at one of its pins, depending on the card
static BOOL FindTuner()
{
	IEnumFilters * pFilters;
	IBaseFilter * pFilter;

	if (FAILED(IFilterGraph_EnumFilters(pGraph, &pFilters)))
		return FALSE;
	while (pTuner == NULL && IEnumFilters_Next(pFilters, 1, &pFilter, NULL) == S_OK)
	{
		IEnumPins * pPins;
		IPin * pPin;

		if (!TryObject((IUnknown *)pFilter) && SUCCEEDED(IBaseFilter_EnumPins(pFilter, &pPins)))
		{
			while (pTuner == NULL && IEnumPins_Next(pPins, 1, &pPin, NULL) == S_OK)
			{
				TryObject((IUnknown *)pPin);
				IPin_Release(pPin);
			}
			IEnumPins_Release(pPins);
		}
		IBaseFilter_Release(pFilter);
	}
	IEnumFilters_Release(pFilters);
	return pTuner != NULL;
}

static BOOL GetProperty(DWORD dwProperty, DWORD * pdw)
{
	DWORD dwReturned = 0;


	memset(pdw, 0, PROPERTY_DWORDS * sizeof(DWORD));
	return SUCCEEDED(IKsPropertySet_Get(pTuner, tbs[nTunerSet].pSet, dwProperty, pdw, PROPERTY_DWORDS * sizeof(DWORD), pdw, PROPERTY_DWORDS * sizeof(DWORD), &dwReturned));
}

static BOOL IsSatelliteModule()
{
	static char * szOther[] = {"DVBT", "DVBC", "ISDBT", "QAM", "ASI", "ATSC"};
	int i;

	for (i = 0; i < sizeof(szOther) / sizeof(szOther[0]); i++)
		if (strstr(v->szSourceName, szOther[i]) != NULL)
			return FALSE;
	return TRUE;
}

// p: what is known from the last time
static void ReadTBS(SIGNALDETAILS * p, BOOL fType)
{
	SIGNALDETAILS last = *p;
	// Code rates of DVB-S and of the 28 MODCODs of DVB-S2
	static BYTE bRate[] = {1, 2, 3, 5, 6, 12, 8, 13};
	static BYTE bMODCOD[29] = {0, 9, 10, 11, 1, 4, 2, 3, 5, 6, 13, 14, 4, 2, 3, 6, 13, 14, 2, 3, 5, 6, 13, 14, 3, 5, 6, 13, 14};
	DWORD dw[PROPERTY_DWORDS];

	memset(p, 0, sizeof(*p));
	if (!GetProperty(tbs[nTunerSet].dwStatus, dw))
		return;
	if ((int)dw[0] < -150 || (int)dw[0] > 50 || dw[1] > 600)
		return;						// not what the drivers of the satellite cards mean by these numbers
	p->fSNR = TRUE;
	p->nRF = (int)dw[0];
	p->dSNR = dw[1] / 10.0;
	p->dBER = dw[2] / 1e18;
	if (dw[1] == 0 || !IsSatelliteModule())
		return;						// not locked
	if (!fType && last.nStandard != 0)
	{
		p->nStandard = last.nStandard;
		p->nModulation = last.nModulation;
		p->nFEC = last.nFEC;
		return;
	}
	if (WaitForSingleObject(hStop, 0) == WAIT_OBJECT_0 || !GetProperty(tbs[nTunerSet].dwMediaInfo, dw))
		return;
	switch (dw[2])
	{
	case 0:
		p->nStandard = STANDARD_DVBS;
		p->nModulation = dw[5] == 1 ? MOD_QPSK : dw[5] == 2 ? MOD_8PSK : 0;
		p->nFEC = dw[4] < sizeof(bRate) ? bRate[dw[4]] : 0;
		break;
	case 1:
		p->nStandard = STANDARD_DVBS2;
		if (dw[3] >= 1 && dw[3] <= 28)
		{
			p->nModulation = dw[3] <= 11 ? MOD_QPSK : dw[3] <= 17 ? MOD_8PSK : dw[3] <= 23 ? MOD_16APSK : MOD_32APSK;
			p->nFEC = bMODCOD[dw[3]];
		}
		break;
	case 2:
	case 3:
		p->nStandard = dw[2] == 2 ? STANDARD_DSS : STANDARD_TURBO;
		p->nModulation = dw[2] == 2 || dw[5] == 1 ? MOD_QPSK : dw[5] == 2 ? MOD_8PSK : 0;
		p->nFEC = dw[4] < sizeof(bRate) ? bRate[dw[4]] : 0;
		break;
	}
}

// The module shows the SNR by itself
static void ReadStreamReader(HMODULE hModule, SIGNALDETAILS * p)
{
	static BYTE bRate[] = {0, 1, 2, 3, 5, 6, 12, 8, 13, 14, 9, 10, 11, 4};
	static BYTE bModulation[] = {0, MOD_QPSK, MOD_8PSK, MOD_16APSK, MOD_32APSK, MOD_QPSK, 0, MOD_8PSK, 0, MOD_QPSK};
	BOOL (* SignalInfo)(void * pInfo) = (BOOL (*)(void *))GetProcAddress(hModule, "SignalInfo");
	union { DWORD dw[128]; double d[64]; } info;		// more than it needs

	memset(p, 0, sizeof(*p));
	if (SignalInfo == NULL)
		return;
	memset(&info, 0, sizeof(info));
	if (!SignalInfo(&info) || info.dw[0] == 0 || info.dw[4] < 1 || info.dw[4] > 4)
		return;						// not locked, or not a satellite
	p->fSNR = TRUE;
	p->nRF = (int)info.dw[21];
	p->dSNR = info.d[11];
	p->dBER = info.d[12];
	p->nStandard = info.dw[4];
	p->nModulation = info.dw[5] < sizeof(bModulation) ? bModulation[info.dw[5]] : 0;
	p->nFEC = info.dw[6] < sizeof(bRate) ? bRate[info.dw[6]] : 0;
}

static DWORD WINAPI ReadThread(LPVOID lpv)
{
	HANDLE hStopThis = (HANDLE)lpv;
	SIGNALDETAILS d = {0};
	BOOL fStreamReader = strstr(v->szSourceName, "StreamReader") != NULL;
	int i;

	CoInitializeEx(NULL, COINIT_MULTITHREADED);
	if (!fStreamReader)
	{
		while (!fLocked)
		{
			if (WaitForSingleObject(hStopThis, 200) == WAIT_OBJECT_0)
			{
				CoUninitialize();
				return 0;
			}
		}
		// It may take a moment until the graph is complete
		for (i = 0; i < 5 && pGraph != NULL && !FindTuner(); i++)
			if (WaitForSingleObject(hStopThis, 1000) == WAIT_OBJECT_0)
				break;
		OutputDebugString(pTuner != NULL ? "TSReader: Tuner reports its SNR\n" : "TSReader: Tuner doesn't report its SNR\n");
	}
	for (i = 0; (fStreamReader || pTuner != NULL) && WaitForSingleObject(hStopThis, 0) != WAIT_OBJECT_0; i++)
	{
		HMODULE hModule = fStreamReader ? GetModuleHandle("StreamReader.dll") : NULL;

		if (!fStreamReader && !fLocked)
		{
			memset(&d, 0, sizeof(d));
			i = -1;					// the modulation too after the next lock
		}
		else if (!fStreamReader)
			ReadTBS(&d, i % TYPE_INTERVAL == 0);
		else if (hModule != NULL)
			ReadStreamReader(hModule, &d);
		AcquireSRWLockExclusive(&csDetails);
		details = d;
		ReleaseSRWLockExclusive(&csDetails);
		if (WaitForSingleObject(hStopThis, fStreamReader ? 1000 : READ_INTERVAL) == WAIT_OBJECT_0)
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
	// Other drivers use the numbers of the properties for something else
	if (strstr(v->szSourceName, "StreamReader") == NULL && (pGraph == NULL || strstr(v->szSourceName, "BDASource_TBS") == NULL))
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

static SIGNALDETAILS GetDetails()
{
	SIGNALDETAILS d;

	AcquireSRWLockShared(&csDetails);
	d = details;
	ReleaseSRWLockShared(&csDetails);
	return d;
}

BOOL Signal_FormatSNR(char * szOutput)
{
	SIGNALDETAILS d = GetDetails();

	if (!d.fSNR)
		return FALSE;
	sprintf(szOutput, "RF:%ddBm SNR:%.1fdB BER:%.7f", d.nRF, d.dSNR, d.dBER);
	return TRUE;
}

BOOL Signal_FormatType(char * szOutput)
{
	SIGNALDETAILS d = GetDetails();

	if (d.nStandard == 0)
		return FALSE;
	strcpy(szOutput, szStandard[d.nStandard]);
	if (d.nModulation != 0)
		sprintf(szOutput + strlen(szOutput), " %s", szModulation[d.nModulation]);
	if (d.nFEC != 0)
		sprintf(szOutput + strlen(szOutput), " %s FEC", szFEC[d.nFEC]);
	return TRUE;
}

BOOL Signal_FormatMinimum(char * szOutput)
{
	SIGNALDETAILS d = GetDetails();
	int i;

	if (!d.fSNR)
		return FALSE;
	for (i = 0; i < sizeof(minimum) / sizeof(minimum[0]); i++)
	{
		if (minimum[i].bStandard == d.nStandard && minimum[i].bModulation == d.nModulation && minimum[i].bFEC == d.nFEC)
		{
			// Rounded first, so that the numbers on the screen add up
			double dMinimum = floor(minimum[i].fSNR * 10.0 + 0.5) / 10.0, dSNR = floor(d.dSNR * 10.0 + 0.5) / 10.0;

			sprintf(szOutput, "Min SNR: %.1fdB Margin: %.1fdB", dMinimum, dSNR - dMinimum);
			return TRUE;
		}
	}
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

// What the module says: 1 locked, 0 not locked, -1 nothing about it
static int GetLock()
{
	char szSignal[256] = {0};

	GetSourceInfoLine(2, szSignal);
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
	fLocked = nLock == 1;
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
