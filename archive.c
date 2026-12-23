#ifdef PRO

#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdarg.h>
#include <stddef.h>

#include "TSReader.h"
#include "bcdmux.h"
#include "util.h"
#include "charset_257.h"
#include "CCDecoder.h"
#include "cs_257.h"
#include "ui_257.h"
#include "archive_257.h"

#include "resource.h"

extern PVARIABLES v;
extern char gszAppName[];
extern char gszKeyName[];

int BuildTSSection(BYTE * pInput, int nInputLength, BYTE * pOutput, int nMaxOutput, int nPID);
BOOL LocateCurrentProgram(int nPMTIndex, char * szCurrentProgram, char * szDescription,
						  SYSTEMTIME * stStart, SYSTEMTIME * stDuration, BOOL fForDisplay);
void CursorNormal();
void CursorWait(HWND hWnd);
DWORD WINAPI LaunchVLCThread(LPVOID lpv);

PARCHIVE archive;
PARCHIVEDPROGRAMS arcprogs;

int GetProgramCCorTEICount(int nPMTIndex, BOOL fReturnCCCount)
{
	int nCount = 0;
	int nESIndex;

	for (nESIndex = 0; nESIndex < MAX_ESLIST_ENTRIES; nESIndex++)
	{
		if (v->pat.pmt[nPMTIndex].es[nESIndex].nESPID == 0)
			break;
		EnterCriticalSection(&v->ss.csPIDCounter);
		if (fReturnCCCount)
			nCount += v->nPIDHasContinuityErrors[v->pat.pmt[nPMTIndex].es[nESIndex].nESPID];
		else
			nCount += v->nPIDTEICount[v->pat.pmt[nPMTIndex].es[nESIndex].nESPID];
		LeaveCriticalSection(&v->ss.csPIDCounter);
	}
	
	return nCount;
}

// ---- Settings ----

typedef struct _tagArchiveSetting
{
	char * szName;
	int nOffset;
	int nSize;				// of a text, 0 is a DWORD
} ARCHIVESETTING;

#define SETTING_DWORD(type, name, field) {name, offsetof(type, field), 0}
#define SETTING_TEXT(type, name, field) {name, offsetof(type, field), sizeof(((type *)0)->field)}

static ARCHIVESETTING globalsettings[] =
{
	SETTING_DWORD(ARCHIVE, "BlockSize", nBlockSize),
	SETTING_DWORD(ARCHIVE, "AutoRemoveOldFiles", nAutoRemoveOldFiles),
	SETTING_DWORD(ARCHIVE, "AutoRemoveSizeGB", nAutoRemoveSizeGB),
	SETTING_DWORD(ARCHIVE, "AutoRemoveMaxRate", nAutoRemoveMaxRate),
	SETTING_TEXT(ARCHIVE, "AutoRemoveLocation", szAutoRemoveLocation),
	SETTING_DWORD(ARCHIVE, "LocalTime", fLocalTime),
	SETTING_DWORD(ARCHIVE, "Silent", fSilent),
	SETTING_DWORD(ARCHIVE, "WarningGB", nWarningGB),
	SETTING_DWORD(ARCHIVE, "ErrorGB", nErrorGB),
	SETTING_DWORD(ARCHIVE, "AutoRestart", fAutoRestart),
	SETTING_DWORD(ARCHIVE, "FilterPIDs", fFilterPIDs),
	SETTING_DWORD(ARCHIVE, "NoCaptions", fNoCaptions),
	SETTING_DWORD(ARCHIVE, "Shutdown", fShutdown),
	SETTING_DWORD(ARCHIVE, "EnsurePCRStart", fEnsurePCRStart),
	SETTING_DWORD(ARCHIVE, "HideTSReader", fHideTSReader),
	SETTING_DWORD(ARCHIVE, "DirtyShutdown", fDirtyShutdown),
	SETTING_TEXT(ARCHIVE, "AlarmSoundFilename", szAlarmSoundFilename),
	SETTING_TEXT(ARCHIVE, "Source", szSource),
	SETTING_TEXT(ARCHIVE, "Location", szLocation),
	SETTING_DWORD(ARCHIVE, "EmailLimit", fEmailLimit),
	SETTING_DWORD(ARCHIVE, "EmailLimitCount", nEmailLimitCount),
	SETTING_DWORD(ARCHIVE, "NonOverlapped", fNonOverlapped),
	SETTING_DWORD(ARCHIVE, "EPGWarning", fEPGWarning),
	SETTING_DWORD(ARCHIVE, "EPGWarningHours", nEPGWarningHours),
	SETTING_DWORD(ARCHIVE, "LowRateUIUpdates", fLowRateUIUpdates),
	SETTING_DWORD(ARCHIVE, "DontSaveThumbnails", fDontSaveThumbnails),
	SETTING_DWORD(ARCHIVE, "LogEnabled", fLogEnabled),
	SETTING_TEXT(ARCHIVE, "LogFolder", szLogFolder),
	SETTING_DWORD(ARCHIVE, "DontPromptTerminate", fDontPromptTerminate),
	{NULL}
};

static ARCHIVESETTING channelsettings[] =
{
	SETTING_TEXT(ARCHIVEPROGRAM, "%05d_OutputLocation", szOutputLocation),
	SETTING_TEXT(ARCHIVEPROGRAM, "%05d_ChannelName", szChannelName),
	SETTING_DWORD(ARCHIVEPROGRAM, "%05d_Enabled", fEnabled),
	SETTING_DWORD(ARCHIVEPROGRAM, "%05d_AudioFiles", fAudioFiles),
	SETTING_DWORD(ARCHIVEPROGRAM, "%05d_NoDelete", fNoDelete),
	SETTING_DWORD(ARCHIVEPROGRAM, "%05d_EPGType", nEPGType),
	SETTING_TEXT(ARCHIVEPROGRAM, "%05d_EPGServer", szRemoteEPGServer),
	{NULL}
};

static HKEY OpenArchiveKey(BOOL * pfNew)
{
	DWORD dwDisposition;
	HKEY hKey;
	char szKeyName[MAX_PATH * 2];

	lstrcpy(szKeyName, gszKeyName);
	if (lstrlen(v->szProfileName))
	{
		lstrcat(szKeyName, "-");
		lstrcat(szKeyName, v->szProfileName);
	}
	lstrcat(szKeyName, "\\Archive");
	if (RegCreateKeyEx(v->hRegistryRoot, szKeyName, 0, gszAppName, REG_OPTION_NON_VOLATILE, KEY_ALL_ACCESS, NULL, &hKey, &dwDisposition) != ERROR_SUCCESS)
		return NULL;
	if (pfNew != NULL)
		*pfNew = dwDisposition == REG_CREATED_NEW_KEY;
	return hKey;
}

static void LoadSettings(HKEY hKey, ARCHIVESETTING * pSetting, int nProgramNumber, void * pStructure)
{
	for ( ; pSetting->szName != NULL; pSetting++)
	{
		BYTE * pField = (BYTE *)pStructure + pSetting->nOffset;
		char szValueName[128];
		DWORD dwType, dwSize = sizeof(DWORD), dwValue;

		wsprintf(szValueName, pSetting->szName, nProgramNumber);
		if (pSetting->nSize)
		{
			dwSize = pSetting->nSize - 1;
			if (RegQueryValueEx(hKey, szValueName, NULL, &dwType, pField, &dwSize) == ERROR_SUCCESS && dwType == REG_SZ)
				pField[dwSize] = '\0';
			else
				pField[0] = '\0';
		}
		else if (RegQueryValueEx(hKey, szValueName, NULL, &dwType, (BYTE *)&dwValue, &dwSize) == ERROR_SUCCESS && dwType == REG_DWORD)
			*(DWORD *)pField = dwValue;
	}
}

static void SaveSettings(HKEY hKey, ARCHIVESETTING * pSetting, int nProgramNumber, void * pStructure)
{
	for ( ; pSetting->szName != NULL; pSetting++)
	{
		BYTE * pField = (BYTE *)pStructure + pSetting->nOffset;
		char szValueName[128];

		wsprintf(szValueName, pSetting->szName, nProgramNumber);
		if (pSetting->nSize)
			RegSetValueEx(hKey, szValueName, 0, REG_SZ, pField, lstrlen((char *)pField) + 1);
		else
			RegSetValueEx(hKey, szValueName, 0, REG_DWORD, pField, sizeof(DWORD));
	}
}

BOOL LoadArchiveSettings()
{
	BOOL fNew = TRUE;
	int nPMTIndex;
	HKEY hKey = OpenArchiveKey(&fNew);

	archive->nBlockSize = 64;
	archive->nWarningGB = 50;
	archive->nErrorGB = 10;
	if (hKey != NULL)
	{
		LoadSettings(hKey, globalsettings, 0, archive);
		FOR_EACH_PROGRAM(nPMTIndex)
			LoadSettings(hKey, channelsettings, v->pat.pmt[nPMTIndex].nProgramNumber, archive->ap[nPMTIndex]);
		RegCloseKey(hKey);
	}
	FOR_EACH_PROGRAM(nPMTIndex)
	{
		PARCHIVEPROGRAM ap = archive->ap[nPMTIndex];

		if (fNew)
		{
			// First time - enable everything
			ap->fEnabled = TRUE;
			lstrcpy(ap->szOutputLocation, "c:\\");
		}
		ap->fEnabled = ap->fEnabled != 0;
		if (ap->nEPGType < EPG_TYPE_LOCAL_EPG || ap->nEPGType > EPG_TYPE_10_SEC)
			ap->nEPGType = EPG_TYPE_LOCAL_EPG;
	}
	if (lstrlen(archive->szAlarmSoundFilename) == 0)
	{
		SourceHelper_GetTSReaderEXEDirectory(v->hInstance, archive->szAlarmSoundFilename, sizeof(archive->szAlarmSoundFilename));
		lstrcat(archive->szAlarmSoundFilename, "\\archive-siren.wav");
	}
	return !fNew;
}

void SaveArchiveSettings()
{
	int nPMTIndex;
	HKEY hKey = OpenArchiveKey(NULL);

	if (hKey == NULL)
		return;
	FOR_EACH_PROGRAM(nPMTIndex)
		SaveSettings(hKey, channelsettings, v->pat.pmt[nPMTIndex].nProgramNumber, archive->ap[nPMTIndex]);
	SaveSettings(hKey, globalsettings, 0, archive);
	RegCloseKey(hKey);
}

void SaveArchiveSetting(char * szName, BOOL fValue)
{
	HKEY hKey = OpenArchiveKey(NULL);

	if (hKey == NULL)
		return;
	RegSetValueEx(hKey, szName, 0, REG_DWORD, (BYTE *)&fValue, sizeof(DWORD));
	RegCloseKey(hKey);
}

static char * EPGTypeName(int nEPGType)
{
	switch (nEPGType)
	{
	case EPG_TYPE_LOCAL_EPG:	return "Local";
	case EPG_TYPE_REMOTE_EPG:	return "Remote";
	case EPG_TYPE_30_MIN:		return "30 Mins";
	case EPG_TYPE_60_MIN:		return "60 Mins";
	case EPG_TYPE_10_SEC:		return "10 Secs";
	}
	return "";
}

void GetArchiveChannelListDispInfo(LV_DISPINFO *pnmv)
{
	PARCHIVEPROGRAM ap = archive->ap[(int)pnmv->item.lParam];
	char szTemp[16];
	char * szText = "";

	if (!(pnmv->item.mask & LVIF_TEXT) || pnmv->item.cchTextMax <= 0)
		return;
	switch (pnmv->item.iSubItem)
	{
	case 0:
		wsprintf(szTemp, "%d", v->pat.pmt[(int)pnmv->item.lParam].nProgramNumber);
		szText = szTemp;
		break;
	case 1:
		szText = ap->fEnabled ? "Yes" : "";
		break;
	case 2:
		szText = EPGTypeName(ap->nEPGType);
		break;
	case 3:
		szText = ap->fAudioFiles ? "Yes" : "";
		break;
	case 4:
		szText = ap->fNoDelete ? "Yes" : "";
		break;
	case 5:
		szText = ap->szChannelName;
		break;
	case 6:
		szText = ap->szOutputLocation;
		break;
	}
	lstrcpyn(pnmv->item.pszText, szText, pnmv->item.cchTextMax);
}

void AddPMTEntryToArchivePIDList(int nPID, int nPMTIndex)
{
	int i;

	for (i = 0; i < MAX_ARCHIVE_PID_STREAMS; i++)
	{
		if (archive->nArchivePIDs[nPID][i] == nPMTIndex + 1)
			return;
		if (archive->nArchivePIDs[nPID][i] == 0)
		{
			archive->nArchivePIDs[nPID][i] = nPMTIndex + 1;
			return;
		}
	}
	Archive_EventF(EVENT_ICON_WARNING, "PID 0x%04x is used by too many programs - not recorded for all of them", nPID);
}

void BuildArchivePIDList()
{
	// This initializes the nArchivePIDs[] list
	// Each nArchivePIDs entry that's being recorded
	// contains a pointer +1 to the PMT index (archive->ap too)
	// so when we receive data from the main thread we can tell
	// really quick which program this recording goes to
	int nPMTIndex;

	for (nPMTIndex = 0; nPMTIndex < MAX_PAT_ENTRIES; nPMTIndex++)
	{
		if (v->pat.pmt[nPMTIndex].nPMTPID == 0)
			break;
		if (v->pat.pmt[nPMTIndex].nProgramNumber != 0)
		{
			if (archive->ap[nPMTIndex]->fEnabled == TRUE)
			{
				int nESIndex;
				BOOL fAlreadyGotPCR = FALSE;

				archive->ap[nPMTIndex]->nVideoPID = archive->ap[nPMTIndex]->nSubtitlePID = 0x1fff;
				for (nESIndex = 0; nESIndex < MAX_ESLIST_ENTRIES; nESIndex++)
				{
					if (v->pat.pmt[nPMTIndex].es[nESIndex].nESPID == 0)
						break;
					if (v->pat.pmt[nPMTIndex].es[nESIndex].nESPID == v->pat.pmt[nPMTIndex].nPCRPID)
						fAlreadyGotPCR = TRUE;
					AddPMTEntryToArchivePIDList(v->pat.pmt[nPMTIndex].es[nESIndex].nESPID, nPMTIndex);
					switch(v->pat.pmt[nPMTIndex].es[nESIndex].nStreamType)
					{
					case 0x01:	// MPEG-1
					case 0x02:	// MPEG-2
					case 0x10:	// MPEG-4 video
					case 0x1b:	// H.264 video
					case 0x21:	// JPEG 2000 video
					case 0x24:	// H.265 video
					case 0x32:	// H.266 video
					case 0x80:	// DCII
						if (archive->ap[nPMTIndex]->nVideoPID != 0x1fff)
							break;
						archive->ap[nPMTIndex]->nVideoPID = v->pat.pmt[nPMTIndex].es[nESIndex].nESPID;
						archive->ap[nPMTIndex]->nVideoStreamType = v->pat.pmt[nPMTIndex].es[nESIndex].nStreamType;
						break;
					//case 0x06:	// 
					//	if (IsSubtitleStream(nPMTIndex, nESIndex) == TRUE)
					//		archive->ap[nPMTIndex]->nSubtitlePID = v->pat.pmt[nPMTIndex].es[nESIndex].nESPID;
					//	break;
					}
				}

				// Plus the PCR if it's on a seperate PID
				if (!fAlreadyGotPCR)
					AddPMTEntryToArchivePIDList(v->pat.pmt[nPMTIndex].nPCRPID, nPMTIndex);
				
				// Plus the PMT 
				//AddPMTEntryToArchivePIDList(v->pat.pmt[nPMTIndex].nPMTPID, nPMTIndex);
			}
		}
	}
}

