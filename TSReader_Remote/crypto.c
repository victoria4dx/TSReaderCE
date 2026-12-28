// crypto.c - random numbers, hashes and the certificate of the host (TSReader CE)
#include <windows.h>
#include <bcrypt.h>
#include <ncrypt.h>
#include <stdio.h>
#include "crypto.h"

#define VALUE_CERTIFICATE L"Certificate"
#define VALUE_KEY L"CertificateKey"
#define YEARS_VALID 40				// the app compares the certificate itself, so there is no reason to change it

BOOL Crypto_Random(void * pOutput, DWORD dwLength)
{
	return BCRYPT_SUCCESS(BCryptGenRandom(NULL, pOutput, dwLength, BCRYPT_USE_SYSTEM_PREFERRED_RNG));
}

BOOL Crypto_Hash(const void * pData, DWORD dwLength, BYTE * pHash)
{
	return BCRYPT_SUCCESS(BCryptHash(BCRYPT_SHA256_ALG_HANDLE, NULL, 0, (PUCHAR)pData, dwLength, pHash, HASH_SIZE));
}

BOOL Crypto_HMAC(const void * pKey, DWORD dwKeyLength, const void * pData, DWORD dwLength, BYTE * pHash)
{
	return BCRYPT_SUCCESS(BCryptHash(BCRYPT_HMAC_SHA256_ALG_HANDLE, (PUCHAR)pKey, dwKeyLength, (PUCHAR)pData, dwLength, pHash, HASH_SIZE));
}

BOOL Crypto_IsEqual(const void * p1, const void * p2, DWORD dwLength)
{
	const volatile BYTE * pFirst = p1;
	const volatile BYTE * pSecond = p2;
	BYTE bDifference = 0;
	DWORD i;

	for (i = 0; i < dwLength; i++)
		bDifference |= pFirst[i] ^ pSecond[i];
	return bDifference == 0;
}

BOOL Certificate_GetHash(PCCERT_CONTEXT pCertificate, BYTE * pHash)
{
	return Crypto_Hash(pCertificate->pbCertEncoded, pCertificate->cbCertEncoded, pHash);
}

static BOOL SetKey(PCCERT_CONTEXT pCertificate, WCHAR * szKeyName)
{
	CRYPT_KEY_PROV_INFO info = {0};

	info.pwszContainerName = szKeyName;
	info.pwszProvName = MS_KEY_STORAGE_PROVIDER;
	info.dwFlags = CRYPT_SILENT;
	return CertSetCertificateContextProperty(pCertificate, CERT_KEY_PROV_INFO_PROP_ID, 0, &info);
}

static PCCERT_CONTEXT LoadExisting(HKEY hKeySettings)
{
	BYTE bEncoded[4096];
	WCHAR szKeyName[128];
	DWORD dwLength = sizeof(bEncoded), dwNameLength = sizeof(szKeyName), dwSpec;
	PCCERT_CONTEXT pCertificate;
	HCRYPTPROV_OR_NCRYPT_KEY_HANDLE hKey;
	BOOL fFree = FALSE;

	if (RegGetValueW(hKeySettings, NULL, VALUE_CERTIFICATE, RRF_RT_REG_BINARY, NULL, bEncoded, &dwLength) != ERROR_SUCCESS ||
		RegGetValueW(hKeySettings, NULL, VALUE_KEY, RRF_RT_REG_SZ, NULL, szKeyName, &dwNameLength) != ERROR_SUCCESS)
		return NULL;
	pCertificate = CertCreateCertificateContext(X509_ASN_ENCODING, bEncoded, dwLength);
	if (pCertificate == NULL)
		return NULL;
	// The key can be missing, for example when only the registry was copied from another PC
	if (SetKey(pCertificate, szKeyName) &&
		CryptAcquireCertificatePrivateKey(pCertificate, CRYPT_ACQUIRE_ONLY_NCRYPT_KEY_FLAG | CRYPT_ACQUIRE_COMPARE_KEY_FLAG | CRYPT_ACQUIRE_SILENT_FLAG,
		                                  NULL, &hKey, &dwSpec, &fFree))
	{
		if (fFree)
			NCryptFreeObject(hKey);
		return pCertificate;
	}
	CertFreeCertificateContext(pCertificate);
	return NULL;
}

