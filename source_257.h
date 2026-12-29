// source_257.h - functions of the source modules ported from TSReader 2.8.57
#ifndef SOURCE_257_H
#define SOURCE_257_H

void Source_CheckObsolete(HWND hWnd);			// clears the source name if it has been replaced
int Source_CantBeLoaded(HWND hWnd);				// IDOK or IDCANCEL
void Source_Loaded();
FARPROC Source_GetInit();						// picks the right one of several cards, see devicepick_ce.c
FARPROC Source_GetDeInit();						// doesn't wait until the threads of the module wake up
void Source_Free();
void Source_ProtectFunctions();
void Source_Suspend(BOOL fSuspend);				// the module isn't asked for the signal etc.
void Source_SetTuning(BOOL fNewTuning);
BOOL Source_IsOpening();						// before the end of tuning
void Source_SetRestarting(BOOL fNewRestarting);
BOOL Source_IsBusy();							// it's being closed, opened or tuned
void Source_SetClosed(BOOL fNewClosed);			// after DeInit() and Init()
BOOL Source_IsClosed();
BOOL Source_CloseLater(HWND hWnd);				// TRUE: a restart is going on, WM_CLOSE comes again after it
void Source_ReadSignal();						// SNR and modulation, see signal_ce.c
void Source_ForgetSignal();						// before Stop() without Source_Suspend()
BOOL Source_WaitForTuning(DWORD dwTimeout);		// FALSE: still tuning
void Source_GetMiscString(char * szString);
#define TUNE_FAILED 0							// the source can't be tuned, the user has seen why
#define TUNE_LOCKED 1
#define TUNE_NOT_LOCKED 2						// tuned, but the signal is too weak or missing. The source can be started
int TuneSource(HWND hWnd);						// TSReader_Tune() of the module
char * Source_GetError();						// of the last tuning, "" if there was none
int Source_TuneQuietly(char * szError, int nErrorSize);	// the same without messages and in any thread. The text goes with TUNE_FAILED
void Source_DisplayMultipleDevices(HWND hDlg, char * szModule);
int Source_GenerateCAMessage(BYTE * pBuffer, int nBufferLength, int nPMTIndex);	// 0: too long

#endif
