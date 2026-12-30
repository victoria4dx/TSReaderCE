// arcpicture_ce.c - takes the pictures for "Blindscan the Belt", see arcscan_ce.h
//
// While the scan is on a transponder its thread collects a bit of all video that isn't scrambled at the same time. Decoding takes longer
// than that, so it's done by some threads in the background with mpv (still_ce.c) while the scan goes on
#include <windows.h>
#include <commctrl.h>
#include <stdlib.h>
#include "TSReader.h"
#include "charset_257.h"
#include "still_ce.h"
#include "arcscan_ce.h"

extern PVARIABLES v;

#define DECODERS 3						// at the same time
#define MAX_JOBS 256					// then the scan has to wait for them, each one can be some MB
#define NO_PACKETS_TIME 2000			// ms. A PID without any until then is dead
#define WAIT_FOR_I 6000					// ms. Some streams have no I pictures
#define COLLECT_TIME 12000				// ms, for all PIDs of the transponder

typedef struct tagTARGET
{
	int nPID, nProgram;
	STILLDECODE * pStill;
	BOOL fPackets, fPES;				// a packet has started
	int nContinuity;
	char szName[128];
} TARGET;

static TARGET target[ARC_MAX_PICTURES];	// for the thread of the scan
static int nTargets;
static short nTargetOfPID[8192];		// -1: none

typedef struct tagJOB
{
	struct tagJOB * pNext;
	int nRun, nItem, nGrab, nPicture;
	STILLDECODE * pStill;
} JOB;

static CRITICAL_SECTION csJobs;
static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
static JOB * pFirst, * pLast;
static int nWaiting, nThreads;
static volatile BOOL fEnd;
static HANDLE hThread[DECODERS], hWork;

static BOOL CALLBACK InitOnce(PINIT_ONCE p, PVOID lpv, PVOID * ppv)
{
	InitializeCriticalSection(&csJobs);
	hWork = CreateSemaphore(NULL, 0, 0x7fffffff, NULL);
	return TRUE;
}

static void Lock()
{
	InitOnceExecuteOnce(&once, InitOnce, NULL, NULL);
	EnterCriticalSection(&csJobs);
}

static void Unlock()
{
	LeaveCriticalSection(&csJobs);
}

// ---- Collecting, thread of the scan ----

static int FormatOf(int nStreamType)	// -1: mpv doesn't get it in this way
{
	switch (nStreamType)
	{
	case 0x01:
	case 0x02:
	case 0x80:
		return STILL_MPEG2;
	case 0x10:
		return STILL_MPEG4;
	case 0x1b:
		return STILL_H264;
	case 0x24:
		return STILL_H265;
	}
	return -1;
}

static void TakePackets(BYTE * pData, int nLength)
{
	for (; nLength >= 188; nLength -= 188, pData += 188)
	{
		int nTarget = nTargetOfPID[(pData[1] & 0x1f) << 8 | pData[2]], nOffset = 4;
		TARGET * p;

		if (nTarget == -1 || pData[0] != 0x47 || (pData[1] & 0x80) || (pData[3] & 0xc0) || (pData[3] & 0x10) == 0)
			continue;
		p = &target[nTarget];
		if ((pData[3] & 15) == p->nContinuity)
			continue;					// sent twice
		p->nContinuity = pData[3] & 15;
		if (pData[3] & 0x20)
			nOffset += 1 + pData[4];
		if (pData[1] & 0x40)
		{
			p->fPES = nOffset + 9 <= 188 && pData[nOffset] == 0 && pData[nOffset + 1] == 0 && pData[nOffset + 2] == 1;
			if (p->fPES)
				nOffset += 9 + pData[nOffset + 8];
		}
		if (!p->fPES || nOffset >= 188)
			continue;
		p->fPackets = TRUE;
		if (!Still_HasEnough(p->pStill))
			Still_AddVideo(p->pStill, pData + nOffset, 188 - nOffset);
	}
}

void ArcPicture_Forget()
{
	while (nTargets > 0)
		Still_Free(target[--nTargets].pStill);
}

