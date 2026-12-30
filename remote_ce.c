// remote_ce.c - the part of the remote control in this program, see remote_ce.h and TSReader_Remote/PROTOCOL.md, sections 4 and 5
//
// Each connection has a thread. What only reads numbers is answered there, so the status also comes while the window is busy with
// tuning. The rest is posted to the thread of the window, which owns the tables, the tree and the recordings
#ifdef PRO
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#include <windows.h>
#include <commctrl.h>
#include <sddl.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include "TSReader.h"
#include "resource.h"
#include "charset_257.h"
#include "source_257.h"
#include "signal_ce.h"
#include "blindscan_ce.h"
#include "arcscan_ce.h"
#include "record_ce.h"
#include "positioner_ce.h"
#include "satposition_ce.h"
#include "MDInterface.h"
#include "remote_stream_ce.h"
#include "remote_ce.h"
#include "TSReader_Remote/json_ce.h"
#include "TSReader_Remote/frame_ce.h"

extern PVARIABLES v;
void RestartTSReader_Stop(HWND hWnd);
void RestartTSReader_Start(HWND hWnd);
void GetSourceInfoLine(int nLine, char * szOutput);
char * GetTSRVersion(char * szVersion);
void DecodeStreamType(int nStreamType, char * szStreamTypeEnglish, int nPMTIndex, int nESIndex);
void GetLanguageFromDescriptor(char * szLanguage, int nPMTIndex, int nESIndex);
BOOL IsProgramScrambled(int nPMTIndex);
void __cdecl SourceHelper_GetTSReaderEXEDirectory(HINSTANCE hInstance, char * szCurrentDir, int nCurrentDirLength);
int stbi_write_jpg_to_func(void (* func)(void * context, void * data, int size), void * context, int x, int y, int comp, const void * data, int quality);

#define MAX_CONNECTIONS 16
#define MAX_REQUESTS 32					// of a connection that wait for the window
#define OPEN_TIMEOUT 5000				// ms for the first frame
#define WINDOW_TIMEOUT 15000			// for the thread of the window to begin with a request
#define WRITE_TIMEOUT 20000
#define WANTED_TIME 30000				// for the program of a scan result to come
#define STATUS_INTERVAL 1000
#define SCAN_INTERVAL 400
#define MAX_EVENTS 200					// of the EPG

typedef struct tagCONNECTION CONNECTION;

// Belongs to the connection and to the window at the same time, so that neither has to wait for the other
typedef struct tagREQUEST
{
	LONG lReferences;
	LONG lState;						// REQUEST_
	CONNECTION * pConnection;
	JSONVALUE * pRoot;
	DWORD dwPosted;
	int nStandard;						// of the transponder, from the lists
	char * szReply;						// complete frame payload
	int nReply;
	BOOL fExit;							// close the program
} REQUEST;

static BOOL fArc;							// Blindscan the Belt is possible. Set by the window

#define REQUEST_WAITING 0
#define REQUEST_RUNNING 1
#define REQUEST_DONE 2
#define REQUEST_CANCELLED 3

struct tagCONNECTION
{
	LONG lReferences;
	HANDLE hPipe;
	HANDLE hWake;						// a request is done
	HANDLE hRead, hWrite;				// events
	REQUEST * pRequest[MAX_REQUESTS];
	OVERLAPPED ovRead;
	BYTE bInput[4096];
	BOOL fReading;
	FRAMEREADER reader;
};

static HANDLE hStop, hAcceptThread;
static volatile LONG lConnections, lControls;	// lControls: those that get the status
static DWORD dwMainThread;
static BOOL fUnattended;

// From the thread of the window for the others
static CRITICAL_SECTION csShared;
static struct
{
	char szTuner[256], szSignal[256], szNetwork[256];
	int nTablesVersion;
	BOOL fTables;
	int nProgram, nPID;					// selected in the window
	DWORD64 lnStart;					// the start of the tuning that the texts belong to
} shared;
static int nLastProgram;				// for the stream after a restart
// A program of the transponder that is just being tuned, it's selected as soon as it's there
static struct { int nProgram, nPID; DWORD dwSince; volatile BOOL fNewMux; } wanted;	// fNewMux: the programs aren't those from before any more
static DWORD dwTablesHash;

/////////////////////////////////////////////////////////////////////////////
// JSON

// Text of the program: UTF-8, or Windows characters
static void WriteText(JSONWRITER * w, char * szName, char * szText)
{
	WCHAR * szWide = Mixed_ToWide(szText, -1);

	JsonW_StringW(w, szName, szWide != NULL ? szWide : L"");
	LocalFree(szWide);
}

static double RequestID(const JSONVALUE * pRoot)
{
	return Json_GetNumber(pRoot, "id", 0);
}

static void BeginReply(JSONWRITER * w, const JSONVALUE * pRoot, BOOL fOK)
{
	JsonW_Init(w, FRAME_MAX_JSON);
	JsonW_Object(w, NULL);
	JsonW_Number(w, "id", RequestID(pRoot), 0);
	JsonW_Bool(w, "ok", fOK);
}

static void WriteError(JSONWRITER * w, const JSONVALUE * pRoot, char * szCode, char * szMessage)
{
	JsonW_Free(w);
	BeginReply(w, pRoot, FALSE);
	JsonW_String(w, "error", szCode);
	WriteText(w, "message", szMessage);
	JsonW_EndObject(w);
}

static void WriteOK(JSONWRITER * w, const JSONVALUE * pRoot)
{
	BeginReply(w, pRoot, TRUE);
	JsonW_EndObject(w);
}

static const char * GetLetter(int nPolarity)
{
	return nPolarity == SCAN_VERTICAL ? "V" : nPolarity == SCAN_HORIZONTAL ? "H" : "both";
}

// -1: not one, -2: isn't there
static int GetPolarity(const JSONVALUE * pRoot)
{
	const char * sz = Json_GetString(pRoot, "polarity", NULL);

	if (sz == NULL)
		return Json_Get(pRoot, "polarity") == NULL ? -2 : -1;
	if (lstrcmpi(sz, "both") == 0)
		return SCAN_BOTH;
	if (sz[0] == '\0' || sz[1] != '\0')
		return -1;
	return strchr("VvRr", sz[0]) != NULL ? SCAN_VERTICAL : strchr("HhLl", sz[0]) != NULL ? SCAN_HORIZONTAL : -1;
}

static int GetInt(const JSONVALUE * pRoot, char * szName, int nMin, int nMax, int nDefault)	// nMin - 1 if it's wrong
{
	__int64 n;

	if (Json_Get(pRoot, szName) == NULL)
		return nDefault;
	return Json_GetInt(pRoot, szName, nMin, nMax, &n) ? (int)n : nMin - 1;
}

static int GetMHz(const JSONVALUE * pRoot, char * szName, double dRound)	// 0 if it isn't there, -1 if it's wrong. Rounded, as the tuners take whole MHz
{
	double d = Json_GetNumber(pRoot, szName, -1);

	if (Json_Get(pRoot, szName) == NULL)
		return 0;
	return d >= 0 && d <= 50000 ? (int)floor(d + dRound) : -1;
}

/////////////////////////////////////////////////////////////////////////////
// Status, in the thread of the connection

// A window that waits for the user. These functions don't send messages, as the thread of the window could be busy
static BOOL CALLBACK FindDialog(HWND hWnd, LPARAM lParam)
{
	char szClass[32];

	if (!IsWindowVisible(hWnd) || !GetClassName(hWnd, szClass, sizeof(szClass)) || strcmp(szClass, "#32770") != 0)
		return TRUE;
	*(HWND *)lParam = hWnd;
	return FALSE;
}

static BOOL GetDialog(WCHAR * szTitle, int nSize)
{
	HWND hWnd = NULL;

	szTitle[0] = '\0';
	if (v->hWndMainWindow == NULL)
		EnumThreadWindows(dwMainThread, FindDialog, (LPARAM)&hWnd);
	else if (!IsWindowEnabled(v->hWndMainWindow))
		hWnd = GetLastActivePopup(v->hWndMainWindow);
	else
		return FALSE;
	if (hWnd == NULL)
		return FALSE;
	if (InternalGetWindowText(hWnd, szTitle, nSize) == 0 || szTitle[0] == '\0')
		lstrcpynW(szTitle, L"TSReader", nSize);
	return TRUE;
}

static char * GetState()
{
	if (v->hWndMainWindow == NULL)
		return "starting";
	if (BlindScan_IsActive())
		return "scanning";
	if (v->fStopping || Source_IsOpening())
		return "tuning";
	return v->fRunning ? "running" : "stopped";
}

static __int64 FileTimeSeconds(DWORD64 lnTime)
{
	return (__int64)(lnTime / 10000000) - 11644473600I64;
}

static __int64 Seconds(const SYSTEMTIME * pst)
{
	DWORD64 lnTime = 0;

	SystemTimeToFileTime(pst, (FILETIME *)&lnTime);
	return FileTimeSeconds(lnTime);
}

static __int64 Now()
{
	DWORD64 lnTime;

	GetSystemTimeAsFileTime((FILETIME *)&lnTime);
	return FileTimeSeconds(lnTime);
}

static void WriteTuning(JSONWRITER * w, char * szTuner)
{
	char szText[128];

	JsonW_Object(w, "tuning");
	if (v->dwSourceCapabilities & CAPABILITIES_POWER)
	{
		int nPolarity = v->nPolarity;

		JsonW_String(w, "kind", "satellite");
		JsonW_Int(w, "frequency", v->ss.nFrequency);
		JsonW_String(w, "polarity", GetLetter(nPolarity == 0 ? 0 : 1));
		JsonW_Int(w, "symbol_rate", v->ss.nSymbolRate);
		JsonW_Int(w, "input", v->ss.nDiSEqCInput);
		JsonW_Int(w, "lnb", v->ss.nLNBFrequency);
		JsonW_Bool(w, "tone", v->ss.n22KHz != 0);
		sprintf(szText, "%d MHz %s %d", v->ss.nFrequency, nPolarity == 0 ? "V" : "H", v->ss.nSymbolRate);
		JsonW_String(w, "text", szText);
	}
	else if (v->dwSourceCapabilities & (CAPABILITIES_TUNE_BY_CHANNEL | CAPABILITIES_ACTIVE_ANTENNA))
	{
		JsonW_String(w, "kind", "terrestrial");
		JsonW_Int(w, "frequency", v->ss.nFrequency);
		WriteText(w, "text", szTuner);
	}
	else
	{
		JsonW_String(w, "kind", "other");
		WriteText(w, "text", szTuner);
	}
	JsonW_EndObject(w);
}

static void WriteSignal(JSONWRITER * w, char * szSignal)
{
	TUNERSIGNAL s;
	double dMinimum;
	char szType[64] = {0}, * sz;
	int nQuality = -1, nStrength = -1, nLock = -1;

	Signal_GetDetails(&s);
	if (v->fRunning && s.fLock)
	{
		nLock = s.s.fLocked;
		nQuality = s.s.nQuality;
		nStrength = s.s.nStrength;
	}
	else if (v->fRunning)				// what the module shows: Locked Quality 80% Signal 70%
	{
		nLock = strstr(szSignal, "nlocked") != NULL || strstr(szSignal, "o lock") != NULL ? 0 : strstr(szSignal, "ocked") != NULL ? 1 : -1;
		if ((sz = strstr(szSignal, "Quality")) != NULL)
			sscanf(sz + 7, "%*[ :]%d", &nQuality);
		if ((sz = strstr(szSignal, "Signal")) != NULL || (sz = strstr(szSignal, "Strength")) != NULL)
			sscanf(strchr(sz, ' ') != NULL ? strchr(sz, ' ') : "", "%d", &nStrength);
	}
	if (nLock == -1)
		JsonW_Null(w, "lock");
	else
		JsonW_Bool(w, "lock", nLock);
	if (v->fRunning && s.fLevel)
	{
		JsonW_Number(w, "rf", s.s.nRF, 1);
		if (Tuner_KnowsSNR(&s))
			JsonW_Number(w, "snr", s.s.dSNR, 1);
		if (s.fRough)
			JsonW_Bool(w, "rough", TRUE);
		else if (nLock != 0)
			JsonW_Number(w, "ber", s.s.dBER, 9);
		if (Tuner_GetMinimum(s.s.nStandard, s.s.nModulation, s.s.nCodeRate, &dMinimum))
		{
			JsonW_Number(w, "min_snr", dMinimum, 1);
			if (nLock != 0)
				JsonW_Number(w, "margin", Tuner_GetMargin(s.s.dSNR, dMinimum, s.fRough), 1);
		}
	}
	if (nQuality >= 0 && nQuality <= 100)
		JsonW_Int(w, "quality", nQuality);
	if (nStrength >= 0 && nStrength <= 100)
		JsonW_Int(w, "strength", nStrength);
	if (v->fRunning)
		Tuner_FormatType(s.s.nStandard, s.s.nModulation, s.s.nCodeRate, szType);
	JsonW_String(w, "type", szType);
}

static void WriteRecording(JSONWRITER * w)
{
	static char * szKind[] = {"", "program", "all", "pids", "programs"};
	int nKind = Record_GetKind(), nProgram = v->nRecordProgram;
	char * szFile = Record_GetFile(), * szName = strrchr(szFile, '\\');
	DWORD64 lnStart = v->lnRecordTime;

	JsonW_Object(w, "recording");
	JsonW_Bool(w, "active", nKind != RECORD_NONE);
	JsonW_String(w, "kind", szKind[nKind]);
	JsonW_Int(w, "program", nKind == RECORD_PROGRAM ? nProgram : 0);
	JsonW_String(w, "name", nKind == RECORD_PROGRAM ? Text_ShortName(nProgram) : "");
	WriteText(w, "file", szName != NULL ? szName + 1 : szFile);
	if (nKind != RECORD_NONE && nKind != RECORD_PROGRAMS)
	{
		JsonW_Int(w, "bytes", (__int64)v->dTotalRecorded);
		JsonW_Int(w, "seconds", lnStart != 0 ? max(0, Now() - FileTimeSeconds(lnStart)) : 0);
	}
	WriteText(w, "error", Record_GetError());
	JsonW_EndObject(w);
}

