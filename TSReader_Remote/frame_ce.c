// frame_ce.c - the frames of the remote protocol, the same on TLS and on the pipe (TSReader CE)
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include "frame_ce.h"

#define FIRST_ALLOCATION 1024
#define KEEP_ALLOCATION (64 * 1024 + 1)		// a larger buffer isn't kept for the next frame

void Frame_PutHeader(BYTE * pHeader, BYTE bType, DWORD dwLength)
{
	pHeader[0] = (BYTE)dwLength;
	pHeader[1] = (BYTE)(dwLength >> 8);
	pHeader[2] = (BYTE)(dwLength >> 16);
	pHeader[3] = (BYTE)(dwLength >> 24);
	pHeader[4] = bType;
}

void Frame_FreeReader(FRAMEREADER * p)
{
	free(p->pPayload);
	p->pPayload = NULL;
	p->dwAllocated = p->dwReceived = p->dwLength = p->dwHeader = 0;
}

BOOL Frame_IsEmpty(const FRAMEREADER * p)
{
	return p->dwHeader == 0 || (p->dwHeader == FRAME_HEADER && p->dwReceived == p->dwLength);
}

int Frame_Read(FRAMEREADER * p, const BYTE * pData, DWORD dwLength, DWORD * pdwUsed)
{
	DWORD dwPart;

	*pdwUsed = 0;
	if (p->dwHeader == FRAME_HEADER && p->dwReceived == p->dwLength)
	{
		// The last call returned a frame, here the next one starts
		p->dwHeader = p->dwLength = p->dwReceived = 0;
		if (p->dwAllocated > KEEP_ALLOCATION)
			Frame_FreeReader(p);
	}
	if (p->dwHeader < FRAME_HEADER)
	{
		DWORD dwMax;

		dwPart = min(dwLength, FRAME_HEADER - p->dwHeader);
		memcpy(p->bHeader + p->dwHeader, pData, dwPart);
		p->dwHeader += dwPart;
		*pdwUsed = dwPart;
		if (p->dwHeader < FRAME_HEADER)
			return FRAME_MORE;
		p->bType = p->bHeader[4];
		dwMax = p->bType == FRAME_JSON ? p->dwMaxJSON : p->bType == FRAME_DATA ? p->dwMaxData : 0;
		p->dwLength = p->bHeader[0] | p->bHeader[1] << 8 | p->bHeader[2] << 16 | (DWORD)p->bHeader[3] << 24;
		if (dwMax == 0 || p->dwLength > dwMax)
		{
			p->dwHeader = 0;
			p->dwLength = 0;
			return FRAME_ERROR;
		}
		pData += dwPart;
		dwLength -= dwPart;
	}
	dwPart = min(dwLength, p->dwLength - p->dwReceived);
	if (p->dwReceived + dwPart + 1 > p->dwAllocated)
	{
		DWORD dwNew = max(p->dwReceived + dwPart + 1, max(FIRST_ALLOCATION, min(p->dwAllocated * 2, p->dwLength + 1)));
		BYTE * pNew = realloc(p->pPayload, dwNew);

		if (pNew == NULL)
			return FRAME_ERROR;
		p->pPayload = pNew;
		p->dwAllocated = dwNew;
	}
	memcpy(p->pPayload + p->dwReceived, pData, dwPart);
	p->dwReceived += dwPart;
	p->pPayload[p->dwReceived] = '\0';
	*pdwUsed += dwPart;
	return p->dwReceived == p->dwLength ? FRAME_COMPLETE : FRAME_MORE;
}
