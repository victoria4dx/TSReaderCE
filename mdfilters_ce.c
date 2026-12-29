// mdfilters_ce.c - which plugin gets which packets (TSReader CE)
//
// The rules (any number of filters for each plugin, the PIDs for the whole stream, a check of what a plugin gives back) are those of the
// plugin host by vempireblitz-dev, https://github.com/vempireblitz-dev/TSReader (GPL-3.0).
//
// Plugins start and stop filters whenever they like, in the thread of the window or in one of their own, and may wait for the window
// in a callback. So nothing is locked while a callback runs: the parser thread works with a copy of the table, and asks before each call
// whether the filter still exists
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include "mdfilters_ce.h"

#define MPEG_LENGTH 188
#define DSS_LENGTH 131
#define MAX_BLOCK (188 * 698)			// TS_BUFFER_SIZE

typedef struct tagMDFILTER
{
	int nNumber;						// 0: free
	int nPlugin, nFilterID, nPID;
	int nSlot;
	MDFILTER_CALLBACK Callback;
} MDFILTER;

static MDFILTER filter[MAX_MD_FILTERS];
static SRWLOCK lock = SRWLOCK_INIT;
static int nLastNumber;
static volatile LONG nChanges;

// Of the parser thread
static MDFILTER copy[MAX_MD_FILTERS];
static int nCopied;
static int nFirstOfPID[8192], nNext[MAX_MD_FILTERS];	// index into copy[] + 1, 0: no more
static LONG nCopiedChanges = -1;

static BOOL IsBlockPID(int nPID)
{
	return nPID == MD_PID_REPLACE || nPID == MD_PID_ALL || nPID == MD_PID_ALL_RAW;
}

int MDFilters_Start(int nPlugin, int nFilterID, int nPID, MDFILTER_CALLBACK Callback)
{
	int nNumber = 0;
	int i;

	if (Callback == NULL)
		return 0;
	AcquireSRWLockExclusive(&lock);
	for (i = 0; i < MAX_MD_FILTERS && filter[i].nNumber != 0; i++)
		;
	if (i < MAX_MD_FILTERS && nLastNumber < 0x7fffffff)
	{
		filter[i].nPlugin = nPlugin;
		filter[i].nFilterID = nFilterID;
		filter[i].nPID = nPID;
		filter[i].nSlot = i;
		filter[i].Callback = Callback;
		filter[i].nNumber = nNumber = ++nLastNumber;
		nChanges++;
	}
	ReleaseSRWLockExclusive(&lock);
	return nNumber;
}

BOOL MDFilters_Stop(int nNumber)
{
	BOOL fFound = FALSE;
	int i;

	if (nNumber <= 0)
		return FALSE;
	AcquireSRWLockExclusive(&lock);
	for (i = 0; i < MAX_MD_FILTERS && !fFound; i++)
	{
		if (filter[i].nNumber == nNumber)
		{
			filter[i].nNumber = 0;
			nChanges++;
			fFound = TRUE;
		}
	}
	ReleaseSRWLockExclusive(&lock);
	return fFound;
}

void MDFilters_StopPlugin(int nPlugin)
{
	int i;

	AcquireSRWLockExclusive(&lock);
	for (i = 0; i < MAX_MD_FILTERS; i++)
	{
		if (filter[i].nPlugin == nPlugin)
			filter[i].nNumber = 0;
	}
	nChanges++;
	ReleaseSRWLockExclusive(&lock);
}

// In the order of the plugins, which is the one of their file names, then in the order of the starts
static int __cdecl CompareFilters(const void * p1, const void * p2)
{
	const MDFILTER * pFirst = p1, * pSecond = p2;

	if (pFirst->nPlugin != pSecond->nPlugin)
		return pFirst->nPlugin < pSecond->nPlugin ? -1 : 1;
	return pFirst->nNumber < pSecond->nNumber ? -1 : pFirst->nNumber > pSecond->nNumber;
}

