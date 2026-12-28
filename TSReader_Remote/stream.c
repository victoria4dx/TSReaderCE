// stream.c - leaves out parts of a live stream when the network is too slow (TSReader CE)
//
// Always whole groups of pictures: from one random access point to another one. The player then shows the last picture a little longer
// instead of broken ones
#include <windows.h>
#include <string.h>
#include "stream.h"

#define PACKET 188

#define DROP_TIME 2500				// ms: from here on the next group is left out
#define DROP_BYTES (8 * 1024 * 1024)
#define RESUME_TIME 1000			// and from here on they are sent again
#define RESUME_BYTES (2 * 1024 * 1024)
#define HARD_TIME 8000				// no random access point for a long time: stop in the middle of a group
#define HARD_BYTES (16 * 1024 * 1024)

// Payload of a packet, NULL if it has none
static const BYTE * GetPayload(const BYTE * pPacket, int * pnLength)
{
	int nOffset = 4;

	if (!(pPacket[3] & 0x10))
		return NULL;
	if (pPacket[3] & 0x20)
		nOffset += 1 + pPacket[4];
	if (nOffset >= PACKET)
		return NULL;
	*pnLength = PACKET - nOffset;
	return pPacket + nOffset;
}

// A section that starts in this packet and is complete in it. The tables of the live stream are that small
static const BYTE * GetSection(const BYTE * pPacket, BYTE bTable, int * pnLength)
{
	int nPayload, nSection;
	const BYTE * p = GetPayload(pPacket, &nPayload);

	if (p == NULL || !(pPacket[1] & 0x40) || p[0] + 1 + 3 > nPayload)
		return NULL;
	nPayload -= p[0] + 1;
	p += p[0] + 1;
	nSection = 3 + ((p[1] & 0x0f) << 8 | p[2]);
	if (p[0] != bTable || nSection > nPayload || nSection < 12)
		return NULL;
	*pnLength = nSection - 4;		// without the CRC
	return p;
}

static void ReadPAT(STREAMFILTER * p, const BYTE * pPacket)
{
	int nLength, i;
	const BYTE * pSection = GetSection(pPacket, 0, &nLength);

	for (i = 8; pSection != NULL && i + 4 <= nLength; i += 4)
		if (pSection[i] != 0 || pSection[i + 1] != 0)
		{
			int nPID = (pSection[i + 2] & 0x1f) << 8 | pSection[i + 3];

			if (nPID != p->nProgramPID)
				p->fTables = FALSE;
			p->nProgramPID = nPID;
			break;
		}
}

static void ReadPMT(STREAMFILTER * p, const BYTE * pPacket)
{
	int nLength, i;
	const BYTE * pSection = GetSection(pPacket, 2, &nLength);

	if (pSection == NULL)
		return;
	p->nVideoPID = p->nAudioPID = 0;
	for (i = 12 + ((pSection[10] & 0x0f) << 8 | pSection[11]); i + 5 <= nLength; i += 5 + ((pSection[i + 3] & 0x0f) << 8 | pSection[i + 4]))
	{
		int nPID = (pSection[i + 1] & 0x1f) << 8 | pSection[i + 2];

		switch (pSection[i])
		{
		case 0x01:
		case 0x02:
		case 0x1b:					// H.264
		case 0x24:					// H.265
			if (p->nVideoPID == 0)
				p->nVideoPID = nPID;
			break;
		case 0x03:
		case 0x04:
		case 0x06:					// AC-3, the only one with it that is sent
		case 0x0f:					// AAC
		case 0x11:
		case 0x81:
			if (p->nAudioPID == 0)
				p->nAudioPID = nPID;
			break;
		}
	}
	p->fTables = TRUE;
}

int Stream_FindStart(STREAMFILTER * p, const BYTE * pData, int nLength)
{
	int nTables = -1, nFound = -1, i;

	for (i = 0; i + PACKET <= nLength; i += PACKET)
	{
		const BYTE * pPacket = pData + i;
		int nPID = (pPacket[1] & 0x1f) << 8 | pPacket[2];

		if (pPacket[0] != 0x47)
			continue;
		if (nPID == 0 || (nPID == p->nProgramPID && nPID != 0))
		{
			if (nPID == 0)
				ReadPAT(p, pPacket);
			else
				ReadPMT(p, pPacket);
			if (nTables < 0)
				nTables = i;
			continue;
		}
		// The original quality has a packet without data in front of the picture for the mark
		if (nFound < 0 && ((pPacket[1] & 0x40) || (pPacket[3] & 0x30) == 0x20))
		{
			BOOL fRandomAccess = (pPacket[3] & 0x20) && pPacket[4] > 0 && (pPacket[5] & 0x40);

			// Without video every start of a packet of the audio will do
			if (p->fTables && p->nVideoPID == 0 ? nPID == p->nAudioPID : fRandomAccess && (!p->fTables || nPID == p->nVideoPID))
				nFound = nTables >= 0 ? nTables : i;
		}
		nTables = -1;
	}
	return nFound;
}

void Stream_Filter(STREAMFILTER * p, const BYTE * pData, int nLength, DWORD dwWaiting, DWORD dwBytes, int * pnStart, int * pnLength)
{
	int nFound = Stream_FindStart(p, pData, nLength);

	*pnStart = 0;
	*pnLength = nLength;
	if (!p->fDropping)
	{
		if (nFound >= 0 && (dwWaiting > DROP_TIME || dwBytes > DROP_BYTES))
			*pnLength = nFound;		// the end of the last group still goes out
		else if (dwWaiting > HARD_TIME || dwBytes > HARD_BYTES)
			*pnLength = 0;
		else
			return;
		p->fDropping = TRUE;
		p->dwDropped++;
	}
	else if (nFound >= 0 && dwWaiting < RESUME_TIME && dwBytes < RESUME_BYTES)
	{
		p->fDropping = FALSE;
		*pnStart = nFound;
		*pnLength = nLength - nFound;
	}
	else
		*pnLength = 0;
}
