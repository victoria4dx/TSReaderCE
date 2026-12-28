// tls_ce.h - the server side of TLS 1.2 and 1.3 with Schannel, without any network function (TSReader CE)
#ifndef TLS_CE_H
#define TLS_CE_H

#include <windows.h>
#include <wincrypt.h>
#define SECURITY_WIN32
#include <security.h>

#define TLS_RECORD_DATA 16384			// longest content of a record
#define TLS_RECORD_MAX (TLS_RECORD_DATA + 1024)

#define TLS_MORE 0						// needs more from the network
#define TLS_PLAIN 1						// pPlain and dwPlain have something
#define TLS_CLOSED 2					// the other side has ended the connection
#define TLS_ERROR (-1)

typedef struct tagTLSSERVER
{
	CredHandle hCredentials;
	BOOL fOpen;
} TLSSERVER;

typedef struct tagTLSCONNECTION
{
	const TLSSERVER * pServer;
	CtxtHandle hContext;
	BOOL fContext;						// hContext is valid
	BOOL fEstablished;					// the handshake is over
	BOOL fTLS13;
	SecPkgContext_StreamSizes sizes;
	SECURITY_STATUS lStatus;			// after TLS_ERROR
	int nKeyUpdates;

	BYTE bInput[TLS_RECORD_MAX];		// what has come from the network and isn't used yet
	DWORD dwInput;
	const BYTE * pExtra;				// in bInput, behind the last record
	DWORD dwExtra;
	const BYTE * pPlain;				// content of the last record, until the next Tls_Step()
	DWORD dwPlain;

	BYTE * pOutput;						// has to be sent before anything else: handshake and alerts. The caller frees it with Tls_FreeOutput()
	DWORD dwOutput;
} TLSCONNECTION;

SECURITY_STATUS Tls_OpenServer(TLSSERVER * pServer, PCCERT_CONTEXT pCertificate);
void Tls_CloseServer(TLSSERVER * pServer);

void Tls_Init(TLSCONNECTION * p, const TLSSERVER * pServer);
void Tls_Free(TLSCONNECTION * p);
// Where to put bytes from the network. Only after TLS_MORE
BYTE * Tls_GetInput(TLSCONNECTION * p, DWORD * pdwSpace);
void Tls_InputAdded(TLSCONNECTION * p, DWORD dwLength);
int Tls_Step(TLSCONNECTION * p);
void Tls_FreeOutput(TLSCONNECTION * p);
// pRecord has room for TLS_RECORD_MAX bytes, dwLength is at most TLS_RECORD_DATA
BOOL Tls_Encrypt(TLSCONNECTION * p, const BYTE * pData, DWORD dwLength, BYTE * pRecord, DWORD * pdwRecord);
void Tls_Shutdown(TLSCONNECTION * p);	// puts the goodbye into the output

#endif
