// devicepick_ce.c - the device number of the TBS source modules
//
// With several cards of the same model, all of them have tuners with the same names, and the device number says which one it is. The
// modules go through the list of Windows, open each tuner with their name and connect it, until enough of them have been skipped. But one
// that can't be opened or connected isn't counted, and that happens when another program uses it. So with the first two of three
// cards in use there was no device 2 ("Cannot connect to requested DVB-S tuner"), and device 1 was the third card while the first one was in
// use. Here the number is the place in the list of Windows, used or not: the module only gets to see this one tuner, as its
// device 0. That also keeps it from opening the tuners of the other cards while it searches.
// Device 0 is left to the module: it has always taken the first one that is free
#define COBJMACROS
#include <windows.h>
#include <strmif.h>
#include <stdio.h>
#include "devicepick_ce.h"

static const GUID guidDeviceEnum = {0x62BE5D10, 0x60EB, 0x11d0, {0xBD, 0x3B, 0x00, 0xA0, 0xC9, 0x11, 0xCE, 0x86}};
static const GUID guidICreateDevEnum = {0x29840822, 0x5B84, 0x11D0, {0xBD, 0x3B, 0x00, 0xA0, 0xC9, 0x11, 0xCE, 0x86}};
static const GUID guidIPropertyBag = {0x55272A00, 0x42CB, 0x11CE, {0x81, 0x35, 0x00, 0xAA, 0x00, 0x4B, 0xB8, 0x51}};
static const GUID guidIEnumMoniker = {0x00000102, 0x0000, 0x0000, {0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const GUID guidIUnknown = {0x00000000, 0x0000, 0x0000, {0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const GUID guidFilterGraph = {0xe436ebb3, 0x524f, 0x11ce, {0x9f, 0x53, 0x00, 0x20, 0xaf, 0x0b, 0xa7, 0x70}};
static const GUID guidTuners = {0x71985F48, 0x1CA1, 0x11d3, {0x9C, 0xC8, 0x00, 0xC0, 0x4F, 0x79, 0x71, 0xE0}};	// KSCATEGORY_BDA_NETWORK_TUNER

static BOOL fKnown;				// it's one of the modules that count like this
static int nWanted, nFound;		// device number, tuners with the name of the module in the list
static IMoniker * pWanted;		// only while the module is being opened. NULL: it does everything itself
static int * pnReplaced;		// the device number the module reads, 0 for a moment

// Reads the number from the SOURCESTRUCT, directly before it creates the filter graph. All TBS modules but three old ones have this
static BOOL CountsLikeThis(BYTE * pImage, DWORD dwSize)
{
	static BYTE bCode[] = {0x8B, 0x48, 0x30, 0x89, 0x8A, 0xD4, 0x00, 0x00, 0x00};	// mov ecx,[eax+30h] / mov [edx+0D4h],ecx
	DWORD i;

	for (i = 0; i + sizeof(bCode) <= dwSize; i++)
	{
		if (pImage[i] == bCode[0] && memcmp(pImage + i, bCode, sizeof(bCode)) == 0)
			return TRUE;
	}
	return FALSE;
}

// The module compares the start of the name with the one it has, so its own one is a text in the module that the name starts with
static BOOL IsNameOfModule(BYTE * pImage, DWORD dwSize, WCHAR * szName)
{
	DWORD i, n;

	if (szName[0] == 0)
		return FALSE;
	for (i = 0; i + sizeof(WCHAR) <= dwSize; i += sizeof(WCHAR))
	{
		WCHAR * sz = (WCHAR *)(pImage + i);
		DWORD dwLeft = (dwSize - i) / sizeof(WCHAR);

		if (sz[0] != szName[0])
			continue;
		for (n = 0; n < dwLeft && sz[n] != 0 && sz[n] == szName[n]; n++)
			;
		if (n >= 8 && n < dwLeft && sz[n] == 0)
			return TRUE;
	}
	return FALSE;
}

static BOOL GetName(IMoniker * pMoniker, WCHAR * szName, int nSize)
{
	IPropertyBag * pBag = NULL;
	VARIANT var;

	szName[0] = 0;
	if (FAILED(IMoniker_BindToStorage(pMoniker, NULL, NULL, &guidIPropertyBag, (void **)&pBag)) || pBag == NULL)
		return FALSE;
	VariantInit(&var);
	if (SUCCEEDED(IPropertyBag_Read(pBag, L"FriendlyName", &var, NULL)) && var.vt == VT_BSTR && var.bstrVal != NULL)
		lstrcpynW(szName, var.bstrVal, nSize);
	VariantClear(&var);
	IPropertyBag_Release(pBag);
	return szName[0] != 0;
}

// A list with one tuner. There is only one at a time, and it lives as long as the program
static HRESULT STDMETHODCALLTYPE List_QueryInterface(IEnumMoniker * p, REFIID riid, void ** ppv)
{
	*ppv = IsEqualGUID(riid, &guidIUnknown) || IsEqualGUID(riid, &guidIEnumMoniker) ? p : NULL;
	return *ppv != NULL ? S_OK : E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE List_AddRef(IEnumMoniker * p)
{
	return 2;
}

static ULONG STDMETHODCALLTYPE List_Release(IEnumMoniker * p)
{
	return 1;
}

static BOOL fGiven;

static HRESULT STDMETHODCALLTYPE List_Next(IEnumMoniker * p, ULONG nCount, IMoniker ** ppMoniker, ULONG * pnFetched)
{
	BOOL f = !fGiven && nCount > 0 && pWanted != NULL;

	if (pnFetched != NULL)
		*pnFetched = f ? 1 : 0;
	if (f)
	{
		fGiven = TRUE;
		IMoniker_AddRef(pWanted);
		*ppMoniker = pWanted;
	}
	return f && nCount == 1 ? S_OK : S_FALSE;
}

static HRESULT STDMETHODCALLTYPE List_Skip(IEnumMoniker * p, ULONG nCount)
{
	BOOL f = nCount == 0 || (nCount == 1 && !fGiven);

	if (nCount > 0)
		fGiven = TRUE;
	return f ? S_OK : S_FALSE;
}

static HRESULT STDMETHODCALLTYPE List_Reset(IEnumMoniker * p)
{
	fGiven = FALSE;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE List_Clone(IEnumMoniker * p, IEnumMoniker ** ppEnum)
{
	*ppEnum = NULL;
	return E_NOTIMPL;
}

static IEnumMonikerVtbl listVtbl = {List_QueryInterface, List_AddRef, List_Release, List_Next, List_Skip, List_Reset, List_Clone};
static IEnumMoniker list = {&listVtbl};

// The object that makes the lists. The other categories (the capture filters) come from Windows as always
static ICreateDevEnum * pWindows;

static HRESULT STDMETHODCALLTYPE Maker_QueryInterface(ICreateDevEnum * p, REFIID riid, void ** ppv)
{
	*ppv = IsEqualGUID(riid, &guidIUnknown) || IsEqualGUID(riid, &guidICreateDevEnum) ? p : NULL;
	return *ppv != NULL ? S_OK : E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE Maker_AddRef(ICreateDevEnum * p)
{
	return 2;
}

static ULONG STDMETHODCALLTYPE Maker_Release(ICreateDevEnum * p)
{
	return 1;
}

static HRESULT STDMETHODCALLTYPE Maker_CreateClassEnumerator(ICreateDevEnum * p, REFCLSID rclsid, IEnumMoniker ** ppEnum, DWORD dwFlags)
{
	if (pWanted != NULL && IsEqualGUID(rclsid, &guidTuners))
	{
		fGiven = FALSE;
		*ppEnum = &list;
		return S_OK;
	}
	*ppEnum = NULL;
	return pWindows != NULL ? ICreateDevEnum_CreateClassEnumerator(pWindows, rclsid, ppEnum, dwFlags) : E_FAIL;
}

static ICreateDevEnumVtbl makerVtbl = {Maker_QueryInterface, Maker_AddRef, Maker_Release, Maker_CreateClassEnumerator};
static ICreateDevEnum maker = {&makerVtbl};

void DevicePick_Begin(HMODULE hModule, int * pnIndex, DEVICEPICK_CREATE Create)
{
	BYTE * pImage = (BYTE *)hModule;
	DWORD dwSize;
	ICreateDevEnum * pMaker = NULL;
	IEnumMoniker * pEnum = NULL;
	IMoniker * pMoniker;
	HRESULT hrInit;

	DevicePick_End();
	fKnown = FALSE;
	nFound = 0;
	nWanted = *pnIndex;
	if (hModule == NULL)
		return;
	dwSize = ((IMAGE_NT_HEADERS *)(pImage + ((IMAGE_DOS_HEADER *)pImage)->e_lfanew))->OptionalHeader.SizeOfImage;
	if (IsBadReadPtr(pImage, dwSize) || !CountsLikeThis(pImage, dwSize))	// there may be gaps between the sections
		return;
	hrInit = CoInitialize(NULL);
	if (SUCCEEDED(Create(&guidDeviceEnum, NULL, CLSCTX_INPROC_SERVER, &guidICreateDevEnum, (void **)&pMaker)) && pMaker != NULL)
	{
		HRESULT hr = ICreateDevEnum_CreateClassEnumerator(pMaker, &guidTuners, &pEnum, 0);

		fKnown = SUCCEEDED(hr);			// S_FALSE without a list: there isn't any tuner
		if (hr == S_OK && pEnum != NULL)
		{
			while (IEnumMoniker_Next(pEnum, 1, &pMoniker, NULL) == S_OK)
			{
				WCHAR szName[256];

				if (GetName(pMoniker, szName, sizeof(szName) / sizeof(szName[0])) && IsNameOfModule(pImage, dwSize, szName) && nFound++ == nWanted && nWanted > 0)
				{
					pWanted = pMoniker;	// keeps this reference
					continue;
				}
				IMoniker_Release(pMoniker);
			}
			IEnumMoniker_Release(pEnum);
		}
		ICreateDevEnum_Release(pMaker);
	}
	if (pWanted != NULL)
	{
		pnReplaced = pnIndex;
		*pnIndex = 0;
	}
	if (SUCCEEDED(hrInit) && pWanted == NULL)
		CoUninitialize();				// otherwise in DevicePick_End(), as the tuner is still needed
}

static void RestoreIndex()
{
	if (pnReplaced != NULL)
		*pnReplaced = nWanted;
	pnReplaced = NULL;
}

void DevicePick_Created(REFCLSID rclsid, LPVOID * ppv)
{
	if (pWanted == NULL || ppv == NULL || *ppv == NULL)
		return;
	if (IsEqualGUID(rclsid, &guidFilterGraph))
		RestoreIndex();					// the module has read it already. The settings may be saved while it shows a message
	else if (IsEqualGUID(rclsid, &guidDeviceEnum))
	{
		if (pWindows != NULL)
			ICreateDevEnum_Release(pWindows);
		pWindows = (ICreateDevEnum *)*ppv;
		*ppv = &maker;
	}
}

void DevicePick_End()
{
	RestoreIndex();
	if (pWindows != NULL)
		ICreateDevEnum_Release(pWindows);
	pWindows = NULL;
	if (pWanted != NULL)
	{
		IMoniker_Release(pWanted);
		pWanted = NULL;
		CoUninitialize();
	}
}

void DevicePick_Explain(char * szText, int nSize)
{
	char sz[400];

	szText[0] = 0;
	if (!fKnown)
		return;
	if (nFound == 0)
		strcpy(sz, "Windows doesn't list any tuner with the name that this source module looks for. The card may be another model, or its driver isn't running: see the Device Manager.");
	else if (nWanted >= nFound)
		sprintf(sz, "Windows lists %d of these tuners, so the last device number is %d. If there are more cards, look in the Device Manager whether the drivers of all of them are running.", nFound, nFound - 1);
	else
		sprintf(sz, "Windows lists %d of these tuners, and device %d is one of them. It may be in use by another program.", nFound, nWanted);
	lstrcpyn(szText, sz, nSize);
}
