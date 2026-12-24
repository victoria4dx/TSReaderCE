// signal_ce.h - details of the satellite signal: SNR, modulation, minimum SNR, alarm when the lock is lost
#ifndef SIGNAL_CE_H
#define SIGNAL_CE_H

// Called by source_257.c, which makes sure that the source module isn't being closed meanwhile
HRESULT WINAPI Signal_CoCreateInstance(REFCLSID rclsid, LPUNKNOWN pUnkOuter, DWORD dwClsContext, REFIID riid, LPVOID * ppv);
void Signal_Start();							// starts the thread that asks the tuner, if it doesn't run already
void Signal_Detach();							// before the source module closes its filter graph

// For the General Information. These return FALSE and leave the text alone if the tuner doesn't tell
BOOL Signal_FormatSNR(char * szOutput);			// RF:-40dBm SNR:13.6dB BER:0.0000000
BOOL Signal_FormatType(char * szOutput);		// DVB-S2 8PSK 5/6 FEC
BOOL Signal_FormatMinimum(char * szOutput);		// Min SNR: 9.4dB Margin: 4.2dB

void Signal_Tick();								// once a second, in the thread of the main window
void Signal_AlarmSeen();						// quiet until the lock is lost the next time or still missing after tuning
void Signal_StopAlarm();

#endif