static void CopyFilters()
{
	int i;

	if (nCopiedChanges == nChanges)
		return;
	AcquireSRWLockShared(&lock);
	nCopiedChanges = nChanges;
	for (i = nCopied = 0; i < MAX_MD_FILTERS; i++)
	{
		if (filter[i].nNumber != 0)
			copy[nCopied++] = filter[i];
	}
	ReleaseSRWLockShared(&lock);
	qsort(copy, nCopied, sizeof(copy[0]), CompareFilters);
	memset(nFirstOfPID, 0, sizeof(nFirstOfPID));
	for (i = nCopied - 1; i >= 0; i--)
	{
		int nPID = copy[i].nPID & 0x1fff;

		if (IsBlockPID(copy[i].nPID))
			continue;
		nNext[i] = nFirstOfPID[nPID];
		nFirstOfPID[nPID] = i + 1;
	}
}

static BOOL StillThere(const MDFILTER * p)
{
	return ((volatile MDFILTER *)&filter[p->nSlot])->nNumber == p->nNumber;
}

// The length of the packets in a block that a plugin has given back, 0 if it isn't a transport stream
static int GetPacketLength(const BYTE * pData, int nSize)
{
	int nLength = pData[0] == 0x47 ? MPEG_LENGTH : pData[0] == 0x1d ? DSS_LENGTH : 0;
	int i;

	if (nLength == 0 || nSize % nLength)
		return 0;
	for (i = 0; i < nSize; i += nLength)
	{
		if (pData[i] != pData[0])
			return 0;
	}
	return nLength;
}

BOOL MDFilters_Block(BYTE * pData, int * pnSize, int * pnPacketLength, int nCapacity)
{
	static BYTE bWork[MAX_BLOCK * 2];	// some more, for a plugin that writes 188 bytes for each 131
	BOOL fChanged = FALSE;
	int i;

	CopyFilters();
	for (i = 0; i < nCopied && *pnSize > 0 && *pnSize <= MAX_BLOCK; i++)
	{
		int nResult, nLength;

		if (!IsBlockPID(copy[i].nPID) || !StillThere(&copy[i]))
			continue;
		memcpy(bWork, pData, *pnSize);
		nResult = copy[i].Callback(copy[i].nFilterID, *pnSize, bWork);
		if (copy[i].nPID != MD_PID_REPLACE)
			continue;
		if (nResult == 0)
		{
			*pnSize = 0;
			return TRUE;
		}
		if (nResult == *pnSize && memcmp(pData, bWork, nResult) == 0)
			continue;
		nLength = nResult > 0 && nResult <= nCapacity ? GetPacketLength(bWork, nResult) : 0;
		// The same length as before is fine with any content: the packets may not have been in step
		if (nLength == 0 && nResult != *pnSize)
		{
			static int nReported;

			if (nReported++ < 10)
			{
				char szTemp[128];

				sprintf(szTemp, "TSReader: MDAPI plugin %d gave back %d bytes, which isn't a transport stream that fits\n", copy[i].nPlugin, nResult);
				OutputDebugString(szTemp);
			}
			continue;
		}
		memcpy(pData, bWork, nResult);
		*pnSize = nResult;
		if (nLength != 0)
			*pnPacketLength = nLength;
		fChanged = TRUE;
	}
	return fChanged;
}

void MDFilters_Packet(int nPID, const BYTE * pPacket, int nPacketLength)
{
	int i;

	for (i = nFirstOfPID[nPID & 0x1fff]; i != 0; i = nNext[i - 1])
	{
		MDFILTER * p = &copy[i - 1];
		BYTE bPacket[2048];				// a copy, and more than it needs, as ever
		int nStart = p->nPID & 0x8000 ? 0 : 4;

		if (!StillThere(p))
			continue;
		memcpy(bPacket, pPacket + nStart, nPacketLength - nStart);
		p->Callback(p->nFilterID, nPacketLength - nStart, bPacket);
	}
}