void BuildOutputPAT(BYTE * pat, int nPMTIndex)
{
	DWORD dwCRC;

	set_buf(BM_ARCHIVE_THREAD, pat, 188, TRUE);
	set_bits(BM_ARCHIVE_THREAD, 0x47, 8);		// sync
	set_bits(BM_ARCHIVE_THREAD, 0x40, 8);		// PES start/PID
	set_bits(BM_ARCHIVE_THREAD, 0x00, 8);		// PID
	set_bits(BM_ARCHIVE_THREAD, 0x10, 8);		// TSF flags & continuity
	set_bits(BM_ARCHIVE_THREAD, 0x00, 8);		// pointer
	set_bits(BM_ARCHIVE_THREAD, 0x00, 8);		// table ID
	set_bits(BM_ARCHIVE_THREAD, 0x1, 1);		// section syntax indicator
	set_bits(BM_ARCHIVE_THREAD, 0x0, 1);		// '0'
	set_bits(BM_ARCHIVE_THREAD, 0x3, 2);		// reserved
	set_bits(BM_ARCHIVE_THREAD, 0x00d, 12);	// section length
	set_bits(BM_ARCHIVE_THREAD, v->pat.nTransportStreamID, 16);	// transport stream ID
	set_bits(BM_ARCHIVE_THREAD, 0x3, 2);		// reserved
	set_bits(BM_ARCHIVE_THREAD, v->pat.nVersionNumber, 5);		// version number
	set_bits(BM_ARCHIVE_THREAD, 0x1, 1);		// current/next indicator
	set_bits(BM_ARCHIVE_THREAD, 0x00, 8);		// section number
	set_bits(BM_ARCHIVE_THREAD, 0x00, 8);		// last section number
	set_bits(BM_ARCHIVE_THREAD, v->pat.pmt[nPMTIndex].nProgramNumber, 16);	// program number
	set_bits(BM_ARCHIVE_THREAD, 0x7, 3);		// reserved
	set_bits(BM_ARCHIVE_THREAD, v->pat.pmt[nPMTIndex].nPMTPID, 13);	// PMT PID
	dwCRC = SourceHelper_CRC_Calc(&pat[5], 21 - 5 - 4);	
	set_bits(BM_ARCHIVE_THREAD, dwCRC, 32);
	while (get_byte_pos(BM_ARCHIVE_THREAD) < 188)
		set_bits(BM_ARCHIVE_THREAD, 0xff, 8);
}

void BuildOutputPMT(BYTE * pmt, int nPMTMaxLength, int nPMTIndex)
{
	int nSectionLength = 13;		// minimum PMT size
	int nESIndex, i;
	DWORD dwCRC;
	BYTE pmt_section[3096];

	// Calculate the section length
	nSectionLength += v->pat.pmt[nPMTIndex].nProgramInfoLength;
	for (nESIndex = 0; nESIndex < MAX_ESLIST_ENTRIES; nESIndex++)
	{
		if (v->pat.pmt[nPMTIndex].es[nESIndex].nESPID == 0)
			break;
		nSectionLength += 5 + v->pat.pmt[nPMTIndex].es[nESIndex].nDescriptorsLength;
	}

	// Build the main PMT section
	set_buf(BM_ARCHIVE_THREAD, pmt_section, sizeof(pmt_section), TRUE);
	set_bits(BM_ARCHIVE_THREAD, 0x02, 8);		// table ID
	set_bits(BM_ARCHIVE_THREAD, 0x1, 1);		// section syntax indicator
	set_bits(BM_ARCHIVE_THREAD, 0x0, 1);		// '0'
	set_bits(BM_ARCHIVE_THREAD, 0x3, 2);		// reserved
	set_bits(BM_ARCHIVE_THREAD, nSectionLength, 12);	// section length
	set_bits(BM_ARCHIVE_THREAD, v->pat.pmt[nPMTIndex].nProgramNumber, 16);	// program number
	set_bits(BM_ARCHIVE_THREAD, 0x3, 2);		// reserved
	set_bits(BM_ARCHIVE_THREAD, 0x01, 5);		// version number
	set_bits(BM_ARCHIVE_THREAD, 0x1, 1);		// current/next indicator
	set_bits(BM_ARCHIVE_THREAD, 0x00, 8);		// section number
	set_bits(BM_ARCHIVE_THREAD, 0x00, 8);		// last section number
	set_bits(BM_ARCHIVE_THREAD, 0x7, 3);		// reserved
	set_bits(BM_ARCHIVE_THREAD, v->pat.pmt[nPMTIndex].nPCRPID, 13); // PCR PID
	set_bits(BM_ARCHIVE_THREAD, 0xf, 4);		// reserved
	
	// Program info descriptors
	set_bits(BM_ARCHIVE_THREAD, v->pat.pmt[nPMTIndex].nProgramInfoLength, 12);	// program info length
	for (i = 0; i < v->pat.pmt[nPMTIndex].nProgramInfoLength; i++)
		set_bits(BM_ARCHIVE_THREAD, v->pat.pmt[nPMTIndex].pProgramInfo[i], 8);

	// ES loop
	for (nESIndex = 0; nESIndex < MAX_ESLIST_ENTRIES; nESIndex++)
	{
		if (v->pat.pmt[nPMTIndex].es[nESIndex].nESPID == 0)
			break;

		set_bits(BM_ARCHIVE_THREAD, v->pat.pmt[nPMTIndex].es[nESIndex].nStreamType, 8);		// stream type
		set_bits(BM_ARCHIVE_THREAD, 0x7, 3);		// reserved
		set_bits(BM_ARCHIVE_THREAD, v->pat.pmt[nPMTIndex].es[nESIndex].nESPID, 13);
		set_bits(BM_ARCHIVE_THREAD, 0xf, 4);		// reserved
		set_bits(BM_ARCHIVE_THREAD, v->pat.pmt[nPMTIndex].es[nESIndex].nDescriptorsLength, 12);	// ES info Length
		for (i = 0; i < v->pat.pmt[nPMTIndex].es[nESIndex].nDescriptorsLength; i++)
			set_bits(BM_ARCHIVE_THREAD, v->pat.pmt[nPMTIndex].es[nESIndex].pDescriptors[i], 8);
	}

	dwCRC = SourceHelper_CRC_Calc(pmt_section, nSectionLength - 1);
	set_bits(BM_ARCHIVE_THREAD, dwCRC, 32);
	archive->ap[nPMTIndex]->nPMTPackets = BuildTSSection(pmt_section, nSectionLength + 4, pmt, nPMTMaxLength, v->pat.pmt[nPMTIndex].nPMTPID);
	archive->ap[nPMTIndex]->nPMTPacketOutputCounter = 0;
	archive->ap[nPMTIndex]->nPMTOutputContinuityCounter = 0;
}

void GenerateArchivePATs()
{
	int nPMTIndex;

	for (nPMTIndex = 0; nPMTIndex < MAX_PAT_ENTRIES; nPMTIndex++)
	{
		if (v->pat.pmt[nPMTIndex].nPMTPID == 0)
			break;
		if (v->pat.pmt[nPMTIndex].nProgramNumber != 0)
		{
			if (archive->ap[nPMTIndex]->fEnabled == TRUE)
			{
				BuildOutputPAT(archive->ap[nPMTIndex]->pat, nPMTIndex);
				BuildOutputPMT(archive->ap[nPMTIndex]->pmt, sizeof(archive->ap[nPMTIndex]->pmt), nPMTIndex);
			}
		}
	}
}

void RemoveATSCRatingFromProgram(char * szProgramName, char * szRating)
{
	char * szSeperator = strstr(szProgramName, " [");
	*szRating = '\0';
	if (szSeperator != NULL)
	{
		lstrcpyn(szRating, &szSeperator[2], 64);
		*szSeperator = '\0';
		szSeperator = strstr(szRating, "]");
		if (szSeperator != NULL)
			*szSeperator = '\0';
	}
}

static void CloseEPGSocket(PARCHIVEPROGRAM ap)
{
	SOCKET s = (SOCKET)InterlockedExchange((volatile LONG *)&ap->EPGSocket, 0);

	if (s != 0)
		closesocket(s);
}

BOOL ReadEITSocket(SOCKET socket, char * szBuffer, int nSize)
{
	char c;
	int nCounter = 0;
	int nrecvRetVal;

	do
	{
		nrecvRetVal = recv(socket, &c, 1, 0);
		if ( (nrecvRetVal == 0) || (nrecvRetVal == SOCKET_ERROR) )
		{
			szBuffer[nCounter] = '\0';
			return FALSE;
		}
		if (c == '\n')
		{
			szBuffer[nCounter] = '\0';
			return TRUE;
		}
		if (c != '\r' && c != '\0' && nCounter < nSize - 1)
			szBuffer[nCounter++] = c;
	} while (TRUE);
	return FALSE;			// should never get here
}

DWORD WINAPI ReceiveRemoteEPGDataThread(LPVOID pvarg)
{
	int nPMTIndex = (int)pvarg;
	PARCHIVEPROGRAM ap = archive->ap[nPMTIndex];
	SOCKET s = ap->EPGSocket;
	char szChannelName[128];
	char szStartDateTime[128];
	char szDuration[128];
	char szProgram[1024];
	char szDescription[4096];

	do
	{
		int n[6];

		// Old servers send the channel name only once
		if (!ap->fOldArchiveEPGServer || !ap->fOldArchiveEPGGotChannelName)
		{
			if (ReadEITSocket(s, szChannelName, sizeof(szChannelName)) == FALSE)
				break;
			ap->fOldArchiveEPGGotChannelName = TRUE;
		}
		if (ReadEITSocket(s, szProgram, sizeof(szProgram)) == FALSE)
			break;
		if (ReadEITSocket(s, szDescription, sizeof(szDescription)) == FALSE)
			break;
		if (ReadEITSocket(s, szStartDateTime, sizeof(szStartDateTime)) == FALSE)
			break;
		if (ReadEITSocket(s, szDuration, sizeof(szDuration)) == FALSE)
			break;

		// The archive thread fetches the last one within a second
		while (ap->fNewRemoteProgramDetected && v->fArchiveRunning)
			Sleep(10);
		if (!v->fArchiveRunning)
			break;

		// YYYY/MM/DD HH:MM:SS, old servers send no seconds
		memset(n, 0, sizeof(n));
		sscanf(szStartDateTime, "%d%*c%d%*c%d%*c%d%*c%d%*c%d", &n[0], &n[1], &n[2], &n[3], &n[4], &n[5]);
		memset(&ap->stNextStart, 0, sizeof(ap->stNextStart));
		ap->stNextStart.wYear = n[0];
		ap->stNextStart.wMonth = n[1];
		ap->stNextStart.wDay = n[2];
		ap->stNextStart.wHour = n[3];
		ap->stNextStart.wMinute = n[4];
		ap->stNextStart.wSecond = ap->fOldArchiveEPGServer ? 0 : n[5];

		// HH:MM:SS
		memset(n, 0, sizeof(n));
		sscanf(szDuration, "%d%*c%d%*c%d", &n[0], &n[1], &n[2]);
		memset(&ap->stNextDuration, 0, sizeof(ap->stNextDuration));
		ap->stNextDuration.wHour = n[0];
		ap->stNextDuration.wMinute = n[1];
		ap->stNextDuration.wSecond = ap->fOldArchiveEPGServer ? 0 : n[2];

		lstrcpy(ap->szNextProgram, szProgram);
		lstrcpy(ap->szNextDescription, szDescription);
		ap->fNewRemoteProgramDetected = TRUE;
	} while (TRUE);

	CloseEPGSocket(ap);
	ap->fRemoteEPGThreadRunning = FALSE;
	InterlockedDecrement(&archive->lThreads);
	return 0;
}

BOOL OpenRemoteEPGConnection(int nPMTIndex)
{
	PARCHIVEPROGRAM ap = archive->ap[nPMTIndex];
	int nEPGPort = 0, nEPGChannel = 0;
	char * szColonPtr;
	char * szSlashPtr;
	SOCKADDR_IN sin;
	SOCKET s;
	char szEPGServer[MAX_PATH];
	char szTemp[128];

	lstrcpy(szEPGServer, ap->szRemoteEPGServer);
	szColonPtr = strstr(szEPGServer, ":");
	if (szColonPtr == NULL)
		return FALSE;
	ap->fOldArchiveEPGServer = FALSE;
	szSlashPtr = strstr(szEPGServer, "/");
	if (szSlashPtr == NULL)
	{
		szSlashPtr = strstr(szEPGServer, "\\");
		if (szSlashPtr == NULL)
			return FALSE;
		ap->fOldArchiveEPGServer = TRUE;
		ap->fOldArchiveEPGGotChannelName = FALSE;
	}
	*szColonPtr = '\0';
	*szSlashPtr = '\0';

	sscanf(szColonPtr + 1, "%d", &nEPGPort);
	sscanf(szSlashPtr + 1, "%d", &nEPGChannel);
	s = socket(AF_INET, SOCK_STREAM, 0);
	if (s == INVALID_SOCKET)
		return FALSE;
	ap->EPGSocket = s;
	if (!v->fArchiveRunning
		|| FillAddr(&sin, szEPGServer, nEPGPort) == FALSE
		|| connect(s, (PSOCKADDR)&sin, sizeof(sin)) == SOCKET_ERROR)
	{
		CloseEPGSocket(ap);
		return FALSE;
	}
	
	wsprintf(szTemp, ap->fOldArchiveEPGServer ? "%04d" : "%05d", nEPGChannel);
	send(s, szTemp, lstrlen(szTemp), 0);

	ap->fNewRemoteProgramDetected = FALSE;
	ap->fRemoteEPGThreadRunning = TRUE;
	if (!Archive_StartThread(ReceiveRemoteEPGDataThread, (LPVOID)nPMTIndex))
	{
		ap->fRemoteEPGThreadRunning = FALSE;
		CloseEPGSocket(ap);
		return FALSE;
	}
	return TRUE;
}

static BOOL WaitingForRemoteEPG()
{
	int nPMTIndex;

	FOR_EACH_RECORDED(nPMTIndex)
	{
		if (archive->ap[nPMTIndex]->fRemoteEPGThreadRunning && !archive->ap[nPMTIndex]->fNewRemoteProgramDetected)
			return TRUE;
	}
	return FALSE;
}

void GenerateInitialArchiveFiles()
{
	static ARCHIVEEVENT event;		// too large for the stack, only the archive thread uses it
	int nPMTIndex, nWait;

	FOR_EACH_RECORDED(nPMTIndex)
	{
		if (archive->ap[nPMTIndex]->nEPGType == EPG_TYPE_REMOTE_EPG)
			OpenRemoteEPGConnection(nPMTIndex);
	}
	for (nWait = 0; nWait < 1000 && v->fArchiveRunning && WaitingForRemoteEPG(); nWait++)
		Sleep(10);

	FOR_EACH_RECORDED(nPMTIndex)
	{
		PARCHIVEPROGRAM ap = archive->ap[nPMTIndex];

		ap->nSavedEPGType = ap->nEPGType;
		Archive_SetupAudio(nPMTIndex);
		memset(&event, 0, sizeof(event));
		if (ap->nEPGType == EPG_TYPE_LOCAL_EPG)
		{
			if (LocateCurrentProgram(nPMTIndex, event.szProgram, event.szDescription, &event.stStart, &event.stDuration, FALSE))
				RemoveATSCRatingFromProgram(event.szProgram, event.szRating);
			else
			{
				// Until there is EPG data
				ap->fPreviouslyLocalEPG = TRUE;
				ap->nEPGType = EPG_TYPE_30_MIN;
			}
		}
		else if (ap->nEPGType == EPG_TYPE_REMOTE_EPG)
		{
			if (ap->fNewRemoteProgramDetected)
				Archive_GetRemoteEvent(ap, &event);
			else
			{
				ap->fPreviouslyRemoteEPG = TRUE;
				ap->nRemoteEPGReconnectCounter = 61;
				ap->nEPGType = EPG_TYPE_30_MIN;
			}
		}
		if (ap->nEPGType >= EPG_TYPE_30_MIN)
			Archive_StartTimedEvent(nPMTIndex, &event);
		Archive_RequestSwitch(nPMTIndex, &event);
	}
}

void SetupDefaultChannelNames(HWND hDlg)
{
	int nPMTIndex;
	HWND hList = GetDlgItem(hDlg, IDC_ARCHIVE_CHANNEL_LIST);

	FOR_EACH_PROGRAM(nPMTIndex)
	{
		archive->ap[nPMTIndex]->szChannelName[0] = '\0';
		if (v->pChannelData[v->pat.pmt[nPMTIndex].nProgramNumber] != NULL)
		{
			if (lstrlen(v->pChannelData[v->pat.pmt[nPMTIndex].nProgramNumber]->szShortName))
				Text_Copy(archive->ap[nPMTIndex]->szChannelName, 64, Text_ShortNameANSI(v->pat.pmt[nPMTIndex].nProgramNumber));
		}
	}
	if (archive->nListSelectedPMT != -1)
		SetDlgItemText(hDlg, IDC_ARCHIVE_CHANNEL_OUTPUT_NAME, archive->ap[archive->nListSelectedPMT]->szChannelName);
	ListView_RedrawItems(hList, 0, ListView_GetItemCount(hList));
}

#define CHECK_OK 0
#define CHECK_WAIT 1				// may be different in a minute: EPG, a network drive
#define CHECK_WRONG 2				// the settings are wrong

