// ui_257.c - interface and playback features ported from TSReader 2.8.57
#ifndef LITE
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include "TSReader.h"
#include "record_ce.h"
#include "resource.h"
#include "formatter.h"
#include "util.h"
#include "ui_257.h"
#include "record_257.h"
#include "source_257.h"

extern PVARIABLES v;
extern char gszAppName[];
extern char gszKeyName[64];
extern char gszProfilesKeyName[64];

void CursorWait(HWND hWnd);
void CursorNormal();
void UpdateMainStatusText(char * szText);
BOOL IsFileSource();
BOOL SourceHelper_myGetOpenFileName(OPENFILENAME * ofn);
BOOL CALLBACK VLCSettingsDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam);

// Dialogs that only show text and maybe a "don't show this again" box (its setting is in lParam)
static BOOL CALLBACK WarningDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	switch(uMsg)
	{
	case WM_INITDIALOG:
		SetWindowLong(hDlg, GWL_USERDATA, lParam);
		SetFocus(GetDlgItem(hDlg, IDOK));
		break;
	case WM_CLOSE:
		EndDialog(hDlg, FALSE);
		break;
	case WM_COMMAND:
		switch(LOWORD(wParam))
		{
		case IDOK:
		case IDCANCEL:
			{
				BOOL * pfDontShow = (BOOL *)GetWindowLong(hDlg, GWL_USERDATA);
				if (pfDontShow != NULL)
					*pfDontShow = IsDlgButtonChecked(hDlg, IDC_DONT_SHOW_AGAIN);
				EndDialog(hDlg, LOWORD(wParam) == IDOK);
			}
			break;
		}
		break;
	}
	return FALSE;
}

// ---- Parser options ----

static struct
{
	int nID;
	int nOffset;
} po[] =
{
	IDC_PARSER_DONT_SORT_PAT, offsetof(VARIABLES, fDontSortPAT),
	IDC_PARSER_KEEP_PAST_EIT, offsetof(VARIABLES, fKeepPastEITData),
	IDC_PARSER_IGNORE_CRC, offsetof(VARIABLES, fIgnoreTableCRCErrors),
	IDC_PARSER_IGNORE_DCII_80, offsetof(VARIABLES, fIgnorePMT800x0ff6),
	IDC_PARSER_IGNORE_EIT, offsetof(VARIABLES, fIgnoreEIT),
	IDC_PARSER_IGNORE_PMT_VERSION, offsetof(VARIABLES, fIgnorePMTVersionChanges),
	IDC_PARSER_IGNORE_65500, offsetof(VARIABLES, fIgnorePMT65500),
	IDC_PARSER_PLAIN_CA, offsetof(VARIABLES, fPlainCADescriptors),
	IDC_PARSER_SDT_CURRENT, offsetof(VARIABLES, fSDTOnlyForCurrentMux),
	IDC_PARSER_0X80_DCII, offsetof(VARIABLES, fStreamType0x80AlwaysDCIIVideo),
};

static BOOL CALLBACK ParserOptionsDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	int i;

	switch(uMsg)
	{
	case WM_INITDIALOG:
		for (i = 0; i < sizeof(po) / sizeof(po[0]); i++)
			CheckDlgButton(hDlg, po[i].nID, *(BOOL *)((BYTE *)v + po[i].nOffset) ? BST_CHECKED : BST_UNCHECKED);
		SetFocus(GetDlgItem(hDlg, IDOK));
		break;
	case WM_CLOSE:
		EndDialog(hDlg, FALSE);
		break;
	case WM_COMMAND:
		switch(LOWORD(wParam))
		{
		case IDOK:
			for (i = 0; i < sizeof(po) / sizeof(po[0]); i++)
				*(BOOL *)((BYTE *)v + po[i].nOffset) = IsDlgButtonChecked(hDlg, po[i].nID) == BST_CHECKED;
			EndDialog(hDlg, TRUE);
			break;
		case IDCANCEL:
			EndDialog(hDlg, FALSE);
			break;
		}
		break;
	}
	return FALSE;
}

void ParserOptions(HWND hWnd)
{
	DialogBox(v->hInstance, MAKEINTRESOURCE(IDD_PARSER_OPTIONS), hWnd, ParserOptionsDlgProc);
}

// ---- Find string in tables ----

#define FIND_MATCH_CASE 0x01
#define FIND_NO_NIT 0x02		// the tables are the ones left out, so that 0 is everything
#define FIND_NO_SDT 0x04
#define FIND_NO_EIT 0x08
#define FIND_NO_BAT 0x10
#define FIND_TABLES 4

static BOOL CALLBACK FindDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	switch(uMsg)
	{
	case WM_INITDIALOG:
		SendDlgItemMessage(hDlg, IDC_FIND_STRING, EM_LIMITTEXT, sizeof(v->szSearchString) - 1, 0);
		SetDlgItemText(hDlg, IDC_FIND_STRING, v->szSearchString);
		CheckDlgButton(hDlg, IDC_FIND_MATCH_CASE, (v->nSearchFlags & FIND_MATCH_CASE) != 0);
		CheckDlgButton(hDlg, IDC_FIND_NIT, (v->nSearchFlags & FIND_NO_NIT) == 0);
		CheckDlgButton(hDlg, IDC_FIND_SDT, (v->nSearchFlags & FIND_NO_SDT) == 0);
		CheckDlgButton(hDlg, IDC_FIND_EIT, (v->nSearchFlags & FIND_NO_EIT) == 0);
		CheckDlgButton(hDlg, IDC_FIND_BAT, (v->nSearchFlags & FIND_NO_BAT) == 0);
		EnableWindow(GetDlgItem(hDlg, IDOK), lstrlen(v->szSearchString) != 0);
		SendDlgItemMessage(hDlg, IDC_FIND_STRING, EM_SETSEL, 0, -1);
		SetFocus(GetDlgItem(hDlg, IDC_FIND_STRING));
		break;
	case WM_CLOSE:
		EndDialog(hDlg, FALSE);
		break;
	case WM_COMMAND:
		switch(LOWORD(wParam))
		{
		case IDC_FIND_STRING:
			if (HIWORD(wParam) == EN_CHANGE)
				EnableWindow(GetDlgItem(hDlg, IDOK), GetWindowTextLength((HWND)lParam) != 0);
			break;
		case IDOK:
			{
				int nFlags = 0;

				if (IsDlgButtonChecked(hDlg, IDC_FIND_MATCH_CASE))
					nFlags |= FIND_MATCH_CASE;
				if (!IsDlgButtonChecked(hDlg, IDC_FIND_NIT))
					nFlags |= FIND_NO_NIT;
				if (!IsDlgButtonChecked(hDlg, IDC_FIND_SDT))
					nFlags |= FIND_NO_SDT;
				if (!IsDlgButtonChecked(hDlg, IDC_FIND_EIT))
					nFlags |= FIND_NO_EIT;
				if (!IsDlgButtonChecked(hDlg, IDC_FIND_BAT))
					nFlags |= FIND_NO_BAT;
				if ((nFlags & ~FIND_MATCH_CASE) == (FIND_NO_NIT | FIND_NO_SDT | FIND_NO_EIT | FIND_NO_BAT))
				{
					MessageBox(hDlg, "You've selected to not search any tables!\nCan't search until you allow at least one table to be searched", gszAppName, MB_ICONSTOP);
					break;
				}
				GetDlgItemText(hDlg, IDC_FIND_STRING, v->szSearchString, sizeof(v->szSearchString));
				v->nSearchFlags = nFlags;
				EndDialog(hDlg, TRUE);
			}
			break;
		case IDCANCEL:
			EndDialog(hDlg, FALSE);
			break;
		}
		break;
	}
	return FALSE;
}

