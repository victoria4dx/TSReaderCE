// CCW.c - Constant Control Word plugin: the BISS key of a program is typed in and used for descrambling
//
// Works like the CCW.dll of 2017 and uses the same files, BISS.INI and DCW.INI in the program folder. In addition a key
// can be typed in with its checksum bytes (16 characters) and with spaces between the characters
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include "resource.h"

#define LIST_LENGTH 65536				// all names of the programs with a key
#define NAME_LENGTH 90				// struct TProgramm: TSReader writes long names over the two texts after the name
#define MDAPI_DVB_COMMAND 0x01020060

typedef struct { char szName[NAME_LENGTH]; } CHANNEL;		// the beginning of struct TProgramm
typedef struct { WORD wLength, wBuffer[32]; } DVB_COMMAND;

static HINSTANCE hDll, hApplication;
static HWND hWndMain;
static char szChannel[NAME_LENGTH + 1];
static BYTE bKey[2][8];				// even, odd; with checksums

BOOL WINAPI DllMain(HINSTANCE hInstance, DWORD dwReason, LPVOID lpv)
{
	if (dwReason == DLL_PROCESS_ATTACH)
		hDll = hInstance;
	return TRUE;
}

static void GetIniFile(char * szFile, char * szName)
{
	char * szEnd;

	GetModuleFileName(hApplication, szFile, MAX_PATH);
	szEnd = strrchr(szFile, '\\');
	strcpy(szEnd != NULL ? szEnd : szFile, szName);
}

// Takes the spaces out. Returns the number of digits, or -1 if there's something else in it or more than 32
static int GetDigits(char * szText, char * szDigits)
{
	int n = 0;

	for (; *szText; szText++)
	{
		if (isspace((BYTE)*szText) || (BYTE)*szText == 0xa0)
			continue;
		if (!isxdigit((BYTE)*szText) || n == 32)
			return -1;
		szDigits[n++] = *szText;
	}
	szDigits[n] = '\0';
	return n;
}

static BYTE GetByte(char * szDigits)
{
	int n = 0;

	sscanf(szDigits, "%2x", &n);
	return (BYTE)n;
}

static void SetChecksums(BYTE * p)
{
	p[3] = p[0] + p[1] + p[2];
	p[7] = p[4] + p[5] + p[6];
}

// 12 digits: the key without checksums; 16: with them; 32: two keys with them. FALSE if it's none of these.
// fChecksums tells if the checksums in the text are right; the ones in pKeys always are
static BOOL ParseKeys(char * szText, BYTE pKeys[2][8], BOOL * pfChecksums, BOOL * pfDual)
{
	char szDigits[33];
	int nLength = GetDigits(szText, szDigits), i;

	*pfChecksums = TRUE;
	*pfDual = nLength == 32;
	if (nLength != 12 && nLength != 16 && nLength != 32)
		return FALSE;
	for (i = 0; i < 16; i++)
	{
		if (nLength == 12)
			pKeys[i / 8][i % 8] = i % 4 == 3 ? 0 : GetByte(&szDigits[(i % 8 - (i % 8) / 4) * 2]);
		else
			pKeys[i / 8][i % 8] = GetByte(&szDigits[(nLength == 32 ? i : i % 8) * 2]);
	}
	for (i = 0; i < 2; i++)
	{
		BYTE b3 = pKeys[i][3], b7 = pKeys[i][7];

		SetChecksums(pKeys[i]);
		if (nLength != 12 && (b3 != pKeys[i][3] || b7 != pKeys[i][7]))
			*pfChecksums = FALSE;
	}
	return TRUE;
}

static void FormatKeys(char * szText, BYTE b[2][8], BOOL fDual)
{
	int i;

	szText[0] = '\0';
	for (i = 0; i < (fDual ? 16 : 8); i++)
		if (fDual || i % 4 != 3)
			sprintf(szText + strlen(szText), "%02x", b[i / 8][i % 8]);
}

