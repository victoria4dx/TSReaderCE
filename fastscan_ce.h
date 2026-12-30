// fastscan_ce.h - searches the transponders with the receiver chip of the tuner itself, much faster than the driver does it
//
// For cards with an STV0910 and an STV6120, and in fastmontage_ce.c for those with an M88RS6060. The registers are reached with the I2C function of the driver. The tuner has to be
// tuned with the source module first: that sets the power of the LNB, the 22 kHz tone and the switch, nothing here changes them.
// This file doesn't know anything about the rest of the program, so that the test can use it with a simulated chip
#ifndef FASTSCAN_CE_H
#define FASTSCAN_CE_H

typedef struct tagFASTCARRIER
{
	double dFrequency;					// MHz after the LNB
	double dSymbolRate;					// millions per second
	BOOL fDVBS2;
	int nMODCOD;						// of DVB-S2, 1 to 28
} FASTCARRIER;

typedef struct tagFASTCHIP
{
	// To be filled in: writes the bytes to the chip and reads the others then. FALSE: didn't work
	BOOL (* Transfer)(void * pContext, BYTE bChip, const BYTE * pWrite, int nWrite, BYTE * pRead, int nRead);
	void (* Finish)(void * pContext);	// returns when the driver has nothing to do with the chip any more. NULL: not needed
	void * pContext;
	volatile BOOL * pfStop;				// ends everything early
	HANDLE hStop;						// the same as an event
	int nPath;							// which half of the chips: 0 or 1
	BOOL fMontage;						// an M88RS6060 instead, see fastmontage_ce.c

	// Only for fastscan_ce.c
	int nBase, nErrors;
	double dClock;						// MHz
	double dLO;							// what the tuner is tuned to
	BYTE bSaved[40];
	BOOL fOpen, fTiming, fDVBS2;
	BOOL fWeak;							// after Fast_Lock(): most of the packets are lost, see Montage_IsWeak()
	BOOL fTunedAgain;					// only fastmontage_ce.c
	int nWaited;
} FASTCHIP;

// What the tuner has been tuned to by the source module: MHz after the LNB and millions per second. If the chip isn't tuned to that
// it's the wrong one, or the wrong half of it. FALSE: that, another chip, or it doesn't answer. Nothing has been changed then
BOOL Fast_Open(FASTCHIP * p, double dFrequency, double dSymbolRate);
void Fast_Close(FASTCHIP * p);			// gives the registers back their values. The tuner has to be tuned again afterwards

// Returns the number of transponders between these two, -1: error. Found() gets each of them at once, and the part that is done.
// With pCarrier NULL only that. Lowest frequency after the LNB first
int Fast_Search(FASTCHIP * p, double dStart, double dStop, void (* Found)(void * pContext, const FASTCARRIER * pCarrier, double dDone), void * pContext);

// Tunes to one that has been found. TRUE: locked, *pCarrier is what it has measured
BOOL Fast_Lock(FASTCHIP * p, FASTCARRIER * pCarrier, DWORD dwTime);

// The level in dBm and the SNR in dB of what the tuner is tuned to by the driver, only by reading. The SNR can be measured as soon as
// the receiver follows the carrier, also when there are too many errors for a lock. *pfSNR: whether it does. Doesn't need Fast_Open()
BOOL Fast_ReadSignal(FASTCHIP * p, double * pdLevel, double * pdSNR, BOOL * pfSNR);

// The parts of it that are different with an M88RS6060, only for fastscan_ce.c
#define MONTAGE_STEP 0.1875				// MHz
BOOL Montage_Open(FASTCHIP * p);
void Montage_Close(FASTCHIP * p);
BOOL Montage_IsChip(FASTCHIP * p);
BOOL Montage_ReadSpectrum(FASTCHIP * p, double dFirst, int nCount, float * pLevel, void (* Progress)(void * pContext, double dDone), void * pContext);
BOOL Montage_TryLock(FASTCHIP * p, double dFrequency, double dSymbolRate, BOOL fExact, BOOL fDecodes, double dTime);
BOOL Montage_IsLocked(FASTCHIP * p, BOOL fDecodes);
void Montage_ReadCarrier(FASTCHIP * p, FASTCARRIER * pCarrier);
BOOL Montage_IsWeak(FASTCHIP * p);
void Montage_StartPackets(FASTCHIP * p, const FASTCARRIER * pCarrier);

// Whether the receiver follows a carrier, and whether the error correction can cope with it (*pfDecodes)
BOOL Fast_IsFollowing(FASTCHIP * p, BOOL * pfDecodes);

// The carriers in a spectrum: levels in dB every dStep MHz. For the test
typedef struct tagFASTCANDIDATE
{
	double dFrequency, dWidth;			// MHz, the width at half the power is the symbol rate
	double dLevel, dHeight;				// dB, and above what is around it
} FASTCANDIDATE;
int Fast_FindCarriers(const float * pLevel, int nCount, double dFirst, double dStep, FASTCANDIDATE * pCandidates, int nMaximum);

#endif
