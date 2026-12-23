// t2mi.c - DVB-T2 modulator interface (ETSI TS 102 773) to transport stream
//
// TS packets on the T2-MI PID -> T2-MI packets -> baseband frames of one PLP (EN 302 755) -> user
// packets. Both baseband modes are handled, with ISSY and deleted null packets. Differences from
// 2.8.57: CRC-32, continuity and SYNCD are checked, so damage costs a packet or two instead of
// leaving the output out of step, and deleted null packets are put back.
#include <windows.h>
#include "t2mi.h"

static DWORD CRC32MPEG(const BYTE * p, int n)
{
	static DWORD dwTable[256];
	DWORD dwCRC = 0xffffffff;

	if (dwTable[255] == 0)
	{
		int i, j;

		for (i = 0; i < 256; i++)
		{
			DWORD dw = (DWORD)i << 24;

			for (j = 0; j < 8; j++)
				dw = (dw & 0x80000000) ? (dw << 1) ^ 0x04c11db7 : dw << 1;
			dwTable[i] = dw;
		}
	}
	while (n-- > 0)
		dwCRC = (dwCRC << 8) ^ dwTable[(dwCRC >> 24) ^ *p++];
	return dwCRC;
}

static BYTE CRC8(const BYTE * p, int n)
{
	BYTE bCRC = 0;
	int i;

	while (n-- > 0)
	{
		bCRC ^= *p++;
		for (i = 0; i < 8; i++)
			bCRC = (BYTE)((bCRC & 0x80) ? (bCRC << 1) ^ 0xd5 : bCRC << 1);
	}
	return bCRC;
}

void T2MI_Setup(PT2MI t, int nPID, int nPLP, int nStreamID)
{
	int i;

	if (t->pOutput != NULL)
		LocalFree(t->pOutput);
	memset(t, 0, sizeof(*t));
	t->nPID = nPID;
	t->nPLP = nPLP;
	t->nStreamID = nStreamID;
	t->nTSContinuity = -1;
	for (i = 0; i < 8; i++)
		t->nPacketCount[i] = -1;
}

static BYTE * ReserveOutput(PT2MI t, int nBytes)
{
	BYTE * p;

	if (t->nOutputRead > 0 && t->nOutputFill + nBytes > t->nOutputSize)
	{
		memmove(t->pOutput, t->pOutput + t->nOutputRead, t->nOutputFill - t->nOutputRead);
		t->nOutputFill -= t->nOutputRead;
		t->nOutputRead = 0;
	}
	if (t->nOutputFill + nBytes > t->nOutputSize)
	{
		int nNewSize = max(t->nOutputSize * 2, 188 * 1024);

		if (nNewSize > T2MI_MAX_OUTPUT)
			nNewSize = T2MI_MAX_OUTPUT;
		if (t->nOutputFill + nBytes > nNewSize)
			return NULL;
		p = LocalAlloc(LMEM_FIXED, nNewSize);
		if (p == NULL)
			return NULL;
		if (t->pOutput != NULL)
		{
			memcpy(p, t->pOutput, t->nOutputFill);
			LocalFree(t->pOutput);
		}
		t->pOutput = p;
		t->nOutputSize = nNewSize;
	}
	p = t->pOutput + t->nOutputFill;
	t->nOutputFill += nBytes;
	return p;
}

// One user packet: nSkip bytes before the 187 useful ones, then a count of deleted null packets if fNPD
static void OutputUnit(PT2MI t, const BYTE * pUnit, int nSkip, int nUnit, BOOL fNPD)
{
	BYTE * p;

	if (fNPD)
	{
		int nNulls = pUnit[nUnit - 1];

		while (nNulls-- > 0 && (p = ReserveOutput(t, 188)) != NULL)
		{
			memset(p, 0xff, 188);
			p[0] = 0x47;
			p[1] = 0x1f;
			p[3] = 0x10;
		}
	}
	if ((p = ReserveOutput(t, 188)) != NULL)
	{
		p[0] = 0x47;
		memcpy(p + 1, pUnit + nSkip, 187);
	}
}

// p points to the 10 byte BBHEADER. fLook only checks if there is a PAT in the frame.
static BOOL BasebandFrame(PT2MI t, const BYTE * p, int nLength, BOOL fLook)
{
	int nMode, nDFL, nSyncD, nUnit, nSkip, nPosition;
	BOOL fNPD;
	const BYTE * pData = p + 10;

	if (nLength < 10)
		return FALSE;
	nMode = CRC8(p, 9) ^ p[9];				// 0 = normal, 1 = high efficiency
	if (nMode > 1)
	{
		t->nUnitFill = 0;
		t->nPacketsLost++;
		return FALSE;
	}
	if ((p[0] & 0xc0) != 0xc0)				// not a transport stream (GSE, GFPS, GCS)
		return FALSE;
	fNPD = (p[0] & 0x04) != 0;
	nDFL = (p[4] << 8 | p[5]) / 8;
	nSyncD = p[7] << 8 | p[8];
	if (nDFL > nLength - 10)
	{
		t->nUnitFill = 0;
		t->nPacketsLost++;
		return FALSE;
	}
	if (nMode == 1)
	{
		nSkip = 0;							// the sync byte isn't sent, ISSY is in the header
		nUnit = 187;
	}
	else
	{
		nSkip = 1;							// CRC-8 of the previous packet replaces the sync byte
		nUnit = 188;
		if (p[0] & 0x08)
			nUnit += 3;						// ISSY
	}
	if (fNPD)
		nUnit++;

	nPosition = nSyncD == 0xffff ? nDFL : nSyncD / 8;
	if (nPosition > nDFL)
	{
		t->nUnitFill = 0;
		return FALSE;
	}
	if (fLook)
	{
		for (; nDFL - nPosition >= nUnit; nPosition += nUnit)
		{
			if ((pData[nPosition + nSkip] & 0x1f) == 0 && pData[nPosition + nSkip + 1] == 0)
				return TRUE;
		}
		return FALSE;
	}
	if (t->nUnitFill > 0)
	{
		if (t->nUnitFill + nPosition > nUnit || (nSyncD != 0xffff && t->nUnitFill + nPosition != nUnit))
			t->nUnitFill = 0;				// doesn't belong to what we have
		else
		{
			memcpy(t->bUnit + t->nUnitFill, pData, nPosition);
			t->nUnitFill += nPosition;
			if (t->nUnitFill == nUnit)
			{
				OutputUnit(t, t->bUnit, nSkip, nUnit, fNPD);
				t->nUnitFill = 0;
			}
		}
	}
	if (nSyncD == 0xffff)
		return TRUE;
	while (nDFL - nPosition >= nUnit)
	{
		OutputUnit(t, pData + nPosition, nSkip, nUnit, fNPD);
		nPosition += nUnit;
	}
	t->nUnitFill = nDFL - nPosition;
	memcpy(t->bUnit, pData + nPosition, t->nUnitFill);
	return TRUE;
}

