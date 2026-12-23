// archive_257.h - "Record All Programs": what archive.c and archive_257.c share
#ifndef ARCHIVE_257_H
#define ARCHIVE_257_H
#ifdef PRO

#define MAX_ARCHIVE_PID_STREAMS 96
#define EPG_TYPE_LOCAL_EPG 0
#define EPG_TYPE_REMOTE_EPG 1
#define EPG_TYPE_30_MIN 2			// this and the following ones split by time
#define EPG_TYPE_60_MIN 3
#define EPG_TYPE_10_SEC 4
#define MAX_HISTORIC_SAMPLES 1600
#define MAX_ASYNC_IO 64
#define MAX_THUMBNAILS (60 * 24)
#define MAX_EVENTS 100
#define MAX_CAPTION_CHANNELS 8
#define MAX_ARCHIVE_AUDIO 8

#define ARCHIVE_ONLY_STOP 1			// lParam of ID_RECORD_RECORDALLPROGRAMS, also in TSReader.c

#define STATUS_UNKNOWN 0			// there is no output file
#define STATUS_NORMAL 1
#define STATUS_SCRAMBLED 2
#define STATUS_NO_DATA 4
#define STATUS_NO_ASYNC_IO 8

#define ERROR_BEEP_SCRAMBLED 0x01
#define ERROR_BEEP_NO_DATA 0x02
#define ERROR_BEEP_NO_ASYNC_IO 0x04
#define ERROR_BEEP_INVALID 0x08
#define ERROR_BEEP_MPEG 0x0f
#define ERROR_BEEP_DISK_SPACE 0x10

typedef struct _tagArchivedThumbnails
{
	char szFilename[96];
} ARCHIVEDTHUMBNAILS, *PARCHIVEDTHUMBNAILS;

// A recording as its XML file describes it
typedef struct _tagArchivedPrograms
{
	char szStartDate[16], szStartTime[16];
	char szDuration[16];
	char szChannel[64];
	char szProgram[256];
	char szDescription[4096];
	char szXMLFile[MAX_PATH];
	char szMPEGFile[MAX_PATH];
	BOOL fDataFolder;				// the XML file is in "data", up to 2.8.53 it was next to the recording
	int nThumbnails;
	PARCHIVEDTHUMBNAILS at;
} ARCHIVEDPROGRAMS, *PARCHIVEDPROGRAMS;

typedef struct _tagArchiveGOPBuffer
{
	int nParts;						// the fields of a picture can have their own captions
	int nLength[2];
	BYTE bUserData[2][128];
} ARCHIVEGOPBUFFER;

typedef struct _tagThumbnailList
{
	BOOL fActive;
	LARGE_INTEGER lnByteOffset;
	SYSTEMTIME st;
	char szFilename[96];
} THUMBNAILLIST, *PTHUMBNAILLIST;

typedef struct _tagArchiveMD5
{
	DWORD dwState[4];
	ULONGLONG ullLength;
	BYTE bBlock[64];
} ARCHIVEMD5;

// An audio stream in a file of its own
typedef struct _tagArchiveAudio
{
	int nPID, nESIndex;
	BOOL fStarted;					// a PES packet has begun in this file
	int nSkip;						// bytes of its header still to come
	int nFill;
	HANDLE hFile;
	ULONGLONG ullWritten;
	char szExtension[8];
	char szFilename[MAX_PATH];
	BYTE bBuffer[8192];
} ARCHIVEAUDIO;

// What a file contains
typedef struct _tagArchiveEvent
{
	SYSTEMTIME stStart, stDuration;
	char szProgram[1024];
	char szDescription[4096];
	char szRating[64];
} ARCHIVEEVENT, *PARCHIVEEVENT;

