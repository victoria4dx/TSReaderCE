// epg_257.c - Media Highway 2 EPG, XMLTV export and XMLTV feed ported from TSReader 2.8.57
#ifndef LITE
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include "TSReader.h"
#include "resource.h"
#include "util.h"
#include "cs_257.h"
#include "epg_257.h"
#include "charset_257.h"

extern PVARIABLES v;
extern char gszAppName[];

void UpdateMainStatusText(char * szText);
BOOL QuickFormatNIT(char * szBuffer, int nTransportStreamID, BOOL fLongVersion);
void CursorWait(HWND hWnd);
void CursorNormal();
char * DecodeContentNibbles(int content_nibble_level_1, int content_nibble_level_2);
void DecodeATSCContentAdvisoryDescriptor(char * szBuffer, BYTE * pDescriptor, BOOL fShortMode);
int SendControlResponse(char * szMessage, int nLength);
void CS__SendExportFile(char * szFilename);

// ---- Text ----

char * EPG_TextToXML(char * szText, int nCharSet, BOOL fUTF8)
{
	WCHAR * szWide = Text_ToWide(szText, nCharSet);
	int nWide = szWide != NULL ? lstrlenW(szWide) : 0, i;
	char * szOutput = LocalAlloc(LPTR, nWide * 10 + 1);
	char * pOutput = szOutput;

	if (szWide == NULL || szOutput == NULL)
	{
		LocalFree(szWide);
		return szOutput;
	}
	for (i = 0; i < nWide; i++)
	{
		unsigned int c = szWide[i];

		if (c < 0x20 || (c >= 0x7f && c < 0xa0) || c == 0xfffe || c == 0xffff)
			continue;					// also the emphasis codes
		if (c >= 0xd800 && c < 0xdc00 && i + 1 < nWide && szWide[i + 1] >= 0xdc00 && szWide[i + 1] < 0xe000)
			c = 0x10000 + ((c - 0xd800) << 10) + (szWide[++i] - 0xdc00);
		else if (c >= 0xd800 && c < 0xe000)
			continue;
		switch (c)
		{
		case '"':	lstrcpy(pOutput, "&quot;");	break;
		case '&':	lstrcpy(pOutput, "&amp;");	break;
		case '<':	lstrcpy(pOutput, "&lt;");	break;
		case '>':	lstrcpy(pOutput, "&gt;");	break;
		case ':':
			if (v->fKeepSpecialXMLCharacters)
				lstrcpy(pOutput, ":");
			break;
		default:
			if (c < 0x80 || (!fUTF8 && c < 0x100))
				*pOutput = (char)c;
			else if (!fUTF8)
				wsprintf(pOutput, "&#%u;", c);
			else if (c < 0x800)
			{
				pOutput[0] = (char)(0xc0 | c >> 6);
				pOutput[1] = (char)(0x80 | (c & 0x3f));
			}
			else if (c < 0x10000)
			{
				pOutput[0] = (char)(0xe0 | c >> 12);
				pOutput[1] = (char)(0x80 | (c >> 6 & 0x3f));
				pOutput[2] = (char)(0x80 | (c & 0x3f));
			}
			else
			{
				pOutput[0] = (char)(0xf0 | c >> 18);
				pOutput[1] = (char)(0x80 | (c >> 12 & 0x3f));
				pOutput[2] = (char)(0x80 | (c >> 6 & 0x3f));
				pOutput[3] = (char)(0x80 | (c & 0x3f));
			}
			break;
		}
		pOutput += lstrlen(pOutput);
	}
	LocalFree(szWide);
	return szOutput;
}

// ---- Events ----

// Adds an event unless the channel already has one at that time. Takes over the description
static void AddEvent(int nServiceID, PEITEVENT pEvent)
{
	PEITEVENT pCurrent, pLast = NULL, pNew = NULL;
	BOOL fFirst = FALSE;

	EnterCriticalSection(&v->csEIT);
	ExpireOldEITData(nServiceID);
	for (pCurrent = v->pEvents[nServiceID]; pCurrent != NULL; pCurrent = (PEITEVENT)pCurrent->dwNextEvent)
	{
		SYSTEMTIME * p1 = &pCurrent->stStartTime, * p2 = &pEvent->stStartTime;

		// The day of the week isn't always there
		if (p1->wYear == p2->wYear && p1->wMonth == p2->wMonth && p1->wDay == p2->wDay
			&& p1->wHour == p2->wHour && p1->wMinute == p2->wMinute && p1->wSecond == p2->wSecond)
			break;
		pLast = pCurrent;
	}
	if (pCurrent == NULL && !EventInPast(pEvent, v->fKeepPastEITData))
		pNew = LocalAlloc(LPTR, sizeof(EITEVENT));
	if (pNew != NULL)
	{
		memcpy(pNew, pEvent, sizeof(EITEVENT));
		pNew->dwNextEvent = 0;
		if (pLast == NULL)
			v->pEvents[nServiceID] = pNew;
		else
			pLast->dwNextEvent = (DWORD)pNew;
		fFirst = pLast == NULL;
		v->nEITEvents++;
#ifdef PRO
		if (v->fEPGSaveEnabled)
			SaveEPGData(pNew, nServiceID);
#endif PRO
	}
	LeaveCriticalSection(&v->csEIT);
	if (pNew == NULL)
		LocalFree(pEvent->szShortEventDescription);
	if (fFirst)
		PostMessage(v->hDlgSIParser, WM_USER + 2, SI_PARSER_EIT, nServiceID);
}

// ---- Media Highway 2 ----
// Channels and themes come first, then titles. Summaries belong to a title by their number.
// Written on the parser thread. A theme is complete before its flag is set, so others can read it.

static int nMHW2Channels, nMHW2ServiceID[256];
static BOOL fMHW2Themes;
static char szMHW2Theme[64 * 64][72];

void MHW2_Reset()
{
	nMHW2Channels = 0;
	fMHW2Themes = FALSE;
}