static void WriteStatus(JSONWRITER * w)
{
	char szVersion[64], szTuner[256], szSignal[256], szNetwork[256];
	int nTablesVersion, nProgram, nPID;
	WCHAR szDialog[128];
	BOOL fTables, fRunning = v->fRunning && !v->fStopping;
	double dRate = 0;
	char * szState = GetState();
	DWORD64 lnStart = v->lnStartTime;	// after the state: "running" comes after the new time

	EnterCriticalSection(&csShared);
	strcpy(szTuner, shared.szTuner);
	strcpy(szSignal, shared.szSignal);
	strcpy(szNetwork, shared.szNetwork);
	nTablesVersion = shared.nTablesVersion;
	fTables = shared.fTables;
	nProgram = shared.nProgram;
	nPID = shared.nPID;
	if (strcmp(szState, "running") != 0 || shared.lnStart != lnStart)
	{
		// Written once a second, so these are still from the transponder before
		szSignal[0] = szNetwork[0] = '\0';
		fTables = FALSE;
	}
	LeaveCriticalSection(&csShared);
	if (fRunning)
	{
		EnterCriticalSection(&v->ss.csPIDCounter);
		if (v->dDisplayMuxRate > 0 && v->nMuxRateCounter > 0)
			dRate = v->dDisplayMuxRate / v->nMuxRateCounter * 8.0;
		LeaveCriticalSection(&v->ss.csPIDCounter);
	}

	JsonW_Object(w, "status");
	JsonW_Int(w, "instance", GetCurrentProcessId());
	WriteText(w, "profile", v->szProfileName);
	JsonW_String(w, "version", GetTSRVersion(szVersion));
	JsonW_String(w, "state", szState);
	GetDialog(szDialog, 128);
	JsonW_StringW(w, "dialog", szDialog);
	WriteText(w, "message", strcmp(szState, "stopped") != 0 ? "" : Source_GetError()[0] != '\0' ? Source_GetError() : "Nothing is received with this tuning.");
	WriteText(w, "source", v->szSourceModuleDescription);
	WriteTuning(w, szTuner);
	WriteSignal(w, szSignal);
	JsonW_String(w, "network", szNetwork);
	JsonW_Number(w, "rate", dRate, 0);
	JsonW_Int(w, "tei", fRunning ? v->nTEIErrors : 0);
	JsonW_Int(w, "continuity", fRunning ? v->nContinuityErrors : 0);
	JsonW_Int(w, "run_time", fRunning && lnStart != 0 ? max(0, Now() - FileTimeSeconds(lnStart)) : 0);
	JsonW_Int(w, "program", nProgram);
	JsonW_Int(w, "pid", nPID);
	JsonW_Bool(w, "tables", fRunning && fTables);
	JsonW_Int(w, "tables_version", nTablesVersion);
	JsonW_Object(w, "can");
	JsonW_Bool(w, "satellite", (v->dwSourceCapabilities & CAPABILITIES_POWER) != 0);
	JsonW_Bool(w, "scan", BlindScan_IsSupported() == SCAN_OK);
	JsonW_Bool(w, "positioner", Positioner_IsSupported());
	JsonW_Bool(w, "video", !v->fIPDVBMode);
	JsonW_Bool(w, "original", TRUE);
	JsonW_Bool(w, "folders", TRUE);
	JsonW_Bool(w, "positions", Positioner_IsSupported());
	JsonW_Bool(w, "keys", MD__CanSetKey());
	JsonW_Bool(w, "arc", fArc);
	JsonW_EndObject(w);
	WriteRecording(w);
	JsonW_Int(w, "streams", RemoteStream_GetCount());
	JsonW_EndObject(w);
}

/////////////////////////////////////////////////////////////////////////////
// Lists of satellites, in the thread of the connection

typedef struct tagSATELLITEFILE
{
	char szPath[MAX_PATH];
	char szName[128];
	int nOrbital;						// tenth of a degree
	BOOL fWest;
} SATELLITEFILE;

static BOOL ReadSatellite(char * szPath, SATELLITEFILE * p)
{
	int nOrbital = GetPrivateProfileInt("SATTYPE", "1", -1, szPath);

	strcpy(p->szPath, szPath);
	GetPrivateProfileString("SATTYPE", "2", "", p->szName, sizeof(p->szName), szPath);
	p->fWest = nOrbital > 1800;
	p->nOrbital = p->fWest ? 3600 - nOrbital : nOrbital;
	return nOrbital >= 0 && nOrbital <= 3600 && p->szName[0] != '\0' && strstr(p->szName, "dvb-c") == NULL;
}

static int CompareFiles(const void * p1, const void * p2)
{
	return lstrcmpi((char *)p1, (char *)p2);
}

// The files in a fixed order. Free it with free()
static char (* FindSatellites(int * pnCount))[MAX_PATH]
{
	char szFolder[MAX_PATH], szSearch[MAX_PATH + 32], (* pFiles)[MAX_PATH] = NULL;
	WIN32_FIND_DATA fd;
	HANDLE hFind;
	int nCount = 0;

	SourceHelper_GetTSReaderEXEDirectory(v->hInstance, szFolder, MAX_PATH - 32);
	sprintf(szSearch, "%s\\Satellites\\*.ini", szFolder);
	hFind = FindFirstFile(szSearch, &fd);
	if (hFind != INVALID_HANDLE_VALUE)
	{
		do
		{
			SATELLITEFILE s;
			char szPath[MAX_PATH * 2];
			void * pNew;

			if (nCount == 500 || strlen(szFolder) + strlen(fd.cFileName) + 14 > MAX_PATH)
				continue;
			sprintf(szPath, "%s\\Satellites\\%s", szFolder, fd.cFileName);
			if (!ReadSatellite(szPath, &s) || (pNew = realloc(pFiles, (nCount + 1) * MAX_PATH)) == NULL)
				continue;
			pFiles = pNew;
			strcpy(pFiles[nCount++], szPath);
		} while (FindNextFile(hFind, &fd));
		FindClose(hFind);
	}
	if (nCount > 0)
		qsort(pFiles, nCount, MAX_PATH, CompareFiles);
	*pnCount = nCount;
	return pFiles;
}

typedef BOOL (* TRANSPONDER)(void * pContext, int nFrequency, int nPolarity, int nSymbolRate, char * szName, BOOL fS2);

// Lines: 3760,V,30000,11,8,name in [ADV], that is DVB-S2, or 12140,H,27500,34 in [DVB]. Lists of other programs have 3760,V,30000,89,S2,8PSK there
// too. Not every module that takes DVB-S2 has CAPABILITIES_ADV_SATELLITE set, so both are always read. Returns their number, stops when the function returns FALSE
static int ReadTransponders(char * szPath, TRANSPONDER Function, void * pContext)
{
	static char * szSection[] = {"DVB", "ADV"};
	char * szLines = malloc(65536), * sz;
	int nCount = 0, i;

	for (i = 0; szLines != NULL && i < 2; i++)
	{
		if (GetPrivateProfileSection(szSection[i], szLines, 65536, szPath) == 0)
			continue;
		for (sz = szLines; *sz != '\0'; sz += strlen(sz) + 1)
		{
			int nFrequency, nSymbolRate, nNumber, nCommas = 0;
			char cPolarity, * szName, * p;
			BOOL fS2 = i == 1 || strstr(sz, ",S2") != NULL;

			if (sscanf(sz, "%d = %d , %c , %d", &nNumber, &nFrequency, &cPolarity, &nSymbolRate) != 4 || nNumber == 0)
				continue;
			if (nFrequency > 99999)
				nFrequency /= 1000;
			if (nSymbolRate > 99999)
				nSymbolRate /= 1000;
			for (p = sz; *p != '\0'; p++)
				nCommas += *p == ',';
			szName = strrchr(sz, ',') + 1;
			if (nCommas < 3 + i || strspn(szName, "0123456789 ") == strlen(szName) || strstr(szName, "PSK") != NULL || strstr(szName, "Turbo") != NULL)	// code rate or modulation
				szName = "";
			nCount++;
			if (Function != NULL && !Function(pContext, nFrequency, strchr("VvRr", cPolarity) != NULL ? 0 : 1, nSymbolRate, szName, fS2))
			{
				free(szLines);
				return nCount;
			}
		}
	}
	free(szLines);
	return nCount;
}

static BOOL WriteTransponder(void * pContext, int nFrequency, int nPolarity, int nSymbolRate, char * szName, BOOL fS2)
{
	JSONWRITER * w = pContext;

	JsonW_Object(w, NULL);
	JsonW_Int(w, "frequency", nFrequency);
	JsonW_String(w, "polarity", GetLetter(nPolarity));
	JsonW_Int(w, "symbol_rate", nSymbolRate);
	WriteText(w, "name", szName);
	JsonW_String(w, "standard", fS2 ? "DVB-S2" : "DVB-S");
	JsonW_EndObject(w);
	return TRUE;
}

static void Satellites(JSONWRITER * w, const JSONVALUE * pRoot)
{
	int nCount, nPosition, i;
	BOOL fPositions = Positioner_IsSupported();
	char (* pFiles)[MAX_PATH] = FindSatellites(&nCount);

	BeginReply(w, pRoot, TRUE);
	JsonW_Array(w, "satellites");
	for (i = 0; i < nCount; i++)
	{
		SATELLITEFILE s;

		ReadSatellite(pFiles[i], &s);
		JsonW_Object(w, NULL);
		JsonW_Int(w, "index", i);
		WriteText(w, "name", s.szName);
		JsonW_Number(w, "orbital", s.nOrbital / 10.0, 1);
		JsonW_Bool(w, "west", s.fWest);
		JsonW_Int(w, "count", ReadTransponders(pFiles[i], NULL, NULL));
		if (fPositions && (nPosition = SatPosition_Get((s.fWest ? 3600 - s.nOrbital : s.nOrbital) % 3600)) != -1)
			JsonW_Int(w, "position", nPosition);
		JsonW_EndObject(w);
	}
	JsonW_EndArray(w);
	JsonW_EndObject(w);
	free(pFiles);
}

static void Transponders(JSONWRITER * w, const JSONVALUE * pRoot)
{
	int nCount, nSatellite = GetInt(pRoot, "satellite", 0, 499, -1);
	char (* pFiles)[MAX_PATH] = FindSatellites(&nCount);

	if (nSatellite < 0 || nSatellite >= nCount)
		WriteError(w, pRoot, "bad_request", "There's no such satellite.");
	else
	{
		BeginReply(w, pRoot, TRUE);
		JsonW_Array(w, "transponders");
		ReadTransponders(pFiles[nSatellite], WriteTransponder, w);
		JsonW_EndArray(w);
		JsonW_EndObject(w);
	}
	free(pFiles);
}

// Whether the lists know this one as DVB-S or DVB-S2
typedef struct { int nFrequency, nPolarity, nSymbolRate, nCount[2]; } SEARCH;

static BOOL CompareTransponder(void * pContext, int nFrequency, int nPolarity, int nSymbolRate, char * szName, BOOL fS2)
{
	SEARCH * p = pContext;

	if (abs(nFrequency - p->nFrequency) > 2 || nPolarity != p->nPolarity || abs(nSymbolRate - p->nSymbolRate) > 10)
		return TRUE;
	p->nCount[fS2]++;
	return TRUE;
}

static int FindStandard(const JSONVALUE * pRoot)
{
	SEARCH s = {GetMHz(pRoot, "frequency", 0.5), GetPolarity(pRoot), GetInt(pRoot, "symbol_rate", 1, 99999, 0)};
	const char * sz = Json_GetString(pRoot, "standard", "");
	int nCount, i;
	char (* pFiles)[MAX_PATH];

	if (strcmp(sz, "DVB-S") == 0)
		return SOURCE_STANDARD_DVBS;
	if (strcmp(sz, "DVB-S2") == 0)
		return SOURCE_STANDARD_DVBS2;
	pFiles = FindSatellites(&nCount);
	// Another satellite can have the same frequency with the other standard, so all of them count
	for (i = 0; i < nCount; i++)
		ReadTransponders(pFiles[i], CompareTransponder, &s);
	free(pFiles);
	return s.nCount[0] + s.nCount[1] == 0 ? 0 : s.nCount[1] >= s.nCount[0] ? SOURCE_STANDARD_DVBS2 : SOURCE_STANDARD_DVBS;
}

/////////////////////////////////////////////////////////////////////////////
// Blindscan, in the thread of the connection

// Without the end: the arc has more to tell about it
static void BeginItem(JSONWRITER * w, SCANITEM * pItem, int nIndex)
{
	static char * szState[] = {"found", "checking", "done"};
	static char * szService[] = {"data", "tv", "radio"};
	static char * szPID[] = {"other", "video", "audio"};
	char szType[64];
	double dMinimum;
	int j, k;

	JsonW_Object(w, NULL);
	JsonW_Int(w, "index", nIndex);
	JsonW_Number(w, "frequency", pItem->nFrequency / 1000.0, 1);
	JsonW_String(w, "polarity", GetLetter(pItem->nPolarity));
	JsonW_Int(w, "symbol_rate", (pItem->dwSymbolRate + 500) / 1000);
	szType[0] = '\0';
	Tuner_FormatType(pItem->nStandard, pItem->nModulation, pItem->nCodeRate, szType);
	JsonW_String(w, "type", szType);
	JsonW_String(w, "state", szState[pItem->nState]);
	JsonW_Bool(w, "lock", pItem->fLocked);
	if (pItem->fLevel)
		JsonW_Number(w, "rf", pItem->nRF, 1);
	if (pItem->fRough)
		JsonW_Bool(w, "rough", TRUE);
	if (pItem->fSNR)
	{
		JsonW_Number(w, "snr", pItem->dSNR, 1);
		if (Tuner_GetMinimum(pItem->nStandard, pItem->nModulation, pItem->nCodeRate, &dMinimum))
			JsonW_Number(w, "margin", Tuner_GetMargin(pItem->dSNR, dMinimum, pItem->fRough), 1);
	}
	JsonW_Int(w, "rate", pItem->dwBitrate);
	WriteText(w, "network", pItem->psi.szNetwork);
	if (pItem->psi.nTransportStreamID >= 0)
		JsonW_Int(w, "tsid", pItem->psi.nTransportStreamID);
	JsonW_Array(w, "services");
	for (j = 0; j < pItem->psi.nServices; j++)
	{
		PSISERVICE * pService = &pItem->psi.pServices[j];

		JsonW_Object(w, NULL);
		JsonW_Int(w, "program", pService->nProgram);
		WriteText(w, "name", pService->szName);
		WriteText(w, "provider", pService->szProvider);
		JsonW_String(w, "kind", szService[pService->nKind]);
		JsonW_Bool(w, "scrambled", pService->fScrambled);
		JsonW_Array(w, "pids");
		for (k = 0; k < pService->nPIDs; k++)
		{
			JsonW_Object(w, NULL);
			JsonW_Int(w, "pid", pService->pid[k].nPID);
			WriteText(w, "name", pService->pid[k].szName);
			JsonW_String(w, "kind", szPID[pService->pid[k].bKind]);
			WriteText(w, "language", pService->pid[k].szLanguage);
			JsonW_EndObject(w);
		}
		JsonW_EndArray(w);
		JsonW_EndObject(w);
	}
	JsonW_EndArray(w);
}

static void WriteScan(JSONWRITER * w, SCANSTATE * p, BOOL fItems)
{
	static char * szPhase[] = {"idle", "search", "check", "done", "stopped", "failed"};
	int i;

	JsonW_Object(w, "scan");
	JsonW_Bool(w, "active", p->fActive);
	JsonW_String(w, "phase", szPhase[p->nPhase]);
	JsonW_Int(w, "percent", p->nPercent);
	WriteText(w, "message", p->szMessage);
	JsonW_Int(w, "from", p->nFrom);
	JsonW_Int(w, "to", p->nTo);
	JsonW_String(w, "polarity", GetLetter(p->nPolarity));
	JsonW_Int(w, "version", p->nVersion);
	if (fItems)
	{
		JsonW_Array(w, "items");
		for (i = 0; i < p->nItems; i++)
		{
			BeginItem(w, &p->pItems[i], i);
			JsonW_EndObject(w);
		}
		JsonW_EndArray(w);
	}
	JsonW_EndObject(w);
}

