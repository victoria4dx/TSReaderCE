// devices.c - the paired devices and the pairing code (TSReader CE)
#include <winsock2.h>
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "remote.h"
#include "crypto.h"

#define DEVICES_KEY L"Devices"

static DEVICE device[MAX_DEVICES];		// the same as in the registry
static int nDevices;
static SRWLOCK csDevices = SRWLOCK_INIT;

static struct
{
	char szCode[PAIR_CODE_LENGTH + 1];	// empty: off
	ULONGLONG ullEnd;					// GetTickCount64()
	int nWrong;
	char szDevice[DEVICE_NAME_SIZE];	// that has used the code
} pairing;
static SRWLOCK csPairing = SRWLOCK_INIT;
#define MAX_WRONG 5

static HKEY OpenDevice(const char * szID)
{
	WCHAR szKey[64];

	_snwprintf(szKey, 63, DEVICES_KEY L"\\%S", szID);
	szKey[63] = L'\0';
	return Settings_OpenKey(szKey);
}

static ULONGLONG GetTimeValue(HKEY hKey, const WCHAR * szValue)
{
	ULONGLONG ullValue;
	DWORD dwSize = sizeof(ullValue);

	return RegGetValueW(hKey, NULL, szValue, RRF_RT_REG_QWORD, NULL, &ullValue, &dwSize) == ERROR_SUCCESS ? ullValue : 0;
}

static void GetTextValue(HKEY hKey, const WCHAR * szValue, char * szText, int nSize)
{
	WCHAR szWide[256];
	DWORD dwSize = sizeof(szWide);

	szText[0] = '\0';
	if (RegGetValueW(hKey, NULL, szValue, RRF_RT_REG_SZ, NULL, szWide, &dwSize) == ERROR_SUCCESS)
		ToUTF8(szWide, szText, nSize);
}

static BOOL SetTextValue(HKEY hKey, const WCHAR * szValue, const char * szText)
{
	WCHAR szWide[256];

	FromUTF8(szText, szWide, 256);
	return RegSetValueExW(hKey, szValue, 0, REG_SZ, (BYTE *)szWide, (lstrlenW(szWide) + 1) * sizeof(WCHAR)) == ERROR_SUCCESS;
}

