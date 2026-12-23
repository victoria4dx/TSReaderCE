#ifdef PRO

#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>

#include "TSReader.h"
#include "bcdmux.h"
#include "util.h"
#include "CCDecoder.h"

#include "resource.h"
#include "switches_257.h"
#include <stdio.h>
#include <time.h>
#include "monitor_257.h"

extern PVARIABLES v;
extern char gszAppName[];
extern char gszKeyName[];

// in TSReader.c
void GetSourceInfoLine(int nLine, char * szOutput);
BOOL GetPIDTooltipInfo(int nPID, char * szString);

double GetStreamMonitorTime()
{
	double dRetVal = 0.0;

	if (v->lnMuxRatePCR && !v->fStreamMonitorClockSystem)
	{
		dRetVal = (1.0/27000000.0) * (double)v->lnMuxRatePCR;
	}
	else
	{
		LARGE_INTEGER lnCount;

		QueryPerformanceCounter(&lnCount);
		dRetVal = (double)lnCount.QuadPart / (double)v->lnTicksPerSecond;
	}

	return dRetVal;
}

// szText needs room for MAX_ALARM_TEXT characters; szData is what the alarm log has for the alarm
void TranslateAlarmCode(char * szText, int nAlarmCode, int nAlarmSubcode, char * szData)
{
	if (szData == NULL)
		szData = "";
	switch(nAlarmCode)
	{
	case MONITOR_ETR290_1_1:
		lstrcpy(szText, "1.1: TS_sync_loss: Loss of synchronization with consideration of hysteresis parameters");
		break;
	case MONITOR_ETR290_1_2:
		lstrcpy(szText, "1.2: Sync_byte_error: Sync byte not equal 0x47");
		break;
	case MONITOR_ETR290_1_3:			// Continuity_count_error
		lstrcpy(szText, "1.3: PAT_error: ");
		switch(nAlarmSubcode)
		{
		case 0:
			lstrcat(szText, "PID 0x0000 does not occur at least every 0.5 seconds");
			break;
		case 1:
			lstrcat(szText, "PID 0x0000 does not contain a table_id 0x00 ( i.e. a PAT)");
			break;
		case 2:
			lstrcat(szText, "Scrambling_control_field is not 00 for PID 0x0000");
			break;
		}
		break;
	case MONITOR_ETR290_1_4:			// Continuity_count_error
		wsprintf(szText, "1.4: Continuity_count_error: Incorrect packet order (%s)", szData);
		break;
	case MONITOR_ETR290_1_5:
		lstrcpy(szText, "1.5: PMT_error: ");
		switch(nAlarmSubcode)
		{
		case 0:
			lstrcat(szText, "Sections with table_id 0x02, do not occur at least every 0.5 seconds");
			break;
		case 1:
			lstrcat(szText, "Scrambling_control_field is not 00 for all PIDs containing sections with table_id 0x02");
			break;
		}
		break;
	case MONITOR_PID_RATE:
		wsprintf(szText, "TSR: PID rate too low - %s", szData);
		break;
	case MONITOR_ETR290_2_1:			// Transport_error
		lstrcpy(szText, "2.1: Transport_error: Transport_error_indicator is the TS-Header is set to \"1\"");
		break;
	case MONITOR_ETR290_2_2:			// CRC_error
		lstrcpy(szText, "2.2: CRC_error: CRC error occured in CAT, PAT, PMT, NIT, EIT, BAT, SDT or TOT table");
		break;
	case MONITOR_ETR290_2_3:			// PCR_error
		wsprintf(szText, "2.3: PCR_error: Time interval between two consecutive PCR values more than %d ms (%s)", (int)(sw.dPCRLimit * 1000.0 + 0.5), szData);
		break;
	case MONITOR_ETR290_2_6:			// CAT_error
		lstrcpy(szText, "2.6: CAT_error: Scrambled packets with no CAT or CAT with table_id other than 0x01");
		break;
	case MONITOR_ETR290_3_1:			// NIT_error
		lstrcpy(szText, "3.1: NIT_error: ");
		switch(nAlarmSubcode)
		{
		case 0:
			lstrcat(szText, "Section with table_id other than 0x40 or 0x41 or 0x72 found on PID 0x0010");
			break;
		case 1:
			lstrcat(szText, "No section with table_id 0x40 or 0x41 in PID 0x0010 for more than 10 seconds");
			break;
		}
		break;
	case MONITOR_ETR290_3_4:			// Unreferenced_PID
		wsprintf(szText, "3.4: Unreferenced_PID: One of more PIDs not referenced by PMT/PSI tables (%s)", szData);
		break;
	case MONITOR_ETR290_3_5:
		lstrcpy(szText, "3.5: SDT_error: ");
		switch(nAlarmSubcode)
		{
		case 0:
			lstrcat(szText, "Sections with table_id = 0x42 (SDT, actual TS) not present on PID 0x0011 for more than 2 seconds");
			break;
		case 1:
			lstrcat(szText, "Sections with table_ids other than 0x42, 0x46, 0x4A or 0x72 found on PID 0x0011");
			break;
		}
		break;
	case MONITOR_ETR290_3_6:
		lstrcpy(szText, "3.6: EIT_error: ");
		switch(nAlarmSubcode)
		{
		case 0:
			lstrcat(szText, "Sections with table_id = 0x4E (EIT-P/F, actual TS) not present on PID 0x0012 for more than 2 seconds");
			break;
		case 1:
			lstrcat(szText, "Sections with table_ids other than in the range 0x4E - 0x6F or 0x72 found on PID 0x0012");
			break;
		}
		break;
	case MONITOR_ETR290_3_7:			// RST_error
		lstrcpy(szText, "3.7: RST_error: Sections with table other than 0x71/0x72 on PID 0x0013");
		break;
	case MONITOR_ETR290_3_8:			// TDT_error
		lstrcpy(szText, "3.8: TDT_error: ");
		switch(nAlarmSubcode)
		{
		case 0:
			lstrcat(szText, "Sections with table_id = 0x70 (TDT) not present on PID 0x0014 for more than 30 seconds");
			break;
		case 1:
			lstrcat(szText, "Sections with table_id other than 0x70, 0x72 (ST) or 0x73 (TOT) found on PID 0x0014");
			break;
		}
		break;
	default:
		wsprintf(szText, "Not implemented yet (nAlarmCode = %d)", nAlarmCode);
		break;
	}
}

void OpenStreamMonitorLogFile()
{
	BOOL fNewFile = FALSE;
	SYSTEMTIME stNow;

	if (sw.fNoMonitorLog)
		return;
	GetLocalTime(&stNow);
	if (v->hStreamMonitorLog == NULL)
		fNewFile = TRUE;
	else
	{
		if (   stNow.wYear != v->stStreamMonitorFile.wYear
			|| stNow.wMonth != v->stStreamMonitorFile.wMonth
			|| stNow.wDay != v->stStreamMonitorFile.wDay)
		{
			fNewFile = TRUE;
			CloseHandle(v->hStreamMonitorLog);
			v->hStreamMonitorLog = NULL;
		}
	}
	if (fNewFile)
	{
		char szStreamMonitorLog[MAX_PATH];

		if (lstrlen(v->szStreamMonitorLogFile))
			lstrcpy(szStreamMonitorLog, v->szStreamMonitorLogFile);
		else
			wsprintf(szStreamMonitorLog, "StreamMonitor-%04d%02d%02d.txt",
					 stNow.wYear, stNow.wMonth, stNow.wDay);
		v->hStreamMonitorLog = CreateFile(szStreamMonitorLog, GENERIC_WRITE, FILE_SHARE_READ, (LPSECURITY_ATTRIBUTES) NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, (HANDLE) NULL);
		if (v->hStreamMonitorLog == INVALID_HANDLE_VALUE)
		{
			OutputDebugString("TSReader: Unable to open the Stream Monitor log file\n");
			v->hStreamMonitorLog = NULL;
			return;
		}
		SetFilePointer(v->hStreamMonitorLog, 0, NULL, FILE_END);
		memcpy(&v->stStreamMonitorFile, &stNow, sizeof(SYSTEMTIME));
	}
}

