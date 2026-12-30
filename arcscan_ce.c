// arcscan_ce.c - "Blindscan the Belt", see arcscan_ce.h
//
// The settings are in the key ArcScan of the profile. In its key Ignored each transponder is a value: "3020 4160000 H 29994" with its name.
// The other tuners are the values Tuner1, Tuner2 ...: "V 3700 4200 3.7m C-V #1". Skip0, Skip1 ... are the satellites that a tuner leaves out
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include "TSReader.h"
#include "charset_257.h"
#include "tuner_ce.h"
#include "positioner_ce.h"
#include "satposition_ce.h"
#include "blindscan_ce.h"
#include "arcscan_ce.h"
#include "arclink_ce.h"

extern PVARIABLES v;
extern char gszKeyName[];

#define MAX_ITEMS 20000
#define MAX_IGNORED 2000

static ARCSTATE state;
static CRITICAL_SECTION csState;		// also for ignored[] and the numbers below
static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
static ARCIGNORED * pIgnored;
static int nIgnored;
static char szIgnoredProfile[MAX_PATH];	// they have been loaded for this one
static ARCSETTINGS settings;			// of the run
static int nTuneItem = -1;				// the run is only for this one, no scan
static BOOL fRunning;
static volatile BOOL fDishIsThere;
static int nPercentFirst, nPercentPart;	// of the satellite: the search for peaking is a part of it too
static BOOL fSearching;					// the tuners scan, otherwise the dish moves or is being peaked
static BOOL fOwnWork;					// this tuner has something to do
static int nOtherItem = -1;				// see ArcScan_TakeOther()
static char szOwner[MAX_PATH];			// this program is one of the others: the profile of the window

// Where the dish has been sent by ArcScan_Run(), -1: not known. It counts as long as nobody else has moved it
static int nDishOrbital = -1;
static LONG nDishMoves;
static char szDishTuner[MAX_PATH + 16];

static BOOL CALLBACK InitOnce(PINIT_ONCE p, PVOID lpv, PVOID * ppv)
{
	InitializeCriticalSection(&csState);
	return TRUE;
}

ARCSTATE * ArcScan_Lock()
{
	InitOnceExecuteOnce(&once, InitOnce, NULL, NULL);
	EnterCriticalSection(&csState);
	return &state;
}

void ArcScan_Unlock()
{
	LeaveCriticalSection(&csState);
}

BOOL ArcScan_IsRunning()
{
	return fRunning && BlindScan_IsActive();
}

// ---- Settings ----

static char * KeyOfProfile(const char * szProfile, char * szKey)	// MAX_PATH * 2 + 32
{
	lstrcpy(szKey, gszKeyName);
	if (szProfile[0] != '\0')
	{
		lstrcat(szKey, "-");
		lstrcat(szKey, szProfile);
	}
	return szKey;
}

static HKEY OpenKey(char * szSubKey)
{
	char szKey[MAX_PATH * 2 + 32];
	HKEY hKey;

	KeyOfProfile(ArcLink_IsTuner() ? szOwner : v->szProfileName, szKey);
	lstrcat(szKey, szSubKey);
	return RegCreateKeyEx(v->hRegistryRoot, szKey, 0, NULL, REG_OPTION_NON_VOLATILE, KEY_ALL_ACCESS, NULL, &hKey, NULL) == ERROR_SUCCESS ? hKey : NULL;
}

static int ReadNumber(HKEY hKey, char * szName, int nDefault)
{
	DWORD dwType, dw, dwSize = sizeof(dw);

	return RegQueryValueEx(hKey, szName, NULL, &dwType, (BYTE *)&dw, &dwSize) == ERROR_SUCCESS && dwType == REG_DWORD ? (int)dw : nDefault;
}

static void WriteNumber(HKEY hKey, char * szName, int n)
{
	RegSetValueEx(hKey, szName, 0, REG_DWORD, (BYTE *)&n, sizeof(n));
}

BOOL ArcScan_GetProfile(const char * szProfile, ARCPROFILE * p)
{
	char szKey[MAX_PATH * 2 + 32], szSource[MAX_PATH] = {0}, * sz;
	DWORD dwType, dwSize = sizeof(szSource) - 1;
	HKEY hKey;

	memset(p, 0, sizeof(ARCPROFILE));
	lstrcpyn(p->szName, szProfile, sizeof(p->szName));
	if (RegOpenKeyEx(v->hRegistryRoot, KeyOfProfile(p->szName, szKey), 0, KEY_READ, &hKey) != ERROR_SUCCESS)
		return FALSE;
	RegQueryValueEx(hKey, "SourceName", NULL, &dwType, (BYTE *)szSource, &dwSize);
	sz = strrchr(szSource, '\\');
	strcpy(p->szModule, sz != NULL ? sz + 1 : szSource);
	p->nIndex = ReadNumber(hKey, "SourceIndex", 0);
	p->nPolarity = ReadNumber(hKey, "LastPolarity", 0) == SCAN_HORIZONTAL ? SCAN_HORIZONTAL : SCAN_VERTICAL;
	p->nLNBFrequency = ReadNumber(hKey, "LastLNBFrequency", 0);
	RegCloseKey(hKey);
	return TRUE;
}

static int __cdecl CompareProfiles(const void * p1, const void * p2)
{
	return _stricmp(((const ARCPROFILE *)p1)->szName, ((const ARCPROFILE *)p2)->szName);
}

