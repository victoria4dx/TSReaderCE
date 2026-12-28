// tls_ce.c - the server side of TLS 1.2 and 1.3 with Schannel, without any network function (TSReader CE)
#include <windows.h>
#include <winternl.h>
#define SCHANNEL_USE_BLACKLISTS			// for SCH_CREDENTIALS
#include "tls_ce.h"
#include <schannel.h>
#include <stdlib.h>
#include <string.h>

#define CONTEXT_FLAGS (ASC_REQ_STREAM | ASC_REQ_CONFIDENTIALITY | ASC_REQ_REPLAY_DETECT | ASC_REQ_SEQUENCE_DETECT | ASC_REQ_ALLOCATE_MEMORY | ASC_REQ_EXTENDED_ERROR)
#define MAX_KEY_UPDATES 1000

SECURITY_STATUS Tls_OpenServer(TLSSERVER * pServer, PCCERT_CONTEXT pCertificate)
{
	SCH_CREDENTIALS credentials = {0};
	TLS_PARAMETERS parameters = {0};
	SCHANNEL_CRED old = {0};
	SECURITY_STATUS lStatus;
	WCHAR szPackage[] = UNISP_NAME_W;

	memset(pServer, 0, sizeof(*pServer));
	parameters.grbitDisabledProtocols = ~(DWORD)(SP_PROT_TLS1_2_SERVER | SP_PROT_TLS1_3_SERVER);
	credentials.dwVersion = SCH_CREDENTIALS_VERSION;
	credentials.cCreds = 1;
	credentials.paCred = &pCertificate;
	// Without reconnects every connection proves again that the host has the private key
	credentials.dwFlags = SCH_USE_STRONG_CRYPTO | SCH_CRED_DISABLE_RECONNECTS;
	credentials.cTlsParameters = 1;
	credentials.pTlsParameters = &parameters;
	lStatus = AcquireCredentialsHandleW(NULL, szPackage, SECPKG_CRED_INBOUND, NULL, &credentials, NULL, NULL, &pServer->hCredentials, NULL);
	if (lStatus != SEC_E_OK)
	{
		// Windows 10 before version 1809 doesn't know this structure, and no TLS 1.3 either
		old.dwVersion = SCHANNEL_CRED_VERSION;
		old.cCreds = 1;
		old.paCred = &pCertificate;
		old.grbitEnabledProtocols = SP_PROT_TLS1_2_SERVER;
		old.dwFlags = SCH_USE_STRONG_CRYPTO | SCH_CRED_DISABLE_RECONNECTS;
		if (AcquireCredentialsHandleW(NULL, szPackage, SECPKG_CRED_INBOUND, NULL, &old, NULL, NULL, &pServer->hCredentials, NULL) != SEC_E_OK)
			return lStatus;
	}
	pServer->fOpen = TRUE;
	return SEC_E_OK;
}

void Tls_CloseServer(TLSSERVER * pServer)
{
	if (pServer->fOpen)
		FreeCredentialsHandle(&pServer->hCredentials);
	pServer->fOpen = FALSE;
}

void Tls_Init(TLSCONNECTION * p, const TLSSERVER * pServer)
{
	memset(p, 0, sizeof(*p));
	p->pServer = pServer;
}

void Tls_FreeOutput(TLSCONNECTION * p)
{
	free(p->pOutput);
	p->pOutput = NULL;
	p->dwOutput = 0;
}

void Tls_Free(TLSCONNECTION * p)
{
	if (p->fContext)
		DeleteSecurityContext(&p->hContext);
	p->fContext = FALSE;
	Tls_FreeOutput(p);
	SecureZeroMemory(p->bInput, sizeof(p->bInput));
}

BYTE * Tls_GetInput(TLSCONNECTION * p, DWORD * pdwSpace)
{
	*pdwSpace = sizeof(p->bInput) - p->dwInput;
	return p->bInput + p->dwInput;
}

void Tls_InputAdded(TLSCONNECTION * p, DWORD dwLength)
{
	p->dwInput += dwLength;
}

static BOOL AddOutput(TLSCONNECTION * p, const void * pData, DWORD dwLength)
{
	BYTE * pNew = realloc(p->pOutput, p->dwOutput + dwLength);

	if (pNew == NULL)
		return FALSE;
	memcpy(pNew + p->dwOutput, pData, dwLength);
	p->pOutput = pNew;
	p->dwOutput += dwLength;
	return TRUE;
}

static int Fail(TLSCONNECTION * p, SECURITY_STATUS lStatus)
{
	p->lStatus = lStatus;
	return TLS_ERROR;
}

// Everything in front of the last dwExtra bytes has been used
static void KeepExtra(TLSCONNECTION * p, DWORD dwExtra)
{
	memmove(p->bInput, p->bInput + p->dwInput - dwExtra, dwExtra);
	p->dwInput = dwExtra;
}