// FALSE when this minute already had as many messages as the settings allow
static BOOL MonitorEmailAllowed()
{
	static DWORD dwMinute;
	static int nMessages;
	DWORD dwNow = (DWORD)(time(NULL) / 60);

	if (!v->fStreamMonitorEmailLimited)
		return TRUE;
	if (dwNow != dwMinute)
	{
		dwMinute = dwNow;
		nMessages = 0;
	}
	if (nMessages >= v->nStreamMonitorEmailLimitedCount)
	{
		OutputDebugString("TSReader: Stream Monitor - too many messages in 1 minute\n");
		return FALSE;
	}
	nMessages++;
	return TRUE;
}

static void MonitorSendEmail(char * szLogDescription, char * szAlarmMessage)
{
	char szSubject[MAX_ALARM_TEXT];
	char * szEmailBody, * szColon;

	if (!MonitorEmailAllowed())
		return;
	szEmailBody = LocalAlloc(LPTR, lstrlen(szAlarmMessage) + sizeof(szSubject) + 256);
	if (szEmailBody == NULL)
		return;
	lstrcpy(szSubject, szLogDescription);
	szColon = strchr(szSubject, ':');
	if (szColon != NULL)
		szColon = strchr(szColon + 1, ':');
	if (szColon != NULL)
		*szColon = '\0';
	sprintf(szEmailBody, "Subject: %s%s\r\n\r\n%s\r\n", v->szStreamMonitorMailSubjectPrefix, szSubject, szAlarmMessage);
	SendEmail(NewEmail(szEmailBody));
}

void MonitorAlarmOn(int nAlarmIndex, HWND hDlg, int nAlarmSubcode, char * szData)
{
	DWORD dwWritten;
	LV_ITEM lvi; 
	SYSTEMTIME stLocal;
	STREAMMONITORLOG * psml;
	char szLogDescription[MAX_ALARM_TEXT];
	char szAlarmMessage[MAX_ALARM_TEXT + 256];

	memset(&lvi, 0, sizeof(lvi));

	v->sm[nAlarmIndex].nStatus = 2;	// alarm
	PostMessage(hDlg, WM_USER + 1, nAlarmIndex, v->sm[nAlarmIndex].nStatus);
	v->sm[nAlarmIndex].lnLastAlarmTime = 0;

	EnterCriticalSection(&v->csStreamMonitorLog);
	psml = &v->sml[v->nStreamMonitorCurrent];
	psml->nAlarmCode = nAlarmIndex;
	psml->nAlarmSubcode = nAlarmSubcode;
	psml->szData = NULL;
	if (szData != NULL)
	{
		psml->szData = LocalAlloc(LMEM_FIXED, lstrlen(szData) + 1);
		if (psml->szData != NULL)
			lstrcpy(psml->szData, szData);
	}
	GetSystemTime(&psml->st);
	SystemTimeToTzSpecificLocalTime(NULL, &psml->st, &stLocal);
	LeaveCriticalSection(&v->csStreamMonitorLog);
	
	TranslateAlarmCode(szLogDescription, nAlarmIndex, nAlarmSubcode, szData);
	wsprintf(szAlarmMessage, "%04d:%02d:%02d %02d:%02d:%02d\t", 
		     stLocal.wYear, stLocal.wMonth, stLocal.wDay,
			 stLocal.wHour, stLocal.wMinute, stLocal.wSecond);
	if (v->fStreamMonitorLogTuner)
	{
		char szTuner[128];

		GetSourceInfoLine(1, szTuner);
		lstrcat(szAlarmMessage, szTuner);
		lstrcat(szAlarmMessage, "\t");
	}
	lstrcat(szAlarmMessage, szLogDescription);
	lstrcat(szAlarmMessage, "\r\n");
	OpenStreamMonitorLogFile();
	if (v->hStreamMonitorLog != NULL)
	{
		WriteFile(v->hStreamMonitorLog, szAlarmMessage, lstrlen(szAlarmMessage), &dwWritten, NULL);
		FlushFileBuffers(v->hStreamMonitorLog);
	}
	if (v->fStreamMonitorEmailEnabled)
		MonitorSendEmail(szLogDescription, szAlarmMessage);

	lvi.pszText = LPSTR_TEXTCALLBACK;   // app. maintains text 
	lvi.mask = LVIF_TEXT | LVIF_PARAM | LVIF_STATE; 
	lvi.iItem = 0; 
	lvi.lParam = (LPARAM)v->nStreamMonitorCurrent;
	ListView_InsertItem(GetDlgItem(hDlg, IDC_MONITOR_LIST), &lvi);

	EnterCriticalSection(&v->csStreamMonitorLog);
	v->nStreamMonitorCurrent++;
	if (v->nStreamMonitorCurrent == v->nStreamMonitorMax)
	{
		STREAMMONITORLOG * sml_new;
		v->nStreamMonitorMax += 100;
		sml_new = LocalAlloc(LPTR, sizeof(STREAMMONITORLOG) * v->nStreamMonitorMax);
		memcpy(sml_new, v->sml, sizeof(STREAMMONITORLOG) * v->nStreamMonitorCurrent);
		LocalFree(v->sml);
		v->sml = sml_new;
	}
	LeaveCriticalSection(&v->csStreamMonitorLog);
}

int GetTotalCRCErrors()
{
	int nRetVal = 0;
	int i;

	for (i = 0; i < 16; i++)
		nRetVal += (int)v->nSIParserCRCs[i];

	return nRetVal;
}
/////
int nMonitorScrambledPATs;
int nMonitorScrambledPMTs;
int nMonitorPCRDelayError;
static double dMonitorPCR[8192];					// last one of each PID
static struct { int nPID; double dDelay; } MonitorPCRErrors[64];	// longest ones since the last alarm, in csStreamMonitorLog
static int nMonitorPCRErrors;
static int nMonitorPIDContinuity[8192];
static DWORD dwMonitorRateLow[8192];				// tick count since when the rate is too low, 0 if it isn't

static void AddMonitorPCRError(int nPID, double dDelay)
{
	int i;

	EnterCriticalSection(&v->csStreamMonitorLog);
	nMonitorPCRDelayError++;
	for (i = 0; i < nMonitorPCRErrors && MonitorPCRErrors[i].nPID != nPID; i++)
		;
	if (i == nMonitorPCRErrors && nMonitorPCRErrors < 64)
	{
		MonitorPCRErrors[nMonitorPCRErrors].nPID = nPID;
		MonitorPCRErrors[nMonitorPCRErrors++].dDelay = dDelay;
	}
	else if (i < nMonitorPCRErrors && dDelay > MonitorPCRErrors[i].dDelay)
		MonitorPCRErrors[i].dDelay = dDelay;
	LeaveCriticalSection(&v->csStreamMonitorLog);
}

// The lists of the alarms: at most MAX_ALARM_DATA characters, without the space at the end
static void AddToAlarmData(char * szData, char * szItem)
{
	if (lstrlen(szData) + lstrlen(szItem) + 1 < MAX_ALARM_DATA)
	{
		if (szData[0] != '\0')
			lstrcat(szData, " ");
		lstrcat(szData, szItem);
	}
}