static int CheckError(HWND hWnd, BOOL fErrorsShown, int nResult, char * szFormat, ...)
{
	char szText[512];
	va_list args;

	va_start(args, szFormat);
	_vsnprintf(szText, sizeof(szText) - 1, szFormat, args);
	va_end(args);
	szText[sizeof(szText) - 1] = '\0';
	if (fErrorsShown)
		MessageBox(hWnd, szText, gszAppName, MB_ICONSTOP);
	return nResult;
}

static BOOL CanWriteTo(char * szFolder)
{
	char szTestFileName[MAX_PATH + 16];
	HANDLE hTestFile;

	if (lstrlen(szFolder) == 0)
		return FALSE;
	lstrcpyn(szTestFileName, szFolder, MAX_PATH);
	Archive_AddBackslash(szTestFileName);
	lstrcat(szTestFileName, "test-file");
	hTestFile = CreateFile(szTestFileName, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
	if (hTestFile == INVALID_HANDLE_VALUE)
		return GetLastError() == ERROR_FILE_EXISTS;		// from another TSReader at this moment
	CloseHandle(hTestFile);
	DeleteFile(szTestFileName);
	return TRUE;
}

int CheckActiveArchiveChannels(HWND hWnd, BOOL fErrorsShown)
{
	int nPMTIndex, nOther;
	int nChannelsActive = 0;

	FOR_EACH_RECORDED(nPMTIndex)
	{
		PARCHIVEPROGRAM ap = archive->ap[nPMTIndex];
		char szChannelName[64], szOtherName[64];

		nChannelsActive++;

		// The files of two channels would have the same names
		Archive_ChannelName(nPMTIndex, szChannelName);
		FOR_EACH_RECORDED(nOther)
		{
			Archive_ChannelName(nOther, szOtherName);
			if (nOther < nPMTIndex && lstrcmpi(szChannelName, szOtherName) == 0
				&& lstrcmpi(ap->szOutputLocation, archive->ap[nOther]->szOutputLocation) == 0)
				return CheckError(hWnd, fErrorsShown, CHECK_WRONG, "Channel name %s has been duplicated - please correct this", szChannelName);
		}

		// Check EPG server
		if (ap->nEPGType == EPG_TYPE_REMOTE_EPG)
		{
			char * szColon = strstr(ap->szRemoteEPGServer, ":");
			char * szSlash = strstr(ap->szRemoteEPGServer, "/");

			if (szSlash == NULL)
				szSlash = strstr(ap->szRemoteEPGServer, "\\");	// That's for the old archive EIT service
			if (szColon == NULL)
				return CheckError(hWnd, fErrorsShown, CHECK_WRONG, "A colon is required in the EPG server to seperate address and port");
			if (*(szColon + 1) < '0' || *(szColon + 1) > '9')
				return CheckError(hWnd, fErrorsShown, CHECK_WRONG, "Port number appears to be missing from EPG address");
			if (szSlash == NULL)
				return CheckError(hWnd, fErrorsShown, CHECK_WRONG, "A slash is required in the EPG server to seperate port and EPG channel");
			if (*(szSlash + 1) < '0' || *(szSlash + 1) > '9')
				return CheckError(hWnd, fErrorsShown, CHECK_WRONG, "Channel number appears to be missing from EPG address");
		}
	}
	if (!nChannelsActive)
		return CheckError(hWnd, fErrorsShown, CHECK_WRONG, "No channels are enabled to record");

	FOR_EACH_RECORDED(nPMTIndex)
	{
		PARCHIVEPROGRAM ap = archive->ap[nPMTIndex];
		char szCurrentProgram[1024];

		if (!CanWriteTo(ap->szOutputLocation))
			return CheckError(hWnd, fErrorsShown, CHECK_WAIT, "Unable to write to the output location set on channel %d", v->pat.pmt[nPMTIndex].nProgramNumber);
		if (ap->nEPGType == EPG_TYPE_LOCAL_EPG && !LocateCurrentProgram(nPMTIndex, szCurrentProgram, NULL, NULL, NULL, FALSE))
			return CheckError(hWnd, fErrorsShown, CHECK_WAIT, "Can't use Local EPG for channel %d as there is no EPG data for this channel/program", v->pat.pmt[nPMTIndex].nProgramNumber);
	}
	return CHECK_OK;
}

void SetCalculatedMemory(HWND hDlg)
{
	int nPMTIndex;
	int nBlockSize = GetDlgItemInt(hDlg, IDC_ARCHIVE_BLOCKSIZE, NULL, FALSE);
	int nActiveChannels = 0;
	char szTemp[128];
	
	FOR_EACH_RECORDED(nPMTIndex)
		nActiveChannels++;
	wsprintf(szTemp, "KB - %d MB required for buffers", nActiveChannels * MAX_ASYNC_IO * nBlockSize / 1024);
	SetDlgItemText(hDlg, IDC_ARCHIVE_SETUP_MEMORY, szTemp);
}

// ---- Setup dialog ----

#define EPG_WAIT_SECONDS 60

static HWND hWaitingForEPGDialog;
static int nWaitedSeconds;

static struct { int nID, nEPGType; } epgbuttons[] =
{
	{IDC_ARCHIVE_CHANNEL_CURRENTEPG, EPG_TYPE_LOCAL_EPG},
	{IDC_ARCHIVE_CHANNEL_REMOTE_EPG, EPG_TYPE_REMOTE_EPG},
	{IDC_ARCHIVE_CHANNEL_HALFHOUR, EPG_TYPE_30_MIN},
	{IDC_ARCHIVE_CHANNEL_HOUR, EPG_TYPE_60_MIN},
	{IDC_ARCHIVE_CHANNEL_10SEC, EPG_TYPE_10_SEC},
	{0}
};

static struct { int nID, nOffset; } setupflags[] =
{
	{IDC_ARCHIVE_RESTART, offsetof(ARCHIVE, fAutoRestart)},
	{IDC_ARCHIVE_ENSURE_PCR, offsetof(ARCHIVE, fEnsurePCRStart)},
	{IDC_ARCHIVE_SHUTDOWN, offsetof(ARCHIVE, fShutdown)},
	{IDC_ARCHIVE_NO_CAPTIONS, offsetof(ARCHIVE, fNoCaptions)},
	{IDC_ARCHIVE_FILTER_PIDS, offsetof(ARCHIVE, fFilterPIDs)},
	{IDC_ARCHIVE_EMAIL_LIMIT, offsetof(ARCHIVE, fEmailLimit)},
	{IDC_ARCHIVE_NON_OVERLAPPED, offsetof(ARCHIVE, fNonOverlapped)},
	{IDC_ARCHIVE_EPG_WARNING, offsetof(ARCHIVE, fEPGWarning)},
	{IDC_ARCHIVE_LOW_RATE_UI, offsetof(ARCHIVE, fLowRateUIUpdates)},
	{IDC_ARCHIVE_NO_THUMBNAILS, offsetof(ARCHIVE, fDontSaveThumbnails)},
	{IDC_ARCHIVE_LOG, offsetof(ARCHIVE, fLogEnabled)},
	{0}
};

static struct { int nID, nOffset; } setupnumbers[] =
{
	{IDC_ARCHIVE_BLOCKSIZE, offsetof(ARCHIVE, nBlockSize)},
	{IDC_ARCHIVE_AUTO_DELETE_GB, offsetof(ARCHIVE, nAutoRemoveSizeGB)},
	{IDC_ARCHIVE_WARNING_GB, offsetof(ARCHIVE, nWarningGB)},
	{IDC_ARCHIVE_ERROR_GB, offsetof(ARCHIVE, nErrorGB)},
	{IDC_ARCHIVE_MAX_RATE, offsetof(ARCHIVE, nAutoRemoveMaxRate)},
	{IDC_ARCHIVE_EMAIL_LIMIT_COUNT, offsetof(ARCHIVE, nEmailLimitCount)},
	{IDC_ARCHIVE_EPG_WARNING_HOURS, offsetof(ARCHIVE, nEPGWarningHours)},
	{0}
};

static struct { int nID, nOffset, nSize; } setuptexts[] =
{
	{IDC_ARCHIVE_AUTO_DELETE_MOVE_LOCATION, offsetof(ARCHIVE, szAutoRemoveLocation), MAX_PATH},
	{IDC_ARCHIVE_SOURCE, offsetof(ARCHIVE, szSource), 256},
	{IDC_ARCHIVE_LOCATION, offsetof(ARCHIVE, szLocation), 256},
	{IDC_ARCHIVE_LOG_FOLDER, offsetof(ARCHIVE, szLogFolder), MAX_PATH},
	{0}
};

#define ARCHIVE_FIELD(type, offset) (*(type *)((BYTE *)archive + (offset)))

static void EnableSetupControls(HWND hDlg)
{
	BOOL fRemove = IsDlgButtonChecked(hDlg, IDC_ARCHIVE_AUTO_DELETE);
	BOOL fMove = fRemove && IsDlgButtonChecked(hDlg, IDC_ARCHIVE_AUTO_DELETE_MOVE);

	EnableWindow(GetDlgItem(hDlg, IDC_ARCHIVE_AUTO_DELETE_GB), fRemove);
	EnableWindow(GetDlgItem(hDlg, IDC_ARCHIVE_AUTO_DELETE_DELETE), fRemove);
	EnableWindow(GetDlgItem(hDlg, IDC_ARCHIVE_AUTO_DELETE_MOVE), fRemove);
	EnableWindow(GetDlgItem(hDlg, IDC_ARCHIVE_AUTO_DELETE_MOVE_LOCATION), fMove);
	EnableWindow(GetDlgItem(hDlg, IDC_ARCHIVE_MAX_RATE), fMove);
	EnableWindow(GetDlgItem(hDlg, IDC_ARCHIVE_EMAIL_LIMIT_COUNT), IsDlgButtonChecked(hDlg, IDC_ARCHIVE_EMAIL_LIMIT));
	EnableWindow(GetDlgItem(hDlg, IDC_ARCHIVE_EPG_WARNING_HOURS), IsDlgButtonChecked(hDlg, IDC_ARCHIVE_EPG_WARNING));
	EnableWindow(GetDlgItem(hDlg, IDC_ARCHIVE_LOG_FOLDER), IsDlgButtonChecked(hDlg, IDC_ARCHIVE_LOG));
	EnableWindow(GetDlgItem(hDlg, IDC_ARCHIVE_FILTER_PIDS), Archive_CanFilterPIDs());
}

static void RedrawChannel(HWND hDlg)
{
	ListView_RedrawItems(GetDlgItem(hDlg, IDC_ARCHIVE_CHANNEL_LIST), archive->nListSelectedProgram, archive->nListSelectedProgram);
}

static void ShowChannelEPGType(HWND hDlg)
{
	int nEPGType = archive->ap[archive->nListSelectedPMT]->nEPGType, i;

	for (i = 0; epgbuttons[i].nID; i++)
		CheckDlgButton(hDlg, epgbuttons[i].nID, epgbuttons[i].nEPGType == nEPGType);
	EnableWindow(GetDlgItem(hDlg, IDC_ARCHIVE_CHANNEL_EPG_SERVER), nEPGType == EPG_TYPE_REMOTE_EPG);
	EnableWindow(GetDlgItem(hDlg, IDC_ARCHIVE_EPG_SERVER_LABEL), nEPGType == EPG_TYPE_REMOTE_EPG);
}

static void InitArchiveSetup(HWND hDlg)
{
	static struct { char * szTitle; int nFormat, nWidth; } columns[] =
	{
		{"Prog.", LVCFMT_CENTER, 50}, {"Enabled", LVCFMT_CENTER, 51}, {"EPG", LVCFMT_CENTER, 60}, {"Audio", LVCFMT_CENTER, 51},
		{"NoDel", LVCFMT_CENTER, 45}, {"Channel Name", LVCFMT_LEFT, 90}, {"Output Location", LVCFMT_LEFT, 100}
	};
	HWND hList = GetDlgItem(hDlg, IDC_ARCHIVE_CHANNEL_LIST);
	LV_COLUMN lvc = {0};
	int i, nPMTIndex;

	archive->nListSelectedProgram = -1;
	archive->nListSelectedPMT = -1;
	LoadArchiveSettings();

	lvc.mask = LVCF_FMT | LVCF_WIDTH | LVCF_TEXT;
	for (i = 0; i < 7; i++)
	{
		lvc.pszText = columns[i].szTitle;
		lvc.fmt = columns[i].nFormat;
		lvc.cx = columns[i].nWidth;
		ListView_InsertColumn(hList, i, &lvc);
	}
	ListView_SetExtendedListViewStyle(hList, LVS_EX_FULLROWSELECT);
	FOR_EACH_PROGRAM(nPMTIndex)
	{
		LV_ITEM lvi = {0};

		lvi.pszText = LPSTR_TEXTCALLBACK;
		lvi.mask = LVIF_TEXT | LVIF_PARAM;
		lvi.iItem = nPMTIndex;
		lvi.lParam = (LPARAM)nPMTIndex;
		ListView_InsertItem(hList, &lvi);
	}

	for (i = 0; setupflags[i].nID; i++)
		CheckDlgButton(hDlg, setupflags[i].nID, ARCHIVE_FIELD(BOOL, setupflags[i].nOffset) != 0);
	for (i = 0; setupnumbers[i].nID; i++)
		SetDlgItemInt(hDlg, setupnumbers[i].nID, ARCHIVE_FIELD(int, setupnumbers[i].nOffset), FALSE);
	for (i = 0; setuptexts[i].nID; i++)
	{
		SendDlgItemMessage(hDlg, setuptexts[i].nID, EM_LIMITTEXT, setuptexts[i].nSize - 1, 0);
		SetDlgItemText(hDlg, setuptexts[i].nID, &ARCHIVE_FIELD(char, setuptexts[i].nOffset));
	}
	CheckDlgButton(hDlg, IDC_ARCHIVE_AUTO_DELETE, archive->nAutoRemoveOldFiles != 0);
	CheckDlgButton(hDlg, archive->nAutoRemoveOldFiles == 2 ? IDC_ARCHIVE_AUTO_DELETE_MOVE : IDC_ARCHIVE_AUTO_DELETE_DELETE, BST_CHECKED);
	SetCalculatedMemory(hDlg);
	EnableSetupControls(hDlg);

	if (archive->fDirtyShutdown)
	{
		ShowWindow(GetDlgItem(hDlg, IDC_ARCHIVE_UNCLEAN), SW_SHOW);
		archive->fDirtyShutdown = FALSE;
		SaveArchiveSetting("DirtyShutdown", FALSE);
	}

	hWaitingForEPGDialog = NULL;
	nWaitedSeconds = 0;
	if (v->fAutomaticRecordAll)
		PostMessage(hDlg, WM_COMMAND, IDOK, 0);
	SetFocus(GetDlgItem(hDlg, IDOK));
}

static BOOL SetupError(HWND hDlg, int nID, char * szText)
{
	MessageBox(hDlg, szText, gszAppName, MB_ICONSTOP);
	SetFocus(GetDlgItem(hDlg, nID));
	return FALSE;
}

static BOOL IsFolder(char * szFolder)
{
	DWORD dwAttributes = GetFileAttributes(szFolder);
	return lstrlen(szFolder) && dwAttributes != 0xffffffff && (dwAttributes & FILE_ATTRIBUTE_DIRECTORY);
}

static BOOL ReadArchiveSetup(HWND hDlg)
{
	int i;

	for (i = 0; setupflags[i].nID; i++)
		ARCHIVE_FIELD(BOOL, setupflags[i].nOffset) = IsDlgButtonChecked(hDlg, setupflags[i].nID);
	for (i = 0; setupnumbers[i].nID; i++)
		ARCHIVE_FIELD(int, setupnumbers[i].nOffset) = max((int)GetDlgItemInt(hDlg, setupnumbers[i].nID, NULL, FALSE), 0);
	for (i = 0; setuptexts[i].nID; i++)
		GetDlgItemText(hDlg, setuptexts[i].nID, &ARCHIVE_FIELD(char, setuptexts[i].nOffset), setuptexts[i].nSize);
	archive->nAutoRemoveOldFiles = !IsDlgButtonChecked(hDlg, IDC_ARCHIVE_AUTO_DELETE) ? 0
								 : IsDlgButtonChecked(hDlg, IDC_ARCHIVE_AUTO_DELETE_MOVE) ? 2 : 1;

	if (archive->nBlockSize == 0)
		return SetupError(hDlg, IDC_ARCHIVE_BLOCKSIZE, "Block size must be set to a non-zero value");
	if (archive->nBlockSize > 4096)
		return SetupError(hDlg, IDC_ARCHIVE_BLOCKSIZE, "Block size can't be more than 4096 KB");
	if (archive->nAutoRemoveOldFiles && archive->nAutoRemoveSizeGB <= 0)
		return SetupError(hDlg, IDC_ARCHIVE_AUTO_DELETE_GB, "Auto remove parameter is incorrect - must be greater than zero");
	if (!v->fAutomaticRecordAll)		// it may be a network drive that isn't there yet
	{
		if (archive->nAutoRemoveOldFiles == 2 && !IsFolder(archive->szAutoRemoveLocation))
			return SetupError(hDlg, IDC_ARCHIVE_AUTO_DELETE_MOVE_LOCATION, "The location files should be moved to doesn't exist");
		if (archive->fLogEnabled && !IsFolder(archive->szLogFolder))
			return SetupError(hDlg, IDC_ARCHIVE_LOG_FOLDER, "The folder for the archive status log doesn't exist");
	}
	return TRUE;
}

BOOL CALLBACK ArchiveWaitEPGDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	if (uMsg == WM_CLOSE || (uMsg == WM_COMMAND && LOWORD(wParam) == IDCANCEL))
	{
		// Start now
		nWaitedSeconds = EPG_WAIT_SECONDS;
		EnableWindow(GetDlgItem(hDlg, IDCANCEL), FALSE);
		PostMessage(GetWindow(hDlg, GW_OWNER), WM_COMMAND, IDOK, 0);
	}
	return FALSE;
}

