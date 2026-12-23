// t2mi.h - DVB-T2 modulator interface (ETSI TS 102 773) to transport stream
// No access to VARIABLES so it can be tested on its own (re/test/test_t2mi.c).
#ifndef T2MI_H
#define T2MI_H

#define T2MI_MAX_PACKET (6 + 8192 + 4)		// header, 65535 bits, CRC
#define T2MI_MAX_OUTPUT (188 * 32768)		// output waiting to be read

typedef struct _tagT2MI
{
	int nPID;					// PID carrying T2-MI, 0 = mode off
	int nPLP;					// PLP to unpack, -1 = the first one with a PAT
	int nStreamID;				// t2mi_stream_id to use, -1 = any

	int nPacketsLost;			// T2-MI packets missing or damaged
	int nBadCRC;
	BYTE bPLPSeen[256];			// one per PLP id with a baseband frame

	int nFramesTried;			// baseband frames looked at to choose the PLP
	int nPacketCount[8];		// last packet_count of each T2-MI stream, -1 = none
	int nTSContinuity;			// last continuity counter, -1 = none
	BOOL fSynced;				// bPacket starts on a T2-MI packet
	int nPacketFill;
	BYTE bPacket[T2MI_MAX_PACKET + 188];

	int nUnitFill;				// start of a user packet from the previous baseband frame
	BYTE bUnit[200];

	BYTE * pOutput;				// transport packets not read yet
	int nOutputFill, nOutputRead, nOutputSize;
} T2MI, *PT2MI;

void T2MI_Setup(PT2MI t, int nPID, int nPLP, int nStreamID);	// also frees the output; the first call needs a zeroed struct
void T2MI_Packets(PT2MI t, const BYTE * pTS, int nLength);		// whole 188 byte packets
int T2MI_Read(PT2MI t, BYTE ** ppTS, int nMaximum);			// whole packets, valid until the next call. 0 = none left

#endif // T2MI_H
