// helper_257.c - functions of the source helper that TSReader 2.8.57 has and the 2008 source didn't
#define _WIN32_WINNT 0x0501
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "..\TSReader.h"
#include "resource.h"
#include "helper_257.h"

extern PVARIABLES v;
extern HANDLE hInstance;
extern char gszAppName[];

// ------------------------------------------------------------------------------------
// Tuning parameters of the command line, the schedule and the control server

static BOOL Usage(BOOL fQuiet, char * szUsage)
{
	if (!fQuiet)
		MessageBox(NULL, szUsage, gszAppName, MB_ICONSTOP);
	return FALSE;
}

// All values are numbers. Returns how many there are
static int GetNumbers(char * sz, int * pnValue, int nMaximum)
{
	int nCount = 0;

	while (nCount < nMaximum)
	{
		int nLength = 0;

		if (sscanf(sz, "%d%n", &pnValue[nCount], &nLength) != 1)
			break;
		sz += nLength;
		nCount++;
	}
	return nCount;
}

#define USAGE_CHANNEL "Usage for this source: freq\n\nfreq = frequency to tune in MHz or prefix with 0 for channel number, e.g. 022 for channel 22"

static BOOL ParseChannel(char * sz, BOOL fQuiet, int * pnFrequency, int (* GetFrequency)(int nChannel))
{
	int nValue;

	while (*sz == ' ')
		sz++;
	if (GetNumbers(sz, &nValue, 1) != 1)
		return Usage(fQuiet, USAGE_CHANNEL);
	*pnFrequency = *sz == '0' ? GetFrequency(nValue) : nValue;
	return TRUE;
}

BOOL SourceHelper_Parse_CommandLine_ATSC(char * szCommandLine, BOOL fQuiet, int * nFrequency)
{
	return ParseChannel(szCommandLine, fQuiet, nFrequency, SourceHelper_GetFrequencyFromATSCChannel);
}

BOOL SourceHelper_Parse_CommandLine_QAM(char * szCommandLine, BOOL fQuiet, int * nFrequency)
{
	return ParseChannel(szCommandLine, fQuiet, nFrequency, SourceHelper_GetFrequencyFromQAMChannel);
}

BOOL SourceHelper_Parse_CommandLine_DVBS(char * szCommandLine, BOOL fQuiet, int * nFrequency, int * nPolarity, int * nSymbolRate, int * nLNBFrequency, int * n22KHz, int * nDiSEqCInput)
{
	int n[6], nCount;

	SourceHelper_ConvertPolarity(szCommandLine);
	nCount = GetNumbers(szCommandLine, n, 6);
	if (nCount < 5)
		return Usage(fQuiet, "Usage for this source: freq pol sr lnbf 22khz {input}\n\nfreq = frequency to tune\npol = 0 vertical/RHCP 1 horizontal/LHCP\nsr = symbol rate\nlnbf = LNB frequency\n22k = 22KHz tone enable\ninput = select DiSEqC input number (1-4) - optional");
	*nFrequency = n[0];
	*nPolarity = n[1];
	*nSymbolRate = n[2];
	*nLNBFrequency = n[3];
	*n22KHz = n[4];
	if (nCount > 5)
		*nDiSEqCInput = n[5];
	return TRUE;
}

BOOL SourceHelper_Parse_CommandLine_DVBT(char * szCommandLine, BOOL fQuiet, int * nFrequency, BOOL * fSpectrumInversion, int * nBandwidth)
{
	int n[3];

	if (GetNumbers(szCommandLine, n, 3) < 3)
		return Usage(fQuiet, "Usage for this source: freq inversion bandwidth\n\nfreq = frequency to tune in KHz\ninversion = inverted spectrum (0 or 1)\nbandwidth = bandwidth of signal (0 = 6, 1 = 7, 2 = 8 MHz, 3 = 5 MHz, 4 = 4 MHz, 5 = 3 MHz, 6 = 2 MHz)");
	*nFrequency = n[0];
	*fSpectrumInversion = n[1];
	*nBandwidth = n[2];
	return TRUE;
}