// PIDs with new continuity errors, at most 8. FALSE if there are none
static BOOL GetNewContinuityErrors(char * szData)
{
	int nPID, nFound = 0;
	char szPID[16];

	szData[0] = '\0';
	EnterCriticalSection(&v->ss.csPIDCounter);
	for (nPID = 0; nPID < 8192; nPID++)
	{
		if (nMonitorPIDContinuity[nPID] != v->nPIDHasContinuityErrors[nPID])
		{
			nMonitorPIDContinuity[nPID] = v->nPIDHasContinuityErrors[nPID];
			if (nMonitorPIDContinuity[nPID] != 0 && nFound++ < 8)		// 0: the counters were reset
			{
				wsprintf(szPID, "%04x", nPID);
				AddToAlarmData(szData, szPID);
			}
		}
	}
	LeaveCriticalSection(&v->ss.csPIDCounter);
	return nFound != 0;
}

static void CheckPIDRates(HWND hDlg)
{
	double dMuxRate = 0.0;
	__int64 lnTotal = v->lnCopyTotalTSPackets;
	DWORD dwNow = GetTickCount() | 1;
	int i;

	if (v->nMuxRateCounter)
		dMuxRate = v->dDisplayMuxRate / (double)v->nMuxRateCounter * 8.0;
	for (i = 0; i < 8192; i++)
	{
		int nPID = v->pc[i].nPID;
		int nMinimum = v->nStreamMonitorMinimumRate[nPID];
		double dRate = v->pc[i].dPIDRate * 8.0;
		char szData[128];

		if (nMinimum == 0)
			continue;
		if (dRate <= 0.0 && lnTotal != 0)		// no clock in this PID: its share of the multiplex
			dRate = dMuxRate * (double)v->pc[i].lnPackets / (double)lnTotal;
		if (dRate <= 0.0 || dRate >= nMinimum)
			dwMonitorRateLow[nPID] = 0;
		else if (dwMonitorRateLow[nPID] == 0)
			dwMonitorRateLow[nPID] = dwNow;
		else if (dwNow - dwMonitorRateLow[nPID] > (DWORD)v->nStreamMonitorAlarmTimeout * 1000)
		{
			wsprintf(szData, "(%04x Current rate %d bps minimum %d bps)", nPID, (int)dRate, nMinimum);
			MonitorAlarmOn(MONITOR_PID_RATE, hDlg, 0, szData);
			dwMonitorRateLow[nPID] = dwNow;
		}
	}
}
/////

