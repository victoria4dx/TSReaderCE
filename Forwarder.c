#ifdef PRO

#include <windows.h>
#include <commctrl.h>
#include <time.h>
#include "TSReader.h"
#include "bcdmux.h"
#include "resource.h"
#include "reed-solomon.h"
#include "util.h"
#include "charset_257.h"
#include "switches_257.h"
#include "forwarder_257.h"
#include <stdio.h>
#include <stdlib.h>

extern PVARIABLES v;
extern char gszAppName[];
extern char gszKeyName[];

char gszSAPAddress[] = {"224.0.0.255"};
DWORD dwMulticastAddress;
DWORD dwMulticastAddressMask; 

// Forward declarations
int BuildTSSection(BYTE * pInput, int nInputLength, BYTE * pOutput, int nMaxOutput, int nPID);
BOOL myGetSaveFileName(OPENFILENAME * pofn);

// Declarations
#define MAX_FORWARD_PID_STREAMS 64
#define PACKETS_IN_BLOCK 7
#define MAX_FORWARD_PACKET_SIZE (188 * PACKETS_IN_BLOCK)
#define ENCAPSULATION_UDP 0
#define ENCAPSULATION_RTP 1
#define ENCAPSULATION_RTP_2022_4 2
#define MAX_FORWARDER_SOCKETS 8
 
// Internal structs
typedef struct _tagForwarderProgram
{
	BOOL fEnabled;
	
	int nOutputByteCounter;
	int nErrors;
	int nPMTPackets, nPMTContinuity;
	int nSAPMessageLength;

	double dAllBytesWritten;

	char szDestination[MAX_PATH];

	BYTE pat[188];
	BYTE pmt[188 * 8];
	BYTE bOutputBuffer[MAX_FORWARD_PACKET_SIZE];
	BYTE bSAPMessage[1024];

	SOCKET sock[MAX_FORWARDER_SOCKETS];
	struct sockaddr_in server[MAX_FORWARDER_SOCKETS];

} FORWARDERPROGRAM, *PFORWARDERPROGRAM;

typedef struct _tagForwarder
{
	BOOL fSAPEnabled;
	BOOL fMuxEnabled;
	BOOL fMuxDropNULLs;
	BOOL fDropPIDList, fNULLPIDList;
	BOOL fThreadTerminated;
	BOOL fIncludeCATables;

	int nListSelectedProgram;
	int nListSelectedPMT;
	int nPipeBytes;
	int nMulticastTTL;
	int nEncapsulation;
	int nPositions;
	DWORD dwPosition[PACKETS_IN_BLOCK];
	DWORD dwStreamPackets;
	DWORD dwRTPSource;
	WORD wRTPSequence;

	HWND hWndStatus;
	HFONT hSmallTextFont;
	HFONT hSmallBoldTextFont;
	HBRUSH hGreenBrush;
	HBRUSH hRedBrush;
	HPEN hGreenPen;

	CRITICAL_SECTION csPipeBytes;
	CRITICAL_SECTION csPrograms;		// the thread and the control server

	SOCKET SAPsock;
	struct sockaddr_in SAPserver;

	char szInterfaceAddress[MAX_PATH];
	char szSAPGroupName[MAX_PATH];
	char szMuxDestination[MAX_PATH];

	PFORWARDERPROGRAM fp[MAX_PAT_ENTRIES + 2];
	BYTE nForwardPIDs[8192][MAX_FORWARD_PID_STREAMS];

} FORWARDER, *PFORWARDER;

PFORWARDER forwarder;

static CRITICAL_SECTION csForwarder;	// the forwarder isn't freed while the control server uses it
static CRITICAL_SECTION csForwardData;	// data isn't written while a forwarder stops

static void InitializeForwarderLocks()
{
	static LONG lState;

	if (InterlockedCompareExchange(&lState, 1, 0) == 0)
	{
		InitializeCriticalSection(&csForwarder);
		InitializeCriticalSection(&csForwardData);
		InterlockedExchange(&lState, 2);
	}
	while (lState != 2)
		Sleep(1);
}

HKEY Forwarder_OpenKey(BOOL * fNew)
{
	HKEY hKey;
	DWORD dwDisposition;
	char szKeyName[MAX_PATH];

	lstrcpy(szKeyName, gszKeyName);
	if (lstrlen(v->szProfileName))
	{
		lstrcat(szKeyName, "-");
		lstrcat(szKeyName, v->szProfileName);
	}
	lstrcat(szKeyName, "\\Forwarder");
	if (RegCreateKeyEx(v->hRegistryRoot, szKeyName, 0, gszAppName, REG_OPTION_NON_VOLATILE, KEY_ALL_ACCESS, NULL, &hKey, &dwDisposition) != ERROR_SUCCESS)
		return NULL;
	if (fNew != NULL)
		*fNew = dwDisposition == REG_CREATED_NEW_KEY;
	return hKey;
}

void LoadForwarderSettings()
{
	DWORD dwDataSize;
	DWORD dwType;
	BOOL fNew;
	HKEY hkMainReg = Forwarder_OpenKey(&fNew);

	if (hkMainReg != NULL)
	{
		int nPMTIndex;

		if (!fNew)
		{
			// Load channel settings
			for (nPMTIndex = 0; nPMTIndex < MAX_PAT_ENTRIES; nPMTIndex++)
			{
				if (v->pat.pmt[nPMTIndex].nPMTPID == 0)
					break;
				if (v->pat.pmt[nPMTIndex].nProgramNumber != 0)
				{
					char szValueName[128];

					wsprintf(szValueName, "%05d_Enabled", v->pat.pmt[nPMTIndex].nProgramNumber);
					dwDataSize = sizeof(forwarder->fp[nPMTIndex]->fEnabled);
					RegQueryValueEx(hkMainReg, szValueName, NULL, &dwType, (BYTE *)&forwarder->fp[nPMTIndex]->fEnabled, &dwDataSize);

					wsprintf(szValueName, "%05d_Destination", v->pat.pmt[nPMTIndex].nProgramNumber);
					dwDataSize = sizeof(forwarder->fp[nPMTIndex]->szDestination);
					RegQueryValueEx(hkMainReg, szValueName, NULL, &dwType, (BYTE *)forwarder->fp[nPMTIndex]->szDestination, &dwDataSize);
				}
			}

			// Load other settings
			dwDataSize = sizeof(forwarder->fIncludeCATables);
			RegQueryValueEx(hkMainReg, "IncludeCATables", NULL, &dwType, (BYTE *)&forwarder->fIncludeCATables, &dwDataSize);				
			dwDataSize = sizeof(forwarder->szInterfaceAddress);
			RegQueryValueEx(hkMainReg, "InterfaceAddress", NULL, &dwType, (BYTE *)forwarder->szInterfaceAddress, &dwDataSize);	
			dwDataSize = sizeof(forwarder->szSAPGroupName);
			RegQueryValueEx(hkMainReg, "SAPGroupName", NULL, &dwType, (BYTE *)forwarder->szSAPGroupName, &dwDataSize);	
			dwDataSize = sizeof(forwarder->fSAPEnabled);
			RegQueryValueEx(hkMainReg, "SAPEnabled", NULL, &dwType, (BYTE *)&forwarder->fSAPEnabled, &dwDataSize);	
			dwDataSize = sizeof(forwarder->szMuxDestination);
			RegQueryValueEx(hkMainReg, "MuxDestination", NULL, &dwType, (BYTE *)forwarder->szMuxDestination, &dwDataSize);	
			dwDataSize = sizeof(forwarder->fMuxEnabled);
			RegQueryValueEx(hkMainReg, "MuxEnabled", NULL, &dwType, (BYTE *)&forwarder->fMuxEnabled, &dwDataSize);
			dwDataSize = sizeof(forwarder->fMuxDropNULLs);
			RegQueryValueEx(hkMainReg, "MuxDropNULLs", NULL, &dwType, (BYTE *)&forwarder->fMuxDropNULLs, &dwDataSize);		
			dwDataSize = sizeof(forwarder->nMulticastTTL);
			RegQueryValueEx(hkMainReg, "MulticastTTL", NULL, &dwType, (BYTE *)&forwarder->nMulticastTTL, &dwDataSize);		
			dwDataSize = sizeof(forwarder->nEncapsulation);
			RegQueryValueEx(hkMainReg, "MuxEncapsulation", NULL, &dwType, (BYTE *)&forwarder->nEncapsulation, &dwDataSize);
			dwDataSize = sizeof(forwarder->fDropPIDList);
			RegQueryValueEx(hkMainReg, "DropPIDList", NULL, &dwType, (BYTE *)&forwarder->fDropPIDList, &dwDataSize);
			dwDataSize = sizeof(forwarder->fNULLPIDList);
			RegQueryValueEx(hkMainReg, "NULLPIDList", NULL, &dwType, (BYTE *)&forwarder->fNULLPIDList, &dwDataSize);
		}
		else
		{
			// First time - enable everything
			for (nPMTIndex = 0; nPMTIndex < MAX_PAT_ENTRIES; nPMTIndex++)
			{
				if (v->pat.pmt[nPMTIndex].nPMTPID == 0)
					break;
				if (v->pat.pmt[nPMTIndex].nProgramNumber != 0)
				{
					forwarder->fp[nPMTIndex]->fEnabled = FALSE;
					wsprintf(forwarder->fp[nPMTIndex]->szDestination, "224.0.0.%d:1234", nPMTIndex);
				}
			}
		}
		RegCloseKey(hkMainReg);
	}
}

void SaveForwarderSettings()
{
	HKEY hkMainReg;

	hkMainReg = Forwarder_OpenKey(NULL);
	if (hkMainReg != NULL)
	{
		int nPMTIndex;

		// Save channel settings
		for (nPMTIndex = 0; nPMTIndex < MAX_PAT_ENTRIES; nPMTIndex++)
		{
			if (v->pat.pmt[nPMTIndex].nPMTPID == 0)
				break;
			if (v->pat.pmt[nPMTIndex].nProgramNumber != 0 && forwarder->fp[nPMTIndex] != NULL)
			{
				char szValueName[128];

				wsprintf(szValueName, "%05d_Enabled", v->pat.pmt[nPMTIndex].nProgramNumber);
				RegSetValueEx(hkMainReg, szValueName, 0, REG_DWORD, (BYTE *)&forwarder->fp[nPMTIndex]->fEnabled, sizeof(DWORD));
				wsprintf(szValueName, "%05d_Destination", v->pat.pmt[nPMTIndex].nProgramNumber);
				RegSetValueEx(hkMainReg, szValueName, 0, REG_SZ, (BYTE *)forwarder->fp[nPMTIndex]->szDestination, lstrlen(forwarder->fp[nPMTIndex]->szDestination) + 1);
			}
		}

		// Save global settings
		RegSetValueEx(hkMainReg, "IncludeCATables", 0, REG_DWORD, (BYTE *)&forwarder->fIncludeCATables, sizeof(DWORD));
		RegSetValueEx(hkMainReg, "InterfaceAddress", 0, REG_SZ, (BYTE *)forwarder->szInterfaceAddress, lstrlen(forwarder->szInterfaceAddress) + 1);
		RegSetValueEx(hkMainReg, "SAPGroupName", 0, REG_SZ, (BYTE *)forwarder->szSAPGroupName, lstrlen(forwarder->szSAPGroupName) + 1);
		RegSetValueEx(hkMainReg, "SAPEnabled", 0, REG_DWORD, (BYTE *)&forwarder->fSAPEnabled, sizeof(DWORD));
		RegSetValueEx(hkMainReg, "MuxDestination", 0, REG_SZ, (BYTE *)forwarder->szMuxDestination, lstrlen(forwarder->szMuxDestination) + 1);
		RegSetValueEx(hkMainReg, "MuxEnabled", 0, REG_DWORD, (BYTE *)&forwarder->fMuxEnabled, sizeof(DWORD));
		RegSetValueEx(hkMainReg, "MuxDropNULLs", 0, REG_DWORD, (BYTE *)&forwarder->fMuxDropNULLs, sizeof(DWORD));
		RegSetValueEx(hkMainReg, "MulticastTTL", 0, REG_DWORD, (BYTE *)&forwarder->nMulticastTTL, sizeof(DWORD));
		RegSetValueEx(hkMainReg, "MuxEncapsulation", 0, REG_DWORD, (BYTE *)&forwarder->nEncapsulation, sizeof(DWORD));
		RegSetValueEx(hkMainReg, "DropPIDList", 0, REG_DWORD, (BYTE *)&forwarder->fDropPIDList, sizeof(DWORD));
		RegSetValueEx(hkMainReg, "NULLPIDList", 0, REG_DWORD, (BYTE *)&forwarder->fNULLPIDList, sizeof(DWORD));

		RegCloseKey(hkMainReg);
	}
}

