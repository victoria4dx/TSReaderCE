// scte35.c
//
// SCTE-35 splice_info_section decoder. The texts and XML tags follow TSReader 2.8.57
// (FUN_004514a0 in re\257s\28_formatter.c.txt); the parsing follows ANSI/SCTE 35.
//
// Differences from 2.8.57:
//  - everything is bounds checked and a damaged message is marked "Truncated message"
//  - descriptors are found through splice_command_length when the message has it
//  - segmentation durations keep all 40 bits (2.8.57 lost the top 8)
//  - a cancelled segmentation descriptor stops there; 2.8.57 went on to read fields that don't exist
//  - the component XML tags no longer turn up in the text version
//  - shown in addition: scheduled events, the segmentation type name, readable UPIDs, sub-segments,
//    the time descriptor

#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
#include "scte35.h"

// ------------------------------------------------------------------------------------
// Bounded output

void TextOutInit(PTEXTOUT pOut, char * szBuffer, int nSize)
{
	pOut->szBuffer = szBuffer;
	pOut->nSize = nSize;
	pOut->nLength = 0;
	if (nSize > 0)
		szBuffer[0] = '\0';
}

void TextOutF(PTEXTOUT pOut, const char * szFormat, ...)
{
	va_list args;
	int nRoom = pOut->nSize - pOut->nLength;
	int nWritten;

	if (nRoom <= 1)
		return;
	va_start(args, szFormat);
	nWritten = _vsnprintf(pOut->szBuffer + pOut->nLength, nRoom - 1, szFormat, args);
	va_end(args);
	if (nWritten < 0 || nWritten > nRoom - 1)
		nWritten = nRoom - 1;
	pOut->nLength += nWritten;
	pOut->szBuffer[pOut->nLength] = '\0';
}

void TextOutHex(PTEXTOUT pOut, const BYTE * pData, int nLength, const char * szFormat)
{
	int i;

	for (i = 0; i < nLength; i++)
	{
		if (i > 0)
			TextOutF(pOut, " ");
		TextOutF(pOut, szFormat, pData[i]);
	}
}

void TextOutPrintable(PTEXTOUT pOut, const BYTE * pData, int nLength, BOOL fXML)
{
	int i;

	for (i = 0; i < nLength; i++)
	{
		if (pData[i] < 0x20 || pData[i] > 0x7e || (fXML && (pData[i] == '<' || pData[i] == '>' || pData[i] == '&')))
			TextOutF(pOut, ".");
		else
			TextOutF(pOut, "%c", pData[i]);
	}
}

// ------------------------------------------------------------------------------------
// Bit reader

void BitReaderInit(PBITREADER pBits, const BYTE * pData, int nLength)
{
	pBits->pData = pData;
	pBits->nBits = nLength > 0 ? nLength * 8 : 0;
	pBits->nPos = 0;
	pBits->fError = FALSE;
}

unsigned __int64 BitReaderGet(PBITREADER pBits, int nCount)
{
	unsigned __int64 nValue = 0;

	if (pBits->fError || nCount > pBits->nBits - pBits->nPos)
	{
		pBits->fError = TRUE;
		return 0;
	}
	while (nCount-- > 0)
	{
		nValue = (nValue << 1) | ((pBits->pData[pBits->nPos >> 3] >> (7 - (pBits->nPos & 7))) & 1);
		pBits->nPos++;
	}
	return nValue;
}

int BitReaderBytesLeft(PBITREADER pBits)
{
	return pBits->fError ? 0 : (pBits->nBits - pBits->nPos) >> 3;
}

#define GET(n) ((unsigned int)BitReaderGet(pBits, n))

// ------------------------------------------------------------------------------------
// Transport packets to sections

const BYTE * GetTSPayload(const BYTE * pPacket, int * pnLength)
{
	int nStart = 4;

	*pnLength = 0;
	if (pPacket[0] != 0x47 || (pPacket[1] & 0x80) || (pPacket[3] & 0x10) == 0)	// TEI or no payload
		return NULL;
	if (pPacket[3] & 0x20)
		nStart += 1 + pPacket[4];
	if (nStart >= 188)
		return NULL;
	*pnLength = 188 - nStart;
	return pPacket + nStart;
}

void SectionAssemblerInit(PSECTIONASSEMBLER pAssembler)
{
	pAssembler->nFillPtr = 0;
	pAssembler->nContinuity = -1;
}