static void ScanResults(JSONWRITER * w, const JSONVALUE * pRoot)
{
	SCANSTATE * p;

	BeginReply(w, pRoot, TRUE);
	p = BlindScan_Lock();
	WriteScan(w, p, TRUE);
	BlindScan_Unlock();
	JsonW_EndObject(w);
}

/////////////////////////////////////////////////////////////////////////////
// Positioner, in the thread of the connection: the time limits don't depend on the window

static void Positioner(JSONWRITER * w, const JSONVALUE * pRoot, const char * szCommand, CONNECTION * c)
{
	static char * szCode[] = {"", "not_supported", "not_running", "busy", "bad_request", "no_location", "below_horizon", "failed"};
	static char * szMessage[] = {"", "This tuner can't control a positioner.", "The source isn't running.", "The dish is being moved by another device.", "This request isn't valid.",
		"The location of the dish hasn't been entered on the PC (File, DiSEqC Positioner).", "This satellite is below the horizon.", "The tuner didn't accept the command."};
	const char * szDirection = Json_GetString(pRoot, "direction", "");
	int nDirection = strcmp(szDirection, "east") == 0 ? DIRECTION_EAST : strcmp(szDirection, "west") == 0 ? DIRECTION_WEST : -1;
	int nPosition = GetInt(pRoot, "position", 0, 255, -1), nResult = POSITIONER_BAD_REQUEST;
	double dAngle = 0;
	WCHAR szDialog[128];

	if (strcmp(szCommand, "positioner_info") == 0)
	{
		double dLatitude, dLongitude, dLast;
		int nLast = Positioner_GetLast(&dLast);

		if (!Positioner_IsSupported())
		{
			WriteError(w, pRoot, szCode[POSITIONER_NOT_SUPPORTED], szMessage[POSITIONER_NOT_SUPPORTED]);
			return;
		}
		BeginReply(w, pRoot, TRUE);
		if (Positioner_GetLocation(&dLatitude, &dLongitude))
		{
			JsonW_Number(w, "latitude", dLatitude, 3);
			JsonW_Number(w, "longitude", dLongitude, 3);
		}
		JsonW_Int(w, "max_position", 255);
		if (nLast != LAST_NONE)
		{
			JsonW_Object(w, "last");
			JsonW_String(w, "kind", nLast == LAST_POSITION ? "position" : nLast == LAST_USALS ? "usals" : "moved");
			if (nLast == LAST_POSITION)
				JsonW_Number(w, "position", dLast, 0);
			else if (nLast == LAST_USALS)
			{
				JsonW_Number(w, "orbital", fabs(dLast), 1);
				JsonW_Bool(w, "west", dLast < 0);
			}
			JsonW_EndObject(w);
		}
		JsonW_EndObject(w);
		return;
	}
	if (strcmp(szCommand, "positioner_stop") == 0)	// whatever is going on
		nResult = Positioner_Stop(c, Json_GetBool(pRoot, "own", FALSE));
	else if (GetDialog(szDialog, 128))				// it could be the one for the positioner
	{
		WriteError(w, pRoot, "busy", "A window on the PC is waiting for an answer.");
		return;
	}
	else if (strcmp(szCommand, "positioner_goto") == 0)
		nResult = Positioner_Goto(nPosition, c);
	else if (strcmp(szCommand, "positioner_usals") == 0)
	{
		if (Json_Get(pRoot, "orbital") != NULL && Json_Get(pRoot, "west") != NULL)
			nResult = Positioner_GotoOrbital(Json_GetNumber(pRoot, "orbital", -1), Json_GetBool(pRoot, "west", FALSE), &dAngle, c);
	}
	else if (strcmp(szCommand, "positioner_assign") == 0)
	{
		// Only the PC's list changes, nothing is sent to the motor
		int nOrbital = (int)(Json_GetNumber(pRoot, "orbital", -1) * 10 + 0.5);
		BOOL fRemove = Json_Get(pRoot, "position") == NULL || Json_Get(pRoot, "position")->nType == JSON_NULL;

		if (nOrbital >= 0 && nOrbital <= 1800 && Json_Get(pRoot, "west") != NULL && (fRemove || nPosition >= 0))
			nResult = SatPosition_Set((Json_GetBool(pRoot, "west", FALSE) ? 3600 - nOrbital : nOrbital) % 3600, fRemove ? -1 : nPosition) ? POSITIONER_OK : POSITIONER_FAILED;
	}
	else if (strcmp(szCommand, "positioner_step") == 0 && nDirection != -1)
		nResult = Positioner_Step(nDirection, GetInt(pRoot, "steps", 1, 20, 1), c);
	else if (strcmp(szCommand, "positioner_hold") == 0 && nDirection != -1)
		nResult = Positioner_Hold(nDirection, c);
	else if (strcmp(szCommand, "positioner_store") == 0 && Json_GetBool(pRoot, "confirm", FALSE))
		nResult = Positioner_Store(nPosition, c);
	else if (strcmp(szCommand, "positioner_limit") == 0 && Json_GetBool(pRoot, "confirm", FALSE))
	{
		const char * szLimit = Json_GetString(pRoot, "limit", "");

		if (strcmp(szLimit, "east") == 0 || strcmp(szLimit, "west") == 0 || strcmp(szLimit, "off") == 0)
			nResult = Positioner_SetLimit(szLimit[0] == 'e' ? DIRECTION_EAST : szLimit[0] == 'w' ? DIRECTION_WEST : LIMITS_OFF, c);
	}
	if (nResult != POSITIONER_OK)
		WriteError(w, pRoot, szCode[nResult], szMessage[nResult]);
	else
	{
		BeginReply(w, pRoot, TRUE);
		if (strcmp(szCommand, "positioner_usals") == 0)
			JsonW_Number(w, "angle", dAngle, 1);
		JsonW_EndObject(w);
	}
}

/////////////////////////////////////////////////////////////////////////////
// Thread of the window

static PEITEVENT * CollectEvents(int nService, __int64 nNow, int * pnCount)	// inside csEIT. In order of time, the one that is on first
{
	static PEITEVENT pFound[MAX_EVENTS];
	PEITEVENT p;
	int nCount = 0, i;

	for (p = v->pEvents[nService & (MAX_EIT_CHANNEL_DATA - 1)]; p != NULL; p = (PEITEVENT)p->dwNextEvent)
	{
		__int64 nStart = Seconds(&p->stStartTime);
		int nDuration = p->stRunTime.wHour * 3600 + p->stRunTime.wMinute * 60 + p->stRunTime.wSecond;

		if (nStart + nDuration <= nNow)
			continue;
		for (i = nCount; i > 0 && Seconds(&pFound[i - 1]->stStartTime) > nStart; i--)
			;
		if (i == MAX_EVENTS)
			continue;
		if (nCount == MAX_EVENTS)
			nCount--;
		memmove(&pFound[i + 1], &pFound[i], (nCount - i) * sizeof(PEITEVENT));
		pFound[i] = p;
		nCount++;
	}
	*pnCount = nCount;
	return pFound;
}

static void WriteEvent(JSONWRITER * w, char * szName, PEITEVENT p, int nText)
{
	char * szText = LocalAlloc(LMEM_FIXED, nText + 1);

	JsonW_Object(w, szName);
	JsonW_String(w, "title", Text_UTF8(p->szEventName, p->nNameCharSet));
	JsonW_Int(w, "start", Seconds(&p->stStartTime));
	JsonW_Int(w, "duration", p->stRunTime.wHour * 3600 + p->stRunTime.wMinute * 60 + p->stRunTime.wSecond);
	if (szText != NULL)
	{
		szText[0] = '\0';
		if (p->szShortEventDescription != NULL)
			Text_Copy(szText, nText, Text_UTF8(p->szShortEventDescription, p->nShortCharSet));
		if (p->szLongEventDescription != NULL && (int)strlen(szText) < nText - 100)
		{
			if (szText[0] != '\0')
				strcat(szText, "\n");
			Text_Copy(szText + strlen(szText), nText - (int)strlen(szText), Text_UTF8(p->szLongEventDescription, p->nLongCharSet));
		}
		JsonW_String(w, "text", szText);
		LocalFree(szText);
	}
	JsonW_EndObject(w);
}

// Of the stream, not of the small picture that is shown
static BOOL GetVideoSize(PESLIST pES, int * pnWidth, int * pnHeight)
{
	void * p = pES->pParsedData;

	if (p == NULL)
		return FALSE;
	switch (pES->nParseType)
	{
	case PARSE_ES_TYPE_MPEG2_VIDEO:
		*pnWidth = ((PPARSEDMPEGVIDEO)p)->horizontal_size_value;
		*pnHeight = ((PPARSEDMPEGVIDEO)p)->vertical_size_value;
		break;
	case PARSE_ES_TYPE_H264_VIDEO:
		*pnWidth = ((PPARSEDH264VIDEO)p)->horizontal_size_value;
		*pnHeight = ((PPARSEDH264VIDEO)p)->vertical_size_value;
		break;
	case PARSE_ES_TYPE_H265_VIDEO:
		*pnWidth = ((PPARSEDH265VIDEO)p)->horizontal_size_value;
		*pnHeight = ((PPARSEDH265VIDEO)p)->vertical_size_value;
		break;
	case PARSE_ES_TYPE_MPEG4_VIDEO:
		*pnWidth = ((PPARSEDMPEG4VIDEO)p)->horizontal_size_value;
		*pnHeight = ((PPARSEDMPEG4VIDEO)p)->vertical_size_value;
		break;
	case PARSE_ES_TYPE_VC1_VIDEO:
		*pnWidth = ((PPARSEDVC1VIDEO)p)->horizontal_size_value;
		*pnHeight = ((PPARSEDVC1VIDEO)p)->vertical_size_value;
		break;
	default:
		return FALSE;
	}
	return *pnWidth > 0 && *pnHeight > 0;
}

// Width by height of the picture on the screen, 0 when it isn't known
static double GetPictureShape(PESLIST pES)
{
	static const BYTE bSAR[][2] = {{1, 1}, {1, 1}, {12, 11}, {10, 11}, {16, 11}, {40, 33}, {24, 11}, {20, 11}, {32, 11}, {80, 33}, {18, 11}, {15, 11}, {64, 33}, {160, 99}, {4, 3}, {3, 2}, {2, 1}};
	int nWidth, nHeight, nSAR = 1, nSARWidth = 0, nSARHeight = 0;
	double dShape;

	if (!GetVideoSize(pES, &nWidth, &nHeight))
		return 0;
	dShape = (double)nWidth / nHeight;
	if (pES->nParseType == PARSE_ES_TYPE_MPEG2_VIDEO)
	{
		int nAspect = ((PPARSEDMPEGVIDEO)pES->pParsedData)->aspect_ratio_information;

		dShape = nAspect == 2 ? 4.0 / 3 : nAspect == 3 ? 16.0 / 9 : nAspect == 4 ? 2.21 : dShape;
	}
	else if (pES->nParseType == PARSE_ES_TYPE_H264_VIDEO)
	{
		PPARSEDH264VIDEO p = pES->pParsedData;

		nSAR = p->aspect_ratio_idc;
		nSARWidth = p->sar_width;
		nSARHeight = p->sar_height;
	}
	else if (pES->nParseType == PARSE_ES_TYPE_H265_VIDEO)
	{
		PPARSEDH265VIDEO p = pES->pParsedData;

		nSAR = p->aspect_ratio_idc;
		nSARWidth = p->sar_width;
		nSARHeight = p->sar_height;
	}
	if (nSAR == 255 && nSARWidth > 0 && nSARHeight > 0)
		dShape = dShape * nSARWidth / nSARHeight;
	else if (nSAR > 1 && nSAR < (int)(sizeof(bSAR) / sizeof(bSAR[0])))
		dShape = dShape * bSAR[nSAR][0] / bSAR[nSAR][1];
	return dShape >= 0.4 && dShape <= 4 ? dShape : 0;
}

static int GetServiceType(PEITCHANNELDATA pChannel)
{
	int i;

	if (pChannel == NULL)
		return 0;
	for (i = 0; i < MAX_SDT_EXTRA_DESCRIPTORS && !pChannel->fATSC; i++)
	{
		if (pChannel->pExtraDescriptors[i] != NULL && pChannel->pExtraDescriptors[i][0] == 0x48 && pChannel->pExtraDescriptors[i][1] > 0)
			return pChannel->pExtraDescriptors[i][2];
	}
	return pChannel->nServiceType;
}

// The name under which the CCW plugin keeps the key, see the selection of a program in TSReader.c
static void GetKeyName(char * szName, int nLength, int nProgram)
{
	sprintf(szName, "Ch.%d", nProgram);
	if (v->pChannelData[nProgram] != NULL)
		Text_Copy(szName, nLength, Text_ShortNameANSI(nProgram));
}

// What changes all the time only with fAll
static void WritePrograms(JSONWRITER * w, BOOL fAll)
{
	int i, j, nEvents;

	JsonW_Array(w, "programs");
	for (i = 0; i < MAX_PAT_ENTRIES && v->pat.pmt[i].nPMTPID != 0 && v->fRunning && !v->fStopping && !v->fIPDVBMode; i++)
	{
		PPMT pPMT = &v->pat.pmt[i];
		PEITCHANNELDATA pChannel = v->pChannelData[pPMT->nProgramNumber & (MAX_EIT_CHANNEL_DATA - 1)];
		PEITEVENT * pEvents;
		__int64 nNow = Now();
		char szKeyName[256];

		if (pPMT->nProgramNumber == 0)	// the NIT
			continue;
		JsonW_Object(w, NULL);
		JsonW_Int(w, "program", pPMT->nProgramNumber);
		JsonW_String(w, "name", Text_ShortName(pPMT->nProgramNumber));
		JsonW_String(w, "provider", pChannel != NULL && !pChannel->fATSC ? Text_LongName(pPMT->nProgramNumber) : "");
		JsonW_Int(w, "pmt_pid", pPMT->nPMTPID);
		JsonW_Int(w, "pcr_pid", pPMT->nPCRPID);
		JsonW_Bool(w, "scrambled", IsProgramScrambled(i));
		GetKeyName(szKeyName, sizeof(szKeyName), pPMT->nProgramNumber);
		if (MD__HasKey(szKeyName))		// with a wrong one it isn't scrambled any more, but it has to stay possible to change it
			JsonW_Bool(w, "key", TRUE);
		JsonW_Int(w, "service_type", GetServiceType(pChannel));
		EnterCriticalSection(&v->csEIT);
		pEvents = CollectEvents(pPMT->nProgramNumber, nNow, &nEvents);
		if (nEvents > 0 && Seconds(&pEvents[0]->stStartTime) <= nNow)
		{
			WriteEvent(w, "now", pEvents[0], 1000);
			pEvents++;
			nEvents--;
		}
		if (nEvents > 0)
			WriteEvent(w, "next", pEvents[0], 1000);
		LeaveCriticalSection(&v->csEIT);
		JsonW_Array(w, "pids");
		for (j = 0; j < MAX_ESLIST_ENTRIES && pPMT->es[j].nESPID != 0; j++)
		{
			char szType[128] = {0}, szDetail[32] = {0}, szLanguage[16] = {0};
			int nPID = pPMT->es[j].nESPID & 0x1fff, nWidth, nHeight;

			DecodeStreamType(pPMT->es[j].nStreamType, szType, i, j);
			GetLanguageFromDescriptor(szLanguage, i, j);
			if (GetVideoSize(&pPMT->es[j], &nWidth, &nHeight))
				sprintf(szDetail, "%dx%d", nWidth, nHeight);
			JsonW_Object(w, NULL);
			JsonW_Int(w, "pid", nPID);
			JsonW_Int(w, "type", pPMT->es[j].nStreamType);
			WriteText(w, "name", szType);
			JsonW_String(w, "kind", strstr(szType, "Video") != NULL ? "video" : strstr(szType, "Audio") != NULL || strstr(szType, "dAudio") != NULL ? "audio" : "other");
			JsonW_String(w, "detail", szDetail);
			if (fAll)
			{
				double dRate;

				EnterCriticalSection(&v->ss.csPIDCounter);
				dRate = v->lnPIDRateSamples[nPID] > 0 ? v->dPIDRate[nPID] / v->lnPIDRateSamples[nPID] * 8.0 : 0;
				LeaveCriticalSection(&v->ss.csPIDCounter);
				if (dRate > 0 && dRate < 1e9)
					JsonW_Number(w, "rate", dRate, 0);
			}
			WriteText(w, "language", szLanguage);
			JsonW_Bool(w, "scrambled", v->fPIDScrambled[nPID]);
			JsonW_EndObject(w);
		}
		JsonW_EndArray(w);
		JsonW_EndObject(w);
	}
	JsonW_EndArray(w);
}