// nCategory is the number in the event: 0 is none, else the theme plus one
char * MHW2_GetCategory(int nCategory)
{
	if (!fMHW2Themes || nCategory < 1 || nCategory > 64 * 64)
		return "";
	return szMHW2Theme[nCategory - 1];
}

static int BCD(BYTE b) { return (b >> 4) * 10 + (b & 15); }

static void MHW2_Channels(BYTE * p, int nLength)
{
	int i, nCount;

	if (nMHW2Channels || nLength < 121)
		return;
	nCount = p[120];
	if (121 + nCount * 8 > nLength)
		return;
	for (i = 0; i < nCount; i++)
		nMHW2ServiceID[i] = p[121 + i * 8 + 4] << 8 | p[121 + i * 8 + 5];
	nMHW2Channels = nCount;
}

static BOOL MHW2_ThemeText(BYTE * p, int nLength, int nOffset, char * szText)
{
	int n;

	if (nOffset + 1 >= nLength)
		return FALSE;
	nOffset = (p[nOffset] << 8 | p[nOffset + 1]) + 3;
	if (nOffset >= nLength)
		return FALSE;
	n = p[nOffset] & 0x1f;
	if (nOffset + 1 + n > nLength)
		return FALSE;
	memcpy(szText, &p[nOffset + 1], n);
	szText[n] = '\0';
	return TRUE;
}

// A damaged table is dropped as a whole; it's repeated
static void MHW2_Themes(BYTE * p, int nLength)
{
	int i, j;

	if (fMHW2Themes || nLength < 5)
		return;
	memset(szMHW2Theme, 0, sizeof(szMHW2Theme));
	for (i = 0; i < p[4] && i < 64; i++)
	{
		int nOffset;
		char szMain[32], szSub[32];

		if (5 + i * 2 + 1 >= nLength)
			return;
		nOffset = (p[5 + i * 2] << 8 | p[6 + i * 2]) + 3;
		if (nOffset >= nLength || !MHW2_ThemeText(p, nLength, nOffset + 1, szMain))
			return;
		lstrcpy(szMHW2Theme[i * 64], szMain);
		for (j = 1; j <= (p[nOffset] & 0x3f); j++)
		{
			if (!MHW2_ThemeText(p, nLength, nOffset + 1 + j * 2, szSub))
				return;
			wsprintf(szMHW2Theme[i * 64 + j], "%s %s", szMain, szSub);
		}
	}
	fMHW2Themes = TRUE;
}

static void MHW2_Titles(BYTE * p, int nLength)
{
	int nPos = 18;
	int nTheme;

	if (!fMHW2Themes || !nMHW2Channels || nLength < 18)
		return;
	nTheme = p[7] & 0x0f;
	while (nPos + 22 <= nLength)
	{
		BYTE * e = &p[nPos];
		int nTitle = e[18] & 0x3f;
		int nDuration = e[16] << 4 | e[17] >> 4;
		int nYear, nMonth, nDay;
		EITEVENT event;

		if (nPos + 22 + nTitle > nLength)
			break;
		nPos += 22 + nTitle;
		if (e[0] >= nMHW2Channels || nMHW2ServiceID[e[0]] == 0)
			continue;
		memset(&event, 0, sizeof(event));
		ConvertDVBDate(e[11] << 8 | e[12], &nYear, &nMonth, &nDay);
		event.stStartTime.wYear = nYear;
		event.stStartTime.wMonth = nMonth;
		event.stStartTime.wDay = nDay;
		event.stStartTime.wHour = BCD(e[13]);
		event.stStartTime.wMinute = BCD(e[14]);
		event.stRunTime.wHour = nDuration / 60;
		event.stRunTime.wMinute = nDuration % 60;
		event.nSource = 0xff;
		event.nEventID = e[20 + nTitle] << 8 | e[21 + nTitle];
		event.nCategory = nTheme * 64 + (e[19 + nTitle] & 0x3f) + 1;
		memcpy(event.szEventName, &e[19], nTitle);
		if (event.stStartTime.wHour < 24 && event.stStartTime.wMinute < 60 && nMonth >= 1 && nMonth <= 12)
			AddEvent(nMHW2ServiceID[e[0]], &event);
	}
}

static void MHW2_Summary(BYTE * p, int nLength)
{
	int nPos, nLines, nEventID, nChannel;
	char szText[4096];
	int nText;

	if (!fMHW2Themes || !nMHW2Channels || nLength < 16)
		return;
	nEventID = p[3] << 8 | p[4];
	nText = p[14];
	if (15 + nText + 1 > nLength)
		return;
	memcpy(szText, &p[15], nText);
	nPos = 15 + nText;
	nLines = p[nPos++] & 0x0f;
	while (nLines-- && nPos < nLength)
	{
		int n = p[nPos++];

		if (nPos + n > nLength || nText + n + 2 > sizeof(szText))
			break;
		szText[nText++] = ' ';
		memcpy(&szText[nText], &p[nPos], n);
		nText += n;
		nPos += n;
	}
	szText[nText] = '\0';

	EnterCriticalSection(&v->csEIT);
	for (nChannel = 0; nChannel < nMHW2Channels; nChannel++)
	{
		PEITEVENT pEvent = v->pEvents[nMHW2ServiceID[nChannel]];

		for (; pEvent != NULL; pEvent = (PEITEVENT)pEvent->dwNextEvent)
		{
			if (pEvent->nEventID != nEventID || pEvent->nSource != 0xff || pEvent->szShortEventDescription != NULL)
				continue;
			pEvent->szShortEventDescription = LocalAlloc(LPTR, nText + 1);
			if (pEvent->szShortEventDescription != NULL)
				memcpy(pEvent->szShortEventDescription, szText, nText);
			pEvent->nFlags |= EIT_FLAG_MHW2_SUMMARY;
		}
	}
	LeaveCriticalSection(&v->csEIT);
}

