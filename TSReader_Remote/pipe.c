// pipe.c - connects to the pipe of a running TSReader (TSReader CE)
#include <winsock2.h>
#include <windows.h>
#include <aclapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "remote.h"
#include "frame_ce.h"

#define PROGRAM_NAME L"TSReaderPro.exe"

static BOOL GetFileIdentity(const WCHAR * szFile, BY_HANDLE_FILE_INFORMATION * pInfo)
{
	HANDLE hFile = CreateFileW(szFile, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
	BOOL fOK;

	if (hFile == INVALID_HANDLE_VALUE)
		return FALSE;
	fOK = GetFileInformationByHandle(hFile, pInfo);
	CloseHandle(hFile);
	return fOK;
}

// Is it TSReaderPro.exe in the folder of this program? The same path can be written in several ways, so the files are compared
BOOL Pipe_IsOurProgram(DWORD dwProcess)
{
	WCHAR szFile[MAX_PATH * 2], szExpected[MAX_PATH + 32];
	BY_HANDLE_FILE_INFORMATION info, expected;
	HANDLE hProcess = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, dwProcess);
	DWORD dwLength = MAX_PATH * 2;
	BOOL fOK;

	if (hProcess == NULL)
		return FALSE;
	fOK = QueryFullProcessImageNameW(hProcess, 0, szFile, &dwLength);
	CloseHandle(hProcess);
	if (!fOK)
		return FALSE;
	_snwprintf(szExpected, MAX_PATH + 31, L"%s" PROGRAM_NAME, szProgramFolder);
	szExpected[MAX_PATH + 31] = L'\0';
	if (_wcsicmp(szFile, szExpected) == 0)
		return TRUE;
	return GetFileIdentity(szFile, &info) && GetFileIdentity(szExpected, &expected) && info.dwVolumeSerialNumber == expected.dwVolumeSerialNumber &&
		   info.nFileIndexHigh == expected.nFileIndexHigh && info.nFileIndexLow == expected.nFileIndexLow;
}

// Another user of this PC could run the same program and offer a pipe that everybody may open
static BOOL IsOwnerTrusted(HANDLE hPipe)
{
	BYTE bUser[256];
	DWORD dwLength;
	HANDLE hToken;
	SID * pOwner;
	SECURITY_DESCRIPTOR * pDescriptor;
	BOOL fOK;

	if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken))
		return FALSE;
	fOK = GetTokenInformation(hToken, TokenUser, bUser, sizeof(bUser), &dwLength);
	CloseHandle(hToken);
	if (!fOK || GetSecurityInfo(hPipe, SE_KERNEL_OBJECT, OWNER_SECURITY_INFORMATION, (PSID *)&pOwner, NULL, NULL, NULL, (PSECURITY_DESCRIPTOR *)&pDescriptor) != ERROR_SUCCESS)
		return FALSE;
	// The administrators own what a program makes that runs as administrator
	fOK = pOwner != NULL && (EqualSid(pOwner, ((TOKEN_USER *)bUser)->User.Sid) || IsWellKnownSid(pOwner, WinBuiltinAdministratorsSid));
	LocalFree(pDescriptor);
	return fOK;
}

int Pipe_Connect(DWORD dwProcess, HANDLE * phPipe)
{
	WCHAR szName[64];
	HANDLE hPipe;
	ULONG ulServer = 0;

	*phPipe = NULL;
	_snwprintf(szName, 63, PIPE_NAME L"%u", dwProcess);
	szName[63] = L'\0';
	// The other side only gets to know who this is, it can't act in the name of the user
	hPipe = CreateFileW(szName, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL);
	if (hPipe == INVALID_HANDLE_VALUE)
	{
		DWORD dwError = GetLastError();

		return dwError == ERROR_PIPE_BUSY ? PIPE_IS_BUSY : dwError == ERROR_ACCESS_DENIED ? PIPE_NOT_TRUSTED : PIPE_NOT_FOUND;
	}
	if (!GetNamedPipeServerProcessId(hPipe, &ulServer) || ulServer != dwProcess || !IsOwnerTrusted(hPipe) || !Pipe_IsOurProgram(dwProcess))
	{
		Log("The pipe of process %u belongs to another program", dwProcess);
		CloseHandle(hPipe);
		return PIPE_NOT_TRUSTED;
	}
	*phPipe = hPipe;
	return PIPE_CONNECTED;
}

struct tagPIPECLIENT
{
	HANDLE hPipe, hStop;
	HANDLE hEvent;
	FRAMEREADER reader;
	BYTE bBuffer[16384];
	DWORD dwBuffer, dwUsed;
};

static DWORD GetTimeLeft(ULONGLONG ullEnd)
{
	ULONGLONG ullNow = GetTickCount64();

	return ullNow < ullEnd ? (DWORD)(ullEnd - ullNow) : 0;
}