void GetForwarderChannelListDispInfo(LV_DISPINFO *pnmv) 
{ 
    // Provide the item or subitem's text, if requested. 
    if (pnmv->item.mask & LVIF_TEXT)
	{ 
        int nPMTIndex = (int)(pnmv->item.lParam);
		switch(pnmv->item.iSubItem)
		{
		case 0:
			wsprintf(pnmv->item.pszText, "%d", v->pat.pmt[nPMTIndex].nProgramNumber);
			if (v->pChannelData[v->pat.pmt[nPMTIndex].nProgramNumber] != NULL)
			{
				if (lstrlen(v->pChannelData[v->pat.pmt[nPMTIndex].nProgramNumber]->szShortName))
				{
					lstrcat(pnmv->item.pszText, " ");
					Text_Copy(pnmv->item.pszText + lstrlen(pnmv->item.pszText), pnmv->item.cchTextMax - lstrlen(pnmv->item.pszText), Text_ShortNameANSI(v->pat.pmt[nPMTIndex].nProgramNumber));
				}
			}
			break;
		case 1:
			if (forwarder->fp[nPMTIndex]->fEnabled)
				lstrcpy(pnmv->item.pszText, "Enabled");
			else
				pnmv->item.pszText[0] = '\0';
			break;
		case 2:
			lstrcpyn(pnmv->item.pszText, forwarder->fp[nPMTIndex]->szDestination, pnmv->item.cchTextMax);
			break;
		}
	}
}

static void EnableMuxFilters(HWND hDlg, BOOL fEnable)
{
	EnableWindow(GetDlgItem(hDlg, IDC_FORWARDER_MUX_NO_NULLS), fEnable);
	EnableWindow(GetDlgItem(hDlg, IDC_FORWARDER_MUX_DROP_PIDS), fEnable);
	EnableWindow(GetDlgItem(hDlg, IDC_FORWARDER_MUX_NULL_PIDS), fEnable);
}

BOOL CALLBACK ForwarderSetupDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	switch(uMsg)
	{
	case WM_INITDIALOG:
		{
			HWND hWndForwarderChannelList = GetDlgItem(hDlg, IDC_FORWARDER_CHANNEL_LIST);
			int nColumnPosition = 0;
			int nPMTIndex;
			LV_COLUMN lvc; 
			char szTemp[128];
			int nCount = 0;

			forwarder->nListSelectedProgram = -1;
			forwarder->nListSelectedPMT = -1;
			LoadForwarderSettings();
			if (forwarder->nMulticastTTL == 0)
				forwarder->nMulticastTTL = 1;

			// Setup list view columns. 
			lvc.mask = LVCF_FMT | LVCF_WIDTH | LVCF_TEXT | LVCF_SUBITEM; 
			lvc.pszText = szTemp; 

			lvc.fmt = LVCFMT_LEFT; 
			lvc.cx = 150; 
			lstrcpy(szTemp, TEXT("Program"));
			ListView_InsertColumn(hWndForwarderChannelList, nColumnPosition++, &lvc); 

			lvc.fmt = LVCFMT_CENTER; 
			lvc.cx = 60; 
			lstrcpy(szTemp, TEXT("Status"));
			ListView_InsertColumn(hWndForwarderChannelList, nColumnPosition++, &lvc); 

			lvc.fmt = LVCFMT_LEFT; 
			lvc.cx = 210; 
			lstrcpy(szTemp, TEXT("Destination"));
			ListView_InsertColumn(hWndForwarderChannelList, nColumnPosition++, &lvc); 

			ListView_SetExtendedListViewStyle(hWndForwarderChannelList, LVS_EX_FULLROWSELECT);

			for (nPMTIndex = 0; nPMTIndex < MAX_PAT_ENTRIES; nPMTIndex++)
			{
				if (v->pat.pmt[nPMTIndex].nPMTPID == 0)
					break;
				if (v->pat.pmt[nPMTIndex].nProgramNumber != 0)
				{
					LV_ITEM lvi;

					memset(&lvi, 0, sizeof(lvi));
					lvi.state = 0; 
					lvi.stateMask = 0; 
					lvi.pszText = LPSTR_TEXTCALLBACK;   // app. maintains text 
					lvi.mask = LVIF_TEXT | LVIF_PARAM | LVIF_STATE; 
					lvi.iItem = nPMTIndex; 
					lvi.iSubItem = 0; 
					lvi.lParam = (LPARAM) nPMTIndex;    // item data 
					ListView_InsertItem(hWndForwarderChannelList, &lvi);
				}
			}

			{
				HOSTENT *pHost; 
				HWND hCombo = GetDlgItem(hDlg, IDC_INTERFACE_ADDRESS);
				int  nAdapter = 0; 
				char szHostname[MAX_PATH] = {0}; 
				char * szSelect = lstrlen(sw.szForwardAddress) ? sw.szForwardAddress : forwarder->szInterfaceAddress;	// -f +address
				void (* GetFriendlyName)(char * szAddress, char * szName) = NULL;
				HMODULE hDLL = LoadLibrary("TSReader_GetNetworkFriendlyName.dll");

				if (hDLL != NULL)
					GetFriendlyName = (void *)GetProcAddress(hDLL, "TSReader_GetNetworkFriendlyName");
				SendMessage(hCombo, CB_ADDSTRING, 0, (LPARAM)"127.0.0.1 (Loopback Adapter)");
				if (lstrcmp(szSelect, "127.0.0.1") == 0)
					SendMessage(hCombo, CB_SETCURSEL, 0, 0);

				gethostname(szHostname, sizeof(szHostname)); 
				pHost = gethostbyname(szHostname); 
				while (pHost != NULL && pHost->h_addr_list[nAdapter]) 
				{
					int nItem;
					char szTemp[128], szName[256] = {0}, szItem[512];

					wsprintf(szTemp, "%d.%d.%d.%d", 
						(BYTE)pHost->h_addr_list[nAdapter][0],
						(BYTE)pHost->h_addr_list[nAdapter][1],
						(BYTE)pHost->h_addr_list[nAdapter][2],
						(BYTE)pHost->h_addr_list[nAdapter][3]);
					if (GetFriendlyName != NULL)
						GetFriendlyName(szTemp, szName);
					szName[sizeof(szName) - 1] = '\0';
					lstrcpy(szItem, szTemp);
					if (lstrlen(szName))
						wsprintf(&szItem[lstrlen(szItem)], " (%s)", szName);
					nItem = SendMessage(hCombo, CB_ADDSTRING, 0, (LPARAM)szItem);
					if (lstrcmp(szTemp, szSelect) == 0)
						SendMessage(hCombo, CB_SETCURSEL, nItem, 0);
					nAdapter++;
				}
				if (hDLL != NULL)
					FreeLibrary(hDLL);
				if (SendMessage(hCombo, CB_GETCURSEL, 0, 0) == CB_ERR && lstrlen(szSelect))
				{
					// Another address, for example one that's down at the moment
					SendMessage(hCombo, CB_SETCURSEL, SendMessage(hCombo, CB_ADDSTRING, 0, (LPARAM)szSelect), 0);
				}
			}

			CheckDlgButton(hDlg, IDC_FORWARDER_INCLUDE_CA, forwarder->fIncludeCATables);
			CheckDlgButton(hDlg, IDC_FORWARDER_SAP_ENABLED, forwarder->fSAPEnabled);
			SetDlgItemText(hDlg, IDC_FORWARDER_SAP_GROUP, forwarder->szSAPGroupName);
			CheckDlgButton(hDlg, IDC_FORWARDER_MUX_ENABLED, forwarder->fMuxEnabled);
			SetDlgItemText(hDlg, IDC_FORWARDER_MUX_DESTINATION, forwarder->szMuxDestination);
			CheckDlgButton(hDlg, IDC_FORWARDER_MUX_NO_NULLS, forwarder->fMuxDropNULLs);
			SetDlgItemInt(hDlg, IDC_FORWARDER_MULTICAST_TTL, forwarder->nMulticastTTL, FALSE);
			CheckDlgButton(hDlg, IDC_FORWARDER_MUX_DROP_PIDS, forwarder->fDropPIDList);
			CheckDlgButton(hDlg, IDC_FORWARDER_MUX_NULL_PIDS, forwarder->fNULLPIDList);
			if (forwarder->nEncapsulation < ENCAPSULATION_UDP || forwarder->nEncapsulation > ENCAPSULATION_RTP_2022_4)
				forwarder->nEncapsulation = ENCAPSULATION_UDP;
			CheckRadioButton(hDlg, IDC_FORWARDER_ENCAPSULATION_UDP, IDC_FORWARDER_ENCAPSULATION_2022, IDC_FORWARDER_ENCAPSULATION_UDP + forwarder->nEncapsulation);
			EnableMuxFilters(hDlg, forwarder->nEncapsulation == ENCAPSULATION_UDP);
			if (ListView_GetItemCount(hWndForwarderChannelList) == 0)
			{
				// No programs: only the mux can be forwarded
				EnableWindow(hWndForwarderChannelList, FALSE);
				EnableWindow(GetDlgItem(hDlg, IDC_FORWARDER_INCLUDE_CA), FALSE);
			}

			SetFocus(GetDlgItem(hDlg, IDOK));

			if (v->fAutomaticForwarding)
			{
				v->fAutomaticForwarding = FALSE;
				PostMessage(hDlg, WM_COMMAND, IDOK, 0);
			}
		}
		break;
	case WM_CLOSE:
		EndDialog(hDlg, FALSE);
		break;
	case WM_COMMAND:
		switch(HIWORD(wParam))
		{
		case BN_CLICKED:
			switch(LOWORD(wParam))
			{
			case IDOK:
				{
					int nItem;
					int nPMTIndex;

					// Make sure the desination addresses are correct
					for (nPMTIndex = 0; nPMTIndex < MAX_PAT_ENTRIES; nPMTIndex++)
					{
						if (v->pat.pmt[nPMTIndex].nPMTPID == 0)
							break;
						if (v->pat.pmt[nPMTIndex].nProgramNumber != 0)
						{
							if (forwarder->fp[nPMTIndex]->fEnabled)
							{
								if (strstr(forwarder->fp[nPMTIndex]->szDestination, ":") == NULL)
								{
									char szTemp[128];
									wsprintf(szTemp, "The destination address for program %d is not formatted correctly - use addr:port notation", v->pat.pmt[nPMTIndex].nProgramNumber);
									MessageBox(hDlg, szTemp, gszAppName, MB_ICONSTOP);
									return FALSE;
								}
							}
						}
					}
											
					nItem = SendDlgItemMessage(hDlg, IDC_INTERFACE_ADDRESS, CB_GETCURSEL, 0, 0);
					if (nItem == CB_ERR)
						forwarder->szInterfaceAddress[0] = '\0';
					else
					{
						char szItem[512];
						char * szName;

						SendDlgItemMessage(hDlg, IDC_INTERFACE_ADDRESS, CB_GETLBTEXT, nItem, (LPARAM)szItem);
						szName = strstr(szItem, " (");
						if (szName != NULL)
							*szName = '\0';
						lstrcpyn(forwarder->szInterfaceAddress, szItem, sizeof(forwarder->szInterfaceAddress));
					}
					forwarder->fIncludeCATables = IsDlgButtonChecked(hDlg, IDC_FORWARDER_INCLUDE_CA);
					forwarder->fSAPEnabled = IsDlgButtonChecked(hDlg, IDC_FORWARDER_SAP_ENABLED);
					GetDlgItemText(hDlg, IDC_FORWARDER_SAP_GROUP, forwarder->szSAPGroupName, sizeof(forwarder->szSAPGroupName));

					forwarder->fMuxEnabled = IsDlgButtonChecked(hDlg, IDC_FORWARDER_MUX_ENABLED);
					GetDlgItemText(hDlg, IDC_FORWARDER_MUX_DESTINATION, forwarder->szMuxDestination, sizeof(forwarder->szMuxDestination));
					if (strstr(forwarder->szMuxDestination, ":") == NULL && forwarder->fMuxEnabled)
					{
						MessageBox(hDlg, "The mux destination is not formatted correctly - use addr:port notation", gszAppName, MB_ICONSTOP);
						SetFocus(GetDlgItem(hDlg, IDC_FORWARDER_MUX_DESTINATION));
						break;
					}
					forwarder->fMuxDropNULLs = IsDlgButtonChecked(hDlg, IDC_FORWARDER_MUX_NO_NULLS);
					forwarder->fDropPIDList = IsDlgButtonChecked(hDlg, IDC_FORWARDER_MUX_DROP_PIDS);
					forwarder->fNULLPIDList = IsDlgButtonChecked(hDlg, IDC_FORWARDER_MUX_NULL_PIDS);
					forwarder->nEncapsulation = IsDlgButtonChecked(hDlg, IDC_FORWARDER_ENCAPSULATION_2022) ? ENCAPSULATION_RTP_2022_4 :
												IsDlgButtonChecked(hDlg, IDC_FORWARDER_ENCAPSULATION_RTP) ? ENCAPSULATION_RTP : ENCAPSULATION_UDP;
					forwarder->nMulticastTTL = GetDlgItemInt(hDlg, IDC_FORWARDER_MULTICAST_TTL, NULL, FALSE);
					if (forwarder->nMulticastTTL < 1 || forwarder->nMulticastTTL > 255)
						forwarder->nMulticastTTL = 1;
					SaveForwarderSettings();
					EndDialog(hDlg, TRUE);
				}
				break;
			case IDCANCEL:
				EndDialog(hDlg, FALSE);
				break;
			case IDC_FORWARDER_ENCAPSULATION_UDP:
			case IDC_FORWARDER_ENCAPSULATION_RTP:
			case IDC_FORWARDER_ENCAPSULATION_2022:
				EnableMuxFilters(hDlg, LOWORD(wParam) == IDC_FORWARDER_ENCAPSULATION_UDP);
				break;
			case IDC_FORWARDER_CHANNEL_ENABLED:
				forwarder->fp[forwarder->nListSelectedPMT]->fEnabled = IsDlgButtonChecked(hDlg, IDC_FORWARDER_CHANNEL_ENABLED);
				ListView_RedrawItems(GetDlgItem(hDlg, IDC_FORWARDER_CHANNEL_LIST), forwarder->nListSelectedProgram, forwarder->nListSelectedProgram);
				break;
			}
			break;
		case EN_CHANGE:
			switch(LOWORD(wParam))
			{
			case IDC_FORWARDER_CHANNEL_DESTINATION:
				if (forwarder->nListSelectedPMT != -1)
				{
					PFORWARDERPROGRAM fp = forwarder->fp[forwarder->nListSelectedPMT];
					BOOL fWasEmpty = fp->szDestination[0] == '\0';

					GetDlgItemText(hDlg, IDC_FORWARDER_CHANNEL_DESTINATION, fp->szDestination, sizeof(fp->szDestination));
					if (fWasEmpty && fp->szDestination[0] && !fp->fEnabled)
					{
						fp->fEnabled = TRUE;		// the first destination of a program enables it
						CheckDlgButton(hDlg, IDC_FORWARDER_CHANNEL_ENABLED, TRUE);
					}
				}
				ListView_RedrawItems(GetDlgItem(hDlg, IDC_FORWARDER_CHANNEL_LIST), forwarder->nListSelectedProgram, forwarder->nListSelectedProgram);
				break;
			}
		}
		break;
	case WM_NOTIFY: 
		switch (((LPNMHDR) lParam)->code)
		{ 
		case LVN_GETDISPINFO:
			{
				NMLVDISPINFO * pnmv = (NMLVDISPINFO *)lParam;
				GetForwarderChannelListDispInfo((LV_DISPINFO *) lParam);
			}
			break;
		case LVN_ITEMCHANGED:
			{
				LPNMLISTVIEW pnmv = (LPNMLISTVIEW)lParam;
				if (pnmv->uNewState & LVIS_SELECTED)
				{
					if (forwarder->nListSelectedProgram == -1)
					{
						// First time - enable controls
						EnableWindow(GetDlgItem(hDlg, IDC_FORWARDER_CHANNEL_ENABLED), TRUE);
						EnableWindow(GetDlgItem(hDlg, IDC_FORWARDER_CHANNEL_DESTINATION), TRUE);
						EnableWindow(GetDlgItem(hDlg, IDC_FORWARDER_CHANNEL_PORT), TRUE);
					}
					forwarder->nListSelectedProgram = pnmv->iItem;
					forwarder->nListSelectedPMT = pnmv->lParam;
					CheckDlgButton(hDlg, IDC_FORWARDER_CHANNEL_ENABLED, forwarder->fp[forwarder->nListSelectedPMT]->fEnabled);
					SetDlgItemText(hDlg, IDC_FORWARDER_CHANNEL_DESTINATION, forwarder->fp[forwarder->nListSelectedPMT]->szDestination);
				}
			}
			break;
		}
		break;
	}

	return FALSE;
}

