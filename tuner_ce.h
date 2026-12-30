// tuner_ce.h - what the tuner itself tells: level, SNR, lock and modulation, and its blindscan
#ifndef TUNER_CE_H
#define TUNER_CE_H

typedef struct tagTUNERSIGNAL
{
	BOOL fLevel;					// nRF, dSNR and dBER are known
	BOOL fLock;						// s.fLocked, s.nQuality and s.nStrength are known
	BOOL fRough;					// nRF and dSNR come from the percentages: whole dB, nRF in steps of up to 5, no dBER
	SOURCESIGNAL s;					// the type is 0 without a lock
} TUNERSIGNAL;

// Called by source_257.c instead of CoCreateInstance() by the source module
HRESULT WINAPI Tuner_CoCreateInstance(REFCLSID rclsid, LPUNKNOWN pUnkOuter, DWORD dwClsContext, REFIID riid, LPVOID * ppv);
void Tuner_ForgetGraph();						// before the source module closes its filter graph

// The rest asks the driver, which can take seconds: not in the thread of the window. Only one thread at a time, and only
// while the source is open
BOOL Tuner_MayTell();							// FALSE: this source module isn't one of those that can be asked. This one is quick
BOOL Tuner_Open();								// FALSE: not found (yet)
void Tuner_Close();
void Tuner_Abandon();							// a thread hangs in the driver, what it uses has to stay
// *p: what is known from the last time. fType: ask for the modulation again. hStop: ends early when it's set, or NULL
BOOL Tuner_Read(TUNERSIGNAL * p, BOOL fType, HANDLE hStop);
void Tuner_SetModule();							// when a source module has been loaded
BOOL Tuner_IsStreamReader();
BOOL Tuner_IsTBSModule();
#define STREAMREADER_ASK 0						// or another source module
#define STREAMREADER_6904SE 1					// neither StreamReader.dll nor its module may be asked for the signal
#define STREAMREADER_UNKNOWN 2					// nor here, it may be one
void Tuner_CheckStreamReader();					// when the source is open
int Tuner_StreamReaderDevice();
// For tuners that don't tell the type. The SNR of a rough signal is only known after that
void Tuner_SetType(TUNERSIGNAL * p, int nStandard, int nModulation, int nCodeRate);
// The type by the bits per symbol of the transport stream. Only the standard if more than one fits. FALSE: not even that
BOOL Tuner_FindType(double dBitsPerSymbol, int * pnStandard, int * pnModulation, int * pnCodeRate);

// Blindscan. The tuner has to be tuned first, for the power of the LNB and the switch. No other questions until it's done
BOOL Tuner_CanScan();
int Tuner_ScanRest();				// ms until the next one may start, after one that has been stopped
BOOL Tuner_ScanStart(int nVoltage, BOOL f22KHz, DWORD dwStart, DWORD dwStop);	// kHz after the LNB
int Tuner_ScanGet(PSOURCECARRIER pCarriers, int nMaximum, BOOL * pfDone);		// all that has been found, -1: error
void Tuner_ScanStop();							// has to be called at the end too

// The same much faster, without the search of the driver: with the receiver chip itself, see fastscan_ce.h. Only for the cards
// where that is known to work. In between nothing else may tune, and afterwards the source has to be tuned again for that.
// *pfStop: ends everything early
// Only one search at a time on a card with several tuners, also of another TSReader. FALSE: it's still another one's turn
BOOL Tuner_BeginSearch(DWORD dwWait);
void Tuner_EndSearch();					// same thread
BOOL Tuner_FastOpen(DWORD dwFrequency, DWORD dwSymbolRate, volatile BOOL * pfStop);	// what it's tuned to: kHz after the LNB, symbols/s. FALSE: not here
int Tuner_FastSearch(DWORD dwStart, DWORD dwStop, void (* Found)(PSOURCECARRIER pCarrier, double dDone));	// the number, -1: error. pCarrier NULL: only the part that is done
BOOL Tuner_FastLock(PSOURCECARRIER pCarrier, DWORD dwTime);		// tunes to one of them, and the transport stream comes as usual
BOOL Tuner_FastIsWeak();				// after Tuner_FastLock() with a 6904SE: there is a signal, but most of the packets are lost
BOOL Tuner_FastTooWeak();
void Tuner_FastClose();

BOOL Tuner_KnowsSNR(const TUNERSIGNAL * p);
char * Tuner_FormatNumber(double d, BOOL fRough, char * szOutput);		// 18.2 or ~18
double Tuner_GetMargin(double dSNR, double dMinimum, BOOL fRough);		// with a lock. As exact as the SNR

// Text for these numbers. Both return FALSE and leave it alone if the standard isn't known
BOOL Tuner_FormatType(int nStandard, int nModulation, int nCodeRate, char * szOutput);	// DVB-S2 8PSK 5/6
BOOL Tuner_GetMinimum(int nStandard, int nModulation, int nCodeRate, double * pdSNR);	// dB, rounded to 0.1

#endif
