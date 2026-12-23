// record_257.c - ALP files and splitting on continuity errors for the recording of a program or the entire mux
#include <windows.h>
#include <commctrl.h>
#include "TSReader.h"
#include "ui_257.h"
#include "record_257.h"

extern PVARIABLES v;
extern PTSPARSERVARIABLES tv;

// ------------------------------------------------------------------------------------
// ALP: the link layer of ATSC 3.0 (A/330) for MPEG-2 transport streams. NULL packets are only counted, the sync byte
// is left out, and packets with the same header (except for the counter) share it. ALPTStoTS.exe converts it back.

#define ALP_MAX_PACKETS 15
#define ALP_MAX_NULLS 127

static struct
{
	HANDLE hFile;
	int nNULLs;				// in front of the packets
	int nPackets;
	int nFill;
	BYTE bLast[4];			// header of the last packet
	BYTE bPackets[ALP_MAX_PACKETS * 187];
} alp = {INVALID_HANDLE_VALUE};

static BOOL WriteALPPacket(DWORD * pdwWritten)
{
	BYTE bOutput[2 + sizeof(alp.bPackets)];
	int nLength = 0;
	DWORD dwWritten;
	BOOL fOK;

	if (alp.nPackets == 0 && alp.nNULLs == 0)
		return TRUE;
	bOutput[nLength++] = 0xe0 | (alp.nPackets << 1);				// type 7: MPEG-2 TS
	if (alp.nNULLs || alp.nPackets > 1)
	{
		bOutput[0] |= 1;											// additional header
		bOutput[nLength++] = (alp.nPackets > 1 ? 0x80 : 0) | alp.nNULLs;	// headers are left out, number of NULL packets
	}
	memcpy(&bOutput[nLength], alp.bPackets, alp.nFill);
	nLength += alp.nFill;
	alp.nPackets = alp.nNULLs = alp.nFill = 0;
	fOK = WriteRecordData(alp.hFile, bOutput, nLength, &dwWritten);
	*pdwWritten += dwWritten;
	return fOK;
}

BOOL Record_IsALP(HANDLE hFile)
{
	return alp.hFile != INVALID_HANDLE_VALUE && alp.hFile == hFile;
}

BOOL Record_WriteALP(HANDLE hFile, BYTE * pData, DWORD dwLength, DWORD * pdwWritten)
{
	DWORD dwPacket = tv->nPacketLength > 188 && dwLength % tv->nPacketLength == 0 ? tv->nPacketLength : 188;
	DWORD dwPosition;
	BOOL fOK = TRUE;

	*pdwWritten = 0;
	for (dwPosition = 0; dwPosition + 188 <= dwLength; dwPosition += dwPacket)
	{
		BYTE * p = pData + dwPosition;

		if ((p[1] & 0x1f) == 0x1f && p[2] == 0xff)
		{
			if (alp.nPackets || alp.nNULLs == ALP_MAX_NULLS)
				fOK &= WriteALPPacket(pdwWritten);
			alp.nNULLs++;
			continue;
		}
		if (alp.nPackets)
		{
			// The reader counts the counter up by itself
			BOOL fSame = p[1] == alp.bLast[1] && p[2] == alp.bLast[2] && ((p[3] ^ alp.bLast[3]) & 0xf0) == 0
						 && (p[3] & 0x0f) == ((alp.bLast[3] + 1) & 0x0f);

			if (!fSame || alp.nPackets == ALP_MAX_PACKETS)
				fOK &= WriteALPPacket(pdwWritten);
		}
		if (alp.nPackets)
		{
			memcpy(&alp.bPackets[alp.nFill], p + 4, 184);
			alp.nFill += 184;
		}
		else
		{
			memcpy(alp.bPackets, p + 1, 187);
			alp.nFill = 187;
		}
		memcpy(alp.bLast, p, 4);
		alp.nPackets++;
	}
	return fOK;
}

// ------------------------------------------------------------------------------------
// Splitting

static signed char cContinuity[8192];	// of the last packet; -1: none yet in this file
static DWORD dwFileOpened;

void Record_FileOpened(HANDLE hFile)
{
	memset(cContinuity, -1, sizeof(cContinuity));
	dwFileOpened = GetTickCount();
	alp.nPackets = alp.nNULLs = alp.nFill = 0;
	alp.hFile = v->fRecordALPTS && (v->fRecordAllTS || !v->fRecordProgramStream) && tv->nPacketLength >= 188 ? hFile : INVALID_HANDLE_VALUE;
}

void Record_FileClosing(HANDLE hFile)
{
	DWORD dwWritten = 0;

	if (Record_IsALP(hFile))
	{
		WriteALPPacket(&dwWritten);
		alp.hFile = INVALID_HANDLE_VALUE;
	}
}

// Recordings from the command line have the file name that was asked for unless they are split anyway
BOOL Record_SplitsOnCCError()
{
	return v->fSplitRecordingOnCCError && !v->fRecordDialogStreamOnly && (v->fSplitRecord || v->nAutoRecord == AUTO_RECORD_NONE)
		   && (v->fRecordAllTS || !v->fRecordProgramStream);
}

BOOL Record_IsRecordedPID(int nPID)
{
	int i;

	if (nPID == v->nRecordVideoPID || nPID == v->nRecordPCRPID)
		return TRUE;
	for (i = 0; i < MAX_AUDIO_STREAMS && v->nRecordAudioPID[i] != 0x1fff; i++)
	{
		if (v->nRecordAudioPID[i] == nPID)
			return TRUE;
	}
	for (i = 0; i < MAX_OTHER_STREAMS && v->nRecordOtherPID[i] != 0x1fff; i++)
	{
		if (v->nRecordOtherPID[i] == nPID)
			return TRUE;
	}
	return FALSE;
}

BOOL Record_IsCCError(int nPID, BYTE * pPacket)
{
	int nPrevious, nContinuity;

	if (nPID == 0x1fff || tv->nPacketLength < 188 || v->nIgnoreContinuityErrors[nPID])
		return FALSE;
	if (!(pPacket[3] & 0x10))		// no payload, the counter stays
		return FALSE;
	nPrevious = cContinuity[nPID];
	nContinuity = pPacket[3] & 0x0f;
	cContinuity[nPID] = nContinuity;
	if (nPrevious == -1 || nContinuity == nPrevious || nContinuity == ((nPrevious + 1) & 0x0f))
		return FALSE;
	if ((pPacket[3] & 0x20) && pPacket[4] && (pPacket[5] & 0x80))
		return FALSE;				// the stream says so itself
	// The other PIDs have a gap at the same place, and a bad signal shouldn't fill the disk with tiny files
	return GetTickCount() - dwFileOpened >= 1000;
}