static PCCERT_CONTEXT Create(NCRYPT_KEY_HANDLE hKey)
{
	BYTE bName[128];
	CERT_NAME_BLOB name = {sizeof(bName), bName};
	CRYPT_ALGORITHM_IDENTIFIER algorithm = {0};
	SYSTEMTIME stStart, stEnd;
	FILETIME ft;
	ULARGE_INTEGER uli;

	// Not the name of the PC: everybody who finds the port can read this
	if (!CertStrToNameW(X509_ASN_ENCODING, L"CN=TSReader Remote", CERT_X500_NAME_STR, NULL, bName, &name.cbData, NULL))
		return NULL;
	algorithm.pszObjId = szOID_ECDSA_SHA256;
	// A day earlier, in case the clock of the PC is set back
	GetSystemTimeAsFileTime(&ft);
	uli.LowPart = ft.dwLowDateTime;
	uli.HighPart = ft.dwHighDateTime;
	uli.QuadPart -= 24 * 3600 * 10000000ui64;
	ft.dwLowDateTime = uli.LowPart;
	ft.dwHighDateTime = uli.HighPart;
	FileTimeToSystemTime(&ft, &stStart);
	stEnd = stStart;
	stEnd.wYear += YEARS_VALID;
	if (stEnd.wMonth == 2 && stEnd.wDay == 29)
		stEnd.wDay = 28;
	return CertCreateSelfSignCertificate(hKey, &name, 0, NULL, &algorithm, &stStart, &stEnd, NULL);
}

static PCCERT_CONTEXT CreateNew(HKEY hKeySettings, const WCHAR * szKeyPrefix)
{
	NCRYPT_PROV_HANDLE hProvider = 0;
	NCRYPT_KEY_HANDLE hKey = 0;
	PCCERT_CONTEXT pCertificate = NULL;
	WCHAR szKeyName[128];
	BYTE bRandom[8];
	DWORD dwPolicy = 0;				// can't be exported

	if (!Crypto_Random(bRandom, sizeof(bRandom)))
		return NULL;
	_snwprintf(szKeyName, 127, L"%s %02x%02x%02x%02x%02x%02x%02x%02x", szKeyPrefix, bRandom[0], bRandom[1], bRandom[2], bRandom[3],
		       bRandom[4], bRandom[5], bRandom[6], bRandom[7]);
	szKeyName[127] = L'\0';
	if (FAILED(NCryptOpenStorageProvider(&hProvider, MS_KEY_STORAGE_PROVIDER, 0)))
		return NULL;
	if (SUCCEEDED(NCryptCreatePersistedKey(hProvider, &hKey, BCRYPT_ECDSA_P256_ALGORITHM, szKeyName, 0, 0)))
	{
		if (SUCCEEDED(NCryptSetProperty(hKey, NCRYPT_EXPORT_POLICY_PROPERTY, (PBYTE)&dwPolicy, sizeof(dwPolicy), NCRYPT_PERSIST_FLAG)) &&
			SUCCEEDED(NCryptFinalizeKey(hKey, NCRYPT_SILENT_FLAG)))
		{
			pCertificate = Create(hKey);
			if (pCertificate != NULL && (!SetKey(pCertificate, szKeyName) ||
				RegSetValueExW(hKeySettings, VALUE_CERTIFICATE, 0, REG_BINARY, pCertificate->pbCertEncoded, pCertificate->cbCertEncoded) != ERROR_SUCCESS ||
				RegSetValueExW(hKeySettings, VALUE_KEY, 0, REG_SZ, (BYTE *)szKeyName, (lstrlenW(szKeyName) + 1) * sizeof(WCHAR)) != ERROR_SUCCESS))
			{
				CertFreeCertificateContext(pCertificate);
				pCertificate = NULL;
			}
		}
		if (pCertificate == NULL)
			NCryptDeleteKey(hKey, NCRYPT_SILENT_FLAG);		// frees the handle too
		else
			NCryptFreeObject(hKey);
	}
	NCryptFreeObject(hProvider);
	return pCertificate;
}

PCCERT_CONTEXT Certificate_Load(HKEY hKeySettings, const WCHAR * szKeyPrefix, BOOL * pfNew)
{
	PCCERT_CONTEXT pCertificate = LoadExisting(hKeySettings);

	*pfNew = FALSE;
	if (pCertificate == NULL)
	{
		Certificate_Delete(hKeySettings);
		pCertificate = CreateNew(hKeySettings, szKeyPrefix);
		*pfNew = pCertificate != NULL;
	}
	return pCertificate;
}

void Certificate_Delete(HKEY hKeySettings)
{
	NCRYPT_PROV_HANDLE hProvider;
	NCRYPT_KEY_HANDLE hKey;
	WCHAR szKeyName[128];
	DWORD dwLength = sizeof(szKeyName);

	if (RegGetValueW(hKeySettings, NULL, VALUE_KEY, RRF_RT_REG_SZ, NULL, szKeyName, &dwLength) == ERROR_SUCCESS &&
		SUCCEEDED(NCryptOpenStorageProvider(&hProvider, MS_KEY_STORAGE_PROVIDER, 0)))
	{
		if (SUCCEEDED(NCryptOpenKey(hProvider, &hKey, szKeyName, 0, NCRYPT_SILENT_FLAG)))
			NCryptDeleteKey(hKey, NCRYPT_SILENT_FLAG);
		NCryptFreeObject(hProvider);
	}
	RegDeleteValueW(hKeySettings, VALUE_CERTIFICATE);
	RegDeleteValueW(hKeySettings, VALUE_KEY);
}
