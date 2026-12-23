// scte104.c
//
// SCTE-104 messages from the ancillary data of a video signal, carried in a transport stream as
// SMPTE ST 2038. 2.8.57's SCTE-104 monitor never got past writing the raw words to the debugger,
// and compared all 10 bits of the DID, so it couldn't match a stream with parity bits. This follows
// ANSI/SCTE 104, SMPTE ST 2010 (SCTE-104 in ancillary data) and SMPTE ST 2038.

#include <windows.h>
#include <stdio.h>
#include "scte35.h"

#define GET(n) ((unsigned int)BitReaderGet(pBits, n))

// ------------------------------------------------------------------------------------
// SMPTE ST 2038 / ST 2010

void ParseSMPTE2038(PSCTE104ASSEMBLER pAssembler, const BYTE * pData, int nLength, td_SCTE104Message pCallback, void * pContext)
{
	BITREADER bits, * pBits = &bits;

	BitReaderInit(pBits, pData, nLength);
	while (BitReaderBytesLeft(pBits) >= 9)		// header with no data words
	{
		SCTE104POSITION position;
		BYTE bWords[255];
		int nDID, nSDID, nCount, nWord, nSum, i;

		if (GET(6) != 0)
			return;		// stuffing
		position.fCColor = GET(1);
		position.nLine = GET(11);
		position.nHorizontalOffset = GET(12);
		nDID = GET(10);
		nSDID = GET(10);
		nCount = GET(10);
		nSum = (nDID & 0x1ff) + (nSDID & 0x1ff) + (nCount & 0x1ff);
		nCount &= 0xff;		// the top two bits are parity
		for (i = 0; i < nCount; i++)
		{
			nWord = GET(10);
			nSum += nWord & 0x1ff;
			bWords[i] = (BYTE)nWord;
		}
		nWord = GET(10);
		if (pBits->fError)
			return;
		position.fChecksumError = (nWord & 0x1ff) != (nSum & 0x1ff);
		while ((pBits->nPos & 7) != 0)
			GET(1);

		if ((nDID & 0xff) != SCTE104_VANC_DID || (nSDID & 0xff) != SCTE104_VANC_SDID || nCount < 1)
			continue;

		// The payload descriptor: version 01 in bits 4-3, continued_pkt bit 2, following_pkt
		// bit 1, duplicate_msg bit 0
		if ((bWords[0] & 0x18) != 0x08)
			continue;
		if ((bWords[0] & 0x04) == 0)
			pAssembler->nFillPtr = 0;
		else if (pAssembler->nFillPtr == 0)
			continue;		// the start was missed
		if (pAssembler->nFillPtr + nCount - 1 > MAX_SCTE104_MESSAGE)
		{
			pAssembler->nFillPtr = 0;
			continue;
		}
		memcpy(&pAssembler->bMessage[pAssembler->nFillPtr], &bWords[1], nCount - 1);
		pAssembler->nFillPtr += nCount - 1;
		if ((bWords[0] & 0x02) == 0)
		{
			if (pAssembler->nFillPtr > 0)
				pCallback(pAssembler->bMessage, pAssembler->nFillPtr, &position, pContext);
			pAssembler->nFillPtr = 0;
		}
	}
}

// ------------------------------------------------------------------------------------
// SCTE-104

static const char * GetSCTE104OperationName(int nOperation)
{
	switch(nOperation)
	{
	case 0x0000:	return "general_response";
	case 0x0001:	return "init_request";
	case 0x0002:	return "init_response";
	case 0x0003:	return "alive_request";
	case 0x0004:	return "alive_response";
	case 0x0007:	return "inject_response";
	case 0x0008:	return "inject_complete_response";
	case 0x0009:	return "config_request";
	case 0x000a:	return "config_response";
	case 0x000b:	return "provisioning_request";
	case 0x000c:	return "provisioning_response";
	case 0x000f:	return "fault_request";
	case 0x0010:	return "fault_response";
	case 0x0011:	return "AS_alive_request";
	case 0x0012:	return "AS_alive_response";
	case 0x0100:	return "inject_section_data_request";
	case 0x0101:	return "splice_request";
	case 0x0102:	return "splice_null_request";
	case 0x0103:	return "start_schedule_download_request";
	case 0x0104:	return "time_signal_request";
	case 0x0105:	return "transmit_schedule_request";
	case 0x0106:	return "component_mode_DPI_request";
	case 0x0107:	return "encrypted_DPI_request";
	case 0x0108:	return "insert_descriptor_request";
	case 0x0109:	return "insert_DTMF_descriptor_request";
	case 0x010a:	return "insert_avail_descriptor_request";
	case 0x010b:	return "insert_segmentation_descriptor_request";
	case 0x010c:	return "proprietary_command_request";
	case 0x010d:	return "schedule_component_mode_request";
	case 0x010e:	return "schedule_definition_data_request";
	case 0x010f:	return "insert_tier_data_request";
	case 0x0110:	return "insert_time_descriptor";
	}
	return "unknown";
}