DWORD WINAPI StreamMonitorThread(LPVOID lpv)
{
	HWND hDlg = (HWND)lpv;
	int nIndex;
	__int64 lnLastPackets = -1;
	char szData[MAX_ALARM_DATA];

	////
	int nMonitorCATCounter;
	int nMonitorRSTCounter;
	int nMonitorScrambledPATCounter;
	int nMonitorScrambledPMTCounter;
	int nMonitorPCRDelayCounter;
	int nMonitorNITTimingErrors;
	int nMonitorNITTableErrors;
	int nMonitorSDTTimingErrors;
	int nMonitorSDTTableErrors;
	int nMonitorEITTimingErrors;
	int nMonitorEITTableErrors;
	int nMonitorTDTTimingErrors;
	int nMonitorTDTTableErrors;
	////

	for (nIndex = 0; nIndex < MONITOR_COUNT; nIndex++)
	{
		if (v->sm[nIndex].fDisabled)
			v->sm[nIndex].nStatus = 0;
		else
			v->sm[nIndex].nStatus = 1;
		PostMessage(hDlg, WM_USER + 1, nIndex, v->sm[nIndex].nStatus);
	}
	v->nMonitorSyncLossCount = -1;
	v->nMonitorContinuityErrors = -1;
	v->nMonitorTEICounter = -1;
	v->nMonitorCRCCounter = -1;
	v->nMonitorPATTimingErrors = -1;
	v->nMonitorPATTableErrors = -1;
	v->nMonitorPMTTimingErrors = -1;
	nMonitorCATCounter = -1;
	nMonitorRSTCounter = -1;
	nMonitorScrambledPATCounter = -1;
	nMonitorScrambledPMTCounter = -1;
	nMonitorPCRDelayCounter = -1;
	nMonitorNITTimingErrors = -1;
	nMonitorNITTableErrors = -1;
	nMonitorSDTTimingErrors = -1;
	nMonitorSDTTableErrors = -1;
	nMonitorEITTimingErrors = -1;
	nMonitorEITTableErrors = -1;
	nMonitorTDTTimingErrors = -1;
	nMonitorTDTTableErrors = -1;
	
	while (!v->fMonitorTerminateThread)
	{
		for (nIndex = 0; nIndex < MONITOR_COUNT; nIndex++)
		{
			if (v->sm[nIndex].fDisabled)
				continue;

			switch(nIndex)
			{
			case MONITOR_ETR290_1_1:			// TS_sync_loss
				{
					// Nothing arrived since the last time or the tuner says it isn't locked
					char szSignal[128];
					BOOL fLost = v->lnTotalTSPackets == lnLastPackets;

					lnLastPackets = v->lnTotalTSPackets;
					GetSourceInfoLine(2, szSignal);
					strlwr(szSignal);
					if (strstr(szSignal, "unlocked") != NULL)
						fLost = TRUE;
					if (fLost && v->sm[nIndex].nStatus != 2)
						MonitorAlarmOn(nIndex, hDlg, 0, NULL);
					else if (fLost)
						v->sm[nIndex].lnLastAlarmTime = 0;
				}
				break;
			case MONITOR_ETR290_1_2:			// Sync_byte_error
				{
					if (v->nMonitorSyncLossCount == -1)
						v->nMonitorSyncLossCount = v->nSyncLossCount;
					else
					{
						if (v->nMonitorSyncLossCount != v->nSyncLossCount)
						{
							v->nMonitorSyncLossCount = v->nSyncLossCount;
							MonitorAlarmOn(nIndex, hDlg, 0, NULL);
						}
					}
				}
				break;
			case MONITOR_ETR290_1_3:			// PAT_error
				{
					// Check timing (every 500 ms)
					if (v->nMonitorPATTimingErrors == -1)
						v->nMonitorPATTimingErrors = v->nSIParserTimingErrors[SI_PARSER_STATS_PAT];
					else
					{
						if (v->nMonitorPATTimingErrors != v->nSIParserTimingErrors[SI_PARSER_STATS_PAT])
						{
							v->nMonitorPATTimingErrors = v->nSIParserTimingErrors[SI_PARSER_STATS_PAT];
							MonitorAlarmOn(nIndex, hDlg, 0, NULL);
						}
					}

					// Check table errors
					if (v->nMonitorPATTableErrors == -1)
						v->nMonitorPATTableErrors = v->nSIParserTableErrors[SI_PARSER_STATS_PAT];
					else
					{
						if (v->nMonitorPATTableErrors != v->nSIParserTableErrors[SI_PARSER_STATS_PAT])
						{
							v->nMonitorPATTableErrors = v->nSIParserTableErrors[SI_PARSER_STATS_PAT];
							MonitorAlarmOn(nIndex, hDlg, 1, NULL);
						}
					}

					// Check scrambling for PAT
					if (nMonitorScrambledPATCounter == -1)
						nMonitorScrambledPATCounter = nMonitorScrambledPATs;
					else
					{
						if (nMonitorScrambledPATCounter != nMonitorScrambledPATs)
						{
							nMonitorScrambledPATCounter = nMonitorScrambledPATs;
							MonitorAlarmOn(nIndex, hDlg, 2, NULL);
						}
					}
				}
				break;
			case MONITOR_ETR290_1_4:			// Continuity_count_error
				{
					if (v->nMonitorContinuityErrors == -1)
					{
						v->nMonitorContinuityErrors = v->nContinuityErrors;
						GetNewContinuityErrors(szData);
					}
					else
					{
						if (v->nMonitorContinuityErrors != v->nContinuityErrors)
						{
							v->nMonitorContinuityErrors = v->nContinuityErrors;
							if (GetNewContinuityErrors(szData))
								MonitorAlarmOn(nIndex, hDlg, 0, szData);
						}
					}				
				}
				break;
			case MONITOR_ETR290_1_5:
				{
					// Check timing (every 500 ms)
					if (v->nMonitorPMTTimingErrors == -1)
						v->nMonitorPMTTimingErrors = v->nSIParserTimingErrors[SI_PARSER_STATS_PMT];
					else
					{
						if (v->nMonitorPMTTimingErrors != v->nSIParserTimingErrors[SI_PARSER_STATS_PMT])
						{
							v->nMonitorPMTTimingErrors = v->nSIParserTimingErrors[SI_PARSER_STATS_PMT];
							MonitorAlarmOn(nIndex, hDlg, 0, NULL);
						}
					}

					// Check scrambling for PAT
					if (nMonitorScrambledPMTCounter == -1)
						nMonitorScrambledPMTCounter = nMonitorScrambledPMTs;
					else
					{
						if (nMonitorScrambledPMTCounter != nMonitorScrambledPMTs)
						{
							nMonitorScrambledPMTCounter = nMonitorScrambledPMTs;
							MonitorAlarmOn(nIndex, hDlg, 1, NULL);
						}
					}
				}
				break;
			case MONITOR_PID_RATE:
				CheckPIDRates(hDlg);
				break;
			case MONITOR_ETR290_2_1:			// Transport_error
				{
					if (v->nMonitorTEICounter == -1)
						v->nMonitorTEICounter = v->nTEIErrors;
					else
					{
						if (v->nMonitorTEICounter != v->nTEIErrors)
						{
							v->nMonitorTEICounter = v->nTEIErrors;
							MonitorAlarmOn(nIndex, hDlg, 0, NULL);
						}
					}				
				}
				break;
			case MONITOR_ETR290_2_2:			// CRC_error
				{
					if (v->nMonitorCRCCounter == -1)
						v->nMonitorCRCCounter = GetTotalCRCErrors();
					else
					{
						if (v->nMonitorCRCCounter != GetTotalCRCErrors())
						{
							v->nMonitorCRCCounter = GetTotalCRCErrors();
							MonitorAlarmOn(nIndex, hDlg, 0, NULL);
						}
					}
				}
				break;
			case MONITOR_ETR290_2_3:			// PCR_error
				{
					if (nMonitorPCRDelayCounter == -1)
						nMonitorPCRDelayCounter = nMonitorPCRDelayError;
					else
					{
						if (nMonitorPCRDelayCounter != nMonitorPCRDelayError)
						{
							int i;
							char szItem[64];

							szData[0] = '\0';
							EnterCriticalSection(&v->csStreamMonitorLog);
							nMonitorPCRDelayCounter = nMonitorPCRDelayError;
							for (i = 0; i < nMonitorPCRErrors; i++)
							{
								sprintf(szItem, "%04x/%.4f", MonitorPCRErrors[i].nPID, MonitorPCRErrors[i].dDelay);
								AddToAlarmData(szData, szItem);
							}
							nMonitorPCRErrors = 0;
							LeaveCriticalSection(&v->csStreamMonitorLog);
							MonitorAlarmOn(nIndex, hDlg, 0, szData);
						}
					}
				}
				break;
			case MONITOR_ETR290_2_6:			// CAT_error
				{
					if (nMonitorCATCounter == -1)
						nMonitorCATCounter = v->nSIParserTableErrors[SI_PARSER_STATS_CAT];
					else
					{
						if (v->nSIParserTableErrors[SI_PARSER_STATS_CAT] != nMonitorCATCounter)
						{
							nMonitorCATCounter = v->nSIParserTableErrors[SI_PARSER_STATS_CAT];
							if (v->sm[nIndex].nStatus != 2)
								MonitorAlarmOn(nIndex, hDlg, 0, NULL);
						}
					}				
				}
				break;
			case MONITOR_ETR290_3_1:			// NIT_error
				{
					// Check table errors
					if (nMonitorNITTableErrors == -1)
						nMonitorNITTableErrors = v->nSIParserTableErrors[SI_PARSER_STATS_NIT];
					else
					{
						if (nMonitorNITTableErrors != v->nSIParserTableErrors[SI_PARSER_STATS_NIT])
						{
							nMonitorNITTableErrors = v->nSIParserTableErrors[SI_PARSER_STATS_NIT];
							MonitorAlarmOn(nIndex, hDlg, 0, NULL);
						}
					}

					// Check timing (every 500 ms)
					if (nMonitorNITTimingErrors == -1)
						nMonitorNITTimingErrors = v->nSIParserTimingErrors[SI_PARSER_STATS_NIT];
					else
					{
						if (nMonitorNITTimingErrors != v->nSIParserTimingErrors[SI_PARSER_STATS_NIT])
						{
							nMonitorNITTimingErrors = v->nSIParserTimingErrors[SI_PARSER_STATS_NIT];
							MonitorAlarmOn(nIndex, hDlg, 1, NULL);
						}
					}
				}
				break;
			case MONITOR_ETR290_3_4:			// Unreferenced_PID
				{
					int i;

					szData[0] = '\0';
					for (i = 0; i < 8192; i++)
					{
						char szTemp[1024];

						if (v->fSortChartByPID == FALSE)
						{
							if (v->pc[i].lnPackets == 0)
								break;
						}
						else
						{
							if (v->pc[i].lnPackets == 0)
								continue;
						}

						if (GetPIDTooltipInfo(v->pc[i].nPID, szTemp) == FALSE)
						{
							wsprintf(szTemp, "%04x", v->pc[i].nPID);
							AddToAlarmData(szData, szTemp);
						}
					}
					if (szData[0] != '\0' && v->sm[nIndex].nStatus != 2)
						MonitorAlarmOn(nIndex, hDlg, 0, szData);
				}
				break;
			case MONITOR_ETR290_3_5:		// SDT_error
				{
					// Check table errors
					if (nMonitorSDTTableErrors == -1)
						nMonitorSDTTableErrors = v->nSIParserTableErrors[SI_PARSER_STATS_SDT];
					else
					{
						if (nMonitorSDTTableErrors != v->nSIParserTableErrors[SI_PARSER_STATS_SDT])
						{
							nMonitorSDTTableErrors = v->nSIParserTableErrors[SI_PARSER_STATS_SDT];
							MonitorAlarmOn(nIndex, hDlg, 0, NULL);
						}
					}

					// Check timing (every 500 ms)
					if (nMonitorSDTTimingErrors == -1)
						nMonitorSDTTimingErrors = v->nSIParserTimingErrors[SI_PARSER_STATS_SDT];
					else
					{
						if (nMonitorSDTTimingErrors != v->nSIParserTimingErrors[SI_PARSER_STATS_SDT])
						{
							nMonitorSDTTimingErrors = v->nSIParserTimingErrors[SI_PARSER_STATS_SDT];
							MonitorAlarmOn(nIndex, hDlg, 1, NULL);
						}
					}
				}
				break;
			case MONITOR_ETR290_3_6:		// EIT_error
				{
					// Check table errors
					if (nMonitorEITTableErrors == -1)
						nMonitorEITTableErrors = v->nSIParserTableErrors[SI_PARSER_STATS_EIT];
					else
					{
						if (nMonitorEITTableErrors != v->nSIParserTableErrors[SI_PARSER_STATS_EIT])
						{
							nMonitorEITTableErrors = v->nSIParserTableErrors[SI_PARSER_STATS_EIT];
							MonitorAlarmOn(nIndex, hDlg, 0, NULL);
						}
					}

					// Check timing (every 500 ms)
					if (nMonitorEITTimingErrors == -1)
						nMonitorEITTimingErrors = v->nSIParserTimingErrors[SI_PARSER_STATS_EIT];
					else
					{
						if (nMonitorEITTimingErrors != v->nSIParserTimingErrors[SI_PARSER_STATS_EIT])
						{
							nMonitorEITTimingErrors = v->nSIParserTimingErrors[SI_PARSER_STATS_EIT];
							MonitorAlarmOn(nIndex, hDlg, 1, NULL);
						}
					}
				}
				break;
			case MONITOR_ETR290_3_7:			// RST_error
				{
					if (nMonitorRSTCounter == -1)
						nMonitorRSTCounter = v->nSIParserTableErrors[SI_PARSER_STATS_RST];
					else
					{
						if (v->nSIParserTableErrors[SI_PARSER_STATS_RST] != nMonitorRSTCounter)
						{
							nMonitorRSTCounter = v->nSIParserTableErrors[SI_PARSER_STATS_RST];
							MonitorAlarmOn(nIndex, hDlg, 0, NULL);
						}
					}				
				}
				break;
			case MONITOR_ETR290_3_8:			// TDT_error
				{
					// Check table errors
					if (nMonitorTDTTableErrors == -1)
						nMonitorTDTTableErrors = v->nSIParserTableErrors[SI_PARSER_STATS_TDT];
					else
					{
						if (nMonitorTDTTableErrors != v->nSIParserTableErrors[SI_PARSER_STATS_TDT])
						{
							nMonitorTDTTableErrors = v->nSIParserTableErrors[SI_PARSER_STATS_TDT];
							MonitorAlarmOn(nIndex, hDlg, 0, NULL);
						}
					}

					// Check timing (every 500 ms)
					if (nMonitorTDTTimingErrors == -1)
						nMonitorTDTTimingErrors = v->nSIParserTimingErrors[SI_PARSER_STATS_TDT];
					else
					{
						if (nMonitorTDTTimingErrors != v->nSIParserTimingErrors[SI_PARSER_STATS_TDT])
						{
							nMonitorTDTTimingErrors = v->nSIParserTimingErrors[SI_PARSER_STATS_TDT];
							MonitorAlarmOn(nIndex, hDlg, 1, NULL);
						}
					}
				}
				break;
			default:							// disabled because not implemented!
				if (v->sm[nIndex].nStatus != -1)
				{
					v->sm[nIndex].nStatus = -1;
					PostMessage(hDlg, WM_USER + 1, nIndex, 4);
				}
				break;
			}

			// See if any alarms are out of date
			if (v->sm[nIndex].nStatus == 2)
			{
				v->sm[nIndex].lnLastAlarmTime++;
				if (v->sm[nIndex].lnLastAlarmTime > v->nStreamMonitorAlarmTimeout)
				{
					v->sm[nIndex].nStatus = 3;	// yellow
					PostMessage(hDlg, WM_USER + 1, nIndex, v->sm[nIndex].nStatus);
				}
			}
		}

		Sleep(1000);
	}

	for (nIndex = 0; nIndex < MONITOR_COUNT; nIndex++)
	{
		v->sm[nIndex].nStatus = 0;
		PostMessage(hDlg, WM_USER + 1, nIndex, v->sm[nIndex].nStatus);
	}
	
	if (v->hStreamMonitorLog != NULL)
	{
		CloseHandle(v->hStreamMonitorLog);
		v->hStreamMonitorLog = NULL;
	}
	v->fMonitorRunning = FALSE;
	return 0;
}