int ReadFromForwarderPipe(HANDLE hPipe, BYTE * pBuffer, int nLength)
{
	int nRequestedLength = nLength;
	DWORD dwRead;

	while (nLength)
	{
		dwRead = 0;
		if (!ReadFile(hPipe, pBuffer, nLength, &dwRead, NULL) || dwRead == 0)
			return 0;
		pBuffer += dwRead;
		nLength -= dwRead;
	}

	return nRequestedLength;
}

// TRUE if the PID is one of those that are dropped or replaced by NULL packets. An empty list has no effect
static BOOL IsFilteredPID(int nPID)
{
	int i;

	if (!(v->nPacketOptions & FORWARDER_PACKET_INVERSE))
		return (v->bPIDForwarderDropList[nPID >> 3] >> (nPID & 7)) & 1;
	if ((v->bPIDForwarderDropList[nPID >> 3] >> (nPID & 7)) & 1)
		return FALSE;
	for (i = 0; i < sizeof(v->bPIDForwarderDropList); i++)
	{
		if (v->bPIDForwarderDropList[i])
			return TRUE;
	}
	return FALSE;
}

static void MakeNULLPacket(BYTE * pPacket)
{
	memset(pPacket, 0xff, 188);
	pPacket[0] = 0x47;
	pPacket[1] = 0x1f;
	pPacket[3] = 0x10;
}

static BYTE * Put32(BYTE * p, DWORD dwValue)
{
	*p++ = (BYTE)(dwValue >> 24);
	*p++ = (BYTE)(dwValue >> 16);
	*p++ = (BYTE)(dwValue >> 8);
	*p++ = (BYTE)dwValue;
	return p;
}

static BYTE * Put16(BYTE * p, int nValue)
{
	*p++ = (BYTE)(nValue >> 8);
	*p++ = (BYTE)nValue;
	return p;
}

static void BuildForwarderPAT(int nPMTIndex)
{
	BYTE * pat = forwarder->fp[nPMTIndex]->pat;
	BYTE * p = pat;

	memset(pat, 0xff, 188);
	p = Put32(p, 0x47400010);
	*p++ = 0;			// pointer
	*p++ = 0;			// table ID
	p = Put16(p, 0xb00d);	// flags and length
	p = Put16(p, v->pat.nTransportStreamID);
	*p++ = 0xc1 | ((v->pat.nVersionNumber & 0x1f) << 1);
	*p++ = 0;
	*p++ = 0;
	p = Put16(p, v->pat.pmt[nPMTIndex].nProgramNumber);
	p = Put16(p, 0xe000 | (v->pat.pmt[nPMTIndex].nPMTPID & 0x1fff));
	Put32(p, SourceHelper_CRC_Calc(&pat[5], 12));
}

// A program that was added by hand has no PMT in the stream
static void BuildForwarderPMT(int nPMTIndex)
{
	PFORWARDERPROGRAM fp = forwarder->fp[nPMTIndex];
	BYTE section[1024 + 8];
	BYTE * p = section;
	int nESIndex, nLength = 13 + v->pat.pmt[nPMTIndex].nProgramInfoLength;

	fp->nPMTPackets = 0;
	for (nESIndex = 0; nESIndex < MAX_ESLIST_ENTRIES && v->pat.pmt[nPMTIndex].es[nESIndex].nESPID; nESIndex++)
		nLength += 5 + v->pat.pmt[nPMTIndex].es[nESIndex].nDescriptorsLength;
	if (nLength > 1021)
		return;

	*p++ = 2;
	p = Put16(p, 0xb000 | nLength);
	p = Put16(p, v->pat.pmt[nPMTIndex].nProgramNumber);
	*p++ = 0xc3;
	*p++ = 0;
	*p++ = 0;
	p = Put16(p, 0xe000 | (v->pat.pmt[nPMTIndex].nPCRPID & 0x1fff));
	p = Put16(p, 0xf000 | v->pat.pmt[nPMTIndex].nProgramInfoLength);
	if (v->pat.pmt[nPMTIndex].nProgramInfoLength)
	{
		memcpy(p, v->pat.pmt[nPMTIndex].pProgramInfo, v->pat.pmt[nPMTIndex].nProgramInfoLength);
		p += v->pat.pmt[nPMTIndex].nProgramInfoLength;
	}
	for (nESIndex = 0; nESIndex < MAX_ESLIST_ENTRIES && v->pat.pmt[nPMTIndex].es[nESIndex].nESPID; nESIndex++)
	{
		int nDescriptorsLength = v->pat.pmt[nPMTIndex].es[nESIndex].nDescriptorsLength;

		*p++ = v->pat.pmt[nPMTIndex].es[nESIndex].nStreamType;
		p = Put16(p, 0xe000 | v->pat.pmt[nPMTIndex].es[nESIndex].nESPID);
		p = Put16(p, 0xf000 | nDescriptorsLength);
		if (nDescriptorsLength)
			memcpy(p, v->pat.pmt[nPMTIndex].es[nESIndex].pDescriptors, nDescriptorsLength);
		p += nDescriptorsLength;
	}
	Put32(p, SourceHelper_CRC_Calc(section, nLength - 1));
	fp->nPMTPackets = BuildTSSection(section, nLength + 3, fp->pmt, sizeof(fp->pmt), v->pat.pmt[nPMTIndex].nPMTPID & 0x1fff);
}

static void AddForwarderPID(int nPID, int nPMTIndex)
{
	int i;

	if (nPID <= 0 || nPID >= 0x1fff)	// the PAT is made here, and 0x1fff means that there's no PCR
		return;
	for (i = 0; i < MAX_FORWARD_PID_STREAMS; i++)
	{
		if (forwarder->nForwardPIDs[nPID][i] == nPMTIndex + 1)
			return;	// already got this

		if (forwarder->nForwardPIDs[nPID][i] == 0)
		{
			forwarder->nForwardPIDs[nPID][i] = nPMTIndex + 1;
			return;
		}
	}
	OutputDebugString("TSReader: Forwarder: too many programs with the same PID\n");
}