static BOOL ReadKeys()
{
	static struct { char * szSection, * szFile; } ini[] = {{"BISSKEYS", "\\BISS.INI"}, {"DCWKEYS", "\\DCW.INI"}};
	int i;

	for (i = 0; i < 2; i++)
	{
		char szFile[MAX_PATH + 16], szText[128];
		BOOL fChecksums, fDual;
		BYTE b[2][8];

		GetIniFile(szFile, ini[i].szFile);
		GetPrivateProfileString(ini[i].szSection, szChannel, "", szText, sizeof(szText), szFile);
		if (szText[0] && ParseKeys(szText, b, &fChecksums, &fDual))
		{
			memcpy(bKey, b, sizeof(bKey));
			return TRUE;
		}
	}
	return FALSE;
}

static void SendKeys()
{
	int i, j;

	for (i = 0; i < 2; i++)
	{
		DVB_COMMAND cmd = {0};

		cmd.wLength = 7;
		cmd.wBuffer[0] = 0x0110;
		cmd.wBuffer[1] = 5;
		cmd.wBuffer[2] = i;			// 0: even, 1: odd
		for (j = 0; j < 4; j++)
			cmd.wBuffer[3 + j] = bKey[i][j * 2] << 8 | bKey[i][j * 2 + 1];
		SendMessage(hWndMain, WM_USER, MDAPI_DVB_COMMAND, (LPARAM)&cmd);
	}
}

// To the file, FALSE if that isn't possible
static BOOL WriteKeys(char * szName, BYTE b[2][8], BOOL fDual)
{
	char szKeys[33], szFile[MAX_PATH + 16];

	FormatKeys(szKeys, b, fDual);
	GetIniFile(szFile, fDual ? "\\DCW.INI" : "\\BISS.INI");
	if (!WritePrivateProfileString(fDual ? "DCWKEYS" : "BISSKEYS", szName, szKeys, szFile))
		return FALSE;
	if (fDual)
	{
		// The simple key comes first when they are read, so it would hide the new ones
		GetIniFile(szFile, "\\BISS.INI");
		WritePrivateProfileString("BISSKEYS", szName, NULL, szFile);
	}
	return TRUE;
}

