// blindscan_ce.h - finds the transponders of a satellite and what they carry
//
// The driver of the tuner searches the band, then each carrier that it has found is tuned to read its SNR, services and PIDs.
// The source is taken from the program meanwhile and given back at the end: with the transponder from before, or another one
// from the list. All functions are for the thread of the main window if nothing else is said
#ifndef BLINDSCAN_CE_H
#define BLINDSCAN_CE_H

#include "psi_ce.h"

#define WM_BLINDSCAN (WM_USER + 18)		// to the main window: the thread has ended

#define SCAN_IDLE 0						// there hasn't been one
#define SCAN_SEARCH 1
#define SCAN_CHECK 2
#define SCAN_DONE 3
#define SCAN_STOPPED 4
#define SCAN_FAILED 5

#define SCAN_ITEM_FOUND 0
#define SCAN_ITEM_CHECKING 1
#define SCAN_ITEM_DONE 2

#define SCAN_VERTICAL 0					// the same numbers as v->nPolarity: also right-hand circular
#define SCAN_HORIZONTAL 1
#define SCAN_BOTH 2

typedef struct tagSCANITEM
{
	int nFrequency;						// kHz
	int nPolarity;						// SCAN_VERTICAL or SCAN_HORIZONTAL
	DWORD dwSymbolRate;					// symbols per second
	int nStandard, nModulation, nCodeRate;	// SOURCE_STANDARD_ etc., 0: not known
	int nState;							// SCAN_ITEM_
	BOOL fLocked, fLevel, fSNR;			// the last two: nRF and dSNR are known
	int nRF;							// dBm
	double dSNR;						// dB
	BOOL fRough;						// as in TUNERSIGNAL
	DWORD dwBitrate;					// of the transport stream, 0: there is none
	int nSwitchInput, nLNBFrequency, n22KHz, nVoltage;	// to tune it again
	struct { BOOL fSet; int nFrequency, nStandard; DWORD dwSymbolRate; } again;	// there was no lock, but it has been found with other numbers
	BOOL fIgnored;						// it's there, but the user doesn't want it in "Blindscan the Belt"
	PSIRESULT psi;
} SCANITEM;

typedef struct tagSCANSTATE
{
	BOOL fActive;
	int nPhase;							// SCAN_
	int nPercent;
	char szMessage[160];
	int nFrom, nTo, nPolarity;			// MHz
	int nVersion;						// another one when something in the list has changed
	int nItems;
	SCANITEM * pItems;					// in the order they were found, they keep their number
} SCANSTATE;

// Results of BlindScan_Start() and BlindScan_Tune()
#define SCAN_OK 0
#define SCAN_NOT_SUPPORTED 1			// by the tuner, or it isn't a satellite
#define SCAN_NOT_RUNNING 2				// the source isn't open
#define SCAN_BUSY 3						// tuning, or already scanning
#define SCAN_RECORDING 4				// and fForce is FALSE
#define SCAN_BAD_RANGE 5
#define SCAN_BAD_ITEM 6
#define SCAN_ERROR 7
#define SCAN_NO_POWER 8				// the LNB gets its power from somewhere else
#define SCAN_WINDOW_OPEN 9				// for example the one of the positioner
int BlindScan_Start(int nFrom, int nTo, int nPolarity, BOOL fForce);	// MHz. 0 and -1: as the last time
void BlindScan_Stop();					// goes on in the background. The transponder from before comes back
int BlindScan_Tune(int nItem, BOOL fForce);	// ends a scan first
int BlindScan_IsSupported();			// SCAN_OK, SCAN_NOT_SUPPORTED, SCAN_NOT_RUNNING or SCAN_BUSY
char * BlindScan_ErrorText(int nError);
void BlindScan_Done(WPARAM wParam);		// WM_BLINDSCAN

// Any thread. The state doesn't change between these two, be quick
SCANSTATE * BlindScan_Lock();
void BlindScan_Unlock();
BOOL BlindScan_IsActive();

// Any thread, before the source is closed for something else. Waits for the end of the scan. TRUE: the source has been opened by
// the scan but not started, and v->ss is again as it was before
BOOL BlindScan_Release();

// Tunes without a dialog, for this and the remote control. MHz and thousand symbols per second. nInput -1: the same as now
#define RETUNE_AUTO_LNB -1
void Retune_SetQuiet(BOOL fQuiet);		// for all of the following, also by the scan: the remote control doesn't want windows to wait for an answer
BOOL Retune_Again();						// restarts the source as it is. FALSE: it can only be chosen in a dialog
void Retune_First();						// before the first tuning if the dialog doesn't come up: what the settings don't contain
void Retune(int nFrequency, int nPolarity, int nSymbolRate, int nInput, int nLNBFrequency, int n22KHz, int nVoltage, int nStandard);

// For "Blindscan the Belt", see arcscan_ce.h. It runs in the thread of the scan with the tuner for itself: ArcScan_Run() is called instead
// of the search, everything is given back at the end as usual
int BlindScan_StartArc(int nFrom, int nTo, int nPolarity, BOOL fForce);	// the range isn't stored for the window
int BlindScan_TuneFound(const SCANITEM * pItem, BOOL fForce);	// one that isn't in the list any more. The dish has to be there
// These only in ArcScan_Run() and what it calls. The errors are texts, NULL: none
BOOL BlindScan_IsStopping();
void BlindScan_Wait(DWORD dwTime);		// ends early when it's stopping
void BlindScan_Clear();
char * BlindScan_TuneForMotor();		// horizontal, so that the motor gets 18 V. The next search goes on from there
char * BlindScan_SearchHere(int nPolarity, BOOL fSignalOnly);	// fills the list. fSignalOnly: SNR and level, nothing else
BOOL BlindScan_GetStrongest(SCANITEM * pItem);	// by its SNR. One with a lock, or else one that the receiver can follow at least
// fMotor: with 18 V, whatever its polarity needs. Then there's no signal of the others
char * BlindScan_TuneTo(const SCANITEM * pItem, BOOL fMotor);
BOOL BlindScan_ReadSNR(double * pdSNR, BOOL * pfRough);
int BlindScan_TakePackets(void (* Take)(BYTE * pData, int nLength));	// returns the number of bytes, 0: there are none
void BlindScan_TuneAfter(const SCANITEM * pItem);	// when everything has ended, NULL: to the transponder from before
void BlindScan_SetText(char * szText);	// for the status bar and the remote control
// Any thread
void BlindScan_ServiceName(PSISERVICE * p, char * szOutput, int nOutputSize);	// UTF-8
void BlindScan_FormatItem(SCANITEM * p, const char * szServices, char * szOutput, int nOutputSize);		// a line, szServices is what it says about them
void BlindScan_AddServices(HWND hWndTree, HTREEITEM hParent, SCANITEM * p);		// needs BlindScan_Lock() or a copy of its own
char BlindScan_PolarityLetter(int nPolarity);
void BlindScan_GetRange(int * pnFrom, int * pnTo);	// as the last time, or what fits the LNB
void BlindScan_GetRangeOfLNB(int nLNBFrequency, int * pnFrom, int * pnTo);
// Thread of the window, for arclink_ce.c
int BlindScan_CanTune(BOOL fForce);		// SCAN_
void BlindScan_TuneFirst(const SCANITEM * pItem);	// before the first tuning, instead of the dialog

// The window
void BlindScan_Show(HWND hWnd);
void BlindScan_Close();
BOOL BlindScan_DialogMessage(MSG * pMsg);	// TRUE: has been handled

#endif
