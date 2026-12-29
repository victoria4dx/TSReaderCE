// positioner_ce.c - the DiSEqC positioner without its dialog, see positioner_ce.h
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include "TSReader.h"
#include "source_257.h"
#include "blindscan_ce.h"
#include "positioner_ce.h"

extern PVARIABLES v;
void __cdecl SourceHelper_CalculateUSALS(double SiteLat, double SiteLon, double SatLon, BYTE * msg, double * pdElevation, double * pdAngle, char * szDebug);

#define HOLD_TIMEOUT 1500				// ms until it stops when the command isn't repeated
#define HOLD_LONGEST 60000
#define HOLD_MOTOR_SECONDS 8			// the motor stops by itself after that, unless it's told again
#define HOLD_RENEW 4000					// ms

static CRITICAL_SECTION csMotor;		// held while a command is sent, so nothing is sent to a source that is being closed
static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
static BOOL fClosed;					// the program ends
static BOOL fHolding;
static int nHoldDirection;
static void * pHoldOwner;
static DWORD dwHoldStart, dwHoldLast, dwHoldSent;
static void * pBlocked;					// was stopped by somebody else or after HOLD_LONGEST, but still repeats its command
static DWORD dwBlocked;
static void * pMover;					// who has moved the dish last with these functions, NULL if that one has gone
static BOOL fMayMove;					// sent to a position and not stopped since. The motor doesn't tell when it's there
static DWORD dwMoveStart;
#define MOVE_LONGEST 600000
static BOOL fStopAgain;				// by the thread of the scan
static BOOL fStopLater;				// the source is being tuned: as soon as it runs
static DWORD dwStopLater;
#define STOP_LATER 60000				// then it isn't opened any more
static HANDLE hWatchdog;
static int nLast;
static volatile LONG nMoves;
static double dLast;

static BOOL CALLBACK InitOnce(PINIT_ONCE p, PVOID lpv, PVOID * ppv)
{
	InitializeCriticalSection(&csMotor);
	return TRUE;
}

static void Lock()
{
	InitOnceExecuteOnce(&once, InitOnce, NULL, NULL);
	EnterCriticalSection(&csMotor);
}

static void Unlock()
{
	LeaveCriticalSection(&csMotor);
}

BOOL Positioner_IsSupported()
{
	return (v->dwSourceCapabilities & CAPABILITIES_DISEQC_POSITIONER) != 0;
}

// All in here inside csMotor
static BOOL Send(BYTE * pCommand, int nLength)
{
	td_SendDiSEqC SendDiSEqC = v->hSource != NULL ? (td_SendDiSEqC)GetProcAddress(v->hSource, "TSReader_SendDiSEqC") : NULL;
	char szTemp[80] = "TSReader: Positioner";
	int i;

	if (SendDiSEqC == NULL)
		return FALSE;
	for (i = 0; i < nLength; i++)
		sprintf(szTemp + strlen(szTemp), " %02x", pCommand[i]);
	strcat(szTemp, "\n");
	OutputDebugString(szTemp);
	SendDiSEqC(pCommand, nLength);		// what it returns isn't reliable, the dialog doesn't look at it either
	return TRUE;
}

static BOOL SendMotor(BYTE bCommand, int nData)	// nData -1: none
{
	BYTE b[4] = {0xE0, 0x31, bCommand, (BYTE)nData};

	return Send(b, nData == -1 ? 3 : 4);
}

static BOOL SendStop()
{
	fHolding = fMayMove = fStopLater = FALSE;
	pHoldOwner = NULL;
	return SendMotor(0x60, -1);
}

static void Moves(void * pOwner)
{
	pMover = pOwner;
	fMayMove = TRUE;
	dwMoveStart = GetTickCount();
}

static void BlockOwner()
{
	pBlocked = pHoldOwner;
	dwBlocked = GetTickCount();
}