void Devices_Load()
{
	HKEY hKeyDevices = Settings_OpenKey(DEVICES_KEY);
	WCHAR szID[64];
	DWORD dwIndex;

	AcquireSRWLockExclusive(&csDevices);
	nDevices = 0;
	for (dwIndex = 0; hKeyDevices != NULL && nDevices < MAX_DEVICES; dwIndex++)
	{
		DEVICE * pDevice = &device[nDevices];
		DWORD dwLength = 64, dwAllow, dwSize;
		LONG lResult = RegEnumKeyExW(hKeyDevices, dwIndex, szID, &dwLength, NULL, NULL, NULL, NULL);
		HKEY hKey;

		if (lResult == ERROR_MORE_DATA)
			continue;				// not one of ours
		if (lResult != ERROR_SUCCESS)
			break;
		if (dwLength != DEVICE_ID_SIZE - 1 || RegOpenKeyExW(hKeyDevices, szID, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
			continue;
		memset(pDevice, 0, sizeof(*pDevice));
		dwSize = sizeof(pDevice->bTokenHash);
		if (ToUTF8(szID, pDevice->szID, sizeof(pDevice->szID)) &&
			RegGetValueW(hKey, NULL, L"TokenHash", RRF_RT_REG_BINARY, NULL, pDevice->bTokenHash, &dwSize) == ERROR_SUCCESS && dwSize == sizeof(pDevice->bTokenHash))
		{
			GetTextValue(hKey, L"Name", pDevice->szName, sizeof(pDevice->szName));
			GetTextValue(hKey, L"LastAddress", pDevice->szLastAddress, sizeof(pDevice->szLastAddress));
			dwSize = sizeof(dwAllow);
			pDevice->fAllowPositioner = RegGetValueW(hKey, NULL, L"AllowPositioner", RRF_RT_REG_DWORD, NULL, &dwAllow, &dwSize) == ERROR_SUCCESS && dwAllow == 1;
			pDevice->ullCreated = GetTimeValue(hKey, L"Created");
			pDevice->ullLastSeen = GetTimeValue(hKey, L"LastSeen");
			nDevices++;
		}
		RegCloseKey(hKey);
	}
	ReleaseSRWLockExclusive(&csDevices);
	if (hKeyDevices != NULL)
		RegCloseKey(hKeyDevices);
}

int Devices_GetList(DEVICE * pDevices, int nMax)
{
	int nCount;

	AcquireSRWLockShared(&csDevices);
	nCount = min(nDevices, nMax);
	memcpy(pDevices, device, nCount * sizeof(DEVICE));
	ReleaseSRWLockShared(&csDevices);
	return nCount;
}

// The lock has to be held
static DEVICE * Find(const char * szID)
{
	int i;

	for (i = 0; i < nDevices; i++)
		if (strcmp(device[i].szID, szID) == 0)
			return &device[i];
	return NULL;
}

BOOL Devices_Authenticate(const char * szID, const BYTE * pToken)
{
	BYTE bHash[HASH_SIZE], bExpected[HASH_SIZE] = {0};
	const DEVICE * pDevice;
	BOOL fFound, fEqual;

	if (!Crypto_Hash(pToken, TOKEN_SIZE, bHash))
		return FALSE;
	AcquireSRWLockShared(&csDevices);
	pDevice = Find(szID);
	fFound = pDevice != NULL;
	if (fFound)
		memcpy(bExpected, pDevice->bTokenHash, HASH_SIZE);
	ReleaseSRWLockShared(&csDevices);
	fEqual = Crypto_IsEqual(bHash, bExpected, HASH_SIZE);
	return fFound && fEqual;
}

// Without characters that could confuse the list in the window
static void CleanName(const char * szName, char * szClean, int nSize)
{
	WCHAR szWide[128];
	int i, j;

	FromUTF8(szName, szWide, 65);
	for (i = j = 0; szWide[i]; i++)
	{
		WCHAR c = szWide[i];

		if (c < L' ' || (c >= 0x7f && c < 0xa0) || (c >= 0x200b && c <= 0x200f) || (c >= 0x2028 && c <= 0x202e) || (c >= 0x2060 && c <= 0x206f) || c == 0xfeff)
			continue;
		szWide[j++] = c;
	}
	szWide[j] = L'\0';
	if (j == 0)
		lstrcpyW(szWide, L"Android device");
	ToUTF8(szWide, szClean, nSize);
}

BOOL Devices_Add(const char * szName, char * szID, BYTE * pToken)
{
	DEVICE newDevice = {0};
	BYTE bID[(DEVICE_ID_SIZE - 1) / 2];
	DWORD dwAllow = 0;
	HKEY hKey;
	BOOL fOK = FALSE;
	int i;

	if (!Crypto_Random(bID, sizeof(bID)) || !Crypto_Random(pToken, TOKEN_SIZE) || !Crypto_Hash(pToken, TOKEN_SIZE, newDevice.bTokenHash))
		return FALSE;
	for (i = 0; i < sizeof(bID); i++)
		sprintf(newDevice.szID + 2 * i, "%02x", bID[i]);
	CleanName(szName, newDevice.szName, sizeof(newDevice.szName));
	newDevice.ullCreated = newDevice.ullLastSeen = GetUnixTime();

	AcquireSRWLockExclusive(&csDevices);
	hKey = nDevices < MAX_DEVICES ? OpenDevice(newDevice.szID) : NULL;
	if (hKey != NULL)
	{
		fOK = SetTextValue(hKey, L"Name", newDevice.szName) &&
			  RegSetValueExW(hKey, L"AllowPositioner", 0, REG_DWORD, (BYTE *)&dwAllow, sizeof(dwAllow)) == ERROR_SUCCESS &&
			  RegSetValueExW(hKey, L"Created", 0, REG_QWORD, (BYTE *)&newDevice.ullCreated, sizeof(ULONGLONG)) == ERROR_SUCCESS &&
			  RegSetValueExW(hKey, L"LastSeen", 0, REG_QWORD, (BYTE *)&newDevice.ullLastSeen, sizeof(ULONGLONG)) == ERROR_SUCCESS &&
			  RegSetValueExW(hKey, L"TokenHash", 0, REG_BINARY, newDevice.bTokenHash, sizeof(newDevice.bTokenHash)) == ERROR_SUCCESS;
		RegCloseKey(hKey);
		if (fOK)
		{
			device[nDevices++] = newDevice;
			lstrcpyA(szID, newDevice.szID);
			AcquireSRWLockExclusive(&csPairing);
			lstrcpyA(pairing.szDevice, newDevice.szName);
			ReleaseSRWLockExclusive(&csPairing);
		}
	}
	ReleaseSRWLockExclusive(&csDevices);
	return fOK;
}

void Devices_Remove(const char * szID)
{
	HKEY hKeyDevices = Settings_OpenKey(DEVICES_KEY);
	WCHAR szKey[64];
	DEVICE * pDevice;

	AcquireSRWLockExclusive(&csDevices);
	pDevice = Find(szID);
	if (pDevice != NULL)
	{
		if (hKeyDevices != NULL && FromUTF8(szID, szKey, 64))
			RegDeleteTreeW(hKeyDevices, szKey);
		nDevices--;
		memmove(pDevice, pDevice + 1, (BYTE *)&device[nDevices] - (BYTE *)pDevice);
	}
	ReleaseSRWLockExclusive(&csDevices);
	if (hKeyDevices != NULL)
		RegCloseKey(hKeyDevices);
}

void Devices_SetPositioner(const char * szID, BOOL fAllow)
{
	DEVICE * pDevice;
	DWORD dwAllow = fAllow != 0;

	AcquireSRWLockExclusive(&csDevices);
	pDevice = Find(szID);
	if (pDevice != NULL)
	{
		HKEY hKey = OpenDevice(szID);

		if (hKey != NULL)
		{
			// If it can't be stored, "no" is still valid until the program ends
			if (RegSetValueExW(hKey, L"AllowPositioner", 0, REG_DWORD, (BYTE *)&dwAllow, sizeof(dwAllow)) == ERROR_SUCCESS || !fAllow)
				pDevice->fAllowPositioner = fAllow;
			RegCloseKey(hKey);
		}
		else if (!fAllow)
			pDevice->fAllowPositioner = FALSE;
	}
	ReleaseSRWLockExclusive(&csDevices);
}

BOOL Devices_MayMoveDish(const char * szID)
{
	const DEVICE * pDevice;
	BOOL fAllow;

	AcquireSRWLockShared(&csDevices);
	pDevice = Find(szID);
	fAllow = pDevice != NULL && pDevice->fAllowPositioner;
	ReleaseSRWLockShared(&csDevices);
	return fAllow;
}

BOOL Devices_Seen(const char * szID, const char * szAddress)
{
	DEVICE * pDevice;
	BOOL fFound;

	AcquireSRWLockExclusive(&csDevices);
	pDevice = Find(szID);
	fFound = pDevice != NULL;
	if (fFound)
	{
		HKEY hKey = OpenDevice(szID);

		pDevice->ullLastSeen = GetUnixTime();
		lstrcpynA(pDevice->szLastAddress, szAddress, sizeof(pDevice->szLastAddress));
		if (hKey != NULL)
		{
			RegSetValueExW(hKey, L"LastSeen", 0, REG_QWORD, (BYTE *)&pDevice->ullLastSeen, sizeof(ULONGLONG));
			SetTextValue(hKey, L"LastAddress", pDevice->szLastAddress);
			RegCloseKey(hKey);
		}
	}
	ReleaseSRWLockExclusive(&csDevices);
	return fFound;
}

BOOL Pairing_Start(DWORD dwSeconds, char * szCode)
{
	static const char szDigits[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
	BYTE bRandom[PAIR_CODE_LENGTH];
	int i;

	if (!Crypto_Random(bRandom, sizeof(bRandom)))
		return FALSE;
	AcquireSRWLockExclusive(&csPairing);
	for (i = 0; i < PAIR_CODE_LENGTH; i++)
		pairing.szCode[i] = szDigits[bRandom[i] & 31];
	pairing.szCode[PAIR_CODE_LENGTH] = '\0';
	pairing.nWrong = 0;
	pairing.szDevice[0] = '\0';
	pairing.ullEnd = GetTickCount64() + dwSeconds * 1000;
	lstrcpyA(szCode, pairing.szCode);
	ReleaseSRWLockExclusive(&csPairing);
	SecureZeroMemory(bRandom, sizeof(bRandom));
	return TRUE;
}

// The lock has to be held
static BOOL IsActive()
{
	if (pairing.szCode[0] == '\0')
		return FALSE;
	if (GetTickCount64() < pairing.ullEnd)
		return TRUE;
	SecureZeroMemory(pairing.szCode, sizeof(pairing.szCode));
	return FALSE;
}

void Pairing_Stop()
{
	AcquireSRWLockExclusive(&csPairing);
	SecureZeroMemory(pairing.szCode, sizeof(pairing.szCode));
	ReleaseSRWLockExclusive(&csPairing);
}

BOOL Pairing_IsActive(DWORD * pdwSecondsLeft)
{
	BOOL fActive;

	AcquireSRWLockExclusive(&csPairing);
	fActive = IsActive();
	if (pdwSecondsLeft != NULL)
		*pdwSecondsLeft = fActive ? (DWORD)((pairing.ullEnd - GetTickCount64() + 999) / 1000) : 0;
	ReleaseSRWLockExclusive(&csPairing);
	return fActive;
}

BOOL Pairing_GetDevice(char * szName, int nSize)
{
	AcquireSRWLockShared(&csPairing);
	lstrcpynA(szName, pairing.szDevice, nSize);
	ReleaseSRWLockShared(&csPairing);
	return szName[0] != '\0';
}

static BOOL MakeProof(const char * szCode, const char * szText, const BYTE * pCertificateHash, const BYTE * pHostNonce, const BYTE * pAppNonce, BYTE * pProof)
{
	BYTE bMessage[64 + HASH_SIZE + 2 * NONCE_SIZE];
	DWORD dwText = (DWORD)strlen(szText) + 1;		// with the zero

	memcpy(bMessage, szText, dwText);
	memcpy(bMessage + dwText, pCertificateHash, HASH_SIZE);
	memcpy(bMessage + dwText + HASH_SIZE, pHostNonce, NONCE_SIZE);
	memcpy(bMessage + dwText + HASH_SIZE + NONCE_SIZE, pAppNonce, NONCE_SIZE);
	return Crypto_HMAC(szCode, PAIR_CODE_LENGTH, bMessage, dwText + HASH_SIZE + 2 * NONCE_SIZE, pProof);
}

int Pairing_Check(const BYTE * pCertificateHash, const BYTE * pHostNonce, const BYTE * pAppNonce, const BYTE * pProof, BYTE * pReply)
{
	BYTE bExpected[HASH_SIZE];
	int nResult = PAIR_OFF;

	AcquireSRWLockExclusive(&csPairing);
	if (IsActive())
	{
		nResult = PAIR_WRONG;
		if (MakeProof(pairing.szCode, "TSReaderRemote pair client v1", pCertificateHash, pHostNonce, pAppNonce, bExpected) &&
			Crypto_IsEqual(bExpected, pProof, HASH_SIZE) &&
			MakeProof(pairing.szCode, "TSReaderRemote pair server v1", pCertificateHash, pHostNonce, pAppNonce, pReply))
			nResult = PAIR_OK;
		if (nResult == PAIR_OK || ++pairing.nWrong >= MAX_WRONG)
			SecureZeroMemory(pairing.szCode, sizeof(pairing.szCode));
	}
	ReleaseSRWLockExclusive(&csPairing);
	SecureZeroMemory(bExpected, sizeof(bExpected));
	return nResult;
}
