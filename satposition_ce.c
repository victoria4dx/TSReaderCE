// satposition_ce.c - which satellite is stored at which position of the motor, see satposition_ce.h
//
// HKEY_CURRENT_USER\Software\TSReaderPro\MotorPositions\<source module> <device>, a DWORD with the position for each satellite. Its
// name is the orbital position as in the names of the satellite lists: 3020 is 58.0W
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include "TSReader.h"
#include "satposition_ce.h"

extern PVARIABLES v;

#define MAX_LIST 600

static HKEY OpenTunerOf(const char * szSource, int nIndex, BOOL fWrite)
{
	char szKey[256], szModule[128], * sz;
	HKEY hKey = NULL;

	sz = strrchr(szSource, '\\');
	lstrcpyn(szModule, sz != NULL ? sz + 1 : szSource, sizeof(szModule));
	if ((sz = strrchr(szModule, '.')) != NULL)
		*sz = '\0';
	if (szModule[0] == '\0')
		return NULL;
	_snprintf(szKey, sizeof(szKey), "Software\\TSReaderPro\\MotorPositions\\%s %d", szModule, nIndex);
	szKey[sizeof(szKey) - 1] = '\0';
	if (fWrite)
		RegCreateKeyEx(HKEY_CURRENT_USER, szKey, 0, NULL, 0, KEY_READ | KEY_WRITE, NULL, &hKey, NULL);
	else
		RegOpenKeyEx(HKEY_CURRENT_USER, szKey, 0, KEY_READ, &hKey);
	return hKey;
}

static HKEY OpenTuner(BOOL fWrite)
{
	return OpenTunerOf(v->szSourceName, v->ss.nSourceIndex, fWrite);
}

static int GetFrom(HKEY hKey, int nOrbital)	// closes it
{
	DWORD dwType, dwPosition = 0, dwSize = sizeof(dwPosition);
	char szValue[16];
	BOOL fFound;

	if (hKey == NULL)
		return -1;
	sprintf(szValue, "%04d", nOrbital);
	fFound = RegQueryValueEx(hKey, szValue, NULL, &dwType, (BYTE *)&dwPosition, &dwSize) == ERROR_SUCCESS && dwType == REG_DWORD && dwPosition <= MAX_MOTOR_POSITION;
	RegCloseKey(hKey);
	return fFound ? (int)dwPosition : -1;
}

BOOL SatPosition_Set(int nOrbital, int nPosition)
{
	HKEY hKey;
	DWORD dwPosition = nPosition;
	char szValue[16];
	LONG lResult;

	if (nOrbital < 0 || nOrbital > 3599 || nPosition < -1 || nPosition > MAX_MOTOR_POSITION || (hKey = OpenTuner(TRUE)) == NULL)
		return FALSE;
	sprintf(szValue, "%04d", nOrbital);
	if (nPosition == -1)
	{
		lResult = RegDeleteValue(hKey, szValue);
		if (lResult == ERROR_FILE_NOT_FOUND)
			lResult = ERROR_SUCCESS;
	}
	else
		lResult = RegSetValueEx(hKey, szValue, 0, REG_DWORD, (BYTE *)&dwPosition, sizeof(dwPosition));
	RegCloseKey(hKey);
	return lResult == ERROR_SUCCESS;
}

int SatPosition_Get(int nOrbital)
{
	return GetFrom(OpenTuner(FALSE), nOrbital);
}

static void Add(const char * szSource, int nIndex, SATPOSITION * pList, int * pnCount, int nOrbital, const char * szName)
{
	SATPOSITION * p = &pList[*pnCount];
	int i;

	if (*pnCount == MAX_LIST || nOrbital < 0 || nOrbital > 3600)
		return;
	nOrbital %= 3600;
	for (i = 0; i < *pnCount; i++)
	{
		// Several satellites can stand at the same place, but one that is only known by its position isn't another one
		if (pList[i].nOrbital == nOrbital && (szName[0] == '\0' || strcmp(pList[i].szName, szName) == 0))
			return;
	}
	p->nOrbital = nOrbital;
	lstrcpyn(p->szName, szName, sizeof(p->szName));
	p->nPosition = GetFrom(OpenTunerOf(szSource, nIndex, FALSE), nOrbital);
	(*pnCount)++;
}

static int __cdecl Compare(const void * p1, const void * p2)
{
	const SATPOSITION * a = p1, * b = p2;
	BOOL fWestA = a->nOrbital > 1800, fWestB = b->nOrbital > 1800;

	if (fWestA != fWestB)
		return fWestA - fWestB;
	if (a->nOrbital != b->nOrbital)
		return fWestA ? b->nOrbital - a->nOrbital : a->nOrbital - b->nOrbital;
	return lstrcmpi(a->szName, b->szName);
}

SATPOSITION * SatPosition_List(int * pnCount)
{
	return SatPosition_ListOf(v->szSourceName, v->ss.nSourceIndex, pnCount);
}

SATPOSITION * SatPosition_ListOf(const char * szSource, int nIndex, int * pnCount)
{
	SATPOSITION * pList = calloc(MAX_LIST, sizeof(SATPOSITION));
	char szFolder[MAX_PATH], szPath[MAX_PATH * 2], * sz;
	WIN32_FIND_DATA fd;
	HANDLE hFind;
	HKEY hKey;
	DWORD i;

	*pnCount = 0;
	if (pList == NULL)
		return NULL;
	GetModuleFileName(NULL, szFolder, sizeof(szFolder));
	if ((sz = strrchr(szFolder, '\\')) != NULL)
		*sz = '\0';
	sprintf(szPath, "%s\\Satellites\\*.ini", szFolder);
	hFind = FindFirstFile(szPath, &fd);
	if (hFind != INVALID_HANDLE_VALUE)
	{
		do
		{
			char szName[64];

			sprintf(szPath, "%s\\Satellites\\%s", szFolder, fd.cFileName);
			GetPrivateProfileString("SATTYPE", "2", "", szName, sizeof(szName), szPath);
			if (szName[0] != '\0' && strstr(szName, "dvb-c") == NULL)
				Add(szSource, nIndex, pList, pnCount, (int)GetPrivateProfileInt("SATTYPE", "1", -1, szPath), szName);
		} while (FindNextFile(hFind, &fd));
		FindClose(hFind);
	}
	if ((hKey = OpenTunerOf(szSource, nIndex, FALSE)) != NULL)
	{
		char szValue[32];
		DWORD dwLength;

		for (i = 0; dwLength = sizeof(szValue), RegEnumValue(hKey, i, szValue, &dwLength, NULL, NULL, NULL, NULL) == ERROR_SUCCESS; i++)
		{
			if (GetFrom(OpenTunerOf(szSource, nIndex, FALSE), atoi(szValue)) != -1)
				Add(szSource, nIndex, pList, pnCount, atoi(szValue), "");
		}
		RegCloseKey(hKey);
	}
	qsort(pList, *pnCount, sizeof(SATPOSITION), Compare);
	return pList;
}

void SatPosition_Format(char * szText, int nOrbital)
{
	int n = nOrbital > 1800 ? 3600 - nOrbital : nOrbital;

	sprintf(szText, "%d.%d%s", n / 10, n % 10, nOrbital > 1800 ? "W" : "E");
}