// Adds bytes to the section in progress and hands over every section that is complete
static void AddSectionData(PSECTIONASSEMBLER pAssembler, const BYTE * pData, int nLength, td_SectionComplete pCallback, void * pContext)
{
	while (nLength > 0)
	{
		int nWanted, nCopy;

		if (pAssembler->nFillPtr == 0 && *pData == 0xff)
			return;		// stuffing up to the end of the packet
		if (pAssembler->nFillPtr < 3)
			nWanted = 3;
		else
			nWanted = 3 + (((pAssembler->bBuffer[1] & 0x0f) << 8) | pAssembler->bBuffer[2]);
		nCopy = min(nLength, nWanted - pAssembler->nFillPtr);
		memcpy(&pAssembler->bBuffer[pAssembler->nFillPtr], pData, nCopy);
		pAssembler->nFillPtr += nCopy;
		pData += nCopy;
		nLength -= nCopy;
		if (pAssembler->nFillPtr >= 3)
		{
			nWanted = 3 + (((pAssembler->bBuffer[1] & 0x0f) << 8) | pAssembler->bBuffer[2]);
			if (pAssembler->nFillPtr >= nWanted)
			{
				pAssembler->nFillPtr = 0;
				if (nWanted > 3)
					pCallback(pAssembler->bBuffer, nWanted, pContext);
			}
		}
	}
}

void SectionAssemblerPacket(PSECTIONASSEMBLER pAssembler, const BYTE * pPacket, td_SectionComplete pCallback, void * pContext)
{
	int nLength;
	int nContinuity = pPacket[3] & 0x0f;
	const BYTE * pPayload = GetTSPayload(pPacket, &nLength);

	if (pPayload == NULL || (pPacket[3] & 0xc0))	// nothing there, or scrambled
		return;
	if (pAssembler->nContinuity != -1)
	{
		if (nContinuity == pAssembler->nContinuity)
			return;		// the same packet sent twice
		if (nContinuity != ((pAssembler->nContinuity + 1) & 0x0f))
			pAssembler->nFillPtr = 0;		// packets went missing
	}
	pAssembler->nContinuity = nContinuity;

	if (pPacket[1] & 0x40)
	{
		int nPointer = pPayload[0];

		pPayload++;
		nLength--;
		if (nPointer > nLength)
		{
			pAssembler->nFillPtr = 0;
			return;
		}
		if (pAssembler->nFillPtr > 0)
			AddSectionData(pAssembler, pPayload, nPointer, pCallback, pContext);
		pAssembler->nFillPtr = 0;
		AddSectionData(pAssembler, pPayload + nPointer, nLength - nPointer, pCallback, pContext);
	}
	else if (pAssembler->nFillPtr > 0)
		AddSectionData(pAssembler, pPayload, nLength, pCallback, pContext);
}

// ------------------------------------------------------------------------------------
// Names

#define COMMAND_NULL 0x00
#define COMMAND_SCHEDULE 0x04
#define COMMAND_INSERT 0x05
#define COMMAND_TIME_SIGNAL 0x06
#define COMMAND_BANDWIDTH_RESERVATION 0x07
#define COMMAND_PRIVATE 0xff

BOOL IsSCTE35Null(const BYTE * pSection, int nLength)
{
	return nLength > 13 && (pSection[4] & 0x80) == 0 && pSection[13] == COMMAND_NULL;
}

const char * GetSCTE35LogCommand(const BYTE * pSection, int nLength)
{
	if (nLength <= 13 || (pSection[4] & 0x80))
		return "SPLICE-DATA";		// can't tell when it's encrypted
	switch(pSection[13])
	{
	case COMMAND_NULL:					return "SPLICE_NULL";
	case COMMAND_SCHEDULE:				return "SPLICE_SCHEDULE";
	case COMMAND_INSERT:
		// event id, cancel indicator, out of network indicator
		if (nLength > 19 && (pSection[18] & 0x80) == 0)
			return (pSection[19] & 0x80) ? "SPLICE_INSERT_OUT" : "SPLICE_INSERT_IN";
		return "SPLICE-DATA";
	case COMMAND_TIME_SIGNAL:			return "TIME_SIGNAL";
	case COMMAND_BANDWIDTH_RESERVATION:	return "BANDWIDTH_RESERVATION";
	case COMMAND_PRIVATE:				return "PRIVATE_COMMAND";
	}
	return "SPLICE-DATA";
}

