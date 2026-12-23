// charting_257.c - charts and logs ported from TSReader 2.8.57
//
// Mux last second and video/audio timing charts, saving charts as PNG, the video/audio timing log,
// the continuity/TEI error log, TSBitCounter, Missing PIDs and PID Graphic.
//
// The packet hook runs on the parser thread. 2.8.57 updates its charts from there; here the parser
// thread only fills buffers and the windows take the data from them on a timer.
#ifndef LITE
#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#include "TSReader.h"
#include "resource.h"
#include "Pegrpapi.h"
#include "util.h"
#include "charset_257.h"
#include "cs_257.h"
#include "es_parse.h"
#include "charting_257.h"

extern PVARIABLES v;
extern char gszAppName[];

// charting.c and TSReader.c
BOOL CheckCommonGraphMessages(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);
void Charting__UpdateQuickStyle(int nChartIndex);
void SetupChartSubtitle(int nChartIndex);
void SaveChartData(int nChartIndex, char * szSaveData);
int CreateChartWindow(HWND hWnd, WNDPROC wndproc, int nParameters, WORD wMenuID);
void CopyListControlToClipboard(HWND hWndList, BOOL fListBox);
void ValidateWindowXY(int * nX, int * nY);

#define BITS_PER_PACKET (188 * 8)

static CRITICAL_SECTION csTiming;		// timing streams, statistics and chart points
static CRITICAL_SECTION csErrorLog;

static void CheckItem(int nMenuID, BOOL fChecked)
{
	CheckMenuItem(GetMenu(v->hWndMainWindow), nMenuID, (fChecked ? MF_CHECKED : MF_UNCHECKED) | MF_BYCOMMAND);
}

static void WriteText(HANDLE hFile, char * szText)
{
	DWORD dwWritten;

	WriteFile(hFile, szText, lstrlen(szText), &dwWritten, NULL);
}

// ------------------------------------------------------------------------------------
// Window position of each type of chart

#define CHART_TYPES 16

typedef struct _tagChartPosition
{
	int nX, nY, nW, nH;
	BOOL fMaximized;
} CHARTPOSITION;

static CHARTPOSITION chartpos[CHART_TYPES];
static int nChartType[REAL_MAX_CHARTS];			// -1 if not known

void Charts_SetType(int nChartIndex, WORD wMenuID)
{
	int i;

	nChartType[nChartIndex] = -1;
	for (i = 0; i < CHART_TYPES && v->wChartMenuItems[i] != 0; i++)
	{
		if (v->wChartMenuItems[i] == wMenuID)
			nChartType[nChartIndex] = i;
	}
}

// Leaves the values alone if this type of chart was never open
void Charts_GetPosition(int nChartIndex, int * pnX, int * pnY, int * pnW, int * pnH, BOOL * pfMaximized)
{
	int nType = nChartType[nChartIndex];

	if (nType == -1 || chartpos[nType].nW <= 0 || chartpos[nType].nH <= 0)
		return;
	*pnX = chartpos[nType].nX;
	*pnY = chartpos[nType].nY;
	*pnW = chartpos[nType].nW;
	*pnH = chartpos[nType].nH;
	*pfMaximized = chartpos[nType].fMaximized;
}

void Charts_SavePosition(int nChartIndex, HWND hWnd)
{
	int nType = nChartType[nChartIndex];
	RECT rc;

	if (nType == -1 || IsIconic(hWnd))
		return;
	chartpos[nType].fMaximized = IsZoomed(hWnd) ? TRUE : FALSE;
	if (chartpos[nType].fMaximized && chartpos[nType].nW > 0)
		return;
	GetWindowRect(hWnd, &rc);
	chartpos[nType].nX = rc.left;
	chartpos[nType].nY = rc.top;
	chartpos[nType].nW = rc.right - rc.left;
	chartpos[nType].nH = rc.bottom - rc.top;
}

static char * szPositionValue[] = {"ChartLastX%02d", "ChartLastY%02d", "ChartLastW%02d", "ChartLastH%02d", "ChartLastMaximized%02d"};

// Style and colors of each type of chart, from the customization dialog (double click on a chart).
// The names and numbers are those of 2.8.57
#define CHART_COLORS 8
#define CHART_CUSTOMIZED 7

static char * szColorValue[CHART_COLORS] = {"ChartGradientBitmap%02d", "ChartStyle%02d", "ChartDesktopForeground%02d",
	"ChartDesktopBackgroundColor%02d", "ChartShadowColor%02d", "ChartForegroundColor%02d", "ChartBackgroundColor%02d",
	"ChartCustomized%02d"};
// The style comes first as it changes the colors
static int nColorProperty[CHART_CUSTOMIZED] = {PEP_bBITMAPGRADIENTMODE, PEP_nQUICKSTYLE, PEP_dwTEXTCOLOR,
	PEP_dwDESKCOLOR, PEP_dwSHADOWCOLOR, PEP_dwGRAPHFORECOLOR, PEP_dwGRAPHBACKCOLOR};
static int nChartColor[CHART_TYPES][CHART_COLORS];

BOOL Charts_ApplyColors(int nChartIndex)
{
	int nType = nChartType[nChartIndex];
	int n;

	if (nType == -1 || !nChartColor[nType][CHART_CUSTOMIZED])
		return FALSE;
	for (n = 0; n < CHART_CUSTOMIZED; n++)
		PEnset(v->m_hPE[nChartIndex], nColorProperty[n], nChartColor[nType][n]);
	return TRUE;
}

void Charts_SaveColors(int nChartIndex)
{
	int nType = nChartType[nChartIndex];
	int n;

	if (nType == -1)
		return;
	for (n = 0; n < CHART_CUSTOMIZED; n++)
		nChartColor[nType][n] = PEnget(v->m_hPE[nChartIndex], nColorProperty[n]);
	nChartColor[nType][CHART_CUSTOMIZED] = TRUE;
}

// A style from the menu is for all charts
void Charts_ForgetColors()
{
	memset(nChartColor, 0, sizeof(nChartColor));
}

void Charts_SaveSettings(HKEY hKey)
{
	int i, n;

	for (i = 0; i < CHART_TYPES; i++)
	{
		int * pn = (int *)&chartpos[i];

		for (n = 0; n < CHART_COLORS; n++)
		{
			char szName[64];

			wsprintf(szName, szColorValue[n], i);
			RegSetValueEx(hKey, szName, 0, REG_DWORD, (BYTE *)&nChartColor[i][n], sizeof(DWORD));
		}
		if (chartpos[i].nW <= 0)
			continue;
		for (n = 0; n < 5; n++)
		{
			char szName[64];

			wsprintf(szName, szPositionValue[n], i);
			RegSetValueEx(hKey, szName, 0, REG_DWORD, (BYTE *)&pn[n], sizeof(DWORD));
		}
	}
}

void Charts_LoadSettings(HKEY hKey)
{
	int i, n;

	memset(chartpos, 0, sizeof(chartpos));
	memset(nChartColor, 0, sizeof(nChartColor));
	for (i = 0; i < CHART_TYPES; i++)
	{
		int * pn = (int *)&chartpos[i];

		for (n = 0; n < CHART_COLORS; n++)
		{
			DWORD dwType, dwValue, dwSize = sizeof(dwValue);
			char szName[64];

			wsprintf(szName, szColorValue[n], i);
			if (RegQueryValueEx(hKey, szName, NULL, &dwType, (BYTE *)&dwValue, &dwSize) == ERROR_SUCCESS && dwType == REG_DWORD)
				nChartColor[i][n] = (int)dwValue;
		}
		for (n = 0; n < 5; n++)
		{
			DWORD dwType, dwValue, dwSize = sizeof(dwValue);
			char szName[64];

			wsprintf(szName, szPositionValue[n], i);
			if (RegQueryValueEx(hKey, szName, NULL, &dwType, (BYTE *)&dwValue, &dwSize) == ERROR_SUCCESS && dwType == REG_DWORD)
				pn[n] = (int)dwValue;
		}
	}
}

// ------------------------------------------------------------------------------------
// Save as PNG

int Charts_Count()
{
	int i, nCount = 0;

	for (i = 0; i < MAX_CHARTS; i++)
	{
		if (v->hWndChart[i] != NULL && v->m_hPE[i] != NULL)
			nCount++;
	}
	return nCount;
}

