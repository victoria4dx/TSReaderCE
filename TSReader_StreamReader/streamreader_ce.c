// streamreader_ce.c - source modules for all tuners that StreamReader.dll knows (TSReader CE)
//
// StreamReader.dll (StreamReaderEx by CrazyCat) comes with CrazyScan, EBSpro and similar programs. It has to be the 32 bit version and
// belongs into the folder of TSReader. Nothing of it is needed to build these modules. The idea of a new module for it and how a
// receiver for DVB-T/T2/C/C2 is tuned are from the module by vempireblitz-dev, https://github.com/vempireblitz-dev/TSReader (GPL-3.0).
//
// CMakeLists.txt makes a DLL for each kind of signal, with one of these numbers in SR_KIND. The dialogs, the profiles, the command line
// and the Control Server work with them as with the modules for cards with BDA drivers:
//   1 DVB-S/S2   2 DVB-T/T2   3 DVB-C   4 DVB-C2
// The device number is the one that StreamReader.dll gives to a device, the list next to it in the source dialog shows them.
//
// All calls go to StreamReader.dll in one thread, as it holds COM objects. The packets come in a thread of the driver.
#include <windows.h>
#include <objbase.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sources.h"

#define KIND_DVBS 1
#define KIND_DVBT 2
#define KIND_DVBC 3
#define KIND_DVBC2 4

#if SR_KIND == KIND_DVBS
#define KIND_NAME "DVB-S/S2"
#define PARAMETERS "freq pol sr lnbf 22khz {input}"
#elif SR_KIND == KIND_DVBT
#define KIND_NAME "DVB-T/T2"
#define PARAMETERS "freq inversion bandwidth"
#elif SR_KIND == KIND_DVBC
#define KIND_NAME "DVB-C"
#define PARAMETERS "freq sr QAM inversion bandwidth"
#elif SR_KIND == KIND_DVBC2
#define KIND_NAME "DVB-C2"
#define PARAMETERS "freq bandwidth"
#else
#error SR_KIND is missing
#endif

#define DESCRIPTION "StreamReader " KIND_NAME
#define EXPORT __declspec(dllexport)
#define MAX_DEVICES 64

// ---- StreamReader.dll ----

#define SR_AUTO 0
#define SR_DVBS 1
#define SR_DVBS2 2
#define SR_DVBT 6
#define SR_DVBT2 7
#define SR_DVBC 8
#define SR_DVBC2 9
#define SR_WHOLE_STREAM 8192			// the PID
#define SR_STDCALL 2					// kind of the callback
#define SR_BLOCKS 1						// as the older modules
#define SR_DISEQC_COMMITTED 2

typedef void (CALLBACK * SR_DEVICE)(int nID, char * szName, int nStandard);

static struct
{
	HMODULE hModule;
	BOOL (__cdecl * CheckForDVBExEx)(SR_DEVICE Callback);
	BOOL (__cdecl * StartDVBEx)(int nID);
	BOOL (__cdecl * StopDVB)();
	BOOL (__cdecl * SetChannelExEx)(DWORD dwFrequency, DWORD dwSymbolRate, DWORD dwPolarity, DWORD dwFEC, DWORD dwLO1, DWORD dwLO2, DWORD dwSwitch, DWORD dwModulation, DWORD dwStandard, DWORD dwPilot, DWORD dwRollOff);
	BOOL (__cdecl * SetChannel2ExEx)(DWORD dwFrequency, DWORD dwBandwidth, DWORD dwSymbolRate, DWORD dwStandard, LONG lPLP);
	BOOL (__cdecl * SetFilter)(WORD wPID, void * Callback, DWORD dwCallbackType, DWORD dwSize, DWORD * pdwFilter);
	BOOL (__cdecl * DelFilter)(DWORD dwFilter);
	// Not in every version
	BOOL (__cdecl * SetPol)(DWORD dwPolarity);
	BOOL (__cdecl * SendDiSEqC)(DWORD dwType, BYTE bData);
	BOOL (__cdecl * SendDiseqCmd)(BYTE * pCommand, DWORD dwLength);
	BOOL (__cdecl * GetSignalExEx)(BOOL * pfPresent, BOOL * pfLocked, int * pnRF, float * pfSNR, float * pfBER);
	BOOL (__cdecl * SignalInfo)(void * pInfo);
} sr;