ARCPROFILE * ArcScan_ListProfiles(int * pnCount)
{
	char szParent[MAX_PATH], szName[MAX_PATH], * szOwn;
	ARCPROFILE * pList = NULL;
	DWORD i, dwKeys = 0;
	HKEY hKey;

	*pnCount = 0;
	lstrcpyn(szParent, gszKeyName, sizeof(szParent));
	if ((szOwn = strrchr(szParent, '\\')) == NULL)
		return NULL;
	*szOwn++ = '\0';
	if (RegOpenKeyEx(v->hRegistryRoot, szParent, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
		return NULL;
	RegQueryInfoKey(hKey, NULL, NULL, NULL, &dwKeys, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
	pList = calloc(dwKeys + 1, sizeof(ARCPROFILE));
	for (i = 0; pList != NULL && i < dwKeys && RegEnumKey(hKey, i, szName, sizeof(szName)) == ERROR_SUCCESS; i++)
	{
		int nLength = (int)strlen(szOwn);

		if (strncmp(szName, szOwn, nLength) == 0 && (szName[nLength] == '\0' || szName[nLength] == '-') &&
			ArcScan_GetProfile(szName[nLength] == '-' ? szName + nLength + 1 : "", &pList[*pnCount]))
			(*pnCount)++;
	}
	RegCloseKey(hKey);
	if (pList != NULL)
		qsort(pList, *pnCount, sizeof(ARCPROFILE), CompareProfiles);
	return pList;
}

static char * szWindowValue[4] = {"WindowX", "WindowY", "WindowW", "WindowH"};
static char cPolarities[] = "VHBN";		// SCAN_VERTICAL, SCAN_HORIZONTAL, SCAN_BOTH, SCAN_NONE

// The lists of satellites have four digits for each one
static BOOL HasOrbital(const char * szList, int nOrbital)
{
	char szOrbital[16];

	sprintf(szOrbital, "%04d", nOrbital);
	return strstr(szList, szOrbital) != NULL;
}

BOOL ArcScan_IsWanted(const ARCSETTINGS * p, int nOrbital)
{
	return !p->fSatellites || HasOrbital(p->szSatellites, nOrbital);
}

BOOL ArcScan_IsSkipped(const ARCSETTINGS * p, int nTuner, int nOrbital)
{
	return HasOrbital(nTuner == 0 ? p->szSkip : p->tuner[nTuner - 1].szSkip, nOrbital);
}

void ArcScan_SetSkipped(ARCSETTINGS * p, int nTuner, int nOrbital, BOOL f)
{
	char * szList = nTuner == 0 ? p->szSkip : p->tuner[nTuner - 1].szSkip, * sz;
	char szOrbital[16];
	int nLength = (int)strlen(szList);

	if (f == HasOrbital(szList, nOrbital))
		return;
	sprintf(szOrbital, "%04d", nOrbital);
	if (f)
	{
		if (nLength < ARC_SKIP_SIZE - 8)
			sprintf(szList + nLength, "%s%s", nLength > 0 ? "," : "", szOrbital);
		return;
	}
	sz = strstr(szList, szOrbital);
	if (sz[4] == ',')
		memmove(sz, sz + 5, strlen(sz + 5) + 1);
	else if (sz > szList)
		sz[-1] = '\0';
	else
		szList[0] = '\0';
}

BOOL ArcScan_HasTuner(const ARCSETTINGS * p, int nOrbital)
{
	int i;

	for (i = 0; i <= p->nTuners; i++)
		if ((i == 0 ? p->nPolarity : p->tuner[i - 1].nPolarity) != SCAN_NONE && !ArcScan_IsSkipped(p, i, nOrbital))
			return TRUE;
	return FALSE;
}

static void ReadSkip(HKEY hKey, int nTuner, char * szSkip)
{
	char szName[16];
	DWORD dwType, dwSize = ARC_SKIP_SIZE - 1;

	sprintf(szName, "Skip%d", nTuner);
	if (RegQueryValueEx(hKey, szName, NULL, &dwType, (BYTE *)szSkip, &dwSize) != ERROR_SUCCESS || dwType != REG_SZ)
		szSkip[0] = '\0';
}

static void WriteSkip(HKEY hKey, int nTuner, const char * szSkip)
{
	char szName[16];

	sprintf(szName, "Skip%d", nTuner);
	if (szSkip[0] != '\0')
		RegSetValueEx(hKey, szName, 0, REG_SZ, (BYTE *)szSkip, (DWORD)strlen(szSkip) + 1);
	else
		RegDeleteValue(hKey, szName);
}

void ArcScan_GetSettings(ARCSETTINGS * p)
{
	HKEY hKey = OpenKey("\\ArcScan");
	DWORD dwType, dwSize = sizeof(p->szSatellites) - 1;
	int i, nTuners;

	memset(p, 0, sizeof(ARCSETTINGS));
	p->nPolarity = -1;
	p->nSpeed = 5;
	if (hKey == NULL)
		return;
	p->nFrom = ReadNumber(hKey, "From", 0);
	p->nTo = ReadNumber(hKey, "To", 0);
	p->nPolarity = ReadNumber(hKey, "Polarity", -1);
	p->fPeak = ReadNumber(hKey, "Peak", 0) != 0;
	p->nSpeed = ReadNumber(hKey, "DishSpeed", 5);
	if (p->nSpeed < 1 || p->nSpeed > 200)
		p->nSpeed = 5;
	p->fSatellites = RegQueryValueEx(hKey, "Satellites", NULL, &dwType, (BYTE *)p->szSatellites, &dwSize) == ERROR_SUCCESS && dwType == REG_SZ;
	if (!p->fSatellites)
		p->szSatellites[0] = '\0';
	for (i = 0; i < 4; i++)
		p->nWindow[i] = ReadNumber(hKey, szWindowValue[i], 0);
	nTuners = ReadNumber(hKey, "Tuners", 0);
	p->nMotor = ReadNumber(hKey, "MotorTuner", 0);
	ReadSkip(hKey, 0, p->szSkip);
	for (i = 1; i <= nTuners && i < ARC_MAX_TUNERS; i++)
	{
		ARCTUNER * q = &p->tuner[p->nTuners];
		char szName[16], szValue[MAX_PATH + 32] = {0}, cPolarity;
		int nLength = 0;

		sprintf(szName, "Tuner%d", i);
		dwSize = sizeof(szValue) - 1;
		if (RegQueryValueEx(hKey, szName, NULL, &dwType, (BYTE *)szValue, &dwSize) != ERROR_SUCCESS || dwType != REG_SZ ||
			sscanf(szValue, "%c %d %d%n", &cPolarity, &q->nFrom, &q->nTo, &nLength) != 3 || szValue[nLength] != ' ' || strchr(cPolarities, cPolarity) == NULL)
			break;						// the numbers of the ones after it wouldn't be right
		q->nPolarity = (int)(strchr(cPolarities, cPolarity) - cPolarities);
		lstrcpyn(q->szProfile, szValue + nLength + 1, sizeof(q->szProfile));
		ReadSkip(hKey, i, q->szSkip);
		p->nTuners++;
	}
	if (p->nMotor < 0 || p->nMotor > p->nTuners)
		p->nMotor = 0;
	RegCloseKey(hKey);
}

void ArcScan_SaveSettings(const ARCSETTINGS * p)
{
	HKEY hKey = OpenKey("\\ArcScan");
	int i;

	if (hKey == NULL)
		return;
	WriteNumber(hKey, "From", p->nFrom);
	WriteNumber(hKey, "To", p->nTo);
	WriteNumber(hKey, "Polarity", p->nPolarity);
	WriteNumber(hKey, "Peak", p->fPeak);
	WriteNumber(hKey, "DishSpeed", p->nSpeed);
	RegSetValueEx(hKey, "Satellites", 0, REG_SZ, (BYTE *)p->szSatellites, (DWORD)strlen(p->szSatellites) + 1);
	for (i = 0; i < 4; i++)
		WriteNumber(hKey, szWindowValue[i], p->nWindow[i]);
	WriteNumber(hKey, "Tuners", p->nTuners);
	WriteNumber(hKey, "MotorTuner", p->nMotor);
	WriteSkip(hKey, 0, p->szSkip);
	for (i = 1; i < ARC_MAX_TUNERS; i++)
	{
		const ARCTUNER * q = &p->tuner[i - 1];
		char szName[16], szValue[MAX_PATH + 32];

		sprintf(szName, "Tuner%d", i);
		sprintf(szValue, "%c %d %d %s", cPolarities[q->nPolarity & 3], q->nFrom, q->nTo, q->szProfile);
		if (i <= p->nTuners)
			RegSetValueEx(hKey, szName, 0, REG_SZ, (BYTE *)szValue, (DWORD)strlen(szValue) + 1);
		else
			RegDeleteValue(hKey, szName);
		WriteSkip(hKey, i, i <= p->nTuners ? q->szSkip : "");
	}
	RegCloseKey(hKey);
}

// Degrees to the east of the dish, in tenths: neighbours on the arc have numbers beside each other, also across 180 degrees
static int ArcOrder(int nOrbital)
{
	double dLatitude, dLongitude;
	int nSite = Positioner_GetLocation(&dLatitude, &dLongitude) ? (int)(dLongitude * 10) : 0;

	return ((nOrbital - nSite + 7200 + 1800) % 3600) - 1800;
}

static int __cdecl CompareSatellites(const void * p1, const void * p2)
{
	return ArcOrder(((const ARCSATELLITE *)p2)->nOrbital) - ArcOrder(((const ARCSATELLITE *)p1)->nOrbital);
}

// The positions belong to the tuner with the motor
static SATPOSITION * ListPositions(const ARCSETTINGS * pSettings, int * pnCount)
{
	ARCPROFILE profile;

	if (pSettings->nMotor == 0)
		return SatPosition_List(pnCount);
	ArcScan_GetProfile(pSettings->tuner[pSettings->nMotor - 1].szProfile, &profile);
	return SatPosition_ListOf(profile.szModule, profile.nIndex, pnCount);
}

ARCSATELLITE * ArcScan_GetSatellites(const ARCSETTINGS * pSettings, int * pnCount)
{
	SATPOSITION * pList;
	ARCSATELLITE * p;
	int i, j, nList;

	*pnCount = 0;
	pList = ListPositions(pSettings, &nList);
	p = calloc(max(1, nList), sizeof(ARCSATELLITE));
	for (i = 0; p != NULL && pList != NULL && i < nList; i++)
	{
		if (pList[i].nPosition == -1)
			continue;
		for (j = 0; j < *pnCount && p[j].nOrbital != pList[i].nOrbital; j++)
			;
		if (j == *pnCount)
		{
			p[j].nOrbital = pList[i].nOrbital;
			p[j].nPosition = pList[i].nPosition;
			lstrcpyn(p[j].szName, pList[i].szName, sizeof(p[j].szName));
			(*pnCount)++;
		}
		else if (pList[i].szName[0] != '\0' && strlen(p[j].szName) + strlen(pList[i].szName) + 4 < sizeof(p[j].szName))
		{
			// Several satellites at the same place
			if (p[j].szName[0] != '\0')
				strcat(p[j].szName, " / ");
			strcat(p[j].szName, pList[i].szName);
		}
	}
	free(pList);
	if (p != NULL)
		qsort(p, *pnCount, sizeof(ARCSATELLITE), CompareSatellites);
	return p;
}

// ---- The ignored transponders ----

static void IgnoredName(const ARCIGNORED * p, char * szName)
{
	sprintf(szName, "%04d %d %c %d", p->nOrbital, p->nFrequency, p->nPolarity == SCAN_VERTICAL ? 'V' : 'H', p->nSymbolRate);
}

// Within ArcScan_Lock()
static void LoadIgnored()
{
	HKEY hKey;
	DWORD i, dwName, dwData, dwType;
	char szName[64];

	if (pIgnored == NULL)
		pIgnored = calloc(MAX_IGNORED, sizeof(ARCIGNORED));
	else if (strcmp(szIgnoredProfile, v->szProfileName) == 0)
		return;
	nIgnored = 0;
	lstrcpyn(szIgnoredProfile, v->szProfileName, sizeof(szIgnoredProfile));
	if (pIgnored == NULL || (hKey = OpenKey("\\ArcScan\\Ignored")) == NULL)
		return;
	for (i = 0; nIgnored < MAX_IGNORED; i++)
	{
		ARCIGNORED * p = &pIgnored[nIgnored];
		char cPolarity;

		dwName = sizeof(szName);
		dwData = sizeof(p->szName) - 1;
		memset(p, 0, sizeof(ARCIGNORED));
		if (RegEnumValue(hKey, i, szName, &dwName, NULL, &dwType, (BYTE *)p->szName, &dwData) != ERROR_SUCCESS)
			break;
		if (dwType == REG_SZ && sscanf(szName, "%d %d %c %d", &p->nOrbital, &p->nFrequency, &cPolarity, &p->nSymbolRate) == 4)
		{
			p->nPolarity = cPolarity == 'V' ? SCAN_VERTICAL : SCAN_HORIZONTAL;
			nIgnored++;
		}
	}
	RegCloseKey(hKey);
}

// The frequency of an LNB drifts a bit with the temperature. A feed beside it with another symbol rate isn't the same
static BOOL IsIgnored(int nOrbital, const SCANITEM * p)
{
	int i, nSymbolRate = (int)((p->dwSymbolRate + 500) / 1000);

	LoadIgnored();
	for (i = 0; i < nIgnored; i++)
	{
		ARCIGNORED * q = &pIgnored[i];

		if (q->nOrbital == nOrbital && q->nPolarity == p->nPolarity && abs(q->nFrequency - p->nFrequency) <= min(max(2000, q->nSymbolRate / 5), q->nSymbolRate / 2) &&
			abs(q->nSymbolRate - nSymbolRate) <= max(10, q->nSymbolRate / 50))
			return TRUE;
	}
	return FALSE;
}

BOOL ArcScan_IsIgnored(const SCANITEM * p)
{
	BOOL fResult;

	ArcScan_Lock();
	fResult = IsIgnored(state.pSatellites[state.nCurrent].nOrbital, p);
	if (fResult)
	{
		state.pSatellites[state.nCurrent].nSkipped++;
		state.pSatellites[state.nCurrent].nVersion++;
		state.nVersion++;
	}
	ArcScan_Unlock();
	return fResult;
}

ARCIGNORED * ArcScan_GetIgnored(int * pnCount)
{
	ARCIGNORED * p;

	ArcScan_Lock();
	LoadIgnored();
	p = calloc(nIgnored + 1, sizeof(ARCIGNORED));
	*pnCount = p != NULL ? nIgnored : 0;
	if (p != NULL && pIgnored != NULL)
		memcpy(p, pIgnored, nIgnored * sizeof(ARCIGNORED));
	ArcScan_Unlock();
	return p;
}

static void HideItems()
{
	int i;

	for (i = 0; i < state.nItems; i++)
	{
		ARCITEM * p = state.ppItems[i];
		BOOL fHidden = IsIgnored(state.pSatellites[p->nSatellite].nOrbital, &p->item);

		if (fHidden != p->fHidden)
		{
			p->fHidden = fHidden;
			p->nVersion++;
			state.pSatellites[p->nSatellite].nVersion++;
		}
	}
	state.nVersion++;
}

void ArcScan_Ignore(int nItem)
{
	HKEY hKey = OpenKey("\\ArcScan\\Ignored");
	char szName[64];

	ArcScan_Lock();
	LoadIgnored();
	if (nItem >= 0 && nItem < state.nItems && pIgnored != NULL && nIgnored < MAX_IGNORED && !state.ppItems[nItem]->fHidden)
	{
		ARCITEM * pItem = state.ppItems[nItem];
		ARCIGNORED * p = &pIgnored[nIgnored++];

		memset(p, 0, sizeof(ARCIGNORED));
		p->nOrbital = state.pSatellites[pItem->nSatellite].nOrbital;
		p->nFrequency = pItem->item.nFrequency;
		p->nPolarity = pItem->item.nPolarity;
		p->nSymbolRate = (pItem->item.dwSymbolRate + 500) / 1000;
		if (pItem->item.psi.nServices > 0)
			BlindScan_ServiceName(&pItem->item.psi.pServices[0], p->szName, sizeof(p->szName));
		if (hKey != NULL)
		{
			IgnoredName(p, szName);
			RegSetValueEx(hKey, szName, 0, REG_SZ, (BYTE *)p->szName, (DWORD)strlen(p->szName) + 1);
		}
		HideItems();
	}
	ArcScan_Unlock();
	if (hKey != NULL)
		RegCloseKey(hKey);
}

void ArcScan_DontIgnore(const ARCIGNORED * pRemove)
{
	HKEY hKey = OpenKey("\\ArcScan\\Ignored");
	char szName[64], szOther[64];
	int i;

	IgnoredName(pRemove, szName);
	if (hKey != NULL)
	{
		RegDeleteValue(hKey, szName);
		RegCloseKey(hKey);
	}
	ArcScan_Lock();
	for (i = 0; i < nIgnored; i++)
	{
		IgnoredName(&pIgnored[i], szOther);
		if (strcmp(szName, szOther) == 0)
		{
			memmove(&pIgnored[i], &pIgnored[i + 1], (nIgnored - i - 1) * sizeof(ARCIGNORED));
			nIgnored--;
			i--;
		}
	}
	HideItems();
	ArcScan_Unlock();
}

// ---- The run. Everything from here to ArcScan_Start() in the thread of the scan ----

static void Changed(ARCSATELLITE * p)
{
	ArcScan_Lock();
	p->nVersion++;
	state.nVersion++;
	ArcScan_Unlock();
}

// How long the dish needs: it has a bit more to turn than the satellites are apart. An unknown start counts as the longest way there is
#define DISH_START_TIME 5000			// ms, to get going and to settle

static void GetTuner(char * szTuner)
{
	_snprintf(szTuner, MAX_PATH + 16, "%s %d", v->szSourceName, v->ss.nSourceIndex);
	szTuner[MAX_PATH + 15] = '\0';
}

static BOOL IsDishKnown()
{
	char szTuner[MAX_PATH + 16];

	GetTuner(szTuner);
	return nDishOrbital != -1 && nDishMoves == Positioner_GetMoves() && strcmp(szTuner, szDishTuner) == 0;
}

void ArcScan_DishUnknown()
{
	nDishOrbital = -1;
}

static DWORD GetWayTime(int nOrbital, int nSpeed)
{
	int nWay = 0, nHere = ArcOrder(nOrbital), nCount, i;

	if (IsDishKnown())
		nWay = abs(ArcOrder(nDishOrbital) - nHere);
	else
	{
		SATPOSITION * pList = ListPositions(&settings, &nCount);

		for (i = 0; pList != NULL && i < nCount; i++)
			if (pList[i].nPosition != -1)
				nWay = max(nWay, abs(ArcOrder(pList[i].nOrbital) - nHere));
		free(pList);
		nWay = max(nWay, 100);			// there may be positions that no satellite has been assigned to
	}
	return DISH_START_TIME + (DWORD)(nWay * 1200.0 / nSpeed);
}

static char * MoveTo(int nSatellite, DWORD dwTime)
{
	ARCSATELLITE * p = &state.pSatellites[nSatellite];
	DWORD dwStart;
	char szText[200], * szError;

	BlindScan_SetText("Preparing the motor, 18 V");
	szError = BlindScan_TuneForMotor();
	if (szError != NULL)
		return szError;
	BlindScan_Wait(500);
	if (BlindScan_IsStopping())
		return NULL;
	fDishIsThere = FALSE;
	if (!Positioner_ScanGoto(p->nPosition))
		return "The command for the motor couldn't be sent.";
	state.fMoving = TRUE;
	dwStart = GetTickCount();
	while (!fDishIsThere && !BlindScan_IsStopping() && GetTickCount() - dwStart < dwTime)
	{
		sprintf(szText, "The dish moves to position %d, %d s left", p->nPosition, (int)(dwTime - (GetTickCount() - dwStart) + 999) / 1000);
		BlindScan_SetText(szText);
		BlindScan_Wait(200);
	}
	state.fMoving = FALSE;
	if (BlindScan_IsStopping())
	{
		Positioner_ScanStop();
		return NULL;
	}
	return NULL;
}

// ---- Peaking ----

#define STEP_TIME 1700					// ms between two steps. It has to be 1.5 s at least, or the motor gets stuck
#define SAME_SNR 0.1					// dB. Less than that is noise
#define SAME_SNR_ROUGH 0.5				// the tuner only tells whole dB
#define MAX_STEPS 20					// in one direction. The SNR doesn't change, then this is no use

typedef struct tagPEAK
{
	SCANITEM item;
	BOOL fRough;
	int nSteps;							// to the west
} PEAK;

// The mean of some readings
static BOOL Measure(PEAK * p, double * pdSNR)
{
	DWORD dwStart = GetTickCount();
	double dSum = 0, d;
	int nCount = 0, nTry;

	for (nTry = 0; nTry < 12 && nCount < 8 && !BlindScan_IsStopping() && (nCount < 4 || GetTickCount() - dwStart < 1500); nTry++)
	{
		if (BlindScan_ReadSNR(&d, &p->fRough))
		{
			dSum += d;
			nCount++;
		}
		BlindScan_Wait(150);
	}
	if (nCount == 0)
		return FALSE;
	*pdSNR = dSum / nCount;
	return !BlindScan_IsStopping();
}

static char * Step(PEAK * p, int nDirection)
{
	char * szError = NULL;

	if (p->item.nVoltage != 1)			// a vertical one has 13 V
		szError = BlindScan_TuneTo(&p->item, TRUE);
	if (szError == NULL && !BlindScan_IsStopping())
	{
		if (!Positioner_ScanStep(nDirection))
			return "The command for the motor couldn't be sent.";
		p->nSteps += nDirection == DIRECTION_WEST ? 1 : -1;
		BlindScan_Wait(STEP_TIME);
	}
	if (szError == NULL && p->item.nVoltage != 1)
		szError = BlindScan_TuneTo(&p->item, FALSE);
	return szError;
}

static void SetPeak(ARCSATELLITE * p, char * szText)
{
	ArcScan_Lock();
	lstrcpyn(p->szPeak, szText, sizeof(p->szPeak));
	ArcScan_Unlock();
	Changed(p);
}

// One step after the other to the west while the SNR gets better or stays the same, then one step back. When the first one made it worse,
// the same to the east
static char * Peak(int nSatellite, int nPolarity)
{
	ARCSATELLITE * pSatellite = &state.pSatellites[nSatellite];
	PEAK peak = {0};
	double dStart, dBest, dNow = 0;
	char szText[200], * szError = NULL;
	int nTurn;
	BOOL fBad = FALSE;

	BlindScan_SetText("Looking for the strongest signal");
	if (nPolarity != SCAN_VERTICAL)
		szError = BlindScan_SearchHere(SCAN_HORIZONTAL, TRUE);
	if (nPolarity != SCAN_HORIZONTAL && szError == NULL && !BlindScan_IsStopping() && (nPolarity == SCAN_VERTICAL || !BlindScan_GetStrongest(&peak.item)))
		szError = BlindScan_SearchHere(SCAN_VERTICAL, TRUE);
	if (szError != NULL || BlindScan_IsStopping())
		return szError;
	if (!BlindScan_GetStrongest(&peak.item))
	{
		SetPeak(pSatellite, "not peaked, there is no signal");
		return NULL;
	}
	szError = BlindScan_TuneTo(&peak.item, FALSE);
	if (szError != NULL)
		return szError;
	BlindScan_Wait(500);
	if (!Measure(&peak, &dStart))
	{
		SetPeak(pSatellite, "not peaked, the tuner doesn't tell the SNR");
		return NULL;
	}
	dBest = dStart;
	for (nTurn = 0; nTurn < 2 && !fBad && !BlindScan_IsStopping(); nTurn++)
	{
		int nDirection = nTurn == 0 ? DIRECTION_WEST : DIRECTION_EAST, nGood = 0;
		BOOL fKnown = TRUE;

		while (!BlindScan_IsStopping())
		{
			sprintf(szText, "Peaking at %.1f MHz: %.1f dB, %s", peak.item.nFrequency / 1000.0, nGood > 0 ? dNow : dStart, nTurn == 0 ? "to the west" : "to the east");
			BlindScan_SetText(szText);
			if (nGood == MAX_STEPS)
			{
				fBad = TRUE;
				break;
			}
			szError = Step(&peak, nDirection);
			if (szError != NULL)
				return szError;
			fKnown = Measure(&peak, &dNow);
			if (!fKnown || dNow <= dBest - (peak.fRough ? SAME_SNR_ROUGH : SAME_SNR))
				break;
			dBest = max(dBest, dNow);
			nGood++;
		}
		if (fBad || BlindScan_IsStopping())
			break;
		szError = Step(&peak, nTurn == 0 ? DIRECTION_EAST : DIRECTION_WEST);
		if (szError != NULL)
			return szError;
		if (nGood > 0)
			break;
	}
	if (BlindScan_IsStopping())
		return NULL;
	// It must not be worse than before
	if (!fBad && (!Measure(&peak, &dNow) || dNow < dStart - 0.7))
		fBad = !BlindScan_IsStopping();
	if (fBad)
	{
		SetPeak(pSatellite, "not peaked, back at the stored position");
		return MoveTo(nSatellite, DISH_START_TIME);
	}
	if (peak.nSteps == 0)
		sprintf(szText, "peaked: %s%.1f dB, was best already", peak.fRough ? "~" : "", dNow);
	else
		sprintf(szText, "peaked: %s%.1f to %.1f dB, %d step%s %s", peak.fRough ? "~" : "", dStart, dNow, abs(peak.nSteps), abs(peak.nSteps) == 1 ? "" : "s", peak.nSteps > 0 ? "west" : "east");
	SetPeak(pSatellite, szText);
	return NULL;
}

static void SetState(ARCSATELLITE * p, int nState, char * szError)
{
	ArcScan_Lock();
	p->nState = nState;
	lstrcpyn(p->szError, szError != NULL ? szError : "", sizeof(p->szError));
	ArcScan_Unlock();
	Changed(p);
}

// ---- One tuner ----

static char * DoJob(const ARCJOB * p)
{
	char * szError = NULL;

	switch (p->nKind)
	{
	case ARC_JOB_MOVE:
		szError = MoveTo(p->nSatellite, p->dwTime);
		break;
	case ARC_JOB_PEAK:
		szError = Peak(p->nSatellite, p->nPolarity);
		break;
	case ARC_JOB_SEARCH:
		szError = BlindScan_SearchHere(p->nPolarity, FALSE);
		break;
	}
	return szError;
}

// This program is one of the other tuners: does what it's told until it's stopped
static char * RunTuner()
{
	ArcLink_Ready();
	while (!BlindScan_IsStopping())
	{
		ARCJOB job;
		ARCDONE done = {0};
		ARCSATELLITE * p;
		char * szError;

		if (!ArcLink_GetJob(&job))
		{
			BlindScan_Wait(30);
			continue;
		}
		if (job.nSatellite < 0 || job.nSatellite >= state.nSatellites)
			return "Wrong satellite";
		p = &state.pSatellites[job.nSatellite];
		ArcScan_Lock();
		state.nCurrent = job.nSatellite;
		p->nOrbital = job.nOrbital;
		p->nPosition = job.nPosition;
		p->nSkipped = 0;
		p->szPeak[0] = '\0';
		szIgnoredProfile[0] = '\1';		// read them again, the user may have changed them meanwhile
		szIgnoredProfile[1] = '\0';
		ArcScan_Unlock();
		szError = DoJob(&job);
		if (szError != NULL)
			lstrcpyn(done.szError, szError, sizeof(done.szError));
		strcpy(done.szPeak, p->szPeak);
		done.nSkipped = p->nSkipped;
		ArcLink_JobDone(&done);
	}
	return NULL;
}

// ---- All tuners. 0 is the one of this program ----

typedef struct tagTUNER
{
	BOOL fUsed;							// in this run
	BOOL fWorking;						// has got a job
	BOOL fDropped;						// failed too often, the others go on
	int nFailures;						// one after the other
	char szError[200];					// of the last job
} TUNER;

static TUNER tuner[ARC_MAX_TUNERS];
static char szRunError[400];

#define MAX_FAILURES 2					// then the scan goes on without this tuner
#define START_TIME 90000				// ms

static int PolarityOf(int nTuner)
{
	return nTuner == 0 ? settings.nPolarity : settings.tuner[nTuner - 1].nPolarity;
}

static BOOL Scans(int nTuner, int nSatellite)	// not that it still works
{
	return PolarityOf(nTuner) != SCAN_NONE && !ArcScan_IsSkipped(&settings, nTuner, state.pSatellites[nSatellite].nOrbital);
}

const char * ArcScan_GetProfileOf(int nTuner)
{
	return settings.tuner[nTuner - 1].szProfile;
}

static void GetTunerName(int nTuner, char * szName, int nSize)
{
	const char * sz = nTuner == 0 ? v->szProfileName : settings.tuner[nTuner - 1].szProfile;

	lstrcpyn(szName, sz[0] != '\0' ? sz : "Default", nSize);
}

static char * TunerError(int nTuner, const char * szError)
{
	char szName[128];

	GetTunerName(nTuner, szName, sizeof(szName));
	_snprintf(szRunError, sizeof(szRunError) - 1, nTuner == 0 ? "%s%s" : "%s: %s", nTuner == 0 ? "" : szName, szError);
	return szRunError;
}

static BOOL StartTuner(int nTuner, char * szError, int nSize)
{
	ARCSETUP setup = {0};
	const ARCTUNER * p = &settings.tuner[nTuner - 1];

	lstrcpyn(setup.szOwner, v->szProfileName, sizeof(setup.szOwner));
	setup.nFrom = p->nPolarity == SCAN_NONE ? 0 : p->nFrom;
	setup.nTo = p->nPolarity == SCAN_NONE ? 0 : p->nTo;
	setup.fMotor = nTuner == settings.nMotor;
	setup.nSatellites = state.nSatellites;
	return ArcLink_Start(nTuner, state.nRun, p->szProfile, &setup, szError, nSize);
}

// All at the same time, before the dish moves. An error here ends the scan: the user is still there to do something about it
static char * StartTuners()
{
	DWORD dwStart = GetTickCount();
	char szText[200], szError[200];
	int i, nMissing;

	for (i = 1; i <= settings.nTuners; i++)
	{
		if (!tuner[i].fUsed)
			continue;
		BlindScan_SetText("Starting the other tuners");
		if (!StartTuner(i, szError, sizeof(szError)))
			return BlindScan_IsStopping() ? NULL : TunerError(i, szError);
	}
	do
	{
		nMissing = 0;
		for (i = 1; i <= settings.nTuners; i++)
		{
			ARCDONE done;
			int nState = tuner[i].fUsed ? ArcLink_GetState(i, &done) : ARC_LINK_READY;

			if (nState == ARC_LINK_FAILED || nState == ARC_LINK_NONE)
				return TunerError(i, done.szError);
			if (nState != ARC_LINK_READY)
			{
				if (GetTickCount() - dwStart > START_TIME)
					return TunerError(i, "The TSReader for this tuner doesn't answer.");
				nMissing++;
			}
		}
		if (nMissing > 0)
		{
			sprintf(szText, "Waiting for %d other tuner%s to get ready", nMissing, nMissing == 1 ? "" : "s");
			BlindScan_SetText(szText);
			BlindScan_Wait(100);
		}
	} while (nMissing > 0 && !BlindScan_IsStopping());
	return NULL;
}

// The program of a tuner has disappeared: a new one, once for each satellite
static BOOL IsTunerReady(int nTuner)
{
	DWORD dwStart = GetTickCount();
	ARCDONE done = {0};
	int nState = nTuner == 0 ? ARC_LINK_READY : ArcLink_GetState(nTuner, &done);

	tuner[nTuner].szError[0] = '\0';
	if (nState == ARC_LINK_FAILED || nState == ARC_LINK_NONE)
	{
		ArcLink_End(nTuner);
		BlindScan_SetText("Starting a tuner again");
		if (!StartTuner(nTuner, done.szError, sizeof(done.szError)))
			nState = ARC_LINK_FAILED;
		else
			while ((nState = ArcLink_GetState(nTuner, &done)) == ARC_LINK_STARTING && GetTickCount() - dwStart < START_TIME && !BlindScan_IsStopping())
				BlindScan_Wait(100);
	}
	if (nState == ARC_LINK_READY)
		return TRUE;
	lstrcpyn(tuner[nTuner].szError, done.szError[0] != '\0' ? done.szError : "The TSReader for this tuner doesn't answer.", sizeof(tuner[nTuner].szError));
	return FALSE;
}

static void Begin(int nTuner, ARCJOB * p)	// this one doesn't do it here, see Finish()
{
	p->nPolarity = PolarityOf(nTuner) == SCAN_NONE ? SCAN_BOTH : PolarityOf(nTuner);
	tuner[nTuner].fWorking = IsTunerReady(nTuner);
	if (tuner[nTuner].fWorking && nTuner > 0)
		ArcLink_Do(nTuner, p);
}

// Does the own part and waits for the others
static void Finish(ARCJOB * p)
{
	ARCSATELLITE * pSatellite = &state.pSatellites[p->nSatellite];
	ARCDONE done;
	int i, nWorking;

	if (tuner[0].fWorking)
	{
		char * szError;

		fOwnWork = TRUE;
		p->nPolarity = PolarityOf(0) == SCAN_NONE ? SCAN_BOTH : PolarityOf(0);
		szError = DoJob(p);
		fOwnWork = tuner[0].fWorking = FALSE;
		if (szError != NULL)
			lstrcpyn(tuner[0].szError, szError, sizeof(tuner[0].szError));
	}
	do
	{
		nWorking = 0;
		for (i = 1; i <= settings.nTuners; i++)
		{
			if (!tuner[i].fWorking)
				continue;
			if (ArcLink_GetState(i, &done) == ARC_LINK_WORKING)
			{
				nWorking++;
				continue;
			}
			tuner[i].fWorking = FALSE;
			strcpy(tuner[i].szError, done.szError);
			if (done.szPeak[0] != '\0')
				SetPeak(pSatellite, done.szPeak);
			if (done.nSkipped > 0)
			{
				ArcScan_Lock();
				pSatellite->nSkipped += done.nSkipped;
				ArcScan_Unlock();
				Changed(pSatellite);
			}
		}
		if (nWorking > 0)
			BlindScan_Wait(100);
	} while (nWorking > 0 && !BlindScan_IsStopping());
}

static BOOL DoAlone(int nTuner, ARCJOB * p)	// only this tuner, the others wait. FALSE: an error
{
	Begin(nTuner, p);
	Finish(p);
	return tuner[nTuner].szError[0] == '\0';
}

static char * MoveDish(int nSatellite, BOOL fPeak)
{
	ARCSATELLITE * p = &state.pSatellites[nSatellite];
	ARCJOB job = {ARC_JOB_MOVE, nSatellite, p->nOrbital, p->nPosition};
	BOOL fOK;

	job.dwTime = GetWayTime(p->nOrbital, settings.nSpeed);
	nDishOrbital = -1;
	fOK = DoAlone(settings.nMotor, &job);
	if (fOK && !BlindScan_IsStopping())
	{
		nDishOrbital = p->nOrbital;
		GetTuner(szDishTuner);
		nDishMoves = Positioner_GetMoves();
		if (fPeak && PolarityOf(settings.nMotor) != SCAN_NONE && !Scans(settings.nMotor, nSatellite))
			SetPeak(p, "not peaked, the tuner that moves the dish doesn't scan here");
		else if (fPeak)
		{
			job.nKind = ARC_JOB_PEAK;
			fOK = DoAlone(settings.nMotor, &job);
		}
	}
	return fOK ? NULL : TunerError(settings.nMotor, tuner[settings.nMotor].szError);
}

static void Search(int nSatellite, char * szErrors, int nSize)
{
	ARCSATELLITE * p = &state.pSatellites[nSatellite];
	ARCJOB job = {ARC_JOB_SEARCH, nSatellite, p->nOrbital, p->nPosition};
	int i;

	szErrors[0] = '\0';
	for (i = 1; i <= settings.nTuners; i++)
		if (tuner[i].fUsed && Scans(i, nSatellite))
			Begin(i, &job);
	if (Scans(0, nSatellite))
		Begin(0, &job);
	fSearching = TRUE;
	Finish(&job);
	fSearching = FALSE;
	for (i = 0; i <= settings.nTuners; i++)
	{
		if (!Scans(i, nSatellite))
			continue;
		if (tuner[i].fDropped)
			strcpy(tuner[i].szError, "not scanned, this tuner has failed before");	// it's missing in the results of each satellite
		tuner[i].nFailures = tuner[i].szError[0] != '\0' ? tuner[i].nFailures + 1 : 0;
		if (tuner[i].nFailures > 0 && (int)strlen(szErrors) < nSize - 20)
			_snprintf(szErrors + strlen(szErrors), nSize - strlen(szErrors) - 1, "%s%s", szErrors[0] != '\0' ? ", " : "", TunerError(i, tuner[i].szError));
	}
}

static int CountTuners(int nSatellite)	// that scan it and work
{
	int i, n = 0;

	for (i = 0; i <= settings.nTuners; i++)
		n += tuner[i].fUsed && Scans(i, nSatellite) && tuner[i].nFailures == 0;
	return n;
}

static BOOL IsAnyLeft(int nSatellite)	// a tuner for this one or the ones after it that hasn't failed again and again
{
	int i;

	for (; nSatellite < state.nSatellites; nSatellite++)
		for (i = 0; i <= settings.nTuners; i++)
			if (tuner[i].fUsed && Scans(i, nSatellite) && tuner[i].nFailures < MAX_FAILURES)
				return TRUE;
	return FALSE;
}

static BOOL GetStrongestOf(int nSatellite, SCANITEM * pItem)	// that this tuner has received
{
	int i, nBest = -1;

	ArcScan_Lock();
	for (i = 0; i < state.nItems; i++)
	{
		ARCITEM * p = state.ppItems[i];

		if (p->nSatellite == nSatellite && p->nTuner == 0 && p->item.fLocked && (nBest == -1 || p->item.dSNR > state.ppItems[nBest]->item.dSNR))
			nBest = i;
	}
	if (nBest != -1)
	{
		*pItem = state.ppItems[nBest]->item;
		memset(&pItem->psi, 0, sizeof(pItem->psi));
	}
	ArcScan_Unlock();
	return nBest != -1;
}

static char * RunForTuning()
{
	SCANITEM item;
	char * szError;
	int nTuner, nSatellite;

	ArcScan_Lock();
	nSatellite = state.nCurrent = state.ppItems[nTuneItem]->nSatellite;
	nTuner = state.ppItems[nTuneItem]->nTuner;
	item = state.ppItems[nTuneItem]->item;
	ArcScan_Unlock();
	memset(tuner, 0, sizeof(tuner));
	tuner[0].fUsed = tuner[settings.nMotor].fUsed = TRUE;
	szError = StartTuners();
	if (szError == NULL && !BlindScan_IsStopping())
		szError = MoveDish(nSatellite, FALSE);
	if (szError == NULL && !BlindScan_IsStopping())
	{
		if (nTuner > 0)
			nOtherItem = nTuneItem;		// another program tunes it, and this one gets something that is there too
		if (nTuner == 0 || GetStrongestOf(nSatellite, &item))
			BlindScan_TuneAfter(&item);
	}
	return szError;
}

static char * RunScan()
{
	SCANITEM strongest;
	char * szError, szErrors[300];
	int i, j, nErrors = 0;

	memset(tuner, 0, sizeof(tuner));
	for (i = 0; i <= settings.nTuners; i++)
	{
		tuner[i].fUsed = i == 0 || i == settings.nMotor;
		for (j = 0; j < state.nSatellites; j++)
			tuner[i].fUsed |= Scans(i, j);
	}
	szError = StartTuners();
	if (szError != NULL)
		return szError;
	for (i = 0; i < state.nSatellites && !BlindScan_IsStopping(); i++)
	{
		ARCSATELLITE * p = &state.pSatellites[i];
		BOOL fMoved;

		if (!ArcScan_HasTuner(&settings, p->nOrbital))
		{
			SetState(p, ARC_FAILED, "not scanned, no tuner is chosen for it");	// no reason to move the dish
			continue;
		}
		ArcScan_Lock();
		state.nCurrent = i;
		nPercentFirst = 0;
		nPercentPart = settings.fPeak ? 25 : 0;
		ArcScan_Unlock();
		SetState(p, ARC_RUNNING, NULL);
		BlindScan_Clear();				// the dish leaves them
		szErrors[0] = '\0';
		szError = MoveDish(i, settings.fPeak);
		fMoved = szError == NULL;
		if (szError == NULL && !BlindScan_IsStopping())
		{
			nPercentFirst += nPercentPart;
			nPercentPart = 100 - nPercentFirst;
			Search(i, szErrors, sizeof(szErrors));
			if (CountTuners(i) == 0)
				szError = szErrors;
		}
		SetState(p, BlindScan_IsStopping() ? ARC_STOPPED : szError != NULL ? ARC_FAILED : ARC_DONE, BlindScan_IsStopping() ? NULL : szError != NULL ? szError : szErrors);
		// One satellite may be behind a tree, but when it goes on like this the tuner is the problem
		nErrors = szError != NULL ? nErrors + 1 : 0;
		if (nErrors >= MAX_FAILURES && (!fMoved || !IsAnyLeft(i + 1)))
			break;
		for (j = 1; j <= settings.nTuners; j++)
			if (tuner[j].fUsed && j != settings.nMotor && tuner[j].nFailures >= MAX_FAILURES)
			{
				tuner[j].fUsed = FALSE;	// the results of the others are still worth something
				tuner[j].fDropped = TRUE;
				ArcLink_End(j);
			}
	}
	// The dish stays at the last satellite, so the transponder from before isn't there
	if (state.nSatellites > 0 && GetStrongestOf(state.nCurrent, &strongest))
		BlindScan_TuneAfter(&strongest);
	if (szError == NULL || (nErrors < MAX_FAILURES && state.nSatellites > 1))
		return NULL;
	if (szError != szRunError)
		lstrcpyn(szRunError, szError, sizeof(szRunError));	// szErrors ends here
	return szRunError;
}

char * ArcScan_Run()
{
	char * szError;
	int i;

	if (ArcLink_IsTuner())
		return RunTuner();
	ArcScan_Lock();						// until ArcScan_Start() has set the number of the run: the results of the other tuners come with it
	ArcScan_Unlock();
	fSearching = fOwnWork = FALSE;
	szError = nTuneItem != -1 ? RunForTuning() : RunScan();
	for (i = 1; i <= settings.nTuners; i++)
		ArcLink_End(i);
	if (settings.nMotor != 0)
		nDishOrbital = -1;				// nobody has its tuner any more, so another program can move the dish
	return szError;
}

void ArcScan_GetResult(char * szText, int nSize, char * szError)
{
	int i, nDone = 0, nItems = 0;
	char szAll[256];

	ArcScan_Lock();
	for (i = 0; i < state.nSatellites; i++)
	{
		if (state.pSatellites[i].nState == ARC_WAITING || state.pSatellites[i].nState == ARC_RUNNING)
			state.pSatellites[i].nState = ARC_STOPPED;
		nDone += state.pSatellites[i].nState == ARC_DONE;
		state.pSatellites[i].nVersion++;
	}
	for (i = 0; i < state.nItems; i++)
		nItems += !state.ppItems[i]->fHidden;
	state.nVersion++;
	ArcScan_Unlock();
	if (szError != NULL)
		_snprintf(szAll, sizeof(szAll), "%s", szError);
	else if (nTuneItem != -1)
		_snprintf(szAll, sizeof(szAll), BlindScan_IsStopping() ? "Stopped" : "Tuned");
	else
		_snprintf(szAll, sizeof(szAll), "%s - %d of %d satellite%s, %d transponder%s", BlindScan_IsStopping() ? "Stopped" : "Done", nDone, state.nSatellites, state.nSatellites == 1 ? "" : "s", nItems, nItems == 1 ? "" : "s");
	szAll[sizeof(szAll) - 1] = '\0';
	lstrcpyn(szText, szAll, nSize);
}

void ArcScan_Grab(SCANITEM * p)
{
	ArcPicture_Collect(p);
}

// Copies the services too. FALSE: no memory
static BOOL CopyItem(SCANITEM * pCopy, const SCANITEM * p)
{
	*pCopy = *p;
	pCopy->psi.pServices = NULL;
	pCopy->psi.nServices = 0;
	if (p->psi.nServices > 0)
	{
		pCopy->psi.pServices = LocalAlloc(LMEM_FIXED, p->psi.nServices * sizeof(PSISERVICE));
		if (pCopy->psi.pServices == NULL)
			return FALSE;
		memcpy(pCopy->psi.pServices, p->psi.pServices, p->psi.nServices * sizeof(PSISERVICE));
		pCopy->psi.nServices = p->psi.nServices;
	}
	return TRUE;
}

static void FreePictures(ARCITEM * p)
{
	int i;

	for (i = 0; i < p->nPictures; i++)
		LocalFree(p->picture[i].pRGB);
	memset(p->picture, 0, sizeof(p->picture));
	p->nPictures = 0;
}

// Within ArcScan_Lock(). -1: there's none
static int FindItem(int nSatellite, int nTuner, int nScanItem, BOOL fAdd)
{
	ARCITEM * p;
	int i;

	for (i = state.nItems - 1; i >= 0; i--)
		if (state.ppItems[i]->nSatellite == nSatellite && state.ppItems[i]->nTuner == nTuner && state.ppItems[i]->nScanItem == nScanItem)
			return i;
	if (!fAdd || state.nItems == MAX_ITEMS || (p = calloc(1, sizeof(ARCITEM))) == NULL)
		return -1;
	p->nSatellite = nSatellite;
	p->nTuner = nTuner;
	p->nScanItem = nScanItem;
	p->nShown = -1;
	state.ppItems[state.nItems] = p;
	return state.nItems++;
}

void ArcScan_ItemDone(int nScanItem, SCANITEM * pNew)
{
	ARCITEM * p;
	int i;

	ArcScan_Lock();
	// The second search of a driver may have found it with other numbers
	i = FindItem(state.nCurrent, 0, nScanItem, TRUE);
	if (i >= 0)
	{
		p = state.ppItems[i];
		LocalFree(p->item.psi.pServices);
		CopyItem(&p->item, pNew);
		FreePictures(p);
		p->nPictures = ArcPicture_GetCollected(p->picture, ARC_MAX_PICTURES);
		p->nGrab++;
		p->fHidden = IsIgnored(state.pSatellites[state.nCurrent].nOrbital, &p->item);
		p->nVersion++;
		state.pSatellites[state.nCurrent].nVersion++;
		state.nVersion++;
		if (ArcLink_IsTuner())
			ArcLink_SendItem(p);
		ArcPicture_Queue(state.nRun, i, p->nGrab);
	}
	else
		ArcPicture_Forget();
	ArcScan_Unlock();
}

void ArcScan_PictureDone(int nRun, int nItem, int nGrab, int nPicture, BYTE * pRGB, int nWidth, int nHeight)
{
	ArcScan_Lock();
	if (nRun == state.nRun && nItem < state.nItems && state.ppItems[nItem]->nGrab == nGrab && nPicture < state.ppItems[nItem]->nPictures)
	{
		ARCPICTURE * p = &state.ppItems[nItem]->picture[nPicture];

		if (ArcLink_IsTuner())
		{
			ArcLink_SendPicture(state.ppItems[nItem], nPicture, pRGB, nWidth, nHeight);
			ArcScan_Unlock();
			LocalFree(pRGB);
			return;
		}
		p->pRGB = pRGB;
		p->nWidth = nWidth;
		p->nHeight = nHeight;
		p->nState = pRGB != NULL ? ARC_PICTURE_THERE : ARC_PICTURE_NONE;
		pRGB = NULL;
		state.nVersion++;
	}
	ArcScan_Unlock();
	LocalFree(pRGB);
}

// ---- From the other tuners ----

void ArcScan_TakeItem(int nRun, int nTuner, const ARCITEM * pNew, const PSISERVICE * pServices, int nServices)
{
	ARCITEM * p;
	SCANITEM item = pNew->item;
	int i;

	item.psi.pServices = (PSISERVICE *)pServices;
	item.psi.nServices = nServices;
	ArcScan_Lock();
	if (nRun == state.nRun && pNew->nSatellite >= 0 && pNew->nSatellite < state.nSatellites && (i = FindItem(pNew->nSatellite, nTuner, pNew->nScanItem, TRUE)) >= 0)
	{
		p = state.ppItems[i];
		LocalFree(p->item.psi.pServices);
		CopyItem(&p->item, &item);
		FreePictures(p);
		p->nPictures = max(0, min(ARC_MAX_PICTURES, pNew->nPictures));
		memcpy(p->picture, pNew->picture, p->nPictures * sizeof(ARCPICTURE));
		for (i = 0; i < p->nPictures; i++)
		{
			p->picture[i].pRGB = NULL;
			p->picture[i].nImage = -1;
		}
		p->nGrab = pNew->nGrab;
		p->fHidden = IsIgnored(state.pSatellites[p->nSatellite].nOrbital, &p->item);
		p->nVersion++;
		state.pSatellites[p->nSatellite].nVersion++;
		state.nVersion++;
	}
	ArcScan_Unlock();
}

void ArcScan_TakePicture(int nRun, int nTuner, int nSatellite, int nScanItem, int nGrab, int nPicture, BYTE * pRGB, int nWidth, int nHeight)
{
	int i = -1;

	ArcScan_Lock();
	if (nRun == state.nRun)
		i = FindItem(nSatellite, nTuner, nScanItem, FALSE);
	if (i >= 0 && nPicture >= 0)
		ArcScan_PictureDone(nRun, i, nGrab, nPicture, pRGB, nWidth, nHeight);
	else
		LocalFree(pRGB);
	ArcScan_Unlock();
}

void ArcScan_TunerIsGone(int nRun, int nTuner)
{
	int i, j;

	ArcScan_Lock();
	for (i = 0; i < state.nItems && nRun == state.nRun; i++)
		for (j = 0; state.ppItems[i]->nTuner == nTuner && j < state.ppItems[i]->nPictures; j++)
			if (state.ppItems[i]->picture[j].nState == ARC_PICTURE_WAITING)
			{
				state.ppItems[i]->picture[j].nState = ARC_PICTURE_NONE;
				state.nVersion++;
			}
	ArcScan_Unlock();
}

int ArcScan_GetWaiting()
{
	int i, j, nCount = ArcPicture_GetWaiting();

	ArcScan_Lock();
	for (i = 0; i < state.nItems; i++)
		for (j = 0; state.ppItems[i]->nTuner > 0 && j < state.ppItems[i]->nPictures; j++)
			nCount += state.ppItems[i]->picture[j].nState == ARC_PICTURE_WAITING;
	ArcScan_Unlock();
	return nCount;
}

// This program is one of them
int ArcScan_StartTuner(const ARCSETUP * p)
{
	int nResult = BlindScan_IsSupported();

	if (nResult == SCAN_OK && p->fMotor && !Positioner_IsSupported())
		nResult = SCAN_NOT_SUPPORTED;
	if (nResult != SCAN_OK)
		return nResult;
	if (state.pSatellites == NULL)
	{
		state.pSatellites = calloc(p->nSatellites + 1, sizeof(ARCSATELLITE));
		state.ppItems = calloc(MAX_ITEMS, sizeof(ARCITEM *));
		if (state.pSatellites == NULL || state.ppItems == NULL)
			return SCAN_ERROR;
		state.nSatellites = p->nSatellites;
		state.nRun = 1;
	}
	lstrcpyn(szOwner, p->szOwner, sizeof(szOwner));
	Retune_SetQuiet(TRUE);
	fRunning = TRUE;
	nResult = BlindScan_StartArc(p->nFrom, p->nTo, SCAN_BOTH, TRUE);
	if (nResult != SCAN_OK)
		fRunning = FALSE;
	return nResult;
}

// ---- Start ----

static int Check(int nMotor)
{
	int nResult = BlindScan_IsSupported();

	return nResult == SCAN_OK && nMotor == 0 && !Positioner_IsSupported() ? SCAN_NOT_SUPPORTED : nResult;
}

BOOL ArcScan_IsSupported()
{
	ARCSETTINGS s;

	if (BlindScan_IsSupported() != SCAN_OK || Positioner_IsSupported())
		return Check(0) == SCAN_OK;
	ArcScan_GetSettings(&s);
	return s.nMotor > 0;
}

int ArcScan_Start(const ARCSATELLITE * pSatellites, int nCount, const ARCSETTINGS * pSettings, BOOL fForce)
{
	ARCSATELLITE * pOldSatellites, * pNew;
	ARCITEM ** ppOldItems, ** ppNew;
	int nOld, i, nResult = Check(pSettings->nMotor);

	if (nResult != SCAN_OK)
		return nResult;
	if (BlindScan_IsActive())
		return SCAN_BUSY;
	pNew = calloc(nCount, sizeof(ARCSATELLITE));
	ppNew = calloc(MAX_ITEMS, sizeof(ARCITEM *));
	if (pNew == NULL || ppNew == NULL)
	{
		free(pNew);
		free(ppNew);
		return SCAN_ERROR;
	}
	memcpy(pNew, pSatellites, nCount * sizeof(ARCSATELLITE));
	for (i = 0; i < nCount; i++)
		pNew[i].nShown = -1;
	ArcScan_Lock();
	pOldSatellites = state.pSatellites;
	ppOldItems = state.ppItems;
	nOld = state.nItems;
	settings = *pSettings;
	nTuneItem = nOtherItem = -1;
	Retune_SetQuiet(TRUE);				// it runs for hours, no window must wait for an answer
	state.pSatellites = pNew;
	state.nSatellites = nCount;
	state.ppItems = ppNew;
	state.nItems = state.nCurrent = 0;
	state.fMoving = FALSE;
	nPercentFirst = nPercentPart = 0;
	fRunning = TRUE;
	// The lock keeps the thread of the scan waiting, so the old results can still come back
	nResult = BlindScan_StartArc(pSettings->nFrom, pSettings->nTo, pSettings->nPolarity == SCAN_NONE ? SCAN_BOTH : pSettings->nPolarity, fForce);
	if (nResult != SCAN_OK)
	{
		fRunning = FALSE;
		state.pSatellites = pOldSatellites;
		state.ppItems = ppOldItems;
		state.nItems = nOld;
		pOldSatellites = pNew;
		ppOldItems = ppNew;
		nOld = 0;
	}
	else
	{
		state.nRun++;
		state.nVersion++;
	}
	ArcScan_Unlock();
	for (i = 0; i < nOld; i++)
	{
		FreePictures(ppOldItems[i]);
		LocalFree(ppOldItems[i]->item.psi.pServices);
		free(ppOldItems[i]);
	}
	free(ppOldItems);
	free(pOldSatellites);
	return nResult;
}

int ArcScan_StartSaved(BOOL fForce)
{
	ARCSETTINGS s;
	ARCSATELLITE * p;
	int i, nCount, nWanted = 0, nResult = ARC_NOTHING_CHOSEN, nFrom, nTo;
	BOOL fScans = FALSE;

	ArcScan_GetSettings(&s);
	BlindScan_GetRange(&nFrom, &nTo);
	if (s.nFrom <= 0)
		s.nFrom = nFrom;
	if (s.nTo <= 0)
		s.nTo = nTo;
	if (s.nPolarity == -1)
		s.nPolarity = SCAN_BOTH;
	p = ArcScan_GetSatellites(&s, &nCount);
	for (i = 0; p != NULL && i < nCount; i++)
		if (ArcScan_IsWanted(&s, p[i].nOrbital))
		{
			fScans |= ArcScan_HasTuner(&s, p[i].nOrbital);
			p[nWanted++] = p[i];
		}
	if (fScans)
		nResult = s.nFrom <= 0 || s.nTo <= 0 ? SCAN_BAD_RANGE : ArcScan_Start(p, nWanted, &s, fForce);
	free(p);
	return nResult;
}

int ArcScan_GetWay(int nItem)
{
	ARCSETTINGS s;
	int nOrbital;

	ArcScan_Lock();
	nOrbital = nItem >= 0 && nItem < state.nItems ? state.pSatellites[state.ppItems[nItem]->nSatellite].nOrbital : -1;
	ArcScan_Unlock();
	if (nOrbital == -1 || (nOrbital == nDishOrbital && IsDishKnown()))
		return 0;
	ArcScan_GetSettings(&s);
	return (GetWayTime(nOrbital, s.nSpeed) + 999) / 1000;
}

int ArcScan_Tune(int nItem, BOOL fForce)
{
	ARCSETTINGS now;
	SCANITEM item;
	int nResult, nTuner, nWay = ArcScan_GetWay(nItem);

	ArcScan_Lock();
	if (nItem < 0 || nItem >= state.nItems)
	{
		ArcScan_Unlock();
		return SCAN_BAD_ITEM;
	}
	item = state.ppItems[nItem]->item;
	nTuner = state.ppItems[nItem]->nTuner;
	ArcScan_Unlock();
	if (nWay == 0)
		return nTuner > 0 ? ARC_TUNE_OTHER : BlindScan_TuneFound(&item, fForce);
	nResult = Check(settings.nMotor);
	if (nResult != SCAN_OK)
		return nResult;
	if (BlindScan_IsActive())
		return SCAN_BUSY;
	ArcScan_GetSettings(&now);			// the tuners are the ones of the scan
	settings.nSpeed = now.nSpeed;
	nTuneItem = nItem;
	nOtherItem = -1;
	Retune_SetQuiet(TRUE);
	nPercentFirst = nPercentPart = 0;
	fRunning = TRUE;
	nResult = BlindScan_StartArc(settings.nFrom, settings.nTo, SCAN_BOTH, fForce);
	if (nResult != SCAN_OK)
		fRunning = FALSE;
	return nResult;
}

int ArcScan_TakeOther()
{
	int nItem = nOtherItem;

	if (fRunning)
		return -1;						// the dish is still on its way
	nOtherItem = -1;
	return nItem;
}

void ArcScan_DishIsThere()
{
	fDishIsThere = TRUE;
	if (!ArcLink_IsTuner() && settings.nMotor > 0)
		ArcLink_DishIsThere(settings.nMotor);
}

BOOL ArcScan_IsMoving()
{
	ARCSTATUS status;

	if (settings.nMotor > 0)
		return ArcLink_GetStatus(settings.nMotor, &status) && status.fMoving;
	return state.fMoving;
}

void ArcScan_Ended()
{
	fRunning = FALSE;
}

// What all tuners are doing. The text of this one is in the state of the blindscan
static void AllTuners(SCANSTATE * p, char * szText, int nSize, int * pnPercent)
{
	int i, nSum = 0, nCount = 0;

	szText[0] = '\0';
	if (fOwnWork || !(fSearching || settings.nMotor > 0))
		lstrcpyn(szText, p->szMessage, nSize);
	if (fSearching && Scans(0, state.nCurrent))
	{
		nSum += fOwnWork ? p->nPercent : 100;
		nCount++;
	}
	else if (!fSearching && settings.nMotor == 0)
	{
		nSum += p->nPercent;			// peaking
		nCount++;
	}
	for (i = 1; i <= settings.nTuners; i++)
	{
		ARCSTATUS status;
		BOOL fWorking = ArcLink_GetStatus(i, &status);

		if (fWorking && status.szText[0] != '\0' && (int)strlen(szText) < nSize - 20)
		{
			_snprintf(szText + strlen(szText), nSize - strlen(szText), "%s%s", szText[0] != '\0' ? "  |  " : "", status.szText);
			szText[nSize - 1] = '\0';
		}
		if (fSearching ? tuner[i].fUsed && Scans(i, state.nCurrent) : i == settings.nMotor)
		{
			nSum += fWorking ? status.nPercent : 100;
			nCount++;
		}
	}
	if (szText[0] == '\0')
		lstrcpyn(szText, p->szMessage, nSize);	// for example while the others start
	*pnPercent = nCount > 0 ? nSum / nCount : 0;
}

void ArcScan_GetStatus(char * szText, int nSize, int * pnPercent)
{
	SCANSTATE * p;
	char szAll[400];
	int nPercent;

	ArcScan_Lock();
	if (state.nRun == 0 && !fRunning)
	{
		szText[0] = '\0';
		*pnPercent = 0;
	}
	else
	{
		p = BlindScan_Lock();
		AllTuners(p, szAll, sizeof(szAll), &nPercent);
		*pnPercent = !fRunning ? 100 : state.nSatellites == 0 || nTuneItem != -1 ? 0 : (state.nCurrent * 100 + nPercentFirst + nPercentPart * nPercent / 100) / state.nSatellites;
		if (fRunning && state.nSatellites > 0)
		{
			char szOrbital[16];

			SatPosition_Format(szOrbital, state.pSatellites[state.nCurrent].nOrbital);
			if (nTuneItem == -1 && state.nSatellites > 1)
				_snprintf(szText, nSize, "Satellite %d of %d, %s: %s", state.nCurrent + 1, state.nSatellites, szOrbital, szAll);
			else
				_snprintf(szText, nSize, "%s: %s", szOrbital, szAll);
		}
		else
			_snprintf(szText, nSize, "%s", p->szMessage);
		szText[nSize - 1] = '\0';
		BlindScan_Unlock();
	}
	ArcScan_Unlock();
}