static int FindProgram(int nProgram)
{
	int i;

	for (i = 0; i < MAX_PAT_ENTRIES && v->pat.pmt[i].nPMTPID != 0; i++)
	{
		if (v->pat.pmt[i].nProgramNumber == nProgram && nProgram != 0)
			return v->fRunning && !v->fStopping && !v->fIPDVBMode ? i : -1;
	}
	return -1;
}

static int FindPID(int nPMTIndex, int nPID)
{
	int i;

	for (i = 0; i < MAX_ESLIST_ENTRIES && v->pat.pmt[nPMTIndex].es[i].nESPID != 0; i++)
	{
		if (v->pat.pmt[nPMTIndex].es[i].nESPID == nPID)
			return i;
	}
	return -1;
}

typedef struct { BYTE * pData; int nLength, nAllocated; } JPEG;

static void AddJPEG(void * pContext, void * pData, int nLength)
{
	JPEG * p = pContext;

	if (p->nLength + nLength > p->nAllocated)
	{
		int nNew = (p->nLength + nLength) * 2;
		BYTE * pNew = realloc(p->pData, nNew);

		if (pNew == NULL)
			return;
		p->pData = pNew;
		p->nAllocated = nNew;
	}
	memcpy(p->pData + p->nLength, pData, nLength);
	p->nLength += nLength;
}

static void Thumbnail(JSONWRITER * w, const JSONVALUE * pRoot)
{
	int nPMT = FindProgram(GetInt(pRoot, "program", 1, 65535, 0)), nPID = GetInt(pRoot, "pid", 0, 8191, 0), nWidth = GetInt(pRoot, "width", 16, 1280, 320);
	int nES = -1, nHeight = 0, x, y, i;
	double dShape;
	BYTE * pSmall = NULL;
	JPEG jpeg = {0};

	if (nPID < 0 || nWidth < 16)
	{
		WriteError(w, pRoot, "bad_request", "This request isn't valid.");
		return;
	}
	EnterCriticalSection(&v->csThumbnails);
	if (nPMT >= 0)
	{
		if (nPID != 0)
			nES = FindPID(nPMT, nPID);
		for (i = 0; i < MAX_ESLIST_ENTRIES && v->pat.pmt[nPMT].es[i].nESPID != 0 && nES == -1; i++)
		{
			if (v->pat.pmt[nPMT].es[i].pRGBVideoFrame != NULL)
				nES = i;
		}
	}
	if (nES != -1 && v->pat.pmt[nPMT].es[nES].pRGBVideoFrame != NULL && v->pat.pmt[nPMT].es[nES].nVideoWidth > 0 && v->pat.pmt[nPMT].es[nES].nVideoHeight > 0)
	{
		int nFullWidth = v->pat.pmt[nPMT].es[nES].nVideoWidth, nFullHeight = v->pat.pmt[nPMT].es[nES].nVideoHeight;
		BYTE * pFull = v->pat.pmt[nPMT].es[nES].pRGBVideoFrame;

		nWidth = min(nWidth, nFullWidth);
		// The thumbnails of the program all have the same size
		dShape = GetPictureShape(&v->pat.pmt[nPMT].es[nES]);
		nHeight = max(1, dShape > 0 ? (int)(nWidth / dShape + 0.5) : MulDiv(nFullHeight, nWidth, nFullWidth));
		pSmall = malloc(nWidth * nHeight * 3);
		for (y = 0; y < nHeight && pSmall != NULL; y++)
		{
			// The mean of up to 4 x 4 pixels for each new one
			int y0 = MulDiv(y, nFullHeight, nHeight), y1 = max(y0 + 1, MulDiv(y + 1, nFullHeight, nHeight));

			y1 = min(y1, nFullHeight);
			y0 = min(y0, y1 - 1);
			for (x = 0; x < nWidth; x++)
			{
				int x0 = x * nFullWidth / nWidth, x1 = max(x0 + 1, (x + 1) * nFullWidth / nWidth), nSum[3] = {0}, n = 0, sx, sy;
				int nStepX = max(1, (x1 - x0) / 4), nStepY = max(1, (y1 - y0) / 4);

				for (sy = y0; sy < y1; sy += nStepY)
				{
					for (sx = x0; sx < x1; sx += nStepX, n++)
					{
						BYTE * p = pFull + (sy * nFullWidth + sx) * 3;

						nSum[0] += p[0];
						nSum[1] += p[1];
						nSum[2] += p[2];
					}
				}
				for (i = 0; i < 3; i++)
					pSmall[(y * nWidth + x) * 3 + i] = (BYTE)(nSum[i] / n);
			}
		}
	}
	LeaveCriticalSection(&v->csThumbnails);
	if (pSmall != NULL)
		stbi_write_jpg_to_func(AddJPEG, &jpeg, nWidth, nHeight, 3, pSmall, 75);
	free(pSmall);
	if (jpeg.nLength == 0)
		WriteError(w, pRoot, "not_available", "There's no picture yet.");
	else
	{
		BeginReply(w, pRoot, TRUE);
		JsonW_Base64(w, "jpeg", jpeg.pData, jpeg.nLength);
		JsonW_Int(w, "width", nWidth);
		JsonW_Int(w, "height", nHeight);
		JsonW_EndObject(w);
	}
	free(jpeg.pData);
}

static BOOL SelectProgram(int nPMT, int nPID)
{
	HTREEITEM hItem = v->pat.pmt[nPMT].hPMTTreeItem;

	if (nPID != 0)
	{
		int nES = FindPID(nPMT, nPID);

		hItem = nES == -1 ? NULL : v->pat.pmt[nPMT].es[nES].hESTreeItem;
	}
	if (hItem == NULL)
		return FALSE;
	TreeView_SelectItem(GetDlgItem(v->hDlgSIParser, IDC_SI_TREE), hItem);
	return TRUE;
}

static void ScanError(JSONWRITER * w, const JSONVALUE * pRoot, int nError)
{
	static char * szCode[] = {"", "not_supported", "not_running", "busy", "recording", "bad_request", "bad_request", "failed", "not_supported", "busy"};

	if (nError == SCAN_OK)
		WriteOK(w, pRoot);
	else
		WriteError(w, pRoot, szCode[nError], BlindScan_ErrorText(nError));
}

/////////////////////////////////////////////////////////////////////////////
// Blindscan the Belt. Everything in the thread of the window, only the event isn't

static void WriteOrbital(JSONWRITER * w, int nOrbital)
{
	JsonW_Number(w, "orbital", (nOrbital > 1800 ? 3600 - nOrbital : nOrbital) / 10.0, 1);
	JsonW_Bool(w, "west", nOrbital > 1800);
}

static int GetOrbital(const JSONVALUE * p)	// -1: wrong
{
	int n = (int)(Json_GetNumber(p, "orbital", -1) * 10 + 0.5);

	return n < 0 || n > 1800 || Json_Get(p, "west") == NULL ? -1 : (Json_GetBool(p, "west", FALSE) ? 3600 - n : n) % 3600;
}

static const char * GetArcLetter(int nPolarity)
{
	return nPolarity == SCAN_NONE ? "none" : GetLetter(nPolarity);
}

static void WriteArcTuner(JSONWRITER * w, const char * szProfile, int nPolarity, int nFrom, int nTo, BOOL fMotor)
{
	JsonW_Object(w, NULL);
	WriteText(w, "name", szProfile[0] != '\0' ? (char *)szProfile : "Default");
	JsonW_String(w, "polarity", GetArcLetter(nPolarity));
	JsonW_Int(w, "from", nFrom);
	JsonW_Int(w, "to", nTo);
	JsonW_Bool(w, "motor", fMotor);
	JsonW_EndObject(w);
}

static void ArcInfo(JSONWRITER * w, const JSONVALUE * pRoot)
{
	ARCSETTINGS s;
	ARCSATELLITE * p;
	int i, j, nCount, nFrom, nTo;

	ArcScan_SaveWindow();
	ArcScan_GetSettings(&s);
	BlindScan_GetRange(&nFrom, &nTo);
	if (s.nFrom > 0)
		nFrom = s.nFrom;
	if (s.nTo > 0)
		nTo = s.nTo;
	if (s.nPolarity == -1)
		s.nPolarity = SCAN_BOTH;
	BeginReply(w, pRoot, TRUE);
	JsonW_Int(w, "from", nFrom);
	JsonW_Int(w, "to", nTo);
	JsonW_String(w, "polarity", GetArcLetter(s.nPolarity));
	JsonW_Bool(w, "peak", s.fPeak);
	JsonW_Number(w, "speed", s.nSpeed / 10.0, 1);
	JsonW_Array(w, "tuners");
	WriteArcTuner(w, v->szProfileName, s.nPolarity, nFrom, nTo, s.nMotor == 0);
	for (i = 0; i < s.nTuners; i++)
		WriteArcTuner(w, s.tuner[i].szProfile, s.tuner[i].nPolarity, s.tuner[i].nFrom, s.tuner[i].nTo, s.nMotor == i + 1);
	JsonW_EndArray(w);
	JsonW_Array(w, "satellites");
	p = ArcScan_GetSatellites(&s, &nCount);
	for (i = 0; p != NULL && i < nCount; i++)
	{
		JsonW_Object(w, NULL);
		WriteOrbital(w, p[i].nOrbital);
		WriteText(w, "name", p[i].szName);
		JsonW_Int(w, "position", p[i].nPosition);
		JsonW_Bool(w, "wanted", ArcScan_IsWanted(&s, p[i].nOrbital));
		JsonW_Array(w, "skip");
		for (j = 0; j <= s.nTuners; j++)
			if (ArcScan_IsSkipped(&s, j, p[i].nOrbital))
				JsonW_Int(w, NULL, j);
		JsonW_EndArray(w);
		JsonW_EndObject(w);
	}
	free(p);
	JsonW_EndArray(w);
	JsonW_EndObject(w);
}

// Only what is there changes
static void ArcSet(JSONWRITER * w, const JSONVALUE * pRoot)
{
	const JSONVALUE * pList = Json_Get(pRoot, "satellites"), * p;
	const char * szPolarity = Json_GetString(pRoot, "polarity", "");
	int nPolarity = strcmp(szPolarity, "none") == 0 ? SCAN_NONE : GetPolarity(pRoot);
	int nFrom = GetMHz(pRoot, "from", 0), nTo = GetMHz(pRoot, "to", 0.999), nOldFrom, nOldTo, nSpeed, i, nCount;
	ARCSATELLITE * pSatellites;
	ARCSETTINGS s;

	if (ArcScan_IsRunning())
	{
		WriteError(w, pRoot, "busy", "The scan is still running.");
		return;
	}
	ArcScan_SaveWindow();
	ArcScan_GetSettings(&s);
	BlindScan_GetRange(&nOldFrom, &nOldTo);
	nFrom = nFrom == 0 ? (s.nFrom > 0 ? s.nFrom : nOldFrom) : nFrom;
	nTo = nTo == 0 ? (s.nTo > 0 ? s.nTo : nOldTo) : nTo;
	nSpeed = (int)(Json_GetNumber(pRoot, "speed", s.nSpeed / 10.0) * 10 + 0.5);
	if (nPolarity == -1 || nFrom < 0 || nTo < 0 || (nTo > 0 && nFrom >= nTo) || nSpeed < 1 || nSpeed > 200)
	{
		WriteError(w, pRoot, "bad_request", "This request isn't valid.");
		return;
	}
	if (nPolarity != -2)
		s.nPolarity = nPolarity;
	else if (s.nPolarity == -1)
		s.nPolarity = SCAN_BOTH;
	if (nFrom > 0)
		s.nFrom = nFrom;
	if (nTo > 0)
		s.nTo = nTo;
	s.nSpeed = nSpeed;
	s.fPeak = Json_GetBool(pRoot, "peak", s.fPeak);
	pSatellites = ArcScan_GetSatellites(&s, &nCount);
	if (pSatellites == NULL)
	{
		WriteError(w, pRoot, "failed", "There's not enough memory.");
		return;
	}
	for (p = pList != NULL && pList->nType == JSON_ARRAY ? pList->u.pFirst : NULL; p != NULL; p = p->pNext)
	{
		const JSONVALUE * pSkip = Json_Get(p, "skip"), * q;
		int nOrbital = GetOrbital(p);

		for (i = 0; i < nCount && pSatellites[i].nOrbital != nOrbital; i++)
			;
		if (i == nCount)
			continue;					// its position has been removed meanwhile
		if (Json_Get(p, "wanted") != NULL)
			pSatellites[i].nState = Json_GetBool(p, "wanted", TRUE) ? 1 : 2;	// for the list below
		if (pSkip == NULL || pSkip->nType != JSON_ARRAY)
			continue;
		for (i = 0; i <= s.nTuners; i++)
		{
			for (q = pSkip->u.pFirst; q != NULL && !(q->nType == JSON_NUMBER && q->u.dValue == i); q = q->pNext)
				;
			ArcScan_SetSkipped(&s, i, nOrbital, q != NULL);
		}
	}
	// The same list that the window makes
	{
		char szList[sizeof(s.szSatellites)] = "";

		for (i = 0; i < nCount && strlen(szList) < sizeof(szList) - 8; i++)
			if (pSatellites[i].nState == 1 || (pSatellites[i].nState == 0 && ArcScan_IsWanted(&s, pSatellites[i].nOrbital)))
				sprintf(szList + strlen(szList), "%s%04d", szList[0] != '\0' ? "," : "", pSatellites[i].nOrbital);
		strcpy(s.szSatellites, szList);
		s.fSatellites = TRUE;
	}
	free(pSatellites);
	ArcScan_SaveSettings(&s);
	ArcScan_SettingsChanged();
	ArcInfo(w, pRoot);
}

