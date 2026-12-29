// dektec_asi_ce.cpp - source module for the ASI inputs of DekTec cards and USB devices (TSReader CE)
//
// The modules TSReader_Dektec*.dll of 2.8.57 are linked with a DTAPI from 2006 and don't know newer devices. This one is made with the
// current DTAPI. It is based on the module by vempireblitz-dev, https://github.com/vempireblitz-dev/TSReader (GPL-3.0): how the
// inputs are found, switched to ASI and read is from there.
//
// The DTAPI belongs to DekTec and isn't part of this project, so CMakeLists.txt only builds this module with TSREADER_DEKTEC=ON.
// It has only been tried with a replacement for the DTAPI so far, not with a device.
// The device number counts the ASI inputs, the list next to it in the source dialog shows them.
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <DTAPI.h>
#include "sources.h"

using namespace Dtapi;

#define EXPORT __declspec(dllexport)
#define DESCRIPTION "DekTec ASI (current DTAPI)"
#define MAX_INPUTS 64
#define MAX_FUNCTIONS 512
#define READ_SIZE (188 * 348)			// also the most that waits in the FIFO before it's read
#define READ_TIMEOUT 200				// ms

typedef struct tagASIINPUT
{
	__int64 nSerial;
	int nType, nPort;
	BOOL fUSB;
} ASIINPUT;

static PSOURCESTRUCT ss;
static ASIINPUT input[MAX_INPUTS];
static int nInputs;
static ASIINPUT current;				// the one of the profile, by its serial number
static DtDevice device;
static DtInpChannel channel;
static HANDLE hThread;
static BOOL fSync;						// the synchronization of SourceHelper runs
static BOOL fAttached;
static char szError[512];
static volatile LONG lLocked, lLost;

static BOOL Fail(const char * szFormat, ...)
{
	va_list args;

	va_start(args, szFormat);
	_vsnprintf(szError, sizeof(szError) - 1, szFormat, args);
	va_end(args);
	OutputDebugString("DekTec: ");
	OutputDebugString(szError);
	OutputDebugString("\n");
	return FALSE;
}

static BOOL Worked(DTAPI_RESULT dr, const char * szWhat)
{
	return dr == DTAPI_OK ? TRUE : Fail("%s: %s", szWhat, DtapiResult2Str(dr));
}

static void ShowError()
{
	if (ss != NULL && !ss->fQuietMode)
		MessageBox(ss->hWndTSReader, szError, DESCRIPTION, MB_ICONEXCLAMATION);
}

static BOOL FindInputs()
{
	static DtHwFuncDesc hf[MAX_FUNCTIONS];
	int nFunctions = 0, i, n;

	nInputs = 0;
	if (!Worked(DtapiHwFuncScan(MAX_FUNCTIONS, nFunctions, hf), "The devices can't be listed"))
		return FALSE;
	for (i = 0; i < nFunctions && i < MAX_FUNCTIONS && nInputs < MAX_INPUTS; i++)
	{
		int nCategory = hf[i].m_DvcDesc.m_Category;

		if ((hf[i].m_Flags & DTAPI_CAP_ASI) == 0 || (hf[i].m_Flags & DTAPI_CAP_INPUT) == 0 || hf[i].m_Port < 1)
			continue;
		if (nCategory != DTAPI_CAT_PCI && nCategory != DTAPI_CAT_USB)
			continue;
		for (n = 0; n < nInputs && (input[n].nSerial != hf[i].m_DvcDesc.m_Serial || input[n].nPort != hf[i].m_Port); n++)
			;
		if (n < nInputs)
			continue;					// a port can have more than one function
		input[nInputs].nSerial = hf[i].m_DvcDesc.m_Serial;
		input[nInputs].nType = hf[i].m_DvcDesc.m_TypeNumber;
		input[nInputs].nPort = hf[i].m_Port;
		input[nInputs++].fUSB = nCategory == DTAPI_CAT_USB;
	}
	return nInputs > 0 ? TRUE : Fail("There's no DekTec device with an ASI input. Its driver may be missing or older than this module needs.");
}

static void InputName(ASIINPUT * p, char * szName)		// 64 characters
{
	sprintf(szName, "%s-%d port %d, serial number %I64d", p->fUSB ? "DTU" : "DTA", p->nType, p->nPort, p->nSerial);
}