// 2.8.57 wanted three values, so this always failed
BOOL SourceHelper_Parse_CommandLine_DVBC2(char * szCommandLine, BOOL fQuiet, int * nFrequency, int * nBandwidth)
{
	int n[2];

	if (GetNumbers(szCommandLine, n, 2) < 2)
		return Usage(fQuiet, "Usage for this source: freq bandwidth\n\nfreq = frequency to tune in KHz\nbandwidth = bandwidth of signal (0 = 6, 1 = 7, 2 = 8 MHz)");
	*nFrequency = n[0];
	*nBandwidth = n[1];
	return TRUE;
}

BOOL SourceHelper_Parse_CommandLine_DVBC(char * szCommandLine, BOOL fQuiet, int * nFrequency, int * nSymbolRate, int * nQAM, BOOL * fSpectrumInversion, int * nBandwidth)
{
	int n[5];

	if (GetNumbers(szCommandLine, n, 5) < 5)
		return Usage(fQuiet, "Usage for this source: freq sr QAM inversion bandwidth\n\nfreq = frequency to tune in KHz\nsr = symbol rate\nQAM = QAM Mode (0=QAM-16 1=QAM-32 2=QAM-64 3=QAM-128 4=QAM-256)\ninversion = inverted spectrum (0 or 1)\nbandwidth = bandwidth of signal (0 = 6, 1 = 7, 2 = 8 MHz)");
	*nFrequency = n[0];
	*nSymbolRate = n[1];
	*nQAM = n[2];
	*fSpectrumInversion = n[3];
	*nBandwidth = n[4];
	return TRUE;
}

BOOL SourceHelper_Parse_CommandLine_ADV(char * szCommandLine, BOOL fQuiet, int * nFrequency, int * nPolarity, int * nSymbolRate, int * nLNBFrequency, int * n22KHz, int * nADVModulationMode, int * nCodeRate, int * nDiSEqCInput)
{
	int n[8], nCount;

	SourceHelper_ConvertPolarity(szCommandLine);
	nCount = GetNumbers(szCommandLine, n, 8);
	if (nCount < 7)
		return Usage(fQuiet, "Usage for this source: freq pol sr lnbf 22khz mode fec {input}\n\nfreq = frequency to tune\npol = 0 vertical/RHCP 1 horizontal/LHCP\nsr = symbol rate\nlnbf = LNB frequency\n22k = 22KHz tone enable\nmode = modulation mode (see documentation)\nFEC = code rate selection (see documentation)\ninput = select DiSEqC input number (1-4) - optional");
	*nFrequency = n[0];
	*nPolarity = n[1];
	*nSymbolRate = n[2];
	*nLNBFrequency = n[3];
	*n22KHz = n[4];
	*nADVModulationMode = n[5];
	*nCodeRate = n[6];
	if (nCount > 7)
		*nDiSEqCInput = n[7];
	return TRUE;
}

// ------------------------------------------------------------------------------------
// Small functions

// The program doesn't use the event of CAPABILITIES_SIGNALLED. No module does either
HANDLE SourceHelper_GetSourceBufferEventHandle()
{
	return NULL;
}

void SourceHelper_OutputDebugString(char * szDebugString)
{
	if (szDebugString != NULL)
		OutputDebugString(szDebugString);
}

BOOL SourceHelper_RunningOnWine()
{
	HMODULE hNTDLL = GetModuleHandle("ntdll.dll");

	return hNTDLL != NULL && GetProcAddress(hNTDLL, "wine_get_version") != NULL;
}

