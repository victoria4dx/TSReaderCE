// positioner_ce.h - the DiSEqC positioner without its dialog, for the remote control (TSReader CE)
//
// The motor must never run on when the connection or this program fails. So a movement that is held only goes on while it's repeated,
// and the motor itself is told to stop after a few seconds. All functions work in any thread
#ifndef POSITIONER_CE_H
#define POSITIONER_CE_H

#define POSITIONER_OK 0
#define POSITIONER_NOT_SUPPORTED 1		// by the source module
#define POSITIONER_NOT_RUNNING 2		// the source isn't open, or it's being tuned
#define POSITIONER_BUSY 3				// somebody else holds it
#define POSITIONER_BAD_REQUEST 4
#define POSITIONER_NO_LOCATION 5		// the location of the dish hasn't been entered
#define POSITIONER_BELOW_HORIZON 6
#define POSITIONER_FAILED 7

#define DIRECTION_EAST 0
#define DIRECTION_WEST 1
#define LIMITS_OFF 2

BOOL Positioner_IsSupported();
int Positioner_SendCommand(BYTE * pCommand, int nLength);	// any DiSEqC command, for the Control Server
// pOwner: who sends it. While one is holding a direction the others get POSITIONER_BUSY, only Positioner_Stop() is always done
int Positioner_Goto(int nPosition, void * pOwner);	// 0 to 255
int Positioner_GotoOrbital(double dOrbital, BOOL fWest, double * pdAngle, void * pOwner);
int Positioner_Step(int nDirection, int nSteps, void * pOwner);	// 1 to 20
int Positioner_Hold(int nDirection, void * pOwner);	// has to come again at least every 1.5 s
int Positioner_Stop(void * pOwner, BOOL fOnlyOwn);	// who was holding has to let go before it moves again. Also during a blind scan
										// and while the source is being tuned, then it's sent as soon as that's possible.
										// fOnlyOwn: not what somebody else is holding
void Positioner_StopAgain();				// for the blind scan, before it gives the tuner away
// For "Blindscan the Arc" while the tuner belongs to its scan, only by its thread. The others are refused until it has ended
BOOL Positioner_ScanGoto(int nPosition);
BOOL Positioner_ScanStep(int nDirection);	// one step
BOOL Positioner_ScanStop();
LONG Positioner_GetMoves();					// another number as soon as anybody else could have moved the dish
void Positioner_WindowOpened();				// its commands don't come through here
int Positioner_Store(int nPosition, void * pOwner);
int Positioner_SetLimit(int nLimit, void * pOwner);		// DIRECTION_ or LIMITS_OFF
void Positioner_OwnerGone(void * pOwner);	// stops what it was holding
BOOL Positioner_GetLocation(double * pdLatitude, double * pdLongitude);	// north and east are positive
#define LAST_NONE 0
#define LAST_POSITION 1
#define LAST_USALS 2
#define LAST_MOVED 3
int Positioner_GetLast(double * pdValue);	// position, or degrees (east is positive)

// Before the source is closed, with v->fStopping set: stops the motor. Nothing is accepted until the source runs again, or not at all
void Positioner_Release(BOOL fForGood);

#endif
