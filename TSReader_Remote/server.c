// server.c - the network side of the host: connections of the apps, login, and what goes through to TSReader (TSReader CE)
//
// Every connection has a thread of its own that never waits for the network, for TSReader or for another connection: it only waits for all
// of them together. What takes longer (starting and closing TSReader) runs in more threads that put their answer into the mailbox of the
// connection. The port may be open to the Internet, so everything before the login has small and fixed limits
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "remote.h"
#include "crypto.h"
#include "tls_ce.h"
#include "frame_ce.h"
#include "stream.h"

#define MAX_CONNECTIONS 32
#define MAX_NOT_LOGGED_IN 8
#define MAX_PER_ADDRESS 16
#define MAX_NOT_LOGGED_IN_PER_ADDRESS 4
#define REPLACE_AFTER 3000				// ms without a login after which a connection makes room for a new one

#define LOGIN_TIMEOUT 10000
#define SILENCE_TIMEOUT 45000			// no frame from the app
#define SEND_TIMEOUT 30000				// the network takes nothing at all
#define FINISH_TIMEOUT 2000				// for the last answer
#define PING_INTERVAL 4000
#define ATTACH_TIMEOUT 10000

#define MAX_WAITING (8 * 1024 * 1024)	// bytes for one app without those of the live stream. More: it doesn't read any more
#define SOCKET_BUFFER (256 * 1024)
#define MAX_JOBS 4						// long commands of one connection at the same time
#define MAX_REQUESTS 64					// that TSReader hasn't answered yet
#define MAX_PIPE_WAITING (512 * 1024)

typedef struct tagOUTFRAME
{
	struct tagOUTFRAME * pNext;
	ULONGLONG ullTime;
	DWORD dwLength;						// with the header
	BYTE bType;
	BYTE bData[1];
} OUTFRAME;

typedef struct tagQUEUE
{
	OUTFRAME * pFirst;
	OUTFRAME * pLast;
	DWORD dwBytes, dwDataBytes;			// all, and only those of the live stream
} QUEUE;

// Outlives the connection until the last command has ended
typedef struct tagMAILBOX
{
	volatile LONG lReferences, lJobs;
	SRWLOCK lock;
	QUEUE queue;
	HANDLE hEvent;
} MAILBOX;

typedef enum {LINK_NONE, LINK_CONNECTING, LINK_OPENING, LINK_READY} LINKSTATE;

// The way to TSReader
typedef struct tagLINK
{
	LINKSTATE nState;
	HANDLE hPipe;
	DWORD dwInstance;
	BOOL fStream;
	BOOL fHasID;						// of the request that has opened it
	double dID;
	ULONGLONG ullEnd, ullNextTry;
	char * pOpen;						// first frame, is sent before the others
	FRAMEREADER reader;
	QUEUE queue;
	DWORD dwSent;						// bytes of the first frame in the queue
	OVERLAPPED ovRead, ovWrite;
	BOOL fReading, fWriting;
	BYTE bBuffer[65536];
	double dRequest[MAX_REQUESTS];		// IDs without an answer
	int nRequests;
} LINK;

typedef struct tagCONNECTION
{
	// Protected by csConnections
	SOCKET s;
	BYTE bAddress[16];					// for the limits: the whole IPv4 address, the network of an IPv6 address
	char szAddress[64];
	ULONGLONG ullAccepted;
	BOOL fLoggedIn;
	BOOL fLeaving;						// has said everything, doesn't count any more
	char szDevice[DEVICE_ID_SIZE];
	HANDLE hEnd;						// ends the connection at once

	// Only for the thread of the connection
	HANDLE hSocket;
	MAILBOX * pMailbox;
	TLSCONNECTION tls;
	FRAMEREADER reader;
	BYTE bNonce[NONCE_SIZE];
	BOOL fHello;
	BOOL fEnd;							// at once
	BOOL fFinish;						// after everything has been sent
	ULONGLONG ullFinish;
	ULONGLONG ullLastFrame, ullLastSent, ullLastProgress;
	QUEUE queue;
	DWORD dwQueueSent;					// bytes of the first frame that are encrypted
	DWORD dwTlsSent;
	BYTE bRecord[TLS_RECORD_MAX];
	DWORD dwRecord, dwRecordSent;
	LONG lListVersion;
	BOOL fMayMoveDish;					// what the app has been told
	LINK link;
	STREAMFILTER filter;
} CONNECTION;

static CONNECTION * pConnection[MAX_CONNECTIONS];
static int nConnections;				// threads that are still running
static SRWLOCK csConnections = SRWLOCK_INIT;

static SOCKET sListen[2] = {INVALID_SOCKET, INVALID_SOCKET};
static HANDLE hListenThread, hListenStop;
static BOOL fListening;
static int nListenPort;
static TLSSERVER tlsServer;
static PCCERT_CONTEXT pCertificate;
static BYTE bCertificateHash[HASH_SIZE];
static BOOL fCertificateNew;			// although there were devices, so they don't accept it

// ---- addresses that have failed

typedef struct tagGUARD
{
	BYTE bAddress[16];
	int nFailures;
	ULONGLONG ullBlockedUntil, ullLast;
} GUARD;

#define MAX_GUARDS 256
#define FORGET_TIME (3600 * 1000)
static GUARD guard[MAX_GUARDS];
static SRWLOCK csGuard = SRWLOCK_INIT;

static void Guard_Failed(const BYTE * pAddress)
{
	ULONGLONG ullNow = GetTickCount64();
	GUARD * pGuard = &guard[0];
	int i;

	AcquireSRWLockExclusive(&csGuard);
	for (i = 0; i < MAX_GUARDS; i++)
	{
		if (guard[i].nFailures > 0 && memcmp(guard[i].bAddress, pAddress, 16) == 0)
		{
			pGuard = &guard[i];
			break;
		}
		if (guard[i].ullLast < pGuard->ullLast)
			pGuard = &guard[i];			// free, or the oldest
	}
	if (i == MAX_GUARDS || ullNow - pGuard->ullLast > FORGET_TIME)
	{
		memcpy(pGuard->bAddress, pAddress, 16);
		pGuard->nFailures = 0;
	}
	pGuard->nFailures++;
	pGuard->ullLast = ullNow;
	// 1, 2, 4 ... 256 s, at most 5 minutes
	pGuard->ullBlockedUntil = ullNow + min(300, 1 << min(pGuard->nFailures - 1, 9)) * 1000;
	ReleaseSRWLockExclusive(&csGuard);
}

static void Guard_Succeeded(const BYTE * pAddress)
{
	int i;

	AcquireSRWLockExclusive(&csGuard);
	for (i = 0; i < MAX_GUARDS; i++)
		if (memcmp(guard[i].bAddress, pAddress, 16) == 0)
			memset(&guard[i], 0, sizeof(guard[i]));
	ReleaseSRWLockExclusive(&csGuard);
}

// Seconds until the next try is allowed
static DWORD Guard_GetDelay(const BYTE * pAddress)
{
	ULONGLONG ullNow = GetTickCount64();
	DWORD dwDelay = 0;
	int i;

	AcquireSRWLockShared(&csGuard);
	for (i = 0; i < MAX_GUARDS; i++)
		if (guard[i].nFailures > 0 && guard[i].ullBlockedUntil > ullNow && memcmp(guard[i].bAddress, pAddress, 16) == 0)
			dwDelay = (DWORD)((guard[i].ullBlockedUntil - ullNow + 999) / 1000);
	ReleaseSRWLockShared(&csGuard);
	return dwDelay;
}

// ---- queues

static OUTFRAME * NewFrame(BYTE bType, const void * pData, DWORD dwLength)
{
	OUTFRAME * pFrame = malloc(offsetof(OUTFRAME, bData) + FRAME_HEADER + dwLength);

	if (pFrame == NULL)
		return NULL;
	pFrame->pNext = NULL;
	pFrame->ullTime = GetTickCount64();
	pFrame->dwLength = FRAME_HEADER + dwLength;
	pFrame->bType = bType;
	Frame_PutHeader(pFrame->bData, bType, dwLength);
	memcpy(pFrame->bData + FRAME_HEADER, pData, dwLength);
	return pFrame;
}

static void Queue_Count(QUEUE * p, const OUTFRAME * pFrame, int nSign)
{
	p->dwBytes += nSign * (int)pFrame->dwLength;
	if (pFrame->bType == FRAME_DATA)
		p->dwDataBytes += nSign * (int)pFrame->dwLength;
}

static void Queue_Add(QUEUE * p, OUTFRAME * pFrame)
{
	if (p->pLast != NULL)
		p->pLast->pNext = pFrame;
	else
		p->pFirst = pFrame;
	p->pLast = pFrame;
	Queue_Count(p, pFrame, 1);
}