static void StartArchive(HWND hDlg)
{
	int nResult;

	KillTimer(hDlg, 1);
	if (!ReadArchiveSetup(hDlg))
	{
		v->fAutomaticRecordAll = FALSE;
		return;
	}
	nResult = CheckActiveArchiveChannels(hDlg, !v->fAutomaticRecordAll);
	if (v->fAutomaticRecordAll)
	{
		if (nResult == CHECK_WRONG)
		{
			v->fAutomaticRecordAll = FALSE;
			CheckActiveArchiveChannels(hDlg, TRUE);
			return;
		}
		if (nResult == CHECK_WAIT && nWaitedSeconds < EPG_WAIT_SECONDS)
		{
			if (hWaitingForEPGDialog == NULL)
			{
				hWaitingForEPGDialog = CreateDialog(v->hInstance, MAKEINTRESOURCE(IDD_ARCHIVE_WAIT_EPG), hDlg, ArchiveWaitEPGDlgProc);
				ShowWindow(hWaitingForEPGDialog, SW_SHOW);
			}
			SetTimer(hDlg, 1, 1000, NULL);
			return;
		}
		// Otherwise start anyway: channels without EPG begin with 30 minute recordings
	}
	else if (nResult != CHECK_OK)
		return;
	SaveArchiveSettings();
	EndDialog(hDlg, TRUE);
}

static void SelectAlarmSound(HWND hDlg)
{
	OPENFILENAME ofn;
	char szEditAlarmSoundFilename[MAX_PATH] = {0};

	lstrcpy(szEditAlarmSoundFilename, archive->szAlarmSoundFilename);

	memset( &(ofn), 0, sizeof(ofn));
	ofn.lStructSize	= sizeof(ofn);
	ofn.hwndOwner = hDlg;
	ofn.lpstrFile = szEditAlarmSoundFilename;
	ofn.nMaxFile = MAX_PATH;
	ofn.lpstrFilter = TEXT("Wave Files (*.wav)\0*.wav\0All Files (*.*)\0*.*\0\0");	
	ofn.lpstrTitle = TEXT("Select Archive Alarm Sound");
	ofn.lpstrDefExt = TEXT("wav");
	ofn.Flags =  OFN_HIDEREADONLY;
	ofn.lpstrInitialDir = v->szRecordPIDFolder;				
	if (SourceHelper_myGetOpenFileName(&ofn) == TRUE)
		lstrcpy(archive->szAlarmSoundFilename, szEditAlarmSoundFilename);
}

static void CloneChannel(HWND hDlg)
{
	HWND hList = GetDlgItem(hDlg, IDC_ARCHIVE_CHANNEL_LIST);
	int nPMTIndex;

	if (archive->nListSelectedPMT == -1)
	{
		MessageBeep(0);
		return;
	}
	FOR_EACH_PROGRAM(nPMTIndex)
	{
		PARCHIVEPROGRAM ap = archive->ap[archive->nListSelectedPMT];

		if (nPMTIndex == archive->nListSelectedPMT)
			continue;
		archive->ap[nPMTIndex]->fEnabled = ap->fEnabled;
		archive->ap[nPMTIndex]->fAudioFiles = ap->fAudioFiles;
		archive->ap[nPMTIndex]->fNoDelete = ap->fNoDelete;
		archive->ap[nPMTIndex]->nEPGType = ap->nEPGType;
		lstrcpy(archive->ap[nPMTIndex]->szOutputLocation, ap->szOutputLocation);
	}
	ListView_RedrawItems(hList, 0, ListView_GetItemCount(hList));
	SetCalculatedMemory(hDlg);
}

static void ArchiveSetupButton(HWND hDlg, int nID)
{
	PARCHIVEPROGRAM ap = archive->nListSelectedPMT == -1 ? NULL : archive->ap[archive->nListSelectedPMT];
	int i;

	switch (nID)
	{
	case IDOK:
		StartArchive(hDlg);
		return;
	case IDC_SAVE_SETTINGS:
		if (ReadArchiveSetup(hDlg))
			SaveArchiveSettings();
		return;
	case IDCANCEL:
		EndDialog(hDlg, FALSE);
		return;
	case IDC_ARCHIVE_AUTO_DELETE:
	case IDC_ARCHIVE_AUTO_DELETE_DELETE:
	case IDC_ARCHIVE_AUTO_DELETE_MOVE:
	case IDC_ARCHIVE_EMAIL_LIMIT:
	case IDC_ARCHIVE_EPG_WARNING:
	case IDC_ARCHIVE_LOG:
		EnableSetupControls(hDlg);
		return;
	case IDC_ARCHIVE_CHANNELS_DEFAULT_NAME:
		SetupDefaultChannelNames(hDlg);
		return;
	case IDC_ARCHIVE_SELECT_ALARM_SOUND:
		SelectAlarmSound(hDlg);
		return;
	case IDC_ARCHIVE_CLONE:
		CloneChannel(hDlg);
		return;
	case IDC_ARCHIVE_CONSOLIDATE:
		Archive_Consolidate(hDlg);
		ShowWindow(GetDlgItem(hDlg, IDC_ARCHIVE_UNCLEAN), SW_HIDE);
		return;
	}

	// The others belong to the selected channel
	if (ap == NULL)
		return;
	switch (nID)
	{
	case IDC_ARCHIVE_CHANNEL_ENABLED:
		ap->fEnabled = IsDlgButtonChecked(hDlg, nID);
		SetCalculatedMemory(hDlg);
		break;
	case IDC_ARCHIVE_CHANNEL_AUDIO:
		ap->fAudioFiles = IsDlgButtonChecked(hDlg, nID);
		break;
	case IDC_ARCHIVE_CHANNEL_NO_DELETE:
		ap->fNoDelete = IsDlgButtonChecked(hDlg, nID);
		break;
	default:
		for (i = 0; epgbuttons[i].nID && epgbuttons[i].nID != nID; i++)
			;
		if (epgbuttons[i].nID == 0)
			return;
		ap->nEPGType = epgbuttons[i].nEPGType;
		ShowChannelEPGType(hDlg);
		if (ap->nEPGType == EPG_TYPE_REMOTE_EPG)
			SetFocus(GetDlgItem(hDlg, IDC_ARCHIVE_CHANNEL_EPG_SERVER));
		break;
	}
	RedrawChannel(hDlg);
}

static void SelectArchiveChannel(HWND hDlg, int nItem, int nPMTIndex)
{
	PARCHIVEPROGRAM ap = archive->ap[nPMTIndex];
	static int nControls[] = {IDC_ARCHIVE_CHANNEL_ENABLED, IDC_ARCHIVE_CHANNEL_AUDIO, IDC_ARCHIVE_CHANNEL_NO_DELETE, IDC_ARCHIVE_CHANNEL_OUTPUT_LOCATION,
							  IDC_ARCHIVE_CHANNEL_OUTPUT_NAME, IDC_ARCHIVE_CHANNEL_CURRENTEPG, IDC_ARCHIVE_CHANNEL_REMOTE_EPG,
							  IDC_ARCHIVE_CHANNEL_HALFHOUR, IDC_ARCHIVE_CHANNEL_HOUR, IDC_ARCHIVE_CHANNEL_10SEC, 0};
	int i;

	for (i = 0; nControls[i]; i++)
		EnableWindow(GetDlgItem(hDlg, nControls[i]), TRUE);
	archive->nListSelectedProgram = nItem;
	archive->nListSelectedPMT = nPMTIndex;
	SendDlgItemMessage(hDlg, IDC_ARCHIVE_CHANNEL_OUTPUT_LOCATION, EM_LIMITTEXT, sizeof(ap->szOutputLocation) - 1, 0);
	SendDlgItemMessage(hDlg, IDC_ARCHIVE_CHANNEL_OUTPUT_NAME, EM_LIMITTEXT, sizeof(ap->szChannelName) - 1, 0);
	SendDlgItemMessage(hDlg, IDC_ARCHIVE_CHANNEL_EPG_SERVER, EM_LIMITTEXT, sizeof(ap->szRemoteEPGServer) - 1, 0);
	CheckDlgButton(hDlg, IDC_ARCHIVE_CHANNEL_ENABLED, ap->fEnabled != 0);
	CheckDlgButton(hDlg, IDC_ARCHIVE_CHANNEL_AUDIO, ap->fAudioFiles != 0);
	CheckDlgButton(hDlg, IDC_ARCHIVE_CHANNEL_NO_DELETE, ap->fNoDelete != 0);
	SetDlgItemText(hDlg, IDC_ARCHIVE_CHANNEL_OUTPUT_LOCATION, ap->szOutputLocation);
	SetDlgItemText(hDlg, IDC_ARCHIVE_CHANNEL_OUTPUT_NAME, ap->szChannelName);
	SetDlgItemText(hDlg, IDC_ARCHIVE_CHANNEL_EPG_SERVER, ap->szRemoteEPGServer);
	ShowChannelEPGType(hDlg);
}

BOOL CALLBACK ArchiveSetupDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	switch(uMsg)
	{
	case WM_INITDIALOG:
		InitArchiveSetup(hDlg);
		break;
	case WM_DESTROY:
		v->fAutomaticRecordAll = FALSE;
		break;
	case WM_TIMER:
		nWaitedSeconds++;
		StartArchive(hDlg);
		break;
	case WM_CLOSE:
		EndDialog(hDlg, FALSE);
		break;
	case WM_COMMAND:
		switch(HIWORD(wParam))
		{
		case BN_CLICKED:
			ArchiveSetupButton(hDlg, LOWORD(wParam));
			break;
		case EN_CHANGE:
			if (LOWORD(wParam) == IDC_ARCHIVE_BLOCKSIZE)
				SetCalculatedMemory(hDlg);
			if (archive->nListSelectedPMT == -1)
				break;
			switch(LOWORD(wParam))
			{
			case IDC_ARCHIVE_CHANNEL_EPG_SERVER:
				GetDlgItemText(hDlg, IDC_ARCHIVE_CHANNEL_EPG_SERVER, archive->ap[archive->nListSelectedPMT]->szRemoteEPGServer, sizeof(archive->ap[archive->nListSelectedPMT]->szRemoteEPGServer));
				break;
			case IDC_ARCHIVE_CHANNEL_OUTPUT_LOCATION:
				GetDlgItemText(hDlg, IDC_ARCHIVE_CHANNEL_OUTPUT_LOCATION, archive->ap[archive->nListSelectedPMT]->szOutputLocation, sizeof(archive->ap[archive->nListSelectedPMT]->szOutputLocation));
				RedrawChannel(hDlg);
				break;
			case IDC_ARCHIVE_CHANNEL_OUTPUT_NAME:
				GetDlgItemText(hDlg, IDC_ARCHIVE_CHANNEL_OUTPUT_NAME, archive->ap[archive->nListSelectedPMT]->szChannelName, sizeof(archive->ap[archive->nListSelectedPMT]->szChannelName));
				RedrawChannel(hDlg);
				break;
			}
			break;
		}
		break;
	case WM_NOTIFY: 
		if (((LPNMHDR)lParam)->idFrom != IDC_ARCHIVE_CHANNEL_LIST)
			break;
		switch (((LPNMHDR) lParam)->code)
		{ 
		case LVN_GETDISPINFO:
			GetArchiveChannelListDispInfo((LV_DISPINFO *) lParam);
			break;
		case LVN_ITEMCHANGED:
			{
				LPNMLISTVIEW pnmv = (LPNMLISTVIEW)lParam;
				if ((pnmv->uNewState & LVIS_SELECTED) && !(pnmv->uOldState & LVIS_SELECTED))
					SelectArchiveChannel(hDlg, pnmv->iItem, pnmv->lParam);
			}
			break;
		case NM_DBLCLK:
			if (archive->nListSelectedPMT != -1)
			{
				CheckDlgButton(hDlg, IDC_ARCHIVE_CHANNEL_ENABLED, BST_CHECKED);
				ArchiveSetupButton(hDlg, IDC_ARCHIVE_CHANNEL_ENABLED);
				SetFocus(GetDlgItem(hDlg, IDC_ARCHIVE_CHANNEL_OUTPUT_NAME));
			}
			break;
		}
		break;
	}

	return FALSE;
}

void WriteCaptionFileTime(int nPMTIndex, int cc_type)
{
	DWORD dwWritten;
	SYSTEMTIME st;
	char szTemp[256];

	GetSystemTime(&st);
	wsprintf(szTemp, "[%04d/%02d/%02d %02d:%02d:%02d] ",
		     st.wYear, st.wMonth, st.wDay,
			 st.wHour, st.wMinute, st.wSecond);

	WriteFile(archive->ap[nPMTIndex]->hCaptionOutputFile[archive->ap[nPMTIndex]->nCaptionCurrentOutputFileIndex[cc_type]], szTemp, lstrlen(szTemp), &dwWritten, NULL);
}

void WriteCCCharacter(int nPMTIndex, int cc_type, BYTE cc_byte)
{
	DWORD dwWritten;
	BYTE new_cc_byte = cc_byte;

	switch(new_cc_byte)
	{
	case '*':
		new_cc_byte = 'á';
		break;
	case '\\':
		new_cc_byte = 'é';
		break;
	case '^':
		new_cc_byte = 'í';
		break;
	case '_':
		new_cc_byte = 'ó';
		break;
	case '`':
		new_cc_byte = 'ú';
		break;
	case '{':
		new_cc_byte = 'ç';
		break;
	case '|':
		new_cc_byte = '÷';
		break;
	case '}':
		new_cc_byte = 'Ñ';
		break;
	case '~':
		new_cc_byte = 'ñ';
		break;
	case 0x7f:
		return;		// don't output that
	}

	WriteFile(archive->ap[nPMTIndex]->hCaptionOutputFile[archive->ap[nPMTIndex]->nCaptionCurrentOutputFileIndex[cc_type]], &new_cc_byte, 1, &dwWritten, NULL);
}

static BOOL IsCaptionFileOpen(int nPMTIndex, int cc_type)
{
	int nFile = archive->ap[nPMTIndex]->nCaptionCurrentOutputFileIndex[cc_type];

	return nFile != -1 && archive->ap[nPMTIndex]->hCaptionOutputFile[nFile] != NULL;
}

