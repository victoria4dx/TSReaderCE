// stats_257.h - statistics about the multiplex, after TSReader 2.8.57
#ifndef STATS_257_H
#define STATS_257_H

void Stats_Reset();								// after tuning and with Reset All Counters

// These are for the thread that reads the packets
void Stats_NullPacket(BYTE * pPacket);
void Stats_PCRInterval(int nPID, __int64 lnInterval, BOOL fDiscontinuity);

BOOL Stats_GetNullBER(double * pdBER);			// FALSE if it can't be measured
void Stats_FormatNullBER(char * szOutput, double dBER);	// with an exponent of three digits, as 2.8.57
void Stats_FormatWithCommas(char * szOutput, double dNumber);	// 72,668,355
char * Stats_FormatPCR(int nPID);				// for the details window

// Called once a second with the data rate. Gives the text to show and what it is
void Stats_DataRate(double dRate, char * szText, char ** pszLabel);

#endif