static void Queue_AddFirst(QUEUE * p, OUTFRAME * pFrame)
{
	pFrame->pNext = p->pFirst;
	p->pFirst = pFrame;
	if (p->pLast == NULL)
		p->pLast = pFrame;
	Queue_Count(p, pFrame, 1);
}

static OUTFRAME * Queue_Take(QUEUE * p)
{
	OUTFRAME * pFrame = p->pFirst;

	if (pFrame != NULL)
	{
		p->pFirst = pFrame->pNext;
		if (p->pFirst == NULL)
			p->pLast = NULL;
		pFrame->pNext = NULL;
		Queue_Count(p, pFrame, -1);
	}
	return pFrame;
}

static void Queue_Clear(QUEUE * p)
{
	while (p->pFirst != NULL)
		free(Queue_Take(p));
}

// ---- mailbox

static void Mailbox_Release(MAILBOX * p)
{
	if (InterlockedDecrement(&p->lReferences) > 0)
		return;
	Queue_Clear(&p->queue);
	CloseHandle(p->hEvent);
	free(p);
}

static MAILBOX * Mailbox_Create()
{
	MAILBOX * p = calloc(1, sizeof(MAILBOX));

	if (p == NULL)
		return NULL;
	InitializeSRWLock(&p->lock);
	p->lReferences = 1;
	p->hEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
	if (p->hEvent == NULL)
	{
		free(p);
		return NULL;
	}
	return p;
}

// ---- answers and events

static void SendText(CONNECTION * c, const char * pText, int nLength)
{
	OUTFRAME * pFrame = NewFrame(FRAME_JSON, pText, nLength);

	if (pFrame == NULL || c->queue.dwBytes - c->queue.dwDataBytes > MAX_WAITING)
	{
		Log("%s: too much waits for the app", c->szAddress);
		free(pFrame);
		c->fEnd = TRUE;
		return;
	}
	Queue_Add(&c->queue, pFrame);
	c->ullLastSent = GetTickCount64();
}

// Ends the object, sends and frees it
static void SendAnswer(CONNECTION * c, JSONWRITER * p)
{
	char * pText;
	int nLength;

	JsonW_EndObject(p);
	pText = JsonW_Detach(p, &nLength);
	if (pText == NULL)
	{
		c->fEnd = TRUE;
		return;
	}
	SendText(c, pText, nLength);
	free(pText);
}

// Without an ID the app isn't interested in the answer
static void SendOK(CONNECTION * c, const JSONVALUE * pID)
{
	JSONWRITER w;

	if (pID == NULL)
		return;
	Answer_Begin(&w, pID, TRUE);
	SendAnswer(c, &w);
}

static void SendError(CONNECTION * c, const JSONVALUE * pID, const char * szError, const char * szMessage)
{
	JSONWRITER w;

	if (pID == NULL)
		return;
	Answer_BeginError(&w, pID, szError, szMessage);
	SendAnswer(c, &w);
}

static void Finish(CONNECTION * c)
{
	if (!c->fFinish)
		c->ullFinish = GetTickCount64() + FINISH_TIMEOUT;
	c->fFinish = TRUE;
}

static void MakeID(JSONVALUE * pValue, double dID)
{
	memset(pValue, 0, sizeof(*pValue));
	pValue->nType = JSON_NUMBER;
	pValue->u.dValue = dID;
}

// ---- the way to TSReader

static void Link_Close(CONNECTION * c)
{
	LINK * p = &c->link;
	DWORD dw;

	if (p->hPipe != NULL)
	{
		if (p->fReading || p->fWriting)
		{
			CancelIoEx(p->hPipe, NULL);
			// The buffers are in use until these have ended
			if (p->fReading)
				GetOverlappedResult(p->hPipe, &p->ovRead, &dw, TRUE);
			if (p->fWriting)
				GetOverlappedResult(p->hPipe, &p->ovWrite, &dw, TRUE);
		}
		CloseHandle(p->hPipe);
		p->hPipe = NULL;
	}
	p->fReading = p->fWriting = FALSE;
	ResetEvent(p->ovRead.hEvent);
	ResetEvent(p->ovWrite.hEvent);
	free(p->pOpen);
	p->pOpen = NULL;
	Frame_FreeReader(&p->reader);
	Queue_Clear(&p->queue);
	p->dwSent = 0;
	p->nState = LINK_NONE;
	p->dwInstance = 0;
	p->fStream = FALSE;
}

// What was asked and will never be answered by TSReader. The queue has to be empty of answers by then
static void Link_AnswerRequests(CONNECTION * c, const char * szError, const char * szMessage)
{
	int nRequests = c->link.nRequests, i;

	c->link.nRequests = 0;
	for (i = 0; i < nRequests; i++)
	{
		JSONVALUE id;

		MakeID(&id, c->link.dRequest[i]);
		SendError(c, &id, szError, szMessage);
	}
}

// Opening didn't work: answer to attach or stream
static void Link_Fail(CONNECTION * c, const char * szError, const char * szMessage)
{
	JSONVALUE id;
	BOOL fHasID = c->link.fHasID;

	MakeID(&id, c->link.dID);
	Link_Close(c);
	SendError(c, fHasID ? &id : NULL, szError, szMessage);
	Link_AnswerRequests(c, "not_attached", "The connection to TSReader couldn't be made.");
}

static void Link_Ended(CONNECTION * c)
{
	DWORD dwInstance = c->link.dwInstance;
	JSONWRITER w;

	if (c->link.nState != LINK_READY)
	{
		Link_Fail(c, "not_running", "This TSReader isn't running any more.");
		return;
	}
	Log("%s: instance %u has ended the connection", c->szAddress, dwInstance);
	Link_Close(c);
	Link_AnswerRequests(c, "not_running", "TSReader was closed.");
	JsonW_Init(&w, 256);
	JsonW_Object(&w, NULL);
	JsonW_String(&w, "event", "detached");
	JsonW_Int(&w, "instance", dwInstance);
	SendAnswer(c, &w);
}

// pRequest: attach or stream from the app
static void Link_Open(CONNECTION * c, DWORD dwInstance, const JSONVALUE * pRequest, BOOL fStream)
{
	LINK * p = &c->link;
	const JSONVALUE * pID = Json_Get(pRequest, "id");
	const JSONVALUE * pMember;
	JSONWRITER w;

	JsonW_Init(&w, FRAME_MAX_REQUEST);
	JsonW_Object(&w, NULL);
	JsonW_Int(&w, "id", 1);
	JsonW_String(&w, "cmd", "open");
	JsonW_String(&w, "kind", fStream ? "stream" : "control");
	for (pMember = fStream ? pRequest->u.pFirst : NULL; pMember != NULL; pMember = pMember->pNext)
		if (strcmp(pMember->szName, "id") != 0 && strcmp(pMember->szName, "cmd") != 0 && strcmp(pMember->szName, "kind") != 0)
			JsonW_Value(&w, pMember->szName, pMember);
	JsonW_EndObject(&w);
	p->pOpen = JsonW_Detach(&w, NULL);
	if (p->pOpen == NULL)
	{
		SendError(c, pID, "bad_request", "The request is too long.");
		return;
	}
	p->nState = LINK_CONNECTING;
	p->dwInstance = dwInstance;
	p->fStream = fStream;
	p->fHasID = pID != NULL;
	p->dID = pID != NULL ? pID->u.dValue : 0;
	p->ullNextTry = GetTickCount64();
	p->ullEnd = p->ullNextTry + ATTACH_TIMEOUT;
	p->reader.dwMaxJSON = FRAME_MAX_JSON;
	p->reader.dwMaxData = fStream ? FRAME_MAX_DATA : 0;
	p->nRequests = 0;
	memset(&c->filter, 0, sizeof(c->filter));
}

static void Link_Connect(CONNECTION * c)
{
	LINK * p = &c->link;
	ULONGLONG ullNow = GetTickCount64();
	OUTFRAME * pFrame;

	if (ullNow < p->ullNextTry)
		return;
	switch (Pipe_Connect(p->dwInstance, &p->hPipe))
	{
	case PIPE_CONNECTED:
		pFrame = NewFrame(FRAME_JSON, p->pOpen, (DWORD)strlen(p->pOpen));
		if (pFrame == NULL)
		{
			Link_Fail(c, "failed", "Not enough memory.");
			return;
		}
		Queue_AddFirst(&p->queue, pFrame);
		p->nState = LINK_OPENING;
		break;
	case PIPE_IS_BUSY:
		p->ullNextTry = ullNow + 100;
		if (ullNow >= p->ullEnd)
			Link_Fail(c, "busy", "TSReader has too many connections.");
		break;
	case PIPE_NOT_TRUSTED:
		Link_Fail(c, "not_supported", "This TSReader can't be controlled from here.");
		break;
	default:
		if (Pipe_IsOurProgram(p->dwInstance))
			Link_Fail(c, "not_supported", "This TSReader has no remote control. It is an older version, or it is just starting or ending.");
		else
			Link_Fail(c, "not_running", "This TSReader isn't running.");
	}
}