static void Detach()
{
	if (fAttached)
	{
		channel.SetRxControl(DTAPI_RXCTRL_IDLE);
		channel.Detach(DTAPI_INSTANT_DETACH);
	}
	fAttached = FALSE;
	if (device.IsAttached())
		device.Detach();
}

// Only touches the port that is wanted
static BOOL Attach()
{
	DtIoConfig config[2];
	int nConfigs = 0, nValue = -1;

	Detach();
	if (!Worked(device.AttachToSerial(current.nSerial), "The device can't be opened"))
		return FALSE;
	// Ports that are always inputs, or always ASI, don't know these settings
	if (device.GetIoConfig(current.nPort, DTAPI_IOCONFIG_IODIR, nValue) == DTAPI_OK && nValue != DTAPI_IOCONFIG_INPUT)
		config[nConfigs++] = DtIoConfig(current.nPort, DTAPI_IOCONFIG_IODIR, DTAPI_IOCONFIG_INPUT);
	nValue = -1;
	if (device.GetIoConfig(current.nPort, DTAPI_IOCONFIG_IOSTD, nValue) == DTAPI_OK && nValue != DTAPI_IOCONFIG_ASI)
		config[nConfigs++] = DtIoConfig(current.nPort, DTAPI_IOCONFIG_IOSTD, DTAPI_IOCONFIG_ASI);
	if (nConfigs && !Worked(device.SetIoConfig(config, nConfigs), "The port can't be made an ASI input"))
	{
		Detach();
		return FALSE;
	}
	if (!Worked(channel.AttachToPort(&device, current.nPort), "The ASI input can't be opened"))
	{
		Detach();
		return FALSE;
	}
	fAttached = TRUE;
	if (!Worked(channel.SetRxControl(DTAPI_RXCTRL_IDLE), "The input can't be stopped") ||
		!Worked(channel.SetRxMode(DTAPI_RXMODE_ST188), "The input can't deliver packets of 188 bytes") ||
		!Worked(channel.ClearFifo(), "The buffer of the input can't be emptied"))
	{
		Detach();
		return FALSE;
	}
	return TRUE;
}

static void CheckInput()
{
	int nFlags = 0, nLatched = 0, nPacketSize = 0, nInverted = 0, nClock = 0, nLock = 0, nRateOK = 0, nPolarity = 0;

	if (channel.GetFlags(nFlags, nLatched) == DTAPI_OK && (nLatched & DTAPI_RX_FIFO_OVF))
	{
		InterlockedIncrement(&lLost);
		channel.ClearFlags(DTAPI_RX_FIFO_OVF);
	}
	if (channel.GetStatus(nPacketSize, nInverted, nClock, nLock, nRateOK, nPolarity) == DTAPI_OK)
		InterlockedExchange(&lLocked, nLock != 0);
}

static DWORD WINAPI ReadThread(LPVOID lpv)
{
	static BYTE bData[READ_SIZE];
	DWORD dwLast = GetTickCount() - 1000;
	BOOL fReady = channel.SetRxControl(DTAPI_RXCTRL_RCV) == DTAPI_OK;

	while (fReady && !ss->fTerminateReadThread)
	{
		int nLoad = 0, nLength;

		if (GetTickCount() - dwLast >= 250)
		{
			CheckInput();
			dwLast = GetTickCount();
		}
		if (channel.GetFifoLoad(nLoad) != DTAPI_OK)
			nLoad = 0;
		nLength = min(nLoad / 188 * 188, READ_SIZE);
		if (nLength < 188)
			Sleep(5);
		else if (channel.Read((char *)bData, nLength, READ_TIMEOUT) == DTAPI_OK)
			SourceHelper_SyncData(bData, nLength);
		else
		{
			InterlockedIncrement(&lLost);
			Sleep(5);
		}
		if (nLength >= 188 && nLength < READ_SIZE / 4)
			Sleep(5);					// at low rates not each packet by itself
	}
	if (fReady)
		channel.SetRxControl(DTAPI_RXCTRL_IDLE);
	else
		OutputDebugString("DekTec: the input doesn't start\n");
	InterlockedExchange(&lLocked, 0);
	return 0;
}

static BOOL StartReading()
{
	DWORD dwID;

	if (hThread != NULL)
		return TRUE;
	if (!fAttached)
		return Fail("The ASI input isn't open.");
	lLocked = lLost = 0;
	ss->hReadDataThread = NULL;
	ss->fTerminateReadThread = FALSE;
	hThread = CreateThread(NULL, 0, ReadThread, NULL, 0, &dwID);
	return hThread != NULL ? TRUE : Fail("There are too many threads.");
}

