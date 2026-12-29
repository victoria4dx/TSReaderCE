// devicepick_ce.h - the device number of the TBS source modules, see devicepick_ce.c
#ifndef DEVICEPICK_CE_H
#define DEVICEPICK_CE_H

typedef HRESULT (WINAPI * DEVICEPICK_CREATE)(REFCLSID rclsid, LPUNKNOWN pUnkOuter, DWORD dwClsContext, REFIID riid, LPVOID * ppv);

void DevicePick_Begin(HMODULE hModule, int * pnIndex, DEVICEPICK_CREATE Create);	// directly before Init() of the module
void DevicePick_Created(REFCLSID rclsid, LPVOID * ppv);	// the module has created this object
void DevicePick_End();									// after Init()
void DevicePick_Explain(char * szText, int nSize);		// why it may have failed. Empty: nothing is known

#endif