static void FormatOperation(PTEXTOUT pOut, int nOperation, const BYTE * pData, int nLength)
{
	static const char * szInsertTypes[] = {"reserved", "spliceStart_normal", "spliceStart_immediate", "spliceEnd_normal", "spliceEnd_immediate", "splice_cancel"};
	BITREADER bits, * pBits = &bits;
	BOOL fDecoded = FALSE;

	TextOutF(pOut, " Operation 0x%04x %s\r\n", nOperation, GetSCTE104OperationName(nOperation));
	BitReaderInit(pBits, pData, nLength);
	switch(nOperation)
	{
	case 0x0101:
		if (nLength >= 14)
		{
			int nType = GET(8);
			unsigned int nEventID = GET(32);
			int nProgram = GET(16);
			int nPreroll = GET(16);
			int nDuration = GET(16);
			int nAvail = GET(8);
			int nExpected = GET(8);
			int nAutoReturn = GET(8);

			TextOutF(pOut, "  Type: %d (%s) Event ID: %u (0x%08x) Unique Program ID: %d\r\n"
						   "  Pre-roll: %d ms Break Duration: %d.%d secs Avail: %d Expected: %d Auto Return: %d\r\n",
					 nType, nType <= 5 ? szInsertTypes[nType] : szInsertTypes[0], nEventID, nEventID, nProgram,
					 nPreroll, nDuration / 10, nDuration % 10, nAvail, nExpected, nAutoReturn);
			fDecoded = TRUE;
		}
		break;
	case 0x0102:
		fDecoded = nLength == 0;
		break;
	case 0x0104:
		if (nLength >= 2)
		{
			TextOutF(pOut, "  Pre-roll: %d ms\r\n", GET(16));
			fDecoded = TRUE;
		}
		break;
	case 0x0109:
		if (nLength >= 2 && pData[1] <= nLength - 2)
		{
			TextOutF(pOut, "  Pre-roll: %d.%d secs DTMF: ", pData[0] / 10, pData[0] % 10);
			TextOutPrintable(pOut, &pData[2], pData[1], FALSE);
			TextOutF(pOut, "\r\n");
			fDecoded = TRUE;
		}
		break;
	case 0x010a:
		if (nLength >= 1 && pData[0] * 4 <= nLength - 1)
		{
			int nCount = GET(8);

			while (nCount-- > 0)
				TextOutF(pOut, "  Provider Avail ID: %u\r\n", GET(32));
			fDecoded = TRUE;
		}
		break;
	case 0x010b:
		if (nLength >= 9 && pData[8] + 18 <= nLength)
		{
			unsigned int nEventID = GET(32);
			int nCancel = GET(8);
			int nDuration = GET(16);
			int nUPIDType = GET(8);
			int nUPIDLength = GET(8);
			const BYTE * p = &pData[9 + nUPIDLength];

			TextOutF(pOut, "  Segmentation Event ID: %u (0x%08x)%s Duration: %d secs\r\n  UPID Type: 0x%02x UPID: ", nEventID, nEventID, nCancel ? " cancel" : "", nDuration, nUPIDType);
			TextOutHex(pOut, &pData[9], nUPIDLength, "%02x");
			TextOutF(pOut, "\r\n  Segmentation Type ID: 0x%02x Number: %d Expected: %d Duration Extension Frames: %d\r\n", p[0], p[1], p[2], p[3]);
			TextOutF(pOut, "  Delivery Not Restricted: %d Web Delivery: %d No Regional Blackout: %d Archive Allowed: %d Device Restrictions: %d\r\n", p[4], p[5], p[6], p[7], p[8]);
			fDecoded = TRUE;
		}
		break;
	case 0x010f:
		if (nLength >= 2)
		{
			TextOutF(pOut, "  Tier: %d\r\n", GET(16) & 0xfff);
			fDecoded = TRUE;
		}
		break;
	case 0x0110:
		if (nLength >= 12)
		{
			unsigned __int64 nSeconds = BitReaderGet(pBits, 48);
			unsigned int nNanoseconds = GET(32);
			int nOffset = GET(16);

			TextOutF(pOut, "  TAI: %I64u.%09u UTC Offset: %d\r\n", nSeconds, nNanoseconds, nOffset);
			fDecoded = TRUE;
		}
		break;
	}
	if (!fDecoded && nLength > 0)
	{
		TextOutF(pOut, "  Data: ");
		TextOutHex(pOut, pData, nLength, "%02x");
		TextOutF(pOut, "\r\n");
	}
}

