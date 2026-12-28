// record_ce.h - recordings without a dialog, for the remote control and the blind scan (TSReader CE). Only in the thread of the window
#ifndef RECORD_CE_H
#define RECORD_CE_H

#define RECORD_NONE 0
#define RECORD_PROGRAM 1				// video, all audio and subtitles of a program
#define RECORD_ALL 2					// the whole stream
#define RECORD_PIDS 3
#define RECORD_PROGRAMS 4				// all programs, each to a file ("archive"). Can't be started here

BOOL Record_IsActive();
BOOL Record_StartedHere();				// it was Record_Start()
int Record_GetKind();					// the program that streams to a player isn't a recording: RECORD_NONE

// szFolder, szName: "" lets it choose the folder or the name. A file that is there is never overwritten, the new one gets a number.
// nMinutes 0: until it's stopped. FALSE: szError has a text for the user
BOOL Record_Start(int nKind, int nProgram, const int * pnPID, int nPIDs, int nMinutes, const char * szFolder, const char * szName, char * szError, int nErrorSize);
// Any thread: where recordings go when no folder is given
BOOL Record_GetFolder(char * szFolder);	// needs MAX_PATH
// Whether it's a folder on a drive of this PC, or in the one from Record_GetFolder()
BOOL Record_IsFolder(const char * szFolder);
void Record_Stop();						// whatever is running
char * Record_GetFile();				// with the path, "" for all programs
char * Record_GetError();				// why the last one stopped by itself
void Record_Tick();						// once a second

// A write error has stopped the recording. TRUE: it was started here, so nobody is asked on the screen
BOOL Record_Failed(DWORD dwError);

#endif