static void Link_FrameJSON(CONNECTION * c, const char * pText, int nLength)
{
	LINK * p = &c->link;
	JSONVALUE * pFrame = Json_Parse(pText, nLength, 200000);
	const JSONVALUE * pID = Json_Get(pFrame, "id");
	const char * szEvent = Json_GetString(pFrame, "event", NULL);
	int i;

	if (pFrame == NULL || pFrame->nType != JSON_OBJECT)
	{
		Log("%s: invalid frame from instance %u", c->szAddress, p->dwInstance);
		Json_Free(pFrame);
		Link_Ended(c);
		return;
	}
	if (p->nState == LINK_OPENING)
	{
		// The answer to "open" becomes the one to the request of the app
		if (pID == NULL || pID->nType != JSON_NUMBER || pID->u.dValue != 1)
			;								// an event that was faster
		else if (!Json_GetBool(pFrame, "ok", FALSE))
			Link_Fail(c, Json_GetString(pFrame, "error", "failed"), Json_GetString(pFrame, "message", "TSReader has refused the connection."));
		else
		{
			p->nState = LINK_READY;
			if (p->fHasID)
			{
				JSONVALUE id;
				JSONWRITER w;

				MakeID(&id, p->dID);
				if (p->fStream)
				{
					const JSONVALUE * pMember;

					Answer_Begin(&w, &id, TRUE);
					for (pMember = pFrame->u.pFirst; pMember != NULL; pMember = pMember->pNext)
						if (strcmp(pMember->szName, "id") != 0 && strcmp(pMember->szName, "ok") != 0)
							JsonW_Value(&w, pMember->szName, pMember);
					SendAnswer(c, &w);
				}
				else
				{
					// "attach" is answered with a status: the one of TSReader has the right form already
					char * pStatus;

					JsonW_Init(&w, 256);
					JsonW_Object(&w, NULL);
					JsonW_Value(&w, "id", &id);
					JsonW_String(&w, "cmd", "status");
					JsonW_EndObject(&w);
					pStatus = JsonW_Detach(&w, NULL);
					if (pStatus != NULL)
					{
						OUTFRAME * pRequest = NewFrame(FRAME_JSON, pStatus, (DWORD)strlen(pStatus));

						if (pRequest != NULL)
							Queue_AddFirst(&p->queue, pRequest);
						free(pStatus);
					}
					if (p->nRequests < MAX_REQUESTS)
						p->dRequest[p->nRequests++] = p->dID;
				}
			}
		}
		Json_Free(pFrame);
		return;
	}
	if (pID != NULL && pID->nType == JSON_NUMBER)
	{
		for (i = 0; i < p->nRequests && p->dRequest[i] != pID->u.dValue; i++)
			;
		if (i < p->nRequests)
			p->dRequest[i] = p->dRequest[--p->nRequests];
	}
	if (p->fStream && szEvent != NULL && strcmp(szEvent, "stream") == 0 && strcmp(Json_GetString(pFrame, "state", ""), "start") == 0)
	{
		// What is still waiting belongs to the last stream, nobody will see it any more. Only a frame that has begun has to go on
		OUTFRAME ** ppFrame = &c->queue.pFirst;
		OUTFRAME * pLast = NULL;

		while (*ppFrame != NULL)
		{
			OUTFRAME * pOld = *ppFrame;

			if (pOld->bType == FRAME_DATA && !(pOld == c->queue.pFirst && c->dwQueueSent > 0))
			{
				*ppFrame = pOld->pNext;
				Queue_Count(&c->queue, pOld, -1);
				free(pOld);
			}
			else
			{
				pLast = pOld;
				ppFrame = &pOld->pNext;
			}
		}
		c->queue.pLast = pLast;
		memset(&c->filter, 0, sizeof(c->filter));
	}
	// If the network is very slow, old states of the signal don't help anybody
	if (szEvent == NULL || strcmp(szEvent, "status") != 0 || c->queue.dwBytes < 64 * 1024)
		SendText(c, pText, nLength);
	Json_Free(pFrame);
}

static void Link_FrameData(CONNECTION * c, const BYTE * pData, DWORD dwLength)
{
	ULONGLONG ullNow = GetTickCount64();
	const OUTFRAME * pFrame;
	DWORD dwWaiting = 0;
	BOOL fDropping = c->filter.fDropping;
	int nStart, nLength;

	if (dwLength % 188 != 0)
	{
		Log("%s: %u bytes of stream data aren't whole packets", c->szAddress, dwLength);
		return;
	}
	for (pFrame = c->queue.pFirst; pFrame != NULL; pFrame = pFrame->pNext)
		if (pFrame->bType == FRAME_DATA)
		{
			dwWaiting = (DWORD)(ullNow - pFrame->ullTime);
			break;
		}
	Stream_Filter(&c->filter, pData, dwLength, dwWaiting, c->queue.dwDataBytes, &nStart, &nLength);
	if (c->filter.fDropping != fDropping)
		Log("%s: the network is %s, %u bytes wait", c->szAddress, fDropping ? "fast enough again" : "too slow", c->queue.dwDataBytes);
	if (nLength > 0)
	{
		OUTFRAME * pNew = NewFrame(FRAME_DATA, pData + nStart, nLength);

		if (pNew == NULL)
			c->fEnd = TRUE;
		else
			Queue_Add(&c->queue, pNew);
		c->ullLastSent = ullNow;
	}
}

// Behind the first frame the others wait until TSReader has accepted the connection
static BOOL Link_CanWrite(const LINK * p)
{
	return p->hPipe != NULL && !p->fWriting && p->queue.pFirst != NULL && (p->nState == LINK_READY || p->pOpen != NULL);
}

// TRUE: there may be more to do at once
static BOOL Link_Work(CONNECTION * c)
{
	LINK * p = &c->link;
	DWORD dwDone;
	int nBlocks;

	if (p->nState == LINK_CONNECTING)
		Link_Connect(c);
	if (p->nState == LINK_OPENING && GetTickCount64() >= p->ullEnd)
		Link_Fail(c, "timeout", "TSReader doesn't answer.");
	if (p->hPipe == NULL)
		return FALSE;

	if (p->fWriting && GetOverlappedResult(p->hPipe, &p->ovWrite, &dwDone, FALSE))
	{
		p->fWriting = FALSE;
		ResetEvent(p->ovWrite.hEvent);
		p->dwSent += dwDone;
	}
	else if (p->fWriting && GetLastError() != ERROR_IO_INCOMPLETE)
	{
		p->fWriting = FALSE;
		Link_Ended(c);
		return TRUE;
	}
	while (Link_CanWrite(p))
	{
		OUTFRAME * pFrame = p->queue.pFirst;

		if (p->dwSent == pFrame->dwLength)
		{
			free(Queue_Take(&p->queue));
			p->dwSent = 0;
			free(p->pOpen);					// this was the first one. The others wait for its answer
			p->pOpen = NULL;
			continue;
		}
		if (WriteFile(p->hPipe, pFrame->bData + p->dwSent, pFrame->dwLength - p->dwSent, &dwDone, &p->ovWrite))
		{
			p->dwSent += dwDone;
			ResetEvent(p->ovWrite.hEvent);
		}
		else if (GetLastError() == ERROR_IO_PENDING)
			p->fWriting = TRUE;
		else
		{
			Link_Ended(c);
			return TRUE;
		}
	}

	for (nBlocks = 0; nBlocks < 16; nBlocks++)
	{
		DWORD dwUsed, dwOffset = 0;
		HANDLE hPipe = p->hPipe;

		if (p->fReading)
		{
			if (!GetOverlappedResult(p->hPipe, &p->ovRead, &dwDone, FALSE))
			{
				if (GetLastError() == ERROR_IO_INCOMPLETE)
					return Link_CanWrite(p);
				p->fReading = FALSE;
				Link_Ended(c);
				return TRUE;
			}
			p->fReading = FALSE;
		}
		else
		{
			if (!ReadFile(p->hPipe, p->bBuffer, sizeof(p->bBuffer), &dwDone, &p->ovRead))
			{
				if (GetLastError() != ERROR_IO_PENDING)
				{
					Link_Ended(c);
					return TRUE;
				}
				p->fReading = TRUE;
				return Link_CanWrite(p);		// reading may have given something to write
			}
		}
		// A frame can end the link
		while (dwOffset < dwDone && p->hPipe == hPipe && !c->fEnd)
		{
			int nResult = Frame_Read(&p->reader, p->bBuffer + dwOffset, dwDone - dwOffset, &dwUsed);

			dwOffset += dwUsed;
			if (nResult == FRAME_ERROR)
				Link_Ended(c);
			else if (nResult == FRAME_COMPLETE && p->reader.bType == FRAME_JSON)
				Link_FrameJSON(c, (char *)p->reader.pPayload, p->reader.dwLength);
			else if (nResult == FRAME_COMPLETE && p->nState == LINK_READY)
				Link_FrameData(c, p->reader.pPayload, p->reader.dwLength);
		}
		if (p->hPipe != hPipe || c->fEnd)
			return TRUE;
	}
	return TRUE;
}