void FormatSCTE104Message(PTEXTOUT pOut, const BYTE * pMessage, int nLength)
{
	BITREADER bits, * pBits = &bits;
	int nOperation, nSize;

	BitReaderInit(pBits, pMessage, nLength);
	nOperation = GET(16);
	nSize = GET(16);
	if (pBits->fError || nSize < 4)
	{
		TextOutF(pOut, "Truncated message\r\n");
		return;
	}
	if (nSize < nLength)
	{
		nLength = nSize;		// anything after it is padding
		pBits->nBits = nLength * 8;
	}

	if (nOperation != 0xffff)
	{
		// single_operation_message()
		int nResult = GET(16);
		int nExtension = GET(16);
		int nProtocol = GET(8);
		int nAS = GET(8);
		int nNumber = GET(8);
		int nDPIPID = GET(16);

		if (!pBits->fError)
		{
			TextOutF(pOut, "Message %d Protocol Version: %d AS Index: %d DPI PID Index: %d Result: %d/%d\r\n", nNumber, nProtocol, nAS, nDPIPID, nResult, nExtension);
			FormatOperation(pOut, nOperation, pMessage + (pBits->nPos >> 3), BitReaderBytesLeft(pBits));
		}
	}
	else
	{
		// multiple_operation_message()
		int nProtocol = GET(8);
		int nAS = GET(8);
		int nNumber = GET(8);
		int nDPIPID = GET(16);
		int nSCTE35Protocol = GET(8);
		int nTimeType = GET(8);
		int nOperations;

		if (!pBits->fError)
			TextOutF(pOut, "Message %d Protocol Version: %d AS Index: %d DPI PID Index: %d SCTE-35 Protocol: %d", nNumber, nProtocol, nAS, nDPIPID, nSCTE35Protocol);
		switch(nTimeType)
		{
		case 1:
			{
				unsigned int nSeconds = GET(32);
				int nMicroseconds = GET(16);

				TextOutF(pOut, " Time: UTC %u secs %d us", nSeconds, nMicroseconds);
			}
			break;
		case 2:
			{
				int nHours = GET(8);
				int nMinutes = GET(8);
				int nSeconds = GET(8);
				int nFrames = GET(8);

				TextOutF(pOut, " Time: VITC %02d:%02d:%02d:%02d", nHours, nMinutes, nSeconds, nFrames);
			}
			break;
		case 3:
			{
				int nGPI = GET(8);
				int nEdge = GET(8);

				TextOutF(pOut, " Time: GPI %d edge %d", nGPI, nEdge);
			}
			break;
		}
		TextOutF(pOut, "\r\n");
		nOperations = GET(8);
		while (nOperations-- > 0 && !pBits->fError)
		{
			int nDataLength;

			nOperation = GET(16);
			nDataLength = GET(16);
			if (nDataLength > BitReaderBytesLeft(pBits))
				pBits->fError = TRUE;
			if (pBits->fError)
				break;
			FormatOperation(pOut, nOperation, pMessage + (pBits->nPos >> 3), nDataLength);
			pBits->nPos += nDataLength * 8;
		}
	}
	if (pBits->fError || nSize > nLength)
		TextOutF(pOut, "Truncated message\r\n");
}
