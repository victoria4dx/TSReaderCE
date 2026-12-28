// settings.c - settings of the host in the registry, addresses of this PC (TSReader CE)
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "remote.h"

#define RUN_KEY L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define RUN_VALUE L"TSReader Remote"

HKEY Settings_OpenKey(const WCHAR * szSubKey)
{
	WCHAR szKey[512];
	HKEY hKey;

	_snwprintf(szKey, 511, L"%s\\Remote%s%s", options.szRegistry, szSubKey != NULL ? L"\\" : L"", szSubKey != NULL ? szSubKey : L"");
	szKey[511] = L'\0';
	if (RegCreateKeyExW(HKEY_CURRENT_USER, szKey, 0, NULL, 0, KEY_READ | KEY_WRITE, NULL, &hKey, NULL) != ERROR_SUCCESS)
		return NULL;
	return hKey;
}

static DWORD GetNumber(HKEY hKey, const WCHAR * szValue, DWORD dwDefault)
{
	DWORD dwValue, dwSize = sizeof(dwValue);

	return RegGetValueW(hKey, NULL, szValue, RRF_RT_REG_DWORD, NULL, &dwValue, &dwSize) == ERROR_SUCCESS ? dwValue : dwDefault;
}

void Settings_Load(SETTINGS * pSettings)
{
	HKEY hKey = Settings_OpenKey(NULL);
	WCHAR szText[256];
	DWORD dwSize = sizeof(szText);

	memset(pSettings, 0, sizeof(*pSettings));
	pSettings->nPort = DEFAULT_PORT;
	if (hKey != NULL)
	{
		pSettings->fEnabled = GetNumber(hKey, L"Enabled", 0) != 0;
		pSettings->nPort = GetNumber(hKey, L"Port", DEFAULT_PORT);
		if (pSettings->nPort < 1 || pSettings->nPort > 65535)
			pSettings->nPort = DEFAULT_PORT;
		if (RegGetValueW(hKey, NULL, L"ExternalAddress", RRF_RT_REG_SZ, NULL, szText, &dwSize) == ERROR_SUCCESS)
			ToUTF8(szText, pSettings->szExternalAddress, sizeof(pSettings->szExternalAddress));
		if (!Settings_IsAddressValid(pSettings->szExternalAddress))
			pSettings->szExternalAddress[0] = '\0';
		RegCloseKey(hKey);
	}
}

BOOL Settings_Save(const SETTINGS * pSettings)
{
	HKEY hKey = Settings_OpenKey(NULL);
	WCHAR szText[256];
	DWORD dwEnabled = pSettings->fEnabled != 0, dwPort = pSettings->nPort;
	BOOL fOK;

	if (hKey == NULL)
		return FALSE;
	FromUTF8(pSettings->szExternalAddress, szText, 256);
	fOK = RegSetValueExW(hKey, L"Enabled", 0, REG_DWORD, (BYTE *)&dwEnabled, sizeof(DWORD)) == ERROR_SUCCESS &&
		  RegSetValueExW(hKey, L"Port", 0, REG_DWORD, (BYTE *)&dwPort, sizeof(DWORD)) == ERROR_SUCCESS &&
		  RegSetValueExW(hKey, L"ExternalAddress", 0, REG_SZ, (BYTE *)szText, (lstrlenW(szText) + 1) * sizeof(WCHAR)) == ERROR_SUCCESS;
	RegCloseKey(hKey);
	return fOK;
}

static HKEY OpenRunKey(REGSAM access)
{
	WCHAR szKey[256];
	HKEY hKey;

	// A test never changes what is started with Windows
	if (options.szTest[0])
		_snwprintf(szKey, 255, L"%s\\Run", options.szRegistry);
	else
		lstrcpyW(szKey, RUN_KEY);
	szKey[255] = L'\0';
	return RegCreateKeyExW(HKEY_CURRENT_USER, szKey, 0, NULL, 0, access, NULL, &hKey, NULL) == ERROR_SUCCESS ? hKey : NULL;
}

BOOL Settings_GetAutostart()
{
	HKEY hKey = OpenRunKey(KEY_READ);
	BOOL fFound;

	if (hKey == NULL)
		return FALSE;
	fFound = RegQueryValueExW(hKey, RUN_VALUE, NULL, NULL, NULL, NULL) == ERROR_SUCCESS;
	RegCloseKey(hKey);
	return fFound;
}