void MHW2_Parse(BYTE * p, int nLength)
{
	while (nLength >= 3)
	{
		int nSection;

		if (p[0] == 0xff)
		{
			p++;
			nLength--;
			continue;
		}
		nSection = ((p[1] & 0x0f) << 8 | p[2]) + 3;
		if (nSection > nLength)
			break;
		if (p[0] == 0xc8 && nSection > 3 && p[3] == 0)
			MHW2_Channels(p, nSection);
		else if (p[0] == 0xc8 && nSection > 3 && p[3] == 1)
			MHW2_Themes(p, nSection);
		else if (p[0] == 0xe6)
			MHW2_Titles(p, nSection);
		else if (p[0] == 0x96)
			MHW2_Summary(p, nSection);
		p += nSection;
		nLength -= nSection;
	}
}

// ---- XMLTV export ----

typedef struct _tagOutput
{
	char * p;
	int nLength, nSize;
} OUTPUT;

static void Put(OUTPUT * pOut, const char * szFormat, ...)
{
	va_list args;
	int n;

	va_start(args, szFormat);
	n = _vscprintf(szFormat, args);
	va_end(args);
	if (pOut->nLength + n + 1 > pOut->nSize)
	{
		int nSize = (pOut->nLength + n + 1) * 2 + 4096;
		char * pNew = realloc(pOut->p, nSize);

		if (pNew == NULL)
			return;
		pOut->p = pNew;
		pOut->nSize = nSize;
	}
	va_start(args, szFormat);
	vsprintf(&pOut->p[pOut->nLength], szFormat, args);
	va_end(args);
	pOut->nLength += n;
}

static BOOL Flush(HANDLE hFile, OUTPUT * pOut)
{
	DWORD dwWritten = 0;
	BOOL fOK = pOut->nLength == 0 || (WriteFile(hFile, pOut->p, pOut->nLength, &dwWritten, NULL) && (int)dwWritten == pOut->nLength);

	pOut->nLength = 0;
	return fOK;
}

static WORD wRemap[65536];

static BOOL LoadRemapFile(char * szFile)
{
	FILE * f = fopen(szFile, "r");
	char szLine[256];

	if (f == NULL)
		return FALSE;
	memset(wRemap, 0, sizeof(wRemap));
	while (fgets(szLine, sizeof(szLine), f) != NULL)
	{
		int nFrom, nTo;

		// from=to;comment
		if (sscanf(szLine, " %d = %d", &nFrom, &nTo) == 2 && nFrom > 0 && nFrom < 65536 && nTo > 0 && nTo < 65536)
			wRemap[nFrom] = nTo;
	}
	fclose(f);
	return TRUE;
}

static char * XMLText(char * szText, int nCharSet)
{
	return EPG_TextToXML(szText, nCharSet, v->fXMLUTF8);
}

static void PutChannel(OUTPUT * pOut, int nChannel)
{
	int nID = v->fXMLTVRemap ? wRemap[nChannel] : nChannel;
	PEITCHANNELDATA pChannel = v->pChannelData[nChannel];

	if (pChannel == NULL)
		Put(pOut, v->fXMLTVExportScript ? "XMLTV <channel id=\"%d\"></channel>\r\n" : "<channel id=\"%d\">\r\n</channel>\r\n", nID);
	else
	{
		char szSignalInfo[128] = {0};
		char * szName = XMLText(pChannel->szShortName, 0);

		if (v->fXMLTVExportScript)
			Put(pOut, "XMLTV <channel id=\"%d-%s\"> <display-name lang=\"en\">%s</display-name> <transport-stream-ID>%d</transport-stream-ID></channel>\r\n",
				nID, szName, szName, pChannel->nTransportStreamID);
		else
		{
			QuickFormatNIT(szSignalInfo, pChannel->nTransportStreamID, FALSE);
			Put(pOut, "<channel id=\"%d-%s\">\r\n <display-name lang=\"en\">%s</display-name>\r\n <transport-stream-ID>%d</transport-stream-ID>\r\n <signal-info>%s</signal-info>\r\n</channel>\r\n",
				nID, szName, szName, pChannel->nTransportStreamID, szSignalInfo);
		}
		LocalFree(szName);
	}
}

static BYTE * FindDescriptor(PEITEVENT pEvent, BYTE nTag)
{
	int i;

	for (i = 0; i < MAX_EIT_EXTRA_DESCRIPTORS && pEvent->pExtraDescriptors[i] != NULL; i++)
	{
		if (pEvent->pExtraDescriptors[i][0] == nTag)
			return pEvent->pExtraDescriptors[i];
	}
	return NULL;
}

void EPG_GetRating(PEITEVENT pEvent, char * szRating, int nSize)
{
	BYTE * p;

	szRating[0] = '\0';
	if (v->nNetworkPID == 0x0010 && (p = FindDescriptor(pEvent, 0x55)) != NULL)
	{
		int i;

		for (i = 2; i + 4 <= p[1] + 2 && lstrlen(szRating) + 32 < nSize; i += 4)
		{
			char szTemp[32];

			if (p[i + 3] >= 1 && p[i + 3] <= 15)
				wsprintf(szTemp, "%s%c%c%c: %d years old", i > 2 ? ", " : "", p[i], p[i + 1], p[i + 2], p[i + 3] + 3);
			else
				wsprintf(szTemp, "%s%c%c%c: %s", i > 2 ? ", " : "", p[i], p[i + 1], p[i + 2], p[i + 3] ? "by broadcaster" : "undefined");
			lstrcat(szRating, szTemp);
		}
	}
	else if (v->nNetworkPID == 0x1ffb && (p = FindDescriptor(pEvent, 0x87)) != NULL)
	{
		static char szTemp[16 * 1024];

		szTemp[0] = '\0';
		DecodeATSCContentAdvisoryDescriptor(szTemp, p, TRUE);
		lstrcpyn(szRating, szTemp, nSize);
	}
}