static int CheckSource()
{
	if (fClosed)
		return POSITIONER_NOT_RUNNING;
	if (!Positioner_IsSupported())
		return POSITIONER_NOT_SUPPORTED;
	return v->fRunning && !v->fStopping && !Source_IsOpening() && !BlindScan_IsActive() ? POSITIONER_OK : POSITIONER_NOT_RUNNING;
}

static int Prepare(void * pOwner)
{
	int nResult = CheckSource();

	if (nResult == POSITIONER_OK && fHolding && pHoldOwner != pOwner)
		return POSITIONER_BUSY;
	if (nResult == POSITIONER_OK && fHolding)
		SendStop();
	if (nResult == POSITIONER_OK)
		InterlockedIncrement(&nMoves);
	return nResult;
}

// It may move the dish to find a signal, so a source without a lock is fine
int Positioner_SendCommand(BYTE * pCommand, int nLength)
{
	int nResult = POSITIONER_NOT_RUNNING;

	Lock();
	if (!fClosed && !Source_IsClosed() && !Source_IsBusy() && !BlindScan_IsActive())
		nResult = Send(pCommand, nLength) ? POSITIONER_OK : POSITIONER_FAILED;
	InterlockedIncrement(&nMoves);
	Unlock();
	return nResult;
}

static BOOL ScanSend(BYTE bCommand, int nData)
{
	return !fClosed && BlindScan_IsActive() && SendMotor(bCommand, nData);
}

BOOL Positioner_ScanGoto(int nPosition)
{
	BOOL fOK;

	Lock();
	fOK = ScanSend(0x6B, nPosition);
	if (fOK)
	{
		Moves(NULL);
		nLast = LAST_POSITION;
		dLast = nPosition;
	}
	Unlock();
	return fOK;
}

BOOL Positioner_ScanStep(int nDirection)
{
	BOOL fOK;

	Lock();
	fOK = ScanSend(nDirection == DIRECTION_EAST ? 0x68 : 0x69, 0xFF);
	if (fOK)
		nLast = LAST_MOVED;
	Unlock();
	return fOK;
}

BOOL Positioner_ScanStop()
{
	BOOL fOK;

	Lock();
	fOK = SendStop();					// also when the program ends, the thread still has the tuner then
	Unlock();
	return fOK;
}

LONG Positioner_GetMoves()
{
	return nMoves;
}

void Positioner_WindowOpened()
{
	InterlockedIncrement(&nMoves);
}

int Positioner_Goto(int nPosition, void * pOwner)
{
	int nResult;

	if (nPosition < 0 || nPosition > 255)
		return POSITIONER_BAD_REQUEST;
	Lock();
	nResult = Prepare(pOwner);
	if (nResult == POSITIONER_OK)
	{
		nResult = SendMotor(0x6B, nPosition) ? POSITIONER_OK : POSITIONER_FAILED;
		Moves(pOwner);
		nLast = LAST_POSITION;
		dLast = nPosition;
	}
	Unlock();
	return nResult;
}

BOOL Positioner_GetLocation(double * pdLatitude, double * pdLongitude)
{
	*pdLatitude = v->nLocationLatitude / (v->fLocationSouth ? -1000.0 : 1000.0);
	*pdLongitude = v->nLocationLongitude / (v->fLocationWest ? -1000.0 : 1000.0);
	return v->nLocationLatitude != 0;	// a longitude of 0 is possible, but nobody has a dish right on the equator without entering it
}