// Also in the thread of a connection. Within ArcScan_Lock()
static void WriteArcState(JSONWRITER * w, ARCSTATE * p)
{
	char szText[400];
	int nPercent;

	ArcScan_GetStatus(szText, sizeof(szText), &nPercent);
	JsonW_Bool(w, "active", ArcScan_IsRunning());
	JsonW_Bool(w, "moving", ArcScan_IsRunning() && ArcScan_IsMoving());
	JsonW_Int(w, "percent", nPercent);
	WriteText(w, "message", szText);
	JsonW_Int(w, "waiting", ArcScan_GetWaiting());
	JsonW_Int(w, "run", p->nRun);
	JsonW_Int(w, "version", p->nVersion);
}

// The satellites, and the transponders of one of them: all together could be too long for an answer
static void ArcResults(JSONWRITER * w, const JSONVALUE * pRoot)
{
	static char * szState[] = {"waiting", "running", "done", "stopped", "failed"};
	static char * szPicture[] = {"waiting", "there", "none"};
	int nSatellite = GetInt(pRoot, "satellite", 0, 100000, -1), nRun = GetInt(pRoot, "run", 0, 0x7fffffff, 0), i, j;
	ARCSTATE * p = ArcScan_Lock();

	if (nSatellite != -1 && (nSatellite >= p->nSatellites || nRun != p->nRun))
	{
		ArcScan_Unlock();
		WriteError(w, pRoot, "not_available", "There are new results meanwhile.");
		return;
	}
	BeginReply(w, pRoot, TRUE);
	if (nSatellite == -1)
	{
		JsonW_Object(w, "arc");
		WriteArcState(w, p);
		JsonW_Array(w, "satellites");
		for (i = 0; i < p->nSatellites; i++)
		{
			ARCSATELLITE * pSatellite = &p->pSatellites[i];
			int nItems = 0, nLocked = 0, nPictures = 0;

			for (j = 0; j < p->nItems; j++)
			{
				ARCITEM * pItem = p->ppItems[j];
				int k;

				if (pItem->nSatellite != i || pItem->fHidden)
					continue;
				nItems++;
				nLocked += pItem->item.fLocked != 0;
				for (k = 0; k < pItem->nPictures; k++)
					nPictures += pItem->picture[k].nState != ARC_PICTURE_WAITING;
			}
			JsonW_Object(w, NULL);
			WriteOrbital(w, pSatellite->nOrbital);
			WriteText(w, "name", pSatellite->szName);
			JsonW_String(w, "state", szState[pSatellite->nState]);
			WriteText(w, "error", pSatellite->szError);
			WriteText(w, "peak", pSatellite->szPeak);
			JsonW_Int(w, "count", nItems);
			JsonW_Int(w, "locked", nLocked);
			JsonW_Int(w, "ignored", pSatellite->nSkipped);
			JsonW_Int(w, "version", (__int64)pSatellite->nVersion * 10000 + min(nPictures, 9999));
			JsonW_EndObject(w);
		}
		JsonW_EndArray(w);
		JsonW_EndObject(w);
	}
	else
	{
		JsonW_Array(w, "items");
		for (i = 0; i < p->nItems; i++)
		{
			ARCITEM * pItem = p->ppItems[i];

			if (pItem->nSatellite != nSatellite || pItem->fHidden)
				continue;
			BeginItem(w, &pItem->item, i);
			WriteText(w, "tuner", pItem->nTuner == 0 ? "" : ArcScan_GetProfileOf(pItem->nTuner)[0] != '\0' ? (char *)ArcScan_GetProfileOf(pItem->nTuner) : "Default");
			JsonW_Int(w, "grab", pItem->nGrab);
			JsonW_Array(w, "pictures");
			for (j = 0; j < pItem->nPictures; j++)
			{
				JsonW_Object(w, NULL);
				JsonW_Int(w, "program", pItem->picture[j].nProgram);
				JsonW_Int(w, "pid", pItem->picture[j].nPID);
				WriteText(w, "name", pItem->picture[j].szName);
				JsonW_String(w, "state", szPicture[pItem->picture[j].nState]);
				JsonW_EndObject(w);
			}
			JsonW_EndArray(w);
			JsonW_EndObject(w);
		}
		JsonW_EndArray(w);
	}
	ArcScan_Unlock();
	JsonW_EndObject(w);
}

// -1: it isn't in the results any more, the error has been written
static int GetArcItem(JSONWRITER * w, const JSONVALUE * pRoot)
{
	int nItem = GetInt(pRoot, "item", 0, 1000000, -1), nRun = GetInt(pRoot, "run", 0, 0x7fffffff, 0);
	ARCSTATE * p = ArcScan_Lock();

	if (nItem < 0 || nItem >= p->nItems || nRun != p->nRun)
		nItem = -1;
	ArcScan_Unlock();
	if (nItem == -1)
		WriteError(w, pRoot, "not_available", "There are new results meanwhile.");
	return nItem;
}

static void ArcPicture(JSONWRITER * w, const JSONVALUE * pRoot)
{
	int nItem = GetArcItem(w, pRoot), nPicture = GetInt(pRoot, "picture", 0, ARC_MAX_PICTURES - 1, 0), nWidth = 0, nHeight = 0;
	BYTE * pRGB = NULL;
	JPEG jpeg = {0};
	ARCSTATE * p;

	if (nItem == -1)
		return;
	p = ArcScan_Lock();
	if (nPicture >= 0 && nPicture < p->ppItems[nItem]->nPictures && p->ppItems[nItem]->picture[nPicture].pRGB != NULL)
	{
		ARCPICTURE * q = &p->ppItems[nItem]->picture[nPicture];

		pRGB = malloc(q->nWidth * q->nHeight * 3);
		if (pRGB != NULL)
			memcpy(pRGB, q->pRGB, q->nWidth * q->nHeight * 3);
		nWidth = q->nWidth;
		nHeight = q->nHeight;
	}
	ArcScan_Unlock();
	if (pRGB != NULL)
		stbi_write_jpg_to_func(AddJPEG, &jpeg, nWidth, nHeight, 3, pRGB, 80);
	free(pRGB);
	if (jpeg.nLength == 0)
		WriteError(w, pRoot, "not_available", "There's no picture.");
	else
	{
		BeginReply(w, pRoot, TRUE);
		JsonW_Base64(w, "jpeg", jpeg.pData, jpeg.nLength);
		JsonW_Int(w, "width", nWidth);
		JsonW_Int(w, "height", nHeight);
		JsonW_EndObject(w);
	}
	free(jpeg.pData);
}

static void ArcIgnored(JSONWRITER * w, const JSONVALUE * pRoot)
{
	ARCIGNORED * p;
	int i, nCount;

	p = ArcScan_GetIgnored(&nCount);
	BeginReply(w, pRoot, TRUE);
	JsonW_Array(w, "ignored");
	for (i = 0; i < nCount; i++)
	{
		JsonW_Object(w, NULL);
		WriteOrbital(w, p[i].nOrbital);
		JsonW_Number(w, "frequency", p[i].nFrequency / 1000.0, 3);
		JsonW_String(w, "polarity", GetLetter(p[i].nPolarity));
		JsonW_Int(w, "symbol_rate", p[i].nSymbolRate);
		WriteText(w, "name", p[i].szName);
		JsonW_EndObject(w);
	}
	JsonW_EndArray(w);
	JsonW_EndObject(w);
	free(p);
}

static void ArcUnignore(JSONWRITER * w, const JSONVALUE * pRoot)
{
	ARCIGNORED one = {0};

	one.nOrbital = GetOrbital(pRoot);
	one.nFrequency = (int)(Json_GetNumber(pRoot, "frequency", 0) * 1000 + 0.5);
	one.nPolarity = GetPolarity(pRoot);
	one.nSymbolRate = GetInt(pRoot, "symbol_rate", 1, 1000000, 0);
	if (one.nOrbital == -1 || one.nFrequency <= 0 || one.nSymbolRate <= 0 || (one.nPolarity != SCAN_VERTICAL && one.nPolarity != SCAN_HORIZONTAL))
	{
		WriteError(w, pRoot, "bad_request", "This request isn't valid.");
		return;
	}
	ArcScan_DontIgnore(&one);
	WriteOK(w, pRoot);
}

static void ArcError(JSONWRITER * w, const JSONVALUE * pRoot, int nError)
{
	if (nError == ARC_NOTHING_CHOSEN)
		WriteError(w, pRoot, "bad_request", "Choose at least one satellite and a tuner that scans it.");
	else if (nError == SCAN_NOT_SUPPORTED)
		WriteError(w, pRoot, "not_supported", "This only works with a DVB-S tuner that can send DiSEqC commands to a motor.");
	else
		ScanError(w, pRoot, nError);
}

// The program of the item is selected when it's one of this tuner. Another one is shown by the TSReader with the profile that comes back
static void ArcTune(JSONWRITER * w, const JSONVALUE * pRoot, BOOL fForce)
{
	int nItem = GetArcItem(w, pRoot), nResult, nWay;
	char szProfile[MAX_PATH] = "";
	BOOL fOther;
	ARCSTATE * p;

	if (nItem == -1)
		return;
	nWay = ArcScan_GetWay(nItem);
	p = ArcScan_Lock();
	fOther = p->ppItems[nItem]->nTuner > 0;
	if (fOther)
		lstrcpyn(szProfile, ArcScan_GetProfileOf(p->ppItems[nItem]->nTuner), sizeof(szProfile));
	ArcScan_Unlock();
	Retune_SetQuiet(TRUE);
	nResult = ArcScan_Tune(nItem, fForce);
	if (nResult == ARC_TUNE_OTHER)
		nResult = ArcScan_TuneOther(nItem, fForce, szProfile);
	if (nResult != SCAN_OK)
	{
		ArcError(w, pRoot, nResult);
		return;
	}
	if (!fOther)
	{
		wanted.fNewMux = FALSE;
		wanted.nProgram = max(0, GetInt(pRoot, "program", 1, 65535, 0));
		wanted.nPID = max(0, GetInt(pRoot, "pid", 0, 8191, 0));
		wanted.dwSince = GetTickCount() + nWay * 1000;
		if (wanted.nProgram != 0)
			nLastProgram = wanted.nProgram;
	}
	BeginReply(w, pRoot, TRUE);
	JsonW_Int(w, "way", nWay);
	if (fOther)
		WriteText(w, "profile", szProfile[0] != '\0' ? szProfile : "Default");
	JsonW_EndObject(w);
}

static void Tune(JSONWRITER * w, REQUEST * r)
{
	const JSONVALUE * pRoot = r->pRoot;
	int nFrequency = GetMHz(pRoot, "frequency", 0.5), nSymbolRate = GetInt(pRoot, "symbol_rate", 100, 100000, 0);
	int nInput = GetInt(pRoot, "input", 0, MAX_SWITCH_PARAMETERS, v->ss.nDiSEqCInput), nPolarity = GetPolarity(pRoot);

	if (!(v->dwSourceCapabilities & CAPABILITIES_POWER))
	{
		WriteError(w, pRoot, "not_supported", "Only satellite tuners can be tuned from here.");
		return;
	}
	if (nFrequency < 900 || nSymbolRate < 100 || nInput < 0 || (nPolarity != SCAN_VERTICAL && nPolarity != SCAN_HORIZONTAL))
	{
		WriteError(w, pRoot, "bad_request", "This isn't a valid transponder.");
		return;
	}
	Retune_SetQuiet(TRUE);
	Retune(nFrequency, nPolarity, nSymbolRate, nInput, RETUNE_AUTO_LNB, 0, 0, r->nStandard);
	WriteOK(w, pRoot);
}

// The recorder only takes names in the code page of Windows. FALSE if there are other characters
static BOOL FromUTF8(char * szOutput, int nSize, const char * szText)
{
	WCHAR szWide[MAX_PATH];
	BOOL fWrong = FALSE;

	szOutput[0] = '\0';
	return MultiByteToWideChar(CP_UTF8, 0, szText, -1, szWide, MAX_PATH) > 0 && WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, szWide, -1, szOutput, nSize, NULL, &fWrong) > 0 && !fWrong;
}

static int __cdecl CompareNames(const void * p1, const void * p2)
{
	return lstrcmpi(*(char **)p1, *(char **)p2);
}

// The folders in a folder of the PC, for the choice of where to record. "path" missing: where recordings go now, "": the drives. In the
// thread of the connection, a disk may have to start first
static void Folders(JSONWRITER * w, const JSONVALUE * pRoot)
{
	const char * szWanted = Json_GetString(pRoot, "path", NULL);
	char szPath[MAX_PATH], szSearch[MAX_PATH + 4], * szNames[1000], * sz;
	ULARGE_INTEGER lnFree;
	WIN32_FIND_DATA fd;
	HANDLE hFind;
	int nNames = 0, i;

	SetThreadErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX, NULL);
	if (szWanted != NULL && szWanted[0] == '\0')
	{
		DWORD dwDrives = GetLogicalDrives();

		BeginReply(w, pRoot, TRUE);
		JsonW_String(w, "path", "");
		JsonW_Array(w, "folders");
		for (i = 0; i < 26; i++)
		{
			char szDrive[4] = {(char)('A' + i), ':', '\\', '\0'}, szLabel[MAX_PATH] = {0};
			UINT nType = dwDrives & 1 << i ? GetDriveType(szDrive) : DRIVE_NO_ROOT_DIR;

			if (nType != DRIVE_FIXED && nType != DRIVE_REMOVABLE && nType != DRIVE_REMOTE && nType != DRIVE_RAMDISK)
				continue;
			if (!GetVolumeInformation(szDrive, szLabel, sizeof(szLabel), NULL, NULL, NULL, NULL, 0))
				continue;				// no disk in it
			JsonW_Object(w, NULL);
			JsonW_String(w, "name", szDrive);
			WriteText(w, "label", szLabel);
			JsonW_EndObject(w);
		}
		JsonW_EndArray(w);
		JsonW_EndObject(w);
		return;
	}
	if (szWanted == NULL ? !Record_GetFolder(szPath) : !FromUTF8(szPath, sizeof(szPath), szWanted) || !Record_IsFolder(szPath))
	{
		WriteError(w, pRoot, "not_available", "There's no such folder on the PC.");
		return;
	}
	sprintf(szSearch, "%s%s*", szPath, szPath[strlen(szPath) - 1] == '\\' ? "" : "\\");
	hFind = FindFirstFile(szSearch, &fd);
	if (hFind != INVALID_HANDLE_VALUE)
	{
		do
		{
			if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)))
				continue;
			if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0 || strchr(fd.cFileName, '?') != NULL)
				continue;
			if ((szNames[nNames] = _strdup(fd.cFileName)) != NULL)
				nNames++;
		} while (nNames < 1000 && FindNextFile(hFind, &fd));
		FindClose(hFind);
	}
	else if (GetLastError() == ERROR_ACCESS_DENIED)
	{
		WriteError(w, pRoot, "not_available", "The PC doesn't let TSReader into this folder.");
		return;
	}
	qsort(szNames, nNames, sizeof(char *), CompareNames);
	BeginReply(w, pRoot, TRUE);
	WriteText(w, "path", szPath);
	if (GetDiskFreeSpaceEx(szPath, &lnFree, NULL, NULL))
		JsonW_Int(w, "free", (__int64)lnFree.QuadPart);
	// One up. From a drive that's the list of the drives
	sz = strrchr(szPath, '\\');
	if (sz != NULL && sz[1] == '\0')
		szPath[0] = '\0';
	else if (sz != NULL)
		sz[sz == szPath + 2 ? 1 : 0] = '\0';
	WriteText(w, "parent", szPath[0] == '\0' || szPath[1] == ':' || Record_IsFolder(szPath) ? szPath : "");
	JsonW_Array(w, "folders");
	for (i = 0; i < nNames; i++)
	{
		JsonW_Object(w, NULL);
		WriteText(w, "name", szNames[i]);
		JsonW_EndObject(w);
		free(szNames[i]);
	}
	JsonW_EndArray(w);
	JsonW_EndObject(w);
}

