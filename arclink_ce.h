// arclink_ce.h - other tuners for "Blindscan the Belt" (TSReader CE)
//
// A program can only have one source, so each of the other tuners of the dish gets a TSReader of its own, without a window, with the
// profile of that tuner. It gets its jobs through a pipe and sends back what it finds: the same program at both ends, so these are
// just structures. When one end disappears the pipe tells the other one. A tuner that is alone stops the motor and ends
#ifndef ARCLINK_CE_H
#define ARCLINK_CE_H

#include "arcscan_ce.h"

typedef struct tagARCSETUP				// at the start
{
	char szOwner[MAX_PATH];				// the profile of the window: its list of ignored transponders is used
	int nFrom, nTo;						// MHz, 0: whatever fits
	BOOL fMotor;						// has to move the dish
	int nSatellites;
} ARCSETUP;

#define ARC_JOB_MOVE 1
#define ARC_JOB_PEAK 2					// after ARC_JOB_MOVE
#define ARC_JOB_SEARCH 3

typedef struct tagARCJOB
{
	int nKind;							// ARC_JOB_
	int nSatellite, nOrbital, nPosition;
	int nPolarity;						// SCAN_
	DWORD dwTime;						// ms, until the dish is there
} ARCJOB;

typedef struct tagARCDONE
{
	char szError[200], szPeak[96];		// empty: none
	int nSkipped;						// ignored ones
} ARCDONE;

typedef struct tagARCSTATUS
{
	char szText[160];
	int nPercent;
	BOOL fMoving;
} ARCSTATUS;

// ---- For the program with the window. nTuner: 1 to ARC_MAX_TUNERS - 1 ----

#define ARC_LINK_NONE 0
#define ARC_LINK_STARTING 1
#define ARC_LINK_READY 2
#define ARC_LINK_WORKING 3
#define ARC_LINK_FAILED 4				// also when it has disappeared

// Thread of the scan
BOOL ArcLink_Start(int nTuner, int nRun, const char * szProfile, const ARCSETUP * pSetup, char * szError, int nSize);	// goes on in the background
void ArcLink_Do(int nTuner, const ARCJOB * p);
void ArcLink_End(int nTuner);				// gives the tuner back, but the pictures are still decoded
// Any thread
int ArcLink_GetState(int nTuner, ARCDONE * pDone);	// pDone or NULL: of the last job, or why it has failed
BOOL ArcLink_GetStatus(int nTuner, ARCSTATUS * p);	// FALSE: it isn't working
void ArcLink_DishIsThere(int nTuner);
BOOL ArcLink_HasTuner(const char * szProfile);	// one that was started here still has it. Later it only decodes pictures
void ArcLink_Close();						// ends all at once

// Tunes the TSReader with this profile, and starts it if there's none. Thread of the window. SCAN_
int ArcLink_Tune(const char * szProfile, const SCANITEM * p, BOOL fForce);
LRESULT ArcLink_CopyData(COPYDATASTRUCT * p);	// WM_COPYDATA, from ArcLink_Tune() of another program

// ---- For the program that was started ----

void ArcLink_Check(char * szCommandLine);	// at the start, removes what is for this file
BOOL ArcLink_IsTuner();					// there's no window, and nobody to answer questions
BOOL ArcLink_IsWindow();				// started by ArcLink_Tune()
void ArcLink_PrepareSettings();			// they have been loaded
void ArcLink_StartThreads();			// before the source is opened
void ArcLink_SourceIsLoaded();			// the main window exists, before its first tuning
void ArcLink_Fail(const char * szText);	// tells it and ends the program
void ArcLink_Ready();					// thread of the scan
BOOL ArcLink_GetJob(ARCJOB * p);
void ArcLink_JobDone(const ARCDONE * p);
void ArcLink_SendItem(const ARCITEM * p);
void ArcLink_SendPicture(const ARCITEM * p, int nPicture, const BYTE * pRGB, int nWidth, int nHeight);

#endif
