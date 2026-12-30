// remote.h - what the parts of TSReaderRemote.exe know of each other (TSReader CE)
#ifndef REMOTE_H
#define REMOTE_H

#include <winsock2.h>
#include <windows.h>
#include "json_ce.h"

#define REMOTE_VERSION "2.9.1"			// the same as in TSReader.rc
#define PROTOCOL_VERSION 1
#define DEFAULT_PORT 14390
#define UTF8_NAME 1024					// room for the name of a profile

#define THREAD_STACK (256 * 1024)		// address space of the threads, there can be many

// ---- main.c

typedef struct tagOPTIONS
{
	WCHAR szRegistry[128];				// key of TSReader below HKEY_CURRENT_USER
	WCHAR szTest[64];					// -test: name of a key below it that is used instead. Empty: normal operation
	int nPort;							// -port: instead of the one in the settings, 0 if not given
	BOOL fLocal;						// -local: only programs on this PC can connect
	BOOL fTray;							// -tray: starts without showing the window
	BOOL fOffScreen;					// -offscreen: windows where nobody sees them, no icon in the tray
	int nCodeSeconds;					// -codetime: how long a pairing code is valid
	WCHAR szLog[MAX_PATH];				// -log: file for what happens in the connections
} OPTIONS;

extern OPTIONS options;
extern WCHAR szProgramFolder[MAX_PATH];	// with a backslash at the end

void Log(const char * szFormat, ...);
ULONGLONG GetUnixTime();
HANDLE StartThread(LPTHREAD_START_ROUTINE pFunction, void * pParameter);
BOOL ToUTF8(const WCHAR * szInput, char * szOutput, int nSize);
BOOL FromUTF8(const char * szInput, WCHAR * szOutput, int nSize);

// ---- settings.c

typedef struct tagSETTINGS
{
	BOOL fEnabled;						// the switch in the window. FALSE until the user has turned it on
	int nPort;
	char szExternalAddress[256];		// name or address, with or without a port, for access over the Internet
} SETTINGS;

#define MAX_ADDRESSES 8
#define ADDRESS_SIZE 272

HKEY Settings_OpenKey(const WCHAR * szSubKey);	// below ...\Remote, is created if it's missing
void Settings_Load(SETTINGS * pSettings);
BOOL Settings_Save(const SETTINGS * pSettings);
BOOL Settings_GetAutostart();
BOOL Settings_SetAutostart(BOOL fStart);
BOOL Settings_IsAddressValid(const char * szAddress);
// Of this PC in its network, the ones with a way to the Internet first
int Settings_GetLocalAddresses(char (* pszAddress)[ADDRESS_SIZE], int nMax);
// Where the apps can reach this PC: "host:port"
int Settings_GetAddresses(int nPort, char (* pszAddress)[ADDRESS_SIZE], int nMax);
void Settings_GetComputerName(char * szName, int nSize);

// ---- devices.c

#define MAX_DEVICES 64
#define DEVICE_ID_SIZE 33				// 32 hexadecimal digits
#define DEVICE_NAME_SIZE 200			// UTF-8
#define TOKEN_SIZE 32
#define NONCE_SIZE 32

typedef struct tagDEVICE
{
	char szID[DEVICE_ID_SIZE];
	char szName[DEVICE_NAME_SIZE];
	BYTE bTokenHash[32];
	BOOL fAllowPositioner;
	ULONGLONG ullCreated, ullLastSeen;	// Unix time
	char szLastAddress[64];
} DEVICE;

void Devices_Load();
int Devices_GetList(DEVICE * pDevices, int nMax);
BOOL Devices_Authenticate(const char * szID, const BYTE * pToken);
// Makes the ID and the token
BOOL Devices_Add(const char * szName, char * szID, BYTE * pToken);
void Devices_Remove(const char * szID);
void Devices_SetPositioner(const char * szID, BOOL fAllow);
BOOL Devices_MayMoveDish(const char * szID);
BOOL Devices_Seen(const char * szID, const char * szAddress);	// FALSE: it was removed in the meantime