// Position of the search string in the text, -1 if it isn't there
static int FindSearchString(char * szText, BOOL fMatchCase)
{
	static char bLower[256];
	int nLength = lstrlen(v->szSearchString);
	int i, n;

	if (!bLower['A'])
	{
		for (i = 1; i < 256; i++)
			bLower[i] = (char)(DWORD)CharLower((LPSTR)(DWORD)i);
	}
	if (fMatchCase)
	{
		char * szFound = strstr(szText, v->szSearchString);
		return szFound != NULL ? szFound - szText : -1;
	}
	for (i = 0; szText[i]; i++)
	{
		for (n = 0; n < nLength; n++)
		{
			if (bLower[(BYTE)szText[i + n]] != bLower[(BYTE)v->szSearchString[n]])
				break;		// also at the end of the text
		}
		if (n == nLength)
			return i;
	}
	return -1;
}

// The text shown for an entry of one of the tables and its place in the tree. NULL if there's no such entry
static char * FormatTableEntry(int nTable, int nIndex, HTREEITEM * phItem)
{
	*phItem = NULL;
	switch(nTable)
	{
	case 0:
		if (v->pNITData[nIndex] != NULL && (*phItem = v->pNITData[nIndex]->hNITTreeItem) != NULL)
			return FormatNITEntry(nIndex, FALSE);
		break;
	case 1:
		if (v->pChannelData[nIndex] != NULL && (*phItem = v->pChannelData[nIndex]->hSDTTreeItem) != NULL)
			return FormatSDTEntry(nIndex, FALSE);
		break;
	case 2:
		if (v->pChannelData[nIndex] != NULL && v->pEvents[nIndex] != NULL && (*phItem = v->hEITTreeItem[nIndex]) != NULL)
			return FormatEITEntry(nIndex, EIT_FORMAT_PLAIN, FALSE);
		break;
	case 3:
		if ((*phItem = v->bat[nIndex].hTreeItem) != NULL)
			return FormatBAT(nIndex);
		break;
	}
	return NULL;
}

// Shows the entry and marks the string in the details
static void ShowFoundEntry(HTREEITEM hItem)
{
	HWND hTree = GetDlgItem(v->hDlgSIParser, IDC_SI_TREE);
	HWND hText = GetDlgItem(v->hDlgSIParser, IDC_SI_TEXT);
	int nLength;
	char * szText;

	TreeView_SelectItem(hTree, hItem);
	TreeView_SelectSetFirstVisible(hTree, hItem);
	nLength = GetWindowTextLength(hText);
	szText = LocalAlloc(LPTR, nLength + 1);
	if (szText == NULL)
		return;
	GetWindowText(hText, szText, nLength + 1);
	nLength = FindSearchString(szText, v->nSearchFlags & FIND_MATCH_CASE);
	LocalFree(szText);
	SetFocus(hText);
	if (nLength != -1)
	{
		SendMessage(hText, EM_SETSEL, nLength, nLength + lstrlen(v->szSearchString));
		SendMessage(hText, EM_SCROLLCARET, 0, 0);
	}
}

void FindInTables(HWND hWnd, BOOL fNext)
{
	static int nEntries[FIND_TABLES] = {MAX_TS_ENTRIES, MAX_EIT_CHANNEL_DATA, MAX_EIT_CHANNEL_DATA, MAX_BAT_ENTRIES};
	BOOL fFound = FALSE;

	if (!fNext || !v->szSearchString[0])
	{
		if (DialogBox(v->hInstance, MAKEINTRESOURCE(IDD_FIND_STRING), hWnd, FindDlgProc) != TRUE)
			return;
		v->nFindTable = v->nFindIndex = 0;
		fNext = FALSE;
	}

	CursorWait(hWnd);
	for (; v->nFindTable < FIND_TABLES && !fFound; )
	{
		if (!(v->nSearchFlags & (FIND_NO_NIT << v->nFindTable)))
		{
			while (v->nFindIndex < nEntries[v->nFindTable])
			{
				HTREEITEM hItem;
				char * szText = FormatTableEntry(v->nFindTable, v->nFindIndex++, &hItem);

				if (szText != NULL && FindSearchString(szText, v->nSearchFlags & FIND_MATCH_CASE) != -1)
				{
					ShowFoundEntry(hItem);
					fFound = TRUE;
					break;
				}
			}
		}
		if (!fFound)
		{
			v->nFindTable++;
			v->nFindIndex = 0;
		}
	}
	CursorNormal();

	if (!fFound)
	{
		v->nFindTable = v->nFindIndex = 0;		// the next one starts over
		MessageBox(hWnd, fNext ? "Unable to find any more occurrences of the string" : "Unable to find string", gszAppName, MB_ICONWARNING);
	}
}

// ---- Next and previous mux ----
// The tune dialogs (TSReader_SourceHelper) take the step, and accept themselves

void StepMux(HWND hWnd, int nStep)
{
	if (IsFileSource() || v->hSource == NULL)
	{
		UpdateMainStatusText("There's no list of muxes for this source");
		return;
	}
	if (Source_IsBusy())
		return;
	v->nMuxStep = nStep;
	PostMessage(hWnd, WM_COMMAND, ID_FILE_RESTART_SOURCE, 0);
}

// ---- Profile files ----
// They're registry hives, the same as TSReader 2.8.57 makes. Loading them as an application hive needs no administrator

typedef struct
{
	char szFolder[MAX_PATH];	// Windows puts its logs next to the hive, so it gets a folder
	char szFile[MAX_PATH];
	HKEY hKey;
} HIVE, *PHIVE;

static BOOL OpenHive(PHIVE pHive, char * szExisting)
{
	static int nCount;
	LONG lResult;

	memset(pHive, 0, sizeof(HIVE));
	GetTempPath(sizeof(pHive->szFolder) - 64, pHive->szFolder);
	wsprintf(pHive->szFolder + lstrlen(pHive->szFolder), "TSReader-%d-%d-%d", GetCurrentProcessId(), GetTickCount(), nCount++);
	if (!CreateDirectory(pHive->szFolder, NULL))
		return FALSE;
	wsprintf(pHive->szFile, "%s\\profiles", pHive->szFolder);
	if (szExisting != NULL)
	{
		if (!CopyFile(szExisting, pHive->szFile, TRUE))
			return FALSE;
		SetFileAttributes(pHive->szFile, FILE_ATTRIBUTE_NORMAL);
	}
	lResult = RegLoadAppKey(pHive->szFile, &pHive->hKey, KEY_ALL_ACCESS, REG_PROCESS_APPKEY, 0);
	if (lResult != ERROR_SUCCESS)
	{
		pHive->hKey = NULL;
		SetLastError(lResult);
		return FALSE;
	}
	return TRUE;
}