static void StopReading()
{
	if (hThread == NULL)
		return;
	ss->fTerminateReadThread = TRUE;
	WaitForSingleObject(hThread, INFINITE);
	CloseHandle(hThread);
	hThread = NULL;
}

// ---- The functions of a source module ----

extern "C"
{

EXPORT BOOL TSReader_GetDescription(char * szDescription, char * szCommandLineParameters, BOOL * fCanBeStopped, int * nMaxPIDs, DWORD * dwCapabilities)
{
	if (szDescription != NULL)
		lstrcpy(szDescription, DESCRIPTION);
	if (szCommandLineParameters != NULL)
		lstrcpy(szCommandLineParameters, "n/a");
	if (fCanBeStopped != NULL)
		*fCanBeStopped = FALSE;
	if (nMaxPIDs != NULL)
		*nMaxPIDs = 8192;
	if (dwCapabilities != NULL)
		*dwCapabilities = CAPABILITIES_MULTICARD | CAPABILITIES_MULTICARD_DISPLAY | CAPABILITIES_LIST_WITHOUT_INIT;
	return TRUE;
}

EXPORT BOOL TSReader_ParseCommandLine(PSOURCESTRUCT pss, char * szCommandLine, BOOL fQuiet) { return TRUE; }
EXPORT BOOL TSReader_TuneDialog(HWND hWnd) { return TRUE; }		// nothing to choose

EXPORT BOOL TSReader_Init(PSOURCESTRUCT pss)
{
	if (fSync)
		return FALSE;
	ss = pss;
	if (!FindInputs())
	{
		ShowError();
		return FALSE;
	}
	if (ss->nSourceIndex < 0 || ss->nSourceIndex >= nInputs)
	{
		Fail("There's no ASI input %d. The source dialog can show a list.", ss->nSourceIndex);
		ShowError();
		return FALSE;
	}
	current = input[ss->nSourceIndex];
	if (!SourceHelper_StartSyncThread(ss, FALSE))
		return FALSE;
	fSync = TRUE;
	return TRUE;
}

EXPORT BOOL TSReader_DeInit()
{
	StopReading();
	Detach();
	if (fSync)
		SourceHelper_StopSyncThread();
	fSync = FALSE;
	return TRUE;
}

EXPORT BOOL TSReader_Tune()
{
	if (!fSync)
		return FALSE;
	StopReading();
	if (Attach())
		return TRUE;
	ShowError();
	return FALSE;
}

EXPORT BOOL TSReader_Start()
{
	if (fSync && StartReading())
		return TRUE;
	ShowError();
	return FALSE;
}

EXPORT BOOL TSReader_Stop()
{
	if (ss == NULL)
		return FALSE;
	StopReading();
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
EXPORT BOOL TSReader_SendDiSEqC(BYTE * bCommand, int nLength) { return FALSE; }
EXPORT BOOL TSReader_SendCAPMT(BYTE * bCAPMT, int nLength) { return FALSE; }

EXPORT int TSReader_GetSyncLossCount(BOOL fReset)
{
	return SourceHelper_GetSyncLossCount(fReset) + (fReset ? InterlockedExchange(&lLost, 0) : lLost);
}

EXPORT BOOL TSReader_GetTunerString(char * szString)
{
	wsprintf(szString, "%s-%d port %d", current.fUSB ? "DTU" : "DTA", current.nType, current.nPort);
	return TRUE;
}

EXPORT BOOL TSReader_GetSignalString(char * szString)
{
	lstrcpy(szString, lLocked ? "Locked" : "No ASI signal");
	return TRUE;
}

// CAPABILITIES_LIST_WITHOUT_INIT: called without Init()
EXPORT BOOL TSReader_DisplayMultipleDevices(HWND hWnd, int nDeviceNumber)
{
	static char szText[MAX_INPUTS * 80 + 200];
	char szName[64];
	int i;

	if (fSync)
		return FALSE;
	if (!FindInputs())
		strcpy(szText, szError);
	else
	{
		strcpy(szText, "ASI inputs:\n\n");
		for (i = 0; i < nInputs; i++)
		{
			InputName(&input[i], szName);
			sprintf(szText + strlen(szText), "%d:  %s\n", i, szName);
		}
	}
	MessageBox(hWnd, szText, DESCRIPTION, MB_ICONINFORMATION);
	return TRUE;
}

}	// extern "C"
