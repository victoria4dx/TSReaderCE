// arcscan_ce.c - "Blindscan the Arc", see arcscan_ce.h
//
// The settings are in the key ArcScan of the profile. In its key Ignored each transponder is a value: "3020 4160000 H 29994" with its name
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
static int nPart, nPercentFirst, nPercentPart;	// of the satellite: the search for peaking is a part of it too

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

static HKEY OpenKey(char * szSubKey)
{
	char szKey[MAX_PATH * 2];
	HKEY hKey;

	lstrcpy(szKey, gszKeyName);
	if (v->szProfileName[0] != '\0')
	{
		lstrcat(szKey, "-");
		lstrcat(szKey, v->szProfileName);
	}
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

static char * szWindowValue[4] = {"WindowX", "WindowY", "WindowW", "WindowH"};

void ArcScan_GetSettings(ARCSETTINGS * p)
{
	HKEY hKey = OpenKey("\\ArcScan");
	DWORD dwType, dwSize = sizeof(p->szSatellites) - 1;
	int i;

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

ARCSATELLITE * ArcScan_GetSatellites(int * pnCount)
{
	SATPOSITION * pList;
	ARCSATELLITE * p;
	int i, j, nList;

	*pnCount = 0;
	pList = SatPosition_List(&nList);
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
		SATPOSITION * pList = SatPosition_List(&nCount);

		for (i = 0; pList != NULL && i < nCount; i++)
			if (pList[i].nPosition != -1)
				nWay = max(nWay, abs(ArcOrder(pList[i].nOrbital) - nHere));
		free(pList);
		nWay = max(nWay, 100);			// there may be positions that no satellite has been assigned to
	}
	return DISH_START_TIME + (DWORD)(nWay * 1200.0 / nSpeed);
}

static char * MoveTo(int nSatellite)
{
	ARCSATELLITE * p = &state.pSatellites[nSatellite];
	DWORD dwStart, dwTime = GetWayTime(p->nOrbital, settings.nSpeed);
	char szText[200], * szError;

	BlindScan_SetText("Preparing the motor, 18 V");
	szError = BlindScan_TuneForMotor();
	if (szError != NULL)
		return szError;
	BlindScan_Wait(500);
	if (BlindScan_IsStopping())
		return NULL;
	nDishOrbital = -1;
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
	nDishOrbital = p->nOrbital;
	GetTuner(szDishTuner);
	nDishMoves = Positioner_GetMoves();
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
static char * Peak(int nSatellite)
{
	ARCSATELLITE * pSatellite = &state.pSatellites[nSatellite];
	PEAK peak = {0};
	double dStart, dBest, dNow = 0;
	char szText[200], * szError;
	int nTurn;
	BOOL fBad = FALSE;

	BlindScan_SetText("Looking for the strongest signal");
	nPercentFirst = 0;
	nPercentPart = 25;
	szError = BlindScan_SearchHere(SCAN_HORIZONTAL, TRUE);
	if (szError == NULL && !BlindScan_IsStopping() && !BlindScan_GetStrongest(&peak.item))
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
		return MoveTo(nSatellite);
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

char * ArcScan_Run()
{
	SCANITEM strongest;
	char * szError = NULL;
	int i, nErrors = 0;

	if (nTuneItem != -1)
	{
		ArcScan_Lock();
		state.nCurrent = state.ppItems[nTuneItem]->nSatellite;
		strongest = state.ppItems[nTuneItem]->item;
		ArcScan_Unlock();
		szError = MoveTo(state.nCurrent);
		if (szError == NULL && !BlindScan_IsStopping())
			BlindScan_TuneAfter(&strongest);
		return szError;
	}
	for (i = 0; i < state.nSatellites && !BlindScan_IsStopping(); i++)
	{
		ARCSATELLITE * p = &state.pSatellites[i];

		ArcScan_Lock();
		state.nCurrent = i;
		nPercentFirst = nPercentPart = 0;
		ArcScan_Unlock();
		SetState(p, ARC_RUNNING, NULL);
		BlindScan_Clear();				// the dish leaves them
		szError = MoveTo(i);
		if (szError == NULL && !BlindScan_IsStopping() && settings.fPeak)
			szError = Peak(i);
		if (szError == NULL && !BlindScan_IsStopping())
		{
			nPercentFirst += nPercentPart;
			nPercentPart = 100 - nPercentFirst;
			szError = BlindScan_SearchHere(settings.nPolarity, FALSE);
		}
		SetState(p, BlindScan_IsStopping() ? ARC_STOPPED : szError != NULL ? ARC_FAILED : ARC_DONE, szError);
		// One satellite may be behind a tree, but when it goes on like this the tuner is the problem
		nErrors = szError != NULL ? nErrors + 1 : 0;
		if (nErrors == 2)
			break;
	}
	// The dish stays at the last satellite, so the transponder from before isn't there
	if (BlindScan_GetStrongest(&strongest) && strongest.fLocked)
		BlindScan_TuneAfter(&strongest);
	return nErrors > 0 && (nErrors == 2 || state.nSatellites == 1) ? szError : NULL;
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

void ArcScan_ItemDone(int nScanItem, SCANITEM * pNew)
{
	ARCITEM * p;
	int i;

	ArcScan_Lock();
	// The second search of a driver may have found it with other numbers
	for (i = state.nItems - 1; i >= 0 && !(state.ppItems[i]->nSatellite == state.nCurrent && state.ppItems[i]->nScanItem == nScanItem); i--)
		;
	if (i < 0 && state.nItems < MAX_ITEMS && (p = calloc(1, sizeof(ARCITEM))) != NULL)
	{
		i = state.nItems;
		state.ppItems[i] = p;
		p->nSatellite = state.nCurrent;
		p->nScanItem = nScanItem;
		p->nShown = -1;
		state.nItems++;
	}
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

// ---- Start ----

static int Check()
{
	int nResult = BlindScan_IsSupported();

	return nResult == SCAN_OK && !Positioner_IsSupported() ? SCAN_NOT_SUPPORTED : nResult;
}

int ArcScan_Start(const ARCSATELLITE * pSatellites, int nCount, const ARCSETTINGS * pSettings, BOOL fForce)
{
	ARCSATELLITE * pOldSatellites, * pNew;
	ARCITEM ** ppOldItems, ** ppNew;
	int nOld, i, nResult = Check();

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
	nTuneItem = -1;
	Retune_SetQuiet(TRUE);				// it runs for hours, no window must wait for an answer
	state.pSatellites = pNew;
	state.nSatellites = nCount;
	state.ppItems = ppNew;
	state.nItems = state.nCurrent = 0;
	state.fMoving = FALSE;
	nPercentFirst = nPercentPart = 0;
	fRunning = TRUE;
	// The lock keeps the thread of the scan waiting, so the old results can still come back
	nResult = BlindScan_StartArc(pSettings->nFrom, pSettings->nTo, pSettings->nPolarity, fForce);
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
	SCANITEM item;
	int nResult, nWay = ArcScan_GetWay(nItem);

	ArcScan_Lock();
	if (nItem < 0 || nItem >= state.nItems)
	{
		ArcScan_Unlock();
		return SCAN_BAD_ITEM;
	}
	item = state.ppItems[nItem]->item;
	ArcScan_Unlock();
	if (nWay == 0)
		return BlindScan_TuneFound(&item, fForce);
	nResult = Check();
	if (nResult != SCAN_OK)
		return nResult;
	if (BlindScan_IsActive())
		return SCAN_BUSY;
	ArcScan_GetSettings(&settings);
	nTuneItem = nItem;
	Retune_SetQuiet(TRUE);
	nPercentFirst = nPercentPart = 0;
	fRunning = TRUE;
	nResult = BlindScan_StartArc(settings.nFrom, settings.nTo, SCAN_BOTH, fForce);
	if (nResult != SCAN_OK)
		fRunning = FALSE;
	return nResult;
}

void ArcScan_DishIsThere()
{
	fDishIsThere = TRUE;
}

void ArcScan_Ended()
{
	fRunning = FALSE;
}

void ArcScan_GetStatus(char * szText, int nSize, int * pnPercent)
{
	SCANSTATE * p;

	ArcScan_Lock();
	if (state.nRun == 0 && !fRunning)
	{
		szText[0] = '\0';
		*pnPercent = 0;
	}
	else
	{
		p = BlindScan_Lock();
		*pnPercent = !fRunning ? 100 : state.nSatellites == 0 || nTuneItem != -1 ? 0 : (state.nCurrent * 100 + nPercentFirst + nPercentPart * p->nPercent / 100) / state.nSatellites;
		if (fRunning && state.nSatellites > 0)
		{
			char szOrbital[16];

			SatPosition_Format(szOrbital, state.pSatellites[state.nCurrent].nOrbital);
			if (nTuneItem == -1 && state.nSatellites > 1)
				_snprintf(szText, nSize, "Satellite %d of %d, %s: %s", state.nCurrent + 1, state.nSatellites, szOrbital, p->szMessage);
			else
				_snprintf(szText, nSize, "%s: %s", szOrbital, p->szMessage);
		}
		else
			_snprintf(szText, nSize, "%s", p->szMessage);
		szText[nSize - 1] = '\0';
		BlindScan_Unlock();
	}
	ArcScan_Unlock();
}