static void FormatXMLTVTime(char * szOutput, SYSTEMTIME * pUTC, DWORD64 lnAdd)
{
	DWORD64 lnTime;
	SYSTEMTIME st, stLocal;

	SystemTimeToFileTime(pUTC, (FILETIME *)&lnTime);
	lnTime += lnAdd;
	if (v->nXMLTVTimeOffset)
		lnTime += (LONGLONG)v->nXMLTVTimeOffset * 60 * 10000000;
	FileTimeToSystemTime((FILETIME *)&lnTime, &st);
	if (!v->nXMLTVTimeOffset && !v->fXMLTVExportUTC && SystemTimeToTzSpecificLocalTime(NULL, &st, &stLocal))
		st = stLocal;
	wsprintf(szOutput, "%04d%02d%02d%02d%02d%02d%s", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
		     v->fXMLTVExportUTC && !v->nXMLTVTimeOffset ? " +0000" : "");
}

static int __cdecl CompareStart(const void * p1, const void * p2)
{
	FILETIME ft1, ft2;

	SystemTimeToFileTime(&(*(PEITEVENT *)p1)->stStartTime, &ft1);
	SystemTimeToFileTime(&(*(PEITEVENT *)p2)->stStartTime, &ft2);
	return CompareFileTime(&ft1, &ft2);
}

static void PutProgrammes(OUTPUT * pOut, int nChannel)
{
	PEITEVENT pEvent, * pSorted;
	char szChannel[1400], szSignalInfo[128] = {0};
	int nEvents = 0, i;
	int nID = v->fXMLTVRemap ? wRemap[nChannel] : nChannel;

	wsprintf(szChannel, "%d", nID);
	if (v->pChannelData[nChannel] != NULL)
	{
		char * szName = XMLText(v->pChannelData[nChannel]->szShortName, 0);

		sprintf(szChannel, "%d-%.1300s", nID, szName);
		LocalFree(szName);
		if (!v->fXMLTVExportScript && !v->fXMLTVNoSignalInfo)
			QuickFormatNIT(szSignalInfo, v->pChannelData[nChannel]->nTransportStreamID, FALSE);
	}

	EnterCriticalSection(&v->csEIT);
	for (pEvent = v->pEvents[nChannel]; pEvent != NULL; pEvent = (PEITEVENT)pEvent->dwNextEvent)
		nEvents++;
	pSorted = LocalAlloc(LPTR, (nEvents + 1) * sizeof(PEITEVENT));
	if (pSorted == NULL)
		nEvents = 0;
	else
	{
		for (i = 0, pEvent = v->pEvents[nChannel]; pEvent != NULL; pEvent = (PEITEVENT)pEvent->dwNextEvent)
			pSorted[i++] = pEvent;
		qsort(pSorted, nEvents, sizeof(PEITEVENT), CompareStart);
	}
	for (i = 0; i < nEvents; i++)
	{
		char szStart[32], szStop[32], szRating[1024];
		char * szTitle, * szShort, * szLong, * szRatingXML, * szCategory;
		BYTE * pContent;

		pEvent = pSorted[i];
		FormatXMLTVTime(szStart, &pEvent->stStartTime, 0);
		FormatXMLTVTime(szStop, &pEvent->stStartTime,
			            (DWORD64)(pEvent->stRunTime.wHour * 3600 + pEvent->stRunTime.wMinute * 60 + pEvent->stRunTime.wSecond) * 10000000);
		szTitle = XMLText(pEvent->szEventName, pEvent->nNameCharSet);
		szShort = XMLText(pEvent->szShortEventDescription != NULL ? pEvent->szShortEventDescription : "", pEvent->nShortCharSet);
		szLong = XMLText(pEvent->szLongEventDescription != NULL ? pEvent->szLongEventDescription : "", pEvent->nLongCharSet);
		EPG_GetRating(pEvent, szRating, sizeof(szRating));
		szRatingXML = XMLText(szRating, 0);
		if (pEvent->nCategory)
			szCategory = XMLText(MHW2_GetCategory(pEvent->nCategory), 0);
		else if (v->nNetworkPID == 0x0010 && (pContent = FindDescriptor(pEvent, 0x54)) != NULL && pContent[1] >= 2)
			szCategory = XMLText(DecodeContentNibbles(pContent[2] >> 4, pContent[2] & 15), 0);
		else
			szCategory = XMLText("", 0);

		if (v->fXMLTVExportScript)
			Put(pOut, "XMLTV <programme start=\"%s\" stop=\"%s\" channel=\"%s\"> <rating>%s</rating> <title>%s</title> <desc>%s%s%s</desc> <category>%s</category></programme>\r\n",
				szStart, szStop, szChannel, szRatingXML, szTitle[0] ? szTitle : " ",
				szShort, szShort[0] && szLong[0] ? " " : "", szLong, szCategory);
		else
		{
			Put(pOut, "<programme start=\"%s\" stop=\"%s\" channel=\"%s\">\r\n <title>%s</title>\r\n <desc>%s%s%s%s%s</desc>\r\n",
				szStart, szStop, szChannel, szTitle[0] ? szTitle : " ",
				szShort, szShort[0] && szLong[0] ? " " : "", szLong, szSignalInfo[0] ? "|" : "", szSignalInfo);
			if (szRatingXML[0])
				Put(pOut, " <rating>%s</rating>\r\n", szRatingXML);
			if (szCategory[0])
				Put(pOut, " <category>%s</category>\r\n", szCategory);
			Put(pOut, "</programme>\r\n");
		}
		LocalFree(szTitle);
		LocalFree(szShort);
		LocalFree(szLong);
		LocalFree(szRatingXML);
		LocalFree(szCategory);
	}
	LeaveCriticalSection(&v->csEIT);
	LocalFree(pSorted);
}

