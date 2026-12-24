// source_257.h - functions of the source modules ported from TSReader 2.8.57
#ifndef SOURCE_257_H
#define SOURCE_257_H

void Source_CheckObsolete(HWND hWnd);			// clears the source name if it has been replaced
int Source_CantBeLoaded(HWND hWnd);				// IDOK or IDCANCEL
void Source_Loaded();
void Source_Free();
void Source_ProtectFunctions();
void Source_Suspend(BOOL fSuspend);				// the module isn't asked for the signal etc.
void Source_SetTuning(BOOL fNewTuning);
BOOL Source_IsOpening();						// before the end of tuning
void Source_ReadSignal();						// SNR and modulation, see signal_ce.c
void Source_ForgetSignal();						// before Stop() without Source_Suspend()
BOOL Source_WaitForTuning(DWORD dwTimeout);		// FALSE: still tuning
void Source_GetMiscString(char * szString);
BOOL TuneSource(HWND hWnd);						// TSReader_Tune() of the module, TRUE when locked
void Source_DisplayMultipleDevices(HWND hDlg, char * szModule);
int Source_GenerateCAMessage(BYTE * pBuffer, int nBufferLength, int nPMTIndex);	// 0: too long

#endif