typedef struct tagDEVICE
{
	int nID, nStandard;
	char szName[128];
} DEVICE;

static DEVICE device[MAX_DEVICES];
static int nDevices;

// ---- State ----

static PSOURCESTRUCT ss;
static char szError[768];				// why the last command failed
static BOOL fReady;						// Init() was successful
static BOOL fOpen, fFilter;				// StartDVBEx(), SetFilter()
static DWORD dwFilter;
static BOOL fTuned;
static SRWLOCK lockData = SRWLOCK_INIT;
static BOOL fAccept;					// in lockData: the synchronization of SourceHelper runs, and somebody wants the packets

static BOOL fParameters;				// ParseCommandLine() has got something for the next TuneDialog()
static SOURCESTRUCT parameters;

static void Debug(char * szFormat, ...)
{
	char szText[512];
	va_list args;

	strcpy(szText, "StreamReader: ");
	va_start(args, szFormat);
	_vsnprintf(szText + 14, sizeof(szText) - 16, szFormat, args);
	szText[sizeof(szText) - 2] = '\0';
	va_end(args);
	strcat(szText, "\n");
	OutputDebugString(szText);
}

static BOOL Fail(char * szFormat, ...)
{
	va_list args;

	va_start(args, szFormat);
	_vsnprintf(szError, sizeof(szError) - 1, szFormat, args);
	va_end(args);
	Debug("%s", szError);
	return FALSE;
}

static void ShowError()
{
	if (ss != NULL && !ss->fQuietMode)
		MessageBox(ss->hWndTSReader, szError, DESCRIPTION, MB_ICONEXCLAMATION);
}

static BOOL IsSatellite(int nStandard)
{
	return nStandard == SR_DVBS || nStandard == SR_DVBS2;
}

// Receivers for more than one of T, T2, C and C2 are listed with one of them only
static BOOL IsSuitable(int nStandard)
{
#if SR_KIND == KIND_DVBS
	return IsSatellite(nStandard) || nStandard == SR_AUTO;
#else
	return !IsSatellite(nStandard);
#endif
}

static char * StandardName(int nStandard)
{
	switch (nStandard)
	{
	case SR_DVBS:	return "DVB-S";
	case SR_DVBS2:	return "DVB-S2";
	case SR_DVBT:	return "DVB-T";
	case SR_DVBT2:	return "DVB-T2";
	case SR_DVBC:	return "DVB-C";
	case SR_DVBC2:	return "DVB-C2";
	}
	return "other";
}

// ---- In the thread for StreamReader.dll ----