static void ParsePackets(PT2MI t)
{
	int nOffset = 0;

	while (t->nPacketFill - nOffset >= 6)
	{
		const BYTE * p = t->bPacket + nOffset;
		int nPayload = ((p[4] << 8 | p[5]) + 7) / 8;
		int nSize = 6 + nPayload + 4;
		int nStreamID = p[3] & 7;

		if (t->nPacketFill - nOffset < nSize)
			break;
		nOffset += nSize;
		if (CRC32MPEG(p, nSize) != 0)
		{
			t->nBadCRC++;
			continue;						// shows as a gap in the packet count
		}
		if (t->nPacketCount[nStreamID] != -1)
		{
			int nMissing = (p[1] - t->nPacketCount[nStreamID] - 1) & 0xff;

			if (nMissing && (t->nStreamID == -1 || t->nStreamID == nStreamID))
			{
				t->nPacketsLost += nMissing;
				t->nUnitFill = 0;
			}
		}
		t->nPacketCount[nStreamID] = p[1];
		if (t->nStreamID == -1)
			t->nStreamID = nStreamID;
		if (p[0] != 0x00 || nStreamID != t->nStreamID || nPayload < 3)
			continue;						// timestamps, L1 signalling and so on
		t->bPLPSeen[p[7]] = 1;
		if (t->nPLP == -1)
		{
			// Without a PAT anywhere use what there is after about 10 seconds
			if (!BasebandFrame(t, p + 9, nPayload - 3, TRUE) && ++t->nFramesTried < 2000)
				continue;
			t->nPLP = p[7];
		}
		if (p[7] == t->nPLP)
			BasebandFrame(t, p + 9, nPayload - 3, FALSE);
	}
	if (nOffset > 0)
	{
		t->nPacketFill -= nOffset;
		memmove(t->bPacket, t->bPacket + nOffset, t->nPacketFill);
	}
}

static void AddBytes(PT2MI t, const BYTE * p, int n)
{
	// ParsePackets always leaves less than one T2-MI packet, so n <= 184 fits
	memcpy(t->bPacket + t->nPacketFill, p, n);
	t->nPacketFill += n;
	ParsePackets(t);
}

void T2MI_Packets(PT2MI t, const BYTE * pTS, int nLength)
{
	for (; nLength >= 188; pTS += 188, nLength -= 188)
	{
		int nStart = 4, nContinuity = pTS[3] & 0x0f;

		if (pTS[0] != 0x47 || ((pTS[1] & 0x1f) << 8 | pTS[2]) != t->nPID)
			continue;
		if ((pTS[3] & 0x10) == 0)
			continue;						// no payload
		if (pTS[3] & 0x20)
			nStart = 5 + pTS[4];
		if ((pTS[1] & 0x80) || (pTS[3] & 0xc0) || nStart >= 188)
		{
			t->fSynced = FALSE;
			continue;
		}
		if (t->nTSContinuity == nContinuity)
			continue;						// repeated packet
		if (t->nTSContinuity != -1 && nContinuity != ((t->nTSContinuity + 1) & 0x0f))
			t->fSynced = FALSE;
		t->nTSContinuity = nContinuity;

		if (pTS[1] & 0x40)
		{
			int nPointer = pTS[nStart++];

			if (nStart + nPointer >= 188)
			{
				t->fSynced = FALSE;
				continue;
			}
			if (t->fSynced)
				AddBytes(t, pTS + nStart, nPointer);
			t->nPacketFill = 0;				// anything left doesn't end where the next one starts
			t->fSynced = TRUE;
			nStart += nPointer;
		}
		if (t->fSynced)
			AddBytes(t, pTS + nStart, 188 - nStart);
	}
}

int T2MI_Read(PT2MI t, BYTE ** ppTS, int nMaximum)
{
	int nBytes = min(t->nOutputFill - t->nOutputRead, nMaximum / 188 * 188);

	if (nBytes == 0)
	{
		t->nOutputFill = t->nOutputRead = 0;
		return 0;
	}
	*ppTS = t->pOutput + t->nOutputRead;
	t->nOutputRead += nBytes;
	return nBytes;
}
