// stream.h - leaves out parts of a live stream when the network is too slow (TSReader CE)
#ifndef STREAM_H
#define STREAM_H

#include <windows.h>

typedef struct tagSTREAMFILTER
{
	int nProgramPID;				// of the PMT, 0: not known yet
	int nVideoPID, nAudioPID;		// 0: there is none
	BOOL fTables;					// the PMT has been read
	BOOL fDropping;
	DWORD dwDropped;				// how often something was left out
} STREAMFILTER;

// Offset of the first packet from which a player can start, with the tables in front of it. -1 if there is none.
// Has to see all data in order
int Stream_FindStart(STREAMFILTER * p, const BYTE * pData, int nLength);

// Decides what to do with a block of data. dwWaiting: ms that the oldest data is already waiting for the network, dwBytes: how much is waiting.
// The part from *pnStart with the length *pnLength has to be sent
void Stream_Filter(STREAMFILTER * p, const BYTE * pData, int nLength, DWORD dwWaiting, DWORD dwBytes, int * pnStart, int * pnLength);

#endif