static void Link_Request(CONNECTION * c, const JSONVALUE * pID, const char * pText, int nLength)
{
	LINK * p = &c->link;
	OUTFRAME * pFrame;

	if (p->nRequests == MAX_REQUESTS || p->queue.dwBytes > MAX_PIPE_WAITING)
	{
		SendError(c, pID, "busy", "TSReader has too much to do.");
		return;
	}
	pFrame = NewFrame(FRAME_JSON, pText, nLength);
	if (pFrame == NULL)
	{
		SendError(c, pID, "failed", "Not enough memory.");
		return;
	}
	Queue_Add(&p->queue, pFrame);
	if (pID != NULL)
		p->dRequest[p->nRequests++] = pID->u.dValue;
}

// ---- commands of the app

typedef struct tagJOB
{
	MAILBOX * pMailbox;
	JSONVALUE * pRequest;
} JOB;

static DWORD WINAPI JobThread(void * pParameter)
{
	JOB * pJob = pParameter;
	int nLength;
	char * pText = Instances_Command(pJob->pRequest, &nLength);

	if (pText != NULL && Json_Get(pJob->pRequest, "id") != NULL)
	{
		OUTFRAME * pFrame = NewFrame(FRAME_JSON, pText, nLength);

		if (pFrame != NULL)
		{
			AcquireSRWLockExclusive(&pJob->pMailbox->lock);
			Queue_Add(&pJob->pMailbox->queue, pFrame);
			ReleaseSRWLockExclusive(&pJob->pMailbox->lock);
		}
	}
	free(pText);
	InterlockedDecrement(&pJob->pMailbox->lJobs);
	SetEvent(pJob->pMailbox->hEvent);
	Mailbox_Release(pJob->pMailbox);
	Json_Free(pJob->pRequest);
	free(pJob);
	return 0;
}

static void StartJob(CONNECTION * c, const JSONVALUE * pID, const char * pText, int nLength)
{
	JOB * pJob;
	HANDLE hThread;

	if (c->pMailbox->lJobs >= MAX_JOBS)
	{
		SendError(c, pID, "busy", "The PC is still working on the last commands.");
		return;
	}
	pJob = calloc(1, sizeof(JOB));
	if (pJob != NULL)
		pJob->pRequest = Json_Parse(pText, nLength, 4096);
	if (pJob == NULL || pJob->pRequest == NULL)
	{
		free(pJob);
		SendError(c, pID, "failed", "Not enough memory.");
		return;
	}
	pJob->pMailbox = c->pMailbox;
	InterlockedIncrement(&c->pMailbox->lReferences);
	InterlockedIncrement(&c->pMailbox->lJobs);
	hThread = StartThread(JobThread, pJob);
	if (hThread == NULL)
	{
		InterlockedDecrement(&c->pMailbox->lJobs);
		InterlockedDecrement(&c->pMailbox->lReferences);
		Json_Free(pJob->pRequest);
		free(pJob);
		SendError(c, pID, "failed", "Not enough memory.");
		return;
	}
	CloseHandle(hThread);
}

static void WriteAddresses(JSONWRITER * p)
{
	char szAddress[MAX_ADDRESSES][ADDRESS_SIZE];
	int nCount = Settings_GetAddresses(nListenPort, szAddress, MAX_ADDRESSES), i;

	JsonW_Array(p, "addresses");
	for (i = 0; i < nCount; i++)
		JsonW_String(p, NULL, szAddress[i]);
	JsonW_EndArray(p);
}

static BOOL IsAnybodyLoggedIn()
{
	int i;

	for (i = 0; i < MAX_CONNECTIONS; i++)
		if (pConnection[i] != NULL && pConnection[i]->fLoggedIn)
			return TRUE;
	return FALSE;
}

// FALSE: the device was removed in this moment
static BOOL LogIn(CONNECTION * c, const char * szDevice)
{
	AcquireSRWLockExclusive(&csConnections);
	c->fLoggedIn = TRUE;
	lstrcpynA(c->szDevice, szDevice, sizeof(c->szDevice));
	Instances_SetDemand(TRUE);
	ReleaseSRWLockExclusive(&csConnections);
	// From here on Server_Disconnect() finds this connection. If the device was removed before, it isn't found any more
	if (!Devices_Seen(szDevice, c->szAddress))
		return FALSE;
	c->reader.dwMaxJSON = FRAME_MAX_REQUEST;
	c->lListVersion = Instances_GetVersion();
	c->fMayMoveDish = Devices_MayMoveDish(szDevice);
	Guard_Succeeded(c->bAddress);
	Log("%s: logged in", c->szAddress);
	Window_Changed();
	return TRUE;
}

// More than one wrong try in a short time. The code isn't even looked at then
static BOOL IsBlocked(CONNECTION * c, const JSONVALUE * pID)
{
	DWORD dwDelay = Guard_GetDelay(c->bAddress);
	char szMessage[128];

	if (dwDelay == 0)
		return FALSE;
	sprintf(szMessage, "Too many failed attempts. Try again in %u seconds.", dwDelay);
	SendError(c, pID, "busy", szMessage);
	Finish(c);
	return TRUE;
}

static void Command_Hello(CONNECTION * c, const JSONVALUE * pRequest, const JSONVALUE * pID)
{
	JSONWRITER w;
	__int64 nVersion;

	if (c->fHello || c->fLoggedIn)
	{
		SendError(c, pID, "bad_request", "There was a hello already.");
		Finish(c);
		return;
	}
	if (!Json_GetInt(pRequest, "protocol", PROTOCOL_VERSION, PROTOCOL_VERSION, &nVersion))
	{
		Answer_BeginError(&w, pID, "protocol", "The app and the program on the PC have different versions. Please update both.");
		JsonW_Int(&w, "protocol", PROTOCOL_VERSION);
		SendAnswer(c, &w);
		Finish(c);
		return;
	}
	if (!Crypto_Random(c->bNonce, sizeof(c->bNonce)))
	{
		c->fEnd = TRUE;
		return;
	}
	c->fHello = TRUE;
	Answer_Begin(&w, pID, TRUE);
	JsonW_Int(&w, "protocol", PROTOCOL_VERSION);
	JsonW_Base64(&w, "nonce", c->bNonce, sizeof(c->bNonce));
	JsonW_Bool(&w, "pairing", Pairing_IsActive(NULL));
	SendAnswer(c, &w);
}

static void Command_Pair(CONNECTION * c, const JSONVALUE * pRequest, const JSONVALUE * pID)
{
	BYTE bNonce[NONCE_SIZE], bProof[HASH_SIZE], bReply[HASH_SIZE], bToken[TOKEN_SIZE];
	char szID[DEVICE_ID_SIZE], szName[256];
	JSONWRITER w;

	if (Base64_Decode(Json_GetString(pRequest, "nonce", ""), bNonce, sizeof(bNonce)) != sizeof(bNonce) ||
		Base64_Decode(Json_GetString(pRequest, "proof", ""), bProof, sizeof(bProof)) != sizeof(bProof))
	{
		SendError(c, pID, "bad_request", "The request isn't complete.");
		Finish(c);
		return;
	}
	if (IsBlocked(c, pID))
		return;
	switch (Pairing_Check(bCertificateHash, c->bNonce, bNonce, bProof, bReply))
	{
	case PAIR_OFF:
		SendError(c, pID, "pairing_off", "The PC doesn't show a code now. Click on \"Pair a device\" there.");
		Finish(c);
		return;
	case PAIR_WRONG:
		Log("%s: wrong pairing code", c->szAddress);
		Guard_Failed(c->bAddress);
		Window_Changed();
		SendError(c, pID, "wrong_code", "The code is wrong, or it belongs to another PC.");
		Finish(c);
		return;
	}
	if (!Devices_Add(Json_GetString(pRequest, "device", ""), szID, bToken))
	{
		SendError(c, pID, "failed", "The PC couldn't store the device. Too many devices may be paired already.");
		Finish(c);
		return;
	}
	if (!LogIn(c, szID))
	{
		c->fEnd = TRUE;
		return;
	}
	fCertificateNew = FALSE;				// the user has seen it and has started again
	Settings_GetComputerName(szName, sizeof(szName));
	Answer_Begin(&w, pID, TRUE);
	JsonW_Base64(&w, "proof", bReply, sizeof(bReply));
	JsonW_String(&w, "device_id", szID);
	JsonW_Base64(&w, "token", bToken, sizeof(bToken));
	JsonW_String(&w, "name", szName);
	WriteAddresses(&w);
	SendAnswer(c, &w);
	SecureZeroMemory(bToken, sizeof(bToken));
}