// A line of the .csv file that the RTP sources keep for each stream
void SourceHelper_LogRTPLoss(char * szFilename, int nCount, __int64 lnTimeDifference)
{
	char szFile[MAX_PATH * 2];
	char szLine[128];
	int nLength;
	HANDLE hFile;
	DWORD dwWritten;
	SYSTEMTIME st;

	if (v == NULL || szFilename == NULL)
		return;
	nLength = lstrlen(v->szRTPLossFolder);
	_snprintf(szFile, sizeof(szFile) - 1, "%s%s%s", v->szRTPLossFolder, nLength > 0 && v->szRTPLossFolder[nLength - 1] != '\\' ? "\\" : "", szFilename);
	szFile[sizeof(szFile) - 1] = '\0';
	hFile = CreateFile(szFile, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (hFile == INVALID_HANDLE_VALUE)
		return;
	if (SetFilePointer(hFile, 0, NULL, FILE_END) == 0)
	{
		static char szHeader[] = {"Date,Time,Delta(ms),Count\r\n"};

		WriteFile(hFile, szHeader, sizeof(szHeader) - 1, &dwWritten, NULL);
	}
	GetSystemTime(&st);
	nLength = sprintf(szLine, "%04d/%02d/%02d,%02d:%02d:%02d;%03d,%I64u,%d\r\n", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, lnTimeDifference, nCount);
	WriteFile(hFile, szLine, nLength, &dwWritten, NULL);
	CloseHandle(hFile);
}

// SourceHelper_ReadLine for the file names in Unicode: the file has bytes. The end of the file ends the
// last line too, which 2.8.57 left without its zero
int SourceHelper_ReadLineW(HANDLE hFile, wchar_t * szBuffer, int nMaxLength)
{
	int nOutputPosition = 0;
	DWORD dwBytesRead;
	unsigned char c;

	while (nOutputPosition < nMaxLength - 2 && ReadFile(hFile, &c, 1, &dwBytesRead, NULL) && dwBytesRead == 1 && c != 0x0d)
	{
		if (c != 0x0a)
			szBuffer[nOutputPosition++] = c;
	}
	szBuffer[nOutputPosition] = 0;
	return nOutputPosition;
}

// ------------------------------------------------------------------------------------
// The satellite dialogs can be made higher and come back where they were

void SizeSatelliteLists(HWND hDlg)
{
	static int nLists[] = {IDC_TUNER_SATELLITE_LIST, IDC_TUNER_MUX_LIST};
	int i;

	for (i = 0; i < 2; i++)
	{
		HWND hList = GetDlgItem(hDlg, nLists[i]);
		RECT rcList, rcClient;
		int nHeight;

		if (hList == NULL)
			continue;
		GetClientRect(hDlg, &rcClient);
		GetWindowRect(hList, &rcList);
		MapWindowPoints(NULL, hDlg, (POINT *)&rcList, 2);
		nHeight = rcClient.bottom - rcList.top - 5;
		SetWindowPos(hList, NULL, 0, 0, rcList.right - rcList.left, nHeight > 0 ? nHeight : 0, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
	}
}

void RestoreSatelliteWindow(HWND hDlg)
{
	RECT rcNow, rcPrior;
	UINT uFlags = SWP_NOZORDER | SWP_NOACTIVATE;

	if (v->nPriorSatelliteListWidth <= 0 || v->nPriorSatelliteListHeight <= 0)
		return;
	GetWindowRect(hDlg, &rcNow);
	SetRect(&rcPrior, v->nPriorSatelliteListX, v->nPriorSatelliteListY, v->nPriorSatelliteListX + v->nPriorSatelliteListWidth, v->nPriorSatelliteListY + v->nPriorSatelliteListHeight);
	if ((rcPrior.left == 0 && rcPrior.top == 0) || MonitorFromRect(&rcPrior, MONITOR_DEFAULTTONULL) == NULL)
		uFlags |= SWP_NOMOVE;
	// The three dialogs share the size. The controls above the lists have to fit
	SetWindowPos(hDlg, NULL, rcPrior.left, rcPrior.top, max(rcPrior.right - rcPrior.left, rcNow.right - rcNow.left), max(rcPrior.bottom - rcPrior.top, (rcNow.bottom - rcNow.top) * 2 / 3), uFlags);
}

void SaveSatelliteWindow(HWND hDlg)
{
	RECT rc;

	if (IsIconic(hDlg) || !GetWindowRect(hDlg, &rc))
		return;
	v->nPriorSatelliteListX = rc.left;
	v->nPriorSatelliteListY = rc.top;
	v->nPriorSatelliteListWidth = rc.right - rc.left;
	v->nPriorSatelliteListHeight = rc.bottom - rc.top;
}

// ------------------------------------------------------------------------------------
// satellites.xml of Enigma receivers in the program's folder is used in place of the .ini files:
// <sat name="Astra 19.2E" flags="0" position="192">
//   <transponder frequency="10773000" symbol_rate="22000000" polarization="0" fec_inner="4" system="1" modulation="2"/>

// The value of an attribute between sz and szEnd as text of the Windows code page. szValue is empty without it
static BOOL XMLAttribute(char * sz, char * szEnd, char * szName, BOOL fUTF8, char * szValue, int nMaxLength)
{
	int nNameLength = lstrlen(szName);
	char szRaw[1024];
	wchar_t szWide[1024];
	int nLength = 0;
	char cQuote;

	szValue[0] = '\0';
	while (TRUE)
	{
		char * szStart;

		// name = "value"
		while (sz < szEnd && strchr(" \t\r\n", *sz) != NULL)
			sz++;
		szStart = sz;
		while (sz < szEnd && strchr("= \t\r\n", *sz) == NULL)
			sz++;
		if (sz >= szEnd)
			return FALSE;
		nLength = sz - szStart;
		while (sz < szEnd && *sz != '"' && *sz != '\'')
			sz++;
		if (sz >= szEnd)
			return FALSE;
		cQuote = *sz++;
		if (nLength == nNameLength && strncmp(szStart, szName, nLength) == 0)
			break;
		while (sz < szEnd && *sz != cQuote)
			sz++;
		sz++;
	}
	for (nLength = 0; sz < szEnd && *sz != cQuote && nLength < sizeof(szRaw) - 1; )
	{
		static struct {char * szEntity; char c;} entities[] = {{"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''}};
		int i;

		for (i = 0; i < 5 && strncmp(sz, entities[i].szEntity, lstrlen(entities[i].szEntity)); i++)
			;
		szRaw[nLength++] = i < 5 ? entities[i].c : *sz;
		sz += i < 5 ? lstrlen(entities[i].szEntity) : 1;
	}
	szRaw[nLength] = '\0';
	if (fUTF8)
	{
		MultiByteToWideChar(CP_UTF8, 0, szRaw, -1, szWide, sizeof(szWide) / sizeof(szWide[0]));
		WideCharToMultiByte(CP_ACP, 0, szWide, -1, szRaw, sizeof(szRaw), NULL, NULL);
	}
	lstrcpyn(szValue, szRaw, nMaxLength);
	return TRUE;
}

static int XMLNumber(char * sz, char * szEnd, char * szName, int nDefault)
{
	char szValue[32];

	return XMLAttribute(sz, szEnd, szName, FALSE, szValue, sizeof(szValue)) ? atoi(szValue) : nDefault;
}

static void AddTransponder(PSATELLITE pSatellite, char * sz, char * szEnd, BOOL fUTF8)
{
	static int nDVBS[] = {5, 0, 1, 2, 3, 4};							// fec_inner to the code rates of the dialog
	static int nDVBS2[] = {11, 3, 5, 6, 8, 11, 9, 4, 7, 10};
	int nFEC = XMLNumber(sz, szEnd, "fec_inner", 0);
	PMUX pMux;

	if ((pSatellite->nMuxCount & 31) == 0)
	{
		PMUX pNew = LocalAlloc(LPTR, (pSatellite->nMuxCount + 32) * sizeof(MUX));

		if (pNew == NULL)
			return;
		if (pSatellite->mux != NULL)
		{
			memcpy(pNew, pSatellite->mux, pSatellite->nMuxCount * sizeof(MUX));
			LocalFree(pSatellite->mux);
		}
		pSatellite->mux = pNew;
	}
	pMux = &pSatellite->mux[pSatellite->nMuxCount];
	pMux->nFrequency = XMLNumber(sz, szEnd, "frequency", 0) / 1000;
	pMux->nSymbolRate = XMLNumber(sz, szEnd, "symbol_rate", 0) / 1000;
	if (pMux->nFrequency <= 0)
		return;
	switch (XMLNumber(sz, szEnd, "polarization", 0))
	{
	case 0:
		lstrcpy(pMux->szPolarity, "H");
		break;
	case 2:
		lstrcpy(pMux->szPolarity, "L");
		break;
	case 3:
		lstrcpy(pMux->szPolarity, "R");
		break;
	default:
		lstrcpy(pMux->szPolarity, "V");
		break;
	}
	pMux->nTuneType = MUX_TUNE_TYPE_DVB;
	if (XMLNumber(sz, szEnd, "system", 0) == 1)
	{
		pMux->nModulationMode = ADV_MOD_DVBS2;
		pMux->nCodeRate = nFEC >= 0 && nFEC < sizeof(nDVBS2) / sizeof(nDVBS2[0]) ? nDVBS2[nFEC] : 11;
	}
	else
		pMux->nCodeRate = nFEC >= 0 && nFEC < sizeof(nDVBS) / sizeof(nDVBS[0]) ? nDVBS[nFEC] : 5;
	XMLAttribute(sz, szEnd, "provider", fUTF8, pMux->szMuxName, sizeof(pMux->szMuxName));
	pSatellite->nMuxCount++;
}

// TRUE if there are satellites
BOOL LoadSatellitesXML()
{
	char szFile[MAX_PATH];
	HANDLE hFile;
	DWORD dwSize, dwRead = 0;
	char * szXML, * sz;
	PSATELLITE pSatellite = NULL;
	BOOL fUTF8 = TRUE;
	int i;

	SourceHelper_GetTSReaderEXEDirectory(v->hInstance, szFile, sizeof(szFile) - 20);
	lstrcat(szFile, "\\satellites.xml");
	hFile = CreateFile(szFile, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if (hFile == INVALID_HANDLE_VALUE)
		return FALSE;
	dwSize = GetFileSize(hFile, NULL);
	szXML = dwSize < 64 * 1024 * 1024 ? LocalAlloc(LPTR, dwSize + 1) : NULL;
	if (szXML != NULL)
		ReadFile(hFile, szXML, dwSize, &dwRead, NULL);
	CloseHandle(hFile);
	if (szXML == NULL)
		return FALSE;

	sz = szXML;
	while ((sz = strchr(sz, '<')) != NULL)
	{
		char * szEnd;
		int nNameLength;

		if (strncmp(sz, "<!--", 4) == 0)
		{
			sz = strstr(sz, "-->");
			if (sz == NULL)
				break;
			continue;
		}
		// The end of the element. A value can have a > in it
		for (szEnd = ++sz; *szEnd != '\0' && *szEnd != '>'; szEnd++)
		{
			if (*szEnd == '"' || *szEnd == '\'')
			{
				char * szQuote = strchr(szEnd + 1, *szEnd);

				if (szQuote != NULL)
					szEnd = szQuote;
			}
		}
		nNameLength = strcspn(sz, " \t\r\n/>");
		if (nNameLength == 4 && strncmp(sz, "?xml", 4) == 0)
		{
			char szEncoding[32];

			if (XMLAttribute(sz + nNameLength, szEnd, "encoding", FALSE, szEncoding, sizeof(szEncoding)))
				fUTF8 = lstrcmpi(szEncoding, "utf-8") == 0;
		}
		else if (nNameLength == 3 && strncmp(sz, "sat", 3) == 0)
		{
			int nPosition = XMLNumber(sz + nNameLength, szEnd, "position", 0);

			pSatellite = NULL;
			for (i = 0; i < MAX_SATELLITES && v->sats[i].nOrbitalPosition != -1; i++)
				;
			if (i == MAX_SATELLITES)
				break;
			pSatellite = &v->sats[i];
			memset(pSatellite, 0, sizeof(SATELLITE));
			if (nPosition > 1800)
				nPosition -= 3600;
			pSatellite->nOrbitalPosition = abs(nPosition);
			pSatellite->fWest = nPosition < 0;
			XMLAttribute(sz + nNameLength, szEnd, "name", fUTF8, pSatellite->szName, sizeof(pSatellite->szName));
			v->nSatellites++;
		}
		else if (nNameLength == 11 && strncmp(sz, "transponder", 11) == 0 && pSatellite != NULL)
			AddTransponder(pSatellite, sz + nNameLength, szEnd, fUTF8);
		sz = szEnd;
	}
	LocalFree(szXML);

	for (i = 0; i < v->nSatellites; i++)
	{
		if (v->sats[i].nMuxCount)
			qsort(v->sats[i].mux, v->sats[i].nMuxCount, sizeof(MUX), SortMuxCompareFunction);
	}
	if (v->nSatellites)
		SortSatelliteList();
	return v->nSatellites != 0;
}