// Column 0 is the time, 1 the alarm. szText needs MAX_ALARM_TEXT characters
static void FormatMonitorItem(int nItem, int nColumn, char * szText)
{
	szText[0] = '\0';
	EnterCriticalSection(&v->csStreamMonitorLog);
	if (v->sml != NULL && nItem >= 0 && nItem <= v->nStreamMonitorCurrent)
	{
		if (nColumn == 0)
		{
			SYSTEMTIME stLocal;
			char szTime[128];

			SystemTimeToTzSpecificLocalTime(NULL, &v->sml[nItem].st, &stLocal);
			GetDateFormat(LOCALE_SYSTEM_DEFAULT, DATE_SHORTDATE, &stLocal, NULL, szText, 128);
			GetTimeFormat(LOCALE_SYSTEM_DEFAULT, 0, &stLocal, NULL, szTime, sizeof(szTime));
			lstrcat(szText, " ");
			lstrcat(szText, szTime);
		}
		else
			TranslateAlarmCode(szText, v->sml[nItem].nAlarmCode, v->sml[nItem].nAlarmSubcode, v->sml[nItem].szData);
	}
	LeaveCriticalSection(&v->csStreamMonitorLog);
}

void GetStreamMonitorDispInfo(LV_DISPINFO *pnmv) 
{ 
    // Provide the item or subitem's text, if requested. 
    if (pnmv->item.mask & LVIF_TEXT)
	{ 
		char szText[MAX_ALARM_TEXT];

		FormatMonitorItem((int)pnmv->item.lParam, pnmv->item.iSubItem, szText);
		lstrcpyn(pnmv->item.pszText, szText, pnmv->item.cchTextMax);
	}
}

// All of the list, newest first as it is shown
static void CopyMonitorList(HWND hDlg)
{
	int nItems = v->nStreamMonitorCurrent, i;
	HGLOBAL hGlobal;
	char * szOutput, * sz;

	if (nItems == 0)
		return;
	hGlobal = GlobalAlloc(GMEM_MOVEABLE, nItems * (MAX_ALARM_TEXT + 160) + 1);
	if (hGlobal == NULL)
		return;
	sz = szOutput = GlobalLock(hGlobal);
	for (i = nItems - 1; i >= 0; i--)
	{
		FormatMonitorItem(i, 0, sz);
		lstrcat(sz, " ");
		sz += lstrlen(sz);
		FormatMonitorItem(i, 1, sz);
		lstrcat(sz, "\r\n");
		sz += lstrlen(sz);
	}
	GlobalUnlock(hGlobal);
	hGlobal = GlobalReAlloc(hGlobal, sz - szOutput + 1, GMEM_MOVEABLE);
	if (OpenClipboard(hDlg))
	{
		EmptyClipboard();
		if (SetClipboardData(CF_TEXT, hGlobal) == NULL)
			GlobalFree(hGlobal);
		CloseClipboard();
	}
	else
		GlobalFree(hGlobal);
}

static int * pnEditRates;		// what the settings dialog shows; saved with OK