static void Record(JSONWRITER * w, const JSONVALUE * pRoot)
{
	char szFolder[MAX_PATH], szName[MAX_PATH];
	const char * szKind = Json_GetString(pRoot, "kind", "");
	int nKind = strcmp(szKind, "program") == 0 ? RECORD_PROGRAM : strcmp(szKind, "all") == 0 ? RECORD_ALL : strcmp(szKind, "pids") == 0 ? RECORD_PIDS : RECORD_NONE;
	int nProgram = GetInt(pRoot, "program", 0, 65535, 0), nMinutes = GetInt(pRoot, "minutes", 0, 10000, 0), nPID[MAX_RECORD_BUFFERS], nPIDs = 0;
	const JSONVALUE * p = Json_Get(pRoot, "pids");
	char szError[MAX_PATH + 128], * szFile;
	BOOL fOK = nKind != RECORD_NONE && nProgram >= 0 && nMinutes >= 0;

	if (nKind == RECORD_PIDS)
	{
		fOK = fOK && p != NULL && p->nType == JSON_ARRAY && p->nLength > 0 && p->nLength <= MAX_RECORD_BUFFERS;
		for (p = fOK ? p->u.pFirst : NULL; p != NULL && fOK; p = p->pNext)
		{
			__int64 n;

			fOK = Json_ValueToInt(p, 0, 8190, &n);
			nPID[nPIDs++] = (int)n;
		}
	}
	if (!fOK)
		WriteError(w, pRoot, "bad_request", "This request isn't valid.");
	else if (!FromUTF8(szFolder, sizeof(szFolder), Json_GetString(pRoot, "folder", "")) || !FromUTF8(szName, sizeof(szName), Json_GetString(pRoot, "name", "")))
		WriteError(w, pRoot, "bad_request", "The PC can't use some of the characters in the name of the folder or the file.");
	else if (Record_IsActive())
		WriteError(w, pRoot, "recording", "A recording is running already.");
	else if (!Record_Start(nKind, nProgram, nPID, nPIDs, nMinutes, szFolder, szName, szError, sizeof(szError)))
		WriteError(w, pRoot, "failed", szError);
	else
	{
		szFile = strrchr(Record_GetFile(), '\\');
		BeginReply(w, pRoot, TRUE);
		WriteText(w, "file", szFile != NULL ? szFile + 1 : Record_GetFile());
		JsonW_EndObject(w);
	}
}

// A key for a scrambled program goes to the CCW plugin. It must not get into any answer or log
static void SetKey(JSONWRITER * w, const JSONVALUE * pRoot)
{
	int nPMT = FindProgram(GetInt(pRoot, "program", 1, 65535, 0));
	char szName[256], szKey[256];

	if (!MD__CanSetKey())
		WriteError(w, pRoot, "not_supported", "The CCW plugin for keys isn't loaded on the PC, or it's an older one.");
	else if (nPMT < 0)
		WriteError(w, pRoot, "not_available", "This program isn't there (yet).");
	else
	{
		int nProgram = v->pat.pmt[nPMT].nProgramNumber;

		GetKeyName(szName, sizeof(szName), nProgram);
		lstrcpyn(szKey, Json_GetString(pRoot, "key", ""), sizeof(szKey));
		switch (MD__SetKey(nProgram, szName, szKey, Json_GetBool(pRoot, "force", FALSE), v->nSelectedProgram == nPMT))
		{
		case 0:
		case 3:							// not saved, but it's used
			if (v->nSelectedProgram != nPMT)
				SelectProgram(nPMT, 0);
			WriteOK(w, pRoot);
			break;
		case 2:
			WriteError(w, pRoot, "wrong_checksum", "The checksum bytes don't match the rest of the key, so it may have been mistyped.");
			break;
		default:
			WriteError(w, pRoot, "bad_request", "A key has 12 characters (0-9, A-F), 16 with the checksum bytes, or 32 for two keys.");
		}
		SecureZeroMemory(szKey, sizeof(szKey));
	}
}

static void SelectWanted()
{
	int nPMT = wanted.nProgram != 0 ? FindProgram(wanted.nProgram) : -1;

	if (wanted.nProgram != 0 && (int)(GetTickCount() - wanted.dwSince) > WANTED_TIME)	// negative while the dish is on its way
		wanted.nProgram = 0;
	if (wanted.nProgram == 0 || !wanted.fNewMux || nPMT < 0 || Source_IsBusy() || Source_IsOpening() || BlindScan_IsActive() || !v->pat.pmt[nPMT].fCompleted || v->pat.pmt[nPMT].hPMTTreeItem == NULL || !IsWindowEnabled(v->hWndMainWindow))
		return;
	if (!SelectProgram(nPMT, wanted.nPID))
		SelectProgram(nPMT, 0);
	wanted.nProgram = 0;
}

static void WindowCommand(JSONWRITER * w, REQUEST * r)
{
	const JSONVALUE * pRoot = r->pRoot;
	const char * szCommand = Json_GetString(pRoot, "cmd", "");
	BOOL fForce = Json_GetBool(pRoot, "force", FALSE);
	int nEvents, i, nPMT;

	// These only read
	if (strcmp(szCommand, "programs") == 0)
	{
		BeginReply(w, pRoot, TRUE);
		JsonW_Int(w, "tables_version", shared.nTablesVersion);
		WritePrograms(w, TRUE);
		JsonW_EndObject(w);
		return;
	}
	if (strcmp(szCommand, "thumbnail") == 0)
	{
		Thumbnail(w, pRoot);
		return;
	}
	if (strcmp(szCommand, "epg") == 0)
	{
		PEITEVENT * pEvents;

		if (FindProgram(GetInt(pRoot, "program", 1, 65535, 0)) < 0)
		{
			WriteError(w, pRoot, "bad_request", "There's no such program.");
			return;
		}
		BeginReply(w, pRoot, TRUE);
		JsonW_Array(w, "events");
		EnterCriticalSection(&v->csEIT);
		pEvents = CollectEvents(GetInt(pRoot, "program", 1, 65535, 0), Now(), &nEvents);
		for (i = 0; i < nEvents; i++)
			WriteEvent(w, NULL, pEvents[i], 4096);
		LeaveCriticalSection(&v->csEIT);
		JsonW_EndArray(w);
		JsonW_EndObject(w);
		return;
	}
	if (strcmp(szCommand, "arc_info") == 0)
	{
		ArcInfo(w, pRoot);
		return;
	}
	if (strcmp(szCommand, "arc_results") == 0)
	{
		ArcResults(w, pRoot);
		return;
	}
	if (strcmp(szCommand, "arc_picture") == 0)
	{
		ArcPicture(w, pRoot);
		return;
	}
	if (strcmp(szCommand, "arc_ignored") == 0)
	{
		ArcIgnored(w, pRoot);
		return;
	}
	if (strcmp(szCommand, "arc_there") == 0)
	{
		ArcScan_DishIsThere();
		WriteOK(w, pRoot);
		return;
	}
	if (strcmp(szCommand, "scan_stop") == 0 || strcmp(szCommand, "arc_stop") == 0)
	{
		BlindScan_Stop();
		WriteOK(w, pRoot);
		return;
	}
	if (strcmp(szCommand, "record_stop") == 0)
	{
		Record_Stop();
		WriteOK(w, pRoot);
		return;
	}

	// The rest changes something. This may come in the middle of something else: in the loops of dialogs, or while the source is closed
	if (!IsWindowEnabled(v->hWndMainWindow))
	{
		WriteError(w, pRoot, "busy", "A window on the PC is waiting for an answer.");
		return;
	}
	if (Source_IsBusy() || (Source_IsOpening() && !BlindScan_IsActive()))
	{
		WriteError(w, pRoot, "busy", "The source is being tuned at the moment.");
		return;
	}
	if (v->fDirtyManualChannels && !fForce && (strcmp(szCommand, "tune") == 0 || strcmp(szCommand, "restart") == 0 || strcmp(szCommand, "scan") == 0 || strcmp(szCommand, "scan_tune") == 0 || strcmp(szCommand, "arc_start") == 0 || strcmp(szCommand, "arc_tune") == 0))
	{
		WriteError(w, pRoot, "recording", "Manual channels haven't been saved on the PC and would be lost.");
		return;
	}
	if (strcmp(szCommand, "key") == 0)
	{
		SetKey(w, pRoot);
		return;
	}
	if (strcmp(szCommand, "arc_set") == 0)
	{
		ArcSet(w, pRoot);
		return;
	}
	if (strcmp(szCommand, "arc_unignore") == 0)
	{
		ArcUnignore(w, pRoot);
		return;
	}
	if (strcmp(szCommand, "arc_ignore") == 0)
	{
		i = GetArcItem(w, pRoot);
		if (i != -1)
		{
			ArcScan_Ignore(i);
			WriteOK(w, pRoot);
		}
		return;
	}
	if (strcmp(szCommand, "record") != 0)
		wanted.nProgram = 0;				// this one is newer
	if (strcmp(szCommand, "select") == 0)
	{
		nPMT = FindProgram(GetInt(pRoot, "program", 1, 65535, 0));
		if (nPMT < 0 || !SelectProgram(nPMT, GetInt(pRoot, "pid", 0, 8191, 0)))
			WriteError(w, pRoot, "not_available", "This program isn't there (yet).");
		else
			WriteOK(w, pRoot);
	}
	else if (strcmp(szCommand, "record") == 0)
		Record(w, pRoot);
	else if (strcmp(szCommand, "tune") == 0 || strcmp(szCommand, "restart") == 0)
	{
		if (Record_IsActive() && !fForce)
			WriteError(w, pRoot, "recording", "A recording is running and would be stopped.");
		else if (strcmp(szCommand, "tune") == 0)
			Tune(w, r);
		else
		{
			Retune_SetQuiet(TRUE);
			if (Retune_Again())
				WriteOK(w, pRoot);
			else
				WriteError(w, pRoot, "not_supported", "The file has to be opened on the PC again.");
		}
	}
	else if (strcmp(szCommand, "scan") == 0)
	{
		int nPolarity = GetPolarity(pRoot), nFrom = GetMHz(pRoot, "from", 0), nTo = GetMHz(pRoot, "to", 0.999);

		Retune_SetQuiet(TRUE);
		if (nPolarity == -1 || nFrom < 0 || nTo < 0)
			ScanError(w, pRoot, SCAN_BAD_RANGE);
		else
			ScanError(w, pRoot, BlindScan_Start(nFrom, nTo, nPolarity == -2 ? -1 : nPolarity, fForce));
	}
	else if (strcmp(szCommand, "scan_tune") == 0)
	{
		Retune_SetQuiet(TRUE);
		wanted.fNewMux = FALSE;
		wanted.nProgram = max(0, GetInt(pRoot, "program", 1, 65535, 0));
		wanted.nPID = max(0, GetInt(pRoot, "pid", 0, 8191, 0));
		wanted.dwSince = GetTickCount();
		if (wanted.nProgram != 0)
			nLastProgram = wanted.nProgram;
		i = BlindScan_Tune(GetInt(pRoot, "index", 0, 100000, -1), fForce);
		if (i != SCAN_OK)
			wanted.nProgram = 0;
		ScanError(w, pRoot, i);
	}
	else if (strcmp(szCommand, "arc_start") == 0)
	{
		ArcScan_SaveWindow();
		ArcError(w, pRoot, ArcScan_StartSaved(fForce));
	}
	else if (strcmp(szCommand, "arc_tune") == 0)
		ArcTune(w, pRoot, fForce);
	else if (strcmp(szCommand, "exit") == 0)
	{
		if (Record_IsActive() && !fForce)
			WriteError(w, pRoot, "recording", "A recording is running and would be stopped.");
		else if (v->fDirtyManualChannels && !fForce)
			WriteError(w, pRoot, "recording", "Manual channels haven't been saved on the PC and would be lost.");
		else
		{
			Record_Stop();
			v->fDirtyManualChannels = FALSE;
			v->fCloseQuietly = TRUE;
			WriteOK(w, pRoot);
			r->fExit = TRUE;
		}
	}
	else
		WriteError(w, pRoot, "unknown_command", "This version doesn't know the command.");
}

static BOOL IsWindowCommand(const char * szCommand)
{
	static char * szCommands[] = {"programs", "thumbnail", "epg", "scan_stop", "record_stop", "select", "record", "tune", "restart", "scan", "scan_tune", "key", "exit",
		"arc_info", "arc_set", "arc_start", "arc_stop", "arc_there", "arc_results", "arc_picture", "arc_tune", "arc_ignore", "arc_ignored", "arc_unignore"};
	int i;

	for (i = 0; i < sizeof(szCommands) / sizeof(szCommands[0]); i++)
	{
		if (strcmp(szCommand, szCommands[i]) == 0)
			return TRUE;
	}
	return FALSE;
}

static void ReleaseConnection(CONNECTION * c)
{
	if (InterlockedDecrement(&c->lReferences) != 0)
		return;
	CloseHandle(c->hWake);
	CloseHandle(c->hRead);
	CloseHandle(c->hWrite);
	Frame_FreeReader(&c->reader);
	free(c);
}

static void ReleaseRequest(REQUEST * r)
{
	if (InterlockedDecrement(&r->lReferences) != 0)
		return;
	Json_Free(r->pRoot);
	free(r->szReply);
	ReleaseConnection(r->pConnection);
	free(r);
}

