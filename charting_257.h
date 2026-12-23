// charting_257.h - charts and logs ported from TSReader 2.8.57
#ifndef CHARTING_257_H
#define CHARTING_257_H

#define WM_SAVE_GRAPH_PNG (WM_USER + 15)		// lParam is a GRAPHPNG

typedef struct _tagGraphPNG
{
	char szFile[MAX_PATH];						// in: the name asked for
	int nFiles;									// out: files written
	char szFiles[REAL_MAX_CHARTS][MAX_PATH];
} GRAPHPNG, *PGRAPHPNG;

void Charts257_Init();

// Called on the parser thread for every 188 byte packet
void Charts257_Packet(int nPID, BYTE * pPacket);

// Charts
int Charts_Count();
BOOL Charts_SavePNG(PGRAPHPNG pPNG);
void Charts_SavePNGDialog(HWND hWnd);
void Charts_CloseAll();
void Charts_SetType(int nChartIndex, WORD wMenuID);
void Charts_GetPosition(int nChartIndex, int * pnX, int * pnY, int * pnW, int * pnH, BOOL * pfMaximized);
void Charts_SavePosition(int nChartIndex, HWND hWnd);
void Charts_SaveSettings(HKEY hKey);
void Charts_LoadSettings(HKEY hKey);
BOOL Charts_ApplyColors(int nChartIndex);		// FALSE if this type of chart was not customized
void Charts_SaveColors(int nChartIndex);
void Charts_ForgetColors();
LRESULT FAR PASCAL MuxLastSecondChartWindowProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);
void AddMuxLastSecondData(double dBitsPerSecond);
void TimingChart_Show(HWND hWnd, WORD wMenuID);

// Video/audio timing log
#define TIMING_OK 0
#define TIMING_NO_STREAMS 1
#define TIMING_FILE_ERROR 2
void TimingLog_Toggle(HWND hWnd);
int TimingLog_Start(char * szFile);				// NULL sends it over the control server connection
void TimingLog_Stop();
BOOL TimingLog_Active();
BOOL TimingChart_Active();
void TimingLog_ConnectionClosed();

// Continuity/TEI errors
void ErrorLog_Toggle(HWND hWnd);
void ErrorLog_TEI(int nPID);
void ErrorLog_Continuity(int nPID, int nExpected, int nReceived);
void FormatErrorCount(char * szOutput, int nCount);

// TSBitCounter
void BitCounter_Toggle(HWND hWnd);
BOOL BitCounter_Active();
BOOL CALLBACK TSBitCounterDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam);

BOOL CALLBACK MissingPIDsDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam);
void PIDGraphic_Show(HWND hWnd);

#endif // CHARTING_257_H