// With fQuiet there's no message box if the remap file can't be read
BOOL XMLTV_Export(HWND hWnd, HANDLE hFile, BOOL fQuiet)
{
	OUTPUT out = {0};
	int nChannel;
	BOOL fOK = TRUE;

	if (v->fXMLTVRemap && !LoadRemapFile(v->szXMLTVRemapFile))
	{
		if (!fQuiet)
			MessageBox(hWnd, "Unable to open map file", gszAppName, MB_ICONSTOP);
		return FALSE;
	}

	if (v->fXMLTVExportScript)
	{
		SYSTEMTIME st;

		GetSystemTime(&st);
		Put(&out, "XMLTV DATE %04d%02d%02d%02d%02d\r\n", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);
	}
	else
	{
		char * szGenerator = XMLText(v->szXMLTVGenerator, 0);
		char szCreator[MAX_PATH];
		char * p;

		lstrcpy(szCreator, v->szXMLTVCreator[0] ? v->szXMLTVCreator : "TSReader from COOLSTF.com");
		while ((p = strstr(szCreator, "--")) != NULL)
			*p = ' ';					// not allowed in a comment
		p = XMLText(szCreator, 0);
		Put(&out, "<?xml version=\"1.0\" encoding=\"%s\" ?>\r\n<!-- Created by %s -->\r\n<tv generator-info-name=\"%s\">\r\n",
			v->fXMLUTF8 ? "UTF-8" : "ISO-8859-1", p, szGenerator[0] ? szGenerator : "TSReader");
		LocalFree(p);
		LocalFree(szGenerator);
		if (v->fXMLTVChannelsFirst)
		{
			for (nChannel = 0; nChannel < MAX_EIT_CHANNEL_DATA; nChannel++)
			{
				if (v->pChannelData[nChannel] != NULL && (!v->fXMLTVRemap || wRemap[nChannel]))
					PutChannel(&out, nChannel);
			}
		}
	}

	for (nChannel = 0; nChannel < MAX_EIT_CHANNEL_DATA && fOK; nChannel++)
	{
		char szTemp[64];

		if (v->pEvents[nChannel] == NULL || (v->fXMLTVRemap && !wRemap[nChannel]))
			continue;
		wsprintf(szTemp, "XMLTV Export for channel %d", nChannel);
		UpdateMainStatusText(szTemp);
		if (v->fXMLTVExportScript || !v->fXMLTVChannelsFirst || v->pChannelData[nChannel] == NULL)
			PutChannel(&out, nChannel);
		PutProgrammes(&out, nChannel);
		fOK = Flush(hFile, &out);
	}
	if (!v->fXMLTVExportScript)
		Put(&out, "</tv>\r\n");
	if (!Flush(hFile, &out))
		fOK = FALSE;
	free(out.p);
	return fOK;
}

// The options under the save dialog
static UINT_PTR CALLBACK XMLTVHookProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	switch (uMsg)
	{
	case WM_INITDIALOG:
		CheckDlgButton(hDlg, IDC_XMLTV_REMAP, v->fXMLTVRemap);
		SetDlgItemText(hDlg, IDC_XMLTV_REMAP_FILE, v->szXMLTVRemapFile);
		SendDlgItemMessage(hDlg, IDC_XMLTV_REMAP_FILE, EM_LIMITTEXT, MAX_PATH - 1, 0);
		EnableWindow(GetDlgItem(hDlg, IDC_XMLTV_REMAP_FILE), v->fXMLTVRemap);
		CheckDlgButton(hDlg, IDC_XMLTV_SCRIPT, v->fXMLTVExportScript);
		CheckDlgButton(hDlg, IDC_XMLTV_UTC, v->fXMLTVExportUTC);
		CheckRadioButton(hDlg, IDC_XMLTV_ISO, IDC_XMLTV_UTF8, v->fXMLUTF8 ? IDC_XMLTV_UTF8 : IDC_XMLTV_ISO);
		CheckRadioButton(hDlg, IDC_XMLTV_MIXED, IDC_XMLTV_CHANNELS_FIRST, v->fXMLTVChannelsFirst ? IDC_XMLTV_CHANNELS_FIRST : IDC_XMLTV_MIXED);
		return TRUE;
	case WM_COMMAND:
		if (LOWORD(wParam) == IDC_XMLTV_REMAP)
			EnableWindow(GetDlgItem(hDlg, IDC_XMLTV_REMAP_FILE), IsDlgButtonChecked(hDlg, IDC_XMLTV_REMAP));
		break;
	case WM_NOTIFY:
		if (((NMHDR *)lParam)->code == CDN_FILEOK)
		{
			v->fXMLTVRemap = IsDlgButtonChecked(hDlg, IDC_XMLTV_REMAP);
			GetDlgItemText(hDlg, IDC_XMLTV_REMAP_FILE, v->szXMLTVRemapFile, sizeof(v->szXMLTVRemapFile));
			v->fXMLTVExportScript = IsDlgButtonChecked(hDlg, IDC_XMLTV_SCRIPT);
			v->fXMLTVExportUTC = IsDlgButtonChecked(hDlg, IDC_XMLTV_UTC);
			v->fXMLUTF8 = IsDlgButtonChecked(hDlg, IDC_XMLTV_UTF8);
			v->fXMLTVChannelsFirst = IsDlgButtonChecked(hDlg, IDC_XMLTV_CHANNELS_FIRST);
		}
		break;
	}
	return FALSE;
}

