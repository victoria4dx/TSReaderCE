// signal_ce.h - details of the satellite signal: SNR, modulation, minimum SNR, alarm when the lock is lost
#ifndef SIGNAL_CE_H
#define SIGNAL_CE_H

#include "tuner_ce.h"

// Called by source_257.c, which makes sure that the source module isn't being closed meanwhile
void Signal_Start();							// starts the thread that asks the tuner, if it doesn't run already
void Signal_Detach();							// before the source module closes its filter graph

// For the General Information. These return FALSE and leave the text alone if the tuner doesn't tell
BOOL Signal_FormatLock(char * szOutput);		// Unlocked Quality 0% Signal 91%
BOOL Signal_FormatSNR(char * szOutput);			// RF:-40dBm SNR:13.6dB BER:0.0000000, RF:~-42dBm SNR:~13dB or RF:-40dBm SNR:n/a (no lock)
BOOL Signal_FormatType(char * szOutput);		// DVB-S2 8PSK 5/6 FEC
BOOL Signal_FormatMinimum(char * szOutput);		// Min SNR: 9.4dB Margin: 4.2dB

void Signal_GetDetails(TUNERSIGNAL * p);		// at most two seconds old
void Signal_SetKnownType(int nFrequency, int nPolarity, int nSymbolRate, int nStandard, int nModulation, int nCodeRate);	// for tuners that don't tell

int Signal_CanScan();							// blind scan: 1 yes, 0 no, -1 not known yet

void Signal_Tick();								// once a second, in the thread of the main window
void Signal_AlarmSeen();						// quiet until the lock is lost the next time or still missing after tuning
void Signal_StopAlarm();

#endif