static const char * GetSegmentationTypeName(int nType)
{
	switch(nType)
	{
	case 0x00:	return "Not Indicated";
	case 0x01:	return "Content Identification";
	case 0x02:	return "Call Ad Server";
	case 0x10:	return "Program Start";
	case 0x11:	return "Program End";
	case 0x12:	return "Program Early Termination";
	case 0x13:	return "Program Breakaway";
	case 0x14:	return "Program Resumption";
	case 0x15:	return "Program Runover Planned";
	case 0x16:	return "Program Runover Unplanned";
	case 0x17:	return "Program Overlap Start";
	case 0x18:	return "Program Blackout Override";
	case 0x19:	return "Program Join";
	case 0x20:	return "Chapter Start";
	case 0x21:	return "Chapter End";
	case 0x22:	return "Break Start";
	case 0x23:	return "Break End";
	case 0x24:	return "Opening Credit Start";
	case 0x25:	return "Opening Credit End";
	case 0x26:	return "Closing Credit Start";
	case 0x27:	return "Closing Credit End";
	case 0x30:	return "Provider Advertisement Start";
	case 0x31:	return "Provider Advertisement End";
	case 0x32:	return "Distributor Advertisement Start";
	case 0x33:	return "Distributor Advertisement End";
	case 0x34:	return "Provider Placement Opportunity Start";
	case 0x35:	return "Provider Placement Opportunity End";
	case 0x36:	return "Distributor Placement Opportunity Start";
	case 0x37:	return "Distributor Placement Opportunity End";
	case 0x38:	return "Provider Overlay Placement Opportunity Start";
	case 0x39:	return "Provider Overlay Placement Opportunity End";
	case 0x3a:	return "Distributor Overlay Placement Opportunity Start";
	case 0x3b:	return "Distributor Overlay Placement Opportunity End";
	case 0x3c:	return "Provider Promo Start";
	case 0x3d:	return "Provider Promo End";
	case 0x3e:	return "Distributor Promo Start";
	case 0x3f:	return "Distributor Promo End";
	case 0x40:	return "Unscheduled Event Start";
	case 0x41:	return "Unscheduled Event End";
	case 0x42:	return "Alternate Content Opportunity Start";
	case 0x43:	return "Alternate Content Opportunity End";
	case 0x44:	return "Provider Ad Block Start";
	case 0x45:	return "Provider Ad Block End";
	case 0x46:	return "Distributor Ad Block Start";
	case 0x47:	return "Distributor Ad Block End";
	case 0x50:	return "Network Start";
	case 0x51:	return "Network End";
	}
	return NULL;
}

// ------------------------------------------------------------------------------------
// Message parts

static void ReadIdentifier(PBITREADER pBits, BYTE * pIdentifier)
{
	int i;

	for (i = 0; i < 4; i++)
		pIdentifier[i] = (BYTE)GET(8);
}

// splice_time(): FALSE when no time is given
static BOOL ReadSpliceTime(PBITREADER pBits, unsigned __int64 * pTime)
{
	*pTime = 0;
	if (GET(1) == 0)
	{
		GET(7);
		return FALSE;
	}
	GET(6);
	*pTime = BitReaderGet(pBits, 33);
	return TRUE;
}

// break_duration()
static void FormatBreakDuration(PTEXTOUT pOut, PBITREADER pBits, BOOL fXML)
{
	int nAutoReturn = GET(1);
	unsigned __int64 nDuration;

	GET(6);
	nDuration = BitReaderGet(pBits, 33);
	if (pBits->fError)
		return;
	if (fXML)
		TextOutF(pOut, "     <INSERT-AUTO-RETURN>%d</INSERT-AUTO-RETURN>\r\n     <INSERT-DURATION>%I64u</INSERT-DURATION>\r\n", nAutoReturn, nDuration);
	else
		TextOutF(pOut, " Duration: AR %d at %I64u (%.3f secs)", nAutoReturn, nDuration, (double)(__int64)nDuration / 90000.0);
}

static void FormatUniqueProgram(PTEXTOUT pOut, PBITREADER pBits, BOOL fXML)
{
	int nProgram = GET(16);
	int nAvail = GET(8);
	int nExpected = GET(8);

	if (pBits->fError)
		return;
	if (fXML)
		TextOutF(pOut, "     <INSERT-UPID>%d</INSERT-UPID>\r\n     <INSERT-AVAIL-NUM>%d</INSERT-AVAIL-NUM>\r\n     <INSERT-AVAILS-EXPECTED>%d</INSERT-AVAILS-EXPECTED>\r\n",
			     nProgram, nAvail, nExpected);
	else
		TextOutF(pOut, "   UPID: %d Avails %d Expected %d\r\n", nProgram, nAvail, nExpected);
}