BOOL Settings_SetAutostart(BOOL fStart)
{
	HKEY hKey = OpenRunKey(KEY_READ | KEY_WRITE), hKeySettings;
	WCHAR szProgram[MAX_PATH], szCommand[MAX_PATH + 16];
	DWORD dwLength, dwStart = fStart != 0;
	LONG lResult;

	if (hKey == NULL)
		return FALSE;
	if (fStart)
	{
		dwLength = GetModuleFileNameW(NULL, szProgram, MAX_PATH);
		if (dwLength == 0 || dwLength >= MAX_PATH)
		{
			RegCloseKey(hKey);
			return FALSE;
		}
		_snwprintf(szCommand, MAX_PATH + 15, L"\"%s\" -tray", szProgram);
		szCommand[MAX_PATH + 15] = L'\0';
		lResult = RegSetValueExW(hKey, RUN_VALUE, 0, REG_SZ, (BYTE *)szCommand, (lstrlenW(szCommand) + 1) * sizeof(WCHAR));
	}
	else
	{
		lResult = RegDeleteValueW(hKey, RUN_VALUE);
		if (lResult == ERROR_FILE_NOT_FOUND)
			lResult = ERROR_SUCCESS;
	}
	RegCloseKey(hKey);
	hKeySettings = Settings_OpenKey(NULL);
	if (hKeySettings != NULL)
	{
		RegSetValueExW(hKeySettings, L"StartWithWindows", 0, REG_DWORD, (BYTE *)&dwStart, sizeof(DWORD));
		RegCloseKey(hKeySettings);
	}
	return lResult == ERROR_SUCCESS;
}

// Splits "host", "host:port", "1:2::3" and "[1:2::3]:port". *pnPort is 0 if there is none
static BOOL SplitAddress(const char * szAddress, char * szHost, int nSize, int * pnPort)
{
	const char * pPort = NULL;
	int nHost, i;

	*pnPort = 0;
	if (szAddress[0] == '[')
	{
		const char * pEnd = strchr(szAddress, ']');

		if (pEnd == NULL || (pEnd[1] != '\0' && pEnd[1] != ':'))
			return FALSE;
		nHost = (int)(pEnd - szAddress) - 1;
		if (pEnd[1] == ':')
			pPort = pEnd + 2;
		szAddress++;
	}
	else
	{
		const char * pColon = strchr(szAddress, ':');

		nHost = (int)strlen(szAddress);
		if (pColon != NULL && strchr(pColon + 1, ':') == NULL)
		{
			nHost = (int)(pColon - szAddress);
			pPort = pColon + 1;
		}
	}
	if (nHost < 1 || nHost >= nSize || szAddress[0] == '-' || szAddress[0] == '.')
		return FALSE;
	for (i = 0; i < nHost; i++)
	{
		char c = szAddress[i];

		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == ':' || c == '_'))
			return FALSE;
	}
	memcpy(szHost, szAddress, nHost);
	szHost[nHost] = '\0';
	if (pPort != NULL)
	{
		if (strlen(pPort) < 1 || strlen(pPort) > 5 || strspn(pPort, "0123456789") != strlen(pPort))
			return FALSE;
		*pnPort = atoi(pPort);
		if (*pnPort < 1 || *pnPort > 65535)
			return FALSE;
	}
	return TRUE;
}

// Empty is valid too: no access over the Internet
BOOL Settings_IsAddressValid(const char * szAddress)
{
	char szHost[256];
	int nPort;

	return szAddress[0] == '\0' || SplitAddress(szAddress, szHost, sizeof(szHost), &nPort);
}

// How good the way to the Internet is through this adapter, 0xffffffff if there is none
static ULONG GetMetric(const MIB_IPFORWARD_TABLE2 * pRoutes, const IP_ADAPTER_ADDRESSES * pAdapter)
{
	ULONG ulBest = 0xffffffff, i;

	for (i = 0; pRoutes != NULL && i < pRoutes->NumEntries; i++)
	{
		const MIB_IPFORWARD_ROW2 * p = &pRoutes->Table[i];

		if (p->DestinationPrefix.PrefixLength == 0 && p->InterfaceIndex == pAdapter->IfIndex && p->Metric + pAdapter->Ipv4Metric < ulBest)
			ulBest = p->Metric + pAdapter->Ipv4Metric;
	}
	return ulBest;
}