static void AddForwarderCAPIDs(BYTE * pDescriptors, int nLength, int nPMTIndex)
{
	int i;

	for (i = 0; pDescriptors != NULL && i + 6 <= nLength; i += 2 + pDescriptors[i + 1])
	{
		if (pDescriptors[i] == 9)
			AddForwarderPID(((pDescriptors[i + 4] << 8) + pDescriptors[i + 5]) & 0x1fff, nPMTIndex);
	}
}

static void BuildForwarderPIDList(int nPMTIndex)
{
	// This initializes the nForwardPIDs[] list
	// Each nForwardPIDs entry that's being recorded
	// contains a pointer +1 to the PMT index (forwarder->fp too)
	// so when we receive data from the main thread we can tell
	// really quick which program this recording goes to
	int i;

	for (i = 0; i < MAX_ESLIST_ENTRIES && v->pat.pmt[nPMTIndex].es[i].nESPID; i++)
	{
		AddForwarderPID(v->pat.pmt[nPMTIndex].es[i].nESPID, nPMTIndex);
		if (forwarder->fIncludeCATables)
			AddForwarderCAPIDs(v->pat.pmt[nPMTIndex].es[i].pDescriptors, v->pat.pmt[nPMTIndex].es[i].nDescriptorsLength, nPMTIndex);
	}
	AddForwarderPID(v->pat.pmt[nPMTIndex].nPCRPID, nPMTIndex);
	if (v->pat.pmt[nPMTIndex].nPMTPID != -2)
		AddForwarderPID(v->pat.pmt[nPMTIndex].nPMTPID, nPMTIndex);

	if (forwarder->fIncludeCATables)
	{
		// The CAT itself, the EMM PIDs in it and the ECM PIDs in the PMT
		AddForwarderPID(0x0001, nPMTIndex);
		for (i = 0; i < MAX_CAT_DESCRIPTORS && v->cat.pDescriptor[i] != NULL; i++)
			AddForwarderCAPIDs(v->cat.pDescriptor[i], 2 + v->cat.pDescriptor[i][1], nPMTIndex);
		AddForwarderCAPIDs(v->pat.pmt[nPMTIndex].pProgramInfo, v->pat.pmt[nPMTIndex].nProgramInfoLength, nPMTIndex);
	}
}

static void RemoveFromForwarderPIDList(int nPMTIndex)
{
	int nPID, i, nOut;

	for (nPID = 0; nPID < 8192; nPID++)
	{
		BYTE * pList = forwarder->nForwardPIDs[nPID];

		for (i = nOut = 0; i < MAX_FORWARD_PID_STREAMS && pList[i]; i++)
		{
			if (pList[i] != nPMTIndex + 1)
				pList[nOut++] = pList[i];
		}
		while (nOut < i)
			pList[nOut++] = 0;
	}
}

// RTP (RFC 2250) for the mux. The second kind leaves out the NULL packets of the stream and has the position of
// each packet behind the data, so the receiver can put them in again; the layout is the one of 2.8.57
static int BuildRTPPacket(BYTE * pOutput, BYTE * pData, int nLength)
{
	LARGE_INTEGER lnCounter, lnFrequency;
	BYTE * p = pOutput;
	int i;

	QueryPerformanceFrequency(&lnFrequency);
	QueryPerformanceCounter(&lnCounter);
	*p++ = 0x80;
	*p++ = 33;			// MPEG-2 transport stream
	p = Put16(p, forwarder->wRTPSequence++);
	p = Put32(p, (DWORD)(lnCounter.QuadPart / lnFrequency.QuadPart * 90000 + lnCounter.QuadPart % lnFrequency.QuadPart * 90000 / lnFrequency.QuadPart));
	p = Put32(p, forwarder->dwRTPSource);
	memcpy(p, pData, nLength);
	p += nLength;
	if (forwarder->nEncapsulation == ENCAPSULATION_RTP_2022_4)
	{
		p = Put32(p, 0x8f000000);
		for (i = 0; i < PACKETS_IN_BLOCK; i++)
			p = Put32(p, i < forwarder->nPositions ? forwarder->dwPosition[i] : 0);
		forwarder->nPositions = 0;
	}
	return p - pOutput;
}

static void SendForwarderBlock(int nPMTIndex)
{
	PFORWARDERPROGRAM fp = forwarder->fp[nPMTIndex];
	BYTE bRTP[MAX_FORWARD_PACKET_SIZE + 64];
	BYTE * pOutput = fp->bOutputBuffer;
	int nLength = fp->nOutputByteCounter;
	int nSocket;

	if (nLength == 0)
		return;
	if (nPMTIndex == MAX_PAT_ENTRIES && forwarder->nEncapsulation != ENCAPSULATION_UDP)
	{
		nLength = BuildRTPPacket(bRTP, fp->bOutputBuffer, nLength);
		pOutput = bRTP;
	}
	for (nSocket = 0; nSocket < MAX_FORWARDER_SOCKETS && fp->sock[nSocket]; nSocket++)
	{
		if (sendto(fp->sock[nSocket], pOutput, nLength, 0, (struct sockaddr *)&fp->server[nSocket], sizeof(fp->server[nSocket])) != nLength)
			fp->nErrors++;
	}
	fp->nOutputByteCounter = 0;
}

static void WriteForwarderPacket(int nPMTIndex, BYTE * pPacket)
{
	PFORWARDERPROGRAM fp = forwarder->fp[nPMTIndex];

	memcpy(&fp->bOutputBuffer[fp->nOutputByteCounter], pPacket, 188);
	fp->nOutputByteCounter += 188;
	fp->dAllBytesWritten += 188;
	if (fp->nOutputByteCounter + 188 > MAX_FORWARD_PACKET_SIZE)
		SendForwarderBlock(nPMTIndex);
}

static void ForwardMuxPacket(BYTE * pPacket, int nPID)
{
	switch(forwarder->nEncapsulation)
	{
	case ENCAPSULATION_UDP:
		if (forwarder->fMuxDropNULLs && nPID == 0x1fff)
			return;
		if ((forwarder->fDropPIDList || forwarder->fNULLPIDList) && IsFilteredPID(nPID))
		{
			BYTE bNULL[188];

			if (forwarder->fDropPIDList)
				return;
			MakeNULLPacket(bNULL);
			WriteForwarderPacket(MAX_PAT_ENTRIES, bNULL);
			return;
		}
		break;
	case ENCAPSULATION_RTP_2022_4:
		forwarder->dwStreamPackets++;
		if (nPID == 0x1fff)
			return;
		forwarder->dwPosition[forwarder->nPositions++] = forwarder->dwStreamPackets;
		break;
	}
	WriteForwarderPacket(MAX_PAT_ENTRIES, pPacket);
}

static void NextContinuity(BYTE * pPacket)
{
	pPacket[3] = (pPacket[3] & 0xf0) | ((pPacket[3] + 1) & 0x0f);
}

void ForwardPIDData(BYTE * pPacket, int nPID)
{
	int nPMTIndex;
	int i;

	if (forwarder->fMuxEnabled)
		ForwardMuxPacket(pPacket, nPID);

	if (nPID == 0x1fff)
		return;

	if (nPID == sw.nPATPID)
	{
		// Received a PAT so output the appropriate PAT for each
		// recording stream
		for (nPMTIndex = 0; nPMTIndex < MAX_PAT_ENTRIES; nPMTIndex++)
		{
			PFORWARDERPROGRAM fp = forwarder->fp[nPMTIndex];

			if (fp == NULL || !fp->fEnabled)
				continue;
			WriteForwarderPacket(nPMTIndex, fp->pat);
			NextContinuity(fp->pat);
			for (i = 0; i < fp->nPMTPackets; i++)
			{
				fp->pmt[i * 188 + 3] = (fp->pmt[i * 188 + 3] & 0xf0) | fp->nPMTContinuity;
				fp->nPMTContinuity = (fp->nPMTContinuity + 1) & 0x0f;
				WriteForwarderPacket(nPMTIndex, &fp->pmt[i * 188]);
			}
		}
		return;
	}

	for (i = 0; i < MAX_FORWARD_PID_STREAMS && forwarder->nForwardPIDs[nPID][i]; i++)
	{
		nPMTIndex = forwarder->nForwardPIDs[nPID][i] - 1;
		if (forwarder->fp[nPMTIndex] != NULL && forwarder->fp[nPMTIndex]->fEnabled)
			WriteForwarderPacket(nPMTIndex, pPacket);
	}
}

static DWORD ForwarderInterface()
{
	return lstrlen(forwarder->szInterfaceAddress) ? inet_addr(forwarder->szInterfaceAddress) : htonl(INADDR_ANY);
}

static BOOL IsMulticast(struct sockaddr_in * pAddress)
{
	return (pAddress->sin_addr.s_addr & dwMulticastAddressMask) == dwMulticastAddress;
}

static SOCKET OpenForwarderSocket(struct sockaddr_in * pServer)
{
	int nTransmitUDPBufferSize = 256 * 1024;
	struct sockaddr_in client;
	SOCKET s = socket(AF_INET, SOCK_DGRAM, 0);

	if (s == INVALID_SOCKET)
	{
		OutputDebugString("TSReader: Forwarder: socket() failed\n");
		return 0;
	}
	memset(&client, 0, sizeof(client));
	client.sin_family = AF_INET;
	client.sin_addr.s_addr = ForwarderInterface();
	if (bind(s, (struct sockaddr *)&client, sizeof(client)) != 0)
		OutputDebugString("TSReader: Forwarder: bind() failed\n");
	if (setsockopt(s, SOL_SOCKET, SO_SNDBUF, (char *)&nTransmitUDPBufferSize, sizeof(nTransmitUDPBufferSize)) == SOCKET_ERROR)
		OutputDebugString("TSReader: Forwarder: setsockopt(SO_SNDBUF) failed\n");
	if (IsMulticast(pServer))
	{
		struct ip_mreq stIpMreq;

		stIpMreq.imr_multiaddr = pServer->sin_addr;
		stIpMreq.imr_interface.s_addr = client.sin_addr.s_addr;
		if (setsockopt(s, IPPROTO_IP, IP_ADD_MEMBERSHIP, (char *)&stIpMreq, sizeof(stIpMreq)) == SOCKET_ERROR)
			OutputDebugString("TSReader: Forwarder: setsockopt(IP_ADD_MEMBERSHIP) failed\n");
		if (setsockopt(s, IPPROTO_IP, IP_MULTICAST_TTL, (char *)&forwarder->nMulticastTTL, sizeof(forwarder->nMulticastTTL)) == SOCKET_ERROR)
			OutputDebugString("TSReader: Forwarder: setsockopt(IP_MULTICAST_TTL) failed\n");
		if (stIpMreq.imr_interface.s_addr != htonl(INADDR_ANY))
			setsockopt(s, IPPROTO_IP, IP_MULTICAST_IF, (char *)&stIpMreq.imr_interface, sizeof(stIpMreq.imr_interface));
	}
	return s;		// leaves the group when it's closed
}

