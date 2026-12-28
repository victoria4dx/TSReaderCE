// psi_ce.h - reads the services of a transponder and their PIDs from packets: PAT, PMT, SDT, NIT and the VCT of ATSC
//
// For the blind scan, which visits one transponder after the other in a thread of its own. The parser of the program (parser.c)
// fills the variables, the tree and the EPG of the transponder on the screen and can't be used for that
#ifndef PSI_CE_H
#define PSI_CE_H

#define PSI_KIND_OTHER 0
#define PSI_KIND_VIDEO 1
#define PSI_KIND_AUDIO 2

#define PSI_SERVICE_DATA 0
#define PSI_SERVICE_TV 1
#define PSI_SERVICE_RADIO 2

#define PSI_MAX_PIDS 64				// of a service

typedef struct tagPSIPID
{
	int nPID;
	BYTE bStreamType, bKind;
	char szName[62];				// what DecodeStreamType() says, or more exactly from the descriptors
	char szLanguage[4];
} PSIPID;

typedef struct tagPSISERVICE
{
	int nProgram, nPMTPID, nPCRPID;
	int nKind;						// PSI_SERVICE_
	BOOL fPMT;						// has been received
	BOOL fScrambled;
	int nPIDs;
	char szName[128], szProvider[128];	// UTF-8. Empty: not known
	PSIPID pid[PSI_MAX_PIDS];
} PSISERVICE;

typedef struct tagPSIRESULT
{
	int nTransportStreamID, nOriginalNetworkID;	// -1: not known
	char szNetwork[128];			// UTF-8
	int nServices;
	PSISERVICE * pServices;			// LocalFree()
} PSIRESULT;

typedef struct tagPSI PSI;

PSI * Psi_Open();					// NULL: no memory
void Psi_Packets(PSI * p, BYTE * pData, int nLength);	// whole packets
DWORD64 Psi_GetPacketCount(PSI * p);
BOOL Psi_HasPAT(PSI * p);
BOOL Psi_HasNames(PSI * p);			// at least one
BOOL Psi_HasPIDs(PSI * p);				// of all services, only the names may be missing
BOOL Psi_IsComplete(PSI * p);		// all PMTs and the names
void Psi_GetResult(PSI * p, PSIRESULT * pResult);	// what is there, complete or not
void Psi_Close(PSI * p);

#endif