// Has to run on the thread of the chart windows; others send WM_SAVE_GRAPH_PNG. With more than one
// chart open the number of the chart goes in front of the file name.
BOOL Charts_SavePNG(PGRAPHPNG pPNG)
{
	int i, nLength, nCount = Charts_Count();
	char * szName, * szExtension;

	pPNG->nFiles = 0;
	nLength = lstrlen(pPNG->szFile);
	if (nCount == 0 || nLength == 0 || nLength + 8 >= MAX_PATH)
		return FALSE;
	szName = pPNG->szFile + nLength;
	while (szName > pPNG->szFile && szName[-1] != '\\' && szName[-1] != '/' && szName[-1] != ':')
		szName--;
	szExtension = (nLength > 4 && lstrcmpi(pPNG->szFile + nLength - 4, ".png") == 0) ? "" : ".png";

	for (i = 0; i < MAX_CHARTS; i++)
	{
		char * szOutput = pPNG->szFiles[pPNG->nFiles];
		POINT pt;
		RECT rc;

		if (v->hWndChart[i] == NULL || v->m_hPE[i] == NULL)
			continue;
		if (nCount == 1)
			wsprintf(szOutput, "%s%s", pPNG->szFile, szExtension);
		else
		{
			int nFolder = (int)(szName - pPNG->szFile);

			memcpy(szOutput, pPNG->szFile, nFolder);
			wsprintf(szOutput + nFolder, "%d-%s%s", i, szName, szExtension);
		}
		GetClientRect(v->hWndChart[i], &rc);
		pt.x = rc.right;
		pt.y = rc.bottom;
		if (pt.x <= 0 || pt.y <= 0)		// minimized
		{
			pt.x = 800;
			pt.y = 600;
		}
		DeleteFile(szOutput);
		if (PEcopypngtofile(v->m_hPE[i], &pt, szOutput) == FALSE || GetFileAttributes(szOutput) == INVALID_FILE_ATTRIBUTES)
			return FALSE;
		pPNG->nFiles++;
	}
	return TRUE;
}

void Charts_SavePNGDialog(HWND hWnd)
{
	OPENFILENAME ofn;
	PGRAPHPNG pPNG;

	if (Charts_Count() == 0)
	{
		MessageBox(hWnd, "There is no chart open to save", gszAppName, MB_ICONINFORMATION);
		return;
	}
	pPNG = LocalAlloc(LPTR, sizeof(GRAPHPNG));
	if (pPNG == NULL)
		return;
	memset(&ofn, 0, sizeof(ofn));
	ofn.lStructSize	= sizeof(ofn);
	ofn.hwndOwner = hWnd;
	ofn.lpstrFile = pPNG->szFile;
	ofn.nMaxFile = MAX_PATH;
	ofn.lpstrFilter = "PNG Files (*.png)\0*.png\0All Files (*.*)\0*.*\0\0";
	ofn.lpstrTitle = "Save Graph as PNG";
	ofn.lpstrDefExt = "png";
	ofn.lpstrInitialDir = v->szSaveGraphPNGFolder;
	ofn.Flags =  OFN_HIDEREADONLY | OFN_OVERWRITEPROMPT | OFN_EXPLORER;
	ofn.hInstance = v->hInstance;
	if (myGetSaveFileName(&ofn) == TRUE && Charts_SavePNG(pPNG) == FALSE)
		MessageBox(hWnd, "Unable to save graph file", gszAppName, MB_ICONSTOP);
	LocalFree(pPNG);
}

void Charts_CloseAll()
{
	int i;

	for (i = 0; i < MAX_CHARTS; i++)
	{
		if (v->hWndChart[i] != NULL)
		{
			SendMessage(v->hWndChart[i], WM_CLOSE, 0, 0);
			v->hWndChart[i] = NULL;
		}
	}
}

// ------------------------------------------------------------------------------------
// Properties the two charts here have in common

static void SetupCommonProperties(HWND hPE)
{
	PEnset(hPE, PEP_nDATASHADOWS, PEDS_NONE);
	PEnset(hPE, PEP_bNORANDOMPOINTSTOEXPORT, TRUE);
	PEnset(hPE, PEP_bFOCALRECT, FALSE);
	PEnset(hPE, PEP_bALLOWBAR, FALSE);
	PEnset(hPE, PEP_bALLOWPOPUP, FALSE);
	PEnset(hPE, PEP_bPREPAREIMAGES, TRUE);
	PEnset(hPE, PEP_bCACHEBMP, TRUE);
	PEnset(hPE, PEP_bFIXEDFONTS, TRUE);
	PEnset(hPE, PEP_nGRADIENTBARS, 8);
	PEnset(hPE, PEP_bMAINTITLEBOLD, TRUE);
	PEnset(hPE, PEP_bSUBTITLEBOLD, TRUE);
	PEnset(hPE, PEP_bLABELBOLD, TRUE);
	PEnset(hPE, PEP_bLINESHADOWS, TRUE);
	PEnset(hPE, PEP_nFONTSIZE, PEFS_LARGE);
	PEnset(hPE, PEP_nALLOWZOOMING, PEAZ_HORZANDVERT);
	PEnset(hPE, PEP_nZOOMSTYLE, PEZS_RO2_NOT);
}

// ------------------------------------------------------------------------------------
// Mux last second chart

static int nMuxLastSecondChart = -1;

LRESULT FAR PASCAL MuxLastSecondChartWindowProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	switch(uMsg)
	{
	case WM_CREATE:
		{
			LPCREATESTRUCT lpcs = (LPCREATESTRUCT)lParam;
			int nChartIndex = *((int*)lpcs->lpCreateParams);
			DWORD dwColor = RGB(0, 198, 0);
			double dMinimum = 0.0;
			RECT rect;
			HWND hPE;

			SendMessage(hWnd, WM_SETICON, ICON_BIG, (LPARAM)v->hDialogIcon);
			SendMessage(hWnd, WM_SETTEXT, 0, (LPARAM)"Mux Last Second Chart");
			GetClientRect(hWnd, &rect);
			hPE = v->m_hPE[nChartIndex] = PEcreate(PECONTROL_GRAPH, WS_VISIBLE, &rect, hWnd, 1001);
			PEnset(hPE, PEP_nSUBSETS, 1);
			PEnset(hPE, PEP_nPOINTS, v->nGraphHistoricalPoints);
			PEnset(hPE, PEP_nPLOTTINGMETHOD, PEGPM_LINE);
			PEszset(hPE, PEP_szMAINTITLE, "Mux Last Second Chart");
			SetupChartSubtitle(nChartIndex);
			PEszset(hPE, PEP_szXAXISLABEL, "Time");
			PEszset(hPE, PEP_szYAXISLABEL, "Bitrate Mbps");
			PEszset(hPE, PEP_szaPOINTLABELS, "");
			PEvsetcell(hPE, PEP_szaSUBSETLABELS, 0, "Mux Rate");
			PEvset(hPE, PEP_dwaSUBSETCOLORS, &dwColor, 1);
			PEnset(hPE, PEP_nMANUALSCALECONTROLY, PEMSC_MIN);
			PEvset(hPE, PEP_fMANUALMINY, &dMinimum, 1);
			SetupCommonProperties(hPE);
			Charting__UpdateQuickStyle(nChartIndex);
			PEreinitialize(hPE);
			PEresetimage(hPE, 0, 0);
			CheckCommonGraphMessages(hWnd, uMsg, wParam, lParam);
			nMuxLastSecondChart = nChartIndex;
		}
		break;
	case WM_DESTROY:
		if (nMuxLastSecondChart == GetWindowLong(hWnd, GWL_USERDATA))
			nMuxLastSecondChart = -1;
		// note - no break
	default:
		if (CheckCommonGraphMessages(hWnd, uMsg, wParam, lParam) == TRUE)
			break;
		return DefWindowProc(hWnd, uMsg, wParam, lParam);
	}

	return FALSE;
}

// Called once a second with the "Last second" value of the main window
void AddMuxLastSecondData(double dBitsPerSecond)
{
	float fRate = (float)(dBitsPerSecond / 1000000.0);
	char szTime[16];
	SYSTEMTIME st;
	HWND hPE;

	if (nMuxLastSecondChart == -1)
		return;
	hPE = v->m_hPE[nMuxLastSecondChart];
	if (fRate == 0.0f)
		fRate = 0.000001f;		// 0 is "no data" to the chart
	PEvset(hPE, PEP_faAPPENDYDATA, &fRate, 1);
	GetLocalTime(&st);
	wsprintf(szTime, "%02d:%02d:%02d", st.wHour, st.wMinute, st.wSecond);
	PEvset(hPE, PEP_szaAPPENDPOINTLABELDATA, szTime, 1);
	PEreinitialize(hPE);
	PEresetimage(hPE, 0, 0);
	InvalidateRect(v->hWndChart[nMuxLastSecondChart], NULL, FALSE);
#ifdef PRO
	if (v->fSaveChartDataEnabled)
	{
		char szData[64];

		sprintf(szData, "Rate=%.3f", dBitsPerSecond / 1000000.0);
		SaveChartData(nMuxLastSecondChart, szData);
	}
#endif PRO
}

// ------------------------------------------------------------------------------------
// Video/audio timing: the streams of the selected program, for the log or the chart

#define MAX_TIMING_STREAMS 16
#define TIMING_PCR 1
#define TIMING_VIDEO 2
#define TIMING_AUDIO 4
#define TIMING_SUBTITLE 8

typedef struct _tagTimingStat
{
	double dMinimum, dMaximum, dTotal;
	int nCount;
} TIMINGSTAT;

