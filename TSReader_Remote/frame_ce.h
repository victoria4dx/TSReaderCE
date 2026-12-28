// frame_ce.h - the frames of the remote protocol, the same on TLS and on the pipe (TSReader CE)
//
// 4 bytes length of the payload, little endian, 1 byte type, payload. See PROTOCOL.md, section 1
#ifndef FRAME_CE_H
#define FRAME_CE_H

#include <windows.h>

#define FRAME_HEADER 5
#define FRAME_JSON 'J'
#define FRAME_DATA 'D'

#define FRAME_MAX_JSON (2 * 1024 * 1024)	// to the app
#define FRAME_MAX_DATA (64 * 1024)
#define FRAME_MAX_REQUEST (64 * 1024)		// from the app
#define FRAME_MAX_LOGIN (4 * 1024)			// from the app before it has logged in

#define FRAME_MORE 0
#define FRAME_COMPLETE 1
#define FRAME_ERROR (-1)

// Puts frames together from pieces of any size. Memory is only taken for what has really arrived.
// Set everything to zero and the two limits to start
typedef struct tagFRAMEREADER
{
	DWORD dwMaxJSON, dwMaxData;		// longest payload, 0: this type isn't accepted
	BYTE bHeader[FRAME_HEADER];
	DWORD dwHeader;					// bytes of the header that are there
	BYTE bType;						// from here valid after FRAME_COMPLETE
	DWORD dwLength;
	BYTE * pPayload;				// behind it is always a zero
	DWORD dwReceived, dwAllocated;
} FRAMEREADER;

// Takes bytes up to the end of one frame, *pdwUsed tells how many. After FRAME_COMPLETE the frame is valid until the next call.
// After FRAME_ERROR the connection has to be closed
int Frame_Read(FRAMEREADER * p, const BYTE * pData, DWORD dwLength, DWORD * pdwUsed);
BOOL Frame_IsEmpty(const FRAMEREADER * p);	// not in the middle of a frame
void Frame_FreeReader(FRAMEREADER * p);
void Frame_PutHeader(BYTE * pHeader, BYTE bType, DWORD dwLength);

#endif
