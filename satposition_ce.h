// satposition_ce.h - which satellite is stored at which position of the motor (TSReader CE)
//
// Belongs to the tuner, that is the source module with its device number: all profiles that use the tuner share it. For the positioner in
// TSReader_SourceHelper and for the remote control. Any thread
#ifndef SATPOSITION_CE_H
#define SATPOSITION_CE_H

#define MAX_MOTOR_POSITION 255

typedef struct tagSATPOSITION
{
	int nOrbital;						// tenths of a degree to the east, 0 to 3599
	char szName[64];					// empty: there's a position, but the satellite isn't in the lists any more
	int nPosition;						// -1: none
} SATPOSITION;

int SatPosition_Get(int nOrbital);		// -1: none
BOOL SatPosition_Set(int nOrbital, int nPosition);	// -1 removes it
// The satellites in the lists and all with a position: first the eastern ones, then the western ones, in ascending order. Free it with free()
SATPOSITION * SatPosition_List(int * pnCount);
SATPOSITION * SatPosition_ListOf(const char * szModule, int nIndex, int * pnCount);	// of another tuner
void SatPosition_Format(char * szText, int nOrbital);	// 58.0W

#endif