typedef struct _tagTimingStream
{
	int nPID;
	int nFlags;
	BOOL fHavePTS, fHaveDTS;
	__int64 lnPTS, lnDTS;
	TIMINGSTAT statPTS, statPCRPTS, statAV, statDTS;
} TIMINGSTREAM;

typedef struct _tagTimingPoints			// one line on the chart
{
	int nNext, nCount;
	float * pfX, * pfY;
} TIMINGPOINTS;

static TIMINGSTREAM timing[MAX_TIMING_STREAMS];
static volatile LONG nTimingStreams = 0;		// 0 when neither is running
static BOOL fHavePCR;
static __int64 lnPCR;
static TIMINGSTAT statPCR;

static volatile BOOL fTimingLog = FALSE;
static HANDLE hTimingFile = INVALID_HANDLE_VALUE;	// invalid: goes to the control server connection
static volatile BOOL fTimingChart = FALSE;

// Lines waiting to go over the control server connection
#define TIMING_QUEUE_SIZE (256 * 1024)
static char * pTimingQueue = NULL;
static int nTimingQueue;
static HANDLE hTimingThread = NULL;
static volatile BOOL fTimingThreadStop;

BOOL TimingLog_Active()
{
	return fTimingLog;
}

BOOL TimingChart_Active()
{
	return fTimingChart;
}

// Difference between two 33 bit time stamps in milliseconds
static double TicksToMs(__int64 lnTo, __int64 lnFrom)
{
	__int64 lnDifference = (lnTo - lnFrom) & 0x1ffffffff;

	if (lnDifference & 0x100000000)
		lnDifference -= 0x200000000;
	return (double)lnDifference / 90.0;
}

static void AddStat(TIMINGSTAT * ps, double d)
{
	if (ps->nCount == 0 || d < ps->dMinimum)
		ps->dMinimum = d;
	if (ps->nCount == 0 || d > ps->dMaximum)
		ps->dMaximum = d;
	ps->dTotal += d;
	ps->nCount++;
}

// Collects the PCR, video, audio and subtitle PIDs of the selected program
static BOOL SetupTimingStreams()
{
	int nPMTIndex = v->nSelectedProgram;
	int i, n = 0;
	BOOL fPCRInList = FALSE;
	PPMT pPMT;

	if (nPMTIndex < 0 || nPMTIndex >= MAX_PAT_ENTRIES)
		return FALSE;
	pPMT = &v->pat.pmt[nPMTIndex];
	EnterCriticalSection(&csTiming);
	memset(timing, 0, sizeof(timing));
	memset(&statPCR, 0, sizeof(statPCR));
	fHavePCR = FALSE;
	for (i = 0; i < MAX_ESLIST_ENTRIES && n < MAX_TIMING_STREAMS - 1; i++)
	{
		int nFlags = 0;

		if (pPMT->es[i].nESPID == 0)
			break;
		switch(pPMT->es[i].nStreamType)
		{
		case 0x01:	// mpeg-1 video
		case 0x02:	// mpeg-2 video
		case 0x10:	// MPEG-4 video
		case 0x1b:	// H.264 video
		case 0x21:	// JPEG 2000 video
		case 0x24:	// H.265 video
		case 0x32:	// H.266 video
		case 0xea:	// VC-1 video
			nFlags = TIMING_VIDEO;
			break;
		case 0x80:	// dc-ii video
			if (v->nNetworkPID != 0x0010 || v->fStreamType0x80AlwaysDCIIVideo)
				nFlags = TIMING_VIDEO;
			break;
		case 0x03:	// MPEG-1 audio
		case 0x04:	// MPEG-2 audio
		case 0x0f:	// MPEG-2 AAC
		case 0x11:	// MPEG-4 audio
		case 0x81:	// AC3 audio
		case 0x87:	// E-AC3 audio
			nFlags = TIMING_AUDIO;
			break;
		case 0x06:
			if (   IsAC3AudioStream(nPMTIndex, i)
				|| IsEAC3OrAC4AudioStream(nPMTIndex, i)
				|| IsDTSAudioStream(nPMTIndex, i)
				|| IsPCMAudioStream(nPMTIndex, i))
				nFlags = TIMING_AUDIO;
			else if (IsSubtitleStream(nPMTIndex, i))
				nFlags = TIMING_SUBTITLE;
			break;
		}
		if (nFlags == 0)
			continue;
		if (pPMT->es[i].nESPID == pPMT->nPCRPID)
		{
			nFlags |= TIMING_PCR;
			fPCRInList = TRUE;
		}
		timing[n].nPID = pPMT->es[i].nESPID;
		timing[n++].nFlags = nFlags;
	}
	if (n && !fPCRInList && pPMT->nPCRPID != 0 && pPMT->nPCRPID != 0x1fff)
	{
		timing[n].nPID = pPMT->nPCRPID;
		timing[n++].nFlags = TIMING_PCR;
	}
	nTimingStreams = n;
	LeaveCriticalSection(&csTiming);
	return n != 0;
}

static void FormatTimingPID(char * szOutput, int nStream)
{
	int nFlags = timing[nStream].nFlags;
	char c = 'P';

	if (nFlags & TIMING_VIDEO)
		c = 'V';
	else if (nFlags & TIMING_AUDIO)
		c = 'A';
	else if (nFlags & TIMING_SUBTITLE)
		c = 'S';
	wsprintf(szOutput, v->fDecimalPIDs ? "%4d %c  " : "0x%04x %c", timing[nStream].nPID, c);
}

static void TimingWrite(char * szText)
{
	int nLength = lstrlen(szText);

	if (hTimingFile != INVALID_HANDLE_VALUE)
		WriteText(hTimingFile, szText);
	else if (pTimingQueue != NULL && nTimingQueue + nLength <= TIMING_QUEUE_SIZE)
	{
		// Lines are dropped if the other end doesn't keep up; the parser must not wait for it
		memcpy(pTimingQueue + nTimingQueue, szText, nLength);
		nTimingQueue += nLength;
	}
}

// "PTS 123 (+40.000ms)" - fHad says if there is an earlier value
static void FormatStamp(char * szOutput, char * szName, __int64 lnNew, BOOL fHad, __int64 lnOld, TIMINGSTAT * ps)
{
	int nLength = sprintf(szOutput, "%s %I64d", szName, lnNew);

	if (fHad)
	{
		double d = TicksToMs(lnNew, lnOld);

		sprintf(szOutput + nLength, " (%+.3fms)", d);
		AddStat(ps, d);
	}
}

static void TimingLogLine(int nStream, BOOL fPCR, __int64 lnNewPCR, BOOL fPTS, __int64 lnPTS, BOOL fDTS, __int64 lnDTS)
{
	TIMINGSTREAM * ps = &timing[nStream];
	char szPID[32], szPCR[64] = "", szPTS[64] = "", szPCRPTS[32] = "", szAV[32] = "", szDTS[64] = "", szLine[512];
	SYSTEMTIME st;

	if (fPCR)
		FormatStamp(szPCR, "PCR", lnNewPCR, fHavePCR, lnPCR, &statPCR);
	if (fPTS)
	{
		FormatStamp(szPTS, "PTS", lnPTS, ps->fHavePTS, ps->lnPTS, &ps->statPTS);
		if (fPCR || fHavePCR)
		{
			double d = TicksToMs(lnPTS, fPCR ? lnNewPCR : lnPCR);

			sprintf(szPCRPTS, "%+.3fms", d);
			AddStat(&ps->statPCRPTS, d);
		}
		if (ps->nFlags & TIMING_AUDIO)
		{
			int i;

			for (i = 0; i < nTimingStreams; i++)
			{
				if (timing[i].nFlags & TIMING_VIDEO)
				{
					if (timing[i].fHavePTS)
					{
						double d = TicksToMs(timing[i].lnPTS, lnPTS);

						sprintf(szAV, "%+.3fms", d);
						AddStat(&ps->statAV, d);
					}
					break;
				}
			}
		}
	}
	if (fDTS)
		FormatStamp(szDTS, "DTS", lnDTS, ps->fHaveDTS, ps->lnDTS, &ps->statDTS);

	GetLocalTime(&st);
	FormatTimingPID(szPID, nStream);
	sprintf(szLine, "%04d-%02d-%02d %02d:%02d:%02d;%03d PID %s %-30s%-30s%16s%16s  %s\r\n",
			st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
			szPID, szPCR, szPTS, szPCRPTS, szAV, szDTS);
	TimingWrite(szLine);
}

static void TimingChartPoint(int nStream, BOOL fPCR, __int64 lnStamp);