static void FormatSpliceInsert(PTEXTOUT pOut, PBITREADER pBits, BOOL fXML)
{
	unsigned int nEventID = GET(32);
	int nCancel = GET(1);
	int nOutOfNetwork, nProgramSplice, nDurationFlag, nImmediate;
	unsigned __int64 nTime;

	GET(7);
	if (pBits->fError)
		return;
	if (fXML)
		TextOutF(pOut, "     <PACKET-TYPE>SPLICE INSERT</PACKET-TYPE>\r\n     <INSERT-EVENT>%u</INSERT-EVENT>\r\n", nEventID);
	else
		TextOutF(pOut, "Insert event ID: %u (0x%08x)", nEventID, nEventID);
	if (nCancel)
	{
		TextOutF(pOut, fXML ? "     <INSERT-CANCEL>1</INSERT-CANCEL>\r\n" : " cancel\r\n");
		return;
	}

	nOutOfNetwork = GET(1);
	nProgramSplice = GET(1);
	nDurationFlag = GET(1);
	nImmediate = GET(1);
	GET(4);
	TextOutF(pOut, fXML ? "     <INSERT-OON>%d</INSERT-OON>\r\n" : " OON %d", nOutOfNetwork);
	if (nProgramSplice)
	{
		if (nImmediate)
			TextOutF(pOut, fXML ? "     <IMMEDIATE>1</IMMEDIATE>\r\n" : " immediate\r\n");
		else
		{
			BOOL fTime = ReadSpliceTime(pBits, &nTime);

			if (fXML)
				TextOutF(pOut, "     <INSERT-AT>%I64u</INSERT-AT>\r\n", nTime);
			else if (fTime)
				TextOutF(pOut, " at %I64u\r\n", nTime);
			else
				TextOutF(pOut, " at no specified time\r\n");
		}
	}
	else
	{
		int nComponents = GET(8);

		while (nComponents-- > 0 && !pBits->fError)
		{
			int nTag = GET(8);
			BOOL fTime = FALSE;

			nTime = 0;
			if (!nImmediate)
				fTime = ReadSpliceTime(pBits, &nTime);
			if (pBits->fError)
				break;
			if (fXML)
				TextOutF(pOut, "     <INSERT-COMPONENT-TAG>%d</INSERT-COMPONENT-TAG>\r\n     <INSERT-SPLICETIME>%I64u</INSERT-SPLICETIME>\r\n", nTag, nTime);
			else if (nImmediate)
				TextOutF(pOut, " CT %d immediate", nTag);
			else if (fTime)
				TextOutF(pOut, " CT %d at %I64u", nTag, nTime);
			else
				TextOutF(pOut, " CT %d", nTag);
		}
		if (!fXML)
			TextOutF(pOut, "\r\n");
	}
	if (nDurationFlag)
		FormatBreakDuration(pOut, pBits, fXML);
	FormatUniqueProgram(pOut, pBits, fXML);
}