static BOOL CALLBACK MinimumRateDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	int nPID = GetWindowLong(hDlg, GWL_USERDATA);
	char szText[256];

	switch(uMsg)
	{
	case WM_INITDIALOG:
		nPID = lParam;
		SetWindowLong(hDlg, GWL_USERDATA, nPID);
		wsprintf(szText, "PID 0x%04x (%d). 0 doesn't monitor the rate", nPID, nPID);
		SetDlgItemText(hDlg, IDC_PID_MINIMUM_TEXT, szText);
		SetDlgItemInt(hDlg, IDC_PID_MINIMUM_RATE, pnEditRates[nPID], FALSE);
		return TRUE;
	case WM_CLOSE:
		EndDialog(hDlg, FALSE);
		break;
	case WM_COMMAND:
		switch(LOWORD(wParam))
		{
		case IDOK:
			pnEditRates[nPID] = GetDlgItemInt(hDlg, IDC_PID_MINIMUM_RATE, NULL, FALSE);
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

static void SetRateListItem(HWND hWndLV, int nItem, int nPID)
{
	char szRate[32] = {0};

	if (pnEditRates[nPID])
		wsprintf(szRate, "%d", pnEditRates[nPID]);
	ListView_SetItemText(hWndLV, nItem, 1, szRate);
}

static void FillRateList(HWND hWndLV)
{
	LV_COLUMN lvc;
	LV_ITEM lvi;
	BYTE * pfListed = LocalAlloc(LPTR, 8192);
	char szPID[16];
	int i, nPID, nItem = 0;

	lvc.mask = LVCF_FMT | LVCF_WIDTH | LVCF_TEXT | LVCF_SUBITEM;
	lvc.fmt = LVCFMT_LEFT;
	lvc.pszText = "PID";
	lvc.cx = 80;
	lvc.iSubItem = 0;
	ListView_InsertColumn(hWndLV, 0, &lvc);
	lvc.pszText = "Minimum Rate";
	lvc.cx = 200;
	lvc.iSubItem = 1;
	ListView_InsertColumn(hWndLV, 1, &lvc);
	ListView_SetExtendedListViewStyle(hWndLV, LVS_EX_FULLROWSELECT);
	if (pfListed == NULL)
		return;

	// The PIDs of the multiplex and the ones that have a rate
	for (i = 0; i < 8192; i++)
	{
		if (v->pc[i].lnPackets)
			pfListed[v->pc[i].nPID] = TRUE;
	}
	memset(&lvi, 0, sizeof(lvi));
	lvi.mask = LVIF_TEXT | LVIF_PARAM;
	lvi.pszText = szPID;
	for (nPID = 0; nPID < 0x1fff; nPID++)
	{
		if (!pfListed[nPID] && pnEditRates[nPID] == 0)
			continue;
		wsprintf(szPID, v->szOutputPIDFlags, nPID);
		lvi.iItem = nItem;
		lvi.lParam = nPID;
		ListView_InsertItem(hWndLV, &lvi);
		SetRateListItem(hWndLV, nItem++, nPID);
	}
	LocalFree(pfListed);
}

BOOL CALLBACK StreamMonitorSettingsDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	BOOL fModal;

	switch(uMsg)
	{
	case WM_INITDIALOG:
		SetDlgItemInt(hDlg, IDC_STREAM_MONITOR_ALARM_TIMEOUT, v->nStreamMonitorAlarmTimeout, FALSE);
		if (v->fStreamMonitorClockSystem)
			CheckDlgButton(hDlg, IDC_STREAM_MONITOR_ALARM_CLOCK_SYSTEM, BST_CHECKED);
		else
			CheckDlgButton(hDlg, IDC_STREAM_MONITOR_ALARM_CLOCK_PCR, BST_CHECKED);
		CheckDlgButton(hDlg, IDC_STREAM_MONITOR_ALARM_EMAIL_ENABLED, v->fStreamMonitorEmailEnabled);
		CheckDlgButton(hDlg, IDC_STREAM_MONITOR_MODAL, v->fStreamMonitorWindowModal);
		CheckDlgButton(hDlg, IDC_STREAM_MONITOR_LOG_TUNER, v->fStreamMonitorLogTuner);
		CheckDlgButton(hDlg, IDC_STREAM_MONITOR_EMAIL_LIMITED, v->fStreamMonitorEmailLimited);
		SetDlgItemInt(hDlg, IDC_STREAM_MONITOR_EMAIL_COUNT, v->nStreamMonitorEmailLimitedCount, FALSE);
		EnableWindow(GetDlgItem(hDlg, IDC_STREAM_MONITOR_EMAIL_COUNT), v->fStreamMonitorEmailLimited);
		SetDlgItemText(hDlg, IDC_STREAM_MONITOR_LOG_FILE, v->szStreamMonitorLogFile);
		pnEditRates = LocalAlloc(LMEM_FIXED, sizeof(v->nStreamMonitorMinimumRate));
		if (pnEditRates == NULL)
		{
			EndDialog(hDlg, FALSE);
			break;
		}
		memcpy(pnEditRates, v->nStreamMonitorMinimumRate, sizeof(v->nStreamMonitorMinimumRate));
		FillRateList(GetDlgItem(hDlg, IDC_MONITOR_LIST));
		SetFocus(GetDlgItem(hDlg, IDOK));
		break;
	case WM_CLOSE:
		EndDialog(hDlg, FALSE);
		break;
	case WM_DESTROY:
		if (pnEditRates != NULL)
			LocalFree(pnEditRates);
		pnEditRates = NULL;
		break;
	case WM_NOTIFY:
		if (((LPNMHDR)lParam)->idFrom == IDC_MONITOR_LIST && ((LPNMHDR)lParam)->code == NM_DBLCLK)
		{
			HWND hWndLV = ((LPNMHDR)lParam)->hwndFrom;
			LV_ITEM lvi;

			memset(&lvi, 0, sizeof(lvi));
			lvi.mask = LVIF_PARAM;
			lvi.iItem = ListView_GetNextItem(hWndLV, -1, LVNI_SELECTED);
			if (lvi.iItem != -1 && ListView_GetItem(hWndLV, &lvi) &&
				DialogBoxParam(v->hInstance, MAKEINTRESOURCE(IDD_PID_MINIMUM_RATE), hDlg, MinimumRateDlgProc, lvi.lParam) == TRUE)
				SetRateListItem(hWndLV, lvi.iItem, lvi.lParam);
		}
		break;
	case WM_COMMAND:
		switch(LOWORD(wParam))
		{
		case IDC_STREAM_MONITOR_EMAIL_LIMITED:
			EnableWindow(GetDlgItem(hDlg, IDC_STREAM_MONITOR_EMAIL_COUNT), IsDlgButtonChecked(hDlg, IDC_STREAM_MONITOR_EMAIL_LIMITED));
			break;
		case IDCANCEL:
			EndDialog(hDlg, FALSE);
			break;
		case IDOK:
			v->nStreamMonitorAlarmTimeout = GetDlgItemInt(hDlg, IDC_STREAM_MONITOR_ALARM_TIMEOUT, NULL, FALSE);
			v->fStreamMonitorClockSystem = IsDlgButtonChecked(hDlg, IDC_STREAM_MONITOR_ALARM_CLOCK_SYSTEM);
			v->fStreamMonitorEmailEnabled = IsDlgButtonChecked(hDlg, IDC_STREAM_MONITOR_ALARM_EMAIL_ENABLED);
			fModal = IsDlgButtonChecked(hDlg, IDC_STREAM_MONITOR_MODAL);
			if (fModal != v->fStreamMonitorWindowModal)
				MessageBox(hDlg, "You will need to close and restart the Stream Monitor for this change to take effect", gszAppName, MB_ICONINFORMATION);
			v->fStreamMonitorWindowModal = fModal;
			v->fStreamMonitorLogTuner = IsDlgButtonChecked(hDlg, IDC_STREAM_MONITOR_LOG_TUNER);
			v->fStreamMonitorEmailLimited = IsDlgButtonChecked(hDlg, IDC_STREAM_MONITOR_EMAIL_LIMITED);
			v->nStreamMonitorEmailLimitedCount = GetDlgItemInt(hDlg, IDC_STREAM_MONITOR_EMAIL_COUNT, NULL, FALSE);
			GetDlgItemText(hDlg, IDC_STREAM_MONITOR_LOG_FILE, v->szStreamMonitorLogFile, sizeof(v->szStreamMonitorLogFile));
			memcpy(v->nStreamMonitorMinimumRate, pnEditRates, sizeof(v->nStreamMonitorMinimumRate));
			EndDialog(hDlg, TRUE);
			break;
		}
		break;
	}
	return FALSE;
}

BOOL fScrambleTest = FALSE;

BOOL CALLBACK StreamMonitorDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	switch(uMsg)
	{
	case WM_INITDIALOG:
		{
			int i;
			int nColumnPosition = 0;
			HWND hWndLV = GetDlgItem(hDlg, IDC_MONITOR_LIST);
			LV_COLUMN lvc; 
			char szTemp[128];

			v->fMonitorRunning = FALSE;
			for (i = 0; i < MONITOR_COUNT; i++)
			{
				v->sm[i].lnLastAlarmTime = 0;
				v->sm[i].nStatus = 0;
			}
			if (sw.nMonitorX > 0 || sw.nMonitorY > 0)		// --N
			{
				v->nMonitorWindowX = sw.nMonitorX;
				v->nMonitorWindowY = sw.nMonitorY;
			}
			if (v->nMonitorWindowX || v->nMonitorWindowY)
			{
				SetWindowPos(hDlg, NULL,
					         v->nMonitorWindowX, v->nMonitorWindowY,
							 0, 0,
							 SWP_NOSIZE | SWP_NOZORDER);
			}

			// Setup list view columns. 
			lvc.mask = LVCF_FMT | LVCF_WIDTH | LVCF_TEXT | LVCF_SUBITEM; 
			lvc.pszText = szTemp; 

			lvc.fmt = LVCFMT_LEFT; 
			lvc.cx = 130; 
			lstrcpy(szTemp, TEXT("Date/Time"));
			ListView_InsertColumn(hWndLV, nColumnPosition++, &lvc); 

			lvc.fmt = LVCFMT_LEFT; 
			lvc.cx = 365; 
			lstrcpy(szTemp, TEXT("Event"));
			ListView_InsertColumn(hWndLV, nColumnPosition++, &lvc); 

			ListView_SetExtendedListViewStyle(hWndLV, LVS_EX_FULLROWSELECT);

			v->nStreamMonitorMax = 100;
			v->nStreamMonitorCurrent = 0;
			v->sml = LocalAlloc(LPTR, sizeof(STREAMMONITORLOG) * v->nStreamMonitorMax);

			v->hStreamMonitorLog = NULL;			
			OpenStreamMonitorLogFile();

			v->hMonitorStatusIcon[0] = LoadImage(v->hInstance, MAKEINTRESOURCE(IDI_MONITOR_GREY), IMAGE_ICON, 32, 32, 0);
			v->hMonitorStatusIcon[1] = LoadImage(v->hInstance, MAKEINTRESOURCE(IDI_MONITOR_GREEN), IMAGE_ICON, 32, 32, 0);
			v->hMonitorStatusIcon[2] = LoadImage(v->hInstance, MAKEINTRESOURCE(IDI_MONITOR_RED), IMAGE_ICON, 32, 32, 0);
			v->hMonitorStatusIcon[3] = LoadImage(v->hInstance, MAKEINTRESOURCE(IDI_MONITOR_YELLOW), IMAGE_ICON, 32, 32, 0);
			v->hMonitorStatusIcon[4] = LoadImage(v->hInstance, MAKEINTRESOURCE(IDI_MONITOR_DISABLED), IMAGE_ICON, 32, 32, 0);

#ifndef _DEBUG
			EnableWindow(GetDlgItem(hDlg, IDC_DEBUG), FALSE);
			ShowWindow(GetDlgItem(hDlg, IDC_DEBUG), SW_HIDE);
#endif _DEBUG
			SetFocus(GetDlgItem(hDlg, IDOK));
			PostMessage(hDlg, WM_COMMAND, IDOK, 0);		// start
		}
		break;
	case WM_CLOSE:
		if (v->fMonitorRunning)
			SendMessage(hDlg, WM_COMMAND, IDOK, 0);
		DestroyWindow(hDlg);
		Switches_MonitorClosed();
		break;
	case WM_DESTROY:
		if (!v->fMonitorMinimizedFlag)
		{
			RECT rcMonitorWindow;

			GetWindowRect(hDlg, &rcMonitorWindow);
			v->nMonitorWindowX = rcMonitorWindow.left;
			v->nMonitorWindowY = rcMonitorWindow.top;
		}
		DestroyIcon(v->hMonitorStatusIcon[0]);
		DestroyIcon(v->hMonitorStatusIcon[1]);
		DestroyIcon(v->hMonitorStatusIcon[2]);
		DestroyIcon(v->hMonitorStatusIcon[3]);
		DestroyIcon(v->hMonitorStatusIcon[4]);
		v->hDlgStreamMonitor = NULL;
		EnterCriticalSection(&v->csStreamMonitorLog);
		if (v->sml != NULL)
		{
			int i;

			for (i = 0; i < v->nStreamMonitorCurrent; i++)
			{
				if (v->sml[i].szData != NULL)
					LocalFree(v->sml[i].szData);
			}
			LocalFree(v->sml);
			v->sml = NULL;
			v->nStreamMonitorCurrent = 0;
		}
		LeaveCriticalSection(&v->csStreamMonitorLog);
		break;
	case WM_COMMAND:
		switch(LOWORD(wParam))
		{			
		case ID_IDRSTREAMMONITORPOPUP_MASKTHISITEM:
			v->sm[v->nStreamMonitorClickIndex].fDisabled = ~v->sm[v->nStreamMonitorClickIndex].fDisabled & 1;
			if (v->sm[v->nStreamMonitorClickIndex].fDisabled)
				v->sm[v->nStreamMonitorClickIndex].nStatus = 0;
			else
				v->sm[v->nStreamMonitorClickIndex].nStatus = 1;
			PostMessage(hDlg, WM_USER + 1, v->nStreamMonitorClickIndex, v->sm[v->nStreamMonitorClickIndex].nStatus);
			break;
		case ID_IDRSTREAMMONITORPOPUP_RESETALARM:
			if (!v->sm[v->nStreamMonitorClickIndex].fDisabled)
				v->sm[v->nStreamMonitorClickIndex].nStatus = 1;
			PostMessage(hDlg, WM_USER + 1, v->nStreamMonitorClickIndex, v->sm[v->nStreamMonitorClickIndex].nStatus);
			break;
		case IDC_MONITOR_1_1:
		case IDC_MONITOR_1_2:
		case IDC_MONITOR_1_3:
		case IDC_MONITOR_1_4:
		case IDC_MONITOR_1_5:
		case IDC_MONITOR_1_6:
		case IDC_MONITOR_PID_RATE:
		case IDC_MONITOR_2_1:
		case IDC_MONITOR_2_2:
		case IDC_MONITOR_2_3:
		case IDC_MONITOR_2_4:
		case IDC_MONITOR_2_5:
		case IDC_MONITOR_2_6:
		case IDC_MONITOR_3_1:
		case IDC_MONITOR_3_2:
		case IDC_MONITOR_3_3:
		case IDC_MONITOR_3_4:
		case IDC_MONITOR_3_5:
		case IDC_MONITOR_3_6:
		case IDC_MONITOR_3_7:
		case IDC_MONITOR_3_8:
		case IDC_MONITOR_3_9:
		case IDC_MONITOR_3_10:
			{
				int nIndex = LOWORD(wParam) - IDC_MONITOR_1_1;
				HMENU hMenu;            // menu template         
				HMENU hMenuTrackPopup;  // floating pop-up menu
				RECT rc;
				RECT rcClient;
				POINT ptMouse;

				v->nStreamMonitorClickIndex = nIndex;
				if (v->sm[v->nStreamMonitorClickIndex].nStatus == -1)
					break;	// not implemented so no popup

				hMenu = LoadMenu(v->hInstance, MAKEINTRESOURCE(IDR_STREAM_MONITOR_POPUP)); 
				if (hMenu == NULL) 
					break; 

				GetWindowRect(GetDlgItem(hDlg, LOWORD(wParam)), &rc);
				GetClientRect(GetDlgItem(hDlg, LOWORD(wParam)), &rcClient);

				ptMouse.x = rc.left + (rcClient.right / 2);
				ptMouse.y = rc.top + (rcClient.bottom / 2);
				hMenuTrackPopup = GetSubMenu(hMenu, 0);
				if (v->sm[nIndex].fDisabled)
					CheckMenuItem(hMenuTrackPopup, ID_IDRSTREAMMONITORPOPUP_MASKTHISITEM, MF_CHECKED | MF_BYCOMMAND);
				if (v->sm[nIndex].nStatus != 2 && v->sm[nIndex].nStatus != 3)
					EnableMenuItem(hMenuTrackPopup, ID_IDRSTREAMMONITORPOPUP_RESETALARM, MF_GRAYED | MF_BYCOMMAND);
				TrackPopupMenu(hMenuTrackPopup, TPM_LEFTALIGN | TPM_LEFTBUTTON, ptMouse.x, ptMouse.y, 0, hDlg, NULL); 
				DestroyMenu(hMenu);
			}
			break;
		case IDCANCEL:
			PostMessage(hDlg, WM_CLOSE, 0, 0);
			break;
		case IDOK:
			if (v->fMonitorRunning == FALSE)
			{
				HANDLE hThread;
				DWORD dwThreadID;
				int i;

				v->fMonitorTerminateThread = FALSE;
				nMonitorScrambledPATs = 0;
				nMonitorScrambledPMTs = 0;
				nMonitorPCRDelayError = 0;
				nMonitorPCRErrors = 0;
				memset(dwMonitorRateLow, 0, sizeof(dwMonitorRateLow));
				for (i = 0; i < 8192; i++)
					dMonitorPCR[i] = -1.0;

				hThread = CreateThread(NULL, 0, StreamMonitorThread, (LPVOID)hDlg, 0, &dwThreadID);
				CloseHandle(hThread);
				v->fMonitorRunning = TRUE;
			}
			else
			{
				v->fMonitorTerminateThread = TRUE;
				while (v->fMonitorRunning)
				{
					MSG msg;

					PeekMessage(&msg, NULL, 0, 0, PM_NOREMOVE);		// the thread may be adding to our list
					Sleep(50);
				}
			}
			break;
		case IDC_DEBUG:
			fScrambleTest = TRUE;
			break;
		case IDC_STREAM_MONITOR_COPY:
			CopyMonitorList(hDlg);
			break;
		case IDC_STREAM_MONITOR_SETTINGS:
			DialogBox(v->hInstance, MAKEINTRESOURCE(IDD_STREAM_MONITOR_SETTINGS), hDlg, StreamMonitorSettingsDlgProc);
			break;
			/*
		case IDC_STREAM_MONITOR_SAVE:
			{
				OPENFILENAME ofn;
				char szOutputFile[MAX_PATH] = {0};

				memset( &(ofn), 0, sizeof(ofn));
				ofn.lStructSize	= sizeof(ofn);
				ofn.hwndOwner = hDlg;
				ofn.lpstrFile = szOutputFile;
				ofn.nMaxFile = MAX_PATH;
				ofn.lpstrFilter = TEXT("Text Files (*.txt)\0*.txt\0All Files (*.*)\0*.*\0\0");	
				ofn.lpstrTitle = TEXT("Save Stream Monitor Log");
				ofn.lpstrDefExt = TEXT("txt");
				ofn.lpstrInitialDir = v->szSaveStreamLogFolder;
				ofn.Flags =  OFN_HIDEREADONLY | OFN_OVERWRITEPROMPT | OFN_EXPLORER;
				ofn.hInstance = v->hInstance;						
				if (myGetSaveFileName(&ofn) == TRUE)
				{
					HANDLE hOutputFile = CreateFile(szOutputFile, GENERIC_WRITE, 0, (LPSECURITY_ATTRIBUTES) NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, (HANDLE) NULL);
					
					if (hOutputFile != INVALID_HANDLE_VALUE)
					{
						CloseHandle(hOutputFile);


					}
					else
						MessageBox(hDlg, "Unable to save Stream Monitor log file", gszAppName, MB_ICONSTOP);		
				}
			}
			break;
			*/
		}
		break;
	case WM_SIZE:
		v->fMonitorMinimizedFlag = wParam == SIZE_MINIMIZED;
		break;
	case WM_NOTIFY:
		switch (((LPNMHDR) lParam)->code)
		{ 
		case LVN_GETDISPINFO:
			{
				NMLVDISPINFO * pnmv = (NMLVDISPINFO *)lParam;
				GetStreamMonitorDispInfo((LV_DISPINFO *) lParam);
			}
			break;
		}
		break;
	case WM_USER + 1:
		{
			int nResource = IDC_MONITOR_1_1 + wParam;
			SendDlgItemMessage(hDlg, nResource, STM_SETIMAGE, IMAGE_ICON, (LPARAM)v->hMonitorStatusIcon[lParam]);
			if (lParam == 4)
			{
				// Switching off because unavailable
				EnableWindow(GetDlgItem(hDlg, IDC_MONITOR_1_1_CAPTION + wParam), FALSE);
			}
		}
		break;
	}
	
	return FALSE;
}