// Copies the hive to szSaveAs unless that's NULL and removes the temporary files. Keeps the last error
static BOOL CloseHive(PHIVE pHive, char * szSaveAs)
{
	BOOL fOK = TRUE;
	DWORD dwError = GetLastError();
	WIN32_FIND_DATA wfd;
	HANDLE hFind;
	char szTemp[MAX_PATH * 2];
	int i;

	if (pHive->hKey != NULL)
	{
		if (szSaveAs != NULL)
			RegFlushKey(pHive->hKey);
		RegCloseKey(pHive->hKey);
	}
	if (szSaveAs != NULL)
	{
		for (i = 0; i < 20; i++)	// until Windows has let go of it
		{
			fOK = CopyFile(pHive->szFile, szSaveAs, FALSE);
			dwError = GetLastError();
			if (fOK || dwError != ERROR_SHARING_VIOLATION)
				break;
			Sleep(100);
		}
		if (fOK)
			SetFileAttributes(szSaveAs, FILE_ATTRIBUTE_NORMAL);
	}

	// Only what's in the folder made by OpenHive
	wsprintf(szTemp, "%s\\*", pHive->szFolder);
	hFind = FindFirstFile(szTemp, &wfd);
	if (hFind != INVALID_HANDLE_VALUE)
	{
		do
		{
			if (wfd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
				continue;
			wsprintf(szTemp, "%s\\%s", pHive->szFolder, wfd.cFileName);
			SetFileAttributes(szTemp, FILE_ATTRIBUTE_NORMAL);
			for (i = 0; i < 10 && !DeleteFile(szTemp); i++)
				Sleep(50);
		} while (FindNextFile(hFind, &wfd));
		FindClose(hFind);
	}
	RemoveDirectory(pHive->szFolder);
	SetLastError(dwError);
	return fOK;
}

// TSReader for the default profile, TSReader-<name> for the others
static BOOL IsProfileKey(char * szKey)
{
	return strnicmp(szKey, "TSReader", 8) == 0 && (szKey[8] == '\0' || szKey[8] == '-');
}

// RegCopyTree also copies the permissions, which Windows refuses in an application hive
static LONG CopyKey(HKEY hSource, char * szSourceKey, HKEY hDest)
{
	HKEY hFrom;
	LONG lResult;
	DWORD dwIndex, dwValueLength, dwDataLength, dwMaxData = 0;
	BYTE * pData;
	static WCHAR wszName[16384];	// longest name of a value

	lResult = RegOpenKeyEx(hSource, szSourceKey, 0, KEY_READ, &hFrom);
	if (lResult != ERROR_SUCCESS)
		return lResult;
	RegQueryInfoKey(hFrom, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, &dwMaxData, NULL, NULL);
	pData = LocalAlloc(LPTR, dwMaxData * 2 + 16);
	if (pData == NULL)
		lResult = ERROR_NOT_ENOUGH_MEMORY;
	for (dwIndex = 0; lResult == ERROR_SUCCESS; dwIndex++)
	{
		DWORD dwType;

		dwValueLength = sizeof(wszName) / sizeof(WCHAR);
		dwDataLength = dwMaxData * 2 + 16;
		lResult = RegEnumValueW(hFrom, dwIndex, wszName, &dwValueLength, NULL, &dwType, pData, &dwDataLength);
		if (lResult == ERROR_SUCCESS)
			lResult = RegSetValueExW(hDest, wszName, 0, dwType, pData, dwDataLength);
	}
	if (lResult == ERROR_NO_MORE_ITEMS)
		lResult = ERROR_SUCCESS;
	if (pData != NULL)
		LocalFree(pData);
	for (dwIndex = 0; lResult == ERROR_SUCCESS; dwIndex++)
	{
		char szKey[256];
		HKEY hTo;

		dwValueLength = sizeof(szKey);
		if (RegEnumKeyEx(hFrom, dwIndex, szKey, &dwValueLength, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
			break;
		lResult = RegCreateKeyEx(hDest, szKey, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &hTo, NULL);
		if (lResult == ERROR_SUCCESS)
		{
			lResult = CopyKey(hFrom, szKey, hTo);
			RegCloseKey(hTo);
		}
	}
	RegCloseKey(hFrom);
	return lResult;
}

// Copies a key of the registry or a hive to one of the registry, which is replaced when all of it has been read
static LONG ReplaceProfileKey(HKEY hSource, char * szSourceKey, char * szParent, char * szKey)
{
	HKEY hParent, hNew;
	WCHAR wszKey[MAX_PATH];
	LONG lResult;

	lResult = RegCreateKeyEx(HKEY_CURRENT_USER, szParent, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &hParent, NULL);
	if (lResult != ERROR_SUCCESS)
		return lResult;
	RegDeleteTree(hParent, "~Import");
	lResult = RegCreateKeyEx(hParent, "~Import", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &hNew, NULL);
	if (lResult == ERROR_SUCCESS)
	{
		lResult = CopyKey(hSource, szSourceKey, hNew);
		RegCloseKey(hNew);
		if (lResult == ERROR_SUCCESS)
		{
			lResult = RegDeleteTree(hParent, szKey);
			if (lResult == ERROR_FILE_NOT_FOUND)
				lResult = ERROR_SUCCESS;
		}
		if (lResult == ERROR_SUCCESS)
		{
			MultiByteToWideChar(CP_ACP, 0, szKey, -1, wszKey, MAX_PATH);
			lResult = RegRenameKey(hParent, L"~Import", wszKey);
		}
		if (lResult != ERROR_SUCCESS)
			RegDeleteTree(hParent, "~Import");
	}
	RegCloseKey(hParent);
	return lResult;
}

// All the profiles below szParent to one file
static BOOL SaveProfiles(char * szParent, char * szFile)
{
	HIVE hive;
	HKEY hParent;
	LONG lResult;
	int i;

	lResult = RegOpenKeyEx(HKEY_CURRENT_USER, szParent, 0, KEY_READ, &hParent);
	if (lResult != ERROR_SUCCESS)
	{
		SetLastError(lResult);
		return FALSE;
	}
	if (!OpenHive(&hive, NULL))
	{
		CloseHive(&hive, NULL);
		RegCloseKey(hParent);
		return FALSE;
	}
	for (i = 0; lResult == ERROR_SUCCESS; i++)
	{
		char szKey[MAX_PATH];
		DWORD dwLength = sizeof(szKey);
		HKEY hProfile;

		if (RegEnumKeyEx(hParent, i, szKey, &dwLength, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
			break;
		if (!IsProfileKey(szKey))
			continue;
		lResult = RegCreateKeyEx(hive.hKey, szKey, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &hProfile, NULL);
		if (lResult == ERROR_SUCCESS)
		{
			lResult = CopyKey(hParent, szKey, hProfile);
			RegCloseKey(hProfile);
		}
	}
	RegCloseKey(hParent);
	SetLastError(lResult);
	return CloseHive(&hive, lResult == ERROR_SUCCESS ? szFile : NULL) && lResult == ERROR_SUCCESS;
}

static BOOL ProfileFileDialog(HWND hWnd, char * szFile, BOOL fSave)
{
	OPENFILENAME ofn;

	memset(&ofn, 0, sizeof(ofn));
	ofn.lStructSize = sizeof(ofn);
	ofn.hwndOwner = hWnd;
	ofn.hInstance = v->hInstance;
	ofn.lpstrFile = szFile;
	ofn.nMaxFile = MAX_PATH;
	ofn.lpstrFilter = "Profile Files (*.tsp)\0*.tsp\0\0";
	ofn.lpstrDefExt = "tsp";
	ofn.lpstrTitle = fSave ? "Export Profiles" : "Import Profiles";
	ofn.Flags = OFN_HIDEREADONLY | OFN_EXPLORER | OFN_NOCHANGEDIR | (fSave ? OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST : OFN_FILEMUSTEXIST);
	return fSave ? GetSaveFileName(&ofn) : GetOpenFileName(&ofn);
}

void ExportProfiles(HWND hWnd)
{
	char szFile[MAX_PATH] = {0};
	BOOL fOK;

	if (!ProfileFileDialog(hWnd, szFile, TRUE))
		return;
	CursorWait(hWnd);
	fOK = SaveProfiles(gszProfilesKeyName, szFile);
	CursorNormal();
	if (fOK)
		MessageBox(hWnd, "Profiles Exported", gszAppName, MB_ICONINFORMATION);
	else
	{
		char szTemp[128];
		wsprintf(szTemp, "Unable to export profiles - GLE %d", GetLastError());
		MessageBox(hWnd, szTemp, gszAppName, MB_ICONSTOP);
	}
}

BOOL ImportProfiles(HWND hWnd)
{
	HIVE hive;
	char szFile[MAX_PATH] = {0};
	char szTemp[1024];
	char szKey[MAX_PATH];
	DWORD dwLength;
	LONG lResult = ERROR_SUCCESS;
	int i, nProfiles = 0, nExisting = 0;

	if (!ProfileFileDialog(hWnd, szFile, FALSE))
		return FALSE;
	CursorWait(hWnd);
	if (!OpenHive(&hive, szFile))
	{
		CloseHive(&hive, NULL);
		CursorNormal();
		wsprintf(szTemp, "Unable to import profiles - GLE %d", GetLastError());
		MessageBox(hWnd, szTemp, gszAppName, MB_ICONSTOP);
		return FALSE;
	}

	// Ask before anything is replaced
	for (i = 0; dwLength = sizeof(szKey), RegEnumKeyEx(hive.hKey, i, szKey, &dwLength, NULL, NULL, NULL, NULL) == ERROR_SUCCESS; i++)
	{
		HKEY hKey;

		if (!IsProfileKey(szKey))
			continue;
		nProfiles++;
		wsprintf(szTemp, "%s\\%s", gszProfilesKeyName, szKey);
		if (RegOpenKeyEx(HKEY_CURRENT_USER, szTemp, 0, KEY_READ, &hKey) == ERROR_SUCCESS)
		{
			RegCloseKey(hKey);
			nExisting++;
		}
	}
	CursorNormal();
	if (nProfiles == 0)
	{
		CloseHive(&hive, NULL);
		MessageBox(hWnd, "There are no profiles in this file", gszAppName, MB_ICONSTOP);
		return FALSE;
	}
	if (nExisting)
	{
		wsprintf(szTemp, "This file has %d profile(s) and %d of them already exist here.\n\nImporting replaces the settings of those with the ones in the file. Would you like to continue?", nProfiles, nExisting);
		if (MessageBox(hWnd, szTemp, gszAppName, MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2) != IDYES)
		{
			CloseHive(&hive, NULL);
			return FALSE;
		}
	}

	CursorWait(hWnd);
	for (i = 0; lResult == ERROR_SUCCESS; i++)
	{
		dwLength = sizeof(szKey);
		if (RegEnumKeyEx(hive.hKey, i, szKey, &dwLength, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
			break;
		if (IsProfileKey(szKey))
			lResult = ReplaceProfileKey(hive.hKey, szKey, gszProfilesKeyName, szKey);
	}
	CloseHive(&hive, NULL);
	CursorNormal();
	if (lResult != ERROR_SUCCESS)
	{
		wsprintf(szTemp, "Unable to import profiles - GLE %d", lResult);
		MessageBox(hWnd, szTemp, gszAppName, MB_ICONSTOP);
		return FALSE;
	}
	MessageBox(hWnd, "Profiles Imported", gszAppName, MB_ICONINFORMATION);
	return TRUE;
}

// ---- Profiles on a removable drive (-g switch) ----
// 2.8.57 puts the profiles of the drive with the ones of the PC and removes all of them at the end. Here they
// have a registry key of their own while TSReader runs, so that the ones of the PC stay as they are

static char szRemovableRoot[4];		// "X:\"
static char szRemovableKey[] = {"Software\\TSReaderPro-Removable"};

static BOOL SaveProfilesToDrive(char * szParent)
{
	HKEY hParent;
	BOOL fOK = TRUE;
	int i;

	if (RegOpenKeyEx(HKEY_CURRENT_USER, szParent, 0, KEY_READ, &hParent) != ERROR_SUCCESS)
		return FALSE;
	for (i = 0; ; i++)
	{
		HIVE hive;
		LONG lResult;
		char szKey[MAX_PATH];
		char szFile[MAX_PATH + 16];
		DWORD dwLength = sizeof(szKey);

		if (RegEnumKeyEx(hParent, i, szKey, &dwLength, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
			break;
		if (!IsProfileKey(szKey))
			continue;
		wsprintf(szFile, "%s%s.profile", szRemovableRoot, szKey);
		if (!OpenHive(&hive, NULL))
		{
			CloseHive(&hive, NULL);
			fOK = FALSE;
			continue;
		}
		lResult = CopyKey(hParent, szKey, hive.hKey);
		if (!CloseHive(&hive, lResult == ERROR_SUCCESS ? szFile : NULL) || lResult != ERROR_SUCCESS)
			fOK = FALSE;
	}
	RegCloseKey(hParent);
	return fOK;
}

int RemovableDrive_Start(char * szCommandLine)
{
	WIN32_FIND_DATA wfd;
	HANDLE hFind;
	char szTemp[MAX_PATH + 16];
	char szEXE[MAX_PATH] = {0};
	int nProfiles = 0;

	while (*szCommandLine == ' ')
		szCommandLine++;
	if (szCommandLine[0] != '-' || szCommandLine[1] != 'g' || (szCommandLine[2] != '\0' && szCommandLine[2] != ' '))
		return 0;

	GetModuleFileName(NULL, szEXE, sizeof(szEXE) - 1);
	if (szEXE[1] == ':')
		wsprintf(szRemovableRoot, "%c:\\", szEXE[0]);
	if (!szRemovableRoot[0] || GetDriveType(szRemovableRoot) != DRIVE_REMOVABLE)
	{
		MessageBox(NULL, "The -g switch is used only when running TSReader from a removable drive", gszAppName, MB_ICONSTOP);
		szRemovableRoot[0] = '\0';
		return -1;
	}

	RegDeleteTree(HKEY_CURRENT_USER, szRemovableKey);
	wsprintf(szTemp, "%sTSReader*.profile", szRemovableRoot);
	hFind = FindFirstFile(szTemp, &wfd);
	if (hFind != INVALID_HANDLE_VALUE)
	{
		do
		{
			HIVE hive;
			LONG lResult = ERROR_SUCCESS;
			char * szExtension;

			wsprintf(szTemp, "%s%s", szRemovableRoot, wfd.cFileName);
			szExtension = strrchr(wfd.cFileName, '.');
			if (szExtension == NULL)
				continue;
			*szExtension = '\0';
			if (!IsProfileKey(wfd.cFileName))
				continue;
			if (!OpenHive(&hive, szTemp))
				lResult = GetLastError();
			else
				lResult = ReplaceProfileKey(hive.hKey, NULL, szRemovableKey, wfd.cFileName);
			CloseHive(&hive, NULL);
			if (lResult != ERROR_SUCCESS)
			{
				char szError[MAX_PATH + 128];

				// Going on would write an empty profile over the one that can't be read
				wsprintf(szError, "Unable to load the profile %s - GLE %d", szTemp, lResult);
				MessageBox(NULL, szError, gszAppName, MB_ICONSTOP);
				FindClose(hFind);
				RegDeleteTree(HKEY_CURRENT_USER, szRemovableKey);
				szRemovableRoot[0] = '\0';
				return -1;
			}
			nProfiles++;
		} while (FindNextFile(hFind, &wfd));
		FindClose(hFind);
	}
	if (nProfiles == 0)
	{
		if (MessageBox(NULL, "TSReader is running on a removable drive. Would you like to transfer your profiles\nfrom this PC onto the removable drive?", gszAppName, MB_ICONQUESTION | MB_YESNO) == IDYES)
		{
			HKEY hSource, hDest;

			if (RegOpenKeyEx(HKEY_CURRENT_USER, gszProfilesKeyName, 0, KEY_READ, &hSource) == ERROR_SUCCESS)
			{
				if (RegCreateKeyEx(HKEY_CURRENT_USER, szRemovableKey, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &hDest, NULL) == ERROR_SUCCESS)
				{
					CopyKey(hSource, NULL, hDest);
					RegCloseKey(hDest);
				}
				RegCloseKey(hSource);
			}
			SaveProfilesToDrive(szRemovableKey);
		}
	}
	lstrcpy(gszProfilesKeyName, szRemovableKey);
	wsprintf(gszKeyName, "%s\\TSReader", szRemovableKey);
	return 1;
}

void RemovableDrive_Stop()
{
	if (!szRemovableRoot[0])
		return;
	if (SaveProfilesToDrive(szRemovableKey))
		RegDeleteTree(HKEY_CURRENT_USER, szRemovableKey);
	else
		MessageBox(NULL, "Unable to save all of the profiles to the removable drive", gszAppName, MB_ICONSTOP);
	szRemovableRoot[0] = '\0';
}

// ---- Warnings ----

// The only thing the TBS source modules store for the whole machine is their entry in Windows' list of tuning spaces
// ("turbosight dvb-s", -t or -c), added at the first use. Current versions of Windows let every signed-in user add one.
static BOOL CanAddTuningSpaces()
{
	HKEY hKey;

	// Windows keeps the list in the 64-bit part of the registry, for 32-bit programs too
	if (RegOpenKeyEx(HKEY_LOCAL_MACHINE, "SOFTWARE\\Microsoft\\Multimedia\\TV\\Tuning Spaces", 0,
					 KEY_READ | KEY_SET_VALUE | KEY_CREATE_SUB_KEY | KEY_WOW64_64KEY, &hKey) != ERROR_SUCCESS)
		return FALSE;
	RegCloseKey(hKey);
	return TRUE;
}

BOOL CheckAdministratorMode(HWND hWnd)
{
	typedef BOOL (WINAPI * td_IsUserAnAdmin)();
	td_IsUserAnAdmin pIsUserAnAdmin;

	if (v->fAdminModeWarning || v->fQuietFromCommandLine || strstr(v->szSourceName, "TSReader_BDASource_TBS") == NULL)
		return TRUE;
	pIsUserAnAdmin = (td_IsUserAnAdmin)GetProcAddress(GetModuleHandle("shell32.dll"), "IsUserAnAdmin");
	if (pIsUserAnAdmin == NULL || pIsUserAnAdmin() || CanAddTuningSpaces())
		return TRUE;
	return DialogBoxParam(v->hInstance, MAKEINTRESOURCE(IDD_ADMIN_WARNING), hWnd, WarningDlgProc, (LPARAM)&v->fAdminModeWarning) == TRUE;
}

void CheckThumbnailThreads(HWND hWnd)
{
	SYSTEM_INFO si;
	int nThreads;

	if (v->fThumbnailThreadWarningShown || v->fQuietFromCommandLine)
		return;
	GetSystemInfo(&si);
	nThreads = min((int)si.dwNumberOfProcessors * 6, MAX_ES_PARSERS - 1);
	if (v->nMaximumThumbnailThreads >= nThreads)
		return;
	v->fThumbnailThreadWarningShown = TRUE;
	if (DialogBoxParam(v->hInstance, MAKEINTRESOURCE(IDD_THUMBNAIL_THREADS), hWnd, WarningDlgProc, 0) == TRUE)
		v->nMaximumThumbnailThreads = nThreads;
}

// For the files of a recording: a disk that is full or gone stops it with a message
BOOL WriteRecordFile(HANDLE hFile, void * pData, DWORD dwLength, DWORD * pdwWritten)
{
	if (Record_IsALP(hFile))
		return Record_WriteALP(hFile, pData, dwLength, pdwWritten);
	return WriteRecordData(hFile, pData, dwLength, pdwWritten);
}

BOOL WriteRecordData(HANDLE hFile, void * pData, DWORD dwLength, DWORD * pdwWritten)
{
	BOOL fOK;

	*pdwWritten = 0;
	fOK = WriteFile(hFile, pData, dwLength, pdwWritten, NULL);
	if (*pdwWritten != dwLength && v->fRecording && !v->fStradisActive && (!v->fDontWarnAboutRecordingErrors || Record_StartedHere()) && v->dwRecordingError == 0)
	{
		v->dwRecordingError = fOK ? ERROR_DISK_FULL : GetLastError();
		if (v->dwRecordingError == 0)
			v->dwRecordingError = ERROR_WRITE_FAULT;
		PostMessage(v->hWndMainWindow, WM_RECORDING_ERROR, 0, 0);
	}
	return fOK;
}

static BOOL CALLBACK RecordingErrorDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	if (uMsg == WM_INITDIALOG)
	{
		char szTemp[256] = {0};

		FormatMessage(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, v->dwRecordingError, 0, szTemp, sizeof(szTemp), NULL);
		if (!szTemp[0])
			wsprintf(szTemp, "Error %d", v->dwRecordingError);
		SetDlgItemText(hDlg, IDC_RECORDING_ERROR_TEXT, szTemp);
	}
	return WarningDlgProc(hDlg, uMsg, wParam, lParam);
}

void RecordingError(HWND hWnd)
{
	if (v->fRecording)
	{
		if (v->fRecordPIDMode)
			SendMessage(hWnd, WM_COMMAND, IDC_SI_PARSER_RECORD_PID, 0);
		else
			SendMessage(hWnd, WM_COMMAND, v->fRecordAllTS ? IDC_SI_PARSER_RECORD_ALL : IDC_SI_PARSER_RECORD, 0);
	}
	if (Record_Failed(v->dwRecordingError))		// by the remote control, which shows it
	{
		v->dwRecordingError = 0;
		return;
	}
	MessageBeep(MB_ICONSTOP);
	DialogBoxParam(v->hInstance, MAKEINTRESOURCE(IDD_RECORDING_ERROR), hWnd, RecordingErrorDlgProc, (LPARAM)&v->fDontWarnAboutRecordingErrors);
	v->dwRecordingError = 0;
}

// ---- Time of the EPG grid ----

int EPGGrid_GetTime(SYSTEMTIME * pst)
{
	int nYear = 0;

	GetSystemTime(pst);
	if (v->nEPGTimeSource == EPG_TIME_TDT && v->dvbtdt.nYear)
	{
		nYear = v->dvbtdt.nYear;
		pst->wMonth = v->dvbtdt.nMonth;
		pst->wDay = v->dvbtdt.nDay;
		pst->wHour = v->dvbtdt.nHour;
		pst->wMinute = v->dvbtdt.nMinute;
		pst->wSecond = v->dvbtdt.nSecond;
	}
	else if (v->nEPGTimeSource == EPG_TIME_TOT && v->dvbtot.nYear)
	{
		nYear = v->dvbtot.nYear;
		pst->wMonth = v->dvbtot.nMonth;
		pst->wDay = v->dvbtot.nDay;
		pst->wHour = v->dvbtot.nHour;
		pst->wMinute = v->dvbtot.nMinute;
		pst->wSecond = v->dvbtot.nSecond;
	}
	if (nYear)
	{
		FILETIME ft;

		pst->wYear = nYear;
		if (SystemTimeToFileTime(pst, &ft))
			return v->nEPGTimeSource;
		GetSystemTime(pst);		// not a date
	}
	return EPG_TIME_PC;
}

static BOOL CALLBACK EPGTimeSourceDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	static char * szSource[] = {"PC Time", "DVB TDT/ATSC STT", "DVB TOT"};
	SYSTEMTIME st;

	switch(uMsg)
	{
	case WM_INITDIALOG:
		CheckRadioButton(hDlg, IDC_EPG_TIME_PC, IDC_EPG_TIME_TOT, IDC_EPG_TIME_PC + v->nEPGTimeSource);
		SetDlgItemText(hDlg, IDC_EPG_TIME_ACTIVE, szSource[EPGGrid_GetTime(&st)]);
		SetFocus(GetDlgItem(hDlg, IDOK));
		break;
	case WM_CLOSE:
		EndDialog(hDlg, FALSE);
		break;
	case WM_COMMAND:
		switch(LOWORD(wParam))
		{
		case IDOK:
			if (IsDlgButtonChecked(hDlg, IDC_EPG_TIME_TDT))
				v->nEPGTimeSource = EPG_TIME_TDT;
			else if (IsDlgButtonChecked(hDlg, IDC_EPG_TIME_TOT))
				v->nEPGTimeSource = EPG_TIME_TOT;
			else
				v->nEPGTimeSource = EPG_TIME_PC;
			EndDialog(hDlg, TRUE);
			break;
		case IDCANCEL:
			EndDialog(hDlg, FALSE);
			break;
		}
		break;
	}
	return FALSE;
}

BOOL EPGGrid_TimeSourceDialog(HWND hWnd)
{
	if (v->nEPGTimeSource < EPG_TIME_PC || v->nEPGTimeSource > EPG_TIME_TOT)
		v->nEPGTimeSource = EPG_TIME_PC;
	return DialogBox(v->hInstance, MAKEINTRESOURCE(IDD_EPG_TIME_SOURCE), hWnd, EPGTimeSourceDlgProc) == TRUE;
}

// ---- Playback ----

// The first of the paths that exists, below either of the program folders. The first one of all if none does
static void FindProgram(char * szPath, char ** szPaths)
{
	char szFolder[MAX_PATH], szTemp[MAX_PATH * 2];
	int i, n;

	szPath[0] = '\0';
	for (i = 0; szPaths[i] != NULL; i++)
	{
		for (n = 0; n < 2; n++)
		{
			DWORD dwLength = GetEnvironmentVariable(n ? "ProgramFiles(x86)" : "ProgramW6432", szFolder, sizeof(szFolder));

			if (dwLength == 0 || dwLength >= sizeof(szFolder))
				lstrcpy(szFolder, "C:\\Program Files");
			if (lstrlen(szFolder) + lstrlen(szPaths[i]) + 2 > MAX_PATH)
				continue;
			wsprintf(szTemp, "%s\\%s", szFolder, szPaths[i]);
			if (szPath[0] == '\0')
				lstrcpy(szPath, szTemp);
			if (GetFileAttributes(szTemp) != INVALID_FILE_ATTRIBUTES)
			{
				lstrcpy(szPath, szTemp);
				return;
			}
		}
	}
}

void FindVLC(char * szPath)
{
	static char * szPaths[] = {"VideoLAN\\VLC\\vlc.exe", NULL};
	FindProgram(szPath, szPaths);
}

static void FindMosaicVLC(char * szPath)
{
	static char * szPaths[] = {"VideoLAN\\VLC11\\vlc.exe", NULL};
	FindProgram(szPath, szPaths);
}

static void FindPotPlayer(char * szPath)
{
	static char * szPaths[] = {"DAUM\\PotPlayer\\PotPlayerMini.exe", "DAUM\\PotPlayer\\PotPlayerMini64.exe", NULL};
	FindProgram(szPath, szPaths);
}

void PlaybackSettings_Init(HWND hDlg)
{
	SetDlgItemText(hDlg, IDC_VLC_MOSAIC_LOCATION, v->szVLCExeMosaicLocation);
	SetDlgItemText(hDlg, IDC_POTPLAYER_LOCATION, v->szPotPlayerExeLocation);
	SetDlgItemText(hDlg, IDC_FFPLAY_LOCATION, v->szFFPlayExeLocation);
	CheckRadioButton(hDlg, IDC_PLAYBACK_DEFAULT_VLC, IDC_PLAYBACK_DEFAULT_FFPLAY,
					 v->nPlaybackDefaultApp == PLAYER_POTPLAYER ? IDC_PLAYBACK_DEFAULT_POTPLAYER
					 : v->nPlaybackDefaultApp == PLAYER_FFPLAY ? IDC_PLAYBACK_DEFAULT_FFPLAY : IDC_PLAYBACK_DEFAULT_VLC);
}

static void BrowseProgram(HWND hDlg, int nID, char * szTitle)
{
	OPENFILENAME ofn;
	char szFile[MAX_PATH] = {0};

	GetDlgItemText(hDlg, nID, szFile, sizeof(szFile));
	if (GetFileAttributes(szFile) == INVALID_FILE_ATTRIBUTES)
		szFile[0] = '\0';
	memset(&ofn, 0, sizeof(ofn));
	ofn.lStructSize = sizeof(ofn);
	ofn.hwndOwner = hDlg;
	ofn.hInstance = v->hInstance;
	ofn.lpstrFile = szFile;
	ofn.nMaxFile = MAX_PATH;
	ofn.lpstrFilter = "Executables (*.exe)\0*.exe\0\0";
	ofn.lpstrTitle = szTitle;
	ofn.lpstrDefExt = "exe";
	ofn.Flags = OFN_HIDEREADONLY | OFN_EXPLORER;
	if (SourceHelper_myGetOpenFileName(&ofn) == TRUE)
		SetDlgItemText(hDlg, nID, szFile);
}

BOOL PlaybackSettings_Command(HWND hDlg, int nID)
{
	char szPath[MAX_PATH];

	switch(nID)
	{
	case IDC_VLC_MOSAIC_BROWSE:
		BrowseProgram(hDlg, IDC_VLC_MOSAIC_LOCATION, "Locate VLC.EXE for the mosaic");
		break;
	case IDC_VLC_MOSAIC_DEFAULT:
		FindMosaicVLC(szPath);
		SetDlgItemText(hDlg, IDC_VLC_MOSAIC_LOCATION, szPath);
		break;
	case IDC_POTPLAYER_BROWSE:
		BrowseProgram(hDlg, IDC_POTPLAYER_LOCATION, "Locate PotPlayerMini.EXE");
		break;
	case IDC_POTPLAYER_DEFAULT:
		FindPotPlayer(szPath);
		SetDlgItemText(hDlg, IDC_POTPLAYER_LOCATION, szPath);
		break;
	case IDC_FFPLAY_BROWSE:
		BrowseProgram(hDlg, IDC_FFPLAY_LOCATION, "Locate FFPLAY.EXE");
		break;
	case IDC_FFPLAY_DEFAULT:
		SetDlgItemText(hDlg, IDC_FFPLAY_LOCATION, "C:\\ffmpeg\\bin\\ffplay.exe");
		break;
	default:
		return FALSE;
	}
	return TRUE;
}

void PlaybackSettings_Save(HWND hDlg)
{
	if (GetDlgItem(hDlg, IDC_FFPLAY_LOCATION) == NULL)
		return;		// the page of the profile browser only has VLC
	GetDlgItemText(hDlg, IDC_VLC_MOSAIC_LOCATION, v->szVLCExeMosaicLocation, sizeof(v->szVLCExeMosaicLocation));
	GetDlgItemText(hDlg, IDC_POTPLAYER_LOCATION, v->szPotPlayerExeLocation, sizeof(v->szPotPlayerExeLocation));
	GetDlgItemText(hDlg, IDC_FFPLAY_LOCATION, v->szFFPlayExeLocation, sizeof(v->szFFPlayExeLocation));
	if (IsDlgButtonChecked(hDlg, IDC_PLAYBACK_DEFAULT_POTPLAYER))
		v->nPlaybackDefaultApp = PLAYER_POTPLAYER;
	else if (IsDlgButtonChecked(hDlg, IDC_PLAYBACK_DEFAULT_FFPLAY))
		v->nPlaybackDefaultApp = PLAYER_FFPLAY;
	else
		v->nPlaybackDefaultApp = PLAYER_VLC;
}

BOOL CheckPlayerLocation(HWND hWnd, int nPlayer)
{
	char * szLocation = nPlayer == PLAYER_FFPLAY ? v->szFFPlayExeLocation : v->szPotPlayerExeLocation;

	if (nPlayer == PLAYER_POTPLAYER && !szLocation[0])
	{
		char szPath[MAX_PATH];

		FindPotPlayer(szPath);
		if (GetFileAttributes(szPath) != INVALID_FILE_ATTRIBUTES)
			lstrcpy(szLocation, szPath);
	}
	while (!szLocation[0])
	{
		if (MessageBox(hWnd, nPlayer == PLAYER_FFPLAY ? "The FFmpeg/FFPlay executable location is not set. Please set on the following dialog"
					   : "The PotPlayer executable location is not set. Please set on the following dialog", gszAppName, MB_ICONWARNING | MB_OKCANCEL) == IDCANCEL)
			return FALSE;
		if (DialogBox(v->hInstance, MAKEINTRESOURCE(IDD_VLC_SETTINGS), hWnd, VLCSettingsDlgProc) != TRUE)
			return FALSE;
	}
	return TRUE;
}

int GetDefaultPlayerCommand()
{
	switch(v->nPlaybackDefaultApp)
	{
	case PLAYER_POTPLAYER:
		return ID_PLAYBACK_POTPLAYER;
	case PLAYER_FFPLAY:
		return ID_PLAYBACK_FFPLAY;
	}
	return ID_PLAYBACK_VLC_1;
}

// Puts a path with spaces in quotes
void BuildPlayerCommand(char * szCommand, int nSize, char * szEXE, char * szArguments)
{
	BOOL fQuote = strchr(szEXE, ' ') != NULL && szEXE[0] != '"' && GetFileAttributes(szEXE) != INVALID_FILE_ATTRIBUTES;

	_snprintf(szCommand, nSize - 1, fQuote ? "\"%s\" %s" : "%s %s", szEXE, szArguments);
	szCommand[nSize - 1] = '\0';
}

static HANDLE StartProgram(char * szCommand, DWORD * pdwProcessID)
{
	STARTUPINFO si;
	PROCESS_INFORMATION pi;
	char * szCopy = LocalAlloc(LPTR, lstrlen(szCommand) + 1);	// CreateProcess writes to it
	BOOL fOK;

	lstrcpy(szCopy, szCommand);
	memset(&si, 0, sizeof(si));
	si.cb = sizeof(si);
	fOK = CreateProcess(NULL, szCopy, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
	LocalFree(szCopy);
	if (!fOK)
		return NULL;
	CloseHandle(pi.hThread);
	*pdwProcessID = pi.dwProcessId;
	return pi.hProcess;
}

void StartPlayer(char * szCommand)
{
	if (v->hPlayerProcess != NULL)
		CloseHandle(v->hPlayerProcess);
	v->hPlayerProcess = StartProgram(szCommand, &v->dwPlayerProcessID);
	if (v->hPlayerProcess == NULL)
		MessageBox(v->hDlgSIParser, "Unable to start player - check location in the Playback/Settings dialog", gszAppName, MB_ICONSTOP);
}

// For the files of the archive viewer, which stays open next to the player
DWORD WINAPI LaunchVLCThread(LPVOID lpv)
{
	DWORD dwProcessID;
	HANDLE hProcess = StartProgram((char *)lpv, &dwProcessID);

	if (hProcess == NULL)
		MessageBox(v->hDlgSIParser, "Unable to start player - check location in the Playback/Settings dialog", gszAppName, MB_ICONSTOP);
	else
		CloseHandle(hProcess);
	return 0;
}

static BOOL CALLBACK ClosePlayerWindow(HWND hWnd, LPARAM lParam)
{
	DWORD dwProcessID;

	GetWindowThreadProcessId(hWnd, &dwProcessID);
	if (dwProcessID == (DWORD)lParam && IsWindowVisible(hWnd))
		PostMessage(hWnd, WM_CLOSE, 0, 0);
	return TRUE;
}

// Closes the player started above. 2.8.57 closes every VLC, also the ones of the user and of another TSReader
void StopPlayer()
{
	if (v->hPlayerProcess == NULL)
		return;
	if (WaitForSingleObject(v->hPlayerProcess, 0) == WAIT_TIMEOUT)
	{
		EnumWindows(ClosePlayerWindow, v->dwPlayerProcessID);
		if (WaitForSingleObject(v->hPlayerProcess, 3000) == WAIT_TIMEOUT)
			TerminateProcess(v->hPlayerProcess, 0);
	}
	CloseHandle(v->hPlayerProcess);
	v->hPlayerProcess = NULL;
}

// ---- Live mosaic ----
// The forwarder sends the video programs to this PC and VLC makes a mosaic of them

#define MOSAIC_PORT 3456
#define MOSAIC_WIDTH 320
#define MOSAIC_HEIGHT 240

// One clear video stream is enough
static BOOL HasClearVideo(int nPMTIndex)
{
	int i;

	for (i = 0; i < MAX_ESLIST_ENTRIES; i++)
	{
		int nPID = v->pat.pmt[nPMTIndex].es[i].nESPID;

		if (nPID == 0)
			break;
		switch(v->pat.pmt[nPMTIndex].es[i].nStreamType)
		{
		case 0x01:
		case 0x02:
		case 0x10:
		case 0x1b:
		case 0x24:
		case 0x80:
		case 0xea:
			if (!v->fPIDScrambled[nPID & 0x1fff])
				return TRUE;
			break;
		}
	}
	return FALSE;
}

void LiveMosaic(HWND hWnd)
{
	HKEY hKey;
	FILE * f;
	HANDLE hVLC;
	DWORD dwProcessID;
	char szKey[MAX_PATH * 2], szVLM[MAX_PATH + 64], szFolder[MAX_PATH], szArguments[MAX_PATH + 128], szCommand[MAX_PATH * 3];
	char szOrder[MAX_PAT_ENTRIES * 6 + 1] = {0};
	int i, nCount = 0, nRows, nColumns, nPort = MOSAIC_PORT;

	if (v->nPMTPID != v->nNullPID && v->pat.hPATTreeItem == NULL)
	{
		MessageBox(hWnd, "Please wait for PMT parsing to complete", gszAppName, MB_ICONWARNING);
		return;
	}
	for (i = 0; i < MAX_PAT_ENTRIES && v->pat.pmt[i].nPMTPID; i++)
		nCount += v->pat.pmt[i].nProgramNumber && HasClearVideo(i);
	if (nCount == 0)
	{
		MessageBox(hWnd, "There are no clear video programs to show", gszAppName, MB_ICONINFORMATION);
		return;
	}
	if (!v->szVLCExeMosaicLocation[0])
	{
		char szPath[MAX_PATH];

		FindMosaicVLC(szPath);
		if (GetFileAttributes(szPath) == INVALID_FILE_ATTRIBUTES)
		{
			MessageBox(hWnd, "The location of the VLC for the mosaic is not set. Please set it in the Playback/Settings dialog.\n\nThe mosaic needs a VLC 1.1: later versions no longer have the functions it uses.", gszAppName, MB_ICONWARNING);
			return;
		}
		lstrcpy(v->szVLCExeMosaicLocation, szPath);
	}
	if (!v->fLiveMosaicInfo
		&& DialogBoxParam(v->hInstance, MAKEINTRESOURCE(IDD_LIVE_MOSAIC), hWnd, WarningDlgProc, (LPARAM)&v->fLiveMosaicInfo) != TRUE)
		return;

	if (v->fForwarderEnabled)
		SendMessage(hWnd, WM_COMMAND, ID_FORWARD_FORWARDTOUDP, 0);	// it writes its settings when it stops
	wsprintf(szKey, lstrlen(v->szProfileName) ? "%s-%s\\Forwarder" : "%s%s\\Forwarder", gszKeyName, v->szProfileName);
	if (RegCreateKeyEx(v->hRegistryRoot, szKey, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &hKey, NULL) != ERROR_SUCCESS)
	{
		MessageBox(hWnd, "Unable to open forwarder registry", gszAppName, MB_ICONSTOP);
		return;
	}
	GetTempPath(MAX_PATH, szVLM);
	wsprintf(szVLM + lstrlen(szVLM), "TSReaderMain-%d.vlm", GetCurrentProcessId());
	f = fopen(szVLM, "w");
	if (f == NULL)
	{
		RegCloseKey(hKey);
		MessageBox(hWnd, "Unable to create temporary VLM file", gszAppName, MB_ICONSTOP);
		return;
	}

	for (i = 0; i < MAX_PAT_ENTRIES && v->pat.pmt[i].nPMTPID; i++)
	{
		int nProgram = v->pat.pmt[i].nProgramNumber;
		char szValue[64], szDestination[64];
		DWORD dwEnabled;

		if (nProgram == 0)
			continue;
		dwEnabled = HasClearVideo(i);
		wsprintf(szValue, "%05d_Enabled", nProgram);
		RegSetValueEx(hKey, szValue, 0, REG_DWORD, (BYTE *)&dwEnabled, sizeof(DWORD));
		if (!dwEnabled)
			continue;
		wsprintf(szValue, "%05d_Destination", nProgram);
		wsprintf(szDestination, "127.0.0.1:%d", nPort);
		RegSetValueEx(hKey, szValue, 0, REG_SZ, (BYTE *)szDestination, lstrlen(szDestination) + 1);
		fprintf(f, "new ch%d broadcast enabled\n", nProgram);
		fprintf(f, "setup ch%d input udp://@:%d\n", nProgram, nPort++);
		fprintf(f, "setup ch%d output #duplicate{dst=\"mosaic-bridge{id=%d,width=%d,height=%d}\"\n", nProgram, nProgram, MOSAIC_WIDTH, MOSAIC_HEIGHT);
		wsprintf(szOrder + lstrlen(szOrder), szOrder[0] ? ",%d" : "%d", nProgram);
	}
	nRows = nColumns = (int)sqrt((double)nCount);
	if (nRows * nColumns < nCount)
		nColumns++;
	if (nRows * nColumns < nCount)
		nRows++;
	SourceHelper_GetTSReaderEXEDirectory(v->hInstance, szFolder, sizeof(szFolder));
	fprintf(f, "new mosaic broadcast enabled\n"
			   "setup mosaic input fake://\n"
			   "setup mosaic option mosaic-position=1\n"
			   "setup mosaic option fake-caching=50\n"
			   "setup mosaic option fake-fps=\"24\"\n"
			   "setup mosaic option fake-deinterlace\n"
			   "setup mosaic output #transcode{deinterlace,sfilter=mosaic,vcodec=mp4v,vb=10000,acodec=none}:bridge-in{id-offset=100}:display\n");
	fprintf(f, "setup mosaic option mosaic-width=%d\nsetup mosaic option fake-width=%d\n", nColumns * MOSAIC_WIDTH, nColumns * MOSAIC_WIDTH);
	fprintf(f, "setup mosaic option mosaic-height=%d\nsetup mosaic option fake-height=%d\n", nRows * MOSAIC_HEIGHT, nRows * MOSAIC_HEIGHT);
	fprintf(f, "setup mosaic option mosaic-rows=%d\nsetup mosaic option mosaic-cols=%d\n", nRows, nColumns);
	fprintf(f, "setup mosaic option fake-file=\"%s\\mosaic.png\"\n", szFolder);
	fprintf(f, "setup mosaic option mosaic-order=\"%s\"\n", szOrder);
	for (i = 0; i < MAX_PAT_ENTRIES && v->pat.pmt[i].nPMTPID; i++)
	{
		if (v->pat.pmt[i].nProgramNumber && HasClearVideo(i))
			fprintf(f, "control ch%d play\n", v->pat.pmt[i].nProgramNumber);
	}
	fprintf(f, "control mosaic play\n");
	fclose(f);

	{
		DWORD dwMux = 0;

		RegSetValueEx(hKey, "InterfaceAddress", 0, REG_SZ, (BYTE *)"127.0.0.1", 10);
		RegSetValueEx(hKey, "MuxEnabled", 0, REG_DWORD, (BYTE *)&dwMux, sizeof(DWORD));
		RegCloseKey(hKey);
	}
	v->fAutomaticForwarding = TRUE;		// the setup dialog accepts itself
	SendMessage(hWnd, WM_COMMAND, ID_FORWARD_FORWARDTOUDP, 0);
	v->fAutomaticForwarding = FALSE;

	wsprintf(szArguments, "--vlm-conf \"%s\"", szVLM);
	BuildPlayerCommand(szCommand, sizeof(szCommand), v->szVLCExeMosaicLocation, szArguments);
	hVLC = StartProgram(szCommand, &dwProcessID);
	if (hVLC == NULL)
		MessageBox(hWnd, "Unable to start VLC - check the VLC for mosaic location in the Playback/Settings dialog", gszAppName, MB_ICONSTOP);
	else
		CloseHandle(hVLC);
}
#endif LITE
