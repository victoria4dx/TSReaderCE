// cs_257.h - Control Server commands ported from TSReader 2.8.57
#ifndef CS_257_H
#define CS_257_H

int SendControlResponse(char * szMessage, int nLength);		// ControlServer.c
void Reply(char * sz);
void CS__NewConnection();
void CS__CommandDone();
void CS__Script(char * szParameters);
BOOL CS__Password(char * szParameters);
void CS__Menu(char * szParameters);
void CS__TimeSync(char * szParameters);
void CS__StallNoData(int nTimeout);
void CS__SendExportFile(char * szFilename);
void CS__InfoVideo();
void CS__Caption(char * szParameters);
void CS__Forward(char * szParameters);
void CS__UDPForward(char * szParameters);
void CS__StreamMonitor(char * szParameters);
void CS__Timing(char * szParameters);
BOOL CS__GraphCommand(char * szCommand, char * szArgument);
char * CS__LogTSBitCounter(char * szArgument);
void FormatRecordingTime(char * szOutput);
BOOL IsProgramScrambled(int nPMTIndex);
BOOL RunControlServerScript(char * szFilename);
void SelectControlServerScript(HWND hWnd);
void GetControlServerState(char * szState);		// up to 63 characters
BOOL CALLBACK ControlServerFailedDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam);

// ControlServer.c
#define WM_CONTROL_TUNE (WM_USER + 20)			// to the main window, returns CONTROL_TUNE_... or 0 without the window
#define CONTROL_TUNE_OK 1
#define CONTROL_TUNE_PARAMETERS 2
#define CONTROL_TUNE_BUSY 3
#define CONTROL_TUNE_WAIT 60000					// ms
int CS_Restart(char * szParameters);

// archive.c
void SendArchiveStatus();
void SendArchiveSpace();
void SendArchiveEPG();

// CCDecoder.c
BOOL CaptionLogStart(char * szFilename);
void CaptionLogStop();

#endif // CS_257_H