void WriteCCData(int nPMTIndex, int cc_valid, int cc_type, BYTE cc_data_1, BYTE cc_data_2)
{
	DWORD dwWritten;

	if (cc_valid)
	{
		int type;

		// Determine what type of data we have
		type = GetCCDataType(cc_data_1 << 8 | cc_data_2);
		
		switch (type)
		{
		case TYPE_CHAR_STANDARD:
			if (cc_type == 1 && archive->ap[nPMTIndex]->fXDSActive)
				break;
			if (IsCaptionFileOpen(nPMTIndex, cc_type))
			{
				if (cc_data_1 != 0)
				{
					if (archive->ap[nPMTIndex]->nCaptionOutputPosition[archive->ap[nPMTIndex]->nCaptionCurrentOutputFileIndex[cc_type]] == 0)
						WriteCaptionFileTime(nPMTIndex, cc_type);
					WriteCCCharacter(nPMTIndex, cc_type, cc_data_1);
					archive->ap[nPMTIndex]->nCaptionOutputPosition[archive->ap[nPMTIndex]->nCaptionCurrentOutputFileIndex[cc_type]]++;
					archive->ap[nPMTIndex]->nCaptionProgramBytes[archive->ap[nPMTIndex]->nCaptionCurrentOutputFileIndex[cc_type]]++;
				}
				if (cc_data_2 != 0)
				{
					if (archive->ap[nPMTIndex]->nCaptionOutputPosition[archive->ap[nPMTIndex]->nCaptionCurrentOutputFileIndex[cc_type]] == 0)
						WriteCaptionFileTime(nPMTIndex, cc_type);
					WriteCCCharacter(nPMTIndex, cc_type, cc_data_2);
					archive->ap[nPMTIndex]->nCaptionOutputPosition[archive->ap[nPMTIndex]->nCaptionCurrentOutputFileIndex[cc_type]]++;
					archive->ap[nPMTIndex]->nCaptionProgramBytes[archive->ap[nPMTIndex]->nCaptionCurrentOutputFileIndex[cc_type]]++;
				}
			}
			break;
		case TYPE_MISC1:
			if (cc_type == 1 && archive->ap[nPMTIndex]->fXDSActive)
				break;
			{
				int channel = ((cc_data_1 & 0x08) >> 3);

				// Save any Messages
				switch(cc_data_2 & 0xF)
				{
				case 0x0: // (RCL) Resume Caption Loading
				case 0x5: // (RU2) Roll-up captions, 2 rows
				case 0x6: // (RU3) Roll-up captions, 3 rows
				case 0x7: // (RU4) Roll-up captions, 4 rows
				case 0x9: // (RDC) Resume direct captioning
					archive->ap[nPMTIndex]->nCaptionCurrentOutputFileIndex[cc_type] = channel + (cc_type * 2);
					break;
				case 0x1: // (BS)  Backspace
				case 0x2: // (AOF) Reserved (formerly alarm off)
				case 0x3: // (AON) Reserved (formerly alarm on)
				case 0x4: // (DER) Delete to end of row
				case 0x8: // (FON) Flash on
				case 0xE: // (ENM) Erase nondisplayed memory
				case 0xF: // (EOC) End of caption (flip memories)
					break;
				case 0xA: // (TR)  Text restart
				case 0xB: // (RTD) Resume text display
					archive->ap[nPMTIndex]->nCaptionCurrentOutputFileIndex[cc_type] = channel + 4  + (cc_type * 2);
					break;
				case 0xC: // (EDM) Erase displayed memory
					break;
				case 0xD: // (CR)  Carriage return
					if (IsCaptionFileOpen(nPMTIndex, cc_type))
					{
						if (archive->ap[nPMTIndex]->nCaptionOutputPosition[archive->ap[nPMTIndex]->nCaptionCurrentOutputFileIndex[cc_type]] > 0)
						{
							WriteFile(archive->ap[nPMTIndex]->hCaptionOutputFile[archive->ap[nPMTIndex]->nCaptionCurrentOutputFileIndex[cc_type]], "\r\n", 2, &dwWritten, NULL);
							archive->ap[nPMTIndex]->nCaptionProgramBytes[archive->ap[nPMTIndex]->nCaptionCurrentOutputFileIndex[cc_type]] += 2;
							archive->ap[nPMTIndex]->nCaptionOutputPosition[archive->ap[nPMTIndex]->nCaptionCurrentOutputFileIndex[cc_type]] = 0;
						}
					}
					break;
				}
			}
			break;
		case TYPE_MISC2:
			break;
		case TYPE_MIDROW:
			break;
		case TYPE_PREAMBLE_ADDRESS:
			if (cc_type == 1 && archive->ap[nPMTIndex]->fXDSActive)
				break;
			if (IsCaptionFileOpen(nPMTIndex, cc_type))
			{
				if (archive->ap[nPMTIndex]->nCaptionOutputPosition[archive->ap[nPMTIndex]->nCaptionCurrentOutputFileIndex[cc_type]] > 0)
				{
					WriteFile(archive->ap[nPMTIndex]->hCaptionOutputFile[archive->ap[nPMTIndex]->nCaptionCurrentOutputFileIndex[cc_type]], "\r\n", 2, &dwWritten, NULL);
					archive->ap[nPMTIndex]->nCaptionOutputPosition[archive->ap[nPMTIndex]->nCaptionCurrentOutputFileIndex[cc_type]] = 0;
					archive->ap[nPMTIndex]->nCaptionProgramBytes[archive->ap[nPMTIndex]->nCaptionCurrentOutputFileIndex[cc_type]] += 2;
				}
			}
			break;
		case TYPE_ATTRIBUTE_1:
		case TYPE_ATTRIBUTE_2:
		case TYPE_ATTRIBUTE_3:
		case TYPE_CLOSED_GROUP_EXT:
		case TYPE_CHAR_EXT1:
		case TYPE_CHAR_EXT2:
		case TYPE_CHAR_EXT3:
			break;
		case TYPE_XDS:
			if (cc_data_1 == 0x0f)
			{
				// XDS end code - we're not doing XDS any more
				archive->ap[nPMTIndex]->fXDSActive = FALSE;
			}
			else
			{
				// XDS start or continuation code - we now block text
				// that's XDS data from being written as cc3/cc4 data
				archive->ap[nPMTIndex]->fXDSActive = TRUE;
			}		
			break; 
		default:
			break;
		}
	}
}

// The captions that are in the user data of a picture. pUserData has 128 bytes, unused ones are 0
void WriteUserData(int nPMTIndex, BYTE * pUserData, int nLength)
{
	int i;

	if (nLength < 6)
		return;
	set_buf(BM_ARCHIVE_THREAD, pUserData, 0, FALSE);
	if (memcmp(pUserData, "GA94\x03", 5) == 0)
	{
		// ATSC format
		int cc_count;

		get_bits(BM_ARCHIVE_THREAD, 32);				// ATSC identifier
		get_bits(BM_ARCHIVE_THREAD, 8);				// user data type code
		get_bits(BM_ARCHIVE_THREAD, 3);				// process em data, process cc data, additional data
		cc_count = get_bits(BM_ARCHIVE_THREAD, 5);
		get_bits(BM_ARCHIVE_THREAD, 8);				// em data
		for (i = 0; i < cc_count; i++ )
		{
			int marker_bits = get_bits(BM_ARCHIVE_THREAD, 5);
			BOOL cc_valid = get_bits(BM_ARCHIVE_THREAD, 1);
			int cc_type = get_bits(BM_ARCHIVE_THREAD, 2);
			BYTE cc_data_1 = get_bits(BM_ARCHIVE_THREAD, 8) & 0x7f;
			BYTE cc_data_2 = get_bits(BM_ARCHIVE_THREAD, 8) & 0x7f;

			if (cc_type == 0 || cc_type == 1)
				WriteCCData(nPMTIndex, cc_valid, cc_type, cc_data_1, cc_data_2);
		}
	}
	else if (pUserData[0] == 0x03 && (pUserData[1] & 0x7f) == 0x01)
	{
		// SCTE 20 format
		int cc_count;

		get_bits(BM_ARCHIVE_THREAD, 16);
		cc_count = get_bits(BM_ARCHIVE_THREAD, 5);
		for (i = 0; i < cc_count; i++)
		{
			int cc_priority = get_bits(BM_ARCHIVE_THREAD, 2);
			int field_number = get_bits(BM_ARCHIVE_THREAD, 2);
			int line_offset = get_bits(BM_ARCHIVE_THREAD, 5);
			int cc1 = get_bits(BM_ARCHIVE_THREAD, 8);
			int cc2 = get_bits(BM_ARCHIVE_THREAD, 8);
			int marker_bit = get_bits(BM_ARCHIVE_THREAD, 1);

			if (line_offset == 11)
				WriteCCData(nPMTIndex, 1, (~field_number) & 1, ReverseBits(cc1) & 0x7f, ReverseBits(cc2) & 0x7f);
		}
	}
	else if (memcmp(pUserData, "SAUD", 4) == 0)
	{
		// Sci. Atl. format: 3 reserved bytes, 2 characters
		WriteCCData(nPMTIndex, 1, 0, pUserData[7] & 0x7f, pUserData[8] & 0x7f);
	}
	else if (pUserData[0] == 0x05 && pUserData[1] == 0x02)
	{
		// Dish Network format: 5 bytes of junk, type
		BYTE * p = &pUserData[8];

		switch (pUserData[7])
		{
		case 0x02:		// 2 byte caption - can be repeated
			WriteCCData(nPMTIndex, 1, 0, p[1] & 0x7f, p[2] & 0x7f);
			if (p[3] == 0x04 && (p[1] & 0x7f) < 0x20)
				WriteCCData(nPMTIndex, 1, 0, p[1] & 0x7f, p[2] & 0x7f);
			break;
		case 0x04:		// 4 byte caption - not repeated
			WriteCCData(nPMTIndex, 1, 0, p[1] & 0x7f, p[2] & 0x7f);
			WriteCCData(nPMTIndex, 1, 0, p[3] & 0x7f, p[4] & 0x7f);
			break;
		case 0x05:		// type 5 is used by P (Predictive) frames but we've already put
						// the pictures into display order, so no need to hold data
			p += 6;
			WriteCCData(nPMTIndex, 1, 0, p[2] & 0x7f, p[3] & 0x7f);
			if (p[0] == 0x04)
				WriteCCData(nPMTIndex, 1, 0, p[4] & 0x7f, p[5] & 0x7f);
			break;
		}
	}
}

static BOOL IsCaptionUserData(BYTE * pUserData, int nLength)
{
	return nLength >= 6 && (memcmp(pUserData, "GA94\x03", 5) == 0 || memcmp(pUserData, "SAUD", 4) == 0
						 || (pUserData[0] == 0x03 && (pUserData[1] & 0x7f) == 0x01)
						 || (pUserData[0] == 0x05 && pUserData[1] == 0x02));
}

static void OutputGOPPicture(int nPMTIndex, int nPicture)
{
	ARCHIVEGOPBUFFER * pBuffer = &archive->ap[nPMTIndex]->gopbuffer[nPicture];
	int i;

	for (i = 0; i < pBuffer->nParts; i++)
		WriteUserData(nPMTIndex, pBuffer->bUserData[i], pBuffer->nLength[i]);
	pBuffer->nParts = 0;
}

// What's left when a group of pictures ends: not all pictures have captions
void Archive_FlushGOP(int nPMTIndex)
{
	int i;

	for (i = 0; i < MAX_GOP_SIZE; i++)
		OutputGOPPicture(nPMTIndex, i);
	archive->ap[nPMTIndex]->nGOPOutputPos = 0;
}

static void BufferUserData(int nPMTIndex, BYTE * pUserData, int nLength)
{
	PARCHIVEPROGRAM ap = archive->ap[nPMTIndex];
	BYTE bUserData[128] = {0};
	int nPicture = ap->nTemporalRererence;

	if (!ap->fUserDataArmed || !IsCaptionUserData(pUserData, nLength))
		return;
	nLength = min(nLength, sizeof(bUserData));
	memcpy(bUserData, pUserData, nLength);
	if (nPicture < ap->nGOPOutputPos || nPicture >= MAX_GOP_SIZE)
	{
		// The second field of the last picture
		WriteUserData(nPMTIndex, bUserData, nLength);
		return;
	}
	if (ap->gopbuffer[nPicture].nParts < 2)
	{
		int nPart = ap->gopbuffer[nPicture].nParts++;

		memcpy(ap->gopbuffer[nPicture].bUserData[nPart], bUserData, sizeof(bUserData));
		ap->gopbuffer[nPicture].nLength[nPart] = nLength;
	}
	while (ap->nGOPOutputPos < MAX_GOP_SIZE && ap->gopbuffer[ap->nGOPOutputPos].nParts)
		OutputGOPPicture(nPMTIndex, ap->nGOPOutputPos++);
}

static void NewPicture(int nPMTIndex, int nTemporalReference, int nType)
{
	PARCHIVEPROGRAM ap = archive->ap[nPMTIndex];

	if (nTemporalReference != ap->nTemporalRererence)		// otherwise it's the second field
	{
		ap->nFrameCount++;
		if (nType == 1)
		{
			// I-picture so the group begins again
			Archive_FlushGOP(nPMTIndex);
			ap->fUserDataArmed = TRUE;
		}
	}
	ap->nTemporalRererence = nTemporalReference;
	ap->nPictureCodingType = nType;
}

void ExtractSubtitleData(int nPMTIndex, BYTE * pPESPacket, int nPESLength)
{
	set_buf(BM_ARCHIVE_THREAD, pPESPacket, 0, FALSE);
	{
		int data_identifier = get_bits(BM_ARCHIVE_THREAD, 8);
		int subtitle_stream_id = get_bits(BM_ARCHIVE_THREAD, 8);
		
		if (data_identifier != 0x20 || subtitle_stream_id != 0)
			return;
		nPESLength -= 2;
		do
		{
			int sync_byte = get_bits(BM_ARCHIVE_THREAD, 8);
			int segment_type;
			int page_id;
			int segment_length;

			if (sync_byte != 0x0f)
				break;
			segment_type = get_bits(BM_ARCHIVE_THREAD, 8);
			page_id = get_bits(BM_ARCHIVE_THREAD, 16);
			segment_length = get_bits(BM_ARCHIVE_THREAD, 16);
			nPESLength -= 6;

			switch(segment_type)
			{
			case 0x10:		// Page Composition Segment
				{
					int page_time_out = get_bits(BM_ARCHIVE_THREAD, 8);
					int page_version_number = get_bits(BM_ARCHIVE_THREAD, 4);
					int page_state = get_bits(BM_ARCHIVE_THREAD, 2);
					int reserved = get_bits(BM_ARCHIVE_THREAD, 2);
					int processed_length = 0;					
					nPESLength -= 2;
					segment_length -= 2;
					while (processed_length < segment_length)
					{	
						int region_id = get_bits(BM_ARCHIVE_THREAD, 8);
						int reserved = get_bits(BM_ARCHIVE_THREAD, 8);
						int region_horizontal_address = get_bits(BM_ARCHIVE_THREAD, 16);
						int region_vertical_address = get_bits(BM_ARCHIVE_THREAD, 16);
						nPESLength -= 6;
						processed_length += 6;
					}
				}
				break;
			case 0x11:		// Region Composition Segment
				{
					int region_id = get_bits(BM_ARCHIVE_THREAD, 8);
					int region_version_number = get_bits(BM_ARCHIVE_THREAD, 4);
					int region_fill_flag = get_bits(BM_ARCHIVE_THREAD, 1);
					int reserved1 = get_bits(BM_ARCHIVE_THREAD, 3);
					int region_width = get_bits(BM_ARCHIVE_THREAD, 16);
					int region_height = get_bits(BM_ARCHIVE_THREAD, 16);
					int region_level_of_compatibility = get_bits(BM_ARCHIVE_THREAD, 3);
					int region_depth = get_bits(BM_ARCHIVE_THREAD, 3);
					int reserved2 = get_bits(BM_ARCHIVE_THREAD, 2);
					int CLUT_id = get_bits(BM_ARCHIVE_THREAD, 8);
					int region_8_bit_pixel_code = get_bits(BM_ARCHIVE_THREAD, 8);
					int region_4_bit_pixel_code = get_bits(BM_ARCHIVE_THREAD, 4);
					int region_2_bit_pixel_code = get_bits(BM_ARCHIVE_THREAD, 2);
					int reserved3 = get_bits(BM_ARCHIVE_THREAD, 2);
					int processed_length = 0;
					nPESLength -= 10;
					segment_length -= 10;
					while (processed_length < segment_length)
					{	
						int object_id = get_bits(BM_ARCHIVE_THREAD, 16);
						int object_type = get_bits(BM_ARCHIVE_THREAD, 2);
						int object_provider_flag = get_bits(BM_ARCHIVE_THREAD, 2);
						int object_horizontal_position = get_bits(BM_ARCHIVE_THREAD, 12);
						int reserved4 = get_bits(BM_ARCHIVE_THREAD, 4);
						int object_vertical_position = get_bits(BM_ARCHIVE_THREAD, 12);
						nPESLength -= 6;
						processed_length += 6;
						if (object_type == 0x01 || object_type == 0x02)
						{	
							int foreground_pixel_code = get_bits(BM_ARCHIVE_THREAD, 8);
							int background_pixel_code = get_bits(BM_ARCHIVE_THREAD, 8);
							nPESLength -= 2;
							processed_length += 2;
						}	
					}	
				}
				break;
			case 0x12:		// CLUT Definition Segment
				{
					int CLUT_id = get_bits(BM_ARCHIVE_THREAD, 8);
					int CLUT_version_number = get_bits(BM_ARCHIVE_THREAD, 4);
					int reserved1 = get_bits(BM_ARCHIVE_THREAD, 4);
					int processed_length = 0;
					nPESLength -= 2;
					segment_length -= 2;
					while (processed_length < segment_length)
					{	
						int CLUT_entry_id = get_bits(BM_ARCHIVE_THREAD, 8);
						int CLUT2_bit_entry_CLUT_flag = get_bits(BM_ARCHIVE_THREAD, 1);
						int CLUT4_bit_entry_CLUT_flag = get_bits(BM_ARCHIVE_THREAD, 1);
						int CLUT8_bit_entry_CLUT_flag = get_bits(BM_ARCHIVE_THREAD, 1);
						int reserved2 = get_bits(BM_ARCHIVE_THREAD, 4);
						int full_range_flag = get_bits(BM_ARCHIVE_THREAD, 1);
						nPESLength -= 2;
						processed_length += 2;
						if (full_range_flag == 1)
						{	
							int Y_value = get_bits(BM_ARCHIVE_THREAD, 8);
							int Cr_value = get_bits(BM_ARCHIVE_THREAD, 8);
							int Cb_value = get_bits(BM_ARCHIVE_THREAD, 8);
							int T_value = get_bits(BM_ARCHIVE_THREAD, 8);
							nPESLength -= 4;
							processed_length += 4;
						}
						else
						{	
							int Y_value = get_bits(BM_ARCHIVE_THREAD, 6);
							int Cr_value = get_bits(BM_ARCHIVE_THREAD, 4);
							int Cb_value = get_bits(BM_ARCHIVE_THREAD, 4);
							int T_value = get_bits(BM_ARCHIVE_THREAD, 2);
							nPESLength -= 2;
							processed_length += 2;
						}
					}
				}
				break;
			case 0x13:		// Object Data Segment
				{
					int object_id = get_bits(BM_ARCHIVE_THREAD, 16);
					int object_version_number = get_bits(BM_ARCHIVE_THREAD, 4);
					int object_coding_method = get_bits(BM_ARCHIVE_THREAD, 2);
					int non_modifying_colour_flag = get_bits(BM_ARCHIVE_THREAD, 1);
					int reserved = get_bits(BM_ARCHIVE_THREAD, 1);
					int processed_length = 0;
					nPESLength -= 3;
					if (object_coding_method == 0)
					{	
						int top_field_data_block_length = get_bits(BM_ARCHIVE_THREAD, 16);
						int bottom_field_data_block_length = get_bits(BM_ARCHIVE_THREAD, 16);
						nPESLength -= 4;
						
						{
							int data_type = get_bits(BM_ARCHIVE_THREAD, 8);
							switch(data_type)
							{
							case 0x11:
								{
									int two_bit_pixel_code = get_bits(BM_ARCHIVE_THREAD, 2);
									int switch_1 = get_bits(BM_ARCHIVE_THREAD, 1);
									if (switch_1 == 1)
									{	
										int run_length_3_10 = get_bits(BM_ARCHIVE_THREAD, 3);
										int two_bit_pixel_code2 = get_bits(BM_ARCHIVE_THREAD, 2);
									}
									else
									{	
										int switch_2 = get_bits(BM_ARCHIVE_THREAD, 1);
										if (switch_2 == 0)
										{	
											int switch_3 = get_bits(BM_ARCHIVE_THREAD, 2);
											if (switch_3 == 2)
											{	
												int run_length_12_27 = get_bits(BM_ARCHIVE_THREAD, 4);
												int two_bit_pixel_code3 = get_bits(BM_ARCHIVE_THREAD, 2);
											}	
											if (switch_3 == 3)
											{	
												int run_length_29_284 = get_bits(BM_ARCHIVE_THREAD, 8);
												int two_bit_pixel_code4 = get_bits(BM_ARCHIVE_THREAD, 2);
											}	
										}	
									}	
								}
								break;
							}
						}
						/*while (processed_length < top_field_data_block_length)	
						{
							pixel_data_sub-block()	
						}
						while(processed_length < bottom_field_data_block_length)	
						{
							pixel_data_sub-block()	
						}
						if (!wordaligned())
						{
							int object8_stuff_bits = get_bits(BM_ARCHIVE_THREAD, 8);
							nPESLength -= 1;
						}*/
					}	
					if (object_coding_method == 1)
					{	
						int number_of_codes = get_bits(BM_ARCHIVE_THREAD, 8);
						int i;
						for (i = 1; i <= number_of_codes; i++)	
						{
							int character_code = get_bits(BM_ARCHIVE_THREAD, 16);
						}
						nPESLength -= 1 + (2 * number_of_codes);
					}	
				}
				break;
			default:		// Unknown - terminate processing
				return;
			}
			
		} while (nPESLength > 0);
	}
}

