// scte35.h - SCTE-35 (cue messages) and SCTE-104 decoding (scte35.c, scte104.c) and the parts
// that hook them into TSReader (scte_app.c). Include after windows.h.
//
// scte35.c and scte104.c only look at the bytes passed in: no access to the global VARIABLES, so
// they can be built into re\test\test_scte.c.

#ifndef SCTE35_H
#define SCTE35_H

// ---- Bounded output and bit reading, shared by both decoders ----

typedef struct _tagTextOut
{
	char * szBuffer;
	int nSize;
	int nLength;
} TEXTOUT, *PTEXTOUT;

void TextOutInit(PTEXTOUT pOut, char * szBuffer, int nSize);
void TextOutF(PTEXTOUT pOut, const char * szFormat, ...);
void TextOutHex(PTEXTOUT pOut, const BYTE * pData, int nLength, const char * szFormat);	// no trailing space
void TextOutPrintable(PTEXTOUT pOut, const BYTE * pData, int nLength, BOOL fXML);

typedef struct _tagBitReader
{
	const BYTE * pData;
	int nBits;
	int nPos;
	BOOL fError;		// read past the end; everything after that reads as 0
} BITREADER, *PBITREADER;

void BitReaderInit(PBITREADER pBits, const BYTE * pData, int nLength);
unsigned __int64 BitReaderGet(PBITREADER pBits, int nCount);		// up to 64
int BitReaderBytesLeft(PBITREADER pBits);

// ---- SCTE-35 ----

#define SCTE35_TABLE_ID 0xfc
#define MAX_SCTE35_SECTION (4096 + 3)

// Puts sections together from transport packets
typedef struct _tagSectionAssembler
{
	int nFillPtr;
	int nContinuity;			// last continuity counter, -1 at the start
	BYTE bBuffer[MAX_SCTE35_SECTION];
} SECTIONASSEMBLER, *PSECTIONASSEMBLER;

typedef void (* td_SectionComplete)(BYTE * pSection, int nLength, void * pContext);
void SectionAssemblerInit(PSECTIONASSEMBLER pAssembler);
void SectionAssemblerPacket(PSECTIONASSEMBLER pAssembler, const BYTE * pPacket, td_SectionComplete pCallback, void * pContext);	// 188 bytes

// Where the payload of a 188 byte transport packet starts, NULL if there isn't any
const BYTE * GetTSPayload(const BYTE * pPacket, int * pnLength);

typedef struct _tagSCTE35Arrival
{
	SYSTEMTIME stUTC;
	SYSTEMTIME stLocal;
	SYSTEMTIME stStream;		// wYear 0: no TDT/STT seen
	BOOL fCRCError;
} SCTE35ARRIVAL, *PSCTE35ARRIVAL;

BOOL IsSCTE35Null(const BYTE * pSection, int nLength);
const char * GetSCTE35LogCommand(const BYTE * pSection, int nLength);		// name for the CSV log
void FormatSCTE35Message(PTEXTOUT pOut, const BYTE * pSection, int nLength, const SCTE35ARRIVAL * pArrival, int nMessageNumber, BOOL fXML);

// ---- SCTE-104 ----

#define SCTE104_VANC_DID 0x41
#define SCTE104_VANC_SDID 0x07
#define MAX_SCTE104_MESSAGE 2048		// SMPTE ST 2010 maximum

typedef struct _tagSCTE104Assembler
{
	int nFillPtr;
	BYTE bMessage[MAX_SCTE104_MESSAGE];
} SCTE104ASSEMBLER, *PSCTE104ASSEMBLER;

typedef struct _tagSCTE104Position
{
	int nLine, nHorizontalOffset;
	BOOL fCColor;				// in the chroma channel
	BOOL fChecksumError;
} SCTE104POSITION, *PSCTE104POSITION;

typedef void (* td_SCTE104Message)(const BYTE * pMessage, int nLength, const SCTE104POSITION * pPosition, void * pContext);
// Walks the ancillary packets of a SMPTE ST 2038 PES payload and calls back for every whole SCTE-104 message
void ParseSMPTE2038(PSCTE104ASSEMBLER pAssembler, const BYTE * pData, int nLength, td_SCTE104Message pCallback, void * pContext);
void FormatSCTE104Message(PTEXTOUT pOut, const BYTE * pMessage, int nLength);

// ---- TSReader side (scte_app.c) ----

#define MAX_SCTE35_STREAMS 8			// per program, as in 2.8.57
#define MAX_SCTE35_MESSAGES 128			// kept per stream, as in 2.8.57
#define SCTE35_LOG_HEADER "Program,Stream No,Date,Time,Command,Raw-Message\r\n"

void SCTE_Init();
void SCTE35_AddStream(int nPMTIndex, int nESPID);
void SCTE35_FreeProgram(int nPMTIndex);
void SCTE35_FreeAll();
BOOL SCTE35_HasStream(int nPMTIndex, int nESPID);
void SCTE_Packet(int nPID, const BYTE * pPacket);		// 188 byte packets, from the parser thread
int SCTE35_CountMessages(int nPMTIndex, int nESPID);		// that are stored
void SCTE35_FormatStream(int nPMTIndex, int nESPID, char * szBuffer, int nBufferSize);	// appends to szBuffer
void SCTE35_ExportXML(HANDLE hXMLFile, int nPMTIndex, int nESPID);

BOOL SCTE35_IsLogging();
BOOL SCTE35_StartLog(const char * szFile);
void SCTE35_StopLog();
void SCTE35_ToggleLog(HWND hWnd);

void SCTE104_Monitor(HWND hWnd);
void SCTE104_Stop();

#endif