static void Command_Auth(CONNECTION * c, const JSONVALUE * pRequest, const JSONVALUE * pID)
{
	const char * szID = Json_GetString(pRequest, "device_id", "");
	BYTE bToken[TOKEN_SIZE] = {0};
	char szName[256];
	JSONWRITER w;
	BOOL fOK;

	fOK = Base64_Decode(Json_GetString(pRequest, "token", ""), bToken, sizeof(bToken)) == sizeof(bToken);
	fOK = Devices_Authenticate(szID, bToken) && fOK;
	SecureZeroMemory(bToken, sizeof(bToken));
	if (!fOK)
	{
		// A device with the right token isn't held up by others that try something from the same address, so this comes later
		if (IsBlocked(c, pID))
			return;
		Log("%s: login refused", c->szAddress);
		Guard_Failed(c->bAddress);
		SendError(c, pID, "auth", "This device isn't known on the PC. It has to be paired again.");
		Finish(c);
		return;
	}
	if (!LogIn(c, szID))
	{
		c->fEnd = TRUE;
		return;
	}
	Settings_GetComputerName(szName, sizeof(szName));
	Answer_Begin(&w, pID, TRUE);
	JsonW_String(&w, "name", szName);
	JsonW_String(&w, "version", REMOTE_VERSION);
	WriteAddresses(&w);
	JsonW_Bool(&w, "positioner", c->fMayMoveDish);
	SendAnswer(c, &w);
}

static void Command_Attach(CONNECTION * c, const JSONVALUE * pRequest, const JSONVALUE * pID)
{
	__int64 nInstance;

	if (!Json_GetInt(pRequest, "instance", 0, 0xffffffff, &nInstance))
	{
		SendError(c, pID, "bad_request", "The number of the instance is missing.");
		return;
	}
	if (c->link.nState == LINK_READY || c->link.nState == LINK_NONE)
	{
		Link_Close(c);
		Link_AnswerRequests(c, "not_attached", "Another TSReader was selected.");
	}
	else
		Link_Fail(c, "not_attached", "Another TSReader was selected.");
	if (nInstance == 0)
		SendOK(c, pID);
	else
		Link_Open(c, (DWORD)nInstance, pRequest, FALSE);
}

static void Command_Stream(CONNECTION * c, const JSONVALUE * pRequest, const JSONVALUE * pID)
{
	__int64 nInstance;

	if (c->link.nState != LINK_NONE)
		SendError(c, pID, "bad_request", "The live stream needs a connection of its own.");
	else if (!Json_GetInt(pRequest, "instance", 1, 0xffffffff, &nInstance))
		SendError(c, pID, "bad_request", "The number of the instance is missing.");
	else
		Link_Open(c, (DWORD)nInstance, pRequest, TRUE);
}

static BOOL IsOneOf(const char * szCommand, const char * const * pszList, int nCount)
{
	int i;

	for (i = 0; i < nCount; i++)
		if (strcmp(szCommand, pszList[i]) == 0)
			return TRUE;
	return FALSE;
}

static void Request(CONNECTION * c, const char * pText, int nLength)
{
	static const char * const szJobs[] = {"profiles", "instances", "start", "close"};
	static const char * const szLogin[] = {"hello", "pair", "auth"};
	static const char * const szInternal[] = {"open", "exit"};	// of the host to TSReader, never from an app
	static const char * const szArcAllowed[] = {"arc_info", "arc_results", "arc_picture", "arc_ignored", "arc_stop"};
	JSONVALUE * pRequest = Json_Parse(pText, nLength, c->fLoggedIn ? 8192 : 64);
	const JSONVALUE * pID = Json_Get(pRequest, "id");
	const char * szCommand = Json_GetString(pRequest, "cmd", "");
	__int64 nID;

	if (pRequest == NULL || pRequest->nType != JSON_OBJECT)
	{
		Log("%s: a frame isn't valid JSON", c->szAddress);
		c->fEnd = TRUE;
	}
	else if (pID != NULL && !Json_ValueToInt(pID, 0, 9007199254740991, &nID))
	{
		Log("%s: invalid id", c->szAddress);
		c->fEnd = TRUE;						// there is no way to answer
	}
	else if (szCommand[0] == '\0' || strlen(szCommand) > 40 || strspn(szCommand, "abcdefghijklmnopqrstuvwxyz0123456789_") != strlen(szCommand))
	{
		SendError(c, pID, "bad_request", "The command is missing.");
		if (!c->fLoggedIn)
			Finish(c);
	}
	else if (!c->fLoggedIn)
	{
		if (strcmp(szCommand, "hello") == 0)
			Command_Hello(c, pRequest, pID);
		else if (c->fHello && strcmp(szCommand, "pair") == 0)
			Command_Pair(c, pRequest, pID);
		else if (c->fHello && strcmp(szCommand, "auth") == 0)
			Command_Auth(c, pRequest, pID);
		else
		{
			SendError(c, pID, "not_allowed", "Not logged in.");
			Finish(c);
		}
	}
	else if (strcmp(szCommand, "ping") == 0)
		SendOK(c, pID);
	else if (IsOneOf(szCommand, szLogin, _countof(szLogin)))
		SendError(c, pID, "bad_request", "Already logged in.");
	else if (IsOneOf(szCommand, szInternal, _countof(szInternal)))
		SendError(c, pID, "unknown_command", "Unknown command.");
	else if (IsOneOf(szCommand, szJobs, _countof(szJobs)))
		StartJob(c, pID, pText, nLength);
	else if (strcmp(szCommand, "stream") == 0)
		Command_Stream(c, pRequest, pID);
	else if (c->link.fStream != (strcmp(szCommand, "stream_set") == 0))
		SendError(c, pID, "bad_request", c->link.fStream ? "This connection is for the live stream." : "There is no live stream in this connection.");
	else if (strcmp(szCommand, "attach") == 0)
		Command_Attach(c, pRequest, pID);
	// Everything about the positioner needs the permission, also what this version doesn't know. Only stopping is always allowed
	else if (strncmp(szCommand, "positioner", 10) == 0 && strcmp(szCommand, "positioner_stop") != 0 && !Devices_MayMoveDish(c->szDevice))
		SendError(c, pID, "not_allowed", "This device may not move the dish. It can be allowed on the PC.");
	// The same for Blindscan the Belt, but looking at what is there moves nothing
	else if (strncmp(szCommand, "arc_", 4) == 0 && !IsOneOf(szCommand, szArcAllowed, _countof(szArcAllowed)) && !Devices_MayMoveDish(c->szDevice))
		SendError(c, pID, "not_allowed", "This device may not move the dish. It can be allowed on the PC.");
	else if (c->link.nState == LINK_NONE)
		SendError(c, pID, "not_attached", "No TSReader is selected.");
	else
		Link_Request(c, pID, pText, nLength);
	Json_Free(pRequest);
}

// ---- the network

// TRUE: there may be more to do at once
static BOOL Receive(CONNECTION * c)
{
	int nSteps;

	for (nSteps = 0; nSteps < 16 && !c->fEnd && !c->fFinish; nSteps++)
	{
		int nResult = Tls_Step(&c->tls);

		if (nResult == TLS_PLAIN)
		{
			const BYTE * p = c->tls.pPlain;
			DWORD dwLength = c->tls.dwPlain, dwUsed;

			while (dwLength > 0 && !c->fEnd && !c->fFinish)
			{
				int nFrame = Frame_Read(&c->reader, p, dwLength, &dwUsed);

				p += dwUsed;
				dwLength -= dwUsed;
				if (nFrame == FRAME_ERROR)
				{
					Log("%s: invalid frame", c->szAddress);
					c->fEnd = TRUE;
				}
				else if (nFrame == FRAME_COMPLETE)
				{
					c->ullLastFrame = GetTickCount64();
					Request(c, (char *)c->reader.pPayload, c->reader.dwLength);
				}
			}
		}
		else if (nResult == TLS_MORE)
		{
			DWORD dwSpace;
			BYTE * p = Tls_GetInput(&c->tls, &dwSpace);
			int nReceived = recv(c->s, (char *)p, dwSpace, 0);

			if (nReceived > 0)
				Tls_InputAdded(&c->tls, nReceived);
			else if (nReceived == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK)
				return FALSE;
			else
				c->fEnd = TRUE;
		}
		else
		{
			if (nResult == TLS_ERROR)
				Log("%s: TLS error 0x%08x", c->szAddress, c->tls.lStatus);
			// The reason goes out if there is one
			if (c->tls.dwOutput > 0)
				Finish(c);
			else
				c->fEnd = TRUE;
		}
	}
	return !c->fFinish;
}