int Positioner_GotoOrbital(double dOrbital, BOOL fWest, double * pdAngle, void * pOwner)
{
	double dLatitude, dLongitude, dElevation;
	BYTE bCommand[5];
	int nResult;

	*pdAngle = 0;
	if (!(dOrbital >= 0.0 && dOrbital <= 180.0))
		return POSITIONER_BAD_REQUEST;
	if (!Positioner_GetLocation(&dLatitude, &dLongitude))
		return POSITIONER_NO_LOCATION;
	SourceHelper_CalculateUSALS(dLatitude, dLongitude >= 0 ? dLongitude : 360 + dLongitude, fWest ? 360 - dOrbital : dOrbital, bCommand, &dElevation, pdAngle, NULL);
	if (!(dElevation > 0.0))
		return POSITIONER_BELOW_HORIZON;
	Lock();
	nResult = Prepare(pOwner);
	if (nResult == POSITIONER_OK)
	{
		// Three times as the dialog does it. The second one is marked as a repetition
		nResult = Send(bCommand, 5) ? POSITIONER_OK : POSITIONER_FAILED;
		Sleep(15);
		bCommand[0] = 0xE1;
		Send(bCommand, 5);
		Sleep(100);
		bCommand[0] = 0xE0;
		Send(bCommand, 5);
		Moves(pOwner);
		nLast = LAST_USALS;
		dLast = fWest ? -dOrbital : dOrbital;
	}
	Unlock();
	return nResult;
}

int Positioner_Step(int nDirection, int nSteps, void * pOwner)
{
	int nResult;

	if (nSteps < 1 || nSteps > 20)
		return POSITIONER_BAD_REQUEST;
	Lock();
	nResult = Prepare(pOwner);
	if (nResult == POSITIONER_OK)
	{
		nResult = SendMotor(nDirection == DIRECTION_EAST ? 0x68 : 0x69, 0x100 - nSteps) ? POSITIONER_OK : POSITIONER_FAILED;
		pMover = pOwner;
		nLast = LAST_MOVED;
	}
	Unlock();
	return nResult;
}

static DWORD WINAPI WatchdogThread(LPVOID lpv)
{
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
	while (TRUE)
	{
		Sleep(100);
		Lock();
		if (fStopLater && CheckSource() == POSITIONER_OK)
			SendStop();
		if (fStopLater && !fClosed && !v->fStopping && BlindScan_IsActive())
		{
			// The source was closed for a scan, which has the tuner open now
			BlindScan_Stop();
			fStopAgain = TRUE;
			SendStop();
		}
		if (fStopLater && (fClosed || GetTickCount() - dwStopLater > STOP_LATER))
			fStopLater = FALSE;
		if (!fHolding && !fStopLater)
		{
			CloseHandle(hWatchdog);
			hWatchdog = NULL;
			Unlock();
			return 0;
		}
		if (!fHolding)
			;
		else if (GetTickCount() - dwHoldLast > HOLD_TIMEOUT)
			SendStop();
		else if (GetTickCount() - dwHoldStart > HOLD_LONGEST)
		{
			BlockOwner();
			SendStop();
		}
		else if (GetTickCount() - dwHoldSent > HOLD_RENEW)
		{
			dwHoldSent = GetTickCount();
			SendMotor(nHoldDirection == DIRECTION_EAST ? 0x68 : 0x69, HOLD_MOTOR_SECONDS);
		}
		Unlock();
	}
}

static BOOL StartWatchdog()
{
	DWORD dwID;

	if (hWatchdog == NULL)
		hWatchdog = CreateThread(NULL, 0, WatchdogThread, NULL, 0, &dwID);
	return hWatchdog != NULL;
}

int Positioner_Hold(int nDirection, void * pOwner)
{
	int nResult;

	Lock();
	nResult = CheckSource();
	if (nResult == POSITIONER_OK && fHolding && pHoldOwner != pOwner)
		nResult = POSITIONER_BUSY;
	if (nResult == POSITIONER_OK && !fHolding && pBlocked == pOwner && pOwner != NULL && GetTickCount() - dwBlocked < HOLD_TIMEOUT)
	{
		dwBlocked = GetTickCount();		// the button has to be released first
		nResult = POSITIONER_BUSY;
	}
	if (nResult == POSITIONER_OK && fHolding && nHoldDirection != nDirection)
		SendStop();
	if (nResult == POSITIONER_OK)
	{
		dwHoldLast = GetTickCount();
		if (!fHolding)
		{
			if (!StartWatchdog())		// nothing moves without it
				nResult = POSITIONER_FAILED;
			else if (SendMotor(nDirection == DIRECTION_EAST ? 0x68 : 0x69, HOLD_MOTOR_SECONDS))
			{
				fHolding = TRUE;
				InterlockedIncrement(&nMoves);
				nHoldDirection = nDirection;
				pHoldOwner = pMover = pOwner;
				dwHoldStart = dwHoldLast = dwHoldSent = GetTickCount();
				nLast = LAST_MOVED;
			}
			else
				nResult = POSITIONER_FAILED;
		}
	}
	Unlock();
	return nResult;
}