void Remote_Request(LPARAM lParam)
{
	REQUEST * r = (REQUEST *)lParam;
	JSONWRITER w = {0};

	if (InterlockedCompareExchange(&r->lState, REQUEST_RUNNING, REQUEST_WAITING) == REQUEST_WAITING)
	{
		WindowCommand(&w, r);
		r->szReply = JsonW_Detach(&w, &r->nReply);
		InterlockedExchange(&r->lState, REQUEST_DONE);
		SetEvent(r->pConnection->hWake);
		if (r->fExit)					// also when nobody waits for the answer any more
			PostMessage(v->hWndMainWindow, WM_CLOSE, 0, 0);
	}
	ReleaseRequest(r);
}

void Remote_Selected(int nPMTIndex, int nPID)
{
	if (hStop == NULL || nPMTIndex < 0 || nPMTIndex >= MAX_PAT_ENTRIES)
		return;
	EnterCriticalSection(&csShared);
	shared.nProgram = v->pat.pmt[nPMTIndex].nProgramNumber;
	shared.nPID = nPID;
	nLastProgram = shared.nProgram;
	LeaveCriticalSection(&csShared);
}

void Remote_NewMux()
{
	wanted.fNewMux = TRUE;
	if (hStop == NULL)
		return;
	EnterCriticalSection(&csShared);
	shared.nProgram = shared.nPID = 0;
	shared.fTables = FALSE;
	shared.nTablesVersion++;
	dwTablesHash = 0;
	LeaveCriticalSection(&csShared);
}

// The app shows something at once: the program from before, or the first one with video
static void SelectForStream()
{
	int nPMT = FindProgram(nLastProgram), nFirst = -1, i, j;

	for (i = 0; nPMT < 0 && i < MAX_PAT_ENTRIES && v->pat.pmt[i].nPMTPID != 0; i++)
	{
		if (v->pat.pmt[i].nProgramNumber == 0 || v->pat.pmt[i].hPMTTreeItem == NULL)
			continue;
		if (nFirst < 0)
			nFirst = i;
		for (j = 0; nPMT < 0 && j < MAX_ESLIST_ENTRIES && v->pat.pmt[i].es[j].nESPID != 0; j++)
		{
			char szType[128] = {0};

			DecodeStreamType(v->pat.pmt[i].es[j].nStreamType, szType, i, j);
			if (strstr(szType, "Video") != NULL && !v->fPIDScrambled[v->pat.pmt[i].es[j].nESPID & 0x1fff])
				nPMT = i;
		}
	}
	if (nPMT < 0)
		nPMT = nFirst;
	if (nPMT >= 0)
		SelectProgram(nPMT, 0);
}

static void Remote_Tick()
{
	char szTuner[256] = {0}, szSignal[256] = {0}, szNetwork[256] = {0}, * szText;
	JSONWRITER w;
	DWORD dwHash = 2166136261u;
	BOOL fTables = FALSE;
	int nLength, i;

	Record_Tick();
	SelectWanted();
	ArcScan_Tick();
	fArc = ArcScan_IsSupported();
	if (hStop == NULL || lConnections == 0)
		return;
	if (v->fRunning && !v->fStopping)
	{
		GetSourceInfoLine(1, szTuner);
		GetSourceInfoLine(2, szSignal);
		GetSourceInfoLine(7, szNetwork);
		for (i = 0; i < MAX_PAT_ENTRIES && v->pat.pmt[i].nPMTPID != 0 && (v->pat.pmt[i].nProgramNumber == 0 || v->pat.pmt[i].fCompleted); i++)
			;
		fTables = i > 0 && (i == MAX_PAT_ENTRIES || v->pat.pmt[i].nPMTPID == 0);
	}
	JsonW_Init(&w, FRAME_MAX_JSON);
	JsonW_Object(&w, NULL);
	WritePrograms(&w, FALSE);
	JsonW_EndObject(&w);
	szText = JsonW_Detach(&w, &nLength);
	for (i = 0; szText != NULL && i < nLength; i++)
		dwHash = (dwHash ^ (BYTE)szText[i]) * 16777619;
	free(szText);

	EnterCriticalSection(&csShared);
	lstrcpyn(shared.szTuner, strncmp(szTuner, "Tuner: ", 7) == 0 ? szTuner + 7 : szTuner, sizeof(shared.szTuner));
	lstrcpyn(shared.szSignal, strncmp(szSignal, "Signal: ", 8) == 0 ? szSignal + 8 : szSignal, sizeof(shared.szSignal));
	lstrcpyn(shared.szNetwork, strncmp(szNetwork, "Network Type: ", 14) == 0 ? szNetwork + 14 : szNetwork, sizeof(shared.szNetwork));
	shared.fTables = fTables;
	shared.lnStart = v->lnStartTime;
	if (dwHash != dwTablesHash)
	{
		dwTablesHash = dwHash;
		shared.nTablesVersion++;
	}
	i = shared.nProgram;
	LeaveCriticalSection(&csShared);
	if (i == 0 && fTables && RemoteStream_GetCount() > 0 && IsWindowEnabled(v->hWndMainWindow))
		SelectForStream();
}

/////////////////////////////////////////////////////////////////////////////
// Connections

// FALSE: the other side is gone, or this program ends
static BOOL WritePipe(CONNECTION * c, BYTE * pData, DWORD dwLength)
{
	HANDLE hWait[2] = {c->hWrite, hStop};

	while (dwLength > 0)
	{
		OVERLAPPED ov = {0};
		DWORD dwWritten = 0;

		ov.hEvent = c->hWrite;
		if (!WriteFile(c->hPipe, pData, min(dwLength, 32768), NULL, &ov) && GetLastError() != ERROR_IO_PENDING)
			return FALSE;
		if (WaitForMultipleObjects(2, hWait, FALSE, WRITE_TIMEOUT) != WAIT_OBJECT_0)
			CancelIoEx(c->hPipe, &ov);
		if (!GetOverlappedResult(c->hPipe, &ov, &dwWritten, TRUE) || dwWritten == 0)
			return FALSE;
		pData += dwWritten;
		dwLength -= dwWritten;
	}
	return TRUE;
}

static BOOL SendFrame(CONNECTION * c, BYTE bType, const void * pData, DWORD dwLength)
{
	BYTE * pFrame = malloc(FRAME_HEADER + dwLength);
	BOOL fOK = pFrame != NULL;

	if (fOK)
	{
		Frame_PutHeader(pFrame, bType, dwLength);
		memcpy(pFrame + FRAME_HEADER, pData, dwLength);
		fOK = WritePipe(c, pFrame, FRAME_HEADER + dwLength);
	}
	free(pFrame);
	return fOK;
}

static BOOL SendJSON(CONNECTION * c, JSONWRITER * w)
{
	int nLength;
	char * szText = JsonW_Detach(w, &nLength);
	BOOL fOK = szText != NULL && SendFrame(c, FRAME_JSON, szText, nLength);

	free(szText);
	return fOK;
}

static BOOL SendError(CONNECTION * c, const JSONVALUE * pRoot, char * szCode, char * szMessage)
{
	JSONWRITER w = {0};

	WriteError(&w, pRoot, szCode, szMessage);
	return SendJSON(c, &w);
}

static BOOL SendStatusEvent(CONNECTION * c)
{
	JSONWRITER w;

	JsonW_Init(&w, FRAME_MAX_JSON);
	JsonW_Object(&w, NULL);
	JsonW_String(&w, "event", "status");
	WriteStatus(&w);
	JsonW_EndObject(&w);
	return SendJSON(c, &w);
}

typedef struct { int nVersion, nPhase, nPercent; BOOL fActive; char szMessage[160]; } SCANSENT;

static BOOL SendScanEvent(CONNECTION * c, SCANSENT * pSent)
{
	SCANSTATE * p = BlindScan_Lock();
	BOOL fChanged = p->nVersion != pSent->nVersion || p->nPhase != pSent->nPhase || p->nPercent != pSent->nPercent || p->fActive != pSent->fActive || strcmp(p->szMessage, pSent->szMessage) != 0;
	JSONWRITER w;

	if (fChanged)
	{
		pSent->nVersion = p->nVersion;
		pSent->nPhase = p->nPhase;
		pSent->nPercent = p->nPercent;
		pSent->fActive = p->fActive;
		strcpy(pSent->szMessage, p->szMessage);
		JsonW_Init(&w, FRAME_MAX_JSON);
		JsonW_Object(&w, NULL);
		JsonW_String(&w, "event", "scan");
		WriteScan(&w, p, FALSE);
		JsonW_EndObject(&w);
	}
	BlindScan_Unlock();
	return !fChanged || SendJSON(c, &w);
}

typedef struct { int nVersion, nRun, nPercent, nWaiting; BOOL fActive, fMoving; char szMessage[400]; } ARCSENT;

static BOOL SendArcEvent(CONNECTION * c, ARCSENT * pSent)
{
	ARCSENT now = {0};
	ARCSTATE * p = ArcScan_Lock();
	BOOL fChanged;
	JSONWRITER w;

	now.nVersion = p->nVersion;
	now.nRun = p->nRun;
	now.nWaiting = ArcScan_GetWaiting();
	now.fActive = ArcScan_IsRunning();
	now.fMoving = now.fActive && ArcScan_IsMoving();
	ArcScan_GetStatus(now.szMessage, sizeof(now.szMessage), &now.nPercent);
	fChanged = now.nVersion != pSent->nVersion || now.nRun != pSent->nRun || now.nPercent != pSent->nPercent || now.nWaiting != pSent->nWaiting ||
		now.fActive != pSent->fActive || now.fMoving != pSent->fMoving || strcmp(now.szMessage, pSent->szMessage) != 0;
	if (fChanged)
	{
		*pSent = now;
		JsonW_Init(&w, FRAME_MAX_JSON);
		JsonW_Object(&w, NULL);
		JsonW_String(&w, "event", "arc");
		JsonW_Object(&w, "arc");
		WriteArcState(&w, p);
		JsonW_EndObject(&w);
		JsonW_EndObject(&w);
	}
	ArcScan_Unlock();
	return !fChanged || SendJSON(c, &w);
}

// The next frame, NULL if it isn't complete yet. *pfEnd: the connection has to be closed
static JSONVALUE * ReadRequest(CONNECTION * c, BOOL * pfEnd)
{
	static const int nLimit = 5000;		// values in a request
	JSONVALUE * pRoot = NULL;

	*pfEnd = FALSE;
	while (pRoot == NULL)
	{
		DWORD dwRead = 0;

		if (c->fReading)
		{
			DWORD dwUsed = 0;
			int nResult;

			if (!HasOverlappedIoCompleted(&c->ovRead))
				return NULL;
			if (!GetOverlappedResult(c->hPipe, &c->ovRead, &dwRead, FALSE) || dwRead == 0)
			{
				c->fReading = FALSE;
				*pfEnd = TRUE;
				return NULL;
			}
			c->fReading = FALSE;
			// One byte more than the frame needs is never read: see below
			nResult = Frame_Read(&c->reader, c->bInput, dwRead, &dwUsed);
			if (nResult == FRAME_ERROR || dwUsed != dwRead)
			{
				*pfEnd = TRUE;
				return NULL;
			}
			if (nResult == FRAME_COMPLETE)
			{
				pRoot = Json_Parse((char *)c->reader.pPayload, c->reader.dwLength, nLimit);
				if (pRoot == NULL || pRoot->nType != JSON_OBJECT)
				{
					Json_Free(pRoot);
					*pfEnd = TRUE;
					return NULL;
				}
			}
		}
		// Only up to the end of the header or the frame, so that nothing has to be kept
		dwRead = c->reader.dwHeader < FRAME_HEADER || c->reader.dwReceived == c->reader.dwLength ? (c->reader.dwHeader < FRAME_HEADER ? FRAME_HEADER - c->reader.dwHeader : FRAME_HEADER) : c->reader.dwLength - c->reader.dwReceived;
		ZeroMemory(&c->ovRead, sizeof(c->ovRead));
		c->ovRead.hEvent = c->hRead;
		if (!ReadFile(c->hPipe, c->bInput, min(dwRead, sizeof(c->bInput)), NULL, &c->ovRead) && GetLastError() != ERROR_IO_PENDING)
			*pfEnd = TRUE;
		else
			c->fReading = TRUE;
		if (*pfEnd)
			break;
	}
	return pRoot;
}

// FALSE: the connection has ended
static BOOL ControlCommand(CONNECTION * c, JSONVALUE * pRoot)
{
	const char * szCommand = Json_GetString(pRoot, "cmd", "");
	JSONWRITER w = {0};
	REQUEST * r;
	int i;

	if (!IsWindowCommand(szCommand))
	{
		if (strcmp(szCommand, "ping") == 0)
			WriteOK(&w, pRoot);
		else if (strcmp(szCommand, "status") == 0)
		{
			BeginReply(&w, pRoot, TRUE);
			WriteStatus(&w);
			JsonW_EndObject(&w);
		}
		else if (strcmp(szCommand, "satellites") == 0)
			Satellites(&w, pRoot);
		else if (strcmp(szCommand, "transponders") == 0)
			Transponders(&w, pRoot);
		else if (strcmp(szCommand, "folders") == 0)
			Folders(&w, pRoot);
		else if (strcmp(szCommand, "scan_results") == 0)
			ScanResults(&w, pRoot);
		else if (strncmp(szCommand, "positioner_", 11) == 0)
			Positioner(&w, pRoot, szCommand, c);
		else
			WriteError(&w, pRoot, "unknown_command", "This version doesn't know the command.");
		Json_Free(pRoot);
		return SendJSON(c, &w);
	}
	for (i = 0; i < MAX_REQUESTS && c->pRequest[i] != NULL; i++)
		;
	if (i == MAX_REQUESTS || v->hWndMainWindow == NULL || (r = calloc(1, sizeof(REQUEST))) == NULL)
	{
		BOOL fOK = SendError(c, pRoot, v->hWndMainWindow == NULL ? "not_running" : "busy", v->hWndMainWindow == NULL ? "TSReader is still starting." : "Too many requests are waiting.");

		Json_Free(pRoot);
		return fOK;
	}
	r->lReferences = 2;
	r->pConnection = c;
	r->pRoot = pRoot;
	r->dwPosted = GetTickCount();
	if (strcmp(szCommand, "tune") == 0)
		r->nStandard = FindStandard(pRoot);
	InterlockedIncrement(&c->lReferences);
	c->pRequest[i] = r;
	if (!PostMessage(v->hWndMainWindow, WM_REMOTE, 0, (LPARAM)r))
		ReleaseRequest(r);				// it times out
	return TRUE;
}

static BOOL AnswerRequests(CONNECTION * c)
{
	BOOL fOK = TRUE;
	int i;

	for (i = 0; i < MAX_REQUESTS && fOK; i++)
	{
		REQUEST * r = c->pRequest[i];

		if (r == NULL)
			continue;
		if (r->lState == REQUEST_DONE)
			fOK = r->szReply != NULL ? SendFrame(c, FRAME_JSON, r->szReply, r->nReply) : SendError(c, r->pRoot, "failed", "The answer is too long.");
		else if (GetTickCount() - r->dwPosted > WINDOW_TIMEOUT && InterlockedCompareExchange(&r->lState, REQUEST_CANCELLED, REQUEST_WAITING) == REQUEST_WAITING)
			fOK = SendError(c, r->pRoot, "timeout", "TSReader doesn't answer at the moment.");
		else
			continue;
		c->pRequest[i] = NULL;
		ReleaseRequest(r);
	}
	return fOK;
}