static void TimingPacket(int nPID, BYTE * p)
{
	BOOL fPCR = FALSE, fPTS = FALSE, fDTS = FALSE;
	__int64 lnNewPCR = 0, lnPTS = 0, lnDTS = 0;
	int nPayload = 4;
	int i;

	EnterCriticalSection(&csTiming);
	for (i = 0; i < nTimingStreams; i++)
	{
		if (timing[i].nPID == nPID)
			break;
	}
	if (i < nTimingStreams && !(p[1] & 0x80))		// no TEI
	{
		if (p[3] & 0x20)
		{
			nPayload = 5 + p[4];
			if ((timing[i].nFlags & TIMING_PCR) && p[4] >= 7 && (p[5] & 0x10))
			{
				fPCR = TRUE;
				lnNewPCR = ((__int64)p[6] << 25) | (p[7] << 17) | (p[8] << 9) | (p[9] << 1) | (p[10] >> 7);
			}
		}
		// The start of a PES packet that isn't scrambled
		if (   (p[3] & 0x10) && (p[1] & 0x40) && (p[3] & 0xc0) == 0 && (timing[i].nFlags & ~TIMING_PCR)
			&& nPayload + 14 <= 188)
		{
			BYTE * pPES = p + nPayload;

			if (pPES[0] == 0 && pPES[1] == 0 && pPES[2] == 1 && (pPES[6] & 0xc0) == 0x80 && (pPES[7] & 0x80))
			{
				BYTE * ps = pPES + 9;

				if ((ps[0] & 1) && (ps[2] & 1) && (ps[4] & 1))
				{
					fPTS = TRUE;
					lnPTS = ReadPESTimestamp(ps);
					if ((pPES[7] & 0x40) && nPayload + 19 <= 188 && (ps[5] & 1) && (ps[7] & 1) && (ps[9] & 1))
					{
						fDTS = TRUE;
						lnDTS = ReadPESTimestamp(ps + 5);
					}
				}
			}
		}
		if (fPCR || fPTS)
		{
			if (fTimingLog)
				TimingLogLine(i, fPCR, lnNewPCR, fPTS, lnPTS, fDTS, lnDTS);
			if (fPCR)
			{
				lnPCR = lnNewPCR;
				fHavePCR = TRUE;
				if (fTimingChart)
					TimingChartPoint(i, TRUE, lnPCR);
			}
			if (fPTS)
			{
				timing[i].lnPTS = lnPTS;
				timing[i].fHavePTS = TRUE;
				if (fTimingChart)
					TimingChartPoint(i, FALSE, lnPTS);
			}
			if (fDTS)
			{
				timing[i].lnDTS = lnDTS;
				timing[i].fHaveDTS = TRUE;
			}
		}
	}
	LeaveCriticalSection(&csTiming);
}

// Sends the queued lines over the control server connection
static DWORD WINAPI TimingSendThread(LPVOID lpParameter)
{
	char * pBuffer = lpParameter;
	BOOL fLast = FALSE;

	while (!fLast)
	{
		int nLength;

		Sleep(50);
		fLast = fTimingThreadStop;		// once more after the last line was queued
		EnterCriticalSection(&csTiming);
		nLength = nTimingQueue;
		memcpy(pBuffer, pTimingQueue, nLength);
		nTimingQueue = 0;
		LeaveCriticalSection(&csTiming);
		if (nLength && SendControlResponse(pBuffer, nLength) <= 0)
			break;
	}
	LocalFree(pBuffer);
	return 0;
}