static BOOL SaveKeys(HWND hDlg)
{
	char szText[256];
	BOOL fChecksums, fDual;
	BYTE b[2][8];

	GetDlgItemText(hDlg, IDC_KEY, szText, sizeof(szText));
	if (!ParseKeys(szText, b, &fChecksums, &fDual))
	{
		MessageBox(hDlg, "Keys must be 12 hexadecimal characters, or 16 characters with the checksum bytes (for simple BISS), "
						 "or 32 characters (for dual code word). Spaces between the characters don't matter.", "CCW", MB_ICONSTOP);
		return FALSE;
	}
	if (!fChecksums)
	{
		char szMessage[256];

		sprintf(szMessage, "The checksum bytes don't match the rest of the key, so it may have been mistyped. They should be %02X and %02X", b[0][3], b[0][7]);
		if (fDual)
			sprintf(szMessage + strlen(szMessage), " in the first, %02X and %02X in the second key", b[1][3], b[1][7]);
		strcat(szMessage, ".\n\nUse the key with the right checksum bytes?");
		if (MessageBox(hDlg, szMessage, "CCW", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
			return FALSE;
	}
	memcpy(bKey, b, sizeof(bKey));
	if (!WriteKeys(szChannel, b, fDual))
		MessageBox(hDlg, "The key can't be saved, it's only used until the program is changed.", "CCW", MB_ICONWARNING);
	return TRUE;
}

static INT_PTR CALLBACK KeyDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	switch (uMsg)
	{
	case WM_INITDIALOG:
		{
			char szText[33];

			SetDlgItemText(hDlg, IDC_PROGRAM, szChannel);
			FormatKeys(szText, bKey, memcmp(bKey[0], bKey[1], 8) != 0);
			SetDlgItemText(hDlg, IDC_KEY, szText);
			SendDlgItemMessage(hDlg, IDC_KEY, EM_LIMITTEXT, 200, 0);
			SendDlgItemMessage(hDlg, IDC_KEY, EM_SETSEL, 0, -1);
			SetFocus(GetDlgItem(hDlg, IDC_KEY));
		}
		return FALSE;
	case WM_COMMAND:
		if (LOWORD(wParam) == IDOK && SaveKeys(hDlg))
			EndDialog(hDlg, 1);
		else if (LOWORD(wParam) == IDCANCEL)
			EndDialog(hDlg, 0);
		return TRUE;
	}
	return FALSE;
}

// ---- Called by TSReader (MDInterface.c) ----
void On_Start(HINSTANCE hInstance, HWND hWnd, BOOL fLog, int nID, char * szHotKey, char * szVersion, int * pnReturn)
{
	hApplication = hInstance;
	hWndMain = hWnd;
	memset(bKey, 0, sizeof(bKey));
	szChannel[0] = '\0';
}

void On_Exit()
{
}

void On_Send_Dll_ID_Name(char * szName)
{
	strcpy(szName, "CCW");
}

void On_Channel_Change(CHANNEL channel)
{
	memcpy(szChannel, channel.szName, NAME_LENGTH);
	szChannel[NAME_LENGTH] = '\0';
	if (ReadKeys())
		SendKeys();
}

// Not a part of MDAPI: a key from the remote control of TSReader CE, without any window. fCurrent: the program is the selected one, so the
// key is used at once. Returns 0, 1: this isn't a key, 2: the checksum bytes are wrong and fForce isn't set, 3: it can't be saved
int On_Set_Key(char * szName, char * szKey, BOOL fForce, BOOL fCurrent)
{
	BOOL fChecksums, fDual, fSaved;
	char szProgram[NAME_LENGTH + 1];
	BYTE b[2][8];

	if (szName[0] == '\0' || !ParseKeys(szKey, b, &fChecksums, &fDual))
		return 1;
	if (!fChecksums && !fForce)
		return 2;
	lstrcpyn(szProgram, szName, sizeof(szProgram));
	fSaved = WriteKeys(szProgram, b, fDual);
	if (fCurrent)
	{
		strcpy(szChannel, szProgram);
		memcpy(bKey, b, sizeof(bKey));
		SendKeys();
	}
	return fSaved ? 0 : 3;
}

// Is there a key for this program in one of the files? Only the names are read, and only when a file has changed
BOOL On_Has_Key(char * szName)
{
	static struct { char * szSection, * szFile; FILETIME ft; char * szNames; } list[] = {{"BISSKEYS", "\\BISS.INI"}, {"DCWKEYS", "\\DCW.INI"}};
	static DWORD dwLast;
	static BOOL fRead;
	char szProgram[NAME_LENGTH + 1], * p;
	int i;

	lstrcpyn(szProgram, szName, sizeof(szProgram));
	if (!fRead || GetTickCount() - dwLast > 500)
	{
		for (i = 0; i < 2; i++)
		{
			char szFile[MAX_PATH + 16];
			WIN32_FILE_ATTRIBUTE_DATA data = {0};

			GetIniFile(szFile, list[i].szFile);
			GetFileAttributesEx(szFile, GetFileExInfoStandard, &data);
			if (list[i].szNames != NULL && CompareFileTime(&list[i].ft, &data.ftLastWriteTime) == 0)
				continue;
			if (list[i].szNames == NULL)
				list[i].szNames = malloc(LIST_LENGTH);
			if (list[i].szNames == NULL)
				continue;
			list[i].ft = data.ftLastWriteTime;
			list[i].szNames[0] = list[i].szNames[1] = '\0';
			GetPrivateProfileString(list[i].szSection, NULL, "", list[i].szNames, LIST_LENGTH, szFile);
		}
		fRead = TRUE;
		dwLast = GetTickCount();
	}
	for (i = 0; i < 2; i++)
		for (p = list[i].szNames; p != NULL && *p != '\0'; p += strlen(p) + 1)
			if (lstrcmpi(p, szProgram) == 0)
				return TRUE;
	return FALSE;
}

void On_Filter_Receive()
{
}

void On_Menu_Select(int nID)
{
	if (nID != ID_CCW_KEY)
		return;
	if (szChannel[0] == '\0')
		MessageBox(hWndMain, "Please select the program first by clicking a PMT entry in the tree view.", "CCW", MB_ICONINFORMATION);
	else if (DialogBox(hDll, MAKEINTRESOURCE(IDD_KEY), hWndMain, KeyDlgProc) == 1)
		SendKeys();
}
