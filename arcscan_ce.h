// arcscan_ce.h - "Blindscan the Belt": moves the dish from satellite to satellite, scans each one and takes a picture of what isn't
// scrambled, to find occasional feeds (TSReader CE)
//
// The thread of the blindscan does the work, see BlindScan_StartArc(). arcwindow_ce.c is the window, arcpicture_ce.c takes the pictures.
// Several tuners can work together when each polarity or band of the dish has one of its own: one of them moves the dish, all of them scan
// their part at the same time, and the dish waits for the last one. Tuner 0 is the one of this program, arclink_ce.c starts the others
#ifndef ARCSCAN_CE_H
#define ARCSCAN_CE_H

#include "blindscan_ce.h"

#define ARC_PICTURE_WIDTH 320			// at most, with the shape of the video
#define ARC_PICTURE_HEIGHT 180
#define ARC_MAX_PICTURES 64				// of a transponder

#define ARC_MAX_TUNERS 8				// of a dish, with the one of this program
#define SCAN_NONE 3						// a polarity: this tuner doesn't scan, it only moves the dish

#define ARC_PICTURE_WAITING 0
#define ARC_PICTURE_THERE 1
#define ARC_PICTURE_NONE 2				// couldn't be decoded

typedef struct tagARCPICTURE
{
	int nPID, nProgram;
	int nState;							// ARC_PICTURE_
	int nWidth, nHeight;
	BYTE * pRGB;						// LocalFree()
	char szName[128];					// of the service, UTF-8
	int nImage;							// for the window, -1: none yet
} ARCPICTURE;

typedef struct tagARCITEM				// a transponder
{
	int nSatellite, nTuner, nScanItem;	// the number in the list of the blindscan of that tuner
	SCANITEM item;
	BOOL fHidden;						// is on the list of the ignored ones since
	int nGrab;							// another number when it has been received again
	int nPictures;
	ARCPICTURE picture[ARC_MAX_PICTURES];
	int nVersion;
	HTREEITEM hItem;					// these two for the window
	int nShown;
} ARCITEM;

#define ARC_WAITING 0
#define ARC_RUNNING 1
#define ARC_DONE 2
#define ARC_STOPPED 3					// not or only partly
#define ARC_FAILED 4

typedef struct tagARCSATELLITE
{
	int nOrbital, nPosition;			// as in SATPOSITION
	char szName[128];
	int nState;							// ARC_
	int nSkipped;						// ignored ones that weren't tuned
	char szPeak[96], szError[300];		// empty: nothing to tell. An error doesn't mean ARC_FAILED: another tuner may be fine
	int nVersion;
	HTREEITEM hItem;					// these two for the window
	int nShown;
} ARCSATELLITE;

typedef struct tagARCSTATE
{
	int nVersion;						// another one when anything below has changed
	int nRun;							// another one when the lists have been started again
	int nSatellites, nCurrent;
	ARCSATELLITE * pSatellites;
	int nItems;
	ARCITEM ** ppItems;
	BOOL fMoving;						// the dish is on its way
} ARCSTATE;

#define ARC_SKIP_SIZE 2048				// characters

typedef struct tagARCTUNER				// another tuner of the dish
{
	char szProfile[MAX_PATH];			// empty: the default one
	int nPolarity, nFrom, nTo;
	char szSkip[ARC_SKIP_SIZE];			// satellites that it doesn't scan, as in szSatellites
} ARCTUNER;

typedef struct tagARCSETTINGS			// of the profile
{
	int nFrom, nTo, nPolarity;			// 0 and -1: not set yet
	BOOL fPeak;
	int nSpeed;							// of the dish in tenths of a degree per second
	BOOL fSatellites;					// szSatellites has been saved
	char szSatellites[4096];			// the ones that are wanted, as in the names of the satellite lists: 3020,2630
	int nWindow[4];						// x, y, width, height
	int nTuners;						// others: tuner[0] has the number 1
	ARCTUNER tuner[ARC_MAX_TUNERS - 1];
	int nMotor;							// the number of the tuner that moves the dish
	char szSkip[ARC_SKIP_SIZE];			// for the tuner of this program
} ARCSETTINGS;

typedef struct tagARCPROFILE			// what belongs to a profile
{
	char szName[MAX_PATH], szModule[MAX_PATH];	// the module without its folder
	int nIndex, nPolarity, nLNBFrequency;
} ARCPROFILE;

typedef struct tagARCIGNORED
{
	int nOrbital, nFrequency, nPolarity;	// kHz
	int nSymbolRate;					// thousands per second
	char szName[128];					// what it was, UTF-8
} ARCIGNORED;