// For the handshake, and for what comes later in TLS 1.3. TLS_PLAIN: done, there may be more in the input
static int Handshake(TLSCONNECTION * p)
{
	while (TRUE)
	{
		SecBuffer input[2] = {{p->dwInput, SECBUFFER_TOKEN, p->bInput}, {0, SECBUFFER_EMPTY, NULL}};
		SecBuffer output[2] = {{0, SECBUFFER_TOKEN, NULL}, {0, SECBUFFER_ALERT, NULL}};
		SecBufferDesc inputs = {SECBUFFER_VERSION, 2, input};
		SecBufferDesc outputs = {SECBUFFER_VERSION, 2, output};
		SECURITY_STATUS lStatus;
		DWORD dwFlags = 0, dwExtra;
		BOOL fOK = TRUE;
		int i;

		if (p->dwInput == 0)
			return TLS_MORE;
		// Nothing but a TLS handshake gets as far as Schannel
		if (!p->fContext && (p->bInput[0] != 0x16 || (p->dwInput > 1 && p->bInput[1] != 3)))
			return Fail(p, SEC_E_INVALID_TOKEN);
		lStatus = AcceptSecurityContext((CredHandle *)&p->pServer->hCredentials, p->fContext ? &p->hContext : NULL, &inputs, CONTEXT_FLAGS, 0,
			                            p->fContext ? NULL : &p->hContext, &outputs, &dwFlags, NULL);
		if (lStatus == SEC_E_INCOMPLETE_MESSAGE)
			return p->dwInput == sizeof(p->bInput) ? Fail(p, lStatus) : TLS_MORE;
		if (SUCCEEDED(lStatus))
			p->fContext = TRUE;
		for (i = 0; i < 2; i++)
		{
			if (output[i].pvBuffer == NULL)
				continue;
			if (output[i].cbBuffer > 0 && (SUCCEEDED(lStatus) || (dwFlags & ASC_RET_EXTENDED_ERROR)))
				fOK = AddOutput(p, output[i].pvBuffer, output[i].cbBuffer) && fOK;
			FreeContextBuffer(output[i].pvBuffer);
		}
		if (FAILED(lStatus))
			return Fail(p, lStatus);
		if (!fOK)
			return Fail(p, SEC_E_INSUFFICIENT_MEMORY);
		dwExtra = input[1].BufferType == SECBUFFER_EXTRA ? input[1].cbBuffer : 0;
		if (dwExtra >= p->dwInput)
			return Fail(p, SEC_E_INVALID_TOKEN);	// nothing was used, it would go on for ever
		KeepExtra(p, dwExtra);
		if (lStatus == SEC_I_CONTINUE_NEEDED)
			continue;
		if (lStatus != SEC_E_OK)
			return Fail(p, lStatus);
		break;
	}
	if (!p->fEstablished)
	{
		SecPkgContext_ConnectionInfo info = {0};
		SECURITY_STATUS lStatus = QueryContextAttributesW(&p->hContext, SECPKG_ATTR_STREAM_SIZES, &p->sizes);

		if (lStatus == SEC_E_OK)
			lStatus = QueryContextAttributesW(&p->hContext, SECPKG_ATTR_CONNECTION_INFO, &info);
		if (lStatus != SEC_E_OK)
			return Fail(p, lStatus);
		if (p->sizes.cbHeader + p->sizes.cbTrailer + TLS_RECORD_DATA > TLS_RECORD_MAX || p->sizes.cbMaximumMessage < TLS_RECORD_DATA)
			return Fail(p, SEC_E_INTERNAL_ERROR);
		p->fTLS13 = (info.dwProtocol & SP_PROT_TLS1_3) != 0;
		p->fEstablished = TRUE;
	}
	return TLS_PLAIN;
}