void XMLTV_ExportDialog(HWND hWnd)
{
	OPENFILENAME ofn;
	char szFile[MAX_PATH] = {0};
	HANDLE hFile;
	BOOL fOK;

	memset(&ofn, 0, sizeof(ofn));
	ofn.lStructSize = sizeof(ofn);
	ofn.hwndOwner = hWnd;
	ofn.lpstrFile = szFile;
	ofn.nMaxFile = sizeof(szFile);
	ofn.lpstrFilter = "XML Files (*.xml)\0*.xml\0All Files (*.*)\0*.*\0\0";
	ofn.lpstrTitle = "Export XMLTV Program Guide";
	ofn.lpstrDefExt = "xml";
	ofn.lpstrInitialDir = v->szXMLInitialDir;
	ofn.Flags = OFN_HIDEREADONLY | OFN_OVERWRITEPROMPT | OFN_EXPLORER | OFN_ENABLEHOOK | OFN_ENABLETEMPLATE;
	ofn.lpfnHook = XMLTVHookProc;
	ofn.lpTemplateName = MAKEINTRESOURCE(IDD_XMLTV_HOOK);
	ofn.hInstance = v->hInstance;
	if (myGetSaveFileName(&ofn) == FALSE)
		return;
	hFile = CreateFile(szFile, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (hFile == INVALID_HANDLE_VALUE)
	{
		MessageBox(hWnd, "Unable to open file for output", gszAppName, MB_ICONINFORMATION);
		return;
	}
	CursorWait(hWnd);
	fOK = XMLTV_Export(hWnd, hFile, FALSE);
	CloseHandle(hFile);
	CursorNormal();
	if (!fOK)
		DeleteFile(szFile);
}

// ---- Control server ----

static void Answer(char * szText) { SendControlResponse(szText, lstrlen(szText)); }

// Takes the next word, or a text in quotes, from the parameters
static BOOL NextWord(char ** pszText, char * szWord, int nSize)
{
	char * p = *pszText, * pEnd;
	char cEnd = ' ';

	while (*p == ' ')
		p++;
	if (*p == '"')
	{
		cEnd = '"';
		p++;
	}
	pEnd = strchr(p, cEnd);
	if (pEnd == NULL)
		pEnd = p + strlen(p);
	if (pEnd == p || pEnd - p >= nSize)
		return FALSE;
	memcpy(szWord, p, pEnd - p);
	szWord[pEnd - p] = '\0';
	*pszText = *pEnd ? pEnd + 1 : pEnd;
	return TRUE;
}

// EXPORT XMLTV-flags [remap file] [minutes] filename [command]
// The settings only count for this export; without flags the saved ones do
void CS__ExportXMLTV(int nFlags, char * szParameters)
{
	BOOL fUTC = v->fXMLTVExportUTC, fScript = v->fXMLTVExportScript, fRemap = v->fXMLTVRemap;
	char szRemap[MAX_PATH], szFile[MAX_PATH], szNumber[16], * szCommand = NULL;
	char szPath[MAX_PATH];
	BOOL fSend = FALSE, fOK;
	char * p = szParameters != NULL ? szParameters : "";
	HANDLE hFile;

	lstrcpy(szRemap, v->szXMLTVRemapFile);
	if (nFlags >= 0)
	{
		if ((nFlags & XMLTV_FLAG_REMAP) && !NextWord(&p, szRemap, sizeof(szRemap)))
		{
			Answer("578 Export XMLTV remap filename not provided\r\n");
			return;
		}
		if ((nFlags & XMLTV_FLAG_TIME_OFFSET) && (!NextWord(&p, szNumber, sizeof(szNumber)) || szNumber[strspn(szNumber, "+-0123456789")] || atoi(szNumber) < -1440 || atoi(szNumber) > 1440))
		{
			Answer("5xx Export XMLTV timezone offset not provided\r\n");
			return;
		}
	}
	if (nFlags < 0 && *p)
	{
		// As before: all the rest is the file name
		lstrcpyn(szFile, p, sizeof(szFile));
		if (szFile[0] == '"')
		{
			p = szFile;
			NextWord(&p, szFile, sizeof(szFile));
		}
	}
	else if (!NextWord(&p, szFile, sizeof(szFile)))
	{
		if (GetTempPath(sizeof(szPath), szPath) == 0 || GetTempFileName(szPath, "TSR", 0, szFile) == 0)
		{
			Answer("520 Unable to open export file\r\n");
			return;
		}
		fSend = TRUE;
	}
	if (nFlags >= 0 && (nFlags & XMLTV_FLAG_COMMAND))
	{
		while (*p == ' ')
			p++;
		if (fSend || !*p)
		{
			if (fSend)
				DeleteFile(szFile);
			Answer("579 Export XMLTV post-export command not found\r\n");
			return;
		}
		// Running programs is only for those who gave the password
		if (!v->szControlServerPassword[0])
		{
			Answer("579 Export XMLTV post-export command needs a Control Server password\r\n");
			return;
		}
		szCommand = p;
	}

	hFile = CreateFile(szFile, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (hFile == INVALID_HANDLE_VALUE)
	{
		Answer("520 Unable to open export file\r\n");
		return;
	}
	{
		char szSavedRemap[MAX_PATH];

		lstrcpy(szSavedRemap, v->szXMLTVRemapFile);
		if (nFlags >= 0)
		{
			v->fXMLTVExportUTC = (nFlags & XMLTV_FLAG_UTC) != 0;
			v->fXMLTVExportScript = (nFlags & XMLTV_FLAG_SCRIPT) != 0;
			v->fXMLTVRemap = (nFlags & XMLTV_FLAG_REMAP) != 0;
			v->fXMLTVNoSignalInfo = (nFlags & XMLTV_FLAG_NO_SIGNAL_INFO) != 0;
			v->nXMLTVTimeOffset = (nFlags & XMLTV_FLAG_TIME_OFFSET) ? atoi(szNumber) : 0;
			lstrcpy(v->szXMLTVRemapFile, szRemap);
		}
		fOK = XMLTV_Export(v->hWndMainWindow, hFile, TRUE);
		v->fXMLTVExportUTC = fUTC;
		v->fXMLTVExportScript = fScript;
		v->fXMLTVRemap = fRemap;
		v->fXMLTVNoSignalInfo = FALSE;
		v->nXMLTVTimeOffset = 0;
		lstrcpy(v->szXMLTVRemapFile, szSavedRemap);
	}
	CloseHandle(hFile);
	if (!fOK)
	{
		DeleteFile(szFile);
		Answer("520 Unable to open the remap file or to write the export file\r\n");
		return;
	}
	if (fSend)
		CS__SendExportFile(szFile);
	Answer("309 Data exported\r\n");
	if (szCommand != NULL)
		WinExec(szCommand, SW_SHOW);
}

// Replaces the five standard entities and numbers up to 255
static void Unescape(char * szText)
{
	static struct { char * szName; char c; } entity[] = { {"&quot;", '"'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&apos;", '\''}, {"&amp;", '&'} };
	char * pIn = szText, * pOut = szText;

	while (*pIn)
	{
		int i, nNumber, n = 0;

		for (i = 0; i < 5; i++)
		{
			if (strncmp(pIn, entity[i].szName, strlen(entity[i].szName)) == 0)
				break;
		}
		if (i < 5)
		{
			*pOut++ = entity[i].c;
			pIn += strlen(entity[i].szName);
		}
		else if (sscanf(pIn, "&#%d;%n", &nNumber, &n) == 1 && n > 0 && nNumber >= 32)
		{
			*pOut++ = nNumber < 256 ? (char)nNumber : '?';
			pIn += n;
		}
		else
			*pOut++ = *pIn++;
	}
	*pOut = '\0';
}

// name="value" in the first tag
static BOOL GetAttribute(char * szText, char * szName, char * szValue, int nSize)
{
	char szFind[40], * p, * pEnd, * pTag = strchr(szText, '>');

	wsprintf(szFind, " %s=\"", szName);
	p = strstr(szText, szFind);
	if (p == NULL || (pTag != NULL && p > pTag))
		return FALSE;
	p += lstrlen(szFind);
	pEnd = strchr(p, '"');
	if (pEnd == NULL || pEnd - p >= nSize)
		return FALSE;
	memcpy(szValue, p, pEnd - p);
	szValue[pEnd - p] = '\0';
	Unescape(szValue);
	return TRUE;
}

// <name ...>value</name>; too long values are cut
static BOOL GetElement(char * szText, char * szName, char * szValue, int nSize)
{
	char szFind[40], * p, * pEnd;
	int n;

	szValue[0] = '\0';
	wsprintf(szFind, "<%s", szName);
	for (p = szText; (p = strstr(p, szFind)) != NULL; p++)
	{
		if (p[lstrlen(szFind)] == '>' || p[lstrlen(szFind)] == ' ')
			break;
	}
	if (p == NULL || (p = strchr(p, '>')) == NULL)
		return FALSE;
	p++;
	wsprintf(szFind, "</%s>", szName);
	pEnd = strstr(p, szFind);
	if (pEnd == NULL)
		return FALSE;
	n = min((int)(pEnd - p), nSize - 1);
	memcpy(szValue, p, n);
	szValue[n] = '\0';
	Unescape(szValue);
	return TRUE;
}

// YYYYMMDDhhmm[ss][ +hhmm] to UTC. Without a zone it's UTC, as in 2.8.57
static BOOL ParseXMLTVTime(char * szText, DWORD64 * plnTime)
{
	SYSTEMTIME st = {0};
	int nDigits = (int)strspn(szText, "0123456789"), nYear, nMonth, nDay, nHour, nMinute, nSecond = 0, nZone;
	char cSign;

	if ((nDigits != 12 && nDigits != 14) || sscanf(szText, "%4d%2d%2d%2d%2d%2d", &nYear, &nMonth, &nDay, &nHour, &nMinute, &nSecond) < 5)
		return FALSE;
	st.wYear = nYear;
	st.wMonth = nMonth;
	st.wDay = nDay;
	st.wHour = nHour;
	st.wMinute = nMinute;
	st.wSecond = nDigits == 14 ? nSecond : 0;
	if (!SystemTimeToFileTime(&st, (FILETIME *)plnTime))
		return FALSE;
	if (sscanf(&szText[nDigits], " %c%4d", &cSign, &nZone) == 2 && (cSign == '+' || cSign == '-'))
	{
		LONGLONG lnZone = (LONGLONG)(nZone / 100 * 60 + nZone % 100) * 60 * 10000000;
		*plnTime += cSign == '+' ? -lnZone : lnZone;
	}
	return TRUE;
}

// XMLTV <channel id="n-name">... and XMLTV <programme start="" stop="" channel="n-name">...
void CS__XMLTV(char * szParameters)
{
	char szID[256], szText[4096], * pName;
	int nChannel;

	if (szParameters == NULL || !*szParameters)
	{
		Answer("559 XMLTV without parameters\r\n");
		return;
	}
	if (strncmp(szParameters, "<channel ", 9) == 0)
	{
		if (!GetAttribute(szParameters, "id", szID, sizeof(szID)) || (pName = strchr(szID, '-')) == NULL
			|| (nChannel = atoi(szID)) < 1 || nChannel >= MAX_EIT_CHANNEL_DATA)
		{
			Answer("560 XMLTV channel id misformed\r\n");
			return;
		}
		if (v->pChannelData[nChannel] == NULL)
		{
			PEITCHANNELDATA pChannel = LocalAlloc(LPTR, sizeof(EITCHANNELDATA));

			if (pChannel != NULL)
			{
				pChannel->nChannelNumber = nChannel;
				pChannel->nFromTable = 0x42;
				if (GetElement(szParameters, "transport-stream-ID", szText, sizeof(szText)))
					pChannel->nTransportStreamID = atoi(szText);
				lstrcpyn(pChannel->szShortName, pName + 1, sizeof(pChannel->szShortName));
				pChannel->fSetupSDTName = TRUE;
				v->pChannelData[nChannel] = pChannel;
				PostMessage(v->hDlgSIParser, WM_USER + 2, SI_PARSER_SDT, nChannel);
			}
		}
		Answer("328 XMLTV channel command completed\r\n");
	}
	else if (strncmp(szParameters, "<programme ", 11) == 0)
	{
		EITEVENT event;
		DWORD64 lnStart, lnStop, lnLength;
		char * szError = NULL;

		memset(&event, 0, sizeof(event));
		if (!GetAttribute(szParameters, "start", szText, sizeof(szText)) || !ParseXMLTVTime(szText, &lnStart))
			szError = "566 XMLTV start not recognized\r\n";
		else if (!GetAttribute(szParameters, "stop", szText, sizeof(szText)) || !ParseXMLTVTime(szText, &lnStop))
			szError = "561 XMLTV stop not found\r\n";
		else if (!GetAttribute(szParameters, "channel", szID, sizeof(szID)))
			szError = "562 XMLTV channel not found\r\n";
		else if (!GetElement(szParameters, "title", event.szEventName, sizeof(event.szEventName)))
			szError = "563 XMLTV title not found\r\n";
		else if (!GetElement(szParameters, "desc", szText, sizeof(szText)))
			szError = "564 XMLTV description not found\r\n";
		else if ((nChannel = atoi(szID)) < 1 || nChannel >= MAX_EIT_CHANNEL_DATA)
			szError = "565 XMLTV channel disformed\r\n";
		else if (lnStop <= lnStart || lnStop - lnStart >= (DWORD64)100 * 3600 * 10000000)
			szError = "567 XMLTV programme has no duration\r\n";
		if (szError != NULL)
		{
			Answer(szError);
			return;
		}
		FileTimeToSystemTime((FILETIME *)&lnStart, &event.stStartTime);
		lnLength = (lnStop - lnStart) / 10000000;
		event.stRunTime.wHour = (WORD)(lnLength / 3600);
		event.stRunTime.wMinute = (WORD)(lnLength / 60 % 60);
		event.stRunTime.wSecond = (WORD)(lnLength % 60);
		event.nSource = 0xfe;
		event.nEventID = (int)(lnStart / 600000000) & 0xffff;
		event.nFlags = EIT_FLAG_SHORT_EVENT;
		if (szText[0])
		{
			event.szShortEventDescription = LocalAlloc(LPTR, lstrlen(szText) + 1);
			if (event.szShortEventDescription != NULL)
				lstrcpy(event.szShortEventDescription, szText);
		}
		AddEvent(nChannel, &event);
		Answer("329 XMLTV programme command completed\r\n");
	}
	else
		Answer("566 XMLTV start not recognized\r\n");
}

// ---- NIT ----

BOOL NIT_ExportList(HWND hWnd)
{
	char szFile[MAX_PATH], szBackup[MAX_PATH + 8], szText[MAX_PATH + 256];
	char * szName, * p;
	int i, nType = 0, nMuxes = 0;
	OUTPUT out = {0};
	HANDLE hFile;
	BOOL fOK;

	for (i = 0; i < MAX_TS_ENTRIES && !nType; i++)
	{
		if (v->pNITData[i] != NULL && (v->pNITData[i]->nType == NIT_DVBC || v->pNITData[i]->nType == NIT_DVBT))
			nType = v->pNITData[i]->nType;
		else if (v->pNITData[i] != NULL && v->pNITData[i]->nType == NIT_DVBS)
			return FALSE;
	}
	if (!nType)
		return FALSE;
	szName = nType == NIT_DVBC ? "DigitalTV-c.lst" : "dvbt.lst";
	GetModuleFileName(NULL, szFile, sizeof(szFile));
	p = strrchr(szFile, '\\');
	if (p == NULL || p - szFile > MAX_PATH - 24)
		return FALSE;
	lstrcpy(p + 1, szName);
	wsprintf(szBackup, "%s.bak", szFile);
	wsprintf(szText, "This will overwrite the \"%s\" file (the old one is kept as %s.bak). Are you sure you want to continue?", szName, szName);
	if (MessageBox(hWnd, szText, gszAppName, MB_ICONINFORMATION | MB_YESNO) != IDYES)
		return TRUE;

	if (nType == NIT_DVBC)
		Put(&out, "Version 004\r\nName\tProvider\tFE-Type\tLNB\tFrequency\tH/V\tSymbolrate\tInversion\tBW(T,C)\r\n");
	for (i = 0; i < MAX_TS_ENTRIES; i++)
	{
		PNITENTRY pNIT = v->pNITData[i];

		if (pNIT == NULL || pNIT->nType != nType || pNIT->nFrequency <= 0)
			continue;
		if (nType == NIT_DVBC)
			Put(&out, "TSReader\tTSReader\t2\tDVB-C\t%d\t%d\t%d\t1\t2\t0\r\n",
				pNIT->nFrequency / 10, pNIT->dvbc.nModulation - 1, pNIT->dvbc.nSymbolRate * 100);
		else
			Put(&out, "%d\t%d\t0\t%d/%d\r\n", pNIT->nFrequency / 100,
				pNIT->dvbt.nBandwidth == 0 ? 2 : pNIT->dvbt.nBandwidth == 1 ? 1 : 0, pNIT->nNetworkID, pNIT->nTransportStreamID);
		nMuxes++;
	}
	CopyFile(szFile, szBackup, FALSE);
	hFile = CreateFile(szFile, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	fOK = hFile != INVALID_HANDLE_VALUE && Flush(hFile, &out);
	if (hFile != INVALID_HANDLE_VALUE)
		CloseHandle(hFile);
	free(out.p);
	if (fOK)
		wsprintf(szText, "%d %s NIT entries exported to %s - restart TSReader", nMuxes, nType == NIT_DVBC ? "DVB-C" : "DVB-T", szName);
	else
		wsprintf(szText, "Unable to write %s", szFile);
	MessageBox(hWnd, szText, gszAppName, fOK ? MB_ICONINFORMATION : MB_ICONSTOP);
	return TRUE;
}
#endif LITE