int Positioner_Stop(void * pOwner, BOOL fOnlyOwn)
{
	int nResult;

	Lock();
	if (fOnlyOwn && pMover != pOwner)
	{
		// The button that was let go hasn't moved anything. Somebody else may have sent the dish to a position in the meantime
		if (pBlocked == pOwner)
			pBlocked = NULL;
		Unlock();
		return POSITIONER_OK;
	}
	nResult = CheckSource();
	if (fHolding && pHoldOwner != pOwner)
		BlockOwner();
	else if (pBlocked == pOwner)
		pBlocked = NULL;				// released
	if (nResult == POSITIONER_NOT_RUNNING && !fClosed && fMayMove && GetTickCount() - dwMoveStart < MOVE_LONGEST && (v->fStopping || Source_IsOpening()) && !BlindScan_IsActive())
	{
		// Nothing can be sent while the source is closed and opened again
		dwStopLater = GetTickCount();
		fStopLater = StartWatchdog();
		Unlock();
		return fStopLater ? POSITIONER_OK : POSITIONER_FAILED;
	}
	if (nResult == POSITIONER_NOT_RUNNING && !fClosed && !v->fStopping && BlindScan_IsActive())
	{
		// The dish may still be on its way to a position. The scan has the tuner open, so the command can be sent. Its thread sends it once
		// more in case it's tuning just now. With a dish that moves the scan is useless anyway
		if (fMayMove && GetTickCount() - dwMoveStart < MOVE_LONGEST)
		{
			BlindScan_Stop();
			fStopAgain = TRUE;
		}
		nResult = POSITIONER_OK;
	}
	if (nResult == POSITIONER_OK && !SendStop())
		nResult = POSITIONER_FAILED;
	Unlock();
	return nResult;
}

void Positioner_StopAgain()
{
	Lock();
	if (fStopAgain)
		SendStop();
	fStopAgain = FALSE;
	Unlock();
}

int Positioner_Store(int nPosition, void * pOwner)
{
	int nResult;

	if (nPosition < 1 || nPosition > 255)	// 0 is the reference position
		return POSITIONER_BAD_REQUEST;
	Lock();
	nResult = Prepare(pOwner);
	if (nResult == POSITIONER_OK)
	{
		nResult = SendMotor(0x6A, nPosition) ? POSITIONER_OK : POSITIONER_FAILED;
		nLast = LAST_POSITION;
		dLast = nPosition;
	}
	Unlock();
	return nResult;
}

int Positioner_SetLimit(int nLimit, void * pOwner)
{
	int nResult;

	Lock();
	nResult = Prepare(pOwner);
	if (nResult == POSITIONER_OK && !SendMotor(nLimit == LIMITS_OFF ? 0x63 : nLimit == DIRECTION_EAST ? 0x66 : 0x67, -1))
		nResult = POSITIONER_FAILED;
	Unlock();
	return nResult;
}

void Positioner_OwnerGone(void * pOwner)
{
	Lock();
	if (fHolding && pHoldOwner == pOwner)
		SendStop();
	if (pBlocked == pOwner)
		pBlocked = NULL;
	if (pMover == pOwner)
		pMover = NULL;					// the next one can get the same address
	Unlock();
}

int Positioner_GetLast(double * pdValue)
{
	int nResult;

	Lock();
	nResult = nLast;
	*pdValue = dLast;
	Unlock();
	return nResult;
}

void Positioner_Release(BOOL fForGood)
{
	Lock();								// waits for a command that is being sent
	if (fHolding)
		SendStop();
	fClosed = fForGood;
	Unlock();
}
