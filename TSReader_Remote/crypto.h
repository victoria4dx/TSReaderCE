// crypto.h - random numbers, hashes and the certificate of the host (TSReader CE)
#ifndef CRYPTO_H
#define CRYPTO_H

#include <windows.h>
#include <wincrypt.h>

#define HASH_SIZE 32				// SHA-256

BOOL Crypto_Random(void * pOutput, DWORD dwLength);
BOOL Crypto_Hash(const void * pData, DWORD dwLength, BYTE * pHash);
BOOL Crypto_HMAC(const void * pKey, DWORD dwKeyLength, const void * pData, DWORD dwLength, BYTE * pHash);
// Takes the same time wherever the first difference is
BOOL Crypto_IsEqual(const void * p1, const void * p2, DWORD dwLength);

// The certificate is in the registry, its private key in the key storage of the user, from where it can't be exported.
// *pfNew: there was none, or its key was gone, so all apps have to be paired again
PCCERT_CONTEXT Certificate_Load(HKEY hKeySettings, const WCHAR * szKeyPrefix, BOOL * pfNew);
BOOL Certificate_GetHash(PCCERT_CONTEXT pCertificate, BYTE * pHash);
void Certificate_Delete(HKEY hKeySettings);

#endif