static BOOL FillRecord(CONNECTION * c)
{
	BYTE bPlain[TLS_RECORD_DATA];
	DWORD dwPlain = 0;

	while (c->queue.pFirst != NULL && dwPlain < sizeof(bPlain))
	{
		OUTFRAME * pFrame = c->queue.pFirst;
		DWORD dwPart = min(pFrame->dwLength - c->dwQueueSent, sizeof(bPlain) - dwPlain);

		memcpy(bPlain + dwPlain, pFrame->bData + c->dwQueueSent, dwPart);
		dwPlain += dwPart;
		c->dwQueueSent += dwPart;
		if (c->dwQueueSent == pFrame->dwLength)
		{
			free(Queue_Take(&c->queue));
			c->dwQueueSent = 0;
		}
	}
	c->dwRecordSent = 0;
	c->dwRecord = 0;
	return dwPlain == 0 || Tls_Encrypt(&c->tls, bPlain, dwPlain, c->bRecord, &c->dwRecord);
}

// Sends as much as the network takes. TRUE: there may be more to do at once
static BOOL Send(CONNECTION * c)
{
	int nSteps;

	for (nSteps = 0; nSteps < 16; nSteps++)
	{
		const BYTE * p;
		DWORD dwLength;
		BOOL fRecord = c->dwRecordSent < c->dwRecord;
		int nSent;

		if (!fRecord && c->tls.dwOutput == 0)
		{
			if (c->queue.pFirst == NULL || !c->tls.fEstablished)
			{
				c->ullLastProgress = GetTickCount64();
				return FALSE;
			}
			if (!FillRecord(c))
			{
				c->fEnd = TRUE;
				return FALSE;
			}
			continue;
		}
		// A record that is encrypted already goes first, the other side counts them
		p = fRecord ? c->bRecord + c->dwRecordSent : c->tls.pOutput + c->dwTlsSent;
		dwLength = fRecord ? c->dwRecord - c->dwRecordSent : c->tls.dwOutput - c->dwTlsSent;
		nSent = send(c->s, (const char *)p, dwLength, 0);
		if (nSent <= 0)
		{
			if (nSent == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK)
				return FALSE;
			c->fEnd = TRUE;
			return FALSE;
		}
		c->ullLastProgress = GetTickCount64();
		if (fRecord)
			c->dwRecordSent += nSent;
		else
		{
			c->dwTlsSent += nSent;
			if (c->dwTlsSent == c->tls.dwOutput)
			{
				Tls_FreeOutput(&c->tls);
				c->dwTlsSent = 0;
			}
		}
	}
	return TRUE;
}

static void CheckMailbox(CONNECTION * c)
{
	LONG lVersion;

	AcquireSRWLockExclusive(&c->pMailbox->lock);
	while (c->pMailbox->queue.pFirst != NULL)
	{
		Queue_Add(&c->queue, Queue_Take(&c->pMailbox->queue));
		c->ullLastSent = GetTickCount64();
	}
	ReleaseSRWLockExclusive(&c->pMailbox->lock);
	if (c->fLoggedIn && !c->link.fStream && Devices_MayMoveDish(c->szDevice) != c->fMayMoveDish)
	{
		c->fMayMoveDish = !c->fMayMoveDish;
		if (c->fMayMoveDish)
			SendText(c, "{\"event\":\"device\",\"positioner\":true}", 36);
		else
			SendText(c, "{\"event\":\"device\",\"positioner\":false}", 37);
	}
	lVersion = Instances_GetVersion();
	if (c->fLoggedIn && !c->link.fStream && lVersion != c->lListVersion)
	{
		JSONWRITER w;

		c->lListVersion = lVersion;
		JsonW_Init(&w, MAX_ANSWER);
		JsonW_Object(&w, NULL);
		JsonW_String(&w, "event", "instances");
		Instances_WriteList(&w, "instances");
		SendAnswer(c, &w);
	}
}

// Ends the connection when it has to, returns the time until the next look
static DWORD CheckTime(CONNECTION * c)
{
	ULONGLONG ullNow = GetTickCount64(), ullNext;

	if (c->fFinish)
	{
		if (ullNow >= c->ullFinish || (c->queue.pFirst == NULL && c->dwRecordSent == c->dwRecord && c->tls.dwOutput == 0))
			c->fEnd = TRUE;
		ullNext = c->ullFinish;
	}
	else if (!c->fLoggedIn)
	{
		ullNext = c->ullAccepted + LOGIN_TIMEOUT;
		if (ullNow >= ullNext)
		{
			Log("%s: no login", c->szAddress);
			c->fEnd = TRUE;
		}
	}
	else
	{
		if (ullNow - c->ullLastFrame >= SILENCE_TIMEOUT || ullNow - c->ullLastProgress >= SEND_TIMEOUT)
		{
			Log("%s: the app is silent", c->szAddress);
			c->fEnd = TRUE;
		}
		if (ullNow - c->ullLastSent >= PING_INTERVAL && c->queue.pFirst == NULL)
		{
			SendText(c, "{\"event\":\"ping\"}", 16);
			return 0;						// Send() comes before this function
		}
		ullNext = min(c->ullLastSent + PING_INTERVAL, c->ullLastFrame + SILENCE_TIMEOUT);
		if (c->queue.pFirst != NULL || c->dwRecordSent < c->dwRecord)
			ullNext = c->ullLastProgress + SEND_TIMEOUT;
	}
	if (c->link.nState == LINK_CONNECTING)
		ullNext = min(ullNext, c->link.ullNextTry);
	else if (c->link.nState == LINK_OPENING)
		ullNext = min(ullNext, c->link.ullEnd);
	return ullNext > ullNow ? (DWORD)min(ullNext - ullNow, 5000) : 1;
}

static void Goodbye(CONNECTION * c)
{
	ULONGLONG ullEnd = GetTickCount64() + 500;
	HANDLE hWait[2];
	char szRest[1024];
	int nResult;

	// Only if the last record is complete, otherwise it would be in the middle of it
	if (c->dwRecordSent == c->dwRecord && c->tls.dwOutput == 0)
	{
		Tls_Shutdown(&c->tls);
		if (c->tls.dwOutput > 0)
			send(c->s, (char *)c->tls.pOutput, c->tls.dwOutput, 0);
	}
	// What the app has sent in the meantime is read: otherwise Windows would throw away the last answer
	shutdown(c->s, SD_SEND);
	hWait[0] = c->hEnd;
	hWait[1] = c->hSocket;
	while (GetTickCount64() < ullEnd)
	{
		WSAResetEvent(c->hSocket);
		nResult = recv(c->s, szRest, sizeof(szRest), 0);
		if (nResult == 0 || (nResult == SOCKET_ERROR && WSAGetLastError() != WSAEWOULDBLOCK))
			break;
		if (nResult < 0 && WaitForMultipleObjects(2, hWait, FALSE, 100) == WAIT_OBJECT_0)
			break;
	}
}

static void FreeConnection(CONNECTION * c)
{
	if (c->s != INVALID_SOCKET)
		closesocket(c->s);
	if (c->link.ovRead.hEvent != NULL && c->link.ovWrite.hEvent != NULL)
		Link_Close(c);
	if (c->link.ovRead.hEvent != NULL)
		CloseHandle(c->link.ovRead.hEvent);
	if (c->link.ovWrite.hEvent != NULL)
		CloseHandle(c->link.ovWrite.hEvent);
	if (c->hSocket != NULL)
		CloseHandle(c->hSocket);
	if (c->hEnd != NULL)
		CloseHandle(c->hEnd);
	if (c->pMailbox != NULL)
		Mailbox_Release(c->pMailbox);
	Queue_Clear(&c->queue);
	Frame_FreeReader(&c->reader);
	Tls_Free(&c->tls);
	SecureZeroMemory(c, sizeof(*c));
	free(c);
}

static DWORD WINAPI ConnectionThread(void * pParameter)
{
	CONNECTION * c = pParameter;
	HANDLE hWait[5];
	BOOL fLoggedIn;
	int i;

	Log("%s: connected", c->szAddress);
	hWait[0] = c->hEnd;
	hWait[1] = c->hSocket;
	hWait[2] = c->pMailbox->hEvent;
	hWait[3] = c->link.ovRead.hEvent;
	hWait[4] = c->link.ovWrite.hEvent;
	while (!c->fEnd)
	{
		BOOL fMore = FALSE;
		DWORD dwTime;

		// Before looking at the socket: what comes later sets it again
		WSAResetEvent(c->hSocket);
		if (!c->fFinish)
		{
			fMore = Receive(c);
			fMore = Link_Work(c) || fMore;
			CheckMailbox(c);
		}
		if (!c->fEnd)
			fMore = Send(c) || fMore;
		dwTime = CheckTime(c);
		if (!c->fEnd && WaitForMultipleObjects(5, hWait, FALSE, fMore ? 0 : dwTime) == WAIT_OBJECT_0)
			break;							// ended from outside: at once, nothing more is sent
	}
	if ((c->fLoggedIn || c->fFinish) && WaitForSingleObject(c->hEnd, 0) != WAIT_OBJECT_0)
	{
		AcquireSRWLockExclusive(&csConnections);
		c->fLeaving = TRUE;
		ReleaseSRWLockExclusive(&csConnections);
		Goodbye(c);
	}
	Log("%s: disconnected, %u gaps in the live stream", c->szAddress, c->filter.dwDropped);

	AcquireSRWLockExclusive(&csConnections);
	for (i = 0; i < MAX_CONNECTIONS; i++)
		if (pConnection[i] == c)
			pConnection[i] = NULL;
	fLoggedIn = c->fLoggedIn;
	Instances_SetDemand(IsAnybodyLoggedIn());
	ReleaseSRWLockExclusive(&csConnections);
	if (fLoggedIn)
	{
		Devices_Seen(c->szDevice, c->szAddress);
		Window_Changed();
	}
	FreeConnection(c);
	AcquireSRWLockExclusive(&csConnections);
	nConnections--;
	ReleaseSRWLockExclusive(&csConnections);
	return 0;
}