// utc_splice_time counts seconds from 6 January 1980 and needs no GPS offset
static void FormatScheduleTime(PTEXTOUT pOut, unsigned int nSeconds)
{
	FILETIME ft;
	SYSTEMTIME st;
	ULARGE_INTEGER nTime;

	memset(&st, 0, sizeof(st));
	st.wYear = 1980;
	st.wMonth = 1;
	st.wDay = 6;
	SystemTimeToFileTime(&st, &ft);
	nTime.LowPart = ft.dwLowDateTime;
	nTime.HighPart = ft.dwHighDateTime;
	nTime.QuadPart += (unsigned __int64)nSeconds * 10000000;
	ft.dwLowDateTime = nTime.LowPart;
	ft.dwHighDateTime = nTime.HighPart;
	FileTimeToSystemTime(&ft, &st);
	TextOutF(pOut, "%04d/%02d/%02d %02d:%02d:%02d UTC", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
}

// 2.8.57 only shows "Schedule"
static void FormatSpliceSchedule(PTEXTOUT pOut, PBITREADER pBits, BOOL fXML)
{
	int nCount = GET(8);

	TextOutF(pOut, fXML ? "     <PACKET-TYPE>SCHEDULE</PACKET-TYPE>\r\n" : "Schedule\r\n");
	while (nCount-- > 0 && !pBits->fError)
	{
		unsigned int nEventID = GET(32);
		int nCancel = GET(1);
		int nOutOfNetwork, nProgramSplice, nDurationFlag;

		GET(7);
		if (pBits->fError)
			break;
		TextOutF(pOut, fXML ? "     <INSERT-EVENT>%u</INSERT-EVENT>\r\n" : " Event ID: %u (0x%08x)", nEventID, nEventID);
		if (nCancel)
		{
			TextOutF(pOut, fXML ? "     <INSERT-CANCEL>1</INSERT-CANCEL>\r\n" : " cancel\r\n");
			continue;
		}
		nOutOfNetwork = GET(1);
		nProgramSplice = GET(1);
		nDurationFlag = GET(1);
		GET(5);
		TextOutF(pOut, fXML ? "     <INSERT-OON>%d</INSERT-OON>\r\n" : " OON %d", nOutOfNetwork);
		if (nProgramSplice)
		{
			unsigned int nTime = GET(32);

			if (pBits->fError)
				break;
			TextOutF(pOut, fXML ? "     <INSERT-AT>" : " at ");
			FormatScheduleTime(pOut, nTime);
			TextOutF(pOut, fXML ? "</INSERT-AT>\r\n" : "\r\n");
		}
		else
		{
			int nComponents = GET(8);

			while (nComponents-- > 0 && !pBits->fError)
			{
				int nTag = GET(8);
				unsigned int nTime = GET(32);

				if (pBits->fError)
					break;
				TextOutF(pOut, fXML ? "     <INSERT-COMPONENT-TAG>%d</INSERT-COMPONENT-TAG>\r\n     <INSERT-SPLICETIME>" : " CT %d at ", nTag);
				FormatScheduleTime(pOut, nTime);
				if (fXML)
					TextOutF(pOut, "</INSERT-SPLICETIME>\r\n");
			}
			if (!fXML)
				TextOutF(pOut, "\r\n");
		}
		if (nDurationFlag)
			FormatBreakDuration(pOut, pBits, fXML);
		FormatUniqueProgram(pOut, pBits, fXML);
	}
}

static void FormatUPID(PTEXTOUT pOut, int nType, const BYTE * pUPID, int nLength, BOOL fXML)
{
	// Private UPID from Liberty Global (type 0x0c, identifier "LBTY")
	if (nType == 0x0c && nLength >= 22 && memcmp(pUPID, "LBTY", 4) == 0 && pUPID[4] == 0)
	{
		int i = 6;

		while (i < 21 && pUPID[i] == 0)
			i++;
		TextOutF(pOut, "Liberty: Type: %s ID: 0x%x", pUPID[5] ? "pre-trigger" : "basic opportunity", pUPID[i]);
		while (++i < 22)
			TextOutF(pOut, "%02x", pUPID[i]);
		return;
	}
	if (nType == 0x0c && nLength > 4)
	{
		TextOutPrintable(pOut, pUPID, 4, fXML);
		TextOutF(pOut, ": ");
		TextOutHex(pOut, pUPID + 4, nLength - 4, "%02x");
		return;
	}
	TextOutHex(pOut, pUPID, nLength, "%02x");
	if (!fXML && nLength > 0)
	{
		switch(nType)
		{
		case 0x01:	// user defined
		case 0x02:	// ISCI
		case 0x03:	// Ad-ID
		case 0x07:	// TID
		case 0x09:	// ADI
		case 0x0e:	// ADS information
		case 0x0f:	// URI
		case 0x10:	// UUID
			TextOutF(pOut, " \"");
			TextOutPrintable(pOut, pUPID, nLength, fXML);
			TextOutF(pOut, "\"");
			break;
		}
	}
}

static void FormatSegmentationDescriptor(PTEXTOUT pOut, PBITREADER pBits, BOOL fXML)
{
	BYTE bIdentifier[4];
	unsigned int nEventID;
	int nCancel, nProgramSegmentation, nDurationFlag;
	int nUPIDType, nUPIDLength, nTypeID, nNumber, nExpected;
	const BYTE * pUPID;

	ReadIdentifier(pBits, bIdentifier);
	nEventID = GET(32);
	nCancel = GET(1);
	GET(7);
	if (pBits->fError)
		return;
	if (fXML)
	{
		TextOutF(pOut, "   <DESCRIPTOR>\r\n   <TYPE>SEGMENTATION</TYPE>\r\n   <IDENTIFIER>");
		TextOutPrintable(pOut, bIdentifier, 4, TRUE);
		TextOutF(pOut, "</IDENTIFIER>\r\n   <EVENT-ID>%u</EVENT-ID>\r\n", nEventID);
	}
	else
	{
		TextOutF(pOut, " Descriptor: Segmentation. Identifier: ");
		TextOutPrintable(pOut, bIdentifier, 4, FALSE);
		TextOutF(pOut, " Event ID: %u (0x%08x)%s\r\n", nEventID, nEventID, nCancel ? " cancel" : "");
	}
	if (nCancel)
	{
		if (fXML)
			TextOutF(pOut, "   <CANCEL>1</CANCEL>\r\n   </DESCRIPTOR>\r\n");
		return;
	}

	nProgramSegmentation = GET(1);
	nDurationFlag = GET(1);
	if (GET(1) == 0)		// delivery_not_restricted_flag
	{
		int nWeb = GET(1);
		int nNoBlackout = GET(1);
		int nArchive = GET(1);
		int nDevices = GET(2);

		TextOutF(pOut, fXML ? "   <WEB-DELIVERY>%d</WEB-DELIVERY>\r\n   <NO-REGIONAL-BLACKOUT>%d</NO-REGIONAL-BLACKOUT>\r\n   <ARCHIVE-ALLOWED>%d</ARCHIVE-ALLOWED>\r\n   <DEVICE-RESTRICTIONS>%d</DEVICE-RESTRICTIONS>\r\n"
							: "  Web Delivery: %d No Regional Blackout: %d Archive Allowed: %d Device Restrictions: %d\r\n",
				 nWeb, nNoBlackout, nArchive, nDevices);
	}
	else
		GET(5);
	if (!nProgramSegmentation)
	{
		int nCount = GET(8);
		int i;

		if (fXML && nCount)
			TextOutF(pOut, "   <PROGRAM-SEGMENTATION-COMPONENTS>\r\n");
		for (i = 1; i <= nCount && !pBits->fError; i++)
		{
			int nTag = GET(8);
			unsigned __int64 nOffset;

			GET(7);
			nOffset = BitReaderGet(pBits, 33);
			if (pBits->fError)
				break;
			if (fXML)
				TextOutF(pOut, "   <COMPONENT-%d>\r\n   <TAG>%d</TAG>\r\n   <PTS-OFFSET>%I64u</PTS-OFFSET>\r\n   </COMPONENT-%d>\r\n", i, nTag, nOffset, i);
			else
				TextOutF(pOut, "  Component tag: %d PTS offset: %I64u\r\n", nTag, nOffset);
		}
		if (fXML && nCount)
			TextOutF(pOut, "   </PROGRAM-SEGMENTATION-COMPONENTS>\r\n");
	}
	if (nDurationFlag)
	{
		unsigned __int64 nDuration = BitReaderGet(pBits, 40);

		if (!pBits->fError)
		{
			if (fXML)
				TextOutF(pOut, "   <SEGMENTATION-DURATION>%I64u</SEGMENTATION-DURATION>\r\n", nDuration);
			else
				TextOutF(pOut, "  Segmentation Duration: %I64u (%.3f secs)\r\n", nDuration, (double)(__int64)nDuration / 90000.0);
		}
	}

	nUPIDType = GET(8);
	nUPIDLength = GET(8);
	if (nUPIDLength > BitReaderBytesLeft(pBits))
	{
		pBits->fError = TRUE;
		nUPIDLength = 0;
	}
	pUPID = pBits->pData + (pBits->nPos >> 3);
	pBits->nPos += nUPIDLength * 8;
	nTypeID = GET(8);
	nNumber = GET(8);
	nExpected = GET(8);
	if (fXML)
	{
		if (!pBits->fError)
		{
			TextOutF(pOut, "   <SEGMENTATION-TYPE-ID>%d</SEGMENTATION-TYPE-ID>\r\n   <NUMBER>%d</NUMBER>\r\n   <EXPECTED>%d</EXPECTED>\r\n   <UPID-TYPE>%d</UPID-TYPE>\r\n   <UPID>",
					 nTypeID, nNumber, nExpected, nUPIDType);
			FormatUPID(pOut, nUPIDType, pUPID, nUPIDLength, TRUE);
			TextOutF(pOut, "</UPID>\r\n");
		}
		TextOutF(pOut, "   </DESCRIPTOR>\r\n");
		return;
	}
	if (pBits->fError)
		return;
	TextOutF(pOut, "  Segmentation Type ID: 0x%02x", nTypeID);
	if (GetSegmentationTypeName(nTypeID) != NULL)
		TextOutF(pOut, " (%s)", GetSegmentationTypeName(nTypeID));
	TextOutF(pOut, " Number: %d Expected: %d\r\n", nNumber, nExpected);
	if (BitReaderBytesLeft(pBits) >= 2)		// added to the standard later, so often absent
	{
		int nSubNumber = GET(8);
		int nSubExpected = GET(8);

		TextOutF(pOut, "  Sub-segment Number: %d Expected: %d\r\n", nSubNumber, nSubExpected);
	}
	TextOutF(pOut, "  UPID Type: 0x%02x UPID: ", nUPIDType);
	FormatUPID(pOut, nUPIDType, pUPID, nUPIDLength, FALSE);
	TextOutF(pOut, "\r\n");
}

// One splice_descriptor(); pBits covers just its data
static void FormatSpliceDescriptor(PTEXTOUT pOut, int nTag, PBITREADER pBits, BOOL fXML)
{
	BYTE bIdentifier[4];

	switch(nTag)
	{
	case 0:		// avail_descriptor
		{
			unsigned int nAvailID;

			ReadIdentifier(pBits, bIdentifier);
			nAvailID = GET(32);
			if (pBits->fError)
				return;
			TextOutF(pOut, fXML ? "   <DESCRIPTOR>\r\n   <TYPE>PROVIDER AVAIL IDENTIFIER</TYPE>\r\n   <IDENTIFIER>" : " Descriptor: Avail. Identifier ");
			TextOutPrintable(pOut, bIdentifier, 4, fXML);
			TextOutF(pOut, fXML ? "</IDENTIFIER>\r\n   <PROVIDER-AVAIL-ID>%u</PROVIDER-AVAIL-ID>\r\n   </DESCRIPTOR>\r\n" : " Provider Avail ID: %u\r\n", nAvailID);
		}
		break;
	case 1:		// DTMF_descriptor
		{
			BYTE bDTMF[8];
			int nPreroll, nCount, i;

			ReadIdentifier(pBits, bIdentifier);
			nPreroll = GET(8);
			nCount = GET(3);
			GET(5);
			for (i = 0; i < nCount; i++)
				bDTMF[i] = (BYTE)GET(8);
			if (pBits->fError)
				return;
			TextOutF(pOut, fXML ? "   <DESCRIPTOR>\r\n   <TYPE>DTMF</TYPE>\r\n   <IDENTIFIER>" : " Descriptor: DTMF. Identifier: ");
			TextOutPrintable(pOut, bIdentifier, 4, fXML);
			TextOutF(pOut, fXML ? "</IDENTIFIER>\r\n   <PREROLL>%d</PREROLL>\r\n   <DTMF>" : " Preroll: %d DTMF: ", nPreroll);
			TextOutPrintable(pOut, bDTMF, nCount, fXML);
			TextOutF(pOut, fXML ? "</DTMF>\r\n   </DESCRIPTOR>\r\n" : "\r\n");
		}
		break;
	case 2:
		FormatSegmentationDescriptor(pOut, pBits, fXML);
		break;
	case 3:		// time_descriptor, not in 2.8.57
		{
			unsigned __int64 nSeconds;
			unsigned int nNanoseconds;
			int nOffset;

			ReadIdentifier(pBits, bIdentifier);
			nSeconds = BitReaderGet(pBits, 48);
			nNanoseconds = GET(32);
			nOffset = GET(16);
			if (pBits->fError)
				return;
			TextOutF(pOut, fXML ? "   <DESCRIPTOR>\r\n   <TYPE>TIME</TYPE>\r\n   <IDENTIFIER>" : " Descriptor: Time. Identifier: ");
			TextOutPrintable(pOut, bIdentifier, 4, fXML);
			TextOutF(pOut, fXML ? "</IDENTIFIER>\r\n   <TAI-SECONDS>%I64u</TAI-SECONDS>\r\n   <TAI-NS>%u</TAI-NS>\r\n   <UTC-OFFSET>%d</UTC-OFFSET>\r\n   </DESCRIPTOR>\r\n"
								: " TAI: %I64u.%09u UTC Offset: %d\r\n", nSeconds, nNanoseconds, nOffset);
		}
		break;
	default:
		if (!fXML)
		{
			TextOutF(pOut, " Descriptor: 0x%02x Data: ", nTag);
			TextOutHex(pOut, pBits->pData, pBits->nBits >> 3, "%02x");
			TextOutF(pOut, "\r\n");
		}
		break;
	}
}

// ------------------------------------------------------------------------------------
// The message

static BOOL FormatSpliceInfo(PTEXTOUT pOut, const BYTE * pSection, int nLength, BOOL fXML)
{
	BITREADER bits, * pBits = &bits;
	unsigned __int64 nPTSAdjustment, nTime;
	int nEncrypted, nTier, nCommandLength, nCommand, nCommandStart, nLoopLength;

	// The CRC isn't data
	BitReaderInit(pBits, pSection, nLength - 4);
	GET(8);			// table_id
	GET(4);			// section_syntax_indicator, private_indicator, sap_type
	GET(12);		// section_length
	GET(8);			// protocol_version
	nEncrypted = GET(1);
	GET(6);			// encryption_algorithm
	nPTSAdjustment = BitReaderGet(pBits, 33);
	GET(8);			// cw_index
	nTier = GET(12);
	nCommandLength = GET(12);
	nCommand = GET(8);
	if (pBits->fError)
		return FALSE;

	if (fXML)
	{
		TextOutF(pOut, "     <PTS-ADJUSTMENT>%I64u</PTS-ADJUSTMENT>\r\n", nPTSAdjustment);
		if (nTier != 0xfff)
			TextOutF(pOut, "     <TIER>%d</TIER>\r\n", nTier);
	}
	else if (nTier != 0xfff)
		TextOutF(pOut, "PTS Adjustment: %I64u Tier: %d\r\n", nPTSAdjustment, nTier);
	else
		TextOutF(pOut, "PTS Adjustment: %I64u\r\n", nPTSAdjustment);

	if (nEncrypted)
	{
		TextOutF(pOut, fXML ? "     <PACKET-TYPE>ENCRYPTED</PACKET-TYPE>\r\n" : "Encrypted packet\r\n");
		return TRUE;
	}

	nCommandStart = pBits->nPos;
	switch(nCommand)
	{
	case COMMAND_NULL:
		TextOutF(pOut, fXML ? "     <PACKET-TYPE>NULL</PACKET-TYPE>\r\n" : "Null\r\n");
		break;
	case COMMAND_SCHEDULE:
		FormatSpliceSchedule(pOut, pBits, fXML);
		break;
	case COMMAND_INSERT:
		FormatSpliceInsert(pOut, pBits, fXML);
		break;
	case COMMAND_TIME_SIGNAL:
		{
			BOOL fTime = ReadSpliceTime(pBits, &nTime);

			if (fXML)
				TextOutF(pOut, "     <PACKET-TYPE>TIME SIGNAL</PACKET-TYPE>\r\n");
			if (pBits->fError)
				break;
			if (!fTime)
			{
				if (!fXML)
					TextOutF(pOut, "Time Signal: immediate\r\n");
			}
			else if (fXML)
				TextOutF(pOut, "     <PTS-TIME>%I64u</PTS-TIME>\r\n", nTime);
			else
				TextOutF(pOut, "Time Signal: Time: %I64u (%.3f secs)\r\n", nTime, (double)(__int64)nTime / 90000.0);
		}
		break;
	case COMMAND_BANDWIDTH_RESERVATION:
		TextOutF(pOut, fXML ? "     <PACKET-TYPE>BANDWIDTH RESERVATION</PACKET-TYPE>\r\n" : "Bandwidth Reservation\r\n");
		break;
	case COMMAND_PRIVATE:
		TextOutF(pOut, fXML ? "     <PACKET-TYPE>PRIVATE COMMAND</PACKET-TYPE>\r\n" : "Private Command\r\n");
		break;
	default:
		TextOutF(pOut, fXML ? "     <PACKET-TYPE>0x%02x</PACKET-TYPE>\r\n" : "Unknown splice command type 0x%02x\r\n", nCommand);
		break;
	}
	if (pBits->fError)
		return FALSE;

	// 0xfff: from equipment that predates splice_command_length. The descriptors can then only be
	// found when the command has been read to its end.
	if (nCommandLength != 0xfff)
		pBits->nPos = nCommandStart + nCommandLength * 8;
	else if (nCommand == COMMAND_PRIVATE || (nCommand > COMMAND_BANDWIDTH_RESERVATION) || (nCommand > COMMAND_NULL && nCommand < COMMAND_SCHEDULE))
		return TRUE;
	if (pBits->nPos > pBits->nBits)
		return FALSE;

	nLoopLength = GET(16);
	if (pBits->fError || nLoopLength > BitReaderBytesLeft(pBits))
		return FALSE;
	while (nLoopLength >= 2)
	{
		BITREADER descriptor;
		int nTag = GET(8);
		int nDescriptorLength = GET(8);

		nLoopLength -= 2;
		if (nDescriptorLength > nLoopLength)
			return FALSE;
		BitReaderInit(&descriptor, pBits->pData + (pBits->nPos >> 3), nDescriptorLength);
		FormatSpliceDescriptor(pOut, nTag, &descriptor, fXML);
		if (descriptor.fError)
			return FALSE;
		pBits->nPos += nDescriptorLength * 8;
		nLoopLength -= nDescriptorLength;
	}
	return TRUE;
}

void FormatSCTE35Message(PTEXTOUT pOut, const BYTE * pSection, int nLength, const SCTE35ARRIVAL * pArrival, int nMessageNumber, BOOL fXML)
{
	const SYSTEMTIME * pLocal = &pArrival->stLocal;
	const SYSTEMTIME * pUTC = &pArrival->stUTC;
	const SYSTEMTIME * pStream = &pArrival->stStream;

	// 2.8.57 printed the milliseconds with %02d
	if (fXML)
	{
		TextOutF(pOut, "    <CUE-MESSAGE>\r\n     <MESSAGE-NUMBER>%d</MESSAGE-NUMBER>\r\n     <LOCAL-ARRIVAL-TIME>%02d:%02d:%02d;%03d</LOCAL-ARRIVAL-TIME>\r\n     <UTC-ARRIVAL-TIME>%02d:%02d:%02d;%03d</UTC-ARRIVAL-TIME>\r\n     <CRC-ERROR>%d</CRC-ERROR>\r\n",
				 nMessageNumber,
				 pLocal->wHour, pLocal->wMinute, pLocal->wSecond, pLocal->wMilliseconds,
				 pUTC->wHour, pUTC->wMinute, pUTC->wSecond, pUTC->wMilliseconds,
				 pArrival->fCRCError ? 1 : 0);
		if (pStream->wYear)
			TextOutF(pOut, "     <SYSTEM-TIME>%02d:%02d:%02d</SYSTEM-TIME>\r\n", pStream->wHour, pStream->wMinute, pStream->wSecond);
	}
	else
	{
		TextOutF(pOut, "%02d:%02d:%02d;%03d: ", pLocal->wHour, pLocal->wMinute, pLocal->wSecond, pLocal->wMilliseconds);
		if (pStream->wYear)
			TextOutF(pOut, "(Stream:%02d:%02d:%02d): ", pStream->wHour, pStream->wMinute, pStream->wSecond);
		if (pArrival->fCRCError)
			TextOutF(pOut, "*CRC* ");
	}

	if (FormatSpliceInfo(pOut, pSection, nLength, fXML) == FALSE)
		TextOutF(pOut, fXML ? "     <TRUNCATED>1</TRUNCATED>\r\n" : "\r\nTruncated message\r\n");

	if (fXML)
	{
		TextOutF(pOut, "     <RAW-MESSAGE>");
		TextOutHex(pOut, pSection, nLength, "0x%02x");
		TextOutF(pOut, "</RAW-MESSAGE>\r\n    </CUE-MESSAGE>");
	}
}