typedef struct _tagArchiveProgram
{
	LARGE_INTEGER lnCurrentFileWritePtr;

	BOOL fEnabled;
	BOOL fAudioFiles;
	BOOL fNoDelete;
	BOOL fUserDataArmed;
	BOOL fPreviouslyLocalEPG;
	BOOL fPreviouslyRemoteEPG;
	BOOL fOldArchiveEPGServer;
	BOOL fOldArchiveEPGGotChannelName;
	BOOL fXDSActive;
	volatile BOOL fRemoteEPGThreadRunning;
	volatile BOOL fNewRemoteProgramDetected;
	volatile BOOL fRemoteEPGConnecting;
	BOOL fForceNew;
	BOOL fSwitchPending;			// evPending starts with the next picture that has a PCR
	BOOL fEPGWarned;
	
	int nWriteBufferOffset[MAX_ASYNC_IO];
	BOOL fWritePending[MAX_ASYNC_IO];
	int nEPGType;
	int nSavedEPGType;				// the one of the settings: nEPGType changes while there is no EPG
	volatile LONG nStatus;
	volatile LONG nGraphBytes;
	int nGraphBytesMin, nGraphBytesMax;
	int nLastSampleGraphBytes;
	int nHistoricLastSampleGraphBytes[MAX_HISTORIC_SAMPLES];
	int nCurrentAsyncIO;
	int nVideoPID, nVideoStreamType, nVideoESFillPtr, nVideoSkip;
	BOOL fVideoPESActive;
	__int64 nPESPTS, nPESDTS;		// of the PES packet in bVideoESBuffer, -1 if there is none
	int nSubtitlePID, nSubtitlePESLength, nSubtitleESFillPtr;
	int nTemporalRererence, nPictureCodingType;
	int nGOPOutputPos;
	int nNoDataCounter;
	int nCaptionOutputPosition[MAX_CAPTION_CHANNELS];
	int nCaptionProgramBytes[MAX_CAPTION_CHANNELS];
	int nCaptionCurrentOutputFileIndex[2];
	int nPMTPackets;
	int nPMTPacketOutputCounter;
	int nPMTOutputContinuityCounter;
	int nRemoteEPGReconnectCounter;
	int nEPGHours;					// how far the local EPG reaches

	// Counters of the current file
	int nSyncLossCount, nRetuneCount;
	int nContinuityErrorCount, nTEIErrorCount;
	int nScrambledPackets, nScrambledInARow;
	int nWriteErrors;
	int nFrameCount;
	DWORD dwLastWriteError;
	DWORD dwLastOpen;
	DWORD dwSwitchPending;

	BYTE * pBlockBuffer[MAX_ASYNC_IO];

	HANDLE hOutputFile;
	HANDLE hCaptionOutputFile[MAX_CAPTION_CHANNELS];
	HANDLE hPriorOutputFile;
	HANDLE hAsyncOutputFile[MAX_ASYNC_IO];

	double dCurrentFileWritten;
	double dAllBytesWritten;
	double dGraphBytesTotal;
	double dGraphBytesTotalCount;

	SYSTEMTIME stCurrentFileRun;
	SYSTEMTIME stCurrentStart, stCurrentDuration;
	SYSTEMTIME stNextStart, stNextDuration;
	SYSTEMTIME stActualStart;

	char szChannelName[64];
	char szOutputLocation[MAX_PATH];
	char szOutputFileName[MAX_PATH];
	char szPriorFileName[MAX_PATH];		// without the folder
	char szRemoteEPGServer[256];
	char szCurrentProgram[1024];
	char szCurrentDescription[4096];
	char szCurrentRating[64];
	char szNextProgram[1024];			// from the EPG server
	char szNextDescription[4096];
	char szCaptionOutputFilename[MAX_CAPTION_CHANNELS][MAX_PATH];
	ARCHIVEEVENT evPending;
	ARCHIVEMD5 md5;
	
	BYTE pat[188];
	BYTE pmt[20 * 188];

	OVERLAPPED overlappedWrites[MAX_ASYNC_IO];
	CRITICAL_SECTION csThumbnailList;
	PTHUMBNAILLIST tl;					// MAX_THUMBNAILS of them
	ARCHIVEGOPBUFFER gopbuffer[MAX_GOP_SIZE];
	CAPTIONQUEUE captions;					// of H.264 and H.265
	SOCKET EPGSocket;

	int nAudio;
	ARCHIVEAUDIO audio[MAX_ARCHIVE_AUDIO];

	BYTE bVideoESBuffer[ES_BUFFER_SIZE];
	BYTE bSubtitleESBuffer[ES_BUFFER_SIZE];

} ARCHIVEPROGRAM, *PARCHIVEPROGRAM;

typedef struct _tagArchive
{
	int nListSelectedProgram;
	int nListSelectedPMT;
	int nBlockSize;
	int nMaxIOsPending;
	int nCurrentThumbnailDisplay;
	int nThumbnailES;
	int nThumbnailCounter;
	int nErrorBeep, nErrorPMTIndex;
	int nAutoRemoveSizeGB;
	int nAutoRemoveMaxRate;				// Mbps, 0 is unlimited
	int nWarningGB, nErrorGB;
	int nAutoRemoveOldFiles;			// 1 deletes, 2 moves
	int nEmailLimitCount, nEmails, nEmailHour;
	int nEPGWarningHours;
	int nSeconds;
	int nSeriousErrorCounter;

	volatile LONG lThreads;				// threads that use this structure

	volatile BOOL fReadyForData;
	volatile BOOL fForceNew;
	BOOL fNeedNewThumbnail;
	volatile BOOL fTerminateBeepThread;
	volatile BOOL fTerminateGraphThread;
	volatile BOOL fStopRemoval;
	volatile BOOL fDisableCopyDelete;
	BOOL fMoveSpaceWarned;
	BOOL fHideMain, fMainHidden;

	// Settings
	BOOL fSilent;
	BOOL fAutoRestart;
	BOOL fLocalTime;
	BOOL fFilterPIDs;
	BOOL fNoCaptions;
	BOOL fShutdown;
	BOOL fEnsurePCRStart;
	BOOL fHideTSReader;
	BOOL fDirtyShutdown;
	BOOL fEmailLimit;
	BOOL fNonOverlapped;
	BOOL fEPGWarning;
	BOOL fLowRateUIUpdates;
	BOOL fDontSaveThumbnails;
	BOOL fLogEnabled;
	BOOL fDontPromptTerminate;
	char szAutoRemoveLocation[MAX_PATH];
	char szAlarmSoundFilename[MAX_PATH];
	char szLogFolder[MAX_PATH];
	char szSource[256];					// free texts for the XML files
	char szLocation[256];

	HWND hWndStatus;
	HFONT hSmallTextFont;
	HFONT hSmallTextFontBold;
	HBRUSH hGreenBrush;
	HBRUSH hRedBrush;
	HPEN hGreenPen;
	HPEN hYellowPen;
	HICON hStatusIcon[3];

	CRITICAL_SECTION csEventList;

	SYSTEMTIME stTimeCheck;
	SYSTEMTIME stTotalRun;

	PARCHIVEPROGRAM ap[MAX_PAT_ENTRIES];

	EVENTLIST eventlist[MAX_EVENTS];

	char szHostName[MAX_PATH];

	BYTE nArchivePIDs[8192][MAX_ARCHIVE_PID_STREAMS];
	BYTE bActiveDrive[26];
	volatile BYTE bFileRemovalActive[26];
	
	double dDriveFreeSpace[26];
	double dMoveFreeSpace;

} ARCHIVE, *PARCHIVE;