// What belongs together for the limits, and the text for the window
static void ReadAddress(const SOCKADDR_STORAGE * pAddress, BYTE * pKey, char * szText, int nSize)
{
	static const BYTE bMapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};

	memset(pKey, 0, 16);
	szText[0] = '\0';
	if (pAddress->ss_family == AF_INET)
	{
		const SOCKADDR_IN * p = (const SOCKADDR_IN *)pAddress;

		memcpy(pKey, bMapped, 12);
		memcpy(pKey + 12, &p->sin_addr, 4);
		inet_ntop(AF_INET, &p->sin_addr, szText, nSize);
	}
	else if (pAddress->ss_family == AF_INET6)
	{
		const SOCKADDR_IN6 * p = (const SOCKADDR_IN6 *)pAddress;

		if (memcmp(&p->sin6_addr, bMapped, 12) == 0)
		{
			memcpy(pKey, &p->sin6_addr, 16);
			inet_ntop(AF_INET, (const BYTE *)&p->sin6_addr + 12, szText, nSize);
		}
		else
		{
			// Everybody has a whole network of addresses there
			memcpy(pKey, &p->sin6_addr, 8);
			inet_ntop(AF_INET6, &p->sin6_addr, szText, nSize);
		}
	}
}

// Whoever has IPv6 addresses often has many networks of them
static BOOL IsSameNetwork(const BYTE * p1, const BYTE * p2)
{
	static const BYTE bMapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};

	return memcmp(p1, p2, memcmp(p1, bMapped, 12) == 0 || memcmp(p2, bMapped, 12) == 0 ? 16 : 6) == 0;
}

static int CountNetwork(const BYTE * pAddress)	// places without a login that it takes
{
	int nCount = 0, i;

	for (i = 0; i < MAX_CONNECTIONS; i++)
		nCount += pConnection[i] != NULL && !pConnection[i]->fLoggedIn && !pConnection[i]->fLeaving && IsSameNetwork(pConnection[i]->bAddress, pAddress);
	return nCount;
}

// All places for connections without a login are taken, or all that one address may have (fAddress). The one that has to go:
// - the oldest one of the network that takes the most places, if that has at least two more than the network of the new one,
// - or the oldest one that had enough time, but only from the own network or from one that takes more places.
// So somebody who opens many of them only pushes out themselves and doesn't keep the owner out. With fAddress only one of the same address goes.
// NULL: the new one has to go. Inside csConnections
static CONNECTION * FindPlace(const CONNECTION * pNew, BOOL fAddress)
{
	CONNECTION * pOldest = NULL, * pCrowd = NULL;
	int nOwn = CountNetwork(pNew->bAddress), nMost = 0, nCount, i;

	for (i = 0; i < MAX_CONNECTIONS; i++)
	{
		CONNECTION * p = pConnection[i];

		if (p == NULL || p->fLoggedIn || p->fLeaving || (fAddress && memcmp(p->bAddress, pNew->bAddress, 16) != 0))
			continue;
		nCount = CountNetwork(p->bAddress);
		if ((nCount > nOwn || IsSameNetwork(p->bAddress, pNew->bAddress)) && pNew->ullAccepted - p->ullAccepted > REPLACE_AFTER &&
			(pOldest == NULL || p->ullAccepted < pOldest->ullAccepted))
			pOldest = p;
		if (nCount > nMost || (nCount == nMost && p->ullAccepted < pCrowd->ullAccepted))
		{
			nMost = nCount;
			pCrowd = p;
		}
	}
	return nMost > nOwn + 1 ? pCrowd : pOldest;
}

// Takes the socket
static void Accepted(SOCKET s, const SOCKADDR_STORAGE * pAddress)
{
	CONNECTION * c = calloc(1, sizeof(CONNECTION));
	int nNotLoggedIn = 0, nSame = 0, nSameNotLoggedIn = 0, nBuffer = SOCKET_BUFFER, nPlace = -1, i;
	BOOL fNoDelay = TRUE, fRefuse = FALSE;
	CONNECTION * pOther;
	HANDLE hThread;

	if (c == NULL)
	{
		closesocket(s);
		return;
	}
	c->s = s;
	ReadAddress(pAddress, c->bAddress, c->szAddress, sizeof(c->szAddress));
	c->ullAccepted = c->ullLastFrame = c->ullLastSent = c->ullLastProgress = GetTickCount64();
	c->hSocket = WSACreateEvent();
	c->hEnd = CreateEventW(NULL, TRUE, FALSE, NULL);
	c->link.ovRead.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
	c->link.ovWrite.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
	c->pMailbox = Mailbox_Create();
	Tls_Init(&c->tls, &tlsServer);
	c->reader.dwMaxJSON = FRAME_MAX_LOGIN;
	setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (char *)&fNoDelay, sizeof(fNoDelay));
	setsockopt(s, SOL_SOCKET, SO_SNDBUF, (char *)&nBuffer, sizeof(nBuffer));
	if (c->hSocket == NULL || c->hEnd == NULL || c->link.ovRead.hEvent == NULL || c->link.ovWrite.hEvent == NULL || c->pMailbox == NULL ||
		WSAEventSelect(s, c->hSocket, FD_READ | FD_WRITE | FD_CLOSE) != 0)
	{
		FreeConnection(c);
		return;
	}

	AcquireSRWLockExclusive(&csConnections);
	for (i = 0; i < MAX_CONNECTIONS; i++)
	{
		BOOL fSame;

		pOther = pConnection[i];
		if (pOther == NULL)
		{
			nPlace = i;
			continue;
		}
		fSame = memcmp(pOther->bAddress, c->bAddress, 16) == 0;
		nSame += fSame;
		if (!pOther->fLoggedIn && !pOther->fLeaving)
		{
			nNotLoggedIn++;
			nSameNotLoggedIn += fSame;
		}
	}
	if (nPlace < 0 || nSame >= MAX_PER_ADDRESS || (nSameNotLoggedIn > 0 && Guard_GetDelay(c->bAddress) > 0))
		fRefuse = TRUE;
	else if (nNotLoggedIn >= MAX_NOT_LOGGED_IN || nSameNotLoggedIn >= MAX_NOT_LOGGED_IN_PER_ADDRESS)
	{
		pOther = FindPlace(c, nSameNotLoggedIn >= MAX_NOT_LOGGED_IN_PER_ADDRESS);
		if (pOther != NULL)
		{
			pOther->fLeaving = TRUE;
			SetEvent(pOther->hEnd);
		}
		else
			fRefuse = TRUE;
	}
	if (!fRefuse)
	{
		pConnection[nPlace] = c;
		nConnections++;
	}
	ReleaseSRWLockExclusive(&csConnections);
	if (fRefuse)
	{
		Log("%s: refused, too many connections", c->szAddress);
		FreeConnection(c);
		return;
	}
	hThread = StartThread(ConnectionThread, c);
	if (hThread == NULL)
	{
		AcquireSRWLockExclusive(&csConnections);
		pConnection[nPlace] = NULL;
		nConnections--;
		ReleaseSRWLockExclusive(&csConnections);
		FreeConnection(c);
		return;
	}
	CloseHandle(hThread);
}

static DWORD WINAPI ListenThread(void * pParameter)
{
	HANDLE hWait[3];
	int nCount = 1, i;

	UNREFERENCED_PARAMETER(pParameter);
	hWait[0] = hListenStop;
	for (i = 0; i < 2; i++)
		if (sListen[i] != INVALID_SOCKET)
		{
			hWait[nCount] = WSACreateEvent();
			WSAEventSelect(sListen[i], hWait[nCount], FD_ACCEPT);
			nCount++;
		}
	while (WaitForMultipleObjects(nCount, hWait, FALSE, INFINITE) != WAIT_OBJECT_0)
	{
		for (i = 1; i < nCount; i++)
			WSAResetEvent(hWait[i]);
		for (i = 0; i < 2; i++)
		{
			while (sListen[i] != INVALID_SOCKET)
			{
				SOCKADDR_STORAGE address = {0};
				int nLength = sizeof(address);
				SOCKET s = accept(sListen[i], (SOCKADDR *)&address, &nLength);

				if (s == INVALID_SOCKET)
					break;
				SetHandleInformation((HANDLE)s, HANDLE_FLAG_INHERIT, 0);
				Accepted(s, &address);
			}
		}
	}
	for (i = 1; i < nCount; i++)
		WSACloseEvent(hWait[i]);
	return 0;
}