static void BuildIndividualSocket(int nPMTIndex, char * szDestination)
{
	PFORWARDERPROGRAM fp = forwarder->fp[nPMTIndex];
	struct sockaddr_in server;
	char * szColon = strrchr(szDestination, ':');
	int nPort, nSocket;

	if (szColon == NULL || (nPort = atoi(szColon + 1)) <= 0 || nPort > 0xffff)
		return;
	*szColon = '\0';
	for (nSocket = 0; nSocket < MAX_FORWARDER_SOCKETS && fp->sock[nSocket]; nSocket++)
		;
	if (nSocket == MAX_FORWARDER_SOCKETS)
		return;		// out of space

	memset(&server, 0, sizeof(server));
	server.sin_family = AF_INET;
	server.sin_port = htons((u_short)nPort);
	server.sin_addr.s_addr = inet_addr(szDestination);
	if (server.sin_addr.s_addr == INADDR_NONE)
	{
		HOSTENT * pHost = gethostbyname(szDestination);

		if (pHost == NULL || pHost->h_addrtype != AF_INET || pHost->h_addr_list[0] == NULL)
		{
			OutputDebugString("TSReader: Forwarder: unknown destination\n");
			return;
		}
		memcpy(&server.sin_addr, pHost->h_addr_list[0], sizeof(server.sin_addr));
	}
	fp->server[nSocket] = server;
	fp->sock[nSocket] = OpenForwarderSocket(&server);
}

static void BuildSockets(int nPMTIndex, char * szDestination)
{
	char szCopy[MAX_PATH];
	char * sz;

	lstrcpyn(szCopy, szDestination, sizeof(szCopy));
	for (sz = szCopy; sz != NULL; )
	{
		char * szNext = strchr(sz, ',');

		if (szNext != NULL)
			*szNext++ = '\0';
		while (*sz == ' ')
			sz++;
		BuildIndividualSocket(nPMTIndex, sz);
		sz = szNext;
	}
}

static void CloseSockets(int nPMTIndex)
{
	PFORWARDERPROGRAM fp = forwarder->fp[nPMTIndex];
	int nSocket;

	for (nSocket = 0; nSocket < MAX_FORWARDER_SOCKETS; nSocket++)
	{
		if (fp->sock[nSocket])
			closesocket(fp->sock[nSocket]);
		fp->sock[nSocket] = 0;
	}
}

// ------------------------------------------------------------------------------------
// Session announcements

// An SDP description of the first destination behind the SAP header (RFC 2974)
static void BuildSAPMessage(int nPMTIndex)
{
	PFORWARDERPROGRAM fp = forwarder->fp[nPMTIndex];
	BOOL fMux = nPMTIndex == MAX_PAT_ENTRIES;
	int nProgram = fMux ? 0 : v->pat.pmt[nPMTIndex].nProgramNumber;
	char szName[256], szAddress[64], szTTL[16] = {0};
	char * szText;
	BYTE * p = fp->bSAPMessage;
	int nLength;

	fp->nSAPMessageLength = 0;
	if (fp->sock[0] == 0)
		return;
	if (fMux)
		lstrcpy(szName, "Entire Mux");
	else if (v->pChannelData[nProgram] != NULL && lstrlen(v->pChannelData[nProgram]->szShortName))
		Text_Copy(szName, sizeof(szName), Text_ShortName(nProgram));		// SDP is UTF-8
	else
		wsprintf(szName, "Program %d", nProgram);
	lstrcpyn(szAddress, inet_ntoa(fp->server[0].sin_addr), sizeof(szAddress));
	if (IsMulticast(&fp->server[0]))
		wsprintf(szTTL, "/%d", forwarder->nMulticastTTL);

	p = Put16(p, 0x2000);				// version 1, IPv4, not encrypted or compressed, no authentication
	p = Put16(p, 0xfc00 + nPMTIndex);	// receivers tell the messages apart by this hash
	p = Put32(p, 0x616d5f6f);			// originating source
	lstrcpy((char *)p, "application/sdp");
	p += lstrlen((char *)p) + 1;
	szText = (char *)p;
	nLength = _snprintf(szText, sizeof(fp->bSAPMessage) - (p - fp->bSAPMessage) - 1,
						"v=0\r\no=- %d 26 IN IP4 224.0.0.255\r\ns=%s\r\nt=0 0\r\nc=IN IP4 %s%s\r\nm=video %d %s\r\n"
						"a=tool:%s\r\na=type:broadcast\r\na=x-plgroup:%.200s\r\n",
						nProgram, szName, szAddress, szTTL, ntohs(fp->server[0].sin_port),
						fMux && forwarder->nEncapsulation != ENCAPSULATION_UDP ? "RTP/AVP 33" : "udp mpeg",
						gszAppName, forwarder->szSAPGroupName);
	if (nLength > 0)
		fp->nSAPMessageLength = p - fp->bSAPMessage + nLength;
}

static void SendSAPMessage(int nPMTIndex, BOOL fDelete)
{
	PFORWARDERPROGRAM fp = forwarder->fp[nPMTIndex];

	if (forwarder->SAPsock == 0 || fp == NULL || fp->nSAPMessageLength == 0)
		return;
	if (fDelete)
		fp->bSAPMessage[0] |= 0x04;
	sendto(forwarder->SAPsock, fp->bSAPMessage, fp->nSAPMessageLength, 0, (struct sockaddr *)&forwarder->SAPserver, sizeof(forwarder->SAPserver));
	if (fDelete)
		fp->nSAPMessageLength = 0;
}

static void SAPSetup()
{
	if (!forwarder->fSAPEnabled)
		return;
	memset(&forwarder->SAPserver, 0, sizeof(forwarder->SAPserver));
	forwarder->SAPserver.sin_family = AF_INET;
	forwarder->SAPserver.sin_addr.s_addr = inet_addr(gszSAPAddress);
	forwarder->SAPserver.sin_port = htons(9875);
	forwarder->SAPsock = OpenForwarderSocket(&forwarder->SAPserver);
}

static void SAPShutdown()
{
	if (forwarder->SAPsock == 0)
		return;
	Sleep(500);
	closesocket(forwarder->SAPsock);
	forwarder->SAPsock = 0;
}

static void SendSAP()
{
	int nPMTIndex;

	for (nPMTIndex = 0; nPMTIndex <= MAX_PAT_ENTRIES; nPMTIndex++)
		SendSAPMessage(nPMTIndex, FALSE);
}

// ------------------------------------------------------------------------------------

static void StartForwarderProgram(int nPMTIndex)
{
	PFORWARDERPROGRAM fp = forwarder->fp[nPMTIndex];

	fp->nOutputByteCounter = 0;
	BuildForwarderPIDList(nPMTIndex);
	BuildForwarderPAT(nPMTIndex);
	if (v->pat.pmt[nPMTIndex].nPMTPID == -2)
		BuildForwarderPMT(nPMTIndex);
	BuildSockets(nPMTIndex, fp->szDestination);
	BuildSAPMessage(nPMTIndex);
}

static void StopForwarderProgram(int nPMTIndex)
{
	SendSAPMessage(nPMTIndex, TRUE);
	CloseSockets(nPMTIndex);
	RemoveFromForwarderPIDList(nPMTIndex);
}

DWORD WINAPI UDPForwarderThread(LPVOID lpv)
{
	BYTE tspacket[188];
	DWORD dwLastTick;
	int nPMTIndex;

	EnterCriticalSection(&forwarder->csPrograms);
	SAPSetup();
	for (nPMTIndex = 0; nPMTIndex < MAX_PAT_ENTRIES; nPMTIndex++)
	{
		if (forwarder->fp[nPMTIndex] != NULL && forwarder->fp[nPMTIndex]->fEnabled)
			StartForwarderProgram(nPMTIndex);
	}
	if (forwarder->fMuxEnabled)
	{
		LARGE_INTEGER lnCounter;

		QueryPerformanceCounter(&lnCounter);
		forwarder->dwRTPSource = lnCounter.LowPart * 2654435761U ^ GetCurrentProcessId();
		forwarder->wRTPSequence = (WORD)(forwarder->dwRTPSource >> 7);
		BuildSockets(MAX_PAT_ENTRIES, forwarder->szMuxDestination);
		BuildSAPMessage(MAX_PAT_ENTRIES);
	}
	LeaveCriticalSection(&forwarder->csPrograms);
	
	dwLastTick = GetTickCount() - 10000;
	while (ReadFromForwarderPipe(v->hForwarderReadPipe, tspacket, 188) != 0)
	{
		BOOL fSleep = FALSE;
		int nPID = (tspacket[1] << 8 | tspacket[2]) & 0x1fff;
		
		EnterCriticalSection(&forwarder->csPrograms);
		ForwardPIDData(tspacket, nPID);
		LeaveCriticalSection(&forwarder->csPrograms);
		EnterCriticalSection(&forwarder->csPipeBytes);
		forwarder->nPipeBytes -= 188;
		if (forwarder->nPipeBytes <= 0)
			fSleep = TRUE;
		LeaveCriticalSection(&forwarder->csPipeBytes);
		if (fSleep)
			Sleep(25);
		if (GetTickCount() - dwLastTick >= 2500)
		{
			dwLastTick = GetTickCount();
			EnterCriticalSection(&forwarder->csPrograms);
			SendSAP();
			LeaveCriticalSection(&forwarder->csPrograms);
		}
	}

	EnterCriticalSection(&forwarder->csPrograms);
	for (nPMTIndex = 0; nPMTIndex <= MAX_PAT_ENTRIES; nPMTIndex++)
	{
		if (forwarder->fp[nPMTIndex] != NULL)
		{
			SendSAPMessage(nPMTIndex, TRUE);
			CloseSockets(nPMTIndex);
		}
	}
	SAPShutdown();
	LeaveCriticalSection(&forwarder->csPrograms);

	OutputDebugString("TSReader: UDPForwarderThread() exit\n");
	forwarder->fThreadTerminated = TRUE;
	return 0;
}

static void AllocateForwarderPrograms()
{
	int nPMTIndex;

	for (nPMTIndex = 0; nPMTIndex < MAX_PAT_ENTRIES && v->pat.pmt[nPMTIndex].nPMTPID; nPMTIndex++)
	{
		if (v->pat.pmt[nPMTIndex].nProgramNumber)
			forwarder->fp[nPMTIndex] = LocalAlloc(LPTR, sizeof(FORWARDERPROGRAM));
	}
	forwarder->fp[MAX_PAT_ENTRIES] = LocalAlloc(LPTR, sizeof(FORWARDERPROGRAM));
}

static void FreeForwarder()
{
	int nPMTIndex;

	for (nPMTIndex = 0; nPMTIndex <= MAX_PAT_ENTRIES; nPMTIndex++)
	{
		if (forwarder->fp[nPMTIndex] != NULL)
			LocalFree(forwarder->fp[nPMTIndex]);
	}
	LocalFree(forwarder);
	forwarder = NULL;
}

BOOL Forwarder_SetProgram(int nProgram, char * szDestination)
{
	PFORWARDERPROGRAM fp;
	BOOL fResult = FALSE;
	int nPMTIndex;

	InitializeForwarderLocks();
	EnterCriticalSection(&csForwarder);
	if (v->fForwarderEnabled && forwarder != NULL)
	{
		for (nPMTIndex = 0; nPMTIndex < MAX_PAT_ENTRIES && v->pat.pmt[nPMTIndex].nPMTPID; nPMTIndex++)
		{
			if (v->pat.pmt[nPMTIndex].nProgramNumber == nProgram)
				break;
		}
		fp = nPMTIndex < MAX_PAT_ENTRIES ? forwarder->fp[nPMTIndex] : NULL;
		if (fp != NULL && fp->fEnabled == (szDestination == NULL))
		{
			EnterCriticalSection(&forwarder->csPrograms);
			if (szDestination != NULL)
			{
				lstrcpyn(fp->szDestination, szDestination, sizeof(fp->szDestination));
				StartForwarderProgram(nPMTIndex);
				fp->fEnabled = TRUE;
			}
			else
			{
				fp->fEnabled = FALSE;
				StopForwarderProgram(nPMTIndex);
			}
			LeaveCriticalSection(&forwarder->csPrograms);
			fResult = TRUE;
		}
	}
	LeaveCriticalSection(&csForwarder);
	return fResult;
}

