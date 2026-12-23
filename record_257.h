// record_257.h - ALP files and splitting on continuity errors for the recording of a program or the entire mux
#ifndef RECORD_257_H
#define RECORD_257_H

void Record_FileOpened(HANDLE hFile);			// also after a split
void Record_FileClosing(HANDLE hFile);			// before CloseHandle

BOOL Record_IsALP(HANDLE hFile);
BOOL Record_WriteALP(HANDLE hFile, BYTE * pData, DWORD dwLength, DWORD * pdwWritten);

BOOL Record_SplitsOnCCError();
BOOL Record_IsCCError(int nPID, BYTE * pPacket);	// TRUE: a new file should start with this packet
BOOL Record_IsRecordedPID(int nPID);				// of a program

#endif RECORD_257_H
