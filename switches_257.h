// switches_257.h - command line switches ported from TSReader 2.8.57
#ifndef SWITCHES_257_H
#define SWITCHES_257_H

#define DEFAULT_PMT_TIMEOUT 25000
#define DEFAULT_PCR_LIMIT 0.04
#define MAX_SWITCH_SCRIPTS 16

// What the switches ask for and isn't a setting
typedef struct _tagSwitches257
{
	int nPATPID, nSDTPID;					// -G, --G
	BOOL fIgnoreScrambling;					// --a
	DWORD dwPMTTimeout;						// --T, ms
	double dPCRLimit;						// --P, seconds
	BOOL fMainWindow;						// --p
	int nMainX, nMainY, nMainW, nMainH;
	int nMonitorX, nMonitorY;				// --N
	BOOL fNoMonitorLog;						// --n
	BOOL fMonitorOnly;						// -N-
	BOOL fMinimizeMonitor;					// Stream Monitor started by -N together with -M
	BOOL fStartHidden;						// -Mh
	BOOL fArchiveHidesMain;					// -nH
	BOOL fExportDelayFixed;					// -y with a negative time
	BOOL fControlServerDebug;				// -6
	BOOL fEmbedded, fEmbeddedHidden;		// -7
	HWND hWndEmbedder;
	int nEmbedderValue;
	BOOL fLogTSBitCounter;					// -8
	char szForwardAddress[32];				// -f +
	int nTimingProgram;						// --v
	char szTimingFile[MAX_PATH];
	BOOL fCaptions, fCaptionLog;			// -j
	int nCaptionProgram, nCaptionOptions;
	char szCaptionFile[MAX_PATH];
	char szScript[MAX_PATH];				// -F
	BOOL fScriptList;
	int nScriptReload;						// seconds, 0 runs it once
	int nScriptCountdown;
	volatile LONG lScriptRunning;
	volatile BOOL fPMTComplete;
} SWITCHES257;
extern SWITCHES257 sw;

void Switches_Init();
int Switches_Parse(char ** pszCmdLine);		// 0 it isn't one of these, 1 done, -1 wrong (a message was shown)
BOOL Switches_NextArgument(char ** pszCmdLine, char * szOut, int nSize);
int Switches_LoadPIDFile(char * szFile, int * nPIDs, int nMaximum);
void Switches_PMTComplete();				// from the parser thread
void Switches_Timer(HWND hWnd);				// each second, from the main thread
void Switches_ScriptDone();
void Switches_CaptionWindow();				// the caption decoder started
void Switches_MonitorClosed();
void Switches_Exit();
void Switches_ExportThumbnail(HANDLE hFile, int nPMTIndex, int nESIndex);

#endif SWITCHES_257_H