static void ControlConnection(CONNECTION * c)
{
	HANDLE hWait[3] = {hStop, c->hRead, c->hWake};
	DWORD dwStatus = GetTickCount() - STATUS_INTERVAL, dwScan = 0;
	SCANSENT sent = {-1};
	ARCSENT arc = {0};					// a program that hasn't used it has nothing to tell
	BOOL fEnd = FALSE;
	int i;

	InterlockedIncrement(&lControls);
	while (!fEnd)
	{
		JSONVALUE * pRoot;

		WaitForMultipleObjects(3, hWait, FALSE, 200);
		if (WaitForSingleObject(hStop, 0) == WAIT_OBJECT_0)
		{
			AnswerRequests(c);			// the one that closes the program
			break;
		}
		while (!fEnd && (pRoot = ReadRequest(c, &fEnd)) != NULL)
			fEnd = !ControlCommand(c, pRoot);
		if (fEnd || !AnswerRequests(c))
			break;
		if (GetTickCount() - dwStatus >= STATUS_INTERVAL)
		{
			dwStatus = GetTickCount();
			if (!SendStatusEvent(c))
				break;
		}
		if (GetTickCount() - dwScan >= SCAN_INTERVAL)
		{
			dwScan = GetTickCount();
			if (!SendScanEvent(c, &sent) || !SendArcEvent(c, &arc))
				break;
		}
	}
	InterlockedDecrement(&lControls);
	Positioner_OwnerGone(c);
	for (i = 0; i < MAX_REQUESTS; i++)
	{
		if (c->pRequest[i] == NULL)
			continue;
		InterlockedCompareExchange(&c->pRequest[i]->lState, REQUEST_CANCELLED, REQUEST_WAITING);
		ReleaseRequest(c->pRequest[i]);
		c->pRequest[i] = NULL;
	}
}

static int GetQuality(const JSONVALUE * pRoot, int nDefault)	// -2: wrong
{
	static char * szQuality[] = {"1080p", "720p", "480p", "360p", "audio", "original"};
	const char * sz = Json_GetString(pRoot, "quality", NULL);
	int i;

	if (sz == NULL)
		return nDefault;
	for (i = 0; i < sizeof(szQuality) / sizeof(szQuality[0]); i++)
	{
		if (strcmp(sz, szQuality[i]) == 0)
			return i;
	}
	return -2;
}

// What the device can play itself, for the original quality. 0: not in the request
static DWORD GetDecoders(const JSONVALUE * pRoot)
{
	static char * szDecoder[] = {"h264", "h264-10", "h264-422", "hevc", "hevc-10", "mpeg2", "aac", "ac3", "eac3", "mp2"};	// in the order of DECODER_
	const JSONVALUE * p = Json_Get(pRoot, "decoders");
	DWORD dwDecoders = DECODER_NONE;
	int i;

	if (p == NULL || p->nType != JSON_ARRAY)
		return 0;
	for (p = p->u.pFirst; p != NULL; p = p->pNext)
	{
		for (i = 0; i < sizeof(szDecoder) / sizeof(szDecoder[0]) && p->nType == JSON_STRING; i++)
		{
			if (strcmp(p->u.szValue, szDecoder[i]) == 0)
				dwDecoders |= 1 << i;
		}
	}
	return dwDecoders;
}

static BOOL SendOK(CONNECTION * c, const JSONVALUE * pRoot)
{
	JSONWRITER w = {0};

	WriteOK(&w, pRoot);
	return SendJSON(c, &w);
}

static void StreamConnection(CONNECTION * c, const JSONVALUE * pOpen)
{
	int nQuality = GetQuality(pOpen, STREAM_720P), nAudio = GetInt(pOpen, "audio", 0, 8191, 0);
	REMOTESTREAM * p = nQuality < 0 || nAudio < 0 ? NULL : RemoteStream_Open(nQuality, nAudio, GetDecoders(pOpen));
	BYTE * pBuffer = malloc(REMOTE_STREAM_FRAME), bType;
	BOOL fEnd = pBuffer == NULL;
	HANDLE hWait[3];

	if (p == NULL)
	{
		if (nQuality < 0 || nAudio < 0)
			SendError(c, pOpen, "bad_request", "This request isn't valid.");
		else
			SendError(c, pOpen, "too_many", "Too many devices are watching.");
		free(pBuffer);
		return;
	}
	hWait[0] = hStop;
	hWait[1] = c->hRead;
	hWait[2] = RemoteStream_GetEvent(p);
	fEnd |= !SendOK(c, pOpen);
	while (!fEnd)
	{
		JSONVALUE * pRoot;
		int nLength;

		WaitForMultipleObjects(3, hWait, FALSE, 1000);
		if (WaitForSingleObject(hStop, 0) == WAIT_OBJECT_0)
			break;
		while (!fEnd && (pRoot = ReadRequest(c, &fEnd)) != NULL)
		{
			const char * szCommand = Json_GetString(pRoot, "cmd", "");

			if (strcmp(szCommand, "ping") == 0)
				fEnd = !SendOK(c, pRoot);
			else if (strcmp(szCommand, "stream_set") == 0)
			{
				nQuality = GetQuality(pRoot, -1);
				nAudio = GetInt(pRoot, "audio", 0, 8191, -1);
				if (nQuality == -2 || (nAudio == -1 && Json_Get(pRoot, "audio") != NULL))
					fEnd = !SendError(c, pRoot, "bad_request", "This request isn't valid.");
				else
				{
					RemoteStream_Set(p, nQuality, nAudio, GetDecoders(pRoot));
					fEnd = !SendOK(c, pRoot);
				}
			}
			else
				fEnd = !SendError(c, pRoot, "unknown_command", "This version doesn't know the command.");
			Json_Free(pRoot);
		}
		if (!fEnd && (nLength = RemoteStream_Get(p, &bType, pBuffer)) > 0)
			fEnd = !SendFrame(c, bType, pBuffer, nLength);
	}
	RemoteStream_Close(p);
	free(pBuffer);
}

static DWORD WINAPI ConnectionThread(LPVOID lpv)
{
	CONNECTION * c = lpv;
	HANDLE hWait[2] = {hStop, c->hRead};
	DWORD dwStart = GetTickCount();
	JSONVALUE * pRoot = NULL;
	BOOL fEnd = FALSE;

	c->reader.dwMaxJSON = FRAME_MAX_REQUEST;
	while (!fEnd && (pRoot = ReadRequest(c, &fEnd)) == NULL && !fEnd)
	{
		DWORD dwTime = GetTickCount() - dwStart;

		if (dwTime >= OPEN_TIMEOUT || WaitForMultipleObjects(2, hWait, FALSE, OPEN_TIMEOUT - dwTime) != WAIT_OBJECT_0 + 1)
			break;
	}
	if (pRoot != NULL)
	{
		const char * szKind = Json_GetString(pRoot, "kind", "");

		if (strcmp(Json_GetString(pRoot, "cmd", ""), "open") != 0)
			SendError(c, pRoot, "bad_request", "This connection hasn't been opened.");
		else if (strcmp(szKind, "control") == 0)
		{
			if (SendOK(c, pRoot))
				ControlConnection(c);
		}
		else if (strcmp(szKind, "stream") == 0)
			StreamConnection(c, pRoot);
		else
			SendError(c, pRoot, "bad_request", "There's no such kind of connection.");
		Json_Free(pRoot);
	}
	if (c->fReading)
	{
		DWORD dwRead;

		CancelIoEx(c->hPipe, &c->ovRead);
		GetOverlappedResult(c->hPipe, &c->ovRead, &dwRead, TRUE);
	}
	// What has been sent has to arrive, but nobody waits here for a program that hangs: the data stays in the pipe until the other side
	// closes it only if this side doesn't disconnect
	CloseHandle(c->hPipe);
	ReleaseConnection(c);
	InterlockedDecrement(&lConnections);
	return 0;
}

// Only for the user who runs this program
static BOOL MakeSecurity(SECURITY_ATTRIBUTES * psa)
{
	BYTE bUser[256];
	DWORD dwLength;
	HANDLE hToken;
	char * szSID = NULL, szSDDL[256];
	BOOL fOK;

	psa->nLength = sizeof(*psa);
	psa->bInheritHandle = FALSE;
	psa->lpSecurityDescriptor = NULL;
	if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken))
		return FALSE;
	fOK = GetTokenInformation(hToken, TokenUser, bUser, sizeof(bUser), &dwLength) && ConvertSidToStringSid(((TOKEN_USER *)bUser)->User.Sid, &szSID);
	CloseHandle(hToken);
	if (!fOK)
		return FALSE;
	_snprintf(szSDDL, sizeof(szSDDL), "D:P(A;;GA;;;%s)", szSID);
	szSDDL[sizeof(szSDDL) - 1] = '\0';
	LocalFree(szSID);
	return ConvertStringSecurityDescriptorToSecurityDescriptor(szSDDL, SDDL_REVISION_1, &psa->lpSecurityDescriptor, NULL);
}

static DWORD WINAPI AcceptThread(LPVOID lpv)
{
	SECURITY_ATTRIBUTES sa;
	char szName[64];
	HANDLE hEvent = CreateEvent(NULL, TRUE, FALSE, NULL), hWait[2] = {hStop, hEvent};
	BOOL fFirst = TRUE;

	sprintf(szName, "\\\\.\\pipe\\TSReaderCE-%u", GetCurrentProcessId());
	if (hEvent == NULL || !MakeSecurity(&sa))
	{
		OutputDebugString("TSReader: No remote control, the pipe can't be protected\n");
		return 0;
	}
	while (WaitForSingleObject(hStop, 0) != WAIT_OBJECT_0)
	{
		HANDLE hPipe;
		OVERLAPPED ov = {0};
		DWORD dw, dwError;
		CONNECTION * c;

		if (lConnections >= MAX_CONNECTIONS)
		{
			WaitForSingleObject(hStop, 200);
			continue;
		}
		// Nobody else can have made a pipe with this name before
		hPipe = CreateNamedPipe(szName, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | (fFirst ? FILE_FLAG_FIRST_PIPE_INSTANCE : 0), PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
								PIPE_UNLIMITED_INSTANCES, 128 * 1024, 16 * 1024, 0, &sa);
		if (hPipe == INVALID_HANDLE_VALUE)
		{
			OutputDebugString("TSReader: The pipe for the remote control can't be opened\n");
			if (fFirst || WaitForSingleObject(hStop, 1000) == WAIT_OBJECT_0)
				break;
			continue;
		}
		fFirst = FALSE;
		ov.hEvent = hEvent;
		ResetEvent(hEvent);
		dwError = ConnectNamedPipe(hPipe, &ov) ? ERROR_SUCCESS : GetLastError();
		if (dwError == ERROR_IO_PENDING)
		{
			if (WaitForMultipleObjects(2, hWait, FALSE, INFINITE) != WAIT_OBJECT_0 + 1)
				CancelIoEx(hPipe, &ov);
			dwError = GetOverlappedResult(hPipe, &ov, &dw, TRUE) ? ERROR_SUCCESS : GetLastError();
		}
		if (dwError != ERROR_SUCCESS && dwError != ERROR_PIPE_CONNECTED)
		{
			CloseHandle(hPipe);
			continue;
		}
		c = calloc(1, sizeof(CONNECTION));
		if (c != NULL)
		{
			HANDLE hThread;

			c->lReferences = 1;
			c->hPipe = hPipe;
			c->hWake = CreateEvent(NULL, FALSE, FALSE, NULL);
			c->hRead = CreateEvent(NULL, TRUE, FALSE, NULL);
			c->hWrite = CreateEvent(NULL, TRUE, FALSE, NULL);
			InterlockedIncrement(&lConnections);
			hThread = CreateThread(NULL, 0, ConnectionThread, c, 0, &dw);
			if (hThread != NULL)
			{
				CloseHandle(hThread);
				continue;
			}
			InterlockedDecrement(&lConnections);
			ReleaseConnection(c);
		}
		CloseHandle(hPipe);
	}
	LocalFree(sa.lpSecurityDescriptor);
	CloseHandle(hEvent);
	return 0;
}

BOOL Remote_IsUnattended(char * szCommandLine)
{
	char * sz;
	BOOL fQuotes = FALSE;

	for (sz = szCommandLine; sz != NULL && *sz != '\0'; sz++)
	{
		if (*sz == '"')
			fQuotes = !fQuotes;
		if (!fQuotes && strncmp(sz, "-remote", 7) == 0 && (sz == szCommandLine || sz[-1] == ' ') && (sz[7] == '\0' || sz[7] == ' '))
		{
			memset(sz, ' ', 7);			// the parser doesn't know it
			fUnattended = TRUE;
		}
	}
	while (fUnattended && sz != NULL && sz > szCommandLine && sz[-1] == ' ')
		*--sz = '\0';					// the source modules would take blanks for their parameters
	return fUnattended;
}

static void CALLBACK TickTimer(HWND hWnd, UINT uMsg, UINT_PTR nID, DWORD dwTime)
{
	Remote_Tick();
}

void Remote_Start()
{
	DWORD dwID;

	SetTimer(NULL, 0, 1000, TickTimer);	// those of the windows don't run while the source is closed

	dwMainThread = GetCurrentThreadId();
	InitializeCriticalSection(&csShared);
	hStop = CreateEvent(NULL, TRUE, FALSE, NULL);
	if (hStop != NULL)
		hAcceptThread = CreateThread(NULL, 0, AcceptThread, NULL, 0, &dwID);
}

void Remote_ShowHost(HWND hWnd)
{
	char szFolder[MAX_PATH], szProgram[MAX_PATH + 32];
	DWORD dwLength = GetModuleFileName(NULL, szFolder, MAX_PATH);

	if (dwLength == 0 || dwLength >= MAX_PATH || strrchr(szFolder, '\\') == NULL)
		return;
	strrchr(szFolder, '\\')[1] = '\0';
	wsprintf(szProgram, "%sTSReaderRemote.exe", szFolder);
	// When it's running already it only shows its window
	if ((INT_PTR)ShellExecute(hWnd, "open", szProgram, NULL, szFolder, SW_SHOWNORMAL) <= 32)
		MessageBox(hWnd, "TSReaderRemote.exe couldn't be started. It has to be in the folder of TSReader.", "Remote Control", MB_ICONSTOP);
}

void Remote_Stop()
{
	int i;

	if (hStop == NULL)
		return;
	SetEvent(hStop);
	if (hAcceptThread != NULL)
	{
		WaitForSingleObject(hAcceptThread, 5000);
		CloseHandle(hAcceptThread);
		hAcceptThread = NULL;
	}
	for (i = 0; i < 100 && lConnections > 0; i++)
		Sleep(50);
	// hStop and csShared stay: a thread that hangs in a driver may still use them
}
#endif