int TimingLog_Start(char * szFile)
{
	HANDLE hFile = INVALID_HANDLE_VALUE;

	if (SetupTimingStreams() == FALSE)
		return TIMING_NO_STREAMS;
	if (szFile != NULL)
	{
		hFile = CreateFile(szFile, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
		if (hFile == INVALID_HANDLE_VALUE)
		{
			nTimingStreams = 0;
			return TIMING_FILE_ERROR;
		}
		WriteText(hFile, "<--Date--> <---Time---> <-PID/Type-> <--------PCR (90 KHz)--------><-----------PTS--------------><-PCR/PTS Diff-><---A/V Diff---><-----------DTS-------------->\r\n");
	}
	else
	{
		char * pBuffer = LocalAlloc(LPTR, TIMING_QUEUE_SIZE);
		DWORD dwThreadID;

		if (pTimingQueue == NULL)
			pTimingQueue = LocalAlloc(LPTR, TIMING_QUEUE_SIZE);
		nTimingQueue = 0;
		fTimingThreadStop = FALSE;
		if (pBuffer != NULL && pTimingQueue != NULL)
			hTimingThread = CreateThread(NULL, 0, TimingSendThread, pBuffer, 0, &dwThreadID);
		if (hTimingThread == NULL)
		{
			LocalFree(pBuffer);
			nTimingStreams = 0;
			return TIMING_FILE_ERROR;
		}
	}
	EnterCriticalSection(&csTiming);
	hTimingFile = hFile;
	fTimingLog = TRUE;
	LeaveCriticalSection(&csTiming);
	CheckItem(ID_EXPORT_LOGTIMING, TRUE);
	return TIMING_OK;
}

static void WriteTimingStat(char * szName, int nStream, TIMINGSTAT * ps)
{
	char szTitle[64], szPID[32], szLine[256];

	if (ps->nCount == 0)
		return;
	FormatTimingPID(szPID, nStream);
	wsprintf(szTitle, "%s PID %s", szName, szPID);
	sprintf(szLine, "%-34s%15.3f%15.3f%15.3f\r\n", szTitle, ps->dMinimum, ps->dMaximum, ps->dTotal / (double)ps->nCount);
	TimingWrite(szLine);
}

// Writes the summary and closes the log
void TimingLog_Stop()
{
	HANDLE hThread;
	int i;

	EnterCriticalSection(&csTiming);
	if (!fTimingLog)
	{
		LeaveCriticalSection(&csTiming);
		return;
	}
	fTimingLog = FALSE;
	TimingWrite(hTimingFile != INVALID_HANDLE_VALUE ? "<------------Value--------------> <---Min (ms)--><---Max (ms)--><---Avg (ms)-->\r\n" : ".\r\n");
	for (i = 0; i < nTimingStreams; i++)
	{
		if (timing[i].nFlags & TIMING_PCR)
			WriteTimingStat("PCR Difference", i, &statPCR);
	}
	for (i = 0; i < nTimingStreams; i++)
		WriteTimingStat("PTS Difference", i, &timing[i].statPTS);
	for (i = 0; i < nTimingStreams; i++)
		WriteTimingStat("PCR/PTS Difference", i, &timing[i].statPCRPTS);
	for (i = 0; i < nTimingStreams; i++)
		WriteTimingStat("A/V PTS Difference", i, &timing[i].statAV);
	for (i = 0; i < nTimingStreams; i++)
		WriteTimingStat("DTS Difference", i, &timing[i].statDTS);
	nTimingStreams = 0;
	if (hTimingFile != INVALID_HANDLE_VALUE)
		CloseHandle(hTimingFile);
	hTimingFile = INVALID_HANDLE_VALUE;
	hThread = hTimingThread;
	hTimingThread = NULL;
	LeaveCriticalSection(&csTiming);

	if (hThread != NULL)
	{
		fTimingThreadStop = TRUE;
		WaitForSingleObject(hThread, 5000);
		CloseHandle(hThread);
	}
	CheckItem(ID_EXPORT_LOGTIMING, FALSE);
}

// A log that goes over the connection ends with it
void TimingLog_ConnectionClosed()
{
	if (fTimingLog && hTimingFile == INVALID_HANDLE_VALUE)
		TimingLog_Stop();
}

static BOOL CheckTimingProgram(HWND hWnd)
{
	if (v->nSelectedProgram != -1)
		return TRUE;
	MessageBox(hWnd, "Please select a program before using this function", gszAppName, MB_ICONSTOP);
	return FALSE;
}

void TimingLog_Toggle(HWND hWnd)
{
	OPENFILENAME ofn;
	char szFile[MAX_PATH] = {0};

	if (fTimingLog)
	{
		TimingLog_Stop();
		return;
	}
	if (fTimingChart)
	{
		MessageBox(hWnd, "Logging video/audio timing disabled while charting enabled", gszAppName, MB_ICONSTOP);
		return;
	}
	if (!CheckTimingProgram(hWnd))
		return;
	memset(&ofn, 0, sizeof(ofn));
	ofn.lStructSize	= sizeof(ofn);
	ofn.hwndOwner = hWnd;
	ofn.lpstrFile = szFile;
	ofn.nMaxFile = MAX_PATH;
	ofn.lpstrFilter = "Text Files (*.txt)\0*.txt\0All Files (*.*)\0*.*\0\0";
	ofn.lpstrTitle = "Log Video/Audio Timing";
	ofn.lpstrDefExt = "txt";
	ofn.lpstrInitialDir = v->szRecordPIDFolder;
	ofn.Flags =  OFN_HIDEREADONLY | OFN_OVERWRITEPROMPT | OFN_EXPLORER;
	ofn.hInstance = v->hInstance;
	if (myGetSaveFileName(&ofn) == FALSE || fTimingLog || fTimingChart)
		return;
	switch(TimingLog_Start(szFile))
	{
	case TIMING_NO_STREAMS:
		MessageBox(hWnd, "No appropriate streams found in selected program", gszAppName, MB_ICONSTOP);
		break;
	case TIMING_FILE_ERROR:
		MessageBox(hWnd, "Unable to open video/audio timing log file", gszAppName, MB_ICONSTOP);
		break;
	}
}

// ------------------------------------------------------------------------------------
// Video/audio timing chart: the PCR and PTS of the streams, in seconds from the first one

static TIMINGPOINTS timingline[MAX_TIMING_STREAMS * 2];		// PCR line, PTS line of each stream
static int nTimingChartPoints;
static DWORD dwTimingChartStart;
static BOOL fTimingBase;
static __int64 lnTimingBase;

static void TimingChartPoint(int nStream, BOOL fPCR, __int64 lnStamp)
{
	TIMINGPOINTS * pl = &timingline[nStream * 2 + (fPCR ? 0 : 1)];

	if (pl->pfX == NULL)
		return;
	if (!fTimingBase)
	{
		lnTimingBase = lnStamp;
		fTimingBase = TRUE;
	}
	pl->pfX[pl->nNext] = (float)(GetTickCount() - dwTimingChartStart) / 1000.0f;
	pl->pfY[pl->nNext] = (float)(TicksToMs(lnStamp, lnTimingBase) / 1000.0);
	if (pl->pfY[pl->nNext] == 0.0f)
		pl->pfY[pl->nNext] = 0.000001f;		// 0 is "no data" to the chart
	if (++pl->nNext == nTimingChartPoints)
		pl->nNext = 0;
	if (pl->nCount < nTimingChartPoints)
		pl->nCount++;
}

static void TimingChartFree()
{
	int i;

	for (i = 0; i < MAX_TIMING_STREAMS * 2; i++)
	{
		if (timingline[i].pfX != NULL)
			LocalFree(timingline[i].pfX);
		memset(&timingline[i], 0, sizeof(TIMINGPOINTS));
	}
}

static void UpdateTimingChart(int nChartIndex)
{
	HWND hPE = v->m_hPE[nChartIndex];
	float * pfX = LocalAlloc(LPTR, nTimingChartPoints * 2 * sizeof(float));
	float * pfY = pfX + nTimingChartPoints;
	int i, n, nSubset = 0;

	if (pfX == NULL)
		return;
	for (i = 0; i < MAX_TIMING_STREAMS * 2; i++)
	{
		TIMINGPOINTS * pl = &timingline[i];
		int nFirst;

		if (pl->pfX == NULL)
			continue;
		memset(pfX, 0, nTimingChartPoints * 2 * sizeof(float));
		EnterCriticalSection(&csTiming);
		nFirst = (pl->nCount == nTimingChartPoints) ? pl->nNext : 0;
		for (n = 0; n < pl->nCount; n++)
		{
			pfX[n] = pl->pfX[(nFirst + n) % nTimingChartPoints];
			pfY[n] = pl->pfY[(nFirst + n) % nTimingChartPoints];
		}
		LeaveCriticalSection(&csTiming);
		// Those not used yet go on top of the last one
		for (; n > 0 && n < nTimingChartPoints; n++)
		{
			pfX[n] = pfX[n - 1];
			pfY[n] = pfY[n - 1];
		}
		PEvsetEx(hPE, PEP_faXDATA, nSubset * nTimingChartPoints, nTimingChartPoints, pfX, NULL);
		PEvsetEx(hPE, PEP_faYDATA, nSubset * nTimingChartPoints, nTimingChartPoints, pfY, NULL);
		nSubset++;
	}
	LocalFree(pfX);
	PEreinitialize(hPE);
	PEresetimage(hPE, 0, 0);
}

static LRESULT FAR PASCAL TimingChartWindowProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	switch(uMsg)
	{
	case WM_CREATE:
		{
			static DWORD dwColors[] = {RGB(198, 0, 0), RGB(0, 198, 0), RGB(198, 198, 0), RGB(0, 0, 198), RGB(198, 0, 198),
									   RGB(0, 198, 198), RGB(192, 192, 192), RGB(148, 0, 0), RGB(0, 148, 0)};
			LPCREATESTRUCT lpcs = (LPCREATESTRUCT)lParam;
			int nChartIndex = *((int*)lpcs->lpCreateParams);
			int i, nSubset = 0;
			RECT rect;
			HWND hPE;

			SendMessage(hWnd, WM_SETICON, ICON_BIG, (LPARAM)v->hDialogIcon);
			SendMessage(hWnd, WM_SETTEXT, 0, (LPARAM)"Video/Audio Timing Chart");
			GetClientRect(hWnd, &rect);
			hPE = v->m_hPE[nChartIndex] = PEcreate(PECONTROL_SGRAPH, WS_VISIBLE, &rect, hWnd, 1001);
			for (i = 0; i < MAX_TIMING_STREAMS * 2; i++)
			{
				if (timingline[i].pfX != NULL)
					nSubset++;
			}
			PEnset(hPE, PEP_nSUBSETS, nSubset);
			PEnset(hPE, PEP_nPOINTS, nTimingChartPoints);
			nSubset = 0;
			for (i = 0; i < MAX_TIMING_STREAMS * 2; i++)
			{
				char szLabel[64], szPID[32];

				if (timingline[i].pfX == NULL)
					continue;
				FormatTimingPID(szPID, i / 2);
				wsprintf(szLabel, (i & 1) ? "PTS PID %s" : "PCR PID %s", szPID);
				PEvsetcell(hPE, PEP_szaSUBSETLABELS, nSubset, szLabel);
				PEvsetcell(hPE, PEP_dwaSUBSETCOLORS, nSubset, &dwColors[nSubset % (sizeof(dwColors) / sizeof(DWORD))]);
				nSubset++;
			}
			PEnset(hPE, PEP_nPLOTTINGMETHOD, PEGPM_POINTSPLUSLINE);
			PEszset(hPE, PEP_szMAINTITLE, "Video/Audio Timing");
			PEszset(hPE, PEP_szSUBTITLE, "");
			PEszset(hPE, PEP_szXAXISLABEL, "Time (seconds)");
			PEszset(hPE, PEP_szYAXISLABEL, "PCR/PTS (seconds)");
			SetupCommonProperties(hPE);
			Charting__UpdateQuickStyle(nChartIndex);
			UpdateTimingChart(nChartIndex);
			SetTimer(hWnd, 100 + nChartIndex, v->nGraphRefreshRate, NULL);
			CheckCommonGraphMessages(hWnd, uMsg, wParam, lParam);
		}
		break;
	case WM_TIMER:
		UpdateTimingChart(GetWindowLong(hWnd, GWL_USERDATA));
		InvalidateRect(hWnd, NULL, FALSE);
		break;
	case WM_DESTROY:
		EnterCriticalSection(&csTiming);
		fTimingChart = FALSE;
		nTimingStreams = 0;
		TimingChartFree();
		LeaveCriticalSection(&csTiming);
		// note - no break
	default:
		if (CheckCommonGraphMessages(hWnd, uMsg, wParam, lParam) == TRUE)
			break;
		return DefWindowProc(hWnd, uMsg, wParam, lParam);
	}

	return FALSE;
}

void TimingChart_Show(HWND hWnd, WORD wMenuID)
{
	BOOL fOK = TRUE;
	int i, nChartIndex;

	if (fTimingLog)
	{
		MessageBox(hWnd, "Video and audio charting disabled while logging enabled", gszAppName, MB_ICONSTOP);
		return;
	}
	if (fTimingChart)		// there is one set of data, so one chart
	{
		MessageBox(hWnd, "The video/audio timing chart is already open", gszAppName, MB_ICONINFORMATION);
		return;
	}
	if (!CheckTimingProgram(hWnd))
		return;
	if (SetupTimingStreams() == FALSE)
	{
		MessageBox(hWnd, "No appropriate streams found in selected program", gszAppName, MB_ICONSTOP);
		return;
	}
	EnterCriticalSection(&csTiming);
	nTimingChartPoints = max(10, min(v->nGraphHistoricalPoints, 10000));
	for (i = 0; i < nTimingStreams * 2 && fOK; i++)
	{
		if (timing[i / 2].nFlags & ((i & 1) ? ~TIMING_PCR : TIMING_PCR))
		{
			timingline[i].pfX = LocalAlloc(LPTR, nTimingChartPoints * 2 * sizeof(float));
			if (timingline[i].pfX == NULL)
				fOK = FALSE;
			else
				timingline[i].pfY = timingline[i].pfX + nTimingChartPoints;
		}
	}
	dwTimingChartStart = GetTickCount();
	fTimingBase = FALSE;
	fTimingChart = TRUE;
	LeaveCriticalSection(&csTiming);
	if (fOK)
	{
		nChartIndex = CreateChartWindow(hWnd, TimingChartWindowProc, 0, wMenuID);
		if (v->hWndChart[nChartIndex] != NULL)
			return;
	}
	EnterCriticalSection(&csTiming);
	fTimingChart = FALSE;
	nTimingStreams = 0;
	TimingChartFree();
	LeaveCriticalSection(&csTiming);
}

// ------------------------------------------------------------------------------------
// Log of continuity and TEI errors

static volatile BOOL fErrorLog = FALSE;
static HANDLE hErrorLog;