// Thread of the window
void ArcScan_GetSettings(ARCSETTINGS * p);
void ArcScan_SaveSettings(const ARCSETTINGS * p);
BOOL ArcScan_IsWanted(const ARCSETTINGS * p, int nOrbital);	// is checked
BOOL ArcScan_IsSkipped(const ARCSETTINGS * p, int nTuner, int nOrbital);	// this tuner doesn't scan this satellite. 0 is the one of this program
void ArcScan_SetSkipped(ARCSETTINGS * p, int nTuner, int nOrbital, BOOL f);
BOOL ArcScan_HasTuner(const ARCSETTINGS * p, int nOrbital);	// at least one of them scans it
ARCSATELLITE * ArcScan_GetSatellites(const ARCSETTINGS * p, int * pnCount);	// with a stored position, from east to west. free()
BOOL ArcScan_GetProfile(const char * szProfile, ARCPROFILE * p);
ARCPROFILE * ArcScan_ListProfiles(int * pnCount);	// free()
BOOL ArcScan_IsSupported();				// also with a motor at another tuner
int ArcScan_Start(const ARCSATELLITE * pSatellites, int nCount, const ARCSETTINGS * pSettings, BOOL fForce);	// SCAN_
int ArcScan_StartSaved(BOOL fForce);		// with the settings and satellites of the profile, for the app. SCAN_ or ARC_NOTHING_CHOSEN
#define ARC_NOTHING_CHOSEN 101
#define ARC_TUNE_OTHER 100				// the dish is there, it's up to ArcLink_Tune()
int ArcScan_Tune(int nItem, BOOL fForce);	// moves the dish there first, if it isn't there. SCAN_ or ARC_TUNE_OTHER
int ArcScan_TakeOther();					// -1, or an item for ArcLink_Tune(): the dish has got there now
const char * ArcScan_GetProfileOf(int nTuner);	// of the last run, from 1
int ArcScan_GetWay(int nItem);				// seconds until the dish is there, 0: it is
void ArcScan_DishIsThere();					// ends the time it has to get there
BOOL ArcScan_IsRunning();
void ArcScan_GetStatus(char * szText, int nSize, int * pnPercent);
int ArcScan_GetWaiting();					// pictures that aren't decoded yet
BOOL ArcScan_IsMoving();
void ArcScan_Ended();						// the source has been given back
void ArcScan_DishUnknown();					// the tuner has been closed, another program may move it

ARCSTATE * ArcScan_Lock();				// any thread. The state doesn't change until ArcScan_Unlock(), be quick
void ArcScan_Unlock();

// The transponders that are ignored, for this profile
ARCIGNORED * ArcScan_GetIgnored(int * pnCount);	// free()
void ArcScan_Ignore(int nItem);
void ArcScan_DontIgnore(const ARCIGNORED * p);

// Called by the blindscan, in its thread
char * ArcScan_Run();						// NULL, or the text of an error
void ArcScan_GetResult(char * szText, int nSize, char * szError);
BOOL ArcScan_IsIgnored(const SCANITEM * p);
void ArcScan_Grab(SCANITEM * p);			// it's locked and its services are known: collects video for the pictures
void ArcScan_ItemDone(int nItem, SCANITEM * p);

// Called by arclink_ce.c, any thread: what another tuner has found. pRGB: from LocalAlloc(), or NULL
void ArcScan_TakeItem(int nRun, int nTuner, const ARCITEM * p, const PSISERVICE * pServices, int nServices);
void ArcScan_TakePicture(int nRun, int nTuner, int nSatellite, int nScanItem, int nGrab, int nPicture, BYTE * pRGB, int nWidth, int nHeight);
void ArcScan_TunerIsGone(int nRun, int nTuner);
struct tagARCSETUP;
int ArcScan_StartTuner(const struct tagARCSETUP * p);	// this program is one of the others, thread of the window. SCAN_

// arcpicture_ce.c
void ArcPicture_Collect(SCANITEM * p);		// thread of the scan. Only what isn't scrambled
int ArcPicture_GetCollected(ARCPICTURE * pPictures, int nMaximum);	// describes them, in the same order as they are queued
void ArcPicture_Queue(int nRun, int nItem, int nGrab);	// decodes them in the background, and forgets them here
void ArcPicture_Forget();
int ArcPicture_GetWaiting();				// how many aren't decoded yet
void ArcPicture_Close();					// the program ends
// arcscan_ce.c gets the result. pRGB: from LocalAlloc(), or NULL
void ArcScan_PictureDone(int nRun, int nItem, int nGrab, int nPicture, BYTE * pRGB, int nWidth, int nHeight);

// arcwindow_ce.c
void ArcScan_Show(HWND hWnd);
void ArcScan_Close();
void ArcScan_SettingsChanged();				// the app has done it
void ArcScan_SaveWindow();					// what is in the window now, before the app reads the settings
int ArcScan_TuneOther(int nItem, BOOL fForce, char * szProfile);	// after ARC_TUNE_OTHER, without a question. MAX_PATH. SCAN_
void ArcScan_Tick();						// once a second, does without the window what it would do
BOOL ArcScan_DialogMessage(MSG * pMsg);

#endif