void ExtractVideoUserData(int nPMTIndex, BYTE * pES, int nLength)
{
	int i = 0;

	while (i < nLength - 5)
	{
		if (pES[i + 2] > 1)
		{
			i += 3;
			continue;
		}
		if (pES[i] != 0 || pES[i + 1] != 0 || pES[i + 2] != 1)
		{
			i++;
			continue;
		}
		switch (pES[i + 3])
		{
		case 0xb2:
			{
				int nStart = i + 4;

				for (i = nStart; i < nLength; i++)
				{
					if (i + 2 < nLength && pES[i] == 0 && pES[i + 1] == 0 && pES[i + 2] <= 1)
						break;
				}
				BufferUserData(nPMTIndex, &pES[nStart], i - nStart);
			}
			continue;
		case 0xb3:	// sequence
		case 0xb8:	// group of pictures: groups can have only one picture
			archive->ap[nPMTIndex]->nTemporalRererence = -1;
			break;
		case 0x00:	// picture start code
			NewPicture(nPMTIndex, pES[i + 4] << 2 | pES[i + 5] >> 6, (pES[i + 5] >> 3) & 7);
			break;
		}
		i += 4;
	}
}

void BufferSubtitlePESData(int nPMTIndex, BYTE * pPacket)
{
	int nAdaptation = (pPacket[3] >> 4) & 0x03;
	BYTE * pWritePtr;
	int nWriteLen = 0;

	switch(nAdaptation)
	{
	case 0:		// not allowed
		break;	
	case 1:		// no adaptation
		pWritePtr = &pPacket[4];
		nWriteLen = 184;
		break;
	case 2:		// entirely adaptation
		break;
	case 3:		// adaptation + payload
		{
			int nAdaptationLen = pPacket[4];
			pWritePtr = &pPacket[5 + nAdaptationLen];
			nWriteLen = 188 - 5 - nAdaptationLen;
		}
		break;
	}

	if (!nWriteLen)
		return;
	if (nWriteLen < 0 || nWriteLen > 184)
		return;

	if ((pPacket[1] & 0x40) == 0x40)		// PES start?
	{
		BOOL fRetVal = FALSE;

		// If we have data from the last packet, finish that one
		if (archive->ap[nPMTIndex]->nSubtitleESFillPtr)
		{
			if (archive->ap[nPMTIndex]->nSubtitlePESLength == -1)
				archive->ap[nPMTIndex]->nSubtitlePESLength = archive->ap[nPMTIndex]->nSubtitleESFillPtr;
			ExtractSubtitleData(nPMTIndex, archive->ap[nPMTIndex]->bSubtitleESBuffer, archive->ap[nPMTIndex]->nSubtitlePESLength);
		}

		// Now start a new packet
		archive->ap[nPMTIndex]->nSubtitlePESLength = pWritePtr[4] << 8 | pWritePtr[5];
		if (nWriteLen - 14 > 0)
		{
			if (archive->ap[nPMTIndex]->nSubtitleESFillPtr + nWriteLen - 14 < ES_BUFFER_SIZE)
			{
				memcpy(archive->ap[nPMTIndex]->bSubtitleESBuffer, pWritePtr + 14, nWriteLen - 14);
				archive->ap[nPMTIndex]->nSubtitleESFillPtr = nWriteLen - 14;
			}
		}

		if (archive->ap[nPMTIndex]->nSubtitlePESLength != 0)
			archive->ap[nPMTIndex]->nSubtitlePESLength -= 8; // minus header
		else
			archive->ap[nPMTIndex]->nSubtitlePESLength = -1;
	}
	else			// continuation of prior packet
	{
		if (archive->ap[nPMTIndex]->nSubtitlePESLength)
		{
			if (nWriteLen > 0)
			{
				if (archive->ap[nPMTIndex]->nSubtitleESFillPtr + nWriteLen < ES_BUFFER_SIZE)
				{
					memcpy(archive->ap[nPMTIndex]->bSubtitleESBuffer + archive->ap[nPMTIndex]->nSubtitleESFillPtr, pWritePtr, nWriteLen);
					archive->ap[nPMTIndex]->nSubtitleESFillPtr += nWriteLen;
				}
			}
		}
	}
}

static void ProcessVideoPES(int nPMTIndex)
{
	PARCHIVEPROGRAM ap = archive->ap[nPMTIndex];

	if (ap->nVideoESFillPtr)
	{
		switch (ap->nVideoStreamType)
		{
		case 0x01:	// MPEG-1
		case 0x02:	// MPEG-2
		case 0x80:	// DCII
			ExtractVideoUserData(nPMTIndex, ap->bVideoESBuffer, ap->nVideoESFillPtr);
			break;
		case 0x1b:	// H.264
		case 0x24:	// H.265
			Archive_PictureCaptions(nPMTIndex, ap->bVideoESBuffer, ap->nVideoESFillPtr, ap->nPESPTS, ap->nPESDTS);
			break;
		default:
			ap->nFrameCount++;
			break;
		}
	}
	ap->nVideoESFillPtr = 0;
}

void BufferVideoPESData(int nPMTIndex, BYTE * pPacket)
{
	PARCHIVEPROGRAM ap = archive->ap[nPMTIndex];
	int nOffset = (pPacket[3] & 0x20) ? 5 + pPacket[4] : 4;
	BYTE * pData = &pPacket[nOffset];
	int nLength = 188 - nOffset;

	if (!(pPacket[3] & 0x10) || nLength <= 0)
		return;
	if (pPacket[1] & 0x40)		// PES start?
	{
		// If we have data from the last packet, finish that one
		ProcessVideoPES(nPMTIndex);

		ap->fVideoPESActive = nLength >= 9 && pData[0] == 0 && pData[1] == 0 && pData[2] == 1;
		if (!ap->fVideoPESActive)
			return;
		ap->nPESPTS = ap->nPESDTS = -1;
		if ((pData[7] & 0x80) && nLength >= 14)
			ap->nPESPTS = ap->nPESDTS = ReadPESTimestamp(&pData[9]);
		if ((pData[7] & 0xc0) == 0xc0 && nLength >= 19)
			ap->nPESDTS = ReadPESTimestamp(&pData[14]);
		ap->nVideoSkip = 9 + pData[8];
	}
	if (!ap->fVideoPESActive)
		return;
	if (ap->nVideoSkip)
	{
		int nSkip = min(ap->nVideoSkip, nLength);

		ap->nVideoSkip -= nSkip;
		pData += nSkip;
		nLength -= nSkip;
	}
	if (ap->nVideoESFillPtr + nLength <= ES_BUFFER_SIZE)
	{
		memcpy(&ap->bVideoESBuffer[ap->nVideoESFillPtr], pData, nLength);
		ap->nVideoESFillPtr += nLength;
	}
}

// The PAT and the next packet of the PMT, or the whole PMT for the beginning of a file
void WriteArchivePATandPMT(int nPMTIndex, BOOL fWholePMT)
{
	PARCHIVEPROGRAM ap = archive->ap[nPMTIndex];
	int nPackets = fWholePMT ? ap->nPMTPackets : 1;

	WriteArchiveBlockBuffer(nPMTIndex, ap->pat, 188);
	ap->pat[3] = (ap->pat[3] & 0xf0) | ((ap->pat[3] + 1) & 0x0f);
	if (!v->pat.pmt[nPMTIndex].fCompleted || ap->nPMTPackets <= 0)
		return;
	if (fWholePMT)
		ap->nPMTPacketOutputCounter = 0;
	while (nPackets-- > 0)
	{
		BYTE * pPacket = &ap->pmt[188 * ap->nPMTPacketOutputCounter];

		pPacket[3] = (pPacket[3] & 0xf0) | ap->nPMTOutputContinuityCounter;
		ap->nPMTOutputContinuityCounter = (ap->nPMTOutputContinuityCounter + 1) & 0x0f;
		WriteArchiveBlockBuffer(nPMTIndex, pPacket, 188);
		ap->nPMTPacketOutputCounter = (ap->nPMTPacketOutputCounter + 1) % ap->nPMTPackets;
	}
}

#define MAX_SCRAMBLED_IN_A_ROW 128

void ArchivePIDData(BYTE * pPacket, int nPID)
{
	int nPMTIndex;
	int i;

	if (nPID == 0x1fff)
		return;

	if (nPID == 0)
	{
		// Received a PAT so output the appropriate PAT for each
		// recording stream plus a PMT too
		FOR_EACH_RECORDED(nPMTIndex)
			WriteArchivePATandPMT(nPMTIndex, FALSE);
		return;
	}

	for (i = 0; i < MAX_ARCHIVE_PID_STREAMS && archive->nArchivePIDs[nPID][i] != 0; i++)
	{
		PARCHIVEPROGRAM ap;

		nPMTIndex = archive->nArchivePIDs[nPID][i] - 1;
		ap = archive->ap[nPMTIndex];
		if (ap->fSwitchPending && Archive_IsStartPacket(nPMTIndex, pPacket, nPID))
			Archive_SwitchPending(nPMTIndex);
		InterlockedExchangeAdd(&ap->nGraphBytes, 188);
		if (ap->hOutputFile != INVALID_HANDLE_VALUE)
		{
			WriteArchiveBlockBuffer(nPMTIndex, pPacket, 188);
			ap->dCurrentFileWritten += 188.0;
			ap->dAllBytesWritten += 188.0;
		}
		if ((pPacket[3] & 0xc0) != 0)
		{
			ap->nScrambledPackets++;
			if (++ap->nScrambledInARow > MAX_SCRAMBLED_IN_A_ROW)
				SET_STATUS(ap, STATUS_SCRAMBLED);
			continue;
		}
		ap->nScrambledInARow = 0;
		if (ap->nStatus & STATUS_SCRAMBLED)
			CLEAR_STATUS(ap, STATUS_SCRAMBLED);
		if (ap->hOutputFile == INVALID_HANDLE_VALUE)
			continue;

		if (ap->nAudio)
			Archive_AudioPacket(nPMTIndex, pPacket, nPID);
		// Build PES packets for the video stream to get the user data
		if (ap->nVideoPID == nPID && !archive->fNoCaptions)
			BufferVideoPESData(nPMTIndex, pPacket);
		// Build PES packets for the DVB subtitle stream
		if (ap->nSubtitlePID == nPID)
			BufferSubtitlePESData(nPMTIndex, pPacket);
	}
}

// ---- Threads ----

static void UpdateGraphData(DWORD dwMilliseconds)
{
	int nPMTIndex;

	FOR_EACH_RECORDED(nPMTIndex)
	{
		PARCHIVEPROGRAM ap = archive->ap[nPMTIndex];
		int nBytes = MulDiv(InterlockedExchange(&ap->nGraphBytes, 0), 1000, dwMilliseconds);

		if (nBytes == 0)
		{
			if (++ap->nNoDataCounter > 4)
				SET_STATUS(ap, STATUS_NO_DATA);
		}
		else
		{
			ap->nNoDataCounter = 0;
			if (ap->nStatus & STATUS_NO_DATA)
				CLEAR_STATUS(ap, STATUS_NO_DATA);
		}
		ap->dGraphBytesTotal += nBytes;
		ap->dGraphBytesTotalCount += 1.0;
		ap->nLastSampleGraphBytes = nBytes;
		ap->nGraphBytesMax = max(ap->nGraphBytesMax, nBytes);
		if (nBytes)
			ap->nGraphBytesMin = min(ap->nGraphBytesMin, nBytes);

		memmove(&ap->nHistoricLastSampleGraphBytes[0], &ap->nHistoricLastSampleGraphBytes[1], sizeof(int) * (MAX_HISTORIC_SAMPLES - 1));
		ap->nHistoricLastSampleGraphBytes[MAX_HISTORIC_SAMPLES - 1] = nBytes;
	}
}

DWORD WINAPI ArchiveGraphThread(LPVOID lpv)
{
	DWORD dwTickCount = GetTickCount();

	while (!archive->fTerminateGraphThread)
	{
		DWORD dwElapsed = GetTickCount() - dwTickCount;

		if (dwElapsed >= 250)
		{
			dwTickCount += dwElapsed;
			UpdateGraphData(dwElapsed);
		}
		Sleep(10);	
	}
	InterlockedDecrement(&archive->lThreads);
	return 0;
}

#define ARCHIVE_READ_PACKETS 512