#define PAIR_CODE_LENGTH 12
#define PAIR_OK 0
#define PAIR_OFF 1
#define PAIR_WRONG 2

BOOL Pairing_Start(DWORD dwSeconds, char * szCode);		// szCode: PAIR_CODE_LENGTH + 1 characters
void Pairing_Stop();
BOOL Pairing_IsActive(DWORD * pdwSecondsLeft);
BOOL Pairing_GetDevice(char * szName, int nSize);		// that was paired with the last code
// pReply: proof of the host. The code is used up after PAIR_OK
int Pairing_Check(const BYTE * pCertificateHash, const BYTE * pHostNonce, const BYTE * pAppNonce, const BYTE * pProof, BYTE * pReply);

// ---- pipe.c

#define PIPE_CONNECTED 0
#define PIPE_NOT_FOUND 1				// no such pipe
#define PIPE_IS_BUSY 2					// try again
#define PIPE_NOT_TRUSTED 3				// belongs to another program or user

#define PIPE_NAME L"\\\\.\\pipe\\TSReaderCE-"

int Pipe_Connect(DWORD dwProcess, HANDLE * phPipe);		// doesn't wait
BOOL Pipe_IsOurProgram(DWORD dwProcess);

struct tagPIPECLIENT;
typedef struct tagPIPECLIENT PIPECLIENT;

// For threads that may wait. hStop ends the waiting at once
PIPECLIENT * PipeClient_Open(DWORD dwProcess, HANDLE hStop, DWORD dwTimeout, int * pnError);
void PipeClient_Close(PIPECLIENT * p);
// Next JSON frame, NULL after the time or if the pipe has ended (*pfEnded). Free it with Json_Free()
JSONVALUE * PipeClient_Read(PIPECLIENT * p, DWORD dwTimeout, BOOL * pfEnded);
// Sends a request with "id":nID in it and waits for its answer
JSONVALUE * PipeClient_Call(PIPECLIENT * p, const char * szRequest, int nID, DWORD dwTimeout, BOOL * pfEnded);

// ---- instances.c

BOOL Instances_Start();
void Instances_Stop();
void Instances_SetDemand(BOOL fDemand);	// somebody wants to know the list: only then the instances are watched
LONG Instances_GetVersion();			// changes with the list
BOOL Instances_WriteList(JSONWRITER * p, const char * szName);
// profiles, instances, start and close. Takes up to a minute, so it has to run in a thread of its own. Returns the answer
char * Instances_Command(const JSONVALUE * pRequest, int * pnLength);

// ---- answers, in instances.c

#define MAX_ANSWER (2 * 1024 * 1024)

// Starts an object with id and ok
void Answer_Begin(JSONWRITER * p, const JSONVALUE * pID, BOOL fOK);
void Answer_BeginError(JSONWRITER * p, const JSONVALUE * pID, const char * szError, const char * szMessage);

// ---- server.c

typedef struct tagSERVERSTATE
{
	BOOL fListening;
	int nPort;
	BOOL fCertificateNew;				// the old one was lost, all devices have to be paired again
	int nDevices;						// different ones that are connected
	char szDevice[8][DEVICE_ID_SIZE];	// the first of them
} SERVERSTATE;

// szError: text for the user if it returns FALSE
BOOL Server_Start(int nPort, WCHAR * szError, int nSize);
void Server_Stop();
void Server_GetState(SERVERSTATE * pState);
BOOL Server_IsConnected(const char * szDevice);
void Server_Disconnect(const char * szDevice);		// at once
void Server_InstancesChanged();
BOOL Server_GetCertificateHash(BYTE * pHash);
void Server_DeleteCertificate();		// only for tests

// ---- window.c

BOOL Window_Create(HINSTANCE hInstance);
void Window_Destroy();
BOOL Window_IsMessage(MSG * pMessage);	// the message was for a dialog
void Window_Show();
void Window_Changed();					// from any thread: connections or devices are different now
extern UINT uShowMessage;				// a second start asks to show the window
extern WCHAR szWindowClass[96];

#endif