BOOL Forwarder_Status(int nIndex, char * szText, int nSize)
{
	BOOL fResult = FALSE;

	InitializeForwarderLocks();
	EnterCriticalSection(&csForwarder);
	if (v->fForwarderEnabled && forwarder != NULL && forwarder->fp[nIndex] != NULL)
	{
		PFORWARDERPROGRAM fp = forwarder->fp[nIndex];

		if (nIndex == MAX_PAT_ENTRIES ? forwarder->fMuxEnabled : fp->fEnabled)
		{
			_snprintf(szText, nSize - 1, "%d %s %.0f %d", nIndex == MAX_PAT_ENTRIES ? 0 : v->pat.pmt[nIndex].nProgramNumber,
					  nIndex == MAX_PAT_ENTRIES ? forwarder->szMuxDestination : fp->szDestination, fp->dAllBytesWritten, fp->nErrors);
			szText[nSize - 1] = '\0';
			fResult = TRUE;
		}
	}
	LeaveCriticalSection(&csForwarder);
	return fResult;
}

void DrawForwardingStream(int nPMTIndex, int nSocket, HDC hDC, int * nCurrentY, int nColumn2, int nColumn3, int nColumn4, SIZE * sizeText, RECT * rc)
{
	char szDestinationAddr[128];
	char szTemp[1024];

	if (nPMTIndex == MAX_PAT_ENTRIES)
	{
		lstrcpy(szTemp, "Entire Mux");
	}
	else
	{
		wsprintf(szTemp, "%d", v->pat.pmt[nPMTIndex].nProgramNumber);
		if (v->pChannelData[v->pat.pmt[nPMTIndex].nProgramNumber] != NULL)
		{
			if (lstrlen(v->pChannelData[v->pat.pmt[nPMTIndex].nProgramNumber]->szShortName))
			{
				lstrcat(szTemp, " ");
				lstrcat(szTemp, Text_ShortName(v->pat.pmt[nPMTIndex].nProgramNumber));
			}
		}
	}
	Mixed_TextOut(hDC, 3, *nCurrentY, szTemp, -1);

	wsprintf(szDestinationAddr, "%d.%d.%d.%d",
	         forwarder->fp[nPMTIndex]->server[nSocket].sin_addr.S_un.S_un_b.s_b1,
	         forwarder->fp[nPMTIndex]->server[nSocket].sin_addr.S_un.S_un_b.s_b2,
	         forwarder->fp[nPMTIndex]->server[nSocket].sin_addr.S_un.S_un_b.s_b3,
	         forwarder->fp[nPMTIndex]->server[nSocket].sin_addr.S_un.S_un_b.s_b4);
	wsprintf(szTemp, "%s:%d", szDestinationAddr, ntohs(forwarder->fp[nPMTIndex]->server[nSocket].sin_port));
	TextOut(hDC, nColumn2, *nCurrentY, szTemp, lstrlen(szTemp));

	if (forwarder->fp[nPMTIndex]->dAllBytesWritten / 1024.0 / 1024.0 / 1024.0 > 1000)
		sprintf(szTemp, "%.3f TB", forwarder->fp[nPMTIndex]->dAllBytesWritten / 1024.0 / 1024.0 / 1024.0 / 1024.0);
	else if (forwarder->fp[nPMTIndex]->dAllBytesWritten / 1024.0 / 1024.0 > 1000)
		sprintf(szTemp, "%.3f GB", forwarder->fp[nPMTIndex]->dAllBytesWritten / 1024.0 / 1024.0 / 1024.0);
	else			
		sprintf(szTemp, "%.1f MB", forwarder->fp[nPMTIndex]->dAllBytesWritten/ 1024.0 / 1024.0);
	TextOut(hDC, nColumn3, *nCurrentY, szTemp, lstrlen(szTemp));
	wsprintf(szTemp, "%d", forwarder->fp[nPMTIndex]->nErrors);
	TextOut(hDC, nColumn4, *nCurrentY, szTemp, lstrlen(szTemp));
	
	MoveToEx(hDC, 1, *nCurrentY + sizeText->cy + 1, NULL);
	LineTo(hDC, rc->right - 1, *nCurrentY + sizeText->cy + 1);
	*nCurrentY += sizeText->cy + 3;
}

BOOL CALLBACK ForwarderRunDialogProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	switch(uMsg)
	{
	case WM_INITDIALOG:
		{
			HDC hDC = GetDC(hWnd);
			char szTemp[MAX_PATH];

			forwarder->hGreenBrush = CreateSolidBrush(RGB(0x00, 0xff, 0x00));
			forwarder->hRedBrush = CreateSolidBrush(RGB(0xff, 0x00, 0x00));
			forwarder->hGreenPen = CreatePen(PS_SOLID, 1, RGB(0x00, 0xff, 0x00));
			forwarder->hSmallTextFont = CreateFont(-MulDiv(95, GetDeviceCaps(hDC, LOGPIXELSY), 720),
									   0,
									   0,
									   0,
									   400,
									   FALSE,
									   FALSE,
									   FALSE,
									   ANSI_CHARSET,
									   OUT_DEFAULT_PRECIS,
									   CLIP_DEFAULT_PRECIS,
									   ANTIALIASED_QUALITY,
									   FF_DONTCARE | VARIABLE_PITCH,
									   "Arial Unicode MS");	
			forwarder->hSmallBoldTextFont = CreateFont(-MulDiv(95, GetDeviceCaps(hDC, LOGPIXELSY), 720),
									   0,
									   0,
									   0,
									   700,
									   FALSE,
									   FALSE,
									   FALSE,
									   ANSI_CHARSET,
									   OUT_DEFAULT_PRECIS,
									   CLIP_DEFAULT_PRECIS,
									   ANTIALIASED_QUALITY,
									   FF_DONTCARE | VARIABLE_PITCH,
									   "Arial Unicode MS");	
			ReleaseDC(hWnd, hDC);

			if (lstrlen(v->szProfileName))
				wsprintf(szTemp, "Forwarder Status - %s", v->szProfileName);
			else
				lstrcpy(szTemp, "Forwarder Status - Default");
			SendMessage(hWnd, WM_SETTEXT, 0, (LPARAM)szTemp);

			if (v->nForwarderWindowW && v->nForwarderWindowH)
				SetWindowPos(hWnd, NULL, 
				             v->nForwarderWindowX, v->nForwarderWindowY,
							 v->nForwarderWindowW, v->nForwarderWindowH,
							 0);
			SetTimer(hWnd, 1, 1000, NULL);
		}
		break;
	case WM_DESTROY:
		{
			RECT rcForwarderWindow;

			GetWindowRect(hWnd, &rcForwarderWindow);
			v->nForwarderWindowX = rcForwarderWindow.left;
			v->nForwarderWindowY = rcForwarderWindow.top;
			v->nForwarderWindowW = rcForwarderWindow.right - rcForwarderWindow.left;
			v->nForwarderWindowH = rcForwarderWindow.bottom - rcForwarderWindow.top;
			KillTimer(hWnd, 1);

			DeleteObject(forwarder->hSmallTextFont);
			DeleteObject(forwarder->hSmallBoldTextFont);
			DeleteObject(forwarder->hGreenBrush);
			DeleteObject(forwarder->hRedBrush);
			DeleteObject(forwarder->hGreenPen);
		}
		break;
	case WM_CLOSE:
		PostMessage(v->hWndMainWindow, WM_COMMAND, ID_FORWARD_FORWARDTOUDP, 0);
		break;
	case WM_SIZE:
		InvalidateRect(hWnd, NULL, FALSE);
		break;
	case WM_PAINT:
		{
			int nPMTIndex;
			int nCurrentY = 1;
			int nColumn2, nColumn3, nColumn4;
			HDC hDC, hRealDC;
			HBITMAP memBM;
			PAINTSTRUCT ps;
			RECT rc;
			SIZE sizeText;
			static char szChannel[] = {"Program"};
			static char szDestination[] = {"Destination"};
			static char szSent[] = {"Data Sent"};
			static char szErrors[] = {"Errors"};
						
			GetClientRect(hWnd, &rc);

			nColumn2 = rc.right * 2 / 5;
			nColumn3 = rc.right * 7 / 10;
			nColumn4 = rc.right * 7 / 8;
			hRealDC = BeginPaint(hWnd, &ps);
			hDC = CreateCompatibleDC(hRealDC);
			memBM = CreateCompatibleBitmap (hRealDC, rc.right, rc.bottom);
			SelectObject(hDC, memBM);
			SetBkMode(hDC, TRANSPARENT);
			SelectObject(hDC, forwarder->hGreenPen);

			SetTextColor(hDC, RGB(0, 255, 0));

			SelectObject(hDC, forwarder->hSmallBoldTextFont);					
			GetTextExtentPoint(hDC, "X", 1, &sizeText);
			TextOut(hDC, 3, nCurrentY, szChannel, lstrlen(szChannel));
			TextOut(hDC, nColumn2, nCurrentY, szDestination, lstrlen(szDestination));
			TextOut(hDC, nColumn3, nCurrentY, szSent, lstrlen(szSent));
			TextOut(hDC, nColumn4, nCurrentY, szErrors, lstrlen(szErrors));
			MoveToEx(hDC, 1, nCurrentY + sizeText.cy, NULL);
			LineTo(hDC, rc.right - 1, nCurrentY + sizeText.cy);
			nCurrentY += sizeText.cy + 2;

			SelectObject(hDC, forwarder->hSmallTextFont);					
			GetTextExtentPoint(hDC, "X", 1, &sizeText);
			for (nPMTIndex = 0; nPMTIndex < MAX_PAT_ENTRIES; nPMTIndex++)
			{
				if (v->pat.pmt[nPMTIndex].nPMTPID == 0)
					break;
				if (v->pat.pmt[nPMTIndex].nProgramNumber == 0)
					continue;
				if (forwarder->fp[nPMTIndex] != NULL && forwarder->fp[nPMTIndex]->fEnabled == TRUE)
				{
					int nSocket;

					for (nSocket = 0; nSocket < MAX_FORWARDER_SOCKETS; nSocket++)
					{
						if (forwarder->fp[nPMTIndex]->sock[nSocket] == 0)
							break;
						DrawForwardingStream(nPMTIndex, nSocket, hDC, &nCurrentY, nColumn2, nColumn3, nColumn4, &sizeText, &rc);
					}
				}
			}
			if (forwarder->fMuxEnabled)
			{
				int nSocket;

				for (nSocket = 0; nSocket < MAX_FORWARDER_SOCKETS; nSocket++)
				{
					if (forwarder->fp[MAX_PAT_ENTRIES]->sock[nSocket] == 0)
						break;
					DrawForwardingStream(MAX_PAT_ENTRIES, nSocket, hDC, &nCurrentY, nColumn2, nColumn3, nColumn4, &sizeText, &rc);
				}
			}

			MoveToEx(hDC, 0, 0, NULL);
			LineTo(hDC, rc.right - 1, 0);
			LineTo(hDC, rc.right - 1, nCurrentY - 2);
			LineTo(hDC, 0, nCurrentY - 2);
			LineTo(hDC, 0, 0);

			MoveToEx(hDC, nColumn2 - 2, 0, NULL);
			LineTo(hDC, nColumn2 - 2, nCurrentY - 2);
			MoveToEx(hDC, nColumn3 - 2, 0, NULL);
			LineTo(hDC, nColumn3 - 2, nCurrentY - 2);
			MoveToEx(hDC, nColumn4 - 2, 0, NULL);
			LineTo(hDC, nColumn4 - 2, nCurrentY - 2);

			BitBlt(hRealDC, 0, 0, rc.right, rc.bottom, hDC, 0, 0, SRCCOPY);
			DeleteObject(memBM);
			DeleteDC(hDC);
			EndPaint(hWnd, &ps);
		}
		break;
	case WM_TIMER:
		InvalidateRect(hWnd, NULL, FALSE);
		break;
	}
	return FALSE;
}