DWORD WINAPI ArchiveThread(LPVOID lpv)
{
	int nPMTIndex;
	BYTE * pPackets = LocalAlloc(LMEM_FIXED, ARCHIVE_READ_PACKETS * 188);

	BuildArchivePIDList();
	GenerateArchivePATs();
	if (archive->fFilterPIDs)
		Archive_FilterPIDs(FALSE);
	SaveArchiveSetting("DirtyShutdown", TRUE);
	GenerateInitialArchiveFiles();
	Archive_StartThread(ArchiveGraphThread, NULL);
	archive->fReadyForData = TRUE;

	while (pPackets != NULL)
	{
		DWORD dwRead = 0, dwAvailable = 0, i;

		if (!PeekNamedPipe(v->hArchiveReadPipe, NULL, 0, NULL, &dwAvailable, NULL))
			break;						// the end was closed and everything has been read
		if (dwAvailable < 188)
		{
			if (!v->fArchiveRunning && !archive->fReadyForData)
				break;
			SleepEx(5, TRUE);
		}
		else
		{
			dwAvailable = min(dwAvailable / 188, ARCHIVE_READ_PACKETS) * 188;
			if (!ReadFile(v->hArchiveReadPipe, pPackets, dwAvailable, &dwRead, NULL) || dwRead == 0)
				break;
			for (i = 0; i + 188 <= dwRead; i += 188)
				ArchivePIDData(&pPackets[i], (pPackets[i + 1] << 8 | pPackets[i + 2]) & 0x1fff);
			SleepEx(0, TRUE);
		}
		if (v->fArchiveRunning)
			CheckEPG();
		CheckOutstandingFileCloses();
	}

	archive->fTerminateGraphThread = TRUE;
	FOR_EACH_RECORDED(nPMTIndex)
	{
		CloseEPGSocket(archive->ap[nPMTIndex]);
		Archive_CompleteLastFile(nPMTIndex);
	}
	SaveArchiveSetting("DirtyShutdown", FALSE);
	if (archive->fFilterPIDs)
		Archive_FilterPIDs(TRUE);
	LocalFree(pPackets);
	InterlockedDecrement(&archive->lThreads);
	return 0;
}

void ArchiveProgramData(BYTE * pData, int nLength)
{
	DWORD dwWritten = 0;

	if (!Archive_Enter())
		return;
	WriteFile(v->hArchiveWritePipe, pData, nLength, &dwWritten, NULL);
	if (dwWritten != (DWORD)nLength)
		OutputDebugString("*************ARCHIVE BUFFER WRITE PROBLEM**************\n");
	Archive_Leave();
}

// ---- Start and stop ----

static void FreeArchive()
{
	int nPMTIndex, i;

	for (nPMTIndex = 0; nPMTIndex < MAX_PAT_ENTRIES; nPMTIndex++)
	{
		PARCHIVEPROGRAM ap = archive->ap[nPMTIndex];

		if (ap == NULL)
			continue;
		for (i = 0; i < MAX_ASYNC_IO; i++)
			LocalFree(ap->pBlockBuffer[i]);
		LocalFree(ap->tl);
		DeleteCriticalSection(&ap->csThumbnailList);
		LocalFree(ap);
	}
	DeleteCriticalSection(&archive->csEventList);
	LocalFree(archive);
	archive = NULL;
}

static BOOL AllocateArchive()
{
	int nPMTIndex;

	archive = LocalAlloc(LPTR, sizeof(ARCHIVE));
	if (archive == NULL)
		return FALSE;
	InitializeCriticalSection(&archive->csEventList);
	for (nPMTIndex = 0; nPMTIndex < MAX_PAT_ENTRIES && v->pat.pmt[nPMTIndex].nPMTPID != 0; nPMTIndex++)
	{
		if (v->pat.pmt[nPMTIndex].nProgramNumber == 0)
			continue;
		archive->ap[nPMTIndex] = LocalAlloc(LPTR, sizeof(ARCHIVEPROGRAM));
		if (archive->ap[nPMTIndex] == NULL)
			return FALSE;
		InitializeCriticalSection(&archive->ap[nPMTIndex]->csThumbnailList);
		archive->ap[nPMTIndex]->nCaptionCurrentOutputFileIndex[0] = archive->ap[nPMTIndex]->nCaptionCurrentOutputFileIndex[1] = -1;
		archive->ap[nPMTIndex]->fXDSActive = TRUE;
	}
	return TRUE;
}

// What only the programs that are recorded need
static BOOL AllocateBuffers()
{
	int nPMTIndex, i;

	FOR_EACH_RECORDED(nPMTIndex)
	{
		PARCHIVEPROGRAM ap = archive->ap[nPMTIndex];

		ap->hOutputFile = INVALID_HANDLE_VALUE;
		ap->nStatus = STATUS_NORMAL;
		ap->nGraphBytesMin = 1024 * 1024 * 1024;
		ap->nTemporalRererence = -1;
		ap->tl = LocalAlloc(LPTR, sizeof(THUMBNAILLIST) * MAX_THUMBNAILS);
		if (ap->tl == NULL)
			return FALSE;
		for (i = 0; i < MAX_ASYNC_IO; i++)
		{
			ap->pBlockBuffer[i] = LocalAlloc(LPTR, archive->nBlockSize * 1024);
			if (ap->pBlockBuffer[i] == NULL)
				return FALSE;
		}
	}
	return TRUE;
}

static void StartArchiveMonitor()
{
	char szExecutable[MAX_PATH + 32];
	char szTemp[2048];

	SourceHelper_GetTSReaderEXEDirectory(v->hInstance, szExecutable, MAX_PATH);
	lstrcat(szExecutable, "\\TSReader_ArchiveMonitor.exe");
	_snprintf(szTemp, sizeof(szTemp) - 1, "\"%s\" %s,%s", szExecutable, v->szProfileName, v->szSourceParametersPtr);
	szTemp[sizeof(szTemp) - 1] = '\0';
	WinExec(szTemp, SW_SHOW);
}

BOOL StartArchivePrograms(HWND hWnd)
{
	if (archive != NULL)
	{
		if (archive->lThreads != 0)
		{
			MessageBox(hWnd, "The last recording of all programs is still being finished. Please try again in a moment.", gszAppName, MB_ICONWARNING);
			return FALSE;
		}
		FreeArchive();
	}

	if (!AllocateArchive())
	{
		MessageBox(hWnd, "There isn't enough memory to record all programs", gszAppName, MB_ICONSTOP);
		if (archive != NULL)
			FreeArchive();
		return FALSE;
	}
	if (DialogBox(v->hInstance, MAKEINTRESOURCE(IDD_ARCHIVE_SETUP), hWnd, ArchiveSetupDlgProc) != TRUE)
	{
		FreeArchive();
		return FALSE;
	}
	if (!AllocateBuffers() || !CreatePipe(&v->hArchiveReadPipe, &v->hArchiveWritePipe, NULL, 1024 * 1024 * 15))
	{
		MessageBox(hWnd, "There isn't enough memory for the buffers. Please use a smaller blocking factor or record less programs.", gszAppName, MB_ICONSTOP);
		FreeArchive();
		return FALSE;
	}

	if (archive->fAutoRestart)
		StartArchiveMonitor();

	InitCCDecoder();
	gethostname(archive->szHostName, sizeof(archive->szHostName) - 1);
	GetSystemTime(&archive->stTimeCheck);
	archive->stTimeCheck.wMilliseconds = 0;
	v->fArchiveRunning = TRUE;
	CreateDialog(v->hInstance, MAKEINTRESOURCE(IDD_ARCHIVE_RUN), hWnd, ArchiveRunDialogProc);
	ShowWindow(archive->hWndStatus, SW_SHOW);
	Archive_StartThread(ArchiveThread, NULL);
	return TRUE;
}

void StopArchivePrograms(HWND hWnd)
{
	int nPMTIndex, nWait;
	BOOL fMonitor = archive->fAutoRestart;

	// No more data and thumbnails, then the thread writes what's in the pipe and ends
	v->fArchiveRunning = FALSE;
	Archive_WaitForUsers();
	archive->fReadyForData = FALSE;
	CloseHandle(v->hArchiveWritePipe);
	FOR_EACH_RECORDED(nPMTIndex)
		CloseEPGSocket(archive->ap[nPMTIndex]);

	CursorWait(hWnd);
	DestroyWindow(archive->hWndStatus);
	for (nWait = 0; nWait < 3000 && archive->lThreads != 0; nWait++)
		Sleep(10);
	CursorNormal();

	if (fMonitor && v->hWndArchiveMonitor != NULL)
	{
		SendMessage(v->hWndArchiveMonitor, WM_USER + 2, 0, 0);
		v->hWndArchiveMonitor = NULL;
	}
	if (archive->lThreads == 0)
	{
		CloseHandle(v->hArchiveReadPipe);
		FreeArchive();
	}
	else
		OutputDebugString("TSReader: Archive - the threads didn't end\n");		// they still need the memory
}

// ---- View archived recordings ----

static void FreeArchivedPrograms()
{
	int i;

	for (i = 0; arcprogs != NULL && i < v->nARCHIVEDPROGRAMSCount; i++)
		Archive_FreeXML(&arcprogs[i]);
	LocalFree(arcprogs);
	arcprogs = NULL;
	v->nARCHIVEDPROGRAMSCount = 0;
}

void LoadArchiveXML(HWND hDlg)
{
	HWND hWndArchiveList = GetDlgItem(hDlg, IDC_ARCHIVE_VIEW_LIST);
	PARCHIVEDPROGRAMS pPrograms = NULL;
	int nMaximum = 0, nCount = 0, nBad = 0, nFolder, i;

	ListView_DeleteAllItems(hWndArchiveList);
	v->nSelectedArchiveProgram = -1;
	FreeArchivedPrograms();
	SetDlgItemText(hDlg, IDC_VIEW_ARCHIVE_DESCRIPTION, "");

	GetDlgItemText(hDlg, IDC_ARCHIVE_VIEW_BASE_FOLDER, v->szBaseArchiveFolder, sizeof(v->szBaseArchiveFolder) - 1);
	Archive_AddBackslash(v->szBaseArchiveFolder);
	SetDlgItemText(hDlg, IDC_ARCHIVE_VIEW_BASE_FOLDER, v->szBaseArchiveFolder);

	// Up to 2.8.53 the XML files were next to the recordings
	for (nFolder = 0; nFolder < 2 && lstrlen(v->szBaseArchiveFolder); nFolder++)
	{
		HANDLE hFind;
		WIN32_FIND_DATA fd;
		char szFolder[MAX_PATH + 8], szFile[MAX_PATH * 2 + 8];

		wsprintf(szFolder, "%s%s", v->szBaseArchiveFolder, nFolder == 0 ? "data\\" : "");
		wsprintf(szFile, "%s*.xml", szFolder);
		hFind = FindFirstFile(szFile, &fd);
		if (hFind == INVALID_HANDLE_VALUE)
			continue;
		do
		{
			wsprintf(szFile, "%s%s", szFolder, fd.cFileName);
			if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || lstrlen(szFile) >= MAX_PATH)
				continue;
			if (nCount == nMaximum)
			{
				PARCHIVEDPROGRAMS pNew = LocalAlloc(LPTR, sizeof(ARCHIVEDPROGRAMS) * (nMaximum + 512));

				if (pNew == NULL)
					break;
				if (nCount)
					memcpy(pNew, pPrograms, sizeof(ARCHIVEDPROGRAMS) * nCount);
				LocalFree(pPrograms);
				pPrograms = pNew;
				nMaximum += 512;
			}
			if (Archive_LoadXML(szFile, &pPrograms[nCount]))
			{
				nCount++;
				SetDlgItemInt(hDlg, IDC_VIEW_ARCHIVE_LOAD_PROGRESS, nCount, FALSE);
			}
			else
			{
				Archive_FreeXML(&pPrograms[nCount]);
				nBad++;
			}
		} while (FindNextFile(hFind, &fd) == TRUE);
		FindClose(hFind);
	}

	arcprogs = pPrograms;
	v->nARCHIVEDPROGRAMSCount = nCount;
	v->nARCHIVEDPROGRAMSMax = nMaximum;
	SendMessage(hWndArchiveList, WM_SETREDRAW, FALSE, 0);
	for (i = 0; i < nCount; i++)
	{
		LV_ITEM lvi;

		memset(&lvi, 0, sizeof(lvi));
		lvi.pszText = LPSTR_TEXTCALLBACK;   // app. maintains text 
		lvi.mask = LVIF_TEXT | LVIF_PARAM; 
		lvi.iItem = i; 
		lvi.lParam = (LPARAM)i;    // item data 
		ListView_InsertItem(hWndArchiveList, &lvi);
	}
	SendMessage(hWndArchiveList, WM_SETREDRAW, TRUE, 0);
	SetDlgItemText(hDlg, IDC_VIEW_ARCHIVE_LOAD_PROGRESS, "");
	if (nCount == 0 && nBad == 0)
		MessageBox(hDlg, "Location doesn't contain any archive XML files", gszAppName, MB_ICONSTOP);
	else if (nBad)
		MessageBox(hDlg, "One or more of the XML files didn't contain the required tags or was otherwise unprocessable", gszAppName, MB_ICONWARNING);
}

void GetArchiveFileListDispInfo(LV_DISPINFO *pnmv) 
{ 
	int nArchiveItemIndex = (int)(pnmv->item.lParam);
	char szTemp[64];
	char * szText = "";

	if (!(pnmv->item.mask & LVIF_TEXT) || pnmv->item.cchTextMax <= 0 || arcprogs == NULL || nArchiveItemIndex >= v->nARCHIVEDPROGRAMSCount)
		return;
	switch(pnmv->item.iSubItem)
	{
	case 0:
		szText = arcprogs[nArchiveItemIndex].szChannel;
		break;
	case 1:
		wsprintf(szTemp, "%s %s", arcprogs[nArchiveItemIndex].szStartDate, arcprogs[nArchiveItemIndex].szStartTime);
		szText = szTemp;
		if (v->fShowArchiveLocalTime)
		{
			SYSTEMTIME stUTC = {0}, stLocal;
			int n[6] = {0};

			sscanf(szTemp, "%d/%d/%d %d:%d:%d", &n[0], &n[1], &n[2], &n[3], &n[4], &n[5]);
			stUTC.wYear = n[0];
			stUTC.wMonth = n[1];
			stUTC.wDay = n[2];
			stUTC.wHour = n[3];
			stUTC.wMinute = n[4];
			stUTC.wSecond = n[5];
			if (SystemTimeToTzSpecificLocalTime(NULL, &stUTC, &stLocal))
				wsprintf(szTemp, "%04d/%02d/%02d %02d:%02d:%02d",
						 stLocal.wYear, stLocal.wMonth, stLocal.wDay,
						 stLocal.wHour, stLocal.wMinute, stLocal.wSecond);
		}
		break;
	case 2:
		szText = arcprogs[nArchiveItemIndex].szDuration;
		break;
	case 3:
		szText = arcprogs[nArchiveItemIndex].szProgram;
		break;
	}
	lstrcpyn(pnmv->item.pszText, szText, pnmv->item.cchTextMax);
}