static void ErrorLogWrite(int nPID, char * szError, char * szValues)
{
	char szPID[32], szLine[128];
	SYSTEMTIME st;

	if (v->fLoggingCCTEILocal)
		GetLocalTime(&st);
	else
		GetSystemTime(&st);
	wsprintf(szPID, v->szOutputPIDFlags, nPID);
	wsprintf(szLine, "%04d/%02d/%02d %02d:%02d:%02d;%03d,%s,%s%s\r\n",
			 st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
			 szError, szPID, szValues);
	EnterCriticalSection(&csErrorLog);
	if (fErrorLog)
		WriteText(hErrorLog, szLine);
	LeaveCriticalSection(&csErrorLog);
}

void ErrorLog_TEI(int nPID)
{
	if (fErrorLog)
		ErrorLogWrite(nPID, "TEI", "");
}

void ErrorLog_Continuity(int nPID, int nExpected, int nReceived)
{
	char szValues[32];

	if (!fErrorLog)
		return;
	wsprintf(szValues, ",%d,%d", nExpected, nReceived);
	ErrorLogWrite(nPID, "CC", szValues);
}

static UINT_PTR CALLBACK ErrorLogHookProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	switch(uMsg)
	{
	case WM_INITDIALOG:
		CheckRadioButton(hDlg, IDC_LOG_TIME_UTC, IDC_LOG_TIME_LOCAL, v->fLoggingCCTEILocal ? IDC_LOG_TIME_LOCAL : IDC_LOG_TIME_UTC);
		return TRUE;
	case WM_COMMAND:
		if (LOWORD(wParam) == IDC_LOG_TIME_UTC || LOWORD(wParam) == IDC_LOG_TIME_LOCAL)
			v->fLoggingCCTEILocal = IsDlgButtonChecked(hDlg, IDC_LOG_TIME_LOCAL) == BST_CHECKED;
		break;
	}
	return FALSE;
}