void MonitorProgramData(BYTE * pBuffer, int nLength)
{
	int nBufferOffset = 0;

	while (nLength > 0)
	{
		int nPID;
		
		nPID = (pBuffer[nBufferOffset + 1] << 8 | pBuffer[nBufferOffset + 2]) & 0x1fff;
		if (fScrambleTest && nPID == 0x0047)
		{
			fScrambleTest = FALSE;
			pBuffer[nBufferOffset + 3] |= 0xc0;
		}

		// Check for scrambled PAT/PMTs
		if (nPID == sw.nPATPID)
		{
			if ((pBuffer[nBufferOffset + 3] & 0xc0) != 0)
				nMonitorScrambledPATs++;
		}
		else
		{
			int nPMTIndex;

			for (nPMTIndex = 0; nPMTIndex < MAX_PAT_ENTRIES; nPMTIndex++)
			{
				if (v->pat.pmt[nPMTIndex].nPMTPID == 0)
					break;
				if (v->pat.pmt[nPMTIndex].nPMTPID == nPID)
				{
					if ((pBuffer[nBufferOffset + 3] & 0xc0) != 0)
						nMonitorScrambledPMTs++;
				}
			}
		}

		// Check PCR delay
		if (nPID < 0x1fff)
		{
			if   ( ((pBuffer[nBufferOffset + 3] & 0x20) == 0x20)	// Adaptation field?
				&& (pBuffer[nBufferOffset + 4] > 0)					// Adaptation len
				&& ((pBuffer[nBufferOffset + 5] & 0x10) == 0x10)	// PCR flag
				&& ((pBuffer[nBufferOffset + 1] & 0x80) == 0x00) )	// no TEI error
			{
				// We can now start monitoring for the bitrate
				double dCurrentPCR = (double)DecodeMPEG2PCR(&pBuffer[nBufferOffset + 4]);
				
				double dDelay = (dCurrentPCR - dMonitorPCR[nPID]) / 27000000.0;

				if (dMonitorPCR[nPID] != -1.0 && dDelay > sw.dPCRLimit)
					AddMonitorPCRError(nPID, dDelay);
				dMonitorPCR[nPID] = dCurrentPCR;
			}
		}

		nLength -= 188;
		nBufferOffset += 188;
	}
}

#endif PRO