DWORD WINAPI ShowArchiveThumbnails(LPVOID lpv)
{
	HWND hDlg = (HWND)lpv;
	PARCHIVEDPROGRAMS pRecording = &arcprogs[v->nSelectedArchiveProgram];
	int nThumbnailIndex = 0;
	RECT rc, rcTop = {0, 0, 0, 172};		// below the group

	MapDialogRect(hDlg, &rcTop);
	while (!v->fTerminateArchiveViewThumbnailThread && pRecording->nThumbnails)
	{
		int nCurrentThumbnailOffset, nSleep, x = 0, nHeight = 0;
		HDC hRealDC = GetDC(hDlg);
		HDC hDC = CreateCompatibleDC(hRealDC);
		HBITMAP memBM, hOldBitmap;

		GetClientRect(hDlg, &rc);
		memBM = CreateCompatibleBitmap(hRealDC, max(rc.right, 1), max(rc.bottom, 1));
		hOldBitmap = SelectObject(hDC, memBM);

		for (nCurrentThumbnailOffset = 0; nCurrentThumbnailOffset < 5 && x < rc.right && !v->fTerminateArchiveViewThumbnailThread; nCurrentThumbnailOffset++)
		{
			HISSRC hSourceObject;
			HGLOBAL hThumbnail;
			DWORD dwThumbnailWidth, dwThumbnailHeight;
			char szJPGFile[MAX_PATH * 2];

			if (nThumbnailIndex + nCurrentThumbnailOffset >= pRecording->nThumbnails)
				break;
			wsprintf(szJPGFile, "%sjpg\\%s", v->szBaseArchiveFolder, pRecording->at[nThumbnailIndex + nCurrentThumbnailOffset].szFilename);

			hSourceObject = _ISOpenFileSource(szJPGFile);
			if (hSourceObject != NULL)
			{
				BYTE * hDisplayThumbnail = NULL;
				DWORD dwHalfWidth;
				DWORD dwHalfHeight;
				char szThumbnailNumber[16];

				hThumbnail = _ISReadJPGToRGB(hSourceObject, &dwThumbnailWidth, &dwThumbnailHeight);
				_ISCloseSource(hSourceObject);
				if (hThumbnail == NULL)
					continue;
				dwHalfWidth = dwThumbnailWidth / 2;
				dwHalfHeight = dwThumbnailHeight / 2;
				if (dwHalfWidth && dwHalfHeight)
					hDisplayThumbnail = LocalAlloc(LPTR, (dwHalfWidth * dwHalfHeight) * 3);
				if (hDisplayThumbnail != NULL)
				{
					_ISDecimateRGB(hThumbnail, dwThumbnailWidth, dwThumbnailHeight,
								   hDisplayThumbnail, dwHalfWidth, dwHalfHeight);

					wsprintf(szThumbnailNumber, "%d", nThumbnailIndex + nCurrentThumbnailOffset + 1);
					_ISDrawTextOnRGB2(hDisplayThumbnail,
									  dwHalfWidth, dwHalfHeight,
									  szThumbnailNumber,
									  &v->logfontChannelFont,
									  1, 1,
									  RGB(0x00, 0xff, 0x00));				
					_ISDrawRGB(hDC,
							   hDisplayThumbnail,
							   dwHalfWidth, dwHalfHeight,
							   x, 0,
							   dwHalfWidth, dwHalfHeight,
							   NULL);
					LocalFree(hDisplayThumbnail);
					x += dwHalfWidth;
					nHeight = max(nHeight, (int)dwHalfHeight);
				}
				GlobalFree(hThumbnail);
			}					
		}
		BitBlt(hRealDC, 5, rcTop.bottom, min(x, rc.right - 5), nHeight, hDC, 0, 0, SRCCOPY);
		SelectObject(hDC, hOldBitmap);
		DeleteObject(memBM);
		DeleteDC(hDC);
		ReleaseDC(hDlg, hRealDC);
		for (nSleep = 0; nSleep < 25 && !v->fTerminateArchiveViewThumbnailThread; nSleep++)
			Sleep(10);
		nThumbnailIndex++;
		if (nThumbnailIndex >= pRecording->nThumbnails - 5)
			nThumbnailIndex = 0;
	}
	v->fArchiveViewThumbnailThreadRunning = FALSE;
	return 0;
}

void TerminateThumbnailPreviewThread()
{
	if (v->fArchiveViewThumbnailThreadRunning == TRUE)
	{
		v->fTerminateArchiveViewThumbnailThread = TRUE;
		while (v->fArchiveViewThumbnailThreadRunning == TRUE)
			Sleep(10);
		v->fTerminateArchiveViewThumbnailThread = FALSE;
	}
}

BOOL DeletedArchiveItem()
{
	if (lstrcmp(arcprogs[v->nSelectedArchiveProgram].szChannel, "---") == 0)
		return TRUE;
	return FALSE;
}

DWORD WINAPI LoadArchiveXMLThread(LPVOID pvarg)
{

	HWND hDlg = (HWND)pvarg;

	CursorWait(hDlg);
	LoadArchiveXML(hDlg);
	CursorNormal();
	EnableWindow(GetDlgItem(hDlg, IDC_ARCHIVE_VIEW_LOAD), TRUE);

	return 0;
}

static void DeleteSelectedRecording(HWND hDlg)
{
	HWND hWndListView = GetDlgItem(hDlg, IDC_ARCHIVE_VIEW_LIST);
	PARCHIVEDPROGRAMS pRecording = &arcprogs[v->nSelectedArchiveProgram];
	char szTemp[sizeof(pRecording->szProgram) + 64];
	BOOL fDeleted;

	if (DeletedArchiveItem() == TRUE)
		return;
	wsprintf(szTemp, "%s - %s %s", pRecording->szProgram, pRecording->szStartDate, pRecording->szStartTime);
	if (!Archive_ConfirmDeletion(hDlg, szTemp))
		return;

	TerminateThumbnailPreviewThread();
	CursorWait(hDlg);
	fDeleted = Archive_DeleteRecording(pRecording);
	CursorNormal();
	if (!fDeleted)
	{
		MessageBox(hDlg, "The recording can't be deleted. It may still be in use.", gszAppName, MB_ICONWARNING);
		return;
	}
	lstrcpy(pRecording->szChannel, "---");
	ListView_RedrawItems(hWndListView, v->nSelectedArchiveProgram, v->nSelectedArchiveProgram);
	{
		LVITEM lvi;
		lvi.mask = LVIF_STATE;
		lvi.iItem = v->nSelectedArchiveProgram + 1;
		lvi.iSubItem = 0;
		lvi.stateMask = LVIS_SELECTED;
		lvi.state = LVIS_SELECTED;
		ListView_SetItem(hWndListView, &lvi);
		ListView_EnsureVisible(hWndListView, lvi.iItem, FALSE);
	}
}

static void CopySelectedFileName(HWND hDlg)
{
	char * szFile = arcprogs[v->nSelectedArchiveProgram].szMPEGFile;
	HGLOBAL hText;

	if (!OpenClipboard(hDlg))
	{
		MessageBeep(0);
		return;
	}
	hText = GlobalAlloc(GMEM_MOVEABLE, lstrlen(szFile) + 1);
	if (hText != NULL)
	{
		lstrcpy(GlobalLock(hText), szFile);
		GlobalUnlock(hText);
		EmptyClipboard();
		if (SetClipboardData(CF_TEXT, hText) == NULL)
		{
			OutputDebugString("Archive: copy to clipboard failed\n");
			GlobalFree(hText);
		}
	}
	CloseClipboard();
}

BOOL CALLBACK ViewArchiveDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	switch(uMsg)
	{
	case WM_INITDIALOG:
		{
			int nColumnPosition = 0;
			HICON hIcon;
			HWND hWndArchiveList = GetDlgItem(hDlg, IDC_ARCHIVE_VIEW_LIST);
			LV_COLUMN lvc;
			char szTemp[128];
			
			arcprogs = NULL;
			v->nSelectedArchiveProgram = -1;
			SetDlgItemText(hDlg, IDC_ARCHIVE_VIEW_BASE_FOLDER, v->szBaseArchiveFolder);
			CheckDlgButton(hDlg, IDC_VIEW_ARCHIVE_SHOW_LOCAL_TIME, v->fShowArchiveLocalTime);
			SetDlgItemText(hDlg, IDC_VIEW_ARCHIVE_LOAD_PROGRESS, "");
			SetDlgItemText(hDlg, IDC_VIEW_ARCHIVE_DESCRIPTION, "");

			// Setup list view columns. 
			lvc.mask = LVCF_FMT | LVCF_WIDTH | LVCF_TEXT | LVCF_SUBITEM; 
			lvc.pszText = szTemp; 

			lvc.fmt = LVCFMT_CENTER; 
			lvc.cx = 70; 
			lstrcpy(szTemp, TEXT("Channel"));
			ListView_InsertColumn(hWndArchiveList, nColumnPosition++, &lvc); 

			lvc.fmt = LVCFMT_CENTER; 
			lvc.cx = 120; 
			lstrcpy(szTemp, TEXT("Date/Time"));
			ListView_InsertColumn(hWndArchiveList, nColumnPosition++, &lvc); 

			lvc.fmt = LVCFMT_CENTER; 
			lvc.cx = 60; 
			lstrcpy(szTemp, TEXT("Duration"));
			ListView_InsertColumn(hWndArchiveList, nColumnPosition++, &lvc); 

			lvc.fmt = LVCFMT_LEFT; 
			lvc.cx = 180; 
			lstrcpy(szTemp, TEXT("Program"));
			ListView_InsertColumn(hWndArchiveList, nColumnPosition++, &lvc); 

			ListView_SetExtendedListViewStyle(hWndArchiveList, LVS_EX_FULLROWSELECT);

			SetFocus(GetDlgItem(hDlg, IDC_ARCHIVE_VIEW_BASE_FOLDER));

			hIcon = LoadImage(v->hInstance, MAKEINTRESOURCE(IDI_PLAY), IMAGE_ICON, 16, 16, 0);
			SendDlgItemMessage(hDlg, IDC_VIEW_ARCHIVE_PLAY, BM_SETIMAGE, IMAGE_ICON, (LPARAM)hIcon);
			hIcon = LoadImage(v->hInstance, MAKEINTRESOURCE(IDI_DELETE), IMAGE_ICON, 16, 16, 0);
			SendDlgItemMessage(hDlg, IDC_VIEW_ARCHIVE_DELETE, BM_SETIMAGE, IMAGE_ICON, (LPARAM)hIcon);

		}
		break;
	case WM_DESTROY:
		TerminateThumbnailPreviewThread();
		ListView_DeleteAllItems(GetDlgItem(hDlg, IDC_ARCHIVE_VIEW_LIST));
		FreeArchivedPrograms();
		break;
	case WM_NOTIFY:
		if (lParam == (LPARAM)NULL)
			break;
		switch (((LPNMHDR) lParam)->code)
		{ 
		case LVN_GETDISPINFO:
			{
				NMLVDISPINFO * pnmv = (NMLVDISPINFO *)lParam;
				GetArchiveFileListDispInfo((LV_DISPINFO *) lParam);
			}
			break;
		case LVN_ITEMCHANGED:
			{
				LPNMLISTVIEW pnmv = (LPNMLISTVIEW)lParam;
				if ((pnmv->uNewState & LVIS_SELECTED) && arcprogs != NULL)
				{
					DWORD dwThreadID;
					HANDLE hThread;

					TerminateThumbnailPreviewThread();
					v->nSelectedArchiveProgram = pnmv->lParam;
					InvalidateRect(hDlg, NULL, TRUE);
					if (DeletedArchiveItem() == TRUE)
					{
						SetDlgItemText(hDlg, IDC_VIEW_ARCHIVE_DESCRIPTION, "");
						break;
					}
					SetDlgItemText(hDlg, IDC_VIEW_ARCHIVE_DESCRIPTION, arcprogs[v->nSelectedArchiveProgram].szDescription);
					v->fArchiveViewThumbnailThreadRunning = TRUE;
					hThread = CreateThread(NULL, 0, ShowArchiveThumbnails, (LPVOID)hDlg, 0, &dwThreadID);
					CloseHandle(hThread);
				}
			}
			break;
		case NM_DBLCLK:
		case NM_RETURN:
			PostMessage(hDlg, WM_COMMAND, IDC_VIEW_ARCHIVE_PLAY, 0);
			break;
		case NM_KEYDOWN:
			{
				LPNMKEY lpnmk = (LPNMKEY)lParam;
				switch(lpnmk->nVKey)
				{
				case VK_DELETE:
					SendMessage(hDlg, WM_COMMAND, IDC_VIEW_ARCHIVE_DELETE, 0);
					break;
				}
			}
			break;
		}
		break;
	case WM_CLOSE:
		if (IsWindowEnabled(GetDlgItem(hDlg, IDC_ARCHIVE_VIEW_LOAD)) == TRUE)
			EndDialog(hDlg, FALSE);
		else
			MessageBeep(0);
		break;
	case WM_ACTIVATE:
		SetFocus(GetDlgItem(hDlg, IDC_ARCHIVE_VIEW_LIST));
		break;
	case WM_COMMAND:
		switch(LOWORD(wParam))
		{
		case IDC_VIEW_ARCHIVE_BROWSE:
			{
				BROWSEINFO BrowsingInfo;
				char DirPath[MAX_PATH];
				char FolderName[MAX_PATH];
				LPITEMIDLIST ItemID;

				GetDlgItemText(hDlg, IDC_ARCHIVE_VIEW_BASE_FOLDER, FolderName, sizeof(FolderName));

				memset(&BrowsingInfo, 0, sizeof(BROWSEINFO));
				memset(DirPath, 0, MAX_PATH);

				BrowsingInfo.hwndOwner      = hDlg;
				BrowsingInfo.pszDisplayName = FolderName;
				BrowsingInfo.lpszTitle      = "Select input folder for archived files";
				BrowsingInfo.ulFlags = BIF_NEWDIALOGSTYLE;

				ItemID = SHBrowseForFolder(&BrowsingInfo);
				if (ItemID)
				{
					SHGetPathFromIDList(ItemID, DirPath);
					SetDlgItemText(hDlg, IDC_ARCHIVE_VIEW_BASE_FOLDER, DirPath);
				}
			}
			break;
		case IDCANCEL:
			PostMessage(hDlg, WM_CLOSE, 0, 0);
			break;
		case IDC_ARCHIVE_VIEW_LOAD:
			{
				DWORD dwThreadID;
				HANDLE hThread;

				TerminateThumbnailPreviewThread();
				SetDlgItemText(hDlg, IDC_VIEW_ARCHIVE_LOAD_PROGRESS, "Wait");
				EnableWindow(GetDlgItem(hDlg, IDC_ARCHIVE_VIEW_LOAD), FALSE);

				hThread = CreateThread(NULL, 0, LoadArchiveXMLThread, (LPVOID)hDlg, 0, &dwThreadID);
				CloseHandle(hThread);
			}
			break;
		case IDC_VIEW_ARCHIVE_SHOW_LOCAL_TIME:
			v->fShowArchiveLocalTime = IsDlgButtonChecked(hDlg, IDC_VIEW_ARCHIVE_SHOW_LOCAL_TIME);
			ListView_RedrawItems(GetDlgItem(hDlg, IDC_ARCHIVE_VIEW_LIST), 0, ListView_GetItemCount(GetDlgItem(hDlg, IDC_ARCHIVE_VIEW_LIST)));
			break;
		case IDC_VIEW_ARCHIVE_PLAY:
			if (v->nSelectedArchiveProgram != -1)
			{
				DWORD dwThreadID;
				HANDLE hThread;
				char szFile[MAX_PATH + 2];

				if (DeletedArchiveItem() == TRUE)
					break;

				TerminateThumbnailPreviewThread();
				_snprintf(szFile, sizeof(szFile), "\"%s\"", arcprogs[v->nSelectedArchiveProgram].szMPEGFile);
				szFile[sizeof(szFile) - 1] = '\0';
				BuildPlayerCommand(v->szArchiveVLCCommand, sizeof(v->szArchiveVLCCommand), v->szVLCExeLocation, szFile);

				hThread = CreateThread(NULL, 0, LaunchVLCThread, (LPVOID)v->szArchiveVLCCommand, 0, &dwThreadID);
				CloseHandle(hThread);
			}
			else
				MessageBeep(0);
			break;
		case IDC_ARCHIVE_VIEW_COPY_FILENAME:
			if (v->nSelectedArchiveProgram != -1)
				CopySelectedFileName(hDlg);
			else
				MessageBeep(0);
			break;
		case IDC_VIEW_ARCHIVE_DELETE:
			if (v->nSelectedArchiveProgram != -1)
				DeleteSelectedRecording(hDlg);
			else
				MessageBeep(0);
			SetFocus(GetDlgItem(hDlg, IDC_ARCHIVE_VIEW_LIST));
			break;

		}
		break;
	}

	return FALSE;
}

void ViewArchivedFiles(HWND hWnd)
{
	DialogBox(v->hInstance, MAKEINTRESOURCE(IDD_ARCHIVE_VIEW), hWnd, ViewArchiveDlgProc);
}

BOOL CALLBACK SaveEPGDataDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	switch(uMsg)
	{
	case WM_INITDIALOG:
		SetDlgItemText(hDlg, IDC_SAVE_EPG_FOLDER, v->szEPGSaveFolder);
		SetFocus(GetDlgItem(hDlg, IDC_SAVE_EPG_FOLDER));
		break;
	case WM_CLOSE:
		EndDialog(hDlg, FALSE);
		break;
	case WM_COMMAND:
		switch(LOWORD(wParam))
		{
		case IDOK:
			GetDlgItemText(hDlg, IDC_SAVE_EPG_FOLDER, v->szEPGSaveFolder, sizeof(v->szEPGSaveFolder));
			v->hEPGSaveHandle = INVALID_HANDLE_VALUE;
			memset(&v->stEPGSaveCurrentDate, 0, sizeof(v->stEPGSaveCurrentDate));
			v->fEPGSaveFirstTime = TRUE;
			v->fEPGSaveEnabled = TRUE;
			EndDialog(hDlg, TRUE);
			break;
		case IDCANCEL:
			EndDialog(hDlg, FALSE);
			break;
		case IDC_SAVE_ALL_EPG_BROWSE:
			break;
		}
		break;
	}

	return FALSE;
}

#endif PRO