// Reads or writes, FALSE after the time, at the stop or if the pipe has ended (*pfEnded)
static BOOL Transfer(PIPECLIENT * p, BOOL fWrite, void * pData, DWORD dwLength, DWORD * pdwDone, ULONGLONG ullEnd, BOOL * pfEnded)
{
	OVERLAPPED ov = {0};
	HANDLE hWait[2];
	BOOL fOK;

	*pdwDone = 0;
	*pfEnded = FALSE;
	ov.hEvent = p->hEvent;
	fOK = fWrite ? WriteFile(p->hPipe, pData, dwLength, NULL, &ov) : ReadFile(p->hPipe, pData, dwLength, NULL, &ov);
	if (!fOK && GetLastError() != ERROR_IO_PENDING)
	{
		*pfEnded = TRUE;
		return FALSE;
	}
	hWait[0] = p->hEvent;
	hWait[1] = p->hStop;
	if (WaitForMultipleObjects(2, hWait, FALSE, GetTimeLeft(ullEnd)) != WAIT_OBJECT_0)
		CancelIoEx(p->hPipe, &ov);
	// Also after CancelIoEx(): the structure is in use until the end
	if (GetOverlappedResult(p->hPipe, &ov, pdwDone, TRUE) && *pdwDone > 0)
		return TRUE;
	*pfEnded = GetLastError() != ERROR_OPERATION_ABORTED;
	return FALSE;
}

JSONVALUE * PipeClient_Read(PIPECLIENT * p, DWORD dwTimeout, BOOL * pfEnded)
{
	ULONGLONG ullEnd = GetTickCount64() + dwTimeout;

	*pfEnded = FALSE;
	while (TRUE)
	{
		while (p->dwUsed < p->dwBuffer)
		{
			DWORD dwUsed;
			int nResult = Frame_Read(&p->reader, p->bBuffer + p->dwUsed, p->dwBuffer - p->dwUsed, &dwUsed);

			p->dwUsed += dwUsed;
			if (nResult == FRAME_ERROR)
			{
				*pfEnded = TRUE;
				return NULL;
			}
			if (nResult == FRAME_COMPLETE && p->reader.bType == FRAME_JSON)
			{
				JSONVALUE * pValue = Json_Parse((char *)p->reader.pPayload, p->reader.dwLength, 200000);

				if (pValue == NULL)
					*pfEnded = TRUE;
				return pValue;
			}
		}
		p->dwUsed = p->dwBuffer = 0;
		if (!Transfer(p, FALSE, p->bBuffer, sizeof(p->bBuffer), &p->dwBuffer, ullEnd, pfEnded))
			return NULL;
	}
}

static BOOL Send(PIPECLIENT * p, const char * szRequest, DWORD dwTimeout, BOOL * pfEnded)
{
	ULONGLONG ullEnd = GetTickCount64() + dwTimeout;
	DWORD dwLength = (DWORD)strlen(szRequest), dwSent = 0, dwDone;
	BYTE * pFrame = malloc(FRAME_HEADER + dwLength);
	BOOL fOK = pFrame != NULL;

	*pfEnded = FALSE;
	if (!fOK)
		return FALSE;
	Frame_PutHeader(pFrame, FRAME_JSON, dwLength);
	memcpy(pFrame + FRAME_HEADER, szRequest, dwLength);
	while (fOK && dwSent < FRAME_HEADER + dwLength)
	{
		fOK = Transfer(p, TRUE, pFrame + dwSent, FRAME_HEADER + dwLength - dwSent, &dwDone, ullEnd, pfEnded);
		dwSent += dwDone;
	}
	free(pFrame);
	return fOK;
}

JSONVALUE * PipeClient_Call(PIPECLIENT * p, const char * szRequest, int nID, DWORD dwTimeout, BOOL * pfEnded)
{
	ULONGLONG ullEnd = GetTickCount64() + dwTimeout;

	if (!Send(p, szRequest, dwTimeout, pfEnded))
		return NULL;
	while (TRUE)
	{
		JSONVALUE * pAnswer = PipeClient_Read(p, GetTimeLeft(ullEnd), pfEnded);
		__int64 nAnswer;

		if (pAnswer == NULL)
			return NULL;
		if (Json_GetInt(pAnswer, "id", nID, nID, &nAnswer))
			return pAnswer;
		Json_Free(pAnswer);			// an event
	}
}

PIPECLIENT * PipeClient_Open(DWORD dwProcess, HANDLE hStop, DWORD dwTimeout, int * pnError)
{
	ULONGLONG ullEnd = GetTickCount64() + dwTimeout;
	PIPECLIENT * p = calloc(1, sizeof(PIPECLIENT));
	JSONVALUE * pAnswer = NULL;
	BOOL fEnded;

	*pnError = PIPE_NOT_FOUND;
	if (p == NULL)
		return NULL;
	p->hStop = hStop;
	p->reader.dwMaxJSON = FRAME_MAX_JSON;
	p->reader.dwMaxData = FRAME_MAX_DATA;
	p->hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
	while (p->hEvent != NULL)
	{
		*pnError = Pipe_Connect(dwProcess, &p->hPipe);
		if (*pnError != PIPE_IS_BUSY || GetTimeLeft(ullEnd) == 0 || WaitForSingleObject(hStop, 50) == WAIT_OBJECT_0)
			break;
	}
	if (p->hPipe != NULL)
		pAnswer = PipeClient_Call(p, "{\"id\":1,\"cmd\":\"open\",\"kind\":\"control\"}", 1, max(GetTimeLeft(ullEnd), 1000), &fEnded);
	if (!Json_GetBool(pAnswer, "ok", FALSE))
	{
		if (p->hPipe != NULL)
			*pnError = PIPE_IS_BUSY;
		PipeClient_Close(p);
		p = NULL;
	}
	Json_Free(pAnswer);
	return p;
}

void PipeClient_Close(PIPECLIENT * p)
{
	if (p == NULL)
		return;
	if (p->hPipe != NULL)
		CloseHandle(p->hPipe);
	if (p->hEvent != NULL)
		CloseHandle(p->hEvent);
	Frame_FreeReader(&p->reader);
	free(p);
}