void ArcPicture_Collect(SCANITEM * pItem)
{
	DWORD dwStart;
	BOOL fAny = FALSE;
	int i, j;

	ArcPicture_Forget();
	while (ArcPicture_GetWaiting() > MAX_JOBS && !BlindScan_IsStopping())
		BlindScan_Wait(100);
	if (!Still_Available())
		return;
	memset(nTargetOfPID, 0xff, sizeof(nTargetOfPID));
	for (i = 0; i < pItem->psi.nServices; i++)
	{
		PSISERVICE * pService = &pItem->psi.pServices[i];

		for (j = 0; j < pService->nPIDs && !pService->fScrambled && nTargets < ARC_MAX_PICTURES; j++)
		{
			int nPID = pService->pid[j].nPID & 0x1fff, nFormat = FormatOf(pService->pid[j].bStreamType);
			TARGET * p = &target[nTargets];

			if (pService->pid[j].bKind != PSI_KIND_VIDEO || nFormat == -1 || nTargetOfPID[nPID] != -1)
				continue;				// or two services share it
			memset(p, 0, sizeof(TARGET));
			p->pStill = Still_Open(nFormat);
			if (p->pStill == NULL)
				continue;
			p->nPID = nPID;
			p->nProgram = pService->nProgram;
			p->nContinuity = -1;
			BlindScan_ServiceName(pService, p->szName, sizeof(p->szName));
			nTargetOfPID[nPID] = nTargets++;
		}
	}
	dwStart = GetTickCount();
	while (nTargets > 0 && !BlindScan_IsStopping() && GetTickCount() - dwStart < COLLECT_TIME)
	{
		DWORD dwTime = GetTickCount() - dwStart;
		BOOL fMissing = FALSE;

		if (!fAny && dwTime > WAIT_FOR_I)
		{
			fAny = TRUE;
			for (i = 0; i < nTargets; i++)
				Still_TakeAny(target[i].pStill);
		}
		if (BlindScan_TakePackets(TakePackets) == 0)
			Sleep(5);
		for (i = 0; i < nTargets; i++)
			fMissing |= !Still_HasEnough(target[i].pStill) && (target[i].fPackets || dwTime < NO_PACKETS_TIME);
		if (!fMissing)
			break;
	}
}

int ArcPicture_GetCollected(ARCPICTURE * pPictures, int nMaximum)
{
	int i;

	for (i = 0; i < nTargets && i < nMaximum; i++)
	{
		memset(&pPictures[i], 0, sizeof(ARCPICTURE));
		pPictures[i].nPID = target[i].nPID;
		pPictures[i].nProgram = target[i].nProgram;
		pPictures[i].nImage = -1;
		pPictures[i].nState = target[i].fPackets ? ARC_PICTURE_WAITING : ARC_PICTURE_NONE;
		lstrcpyn(pPictures[i].szName, target[i].szName, sizeof(pPictures[i].szName));
	}
	return i;
}

// ---- Decoding, in the background ----

static DWORD WINAPI DecoderThread(LPVOID lpv)
{
	while (WaitForSingleObject(hWork, INFINITE) == WAIT_OBJECT_0 && !fEnd)
	{
		JOB * p;
		BYTE * pRGB = NULL;
		int nWidth = 0, nHeight = 0, nRunNow;

		Lock();
		p = pFirst;
		if (p != NULL)
		{
			pFirst = p->pNext;
			if (pFirst == NULL)
				pLast = NULL;
		}
		Unlock();
		if (p == NULL)
			continue;
		nRunNow = ArcScan_Lock()->nRun;
		ArcScan_Unlock();
		if (nRunNow == p->nRun)			// nobody needs the ones of the run before
			pRGB = Still_DecodeSmall(p->pStill, ARC_PICTURE_WIDTH, ARC_PICTURE_HEIGHT, &fEnd, &nWidth, &nHeight);
		ArcScan_PictureDone(p->nRun, p->nItem, p->nGrab, p->nPicture, pRGB, nWidth, nHeight);
		Still_Free(p->pStill);
		free(p);
		Lock();
		nWaiting--;
		Unlock();
	}
	return 0;
}

void ArcPicture_Queue(int nRun, int nItem, int nGrab)
{
	DWORD dwID;
	int i;

	for (i = 0; i < nTargets; i++)
	{
		JOB * p = target[i].fPackets ? calloc(1, sizeof(JOB)) : NULL;

		if (p == NULL)
			continue;
		p->nRun = nRun;
		p->nItem = nItem;
		p->nGrab = nGrab;
		p->nPicture = i;
		p->pStill = target[i].pStill;
		target[i].pStill = NULL;
		Lock();
		if (pLast != NULL)
			pLast->pNext = p;
		else
			pFirst = p;
		pLast = p;
		nWaiting++;
		if (nThreads < DECODERS && nThreads < nWaiting && (hThread[nThreads] = CreateThread(NULL, 0, DecoderThread, NULL, 0, &dwID)) != NULL)
			nThreads++;
		Unlock();
		ReleaseSemaphore(hWork, 1, NULL);
	}
	ArcPicture_Forget();
}

int ArcPicture_GetWaiting()
{
	int n;

	Lock();
	n = nWaiting;
	Unlock();
	return n;
}

void ArcPicture_Close()
{
	Lock();
	fEnd = TRUE;
	Unlock();
	if (nThreads > 0)
	{
		ReleaseSemaphore(hWork, nThreads, NULL);
		WaitForMultipleObjects(nThreads, hThread, TRUE, 3000);
	}
}