int Settings_GetLocalAddresses(char (* pszAddress)[ADDRESS_SIZE], int nMax)
{
	ULONG ulSize = 32768, ulResult;
	IP_ADAPTER_ADDRESSES * pAdapters = NULL;
	IP_ADAPTER_ADDRESSES * pAdapter;
	MIB_IPFORWARD_TABLE2 * pRoutes = NULL;
	struct
	{
		BYTE bIP[4];
		ULONG ulMetric;
	} found[32], best;
	int nCount = 0, nResult, nTry, i;

	if (GetIpForwardTable2(AF_INET, &pRoutes) != NO_ERROR)
		pRoutes = NULL;
	for (nTry = 0; nTry < 3; nTry++)
	{
		IP_ADAPTER_ADDRESSES * pNew = realloc(pAdapters, ulSize);

		if (pNew == NULL)
			break;
		pAdapters = pNew;
		ulResult = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
			                            NULL, pAdapters, &ulSize);
		if (ulResult == ERROR_BUFFER_OVERFLOW)
			continue;
		if (ulResult != ERROR_SUCCESS)
			break;
		for (pAdapter = pAdapters; pAdapter != NULL; pAdapter = pAdapter->Next)
		{
			IP_ADAPTER_UNICAST_ADDRESS * pUnicast;

			if (pAdapter->OperStatus != IfOperStatusUp || pAdapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK)
				continue;
			for (pUnicast = pAdapter->FirstUnicastAddress; pUnicast != NULL && nCount < _countof(found); pUnicast = pUnicast->Next)
			{
				const BYTE * pIP = (const BYTE *)&((SOCKADDR_IN *)pUnicast->Address.lpSockaddr)->sin_addr;

				if (pUnicast->Address.lpSockaddr->sa_family != AF_INET || pIP[0] == 127 || (pIP[0] == 169 && pIP[1] == 254))
					continue;
				memcpy(found[nCount].bIP, pIP, 4);
				found[nCount++].ulMetric = GetMetric(pRoutes, pAdapter);
			}
		}
		break;
	}
	free(pAdapters);
	if (pRoutes != NULL)
		FreeMibTable(pRoutes);
	// First the one Windows itself uses for the Internet, last the ones without a router
	for (nResult = 0; nResult < nMax && nResult < nCount; nResult++)
	{
		int nBest = nResult;

		for (i = nResult + 1; i < nCount; i++)
			if (found[i].ulMetric < found[nBest].ulMetric)
				nBest = i;
		best = found[nBest];
		memmove(&found[nResult + 1], &found[nResult], (nBest - nResult) * sizeof(found[0]));
		found[nResult] = best;
		sprintf(pszAddress[nResult], "%u.%u.%u.%u", best.bIP[0], best.bIP[1], best.bIP[2], best.bIP[3]);
	}
	return nResult;
}

int Settings_GetAddresses(int nPort, char (* pszAddress)[ADDRESS_SIZE], int nMax)
{
	SETTINGS settings;
	char szHost[256];
	int nCount, nExternalPort, i;

	if (options.fLocal)
	{
		sprintf(pszAddress[0], "127.0.0.1:%d", nPort);
		nCount = 1;
	}
	else
	{
		nCount = Settings_GetLocalAddresses(pszAddress, nMax - 1);
		for (i = 0; i < nCount; i++)
			sprintf(pszAddress[i] + strlen(pszAddress[i]), ":%d", nPort);
	}
	Settings_Load(&settings);
	if (settings.szExternalAddress[0] && nCount < nMax && SplitAddress(settings.szExternalAddress, szHost, sizeof(szHost), &nExternalPort))
	{
		if (nExternalPort == 0)
			nExternalPort = nPort;
		sprintf(pszAddress[nCount++], strchr(szHost, ':') != NULL ? "[%s]:%d" : "%s:%d", szHost, nExternalPort);
	}
	return nCount;
}

void Settings_GetComputerName(char * szName, int nSize)
{
	WCHAR szWide[256];
	DWORD dwLength = 256;

	if (!GetComputerNameExW(ComputerNamePhysicalDnsHostname, szWide, &dwLength) || !ToUTF8(szWide, szName, nSize))
		lstrcpynA(szName, "PC", nSize);
}