// nError: of Windows, 0 if it worked
static SOCKET Listen(int nFamily, int nPort, int * pnError)
{
	SOCKADDR_STORAGE address = {0};
	SOCKET s = WSASocketW(nFamily, SOCK_STREAM, IPPROTO_TCP, NULL, 0, WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
	BOOL fOn = TRUE;
	DWORD dwOff = 0;
	int nLength;

	*pnError = 0;
	if (s == INVALID_SOCKET)
	{
		*pnError = WSAGetLastError();
		return s;
	}
	// No other program can take the connections away
	setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (char *)&fOn, sizeof(fOn));
	if (nFamily == AF_INET6)
	{
		SOCKADDR_IN6 * p = (SOCKADDR_IN6 *)&address;

		setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, (char *)&dwOff, sizeof(dwOff));
		p->sin6_family = AF_INET6;
		p->sin6_port = htons((u_short)nPort);
		if (options.fLocal)
		{
			static const BYTE bLoopback[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff, 127, 0, 0, 1};

			memcpy(&p->sin6_addr, bLoopback, 16);	// ::ffff:127.0.0.1, so that a test uses the same socket as the normal program
		}
		nLength = sizeof(*p);
	}
	else
	{
		SOCKADDR_IN * p = (SOCKADDR_IN *)&address;

		p->sin_family = AF_INET;
		p->sin_port = htons((u_short)nPort);
		p->sin_addr.s_addr = htonl(options.fLocal ? INADDR_LOOPBACK : INADDR_ANY);
		nLength = sizeof(*p);
	}
	if (bind(s, (SOCKADDR *)&address, nLength) != 0 || listen(s, 16) != 0)
	{
		*pnError = WSAGetLastError();
		closesocket(s);
		return INVALID_SOCKET;
	}
	return s;
}

static BOOL LoadCertificate(WCHAR * szError, int nSize)
{
	HKEY hKey;
	BOOL fNew;
	SECURITY_STATUS lStatus;

	if (pCertificate != NULL)
		return TRUE;
	hKey = Settings_OpenKey(NULL);
	if (hKey != NULL)
	{
		pCertificate = Certificate_Load(hKey, options.szTest[0] ? L"TSReader RemoteTest" : L"TSReader Remote", &fNew);
		RegCloseKey(hKey);
		if (pCertificate != NULL && fNew)
		{
			DEVICE any;

			fCertificateNew = Devices_GetList(&any, 1) > 0;
		}
	}
	if (pCertificate == NULL || !Certificate_GetHash(pCertificate, bCertificateHash))
	{
		lstrcpynW(szError, L"The certificate for the encryption couldn't be made.", nSize);
		return FALSE;
	}
	lStatus = Tls_OpenServer(&tlsServer, pCertificate);
	if (lStatus != SEC_E_OK)
	{
		_snwprintf(szError, nSize - 1, L"Windows doesn't accept the certificate for the encryption (error 0x%08x).", lStatus);
		szError[nSize - 1] = L'\0';
		CertFreeCertificateContext(pCertificate);
		pCertificate = NULL;
		return FALSE;
	}
	return TRUE;
}

BOOL Server_Start(int nPort, WCHAR * szError, int nSize)
{
	int nError = 0;

	szError[0] = L'\0';
	if (fListening)
		return TRUE;
	if (!LoadCertificate(szError, nSize))
		return FALSE;
	sListen[0] = Listen(AF_INET6, nPort, &nError);			// for IPv4 too
	if (sListen[0] == INVALID_SOCKET)
		sListen[0] = Listen(AF_INET, nPort, &nError);		// IPv6 is switched off
	if (sListen[0] == INVALID_SOCKET)
	{
		if (nError == WSAEADDRINUSE || nError == WSAEACCES)
			_snwprintf(szError, nSize - 1, L"Port %d is used by another program. Choose another one.", nPort);
		else
			_snwprintf(szError, nSize - 1, L"Port %d can't be opened (error %d).", nPort, nError);
		szError[nSize - 1] = L'\0';
		return FALSE;
	}
	if (hListenStop == NULL)
		hListenStop = CreateEventW(NULL, TRUE, FALSE, NULL);
	if (hListenStop != NULL && Instances_Start())
	{
		ResetEvent(hListenStop);
		nListenPort = nPort;
		hListenThread = StartThread(ListenThread, NULL);
	}
	if (hListenThread == NULL)
	{
		closesocket(sListen[0]);
		sListen[0] = INVALID_SOCKET;
		Instances_Stop();
		lstrcpynW(szError, L"There isn't enough memory.", nSize);
		return FALSE;
	}
	fListening = TRUE;
	Log("Listening on port %d", nPort);
	return TRUE;
}

void Server_Stop()
{
	ULONGLONG ullEnd = GetTickCount64() + 10000;
	int nLeft, i;

	if (!fListening)
		return;
	SetEvent(hListenStop);
	WaitForSingleObject(hListenThread, INFINITE);
	CloseHandle(hListenThread);
	hListenThread = NULL;
	for (i = 0; i < 2; i++)
		if (sListen[i] != INVALID_SOCKET)
		{
			closesocket(sListen[i]);
			sListen[i] = INVALID_SOCKET;
		}
	AcquireSRWLockExclusive(&csConnections);
	for (i = 0; i < MAX_CONNECTIONS; i++)
		if (pConnection[i] != NULL)
			SetEvent(pConnection[i]->hEnd);
	ReleaseSRWLockExclusive(&csConnections);
	do
	{
		Sleep(10);
		AcquireSRWLockShared(&csConnections);
		nLeft = nConnections;
		ReleaseSRWLockShared(&csConnections);
	} while (nLeft > 0 && GetTickCount64() < ullEnd);
	Instances_Stop();
	fListening = FALSE;
	Log("Stopped, %d connections left", nLeft);
}

void Server_GetState(SERVERSTATE * pState)
{
	int i, j;

	memset(pState, 0, sizeof(*pState));
	pState->fListening = fListening;
	pState->nPort = nListenPort;
	pState->fCertificateNew = fCertificateNew;
	AcquireSRWLockShared(&csConnections);
	for (i = 0; i < MAX_CONNECTIONS; i++)
	{
		if (pConnection[i] == NULL || !pConnection[i]->fLoggedIn)
			continue;
		for (j = 0; j < i; j++)
			if (pConnection[j] != NULL && pConnection[j]->fLoggedIn && strcmp(pConnection[j]->szDevice, pConnection[i]->szDevice) == 0)
				break;
		if (j < i)
			continue;						// the live stream has a connection of its own
		if (pState->nDevices < _countof(pState->szDevice))
			lstrcpyA(pState->szDevice[pState->nDevices], pConnection[i]->szDevice);
		pState->nDevices++;
	}
	ReleaseSRWLockShared(&csConnections);
}

BOOL Server_IsConnected(const char * szDevice)
{
	BOOL fFound = FALSE;
	int i;

	AcquireSRWLockShared(&csConnections);
	for (i = 0; i < MAX_CONNECTIONS; i++)
		if (pConnection[i] != NULL && pConnection[i]->fLoggedIn && strcmp(pConnection[i]->szDevice, szDevice) == 0)
			fFound = TRUE;
	ReleaseSRWLockShared(&csConnections);
	return fFound;
}

void Server_Disconnect(const char * szDevice)
{
	int i;

	AcquireSRWLockExclusive(&csConnections);
	for (i = 0; i < MAX_CONNECTIONS; i++)
		if (pConnection[i] != NULL && strcmp(pConnection[i]->szDevice, szDevice) == 0)
			SetEvent(pConnection[i]->hEnd);
	ReleaseSRWLockExclusive(&csConnections);
}

void Server_InstancesChanged()
{
	int i;

	AcquireSRWLockShared(&csConnections);
	for (i = 0; i < MAX_CONNECTIONS; i++)
		if (pConnection[i] != NULL && pConnection[i]->fLoggedIn)
			SetEvent(pConnection[i]->pMailbox->hEvent);
	ReleaseSRWLockShared(&csConnections);
}

BOOL Server_GetCertificateHash(BYTE * pHash)
{
	if (pCertificate == NULL)
		return FALSE;
	memcpy(pHash, bCertificateHash, HASH_SIZE);
	return TRUE;
}

void Server_DeleteCertificate()
{
	HKEY hKey = Settings_OpenKey(NULL);

	if (hKey != NULL)
	{
		Certificate_Delete(hKey);
		RegCloseKey(hKey);
	}
}
