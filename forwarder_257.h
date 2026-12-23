// forwarder_257.h - parts of Forwarder.c that the control server uses
#ifndef FORWARDER_257_H
#define FORWARDER_257_H

BOOL StartUDPForwarder(HWND hWnd);
BOOL StopUDPForwarder(HWND hWnd);
void ForwardProgramData(BYTE * pBuffer, int nLength);
BOOL ForwarderModuleStartStop(HWND hWnd, int nIndex, BOOL fInteractive);
BOOL CALLBACK FwdSettingsDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam);

HKEY Forwarder_OpenKey(BOOL * fNew);
BOOL Forwarder_SetProgram(int nProgram, char * szDestination);		// NULL stops the program. FALSE: not possible
BOOL Forwarder_Status(int nIndex, char * szText, int nSize);		// 0 to MAX_PAT_ENTRIES (the mux); FALSE: isn't forwarded

#endif FORWARDER_257_H