int Tls_Step(TLSCONNECTION * p)
{
	p->pPlain = NULL;
	p->dwPlain = 0;
	if (p->pExtra != NULL)
	{
		memmove(p->bInput, p->pExtra, p->dwExtra);
		p->dwInput = p->dwExtra;
		p->pExtra = NULL;
		p->dwExtra = 0;
	}
	if (!p->fEstablished)
	{
		int nResult = Handshake(p);

		if (nResult != TLS_PLAIN)
			return nResult;
	}
	while (p->dwInput > 0)
	{
		SecBuffer buffer[4] = {{p->dwInput, SECBUFFER_DATA, p->bInput}, {0, SECBUFFER_EMPTY, NULL}, {0, SECBUFFER_EMPTY, NULL}, {0, SECBUFFER_EMPTY, NULL}};
		SecBufferDesc buffers = {SECBUFFER_VERSION, 4, buffer};
		SECURITY_STATUS lStatus = DecryptMessage(&p->hContext, &buffers, 0, NULL);
		DWORD dwExtra = 0;
		int i;

		if (lStatus == SEC_E_INCOMPLETE_MESSAGE)
			return p->dwInput == sizeof(p->bInput) ? Fail(p, lStatus) : TLS_MORE;
		if (lStatus == SEC_I_CONTEXT_EXPIRED)
			return TLS_CLOSED;
		if (lStatus != SEC_E_OK && lStatus != SEC_I_RENEGOTIATE)
			return Fail(p, lStatus);
		for (i = 0; i < 4; i++)
		{
			if (buffer[i].BufferType == SECBUFFER_DATA && buffer[i].cbBuffer > 0)
			{
				p->pPlain = buffer[i].pvBuffer;
				p->dwPlain = buffer[i].cbBuffer;
			}
			else if (buffer[i].BufferType == SECBUFFER_EXTRA && buffer[i].cbBuffer <= p->dwInput)
				dwExtra = buffer[i].cbBuffer;
		}
		if (lStatus == SEC_I_RENEGOTIATE)
		{
			int nResult;

			// In TLS 1.3 the other side changes its keys this way. Everything else, like a new handshake in TLS 1.2, isn't needed
			if (!p->fTLS13 || ++p->nKeyUpdates > MAX_KEY_UPDATES || dwExtra == 0)
				return Fail(p, SEC_E_UNSUPPORTED_FUNCTION);
			p->pPlain = NULL;
			p->dwPlain = 0;
			KeepExtra(p, dwExtra);
			nResult = Handshake(p);
			if (nResult != TLS_PLAIN)
				return nResult == TLS_MORE ? Fail(p, SEC_E_INCOMPLETE_MESSAGE) : nResult;
			continue;
		}
		if (p->dwPlain > 0)
		{
			// The content lies in front of the rest, so that is moved away with the next call
			p->pExtra = p->bInput + p->dwInput - dwExtra;
			p->dwExtra = dwExtra;
			return TLS_PLAIN;
		}
		KeepExtra(p, dwExtra);
	}
	return TLS_MORE;
}

BOOL Tls_Encrypt(TLSCONNECTION * p, const BYTE * pData, DWORD dwLength, BYTE * pRecord, DWORD * pdwRecord)
{
	SecBuffer buffer[4];
	SecBufferDesc buffers = {SECBUFFER_VERSION, 4, buffer};

	if (!p->fEstablished || dwLength > TLS_RECORD_DATA)
		return FALSE;
	memcpy(pRecord + p->sizes.cbHeader, pData, dwLength);
	buffer[0].BufferType = SECBUFFER_STREAM_HEADER;
	buffer[0].pvBuffer = pRecord;
	buffer[0].cbBuffer = p->sizes.cbHeader;
	buffer[1].BufferType = SECBUFFER_DATA;
	buffer[1].pvBuffer = pRecord + p->sizes.cbHeader;
	buffer[1].cbBuffer = dwLength;
	buffer[2].BufferType = SECBUFFER_STREAM_TRAILER;
	buffer[2].pvBuffer = pRecord + p->sizes.cbHeader + dwLength;
	buffer[2].cbBuffer = p->sizes.cbTrailer;
	buffer[3].BufferType = SECBUFFER_EMPTY;
	buffer[3].pvBuffer = NULL;
	buffer[3].cbBuffer = 0;
	if (EncryptMessage(&p->hContext, 0, &buffers, 0) != SEC_E_OK)
		return FALSE;
	*pdwRecord = buffer[0].cbBuffer + buffer[1].cbBuffer + buffer[2].cbBuffer;
	return TRUE;
}

void Tls_Shutdown(TLSCONNECTION * p)
{
	DWORD dwShutdown = SCHANNEL_SHUTDOWN, dwFlags = 0;
	SecBuffer control = {sizeof(dwShutdown), SECBUFFER_TOKEN, &dwShutdown};
	SecBufferDesc controls = {SECBUFFER_VERSION, 1, &control};
	SecBuffer output = {0, SECBUFFER_TOKEN, NULL};
	SecBufferDesc outputs = {SECBUFFER_VERSION, 1, &output};

	if (!p->fEstablished || ApplyControlToken(&p->hContext, &controls) != SEC_E_OK)
		return;
	AcceptSecurityContext((CredHandle *)&p->pServer->hCredentials, &p->hContext, NULL, CONTEXT_FLAGS, 0, NULL, &outputs, &dwFlags, NULL);
	if (output.pvBuffer != NULL)
	{
		AddOutput(p, output.pvBuffer, output.cbBuffer);
		FreeContextBuffer(output.pvBuffer);
	}
}
