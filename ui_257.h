// ui_257.h - interface and playback features ported from TSReader 2.8.57
#ifndef UI_257_H
#define UI_257_H

#define PROFILE_NO_COMMAND_LINE 2		// returned by ShowProfileBrowser

// Main window messages
#define WM_RECORDING_ERROR (WM_USER + 17)

// Parser options, find, muxes
void ParserOptions(HWND hWnd);
void FindInTables(HWND hWnd, BOOL fNext);
void StepMux(HWND hWnd, int nStep);		// 1 next, -1 previous

// Profile files
void ExportProfiles(HWND hWnd);
BOOL ImportProfiles(HWND hWnd);
int RemovableDrive_Start(char * szCommandLine);	// -g switch: 0 not used, 1 profiles loaded, -1 exit
void RemovableDrive_Stop();

// Warnings
BOOL CheckAdministratorMode(HWND hWnd);			// FALSE: don't start the source
void CheckThumbnailThreads(HWND hWnd);
BOOL WriteRecordFile(HANDLE hFile, void * pData, DWORD dwLength, DWORD * pdwWritten);
BOOL WriteRecordData(HANDLE hFile, void * pData, DWORD dwLength, DWORD * pdwWritten);	// as it is, also in an ALP file
void RecordingError(HWND hWnd);

// EPG grid
#define EPG_TIME_PC 0
#define EPG_TIME_TDT 1
#define EPG_TIME_TOT 2
int EPGGrid_GetTime(SYSTEMTIME * pst);			// UTC. Returns the source it came from
BOOL EPGGrid_TimeSourceDialog(HWND hWnd);

// Playback. The players read the stream from TSReader_VLC.dll
#define IS_HTTP_PLAYER(n) ((n) == STREAM_TO_VLC || (n) == STREAM_TO_FFPLAY || (n) == STREAM_TO_POTPLAYER)
#define PLAYER_VLC 1
#define PLAYER_POTPLAYER 2
#define PLAYER_FFPLAY 3
void PlaybackSettings_Init(HWND hDlg);
BOOL PlaybackSettings_Command(HWND hDlg, int nID);	// TRUE if it was one of ours
void PlaybackSettings_Save(HWND hDlg);
void FindVLC(char * szPath);
BOOL CheckPlayerLocation(HWND hWnd, int nPlayer);	// asks for it when it isn't set
int GetDefaultPlayerCommand();						// menu command for a double click on a thumbnail
void StartPlayer(char * szCommand);
void StopPlayer();
void BuildPlayerCommand(char * szCommand, int nSize, char * szEXE, char * szArguments);
void LiveMosaic(HWND hWnd);

#endif UI_257_H