extern PARCHIVE archive;

// For the programs of the PAT and for those that are recorded
#define FOR_EACH_PROGRAM(n) \
	for (n = 0; n < MAX_PAT_ENTRIES && v->pat.pmt[n].nPMTPID != 0; n++) \
		if (v->pat.pmt[n].nProgramNumber != 0 && archive->ap[n] != NULL)
#define FOR_EACH_RECORDED(n) \
	for (n = 0; n < MAX_PAT_ENTRIES && v->pat.pmt[n].nPMTPID != 0; n++) \
		if (Archive_IsProgram(n))

#define SET_STATUS(ap, bits) InterlockedOr(&(ap)->nStatus, bits)
#define CLEAR_STATUS(ap, bits) InterlockedAnd(&(ap)->nStatus, ~(bits))

// archive.c
int GetProgramCCorTEICount(int nPMTIndex, BOOL fReturnCCCount);
BOOL LoadArchiveSettings();				// FALSE if there weren't any
void SaveArchiveSettings();
void SaveArchiveSetting(char * szName, BOOL fValue);
void RemoveATSCRatingFromProgram(char * szProgramName, char * szRating);
BOOL OpenRemoteEPGConnection(int nPMTIndex);
void WriteUserData(int nPMTIndex, BYTE * pUserData, int nLength);
void WriteArchivePATandPMT(int nPMTIndex, BOOL fWholePMT);
void Archive_FlushGOP(int nPMTIndex);

// archive_257.c. "nPMTIndex" is a program that is being recorded
BOOL Archive_IsProgram(int nPMTIndex);	// it exists and is recorded
BOOL Archive_Enter();					// for other threads: FALSE if nothing is recorded, else Archive_Leave() has to follow
void Archive_Leave();
void Archive_WaitForUsers();
BOOL Archive_StartThread(LPTHREAD_START_ROUTINE pFunction, LPVOID lpv);
void Archive_AddBackslash(char * szFolder);
void Archive_ChannelName(int nPMTIndex, char * szOutput);	// 64 characters, the program number if it has none

void ArchiveEventListWrite(int nIcon, char * szShortStatus, char * szLongStatus);
void Archive_EventF(int nIcon, char * szFormat, ...);

void Archive_SwitchFile(int nPMTIndex, PARCHIVEEVENT pEvent);	// also starts the first one
void Archive_RequestSwitch(int nPMTIndex, PARCHIVEEVENT pEvent);	// waits for a PCR if that is set
void Archive_GetRemoteEvent(PARCHIVEPROGRAM ap, PARCHIVEEVENT pEvent);
void Archive_CompleteLastFile(int nPMTIndex);
BOOL Archive_IsStartPacket(int nPMTIndex, BYTE * pPacket, int nPID);
void Archive_SwitchPending(int nPMTIndex);
void Archive_StartTimedEvent(int nPMTIndex, PARCHIVEEVENT pEvent);
void WriteArchiveBlockBuffer(int nPMTIndex, BYTE * pData, int nLength);
void CheckOutstandingFileCloses();
void CheckEPG();
void Archive_SetupAudio(int nPMTIndex);
void Archive_AudioPacket(int nPMTIndex, BYTE * pPacket, int nPID);
void Archive_PictureCaptions(int nPMTIndex, BYTE * pES, int nLength, __int64 nPTS, __int64 nDTS);
void Archive_FlushPictures(int nPMTIndex);
void Archive_FilterPIDs(BOOL fAll);
BOOL Archive_CanFilterPIDs();
void Archive_Consolidate(HWND hDlg);

BOOL Archive_LoadXML(char * szXMLFile, PARCHIVEDPROGRAMS pRecording);	// FALSE if tags are missing. Free it anyway
void Archive_FreeXML(PARCHIVEDPROGRAMS pRecording);
BOOL Archive_DeleteRecording(PARCHIVEDPROGRAMS pRecording);
BOOL Archive_ConfirmDeletion(HWND hWnd, char * szName);

BOOL CALLBACK ArchiveRunDialogProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

#endif
#endif