static BOOL Load()
{
	static char * szNeeded[] = {"CheckForDVBExEx", "StartDVBEx", "StopDVB", "SetChannelExEx", "SetChannel2ExEx", "SetFilter", "DelFilter"};
	char szFile[MAX_PATH + 32] = {0};
	char * sz;
	int i;

	if (sr.hModule != NULL)
		return TRUE;
	GetModuleFileName(NULL, szFile, MAX_PATH);
	if ((sz = strrchr(szFile, '\\')) == NULL)
		return Fail("The folder of TSReader is unknown.");
	strcpy(sz + 1, "StreamReader.dll");
	if (GetFileAttributes(szFile) == INVALID_FILE_ATTRIBUTES)
		return Fail("There's no StreamReader.dll in the folder of TSReader.\n\nIt comes with CrazyScan and similar programs. The 32 bit version is needed.");
	sr.hModule = LoadLibraryEx(szFile, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
	if (sr.hModule == NULL)
	{
		DWORD dwError = GetLastError();

		return Fail(dwError == ERROR_BAD_EXE_FORMAT ? "StreamReader.dll in the folder of TSReader isn't the 32 bit version." :
			"StreamReader.dll can't be loaded, error %u. Another file it needs may be missing.", dwError);
	}
	for (i = 0; i < sizeof(szNeeded) / sizeof(szNeeded[0]); i++)
	{
		if (GetProcAddress(sr.hModule, szNeeded[i]) == NULL)
		{
			FreeLibrary(sr.hModule);
			memset(&sr, 0, sizeof(sr));
			return Fail("StreamReader.dll in the folder of TSReader is too old: it has no function %s.", szNeeded[i]);
		}
	}
#define GET(name) *(FARPROC *)&sr.name = GetProcAddress(sr.hModule, #name)
	GET(CheckForDVBExEx);
	GET(StartDVBEx);
	GET(StopDVB);
	GET(SetChannelExEx);
	GET(SetChannel2ExEx);
	GET(SetFilter);
	GET(DelFilter);
	GET(SetPol);
	GET(SendDiSEqC);
	GET(SendDiseqCmd);
	GET(GetSignalExEx);
	GET(SignalInfo);
	return TRUE;
}

static void CALLBACK DeviceFound(int nID, char * szName, int nStandard)
{
	if (nDevices == MAX_DEVICES || nID < 0)
		return;
	device[nDevices].nID = nID;
	device[nDevices].nStandard = nStandard;
	lstrcpyn(device[nDevices].szName, szName != NULL ? szName : "", sizeof(device[0].szName));
	nDevices++;
}

static BOOL FindDevices()
{
	nDevices = 0;
	if (!Load())
		return FALSE;
	sr.CheckForDVBExEx(DeviceFound);	// FALSE also if there are none
	Debug("%d devices", nDevices);
	return TRUE;
}

// The driver of the TBS 6904SE divides by zero when it's asked for the signal, and that stops the whole PC (see tuner_ce.c).
// StreamReader.dll asks this question. With the option 4T2 its first satellite device always has the name of a TBS 5925
static BOOL Has6904SEDriver()
{
	static char * szFolder[] = {"Sysnative", "System32"};
	char szFile[MAX_PATH + 64];
	int i;

	for (i = 0; i < sizeof(szFolder) / sizeof(szFolder[0]); i++)
	{
		if (GetWindowsDirectory(szFile, MAX_PATH) == 0)
			return TRUE;
		sprintf(szFile + strlen(szFile), "\\%s\\drivers\\tbs6904se.sys", szFolder[i]);
		if (GetFileAttributes(szFile) != INVALID_FILE_ATTRIBUTES)
			return TRUE;
	}
	return FALSE;
}

static BOOL NameIsReplaced()
{
	char szFile[MAX_PATH + 32] = {0}, szValue[32];
	char * sz;

	GetModuleFileName(sr.hModule, szFile, MAX_PATH);
	if ((sz = strrchr(szFile, '\\')) == NULL)
		return FALSE;
	strcpy(sz + 1, "StreamReader.ini");
	GetPrivateProfileString("StreamReader", "4T2", "", szValue, sizeof(szValue), szFile);
	return stricmp(szValue, "YES") == 0 || atoi(szValue) != 0;
}

static BOOL IsAllowed(DEVICE * p)
{
	if (strstr(p->szName, "6904SE") != NULL)
		return FALSE;
	return !IsSatellite(p->nStandard) || (p->szName[0] != '\0' && !NameIsReplaced()) || !Has6904SEDriver();
}

static DEVICE * FindDevice(int nID)
{
	int i;

	for (i = 0; i < nDevices; i++)
		if (device[i].nID == nID)
			return &device[i];
	return NULL;
}

// Called for the device of the profile, so nothing is opened if the list has changed since then and the number belongs to another kind
static BOOL Open()
{
	DEVICE * p;

	if (!FindDevices())
		return FALSE;
	if (nDevices == 0)
		return Fail("StreamReader.dll hasn't found a tuner.");
	p = FindDevice(ss->nSourceIndex);
	if (p == NULL || !IsSuitable(p->nStandard))
		return Fail("Device %d of StreamReader.dll isn't a tuner for " KIND_NAME ".\n\nThe source dialog can show a list of all devices.", ss->nSourceIndex);
	if (!IsAllowed(p))
		return Fail("%s\n\nTSReader doesn't use this tuner with StreamReader.dll: a question for its signal can stop the whole PC because of an error in the driver of the TBS 6904SE. "
			"The modules TSReader_BDASource_TBS6904SE... are made for it.", p->szName[0] != '\0' ? p->szName : "The name of the device is unknown.");
	if (!sr.StartDVBEx(p->nID))
		return Fail("%s can't be opened. Another program may be using it.", p->szName);
	fOpen = TRUE;
	Debug("device %d is open: %s", p->nID, p->szName);
	return TRUE;
}

// In a thread of the driver
static void CALLBACK Data(BYTE * pData, DWORD dwLength)
{
	if (pData == NULL || dwLength == 0 || dwLength > 16 * 1024 * 1024)
		return;
	AcquireSRWLockShared(&lockData);
	if (fAccept)
		SourceHelper_SyncData(pData, dwLength);		// finds the packets, with 188 or 204 bytes
	ReleaseSRWLockShared(&lockData);
}

static void Accept(BOOL f)
{
	AcquireSRWLockExclusive(&lockData);
	fAccept = f;
	ReleaseSRWLockExclusive(&lockData);
}

static void RemoveFilter()
{
	Accept(FALSE);						// not locked while the filter goes: the driver may wait for the end of a callback
	if (fFilter)
		sr.DelFilter(dwFilter);
	fFilter = FALSE;
}

static BOOL AddFilter()
{
	if (!fOpen)
		return Fail("The tuner isn't open.");
	Accept(TRUE);
	if (!fFilter)
		fFilter = sr.SetFilter(SR_WHOLE_STREAM, (void *)Data, SR_STDCALL, SR_BLOCKS, &dwFilter);
	if (!fFilter)
	{
		Accept(FALSE);
		return Fail("StreamReader.dll doesn't deliver the transport stream of this tuner.");
	}
	return TRUE;
}

#if SR_KIND == KIND_DVBS
static BOOL Switch(BOOL f22KHz)
{
	int nInput = ss->nDiSEqCInput;

	if (nInput <= 0)
		return TRUE;
	if (sr.SetPol != NULL)				// the switch needs power first
		sr.SetPol(ss->nPolarity == 0);
	if (nInput <= 4)
	{
		if (sr.SendDiSEqC == NULL || !sr.SendDiSEqC(SR_DISEQC_COMMITTED, (BYTE)(0xf0 | (nInput - 1) << 2 | (ss->nPolarity == 1 ? 2 : 0) | (f22KHz ? 1 : 0))))
			return Fail("The DiSEqC command for input %d can't be sent with this tuner.", nInput);
	}
	else if (nInput >= 7 && nInput <= 22)
	{
		BYTE bCommand[] = {0xe0, 0x10, 0x39, (BYTE)(0xf0 | (nInput - 7))};

		if (sr.SendDiseqCmd == NULL || !sr.SendDiseqCmd(bCommand, sizeof(bCommand)))
			return Fail("The DiSEqC 1.1 command for input %d can't be sent with this tuner.", nInput);
	}
	else
		return Fail("StreamReader.dll can't send a tone burst.");
	Sleep(100);
	return TRUE;
}
#endif

static BOOL TuneIt()
{
	static int nBandwidth[] = {6000, 7000, 8000, 5000, 4000, 3000, 2000};
	DWORD dwBandwidth = ss->nBandwidth >= 0 && ss->nBandwidth < sizeof(nBandwidth) / sizeof(nBandwidth[0]) ? nBandwidth[ss->nBandwidth] : 8000;
	BOOL fLocked;

	if (!fOpen)
		return Fail("The tuner isn't open.");
	RemoveFilter();
	fTuned = FALSE;
#if SR_KIND == KIND_DVBS
	{
		DWORD dwFrequency = ss->nFrequency * 1000, dwLNB = ss->nLNBFrequency * 1000;

		if (ss->nFrequency <= 0 || ss->nSymbolRate <= 0 || ss->nLNBFrequency <= 0)
			return Fail("The tuning parameters are missing.");
		if (ss->nPolarity < 0)
			return Fail("StreamReader.dll can't switch off the power of the LNB.");
		if (!Switch(ss->n22KHz != 0))
			return FALSE;
		// Both frequencies of the LNB are the same. The tone is on from the switch frequency upwards
		fLocked = sr.SetChannelExEx(dwFrequency, ss->nSymbolRate * 1000, ss->nPolarity == 0, SR_AUTO, dwLNB, dwLNB, ss->n22KHz ? dwFrequency - 10000 : dwFrequency + 10000, SR_AUTO, SR_AUTO, SR_AUTO, SR_AUTO);
		(void)dwBandwidth;
	}
#elif SR_KIND == KIND_DVBT
	fLocked = sr.SetChannel2ExEx(ss->nFrequency, dwBandwidth, 0, SR_AUTO, 0);
#elif SR_KIND == KIND_DVBC
	fLocked = sr.SetChannel2ExEx(ss->nFrequency, dwBandwidth, ss->nSymbolRate * 1000, SR_DVBC, 0);
#else
	fLocked = sr.SetChannel2ExEx(ss->nFrequency, dwBandwidth, 0, SR_DVBC2, 0);
#endif
	fTuned = TRUE;
	Debug("tuned to %d: %s", ss->nFrequency, fLocked ? "locked" : "no lock");
	if (!AddFilter())					// without a lock too, it may come later
		return FALSE;
	return fLocked ? TRUE : Fail("Failed to lock signal");
}

static void Close()
{
	RemoveFilter();
	if (fOpen)
		sr.StopDVB();
	fOpen = fTuned = FALSE;
}

static void Unload()
{
	Close();
	if (sr.hModule != NULL)
		FreeLibrary(sr.hModule);
	memset(&sr, 0, sizeof(sr));
}

static BOOL Signal(PSOURCESIGNAL p)
{
	BOOL fPresent = FALSE, fLocked = FALSE;
	float fSNR = 0, fBER = 0;
	int nRF = 0;

	memset(p, 0, sizeof(*p));
	if (!fOpen || !fTuned)
		return FALSE;
#if SR_KIND == KIND_DVBS
	if (sr.SignalInfo != NULL)			// has the kind of signal as well
	{
		static BYTE bRate[] = {0, 1, 2, 3, 5, 6, 12, 8, 13, 14, 9, 10, 11, 4};
		static BYTE bModulation[] = {0, SOURCE_MOD_QPSK, SOURCE_MOD_8PSK, SOURCE_MOD_16APSK, SOURCE_MOD_32APSK, SOURCE_MOD_QPSK, 0, SOURCE_MOD_8PSK, 0, SOURCE_MOD_QPSK};
		union { DWORD dw[128]; double d[64]; } info;	// more than it needs

		memset(&info, 0, sizeof(info));
		if (sr.SignalInfo(&info) && (info.dw[0] == 0 || (info.dw[4] >= 1 && info.dw[4] <= 4)) &&
			(int)info.dw[21] >= -150 && (int)info.dw[21] <= 50 && info.d[11] > -30.0 && info.d[11] < 60.0)
		{
			p->fLocked = info.dw[0] != 0;
			p->nRF = (int)info.dw[21];
			p->dSNR = !p->fLocked && info.d[11] <= -10.0 ? 0 : info.d[11];
			if (p->fLocked)
			{
				p->dBER = info.d[12];
				p->nStandard = info.dw[4];
				p->nModulation = info.dw[5] < sizeof(bModulation) ? bModulation[info.dw[5]] : 0;
				p->nCodeRate = info.dw[6] < sizeof(bRate) ? bRate[info.dw[6]] : 0;
			}
			return p->fLocked || p->nRF != 0;
		}
	}
#endif
	if (sr.GetSignalExEx == NULL || !sr.GetSignalExEx(&fPresent, &fLocked, &nRF, &fSNR, &fBER))
		return FALSE;
	if (nRF < -150 || nRF > 50 || !(fSNR > -30.0f && fSNR < 60.0f))
		return FALSE;
	p->fLocked = fLocked != 0;
	p->nRF = nRF;
	p->dSNR = !fLocked && fSNR <= -10.0f ? 0 : fSNR;
	p->dBER = fLocked && fBER >= 0 ? fBER : 0;
	return fLocked || nRF != 0;
}

// ---- The thread ----

enum { DO_FIND, DO_OPEN, DO_TUNE, DO_START, DO_STOP, DO_SIGNAL, DO_DISEQC, DO_END };

static HANDLE hThread, hRequest, hDone;
static CRITICAL_SECTION csRequest;		// one at a time
static int nRequest, nRequestLength;
static void * pRequest;
static BOOL fResult;

static DWORD WINAPI Thread(LPVOID lpv)
{
	BOOL fEnd = FALSE;

	CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
	while (!fEnd)
	{
		DWORD dw = MsgWaitForMultipleObjects(1, &hRequest, FALSE, INFINITE, QS_ALLINPUT);
		MSG msg;

		if (dw == WAIT_OBJECT_0)
		{
			switch (nRequest)
			{
			case DO_FIND:	fResult = FindDevices(); break;
			case DO_OPEN:	fResult = Open(); break;
			case DO_TUNE:	fResult = TuneIt(); break;
			case DO_START:	fResult = AddFilter(); break;
			case DO_STOP:	RemoveFilter(); fResult = TRUE; break;
			case DO_SIGNAL:	fResult = Signal((PSOURCESIGNAL)pRequest); break;
			case DO_DISEQC:	fResult = fOpen && sr.SendDiseqCmd != NULL && sr.SendDiseqCmd((BYTE *)pRequest, nRequestLength); break;
			case DO_END:	Unload(); fResult = fEnd = TRUE; break;
			}
			if (!fEnd)
				SetEvent(hDone);
		}
		else if (dw == WAIT_FAILED)
			Sleep(10);
		while (!fEnd && PeekMessage(&msg, NULL, 0, 0, PM_REMOVE))
		{
			TranslateMessage(&msg);
			DispatchMessage(&msg);
		}
	}
	CoUninitialize();
	SetEvent(hDone);
	return 0;
}

static BOOL Request(int n, void * p, int nLength)
{
	BOOL f = FALSE;

	EnterCriticalSection(&csRequest);
	if (hThread != NULL)
	{
		nRequest = n;
		pRequest = p;
		nRequestLength = nLength;
		ResetEvent(hDone);
		SetEvent(hRequest);
		WaitForSingleObject(hDone, INFINITE);
		f = fResult;
		if (n == DO_END)
		{
			WaitForSingleObject(hThread, INFINITE);
			CloseHandle(hThread);
			CloseHandle(hRequest);
			CloseHandle(hDone);
			hThread = hRequest = hDone = NULL;
		}
	}
	LeaveCriticalSection(&csRequest);
	return f;
}

static BOOL StartThread()
{
	DWORD dwID;

	if (hThread != NULL)
		return TRUE;
	hRequest = CreateEvent(NULL, FALSE, FALSE, NULL);
	hDone = CreateEvent(NULL, FALSE, FALSE, NULL);
	if (hRequest != NULL && hDone != NULL)
		hThread = CreateThread(NULL, 0, Thread, NULL, 0, &dwID);
	if (hThread != NULL)
		return TRUE;
	if (hRequest != NULL)
		CloseHandle(hRequest);
	if (hDone != NULL)
		CloseHandle(hDone);
	hRequest = hDone = NULL;
	return Fail("There are too many threads.");
}

// ---- The functions of a source module ----

EXPORT BOOL TSReader_GetDescription(char * szDescription, char * szCommandLineParameters, BOOL * fCanBeStopped, int * nMaxPIDs, DWORD * dwCapabilities)
{
	if (szDescription != NULL)
		lstrcpy(szDescription, DESCRIPTION);
	if (szCommandLineParameters != NULL)
		lstrcpy(szCommandLineParameters, PARAMETERS);
	if (fCanBeStopped != NULL)
		*fCanBeStopped = TRUE;
	if (nMaxPIDs != NULL)
		*nMaxPIDs = 8192;
	if (dwCapabilities != NULL)
	{
		*dwCapabilities = CAPABILITIES_MULTICARD | CAPABILITIES_MULTICARD_DISPLAY | CAPABILITIES_LIST_WITHOUT_INIT;
#if SR_KIND == KIND_DVBS
		*dwCapabilities |= CAPABILITIES_POWER | CAPABILITIES_DISEQC;
#endif
	}
	return TRUE;
}

EXPORT BOOL TSReader_ParseCommandLine(PSOURCESTRUCT pss, char * szCommandLine, BOOL fQuiet)
{
	SOURCESTRUCT * p = &parameters;

	fParameters = FALSE;
	if (szCommandLine == NULL || szCommandLine[0] == '\0')
		return TRUE;
	p->nDiSEqCInput = -1;				// stays as it was
#if SR_KIND == KIND_DVBS
	fParameters = SourceHelper_Parse_CommandLine_DVBS(szCommandLine, fQuiet, &p->nFrequency, &p->nPolarity, &p->nSymbolRate, &p->nLNBFrequency, &p->n22KHz, &p->nDiSEqCInput);
#elif SR_KIND == KIND_DVBT
	fParameters = SourceHelper_Parse_CommandLine_DVBT(szCommandLine, fQuiet, &p->nFrequency, &p->fSpectrumInversion, &p->nBandwidth);
#elif SR_KIND == KIND_DVBC
	fParameters = SourceHelper_Parse_CommandLine_DVBC(szCommandLine, fQuiet, &p->nFrequency, &p->nSymbolRate, &p->nQAM, &p->fSpectrumInversion, &p->nBandwidth);
#else
	fParameters = SourceHelper_Parse_CommandLine_DVBC2(szCommandLine, fQuiet, &p->nFrequency, &p->nBandwidth);
#endif
	return fParameters;
}

EXPORT BOOL TSReader_TuneDialog(HWND hWnd)
{
	if (ss == NULL)
		return FALSE;
	if (fParameters)
	{
		fParameters = FALSE;
		ss->nFrequency = parameters.nFrequency;
#if SR_KIND == KIND_DVBS
		ss->nPolarity = parameters.nPolarity;
		ss->nSymbolRate = parameters.nSymbolRate;
		ss->nLNBFrequency = parameters.nLNBFrequency;
		ss->n22KHz = parameters.n22KHz;
		if (parameters.nDiSEqCInput != -1)
			ss->nDiSEqCInput = parameters.nDiSEqCInput;
#else
		ss->nBandwidth = parameters.nBandwidth;
#if SR_KIND != KIND_DVBC2
		ss->fSpectrumInversion = parameters.fSpectrumInversion;
#endif
#if SR_KIND == KIND_DVBC
		ss->nSymbolRate = parameters.nSymbolRate;
		ss->nQAM = parameters.nQAM;
#endif
#endif
		return TRUE;
	}
	ss->fQuietMode = FALSE;
#if SR_KIND == KIND_DVBS
	return SourceHelper_DVBSTuneDialog(hWnd);
#elif SR_KIND == KIND_DVBT
	return SourceHelper_DVBTTuneDialog(hWnd);
#elif SR_KIND == KIND_DVBC
	return SourceHelper_DVBCTuneDialog(hWnd);
#else
	return SourceHelper_DVBC2TuneDialog(hWnd);
#endif
}

EXPORT BOOL TSReader_Init(PSOURCESTRUCT pss)
{
	if (fReady)
		return FALSE;
	ss = pss;
	if (!StartThread() || !Request(DO_OPEN, NULL, 0))
	{
		Request(DO_END, NULL, 0);
		ShowError();
		return FALSE;
	}
	if (!SourceHelper_StartSyncThread(ss, FALSE))
	{
		Request(DO_END, NULL, 0);
		return FALSE;
	}
	fReady = TRUE;
	return TRUE;
}

EXPORT BOOL TSReader_DeInit()
{
	Request(DO_END, NULL, 0);
	if (fReady)
		SourceHelper_StopSyncThread();
	fReady = FALSE;
	return TRUE;
}

EXPORT BOOL TSReader_Tune()
{
	if (!fReady)
		return FALSE;
	if (Request(DO_TUNE, NULL, 0))
		return TRUE;
	ShowError();
	return FALSE;
}

EXPORT BOOL TSReader_Start()
{
	if (!fReady)
		return FALSE;
	ss->hReadDataThread = NULL;
	ss->fTerminateReadThread = FALSE;
	if (Request(DO_START, NULL, 0))
		return TRUE;
	ShowError();
	return FALSE;
}

EXPORT BOOL TSReader_Stop()
{
	if (ss == NULL)
		return FALSE;
	ss->fTerminateReadThread = TRUE;
	Request(DO_STOP, NULL, 0);
	ss->fReadThreadTerminated = TRUE;
	ss->fTerminateReadThread = FALSE;
	EnterCriticalSection(&ss->csTSBuffersInUse);
	ss->nTSBuffersInUse = -1000;
	LeaveCriticalSection(&ss->csTSBuffersInUse);
	return TRUE;
}

EXPORT BOOL TSReader_PIDManagement(BOOL fAdd, int nPID, BOOL fTemporary) { return TRUE; }
EXPORT BOOL TSReader_IsPIDActive(int nPID) { return TRUE; }
EXPORT BOOL TSReader_SetChannel(int nChannel) { return TRUE; }
EXPORT BOOL TSReader_SendCAPMT(BYTE * bCAPMT, int nLength) { return FALSE; }
EXPORT int TSReader_GetSyncLossCount(BOOL fReset) { return SourceHelper_GetSyncLossCount(fReset); }

EXPORT BOOL TSReader_GetTunerString(char * szString)
{
	if (ss == NULL)
		return FALSE;
#if SR_KIND == KIND_DVBS
	wsprintf(szString, "%d MHz %s %d", ss->nFrequency, ss->nPolarity == 0 ? "V/R" : ss->nPolarity == 1 ? "H/L" : "No Power", ss->nSymbolRate);
#elif SR_KIND == KIND_DVBC
	wsprintf(szString, "%d KHz %d", ss->nFrequency, ss->nSymbolRate);
#else
	wsprintf(szString, "%d KHz", ss->nFrequency);
#endif
	return TRUE;
}

EXPORT BOOL TSReader_GetSignalDetails(PSOURCESIGNAL pSignal)
{
	return Request(DO_SIGNAL, pSignal, 0);
}

// 64 characters
EXPORT BOOL TSReader_GetSignalString(char * szString)
{
	SOURCESIGNAL s;

	lstrcpy(szString, !TSReader_GetSignalDetails(&s) ? "n/a" : s.fLocked ? "Locked" : "Unlocked");
	return TRUE;
}

// 64 characters: the name of the device. TSReader shows the level and the SNR in this place as soon as it knows them
EXPORT BOOL TSReader_GetMiscString(char * szString)
{
	DEVICE * p = ss != NULL ? FindDevice(ss->nSourceIndex) : NULL;

	if (!fReady || p == NULL)
		return FALSE;
	lstrcpyn(szString, p->szName, 64);
	return TRUE;
}

EXPORT BOOL TSReader_SendDiSEqC(BYTE * bCommand, int nLength)
{
	return SR_KIND == KIND_DVBS && Request(DO_DISEQC, bCommand, nLength);
}

// CAPABILITIES_LIST_WITHOUT_INIT: called without Init(), as that opens the device whose number is wanted here
EXPORT BOOL TSReader_DisplayMultipleDevices(HWND hWnd, int nDeviceNumber)
{
	static char szText[MAX_DEVICES * 200 + 1000];
	int i;

	if (fReady)
		return FALSE;
	szText[0] = '\0';
	if (!StartThread() || !Request(DO_FIND, NULL, 0))
		strcpy(szText, szError);
	else if (nDevices == 0)
		strcpy(szText, "StreamReader.dll hasn't found a tuner.");
	else
	{
		BOOL fSuitable = FALSE;

		strcpy(szText, "Device numbers of StreamReader.dll for " KIND_NAME ":\n\n");
		for (i = 0; i < nDevices; i++)
		{
			if (!IsSuitable(device[i].nStandard))
				continue;
			fSuitable = TRUE;
			sprintf(szText + strlen(szText), "%d:  %s (%s)%s\n", device[i].nID, device[i].szName[0] != '\0' ? device[i].szName : "no name", StandardName(device[i].nStandard),
				IsAllowed(&device[i]) ? "" : " - not with this module, use TSReader_BDASource_TBS6904SE...");
		}
		if (!fSuitable)
			strcpy(szText, "StreamReader.dll hasn't found a tuner for " KIND_NAME ".");
	}
	Request(DO_END, NULL, 0);
	MessageBox(hWnd, szText, DESCRIPTION, MB_ICONINFORMATION);
	return TRUE;
}

BOOL WINAPI DllMain(HINSTANCE hInstance, DWORD dwReason, LPVOID lpv)
{
	if (dwReason == DLL_PROCESS_ATTACH)
	{
		InitializeCriticalSection(&csRequest);
		DisableThreadLibraryCalls(hInstance);
	}
	else if (dwReason == DLL_PROCESS_DETACH && lpv == NULL)
		DeleteCriticalSection(&csRequest);
	return TRUE;
}