BOOL StartUDPForwarder(HWND hWnd)
{
	InitializeForwarderLocks();
	forwarder = LocalAlloc(LPTR, sizeof(FORWARDER));
	AllocateForwarderPrograms();
	if (DialogBox(v->hInstance, MAKEINTRESOURCE(IDD_FORWARDER_SETUP), hWnd, ForwarderSetupDlgProc) == TRUE)
	{
		HANDLE hThread;
		DWORD dwThreadID;

		dwMulticastAddress = inet_addr("224.0.0.0");
		dwMulticastAddressMask = inet_addr("240.0.0.0");

		InitializeCriticalSection(&forwarder->csPipeBytes);
		InitializeCriticalSection(&forwarder->csPrograms);
		CreatePipe(&v->hForwarderReadPipe, &v->hForwarderWritePipe, NULL, 1024 * 1024 * 15);
		hThread = CreateThread(NULL, 0, UDPForwarderThread, (LPVOID)0, 0, &dwThreadID);
		CloseHandle(hThread);
		forwarder->hWndStatus = CreateDialog(v->hInstance, MAKEINTRESOURCE(IDD_FORWARDER_RUN), hWnd, ForwarderRunDialogProc);
		ShowWindow(forwarder->hWndStatus, v->fRunHidden ? SW_SHOWMINNOACTIVE : SW_SHOW);
		v->fForwarderEnabled = TRUE;
		return TRUE;
	}

	FreeForwarder();
	return FALSE;
}

BOOL StopUDPForwarder(HWND hWnd)
{
	EnterCriticalSection(&csForwarder);
	EnterCriticalSection(&csForwardData);
	v->fForwarderEnabled = FALSE;
	LeaveCriticalSection(&csForwardData);

	CloseHandle(v->hForwarderWritePipe);
	while (forwarder->fThreadTerminated == FALSE)
		Sleep(50);
	CloseHandle(v->hForwarderReadPipe);

	DestroyWindow(forwarder->hWndStatus);
	DeleteCriticalSection(&forwarder->csPipeBytes);
	DeleteCriticalSection(&forwarder->csPrograms);
	FreeForwarder();
	LeaveCriticalSection(&csForwarder);

	return TRUE;
}

void ForwardProgramData(BYTE * pBuffer, int nLength)
{
	if (!v->fForwarderEnabled && !v->fwd.nForwarderModulesActive)
		return;
	EnterCriticalSection(&csForwardData);
	if (v->fForwarderEnabled)
	{
		DWORD dwWritten = 0;

		// Counted first: the thread subtracts what it reads
		EnterCriticalSection(&forwarder->csPipeBytes);
		forwarder->nPipeBytes += nLength;
		LeaveCriticalSection(&forwarder->csPipeBytes);
		WriteFile(v->hForwarderWritePipe, pBuffer, nLength, &dwWritten, NULL);
		if (dwWritten != (DWORD)nLength)
		{
			OutputDebugString("*************FORWARDER BUFFER WRITE PROBLEM**************\n");
		}
		v->nForwarderByteCounter += dwWritten;
	}

	if (v->fwd.nForwarderModulesActive)
	{
		int nIndex;
		for (nIndex = 0; nIndex < MAX_FWD_DLLS; nIndex++)
		{
			if (v->fwd.fActive[nIndex])
			{
				DWORD dwWritten = 0;
				WriteFile(v->fwd.hWritePipe[nIndex], pBuffer, nLength, &dwWritten, NULL);
				v->nForwarderByteCounter += dwWritten;
			}
		}
	}
	LeaveCriticalSection(&csForwardData);

	if (v->nForwarderByteCounter > 1024 * 1024)
	{
		v->nForwarderByteCounter -= 1024 * 1024;
		v->nForwarderActivityPosition++;
		if (v->nForwarderActivityPosition> 3)
			v->nForwarderActivityPosition = 0;
	}
}

void PBRSScramble(int nIndex, BYTE * pPacket)
{
	BYTE i;

	for (i = 0; i < 188; i++)
	{
		BYTE j;
		register BYTE nInputByte = pPacket[i];
		register BYTE nOutputByte = 0;
		
		if (nInputByte == 0xb8 && !i)
		{
			v->fwd.nPBRSReg[nIndex] = 0x00a9;	// reset the PRBS register
			continue;			// don't bump PBRS for first sync
		}
		
		for (j = 7; j != 0xff; j--)
		{
			register BYTE nBit0;
			register BYTE nExtractBit;
			register BYTE nInputBit;
			register BYTE nOutputBit;

			nExtractBit = 1 << j;
			nInputBit = nInputByte & nExtractBit;
			if (nInputBit)
				nInputBit = 1;
			nBit0 = (v->fwd.nPBRSReg[nIndex] & 0x4000) >> 14 ^ (v->fwd.nPBRSReg[nIndex] & 0x2000) >> 13;
			v->fwd.nPBRSReg[nIndex] = ((v->fwd.nPBRSReg[nIndex] << 1) & 0x7ffe) | nBit0;			
			nOutputBit = nInputBit ^ nBit0;
			if (nOutputBit)
				nOutputByte |= nExtractBit;
		}

		if (i)	// don't scramble syncs
			pPacket[i] = nOutputByte; 
	}	
}

int GetInterLeaverInputPosition(int nWritePointer)
{
	int nResult = 0;

	while (--nWritePointer)
		nResult += nWritePointer * 17;

	return nResult;	
}

void InterleavePacket(int nIndex, BYTE * pOutputPacket, BYTE * pInputPacket)
{
	BYTE i;

	for (i = 0; i < 204; i++)
	{
		if (v->fwd.nInterleaveRow[nIndex] == 0)
			*(pOutputPacket++) = *(pInputPacket++);
		else
		{
			int nInputPos = GetInterLeaverInputPosition(v->fwd.nInterleaveRow[nIndex]);
			int nCellLength = v->fwd.nInterleaveRow[nIndex] * 17;
			int nOutputPos = nInputPos + nCellLength - 1;

			*(pOutputPacket++) = v->fwd.bInterleaver[nIndex][nOutputPos];
			memmove(&v->fwd.bInterleaver[nIndex][nInputPos + 1], &v->fwd.bInterleaver[nIndex][nInputPos], nCellLength - 1);
			v->fwd.bInterleaver[nIndex][nInputPos] = *(pInputPacket++);
		}
		v->fwd.nInterleaveRow[nIndex] = (v->fwd.nInterleaveRow[nIndex] + 1) % 12;
	}
}

DWORD WINAPI ForwarderModuleThread(LPVOID lpv)
{
	int nIndex = (int)lpv;
	BYTE packet_buffer[256];
	BYTE * pPacket = &packet_buffer[51];

	v->fwd.fThreadTerminated[nIndex] = FALSE;
	if (v->nPacketSizeFlag == FORWARDER_PACKET_204_RS)
	{
		int symsize = 8;
		int gfpoly = 0x11d;
		int fcr = 1;
		int prim = 1;
		int nroots = 16;
		int pad = 0;

		v->fwd.RShandle[nIndex] = init_rs_char(symsize, gfpoly, fcr, prim, nroots, pad);
		if (v->fwd.RShandle[nIndex] != NULL)
		{
			memset(v->fwd.bInterleaver[nIndex], 0xff, sizeof(v->fwd.bInterleaver[nIndex]));
			v->fwd.nSyncCounter[nIndex] = 0;
			v->fwd.nInterleaveRow[nIndex] = 0;
			v->fwd.nPBRSReg[nIndex] = 0;
		}
	}

	memset(packet_buffer, 0, sizeof(packet_buffer));
	while (!v->fwd.fTerminateThread[nIndex])
	{
		int nCount = ReadFromForwarderPipe(v->fwd.hReadPipe[nIndex], pPacket, 188);
		if (nCount)
		{
			if (IsFilteredPID((pPacket[1] << 8 | pPacket[2]) & 0x1fff))
				MakeNULLPacket(pPacket);
			switch(v->nPacketSizeFlag)
			{
			case FORWARDER_PACKET_188:
				v->fwd.functions[nIndex].Fwd_Data(pPacket, 188);
				break;
			case FORWARDER_PACKET_204:
				v->fwd.functions[nIndex].Fwd_Data(pPacket, 204);
				break;
			case FORWARDER_PACKET_204_RS:
				{
					BYTE bInterleavedPacket[204];
					
					if (v->nPacketOptions & FORWARDER_PACKET_SYNCINVERT)
					{
						if (!v->fwd.nSyncCounter[nIndex])
							pPacket[0] = 0xb8;
						v->fwd.nSyncCounter[nIndex] = (v->fwd.nSyncCounter[nIndex] + 1) % 8;
					}
					
					if (v->nPacketOptions & FORWARDER_PACKET_RANDOMIZER)
						PBRSScramble(nIndex, &packet_buffer[51]);

					// RS encode the packet
					encode_rs_char(v->fwd.RShandle[nIndex], packet_buffer, &packet_buffer[51 + 188]);
					
					if (v->nPacketOptions & FORWARDER_PACKET_INTERLEAVE)
					{						
						InterleavePacket(nIndex, bInterleavedPacket, &packet_buffer[51]);
						v->fwd.functions[nIndex].Fwd_Data(bInterleavedPacket, 204);
					}
					else
					{
						v->fwd.functions[nIndex].Fwd_Data(pPacket, 204);
					}
				}
				break;
			}
		}
	}

	if (v->fwd.RShandle[nIndex] != NULL)
	{
		free_rs_char(v->fwd.RShandle[nIndex]);
		v->fwd.RShandle[nIndex] = NULL;
	}

	v->fwd.functions[nIndex].Fwd_DeInit();

	v->fwd.fTerminateThread[nIndex] = FALSE;
	v->fwd.fThreadTerminated[nIndex] = TRUE;

	return 0;
}


BOOL ForwarderModuleStartStop(HWND hWnd, int nIndex, BOOL fInteractive)
{
	InitializeForwarderLocks();
	if (v->fwd.fActive[nIndex])
	{
		EnterCriticalSection(&csForwardData);
		v->fwd.fActive[nIndex] = FALSE;
		v->fwd.nForwarderModulesActive--;
		LeaveCriticalSection(&csForwardData);

		v->fwd.fTerminateThread[nIndex] = TRUE;
		CloseHandle(v->fwd.hWritePipe[nIndex]);
		while (v->fwd.fThreadTerminated[nIndex] == FALSE)
			Sleep(50);
		v->fwd.fThreadTerminated[nIndex] = FALSE;
		CloseHandle(v->fwd.hReadPipe[nIndex]);
		CheckMenuItem(GetMenu(hWnd), ID_FORWARD_DLL_BASE + nIndex, MF_BYCOMMAND | MF_UNCHECKED);
	}
	else
	{
		int nPacketLength = 188;
		int nBitRate = 0;
		int nFlags = 0;

		if (v->nPacketSizeFlag != FORWARDER_PACKET_188)
			nPacketLength = 204;

		if (v->fStuffingEnabled && v->nStuffingRate > 0)
		{
			// The module fills up to this rate with NULL packets
			nBitRate = v->nStuffingRate;
			nFlags |= FORWARDER_INIT_STUFFING;
		}
		else if (v->dDisplayMuxRate > 0 && v->nMuxRateCounter > 0)
		{
			EnterCriticalSection(&v->ss.csPIDCounter);
			nBitRate = (int)((v->dDisplayMuxRate / (double)v->nMuxRateCounter) * 8.0);
			LeaveCriticalSection(&v->ss.csPIDCounter);
			if (nPacketLength != 188)
			{
				double dRSRate = (double)nBitRate * (204.0/188.0);
				nBitRate = (int)dRSRate;
			}
		}
		else
		{
			if (fInteractive)
				MessageBox(hWnd, "TSReader hasn't calculated a bitrate for this mux so it cannot be forwarded.", gszAppName, MB_ICONSTOP);
			return FALSE;
		}
		if (!fInteractive)
			nFlags |= FORWARDER_INIT_QUIET;

		if (v->fwd.functions[nIndex].Fwd_Init(hWnd, nPacketLength, nBitRate, nFlags) != TRUE)
			return FALSE;
		{
			HANDLE hThread;
			DWORD dwThreadID;

			v->fwd.fThreadTerminated[nIndex] = v->fwd.fTerminateThread[nIndex] = FALSE;
			CreatePipe(&v->fwd.hReadPipe[nIndex], &v->fwd.hWritePipe[nIndex], NULL, 1024 * 1024 * 15);
			hThread = CreateThread(NULL, 0, ForwarderModuleThread, (LPVOID)nIndex, 0, &dwThreadID);
			CloseHandle(hThread);

			CheckMenuItem(GetMenu(hWnd), ID_FORWARD_DLL_BASE + nIndex, MF_BYCOMMAND | MF_CHECKED);
			EnterCriticalSection(&csForwardData);
			v->fwd.fActive[nIndex] = TRUE;
			v->fwd.nForwarderModulesActive++;
			LeaveCriticalSection(&csForwardData);
		}
	}
	return TRUE;
}