void ErrorLog_Toggle(HWND hWnd)
{
	OPENFILENAME ofn;
	char szFile[MAX_PATH] = {0};
	HANDLE hFile;

	if (fErrorLog)
	{
		EnterCriticalSection(&csErrorLog);
		fErrorLog = FALSE;
		CloseHandle(hErrorLog);
		LeaveCriticalSection(&csErrorLog);
		CheckItem(ID_EXPORT_LOGCCTEI, FALSE);
		return;
	}
	memset(&ofn, 0, sizeof(ofn));
	ofn.lStructSize	= sizeof(ofn);
	ofn.hwndOwner = hWnd;
	ofn.lpstrFile = szFile;
	ofn.nMaxFile = MAX_PATH;
	ofn.lpstrFilter = "CSV Files (*.csv)\0*.csv\0All Files (*.*)\0*.*\0\0";
	ofn.lpstrTitle = "Log Continuity/TEI errors";
	ofn.lpstrDefExt = "csv";
	ofn.lpstrInitialDir = v->szLogCCTEIFolder;
	ofn.Flags =  OFN_HIDEREADONLY | OFN_OVERWRITEPROMPT | OFN_EXPLORER | OFN_ENABLEHOOK | OFN_ENABLETEMPLATE;
	ofn.lpfnHook = ErrorLogHookProc;
	ofn.lpTemplateName = MAKEINTRESOURCE(IDD_LOG_TIME_HOOK);
	ofn.hInstance = v->hInstance;
	if (myGetSaveFileName(&ofn) == FALSE)
		return;
	hFile = CreateFile(szFile, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (hFile == INVALID_HANDLE_VALUE)
	{
		MessageBox(hWnd, "Unable to open the continuity/TEI log file", gszAppName, MB_ICONSTOP);
		return;
	}
	WriteText(hFile, "Date/Time, CC/TEI, PID, Expected(CC), Received(CC)\r\n");
	hErrorLog = hFile;
	fErrorLog = TRUE;
	CheckItem(ID_EXPORT_LOGCCTEI, TRUE);
}

// The counters on the main window: 1.234k and 1.234m if "Scale CC/TEI counters" is on
void FormatErrorCount(char * szOutput, int nCount)
{
	if (!v->fScaleCCTEICounters || nCount < 1000)
		wsprintf(szOutput, "%d", nCount);
	else if (nCount < 1000000)
		sprintf(szOutput, "%.3fk", (double)nCount / 1000.0);
	else
		sprintf(szOutput, "%.3fm", (double)nCount / 1000000.0);
}

// ------------------------------------------------------------------------------------
// TSBitCounter: every few seconds adds a line with the bits of each program to a CSV file per day

#define BIT_COUNTER_TIMER 257

static volatile BOOL fBitCounter = FALSE;
static volatile LONG lBitCounterPackets[8192];

BOOL BitCounter_Active()
{
	return fBitCounter;
}

// Every PID is taken once, by the first one that asks for it
static __int64 TakePackets(int nPID)
{
	return InterlockedExchange(&lBitCounterPackets[nPID & 0x1fff], 0);
}

static __int64 TakeCADescriptors(BYTE * pDescriptors, int nLength)
{
	__int64 lnPackets = 0;
	int i;

	if (pDescriptors == NULL)
		return 0;
	for (i = 0; i + 2 <= nLength; i += 2 + pDescriptors[i + 1])
	{
		if (pDescriptors[i] == 9 && pDescriptors[i + 1] >= 4 && i + 6 <= nLength)
			lnPackets += TakePackets((pDescriptors[i + 4] << 8) | pDescriptors[i + 5]);
	}
	return lnPackets;
}

static void AppendPackets(char * szLine, __int64 lnPackets)
{
	__int64 lnBits = lnPackets * BITS_PER_PACKET;

	if (v->fTSBitCounterAverages)
		lnBits /= v->nTSBitCounterRate;
	sprintf(szLine + lstrlen(szLine), "%I64d,", lnBits);
}

static VOID CALLBACK BitCounterTimer(HWND hWnd, UINT uMsg, UINT_PTR idEvent, DWORD dwTime)
{
	static int nSIPIDs[] = {0x00, 0x01, 0x02, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x1c, 0x1d, 0x1e, 0x1f};
	__int64 lnSI = 0, lnGhost = 0, lnNull, lnTotal = 0;
	int i, nPrograms = 0;
	char * szHeader, * szPrograms, szLine[256], szFile[MAX_PATH + 16];
	DWORD dwSizeHigh = 0;
	SYSTEMTIME st;
	HANDLE hFile;

	if (!fBitCounter)
		return;
	for (i = 0; i < MAX_PAT_ENTRIES && v->pat.pmt[i].nPMTPID != 0; i++)
		nPrograms++;
	szHeader = LocalAlloc(LPTR, 64 + nPrograms * 300);
	szPrograms = LocalAlloc(LPTR, 64 + nPrograms * 24);
	if (szHeader == NULL || szPrograms == NULL)
	{
		LocalFree(szHeader);
		LocalFree(szPrograms);
		return;
	}

	// SI first, then the programs, and what is left over is not in any table
	lnNull = TakePackets(0x1fff);
	for (i = 0; i < sizeof(nSIPIDs) / sizeof(int); i++)
	{
		if (nSIPIDs[i] < 2 || v->nNetworkPID == 0x0010)
			lnSI += TakePackets(nSIPIDs[i]);
	}
	for (i = 0; i < MAX_CAT_DESCRIPTORS && v->cat.pDescriptor[i] != NULL; i++)
		lnSI += TakeCADescriptors(v->cat.pDescriptor[i], 2 + v->cat.pDescriptor[i][1]);
	if (v->nNetworkPID == 0x1ffb || v->nNetworkPID == 0x1ffc)
		lnSI += TakePackets(v->nNetworkPID);
	if (v->nNetworkPID == 0x1ffb)
	{
		for (i = 0; i < MAX_MGT_ENTRIES && v->mgt[i].nTableType != -1; i++)
			lnSI += TakePackets(v->mgt[i].nTablePID);
	}

	lstrcpy(szHeader, "Date,Time,SI,Ghost,NULL,");
	for (i = 0; i < nPrograms; i++)
	{
		PPMT pPMT = &v->pat.pmt[i];
		__int64 lnProgram;
		int nES, nEnd = lstrlen(szHeader);

		if (pPMT->nProgramNumber == 0)
			continue;
		if (v->pChannelData[pPMT->nProgramNumber] != NULL)
			_snprintf(szHeader + nEnd, 299, "Prog.%d(%.200s),", pPMT->nProgramNumber, Text_ShortNameANSI(pPMT->nProgramNumber));
		else
			wsprintf(szHeader + nEnd, "Prog.%d,", pPMT->nProgramNumber);
		lnProgram = TakePackets(pPMT->nPMTPID);
		lnProgram += TakeCADescriptors(pPMT->pProgramInfo, pPMT->nProgramInfoLength);
		for (nES = 0; nES < MAX_ESLIST_ENTRIES && pPMT->es[nES].nESPID != 0; nES++)
		{
			lnProgram += TakePackets(pPMT->es[nES].nESPID);
			lnProgram += TakeCADescriptors(pPMT->es[nES].pDescriptors, pPMT->es[nES].nDescriptorsLength);
		}
		if (pPMT->nPCRPID != 0)
			lnProgram += TakePackets(pPMT->nPCRPID);
		AppendPackets(szPrograms, lnProgram);
		lnTotal += lnProgram;
	}
	lstrcat(szHeader, "Total\r\n");
	for (i = 0; i < 8192; i++)
		lnGhost += TakePackets(i);
	lnTotal += lnSI + lnGhost + lnNull;

	GetSystemTime(&st);
	CreateDirectory(v->szTSBitCounterFolder, NULL);
	wsprintf(szFile, "%s%s%04d%02d%02d.csv", v->szTSBitCounterFolder,
			 v->szTSBitCounterFolder[lstrlen(v->szTSBitCounterFolder) - 1] == '\\' ? "" : "\\",
			 st.wYear, st.wMonth, st.wDay);
	hFile = CreateFile(szFile, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (hFile != INVALID_HANDLE_VALUE)
	{
		if (GetFileSize(hFile, &dwSizeHigh) == 0 && dwSizeHigh == 0)
			WriteText(hFile, szHeader);
		SetFilePointer(hFile, 0, NULL, FILE_END);
		wsprintf(szLine, "%04d/%02d/%02d,%02d:%02d:%02d,", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
		AppendPackets(szLine, lnSI);
		AppendPackets(szLine, lnGhost);
		AppendPackets(szLine, lnNull);
		WriteText(hFile, szLine);
		WriteText(hFile, szPrograms);
		szLine[0] = '\0';
		AppendPackets(szLine, lnTotal);
		lstrcpy(szLine + lstrlen(szLine) - 1, "\r\n");
		WriteText(hFile, szLine);
		CloseHandle(hFile);
	}
	LocalFree(szHeader);
	LocalFree(szPrograms);
}

void BitCounter_Toggle(HWND hWnd)
{
	int i;

	if (fBitCounter)
	{
		KillTimer(v->hWndMainWindow, BIT_COUNTER_TIMER);
		fBitCounter = FALSE;
		CheckItem(ID_EXPORT_LOGTSBITCOUNTER, FALSE);
		return;
	}
	if (lstrlen(v->szTSBitCounterFolder) == 0)
	{
		MessageBox(hWnd, "Please set the TSBitCounter output folder first", gszAppName, MB_ICONINFORMATION);
		if (DialogBox(v->hInstance, MAKEINTRESOURCE(IDD_TSBITCOUNTER), hWnd, TSBitCounterDlgProc) != TRUE)
			return;
	}
	if (v->nTSBitCounterRate <= 0)
		v->nTSBitCounterRate = 60;
	for (i = 0; i < 8192; i++)
		TakePackets(i);
	fBitCounter = TRUE;
	SetTimer(v->hWndMainWindow, BIT_COUNTER_TIMER, v->nTSBitCounterRate * 1000, BitCounterTimer);
	CheckItem(ID_EXPORT_LOGTSBITCOUNTER, TRUE);
}

BOOL CALLBACK TSBitCounterDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	switch(uMsg)
	{
	case WM_INITDIALOG:
		SendDlgItemMessage(hDlg, IDC_TSBC_FOLDER, EM_LIMITTEXT, MAX_PATH - 1, 0);
		SetDlgItemText(hDlg, IDC_TSBC_FOLDER, v->szTSBitCounterFolder);
		SetDlgItemInt(hDlg, IDC_TSBC_RATE, v->nTSBitCounterRate > 0 ? v->nTSBitCounterRate : 60, FALSE);
		CheckDlgButton(hDlg, IDC_TSBC_AVERAGES, v->fTSBitCounterAverages ? BST_CHECKED : BST_UNCHECKED);
		return TRUE;
	case WM_COMMAND:
		switch(LOWORD(wParam))
		{
		case IDOK:
			{
				int nRate = GetDlgItemInt(hDlg, IDC_TSBC_RATE, NULL, FALSE);
				char szFolder[MAX_PATH];

				if (nRate <= 0 || nRate > 86400)
				{
					MessageBox(hDlg, "Please set the logging period to between 1 and 86400 seconds", gszAppName, MB_ICONSTOP);
					break;
				}
				GetDlgItemText(hDlg, IDC_TSBC_FOLDER, szFolder, sizeof(szFolder));
				if (lstrlen(szFolder) == 0)
				{
					MessageBox(hDlg, "Please set the TSBitCounter output folder", gszAppName, MB_ICONSTOP);
					break;
				}
				lstrcpy(v->szTSBitCounterFolder, szFolder);
				v->nTSBitCounterRate = nRate;
				v->fTSBitCounterAverages = IsDlgButtonChecked(hDlg, IDC_TSBC_AVERAGES) == BST_CHECKED;
				if (fBitCounter)
					SetTimer(v->hWndMainWindow, BIT_COUNTER_TIMER, nRate * 1000, BitCounterTimer);
				EndDialog(hDlg, TRUE);
			}
			break;
		case IDCANCEL:
			EndDialog(hDlg, FALSE);
			break;
		case IDC_TSBC_BROWSE:
			{
				BROWSEINFO bi;
				char szFolder[MAX_PATH] = {0};
				LPITEMIDLIST pidl;

				memset(&bi, 0, sizeof(bi));
				bi.hwndOwner = hDlg;
				bi.lpszTitle = "Select output folder for TSBitCounter data";
				bi.ulFlags = BIF_NEWDIALOGSTYLE | BIF_RETURNONLYFSDIRS;
				pidl = SHBrowseForFolder(&bi);
				if (pidl != NULL)
				{
					if (SHGetPathFromIDList(pidl, szFolder))
						SetDlgItemText(hDlg, IDC_TSBC_FOLDER, szFolder);
					CoTaskMemFree(pidl);
				}
			}
			break;
		}
		break;
	}
	return FALSE;
}

// ------------------------------------------------------------------------------------
// Missing PIDs: those the tables refer to that have not been seen since the program was started
// or retuned

static void NoteCADescriptors(BYTE * pUsed, BYTE * pDescriptors, int nLength)
{
	int i;

	if (pDescriptors == NULL)
		return;
	for (i = 0; i + 2 <= nLength; i += 2 + pDescriptors[i + 1])
	{
		if (pDescriptors[i] == 9 && pDescriptors[i + 1] >= 4 && i + 6 <= nLength)
			pUsed[((pDescriptors[i + 4] << 8) | pDescriptors[i + 5]) & 0x1fff] = 1;
	}
}

BOOL CALLBACK MissingPIDsDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	switch(uMsg)
	{
	case WM_INITDIALOG:
		{
			BYTE bUsed[8192] = {0};
			int i, nES, nMissing = 0;

			SetWindowText(hDlg, "Missing PIDs");
			ShowWindow(GetDlgItem(hDlg, IDC_PID_LIST_NOTE), SW_HIDE);
			ShowWindow(GetDlgItem(hDlg, IDC_PID_LIST_CC_NOTE), SW_HIDE);
			bUsed[0] = 1;
			for (i = 0; i < MAX_PAT_ENTRIES && v->pat.pmt[i].nPMTPID != 0; i++)
			{
				PPMT pPMT = &v->pat.pmt[i];

				bUsed[pPMT->nPMTPID & 0x1fff] = 1;
				bUsed[pPMT->nPCRPID & 0x1fff] = 1;
				NoteCADescriptors(bUsed, pPMT->pProgramInfo, pPMT->nProgramInfoLength);
				for (nES = 0; nES < MAX_ESLIST_ENTRIES && pPMT->es[nES].nESPID != 0; nES++)
				{
					bUsed[pPMT->es[nES].nESPID & 0x1fff] = 1;
					NoteCADescriptors(bUsed, pPMT->es[nES].pDescriptors, pPMT->es[nES].nDescriptorsLength);
				}
			}
			for (i = 0; i < MAX_CAT_DESCRIPTORS && v->cat.pDescriptor[i] != NULL; i++)
			{
				bUsed[1] = 1;
				NoteCADescriptors(bUsed, v->cat.pDescriptor[i], 2 + v->cat.pDescriptor[i][1]);
			}
			bUsed[0x1fff] = 0;		// "no PCR"
			for (i = 0; i < 8192; i++)
			{
				if (bUsed[i] && !v->fPIDActive[i])
				{
					char szPID[256] = {0};

					GetPIDTooltipInfo(i, szPID);
					SendDlgItemMessage(hDlg, IDC_PID_LISTBOX, LB_ADDSTRING, 0, (LPARAM)szPID);
					nMissing++;
				}
			}
			if (nMissing == 0)
				SendDlgItemMessage(hDlg, IDC_PID_LISTBOX, LB_ADDSTRING, 0, (LPARAM)"No missing PIDs");
			SetFocus(GetDlgItem(hDlg, IDOK));
		}
		break;
	case WM_COMMAND:
		switch(LOWORD(wParam))
		{
		case IDOK:
		case IDCANCEL:
			EndDialog(hDlg, TRUE);
			break;
		case IDC_PID_LIST_COPY:
			CopyListControlToClipboard(GetDlgItem(hDlg, IDC_PID_LISTBOX), TRUE);
			break;
		}
		break;
	}
	return FALSE;
}

// ------------------------------------------------------------------------------------
// PID Graphic: one dot for every packet of the selected program, in the colour of its stream

#define GRAPHIC_SIZE (1 << 23)			// packets kept; enough to fill a 4K screen
#define GRAPHIC_LEGEND_HEIGHT 18

static HWND hDlgGraphic = NULL;
static BYTE * pGraphic = NULL;			// colour number of each packet, a ring
static volatile LONG lGraphicFill;		// packets so far; wraps, which is fine with a power of 2
static BYTE bGraphicPID[8192];			// colour number of each PID, 0 is not shown
static int nGraphicPIDs[255], nGraphicPIDCount;
static volatile BOOL fGraphic = FALSE;

static COLORREF GraphicColor(int nNumber)
{
	static COLORREF color[] = {RGB(255, 0, 0), RGB(0, 255, 0), RGB(64, 96, 255), RGB(255, 255, 0), RGB(255, 0, 255), RGB(0, 255, 255),
							   RGB(255, 128, 0), RGB(255, 255, 255), RGB(160, 96, 255), RGB(0, 160, 0), RGB(160, 160, 160), RGB(160, 80, 0)};

	return color[(nNumber - 1) % (sizeof(color) / sizeof(COLORREF))];
}

static void PaintGraphic(HWND hDlg)
{
	PAINTSTRUCT ps;
	BITMAPINFO bmi;
	DWORD * pPixels, dwColors[256] = {0};
	RECT rc;
	HDC hDC = BeginPaint(hDlg, &ps);
	int nW, nH, i, x;

	GetClientRect(hDlg, &rc);
	nW = rc.right;
	nH = rc.bottom - GRAPHIC_LEGEND_HEIGHT;
	if (nW > 0 && nH > 0 && pGraphic != NULL && (pPixels = LocalAlloc(LPTR, nW * nH * sizeof(DWORD))) != NULL)
	{
		DWORD dwEnd = (DWORD)lGraphicFill;
		DWORD dwCount = (DWORD)nW * nH;
		DWORD dwStart = 0, n;

		// Fills from the top left; once full whole lines scroll out at the top
		if (dwEnd > dwCount)
		{
			dwStart = ((dwEnd - dwCount) / nW + 1) * nW;
			dwCount = dwEnd - dwStart;
		}
		else
			dwCount = dwEnd;
		if (dwCount > GRAPHIC_SIZE)
		{
			dwStart += dwCount - GRAPHIC_SIZE;
			dwCount = GRAPHIC_SIZE;
		}
		for (i = 1; i < 256; i++)
		{
			COLORREF c = GraphicColor(i);

			dwColors[i] = (GetRValue(c) << 16) | (GetGValue(c) << 8) | GetBValue(c);
		}
		for (n = 0; n < dwCount; n++)
			pPixels[n] = dwColors[pGraphic[(dwStart + n) & (GRAPHIC_SIZE - 1)]];
		memset(&bmi, 0, sizeof(bmi));
		bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
		bmi.bmiHeader.biWidth = nW;
		bmi.bmiHeader.biHeight = -nH;
		bmi.bmiHeader.biPlanes = 1;
		bmi.bmiHeader.biBitCount = 32;
		SetDIBitsToDevice(hDC, 0, 0, nW, nH, 0, 0, 0, nH, pPixels, &bmi, DIB_RGB_COLORS);
		LocalFree(pPixels);
	}

	// PIDs in their colours below it
	rc.top = max(0, nH);
	FillRect(hDC, &rc, GetStockObject(BLACK_BRUSH));
	SetBkMode(hDC, TRANSPARENT);
	SelectObject(hDC, GetStockObject(DEFAULT_GUI_FONT));
	for (i = 0, x = 4; i < nGraphicPIDCount && x < nW; i++)
	{
		char szPID[32];
		SIZE size;

		wsprintf(szPID, v->szOutputPIDFlags, nGraphicPIDs[i]);
		SetTextColor(hDC, GraphicColor(i + 1));
		TextOut(hDC, x, rc.top + 2, szPID, lstrlen(szPID));
		GetTextExtentPoint32(hDC, szPID, lstrlen(szPID), &size);
		x += size.cx + 10;
	}
	EndPaint(hDlg, &ps);
}

static BOOL CALLBACK PIDGraphicDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	switch(uMsg)
	{
	case WM_INITDIALOG:
		SendMessage(hDlg, WM_SETICON, ICON_BIG, (LPARAM)v->hDialogIcon);
		SetTimer(hDlg, 1, 100, NULL);
		return TRUE;
	case WM_TIMER:
		InvalidateRect(hDlg, NULL, FALSE);
		return TRUE;
	case WM_SIZE:
		InvalidateRect(hDlg, NULL, FALSE);
		return TRUE;
	case WM_ERASEBKGND:
		SetWindowLongPtr(hDlg, DWLP_MSGRESULT, TRUE);
		return TRUE;
	case WM_PAINT:
		PaintGraphic(hDlg);
		return TRUE;
	case WM_COMMAND:
		if (LOWORD(wParam) == IDCANCEL)
			DestroyWindow(hDlg);
		return TRUE;
	case WM_CLOSE:
		DestroyWindow(hDlg);
		return TRUE;
	case WM_DESTROY:
		KillTimer(hDlg, 1);
		fGraphic = FALSE;		// the buffer stays: the parser may be writing to it right now
		if (!IsIconic(hDlg) && !IsZoomed(hDlg))
		{
			RECT rc;

			GetWindowRect(hDlg, &rc);
			v->nPIDGraphicWindowX = rc.left;
			v->nPIDGraphicWindowY = rc.top;
			v->nPIDGraphicWindowW = rc.right - rc.left;
			v->nPIDGraphicWindowH = rc.bottom - rc.top;
		}
		hDlgGraphic = NULL;
		return TRUE;
	}
	return FALSE;
}

