// network_257.h - network tables that TSReader 2.8.57 knows and 2.8.53h doesn't:
// - the out-of-band tables of North American cable networks (SCTE 65) on PID 0x1ffc
// - the megaframe initialization packet of DVB-T (ETSI TS 101 191) on PID 0x15
// - the information packet of ISDB-T (IIP) on PID 0x1ff0
//
// The parsers are called by the thread that takes the packets, everything else by the window.
// An entry is complete before it's counted, and none of them has a pointer to other memory.
#ifndef NETWORK_257_H
#define NETWORK_257_H

#define SCTE65_PID 0x1ffc
#define MIP_PID 0x0015
#define IIP_PID 0x1ff0

// ATSC and the cable networks have most of their tables in common
#define IS_PSIP_NETWORK(nNetworkPID) ((nNetworkPID) == 0x1ffb || (nNetworkPID) == SCTE65_PID)

// Number of an entry: one of these plus the index
#define SCTE65_NTT  0x0000000		// source names
#define SCTE65_MMS  0x1000000		// modulation modes, part of the NIT
#define SCTE65_CDS  0x2000000		// carriers, part of the NIT
#define SCTE65_SVCT 0x3000000		// virtual channels
#define SCTE65_LIST(nItem) ((nItem) & 0xf000000)
#define SCTE65_INDEX(nItem) ((nItem) & 0xffffff)
#define SCTE65_HEADING 0xffffff		// the index of the heading of a list

#define SCTE65_MAX_REFERENCES 256	// CDS and MMS entries
#define SCTE65_MAX_ENTRIES 2048		// source names and virtual channels
#define SCTE65_NAME_SIZE 256

typedef struct
{
	int nIndex;						// the first of the CDS references it stands for
	int nCarriers;
	int nSpacing;					// Hz
	int nSpacingUnit;
	int nFirstCarrier;				// Hz
	int nFrequencyUnit;
} SCTE65CDS;

typedef struct
{
	int nIndex;
	int nTransmissionSystem;
	int nInnerCoding;
	int nSplitStream;
	int nModulation;
	int nSymbolRate;				// symbols per second
} SCTE65MMS;

typedef struct
{
	BOOL fApplication;				// an application ID, else a source ID
	int nID;
	int nDescriptors;
	char szName[SCTE65_NAME_SIZE];	// "mixed" text, see charset_257.h
	HTREEITEM hTreeItem;
} SCTE65NAME;

typedef struct
{
	int nVCTID;
	int nChannel;
	BOOL fApplication;
	int nSourceID;
	BOOL fNonMPEG2;
	int nPathSelect;
	int nChannelType;
	int nCDSReference;
	int nProgramNumber, nMMSReference;		// MPEG-2
	int nScrambled, nVideoStandard;			// not MPEG-2
	int nDescriptors;
	HTREEITEM hTreeItem;
} SCTE65CHANNEL;

typedef struct
{
	DWORD dwSystemTime;				// seconds since January 6th, 1980
	int nGPSOffset;
	int nDaylightSavings;			// as in the ATSC table
} SCTE65TIME;

typedef struct
{
	int nSynchronizationID;
	BOOL fPeriodic;
	int nTimestamp;					// in 100 ns
	int nMaximumDelay;				// the same
	int nConstellation, nHierarchy, nCodeRate, nGuardInterval, nTransmissionMode, nBandwidth, nPriority;
} MIP;

// Called for every new entry with its number
typedef void (* SCTE65NEWENTRY)(int nItem);

// After tuning
void Network_Reset();
void Network_ResetTree();

// Is this one of the tables that show that it's a cable network?
BOOL Scte65_IsTable(int nTableID);
// pSection is the whole section with the CRC
void Scte65_ParseNIT(BYTE * pSection, int nLength, SCTE65NEWENTRY pfnNew);
void Scte65_ParseNTT(BYTE * pSection, int nLength, SCTE65NEWENTRY pfnNew);
void Scte65_ParseSVCT(BYTE * pSection, int nLength, SCTE65NEWENTRY pfnNew);
BOOL Scte65_ParseSTT(BYTE * pSection, int nLength, SCTE65TIME * pTime);

int Scte65_Count(int nList);
SCTE65CDS * Scte65_CDS(int nIndex);			// NULL if there's no such entry, the same for the others
SCTE65MMS * Scte65_MMS(int nIndex);
SCTE65NAME * Scte65_Name(int nIndex);
SCTE65CHANNEL * Scte65_Channel(int nIndex);
int Scte65_Frequency(int nCDSReference);	// Hz, 0 if there's no such carrier
SCTE65MMS * Scte65_Mode(int nMMSReference);
void Scte65_Range(SCTE65CDS * pCDS, int * pnFirst, int * pnLast);

void Scte65_Format(char * szOutput, int nItem);				// the details of an entry or a heading
void Scte65_AddTreeItem(HWND hWndTree, int nItem);
void Scte65_ExportXML(HANDLE hFile);
void Scte65_ExportHTML(HANDLE hFile);

// pPacket is a transport packet of 188 bytes
int Mip_Length(BYTE * pPacket);				// bytes the CRC is for, 0 if it isn't such a packet
void Mip_Parse(BYTE * pPacket);
void Mip_Format(char * szOutput);
void Mip_AddTreeItem(HWND hWndTree);

int Iip_Parse(BYTE * pPacket);				// the number of a new branch or -1
void Iip_Format(char * szOutput, int nBranch);
void Iip_AddTreeItem(HWND hWndTree, int nBranch);

#endif