// ------------------------------------------------------------------------------------
// Settings of the modules, with the list of PIDs that are dropped or replaced

static void ShowFilterPIDs(HWND hDlg, BYTE * pList)
{
	int nPID;

	SendDlgItemMessage(hDlg, IDC_FWD_PID_LIST, LB_RESETCONTENT, 0, 0);
	for (nPID = 0; nPID < 8192; nPID++)
	{
		if ((pList[nPID >> 3] >> (nPID & 7)) & 1)
		{
			char szPID[32];
			int nItem;

			wsprintf(szPID, v->szOutputPIDFlags, nPID);
			nItem = SendDlgItemMessage(hDlg, IDC_FWD_PID_LIST, LB_INSERTSTRING, (WPARAM)-1, (LPARAM)szPID);
			SendDlgItemMessage(hDlg, IDC_FWD_PID_LIST, LB_SETITEMDATA, nItem, nPID);
		}
	}
}

// The files are those of the other PID lists: a hexadecimal PID in each line
static void LoadOrSaveFilterPIDs(HWND hDlg, BYTE * pList, BOOL fSave)
{
	OPENFILENAME ofn;
	char szFile[MAX_PATH] = {0};
	int nPID;

	memset(&ofn, 0, sizeof(ofn));
	ofn.lStructSize = sizeof(ofn);
	ofn.hwndOwner = hDlg;
	ofn.hInstance = v->hInstance;
	ofn.lpstrFile = szFile;
	ofn.nMaxFile = sizeof(szFile);
	ofn.lpstrFilter = TEXT("PID List Files (*.pdl)\0*.pdl\0All Files (*.*)\0*.*\0\0");
	ofn.lpstrTitle = fSave ? TEXT("Save PID List") : TEXT("Load PID List");
	ofn.lpstrDefExt = TEXT("pdl");
	ofn.lpstrInitialDir = v->szRecordPIDFolder;
	ofn.Flags = OFN_HIDEREADONLY | OFN_EXPLORER | (fSave ? OFN_OVERWRITEPROMPT : 0);
	if (fSave)
	{
		FILE * pFile;

		if (myGetSaveFileName(&ofn) != TRUE)
			return;
		pFile = fopen(szFile, "w");
		if (pFile == NULL)
		{
			MessageBox(hDlg, "Unable to save PID list file", gszAppName, MB_ICONSTOP);
			return;
		}
		for (nPID = 0; nPID < 8192; nPID++)
		{
			if ((pList[nPID >> 3] >> (nPID & 7)) & 1)
				fprintf(pFile, "%x\n", nPID);
		}
		fclose(pFile);
	}
	else
	{
		int * nPIDs;
		int nCount;

		if (SourceHelper_myGetOpenFileName(&ofn) != TRUE)
			return;
		nPIDs = LocalAlloc(LPTR, 8192 * sizeof(int));
		if (nPIDs == NULL)
			return;
		nCount = Switches_LoadPIDFile(szFile, nPIDs, 8192);
		if (nCount < 0)
			MessageBox(hDlg, "Unable to open PID list file", gszAppName, MB_ICONSTOP);
		else
		{
			memset(pList, 0, sizeof(v->bPIDForwarderDropList));
			while (nCount--)
				pList[nPIDs[nCount] >> 3] |= 1 << (nPIDs[nCount] & 7);
			ShowFilterPIDs(hDlg, pList);
		}
		LocalFree(nPIDs);
	}
}

BOOL CALLBACK FwdSettingsDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	static BYTE bList[sizeof(v->bPIDForwarderDropList)];		// goes to the settings with OK

	switch(uMsg)
	{
	case WM_INITDIALOG:
		CheckDlgButton(hDlg, IDC_FWD_188, (v->nPacketSizeFlag == FORWARDER_PACKET_188));
		CheckDlgButton(hDlg, IDC_FWD_188_16, (v->nPacketSizeFlag == FORWARDER_PACKET_204));
		CheckDlgButton(hDlg, IDC_FWD_204, (v->nPacketSizeFlag == FORWARDER_PACKET_204_RS));	
		CheckDlgButton(hDlg, IDC_FWD_SYNC_INVERT, (v->nPacketOptions & FORWARDER_PACKET_SYNCINVERT) != 0);
		CheckDlgButton(hDlg, IDC_FWD_SYNC_RANDOMIZER, (v->nPacketOptions & FORWARDER_PACKET_RANDOMIZER) != 0);
		CheckDlgButton(hDlg, IDC_FWD_SYNC_INTERLEAVER, (v->nPacketOptions & FORWARDER_PACKET_INTERLEAVE) != 0);
		EnableWindow(GetDlgItem(hDlg, IDC_FWD_SYNC_INVERT), (v->nPacketSizeFlag == FORWARDER_PACKET_204_RS));
		EnableWindow(GetDlgItem(hDlg, IDC_FWD_SYNC_RANDOMIZER), (v->nPacketSizeFlag == FORWARDER_PACKET_204_RS));
		EnableWindow(GetDlgItem(hDlg, IDC_FWD_SYNC_INTERLEAVER), (v->nPacketSizeFlag == FORWARDER_PACKET_204_RS));
		CheckDlgButton(hDlg, IDC_FWD_PID_INVERSE, (v->nPacketOptions & FORWARDER_PACKET_INVERSE) != 0);
		CheckDlgButton(hDlg, IDC_FWD_STUFFING, v->fStuffingEnabled);
		SetDlgItemInt(hDlg, IDC_FWD_STUFFING_RATE, v->nStuffingRate, FALSE);
		EnableWindow(GetDlgItem(hDlg, IDC_FWD_STUFFING_RATE), v->fStuffingEnabled);
		memcpy(bList, v->bPIDForwarderDropList, sizeof(bList));
		ShowFilterPIDs(hDlg, bList);
		break;
	case WM_CLOSE:
		EndDialog(hDlg, FALSE);
		break;
	case WM_COMMAND:
		switch(LOWORD(wParam))
		{
		case IDOK:
			{
				int nStuffingRate = GetDlgItemInt(hDlg, IDC_FWD_STUFFING_RATE, NULL, FALSE);
				BOOL fStuffing = IsDlgButtonChecked(hDlg, IDC_FWD_STUFFING);

				if (fStuffing && nStuffingRate <= 0)
				{
					MessageBox(hDlg, "Enter the rate the stream is stuffed to", gszAppName, MB_ICONSTOP);
					SetFocus(GetDlgItem(hDlg, IDC_FWD_STUFFING_RATE));
					break;
				}
				v->fStuffingEnabled = fStuffing;
				v->nStuffingRate = nStuffingRate;
			}
			if (IsDlgButtonChecked(hDlg, IDC_FWD_188))
				v->nPacketSizeFlag = FORWARDER_PACKET_188;
			else if (IsDlgButtonChecked(hDlg, IDC_FWD_188_16))
				v->nPacketSizeFlag = FORWARDER_PACKET_204;
			else if (IsDlgButtonChecked(hDlg, IDC_FWD_204))
				v->nPacketSizeFlag = FORWARDER_PACKET_204_RS;
			v->nPacketOptions = (IsDlgButtonChecked(hDlg, IDC_FWD_SYNC_INVERT) ? FORWARDER_PACKET_SYNCINVERT : 0) |
								(IsDlgButtonChecked(hDlg, IDC_FWD_SYNC_RANDOMIZER) ? FORWARDER_PACKET_RANDOMIZER : 0) |
								(IsDlgButtonChecked(hDlg, IDC_FWD_SYNC_INTERLEAVER) ? FORWARDER_PACKET_INTERLEAVE : 0) |
								(IsDlgButtonChecked(hDlg, IDC_FWD_PID_INVERSE) ? FORWARDER_PACKET_INVERSE : 0);
			memcpy(v->bPIDForwarderDropList, bList, sizeof(bList));
			EndDialog(hDlg, TRUE);
			break;
		case IDCANCEL:
			EndDialog(hDlg, FALSE);
			break;
		case IDC_FWD_188:
		case IDC_FWD_188_16:
		case IDC_FWD_204:
			EnableWindow(GetDlgItem(hDlg, IDC_FWD_SYNC_INVERT), LOWORD(wParam) == IDC_FWD_204);
			EnableWindow(GetDlgItem(hDlg, IDC_FWD_SYNC_RANDOMIZER), LOWORD(wParam) == IDC_FWD_204);
			EnableWindow(GetDlgItem(hDlg, IDC_FWD_SYNC_INTERLEAVER), LOWORD(wParam) == IDC_FWD_204);
			break;
		case IDC_FWD_STUFFING:
			EnableWindow(GetDlgItem(hDlg, IDC_FWD_STUFFING_RATE), IsDlgButtonChecked(hDlg, IDC_FWD_STUFFING));
			break;
		case IDC_FWD_PID_ADD:
			{
				char szPID[32];
				int nPID = -1;

				GetDlgItemText(hDlg, IDC_FWD_PID, szPID, sizeof(szPID));
				sscanf(szPID, v->fDecimalPIDs ? "%d" : "%x", &nPID);
				if (nPID < 0 || nPID > 0x1fff)
					MessageBox(hDlg, "Invalid value - PID must be in range", gszAppName, MB_ICONSTOP);
				else
				{
					bList[nPID >> 3] |= 1 << (nPID & 7);
					ShowFilterPIDs(hDlg, bList);
					SetDlgItemText(hDlg, IDC_FWD_PID, "");
				}
				SetFocus(GetDlgItem(hDlg, IDC_FWD_PID));
			}
			break;
		case IDC_FWD_PID_DELETE:
			{
				int nItem = SendDlgItemMessage(hDlg, IDC_FWD_PID_LIST, LB_GETCURSEL, 0, 0);
				int nPID;

				if (nItem == LB_ERR)
				{
					MessageBox(hDlg, "Select a PID to remove from the list first", gszAppName, MB_ICONSTOP);
					break;
				}
				nPID = SendDlgItemMessage(hDlg, IDC_FWD_PID_LIST, LB_GETITEMDATA, nItem, 0);
				bList[nPID >> 3] &= ~(1 << (nPID & 7));
				ShowFilterPIDs(hDlg, bList);
			}
			break;
		case IDC_FWD_PID_CLEAR:
			memset(bList, 0, sizeof(bList));
			ShowFilterPIDs(hDlg, bList);
			break;
		case IDC_FWD_PID_LOAD:
		case IDC_FWD_PID_SAVE:
			LoadOrSaveFilterPIDs(hDlg, bList, LOWORD(wParam) == IDC_FWD_PID_SAVE);
			break;
		}
		break;
	}
	return FALSE;
}

#endif PRO