void PIDGraphic_Show(HWND hWnd)
{
	char szTitle[64];
	int i;
	PPMT pPMT;

	if (hDlgGraphic != NULL)
		DestroyWindow(hDlgGraphic);		// again, for the program that's selected now
	if (v->nSelectedProgram == -1)
	{
		MessageBox(hWnd, "Please select a program by clicking on a PMT PID or thumbnail before using this function", gszAppName, MB_ICONINFORMATION);
		return;
	}
	if (pGraphic == NULL)
		pGraphic = LocalAlloc(LPTR, GRAPHIC_SIZE);
	if (pGraphic == NULL)
		return;
	memset(bGraphicPID, 0, sizeof(bGraphicPID));
	nGraphicPIDCount = 0;
	pPMT = &v->pat.pmt[v->nSelectedProgram];
	for (i = 0; i < MAX_ESLIST_ENTRIES && i < 255 && pPMT->es[i].nESPID != 0; i++)
	{
		int nPID = pPMT->es[i].nESPID & 0x1fff;

		if (bGraphicPID[nPID] == 0)
		{
			nGraphicPIDs[nGraphicPIDCount++] = nPID;
			bGraphicPID[nPID] = (BYTE)nGraphicPIDCount;
		}
	}
	lGraphicFill = 0;
	hDlgGraphic = CreateDialog(v->hInstance, MAKEINTRESOURCE(IDD_PID_GRAPHIC), hWnd, PIDGraphicDlgProc);
	if (hDlgGraphic == NULL)
		return;
	wsprintf(szTitle, "PID Graphic - Program %d", pPMT->nProgramNumber);
	SetWindowText(hDlgGraphic, szTitle);
	if (v->nPIDGraphicWindowW > 0 && v->nPIDGraphicWindowH > 0)
	{
		int nX = v->nPIDGraphicWindowX, nY = v->nPIDGraphicWindowY;

		ValidateWindowXY(&nX, &nY);
		SetWindowPos(hDlgGraphic, NULL, nX, nY, v->nPIDGraphicWindowW, v->nPIDGraphicWindowH, SWP_NOZORDER);
	}
	fGraphic = TRUE;
	ShowWindow(hDlgGraphic, SW_SHOW);
}

// ------------------------------------------------------------------------------------

void Charts257_Init()
{
	InitializeCriticalSection(&csTiming);
	InitializeCriticalSection(&csErrorLog);
}

void Charts257_Packet(int nPID, BYTE * pPacket)
{
	if (fBitCounter)
		InterlockedIncrement(&lBitCounterPackets[nPID]);
	if (nTimingStreams)
		TimingPacket(nPID, pPacket);
	if (fGraphic && bGraphicPID[nPID])
	{
		pGraphic[lGraphicFill & (GRAPHIC_SIZE - 1)] = bGraphicPID[nPID];
		lGraphicFill++;
	}
}
#endif LITE
