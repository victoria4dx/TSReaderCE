#include <windows.h>
#include <commctrl.h>
#include <time.h>
#include "TSReader.h"
#include "softcsa.h"
#include "MDInterface.h"
#include "resource.h"
#include "mdfilters_ce.h"

#include "Md\MultiDec\Globals.h"

extern PVARIABLES v;

void IPDVBModeOn(HWND hDlg);
void IPDVBModeOff(HWND hDlg);

Extern_IPData ipdata[MAX_MD_PLUGINS];
Extern_Descriptor_Decode DescriptorDecode[MAX_MD_PLUGINS];
static Extern_PID_Click PIDClick[MAX_MD_PLUGINS];
static Extern_Source_Restart SourceRestart[MAX_MD_PLUGINS];

// The menu commands of the plugins. A plugin may look for the items of its menu by their numbers, so an item only gets another number when
// its own one belongs to TSReader or to another plugin, or is outside of the range that plugins use
#define MAX_MENU_COMMANDS 4096
#define PLUGIN_COMMAND_FIRST 40000		// up to 49999, as ever
#define PLUGIN_COMMAND_LAST 49999
#define OTHER_COMMAND_FIRST 52000		// not used by anything else in resource.h
typedef struct tagMENUCOMMAND
{
	int nPlugin;
	UINT nCommand, nOriginal;			// in the menu, and what the plugin calls it
} MENUCOMMAND;
static MENUCOMMAND menucommand[MAX_MENU_COMMANDS];
static int nMenuCommands;

#define MAX_PLUGIN_DIALOGS 128
static HWND hWndPluginDialog[MAX_PLUGIN_DIALOGS];
static BOOL fDecryptReady;

CRITICAL_SECTION csDecrypt;
BYTE * pKeys;
static BYTE bZeroKeys[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
BYTE bCurrentKeys[16];
csakey csaCurrent;

 struct TProgrammNummer {
	 int RealNummer;
	 int VirtNummer;
 };
 
 struct TTPCatio {
	 int TPCatAnzahl;
	 struct TTPCat TPCat[32];
 };
 
 struct TOSD_DRAW {
	 unsigned short x;
	 unsigned short y;
	 unsigned short Sizex;
	 unsigned short Sizey;
	 unsigned short Color;
 };
 
 struct TOSD_SETFONT {
	 unsigned short Typ;
	 unsigned short Fg_Color;
	 unsigned short Bg_Color;
 };
 
 struct TOSD_SETEXT {
	 unsigned short x;
	 unsigned short y;
	 char szTemp[128];
 };
 
 struct TSTART_FILTER {
	 unsigned short DLL_ID;
	 unsigned short Filter_ID;
	 unsigned short Pid;
	 unsigned char Name[32];
	 unsigned int Irq_Call_Adresse;
	 int Running_ID;
 };
 
 struct TDVB_COMMAND{
	 unsigned short Cmd_laenge;
	 unsigned short Cmd_Buffer[32];
 };

struct TProgrammNummer TPNr;
struct TTransponder TPtp;
struct TProgramm TPtg;
struct TTPCatio TPc;
struct TOSD_DRAW osd_draw;
struct TOSD_SETFONT osd_font;
struct TOSD_SETEXT osd_text;
struct TDVB_COMMAND dvb_com;	 	 

// The plugins have the same structure
typedef char CheckFilterSize[sizeof(struct TSTART_FILTER) == 48 ? 1 : -1];

void Write_Log(char * szMessage)
{
	char szNewMessage[1024];
	_snprintf(szNewMessage, sizeof(szNewMessage) - 1, "TSReader: %s\n", szMessage);
	szNewMessage[sizeof(szNewMessage) - 1] = '\0';
	OutputDebugString(szNewMessage);
}

void MD__Shutdown()
{
	if (fDecryptReady)
		DeleteCriticalSection(&csDecrypt);
	fDecryptReady = FALSE;
}

void MD__Unload_External_Dll(int Nummer)
{
	char szTemp[1024];
	
	if ( Ext_Dll[Nummer].Externe_DLL != NULL )
	{
		int i;

		if ( Ext_Dll[Nummer].Extern_Filter_Close != NULL )
			Ext_Dll[Nummer].Extern_Filter_Close(Nummer);

		if ( Ext_Dll[Nummer].Extern_Exit != NULL )
		{
			(Ext_Dll[Nummer].Extern_Exit)();
			Sleep(100);
			MDFilters_StopPlugin(Nummer);
			for (i = 0; i < nMenuCommands; i++)
			{
				if (menucommand[i].nPlugin == Nummer)
					menucommand[i].nPlugin = -1;
			}

			DestroyMenu(Ext_Dll[Nummer].Extern_Menu);
			// Not unloaded: a thread of the plugin may still run, and it would crash. TSReader is about to exit, or the plugin was only tried
			Ext_Dll[Nummer].Externe_DLL=NULL;
			
			wsprintf(szTemp,"MDAPI DLL %s unloaded",Ext_Dll[Nummer].Name);
			Write_Log(szTemp);
			
			Ext_Dll[Nummer].Extern_Init=NULL;
			Ext_Dll[Nummer].Extern_Exit=NULL;
			Ext_Dll[Nummer].Extern_Channel_Change=NULL;
			Ext_Dll[Nummer].Extern_Hot_Key=NULL;
			Ext_Dll[Nummer].Extern_Menu_Cmd=NULL;
			Ext_Dll[Nummer].Extern_Menu=NULL;
			Ext_Dll[Nummer].Extern_Send_Dll_ID_Name=NULL;
			Ext_Dll[Nummer].Extern_Stream_Function[0]=NULL;
			Ext_Dll[Nummer].Extern_Stream_Function[1]=NULL;
			Ext_Dll[Nummer].Extern_Stream_Function[2]=NULL;
			Ext_Dll[Nummer].Extern_Stream_Function[3]=NULL;
			Ext_Dll[Nummer].Extern_Stream_Function[4]=NULL;
			Ext_Dll[Nummer].Extern_Stream_Function[5]=NULL;
			Ext_Dll[Nummer].Extern_Stream_Function[6]=NULL;
			Ext_Dll[Nummer].Extern_Stream_Function[7]=NULL;
			Ext_Dll[Nummer].Extern_RecPlay=NULL;
			Ext_Dll[Nummer].Extern_Filter_Close=NULL;
			Ext_Dll[Nummer].Name[0]=0x00;
			Ext_Dll[Nummer].HotKey=0x00;
			ipdata[Nummer] = NULL;
			DescriptorDecode[Nummer] = NULL;
			PIDClick[Nummer] = NULL;
			SourceRestart[Nummer] = NULL;
			Ext_Dll[Nummer].Extern_Src_Restart_Function = NULL;
		}
	}
}

// Main window. Returns FALSE if the command doesn't belong to a plugin
BOOL MD__Send_External_DLL_Menu_Cmd(unsigned int MessageId)
{
	int i;

	for (i = 0; i < nMenuCommands; i++)
	{
		if (menucommand[i].nCommand == MessageId)
		{
			int nPlugin = menucommand[i].nPlugin;

			if (nPlugin >= 0 && Ext_Dll[nPlugin].Extern_Menu_Cmd != NULL)
				(Ext_Dll[nPlugin].Extern_Menu_Cmd)(menucommand[i].nOriginal);
			return TRUE;
		}
	}
	return FALSE;
}

// An item that a plugin has added later. Nobody knows which one it was
void MD__SendUnknownMenuCmd(unsigned int MessageId)
{
	int i;

	for (i = 0; i < External_Dll_Count; i++)
	{
		if (Ext_Dll[i].Extern_Menu_Cmd != NULL)
			(Ext_Dll[i].Extern_Menu_Cmd)(MessageId);
	}
}

static BOOL IsCommandTaken(HWND hWnd, UINT nCommand)
{
	int i;

	for (i = 0; i < nMenuCommands; i++)
	{
		if (menucommand[i].nCommand == nCommand)
			return TRUE;
	}
	return GetMenuState(GetMenu(hWnd), nCommand, MF_BYCOMMAND) != (UINT)-1;
}

// Before the menu is appended to the one of the window
static void AddMenuCommands(HWND hWnd, HMENU hMenu, int nPlugin)
{
	int i;

	for (i = 0; i < GetMenuItemCount(hMenu) && nMenuCommands < MAX_MENU_COMMANDS; i++)
	{
		MENUITEMINFO mii = {sizeof(mii), MIIM_FTYPE | MIIM_ID | MIIM_SUBMENU};
		UINT nCommand;
		int n;

		if (!GetMenuItemInfo(hMenu, i, TRUE, &mii) || (mii.fType & MFT_SEPARATOR))
			continue;
		if (mii.hSubMenu != NULL)
		{
			AddMenuCommands(hWnd, mii.hSubMenu, nPlugin);
			continue;
		}
		for (n = 0; n < nMenuCommands && (menucommand[n].nPlugin != nPlugin || menucommand[n].nOriginal != mii.wID); n++)
			;
		if (n < nMenuCommands)
			nCommand = menucommand[n].nCommand;		// the same command twice in one menu
		else
		{
			nCommand = mii.wID;
			if (nCommand < PLUGIN_COMMAND_FIRST || nCommand > PLUGIN_COMMAND_LAST || IsCommandTaken(hWnd, nCommand))
				nCommand = OTHER_COMMAND_FIRST + nMenuCommands;
			menucommand[nMenuCommands].nPlugin = nPlugin;
			menucommand[nMenuCommands].nCommand = nCommand;
			menucommand[nMenuCommands++].nOriginal = mii.wID;
		}
		if (nCommand != mii.wID)
		{
			mii.fMask = MIIM_ID;
			mii.wID = nCommand;
			SetMenuItemInfo(hMenu, i, TRUE, &mii);
		}
	}
}

static int __cdecl CompareNames(const void * p1, const void * p2)
{
	return lstrcmpi(p1, p2);
}

// The names of the DLLs in the folder, sorted: plugins that change the stream do it in this order. The caller frees them
static char (* FindPlugins(char * szFolder, int * pnCount))[MAX_PATH]
{
	char (* pNames)[MAX_PATH] = NULL;
	char szPattern[MAX_PATH + 32];
	WIN32_FIND_DATA fd;
	HANDLE hFind;
	int nCount = 0;

	wsprintf(szPattern, "%s\\MDPlugins\\*.dll", szFolder);
	hFind = FindFirstFile(szPattern, &fd);
	*pnCount = 0;
	if (hFind == INVALID_HANDLE_VALUE)
		return NULL;
	do
	{
		void * pNew;

		if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
			continue;
		pNew = realloc(pNames, (nCount + 1) * sizeof(pNames[0]));
		if (pNew == NULL)
			break;
		pNames = pNew;
		lstrcpyn(pNames[nCount++], fd.cFileName, MAX_PATH);
	} while (FindNextFile(hFind, &fd));
	FindClose(hFind);
	if (nCount > 1)
		qsort(pNames, nCount, sizeof(pNames[0]), CompareNames);
	*pnCount = nCount;
	return pNames;
}

int MD__Load_External_Dll(HINSTANCE hInstance)
{
	int i;
	int nFile, nFiles;
	char (* pNames)[MAX_PATH];
	char szTemp[1024];
    char CurrentDir[MAX_PATH];

	for (i = 0; i < MAX_MD_PLUGINS; i++)
		ipdata[i] = NULL;

	GetModuleFileName(hInstance, CurrentDir, sizeof(CurrentDir));
	for (i = lstrlen(CurrentDir); i > 0; i--)
	{
		if (CurrentDir[i] == '\\')
		{
			CurrentDir[i] = 0;
			break;
		}
	}

	pNames = FindPlugins(CurrentDir, &nFiles);
	External_Dll_Count = 0;
	for (nFile = 0; nFile < nFiles && External_Dll_Count < MAX_MD_PLUGINS; nFile++)
	{
		wsprintf(Ext_Dll[External_Dll_Count].Name,"%s\\MDPlugins\\%s", CurrentDir, pNames[nFile]);
		
		wsprintf(szTemp,"MDAPI Scanne DLL %s",Ext_Dll[External_Dll_Count].Name);
		Write_Log(szTemp);

		Ext_Dll[External_Dll_Count].Externe_DLL = LoadLibrary(Ext_Dll[External_Dll_Count].Name);
		if ( Ext_Dll[External_Dll_Count].Externe_DLL != NULL )
		{
			Ext_Dll[External_Dll_Count].Extern_Send_Dll_ID_Name = (Extern_Send_Dll_ID_Name_DLL)GetProcAddress(Ext_Dll[External_Dll_Count].Externe_DLL,"On_Send_Dll_ID_Name");
			//if ( Ext_Dll[External_Dll_Count].Extern_Send_Dll_ID_Name != 0 )
			{
				Ext_Dll[External_Dll_Count].Extern_Menu=LoadMenu(Ext_Dll[External_Dll_Count].Externe_DLL,"EXTERN");
				Ext_Dll[External_Dll_Count].Extern_Init=(Extern_INIT_DLL) GetProcAddress(Ext_Dll[External_Dll_Count].Externe_DLL,"On_Start");
				Ext_Dll[External_Dll_Count].Extern_Channel_Change=(Extern_Channel_Change_DLL) GetProcAddress(Ext_Dll[External_Dll_Count].Externe_DLL,"On_Channel_Change");
				Ext_Dll[External_Dll_Count].Extern_Exit=(Extern_EXIT_DLL)GetProcAddress(Ext_Dll[External_Dll_Count].Externe_DLL,"On_Exit");
				Ext_Dll[External_Dll_Count].Extern_Hot_Key=(Extern_Hot_Key_DLL)GetProcAddress(Ext_Dll[External_Dll_Count].Externe_DLL,"On_Hot_Key");
				Ext_Dll[External_Dll_Count].Extern_OSD_Key=(Extern_OSD_Key_DLL)GetProcAddress(Ext_Dll[External_Dll_Count].Externe_DLL,"On_Osd_Key");
				Ext_Dll[External_Dll_Count].Extern_Menu_Cmd=(Extern_Menu_Cmd_DLL)GetProcAddress(Ext_Dll[External_Dll_Count].Externe_DLL,"On_Menu_Select");
				Ext_Dll[External_Dll_Count].Extern_Send_Dll_ID_Name=(Extern_Send_Dll_ID_Name_DLL)GetProcAddress(Ext_Dll[External_Dll_Count].Externe_DLL,"On_Send_Dll_ID_Name");
				Ext_Dll[External_Dll_Count].Extern_Filter_Close=(Extern_Filter_Close_DLL)GetProcAddress(Ext_Dll[External_Dll_Count].Externe_DLL,"On_Filter_Close");
				Ext_Dll[External_Dll_Count].Extern_RecPlay=(Extern_Filter_Close_DLL)GetProcAddress(Ext_Dll[External_Dll_Count].Externe_DLL,"On_Rec_Play");
				Ext_Dll[External_Dll_Count].Extern_Src_Restart_Function =(Extern_Src_Restart)GetProcAddress(Ext_Dll[External_Dll_Count].Externe_DLL,"Src_Restart");
				ipdata[External_Dll_Count] = (Extern_IPData)GetProcAddress(Ext_Dll[External_Dll_Count].Externe_DLL,"On_IP_Data_Receive");
				DescriptorDecode[External_Dll_Count] = (Extern_Descriptor_Decode)GetProcAddress(Ext_Dll[External_Dll_Count].Externe_DLL,"On_Descriptor_Decode");
				PIDClick[External_Dll_Count] = (Extern_PID_Click)GetProcAddress(Ext_Dll[External_Dll_Count].Externe_DLL,"On_PID_Click");
				SourceRestart[External_Dll_Count] = (Extern_Source_Restart)GetProcAddress(Ext_Dll[External_Dll_Count].Externe_DLL,"On_Source_Restart");

				wsprintf(szTemp,"MDAPI DLL %s loaded",Ext_Dll[External_Dll_Count].Name);
				Write_Log(szTemp);
				wsprintf(szTemp,"  Function On_Send_Dll_ID_Name       = 0x%08x",Ext_Dll[External_Dll_Count].Extern_Send_Dll_ID_Name);
				Write_Log(szTemp);
				wsprintf(szTemp,"  Menu                               = 0x%08x",Ext_Dll[External_Dll_Count].Extern_Menu);
				Write_Log(szTemp);
				wsprintf(szTemp,"  Function On_Start                  = 0x%08x",Ext_Dll[External_Dll_Count].Extern_Init);
				Write_Log(szTemp);
				wsprintf(szTemp,"  Function On_Exit                   = 0x%08x",Ext_Dll[External_Dll_Count].Extern_Exit);
				Write_Log(szTemp);
				wsprintf(szTemp,"  Function On_Hot_Key                = 0x%08x",Ext_Dll[External_Dll_Count].Extern_Hot_Key);
				Write_Log(szTemp);
				wsprintf(szTemp,"  Function On_Osd_Key                = 0x%08x",Ext_Dll[External_Dll_Count].Extern_OSD_Key);
				Write_Log(szTemp);
				wsprintf(szTemp,"  Function On_Channel_Change         = 0x%08x",Ext_Dll[External_Dll_Count].Extern_Channel_Change);
				Write_Log(szTemp);
				wsprintf(szTemp,"  Function On_Menu_Cmd               = 0x%08x",Ext_Dll[External_Dll_Count].Extern_Menu_Cmd);
				Write_Log(szTemp);
				wsprintf(szTemp,"  Function On_Filter_Close           = 0x%08x",Ext_Dll[External_Dll_Count].Extern_Filter_Close);
				Write_Log(szTemp);
				wsprintf(szTemp,"  Function On_Rec_Play               = 0x%08x",Ext_Dll[External_Dll_Count].Extern_RecPlay);
				Write_Log(szTemp);
				if (Ext_Dll[External_Dll_Count].Extern_Init)
					External_Dll_Count++;
				else
				{
					// None of its functions may be called any more
					FreeLibrary(Ext_Dll[External_Dll_Count].Externe_DLL);
					memset(&Ext_Dll[External_Dll_Count], 0, sizeof(Ext_Dll[External_Dll_Count]));
					ipdata[External_Dll_Count] = NULL;
					DescriptorDecode[External_Dll_Count] = NULL;
					PIDClick[External_Dll_Count] = NULL;
					SourceRestart[External_Dll_Count] = NULL;
				}
			}
			/*else
			{
				wsprintf(szTemp,"DLL %s has no On_Send_Dll_ID_Name function",Ext_Dll[External_Dll_Count].Name);
				Write_Log(szTemp);
				FreeLibrary(Ext_Dll[External_Dll_Count].Externe_DLL);
				Ext_Dll[External_Dll_Count].Externe_DLL=NULL;
			}*/
		}
	}
	free(pNames);

	return External_Dll_Count;
}

void MD__StartPluginsRunning(HINSTANCE hInst, HWND hWnd)
{
	int i;
	HMENU hTopMenu = GetMenu(hWnd);
	HMENU hPlugInsMenu;

	int nMenuIndex = 5;		// for TSReader Lite and TSReader

#ifdef PRO
	nMenuIndex = 6;		// for TSReader Pro
#endif PRO

	hPlugInsMenu = GetSubMenu(hTopMenu, nMenuIndex);

	// A plugin may start filters and send a key while it's being started
	if (!fDecryptReady)
		InitializeCriticalSection(&csDecrypt);
	fDecryptReady = TRUE;
	v->fMDPluginsLoaded = TRUE;

    memset(MD_API_Version, 0x00, 32);
	lstrcpy(MD_API_Version,"MD-API Version 01.02 - 1.06 TSR");

	for ( i=0; i < External_Dll_Count; i++ )
	{
		if ( Ext_Dll[i].Extern_Init != NULL )
		{
			int KeepRunning = 1;
			BOOL WRITE_LOG=TRUE;

			(Ext_Dll[i].Extern_Init)(hInst, hWnd, WRITE_LOG, i, &Ext_Dll[i].HotKey, &MD_API_Version[0], &KeepRunning);
			KeepRunning = 0;
			if ( KeepRunning == 1 )
			{
				char szTemp[1024];

				// Externe DLL Sagt : Ich kann / Will nicht laufen 
				wsprintf(szTemp,"MDAPI DLL %s wants to be unloaded again",Ext_Dll[i].Name);
				Write_Log(szTemp);
				MD__Unload_External_Dll(i);
			}
			else
			{
				if ( Ext_Dll[i].Extern_Menu  != NULL )
				{			
					char szName[1024];

					memset(szName, 0, sizeof(szName));
					if ( Ext_Dll[i].Extern_Send_Dll_ID_Name != NULL )
						(Ext_Dll[i].Extern_Send_Dll_ID_Name)(szName);
					else
						wsprintf(szName, "DLL %d Menu", i);
					szName[127] = '\0';
					AddMenuCommands(hWnd, Ext_Dll[i].Extern_Menu, i);
					AppendMenu(hPlugInsMenu, MF_BYPOSITION | MF_POPUP | MF_ENABLED, (unsigned int)Ext_Dll[i].Extern_Menu, (LPCTSTR)szName);
				}
			}
		}
	}

	DeleteMenu(hPlugInsMenu, ID_PLUGINS_SOMETHING, MF_BYCOMMAND);	// remove the "something" placeholder
}

BOOL MD__StartFilter(LPARAM lParam)
{
	struct TSTART_FILTER * pFilter = (struct TSTART_FILTER *)lParam;
	char szTemp[128];

	if (pFilter == NULL)
		return FALSE;
	pFilter->Running_ID = 0;
	if (pFilter->DLL_ID < External_Dll_Count && Ext_Dll[pFilter->DLL_ID].Externe_DLL != NULL)
		pFilter->Running_ID = MDFilters_Start(pFilter->DLL_ID, pFilter->Filter_ID, pFilter->Pid, (MDFILTER_CALLBACK)pFilter->Irq_Call_Adresse);
	wsprintf(szTemp, "MDAPI_START_FILTER PID = 0x%04x Plugin = %d Filter = %d", pFilter->Pid, pFilter->DLL_ID, pFilter->Running_ID);
	Write_Log(szTemp);
	return pFilter->Running_ID != 0;
}

BOOL MD__StopFilter(LPARAM lParam)
{
	char szTemp[128];

	wsprintf(szTemp, "MDAPI_STOP_FILTER Filter = %d", lParam);
	Write_Log(szTemp);
	return MDFilters_Stop((int)lParam);
}

// Main window: a message for a dialog of a plugin. Returns TRUE if there's nothing left to do with it
BOOL MD__DialogMessage(MSG * pMsg)
{
	int i;

	for (i = 0; i < MAX_PLUGIN_DIALOGS; i++)
	{
		if (hWndPluginDialog[i] == NULL)
			continue;
		if (!IsWindow(hWndPluginDialog[i]))
			hWndPluginDialog[i] = NULL;
		else if (pMsg->hwnd == hWndPluginDialog[i] || IsChild(hWndPluginDialog[i], pMsg->hwnd))
			return IsDialogMessage(hWndPluginDialog[i], pMsg);
	}
	return FALSE;
}

BOOL MD__EnableDialogMessage(HWND hDlg, BOOL fEnable)
{
	int nFree = -1;
	int i;

	for (i = 0; i < MAX_PLUGIN_DIALOGS; i++)
	{
		if (hDlg != NULL && hWndPluginDialog[i] == hDlg)
		{
			if (!fEnable)
				hWndPluginDialog[i] = NULL;
			return TRUE;
		}
		if (nFree == -1 && (hWndPluginDialog[i] == NULL || !IsWindow(hWndPluginDialog[i])))
			nFree = i;
	}
	if (!fEnable || nFree == -1 || !IsWindow(hDlg))
		return FALSE;
	hWndPluginDialog[nFree] = hDlg;
	return TRUE;
}

BOOL MD__ExternCommandDispatch(HWND hWnd, UINT message, UINT wParam, LONG lParam)
{
	 unsigned int Irq_Proc_Id = 0;
	 char szTemp[128];
	 	 	 
	 switch(wParam)
	 {
	 default:
		 wsprintf(szTemp, "MDAPI unknown - wParam 0x%08x lParam 0x%08x", wParam, lParam);
		 Write_Log(szTemp);
		 break;
	 case MDAPI_GET_PROGRAMM_NUMMER:
		 wsprintf(szTemp,"MDAPI_GET_PROGRAMM_NUMMER ");
		 Write_Log(szTemp);
		 TPNr.VirtNummer=Programm[0].Link_SID;
		 TPNr.RealNummer=Programm[0].Link_SID;
		 if ( lParam != 0 )
			 memcpy((struct TProgrammNummer *)lParam, &TPNr.RealNummer, 8);
		 return(TRUE);
	 case MDAPI_GET_VERSION:
		 wsprintf(szTemp,"MDAPI_GET_VERSION");
		 Write_Log(szTemp);
		 if ( lParam != 0 )
			 memcpy((unsigned char *)lParam,&MD_API_Version[0],32);
		 return(TRUE);
	 case MDAPI_SET_PROGRAMM_NUMMER:
		 wsprintf(szTemp,"MDAPI_SET_PROGRAMM_NUMMER %d",lParam);
		 Write_Log(szTemp);
		 //wsprintf(ChannelString,"%d",lParam);
		 //SetTimer(hWnd,99,1000,NULL);
		 return(TRUE);
	 case MDAPI_GET_TRANSPONDER:
		 wsprintf(szTemp,"MDAPI_GET_TRANSPONDER");
		 Write_Log(szTemp);
		 memset(&TPtp,0x00,sizeof(struct TTransponder));
		 //TPtp.fec=Programm[CurrentProgramm].fec;
		 //TPtp.diseqc=Programm[CurrentProgramm].diseqc;
		 //TPtp.freq=Programm[CurrentProgramm].freq;
		 //TPtp.qam=Programm[CurrentProgramm].qam;
		 //TPtp.srate=Programm[CurrentProgramm].srate;
		 //TPtp.volt=Programm[CurrentProgramm].volt;
		 //TPtp.sync=dvb_front.sync;
		 //TPtp.ts_id=Programm[CurrentProgramm].tp_id;
		 if ( lParam != 0 )
			 memcpy((struct TTransponder *)lParam,&TPtp,sizeof(struct TTransponder));
		 return(TRUE);
	 case MDAPI_SET_TRANSPONDER:
		 wsprintf(szTemp,"MDAPI_SET_TRANSPONDER");
		 Write_Log(szTemp);
		 if ( lParam != 0 )
			 memcpy(&TPtp,(struct TTransponder *)lParam,sizeof(struct TTransponder));
		 //Set_Transponder(&TPtp);
		 return(TRUE);
	 case MDAPI_SET_PROGRAMM:
		 wsprintf(szTemp,"MDAPI_SET_PROGRAMM");
		 Write_Log(szTemp);
		 if ( lParam != 0 )
			memcpy(&Programm[0],(struct TProgramm *)lParam,sizeof(struct TProgramm));
		 return(TRUE);
	 case MDAPI_GET_PROGRAMM:
		 wsprintf(szTemp,"MDAPI_GET_PROGRAMM");
		 Write_Log(szTemp);
		 if ( lParam != 0 )
			 memcpy((struct TProgramm *)lParam,&Programm[0],sizeof(struct TProgramm));
		 return(TRUE);
	 case MDAPI_RESCAN_PROGRAMM:
		 if ( lParam == 0 ) return(FALSE);
		 memcpy(&TPtg,(struct TProgramm *)lParam,sizeof(struct TProgramm));
		 wsprintf(szTemp,"MDAPI_RESCAN_PROGRAMM");
		 Write_Log(szTemp);
		 //Load_All_Parameters(&TPtg);
		 memcpy((struct TProgramm *)lParam,&TPtg,sizeof(struct TProgramm));
		 return(TRUE);
	 case MDAPI_SAVE_PROGRAMM:
		 wsprintf(szTemp,"MDAPI_SAVE_PROGRAMM");
		 Write_Log(szTemp);
		 //Write_Programm_List();
		 return(TRUE);
	 case MDAPI_SCAN_CURRENT_TP:
		 if ( lParam == 0 )
			 return(FALSE);
		 wsprintf(szTemp,"MDAPI_SCAN_CURRENT_TP");
		 Write_Log(szTemp);
		 //Scan_TP( NULL );
		 memcpy((struct TProgramm *)lParam,&ProgrammNeu[0],sizeof(struct TProgramm)*NEUSIZE);
		 return(TRUE);
	 case MDAPI_SCAN_CURRENT_CAT:
		 if ( lParam == 0 )
			 return(FALSE);
		 wsprintf(szTemp,"MDAPI_SCAN_CURRENT_CAT");
		 Write_Log(szTemp);
		 //Get_CAT();
		 //memcpy(TPc.TPCat,TPCat,sizeof( struct TTPCat)*32);	
		 //TPc.TPCatAnzahl = TPCatAnzahl;
		 memcpy((struct TTPCatio *)lParam,&TPc,sizeof(struct TTPCatio));
		 return(TRUE);
	 case MDAPI_START_OSD:
		 if ( lParam == 0 )
			 return(FALSE);
		 wsprintf(szTemp,"MDAPI_START_OSD");
		 Write_Log(szTemp);
		 memcpy(&DLL_OSD_Call,(struct TOSD_START *)lParam,sizeof(struct TOSD_START));
		 
		 //if ( DLL_OSD_Created == NULL ) 
		//	 DLL_OSD_Created=CreateEvent(NULL,FALSE,FALSE,NULL);
		 //Create_Osd_Thread((LPTHREAD_START_ROUTINE)Run_OSD_DLL_Call);
		 //WaitForSingleObject(DLL_OSD_Created, 4000 );
		 //CloseHandle(DLL_OSD_Created);
		 //DLL_OSD_Created=NULL;
		 
		 return(TRUE);
	 case MDAPI_OSD_DRAWBLOCK:
		 if ( lParam == 0 ) 
			 return(FALSE);
		 wsprintf(szTemp,"MDAPI_OSD_DRAWBLOCK");
		 Write_Log(szTemp);
		 memcpy(&osd_draw,(struct TOSD_DRAW *)lParam,sizeof(struct TOSD_DRAW));
		 //DrawBlock(1, osd_draw.x, osd_draw.y,osd_draw.Sizex, osd_draw.Sizey,osd_draw.Color);
		 return(TRUE);
	 case MDAPI_OSD_SETFONT:
		 if ( lParam == 0 )
			 return(FALSE);
		 wsprintf(szTemp,"MDAPI_OSD_SETFONT");
		 Write_Log(szTemp);
		 memcpy(&osd_font,(struct TOSD_SETFONT *)lParam,sizeof(struct TOSD_SETFONT));
		 //SetFont(1, osd_font.Typ, osd_font.Fg_Color, osd_font.Bg_Color);
		 return(TRUE);
	 case MDAPI_OSD_TEXT:
		 if ( lParam == 0 )
			 return(FALSE);
		 wsprintf(szTemp,"MDAPI_OSD_TEXT: ");
		 memcpy(&osd_text,(struct TOSD_SETEXT *)lParam,sizeof(struct TOSD_SETEXT));
		 lstrcat(szTemp, osd_text.szTemp);
		 Write_Log(szTemp);
		 //WriteText( 1, osd_text.x,osd_text.y,osd_text.szTemp);
		 return(TRUE);
	 case MDAPI_SEND_OSD_KEY:
		 wsprintf(szTemp,"MDAPI_SEND_OSD_KEY");
		 Write_Log(szTemp);
		 //OSD_Key_Value=(unsigned char)lParam;
		 //if ( OSD_KEY_EVENT != NULL )
		//	 SetEvent(OSD_KEY_EVENT);
		 return(TRUE);
	 case MDAPI_STOP_OSD:
		 wsprintf(szTemp,"MDAPI_STOP_OSD");
		 Write_Log(szTemp);
		 //OSD_Key_Value=0;
		 //if ( OSD_KEY_EVENT != NULL )
		//	 SetEvent(OSD_KEY_EVENT);
		 return(TRUE);
	 case MDAPI_START_FILTER:
		 return MD__StartFilter(lParam);
	 case MDAPI_STOP_FILTER:
		 return MD__StopFilter(lParam);
	 case MDAPI_DVB_COMMAND:
		 {
			 int i;

			 if ( lParam == 0 )
				 return(FALSE);
			 
			 if (v->nGotKeys == GOT_DISABLE)
				 return FALSE;

			 memcpy(&dvb_com,(struct TDVB_COMMAND *)lParam,sizeof(struct TDVB_COMMAND));
			 
			 wsprintf(szTemp,"MDAPI_DVB_COMMAND: ");
			 for (i = 0; i < min(dvb_com.Cmd_laenge, 20); i++)
			 {
				 char szTemp2[10];
				 wsprintf(szTemp2, "%04x ", dvb_com.Cmd_Buffer[i]);
				 lstrcat(szTemp, szTemp2);
			 }
			 Write_Log(szTemp);
			 
			 if (dvb_com.Cmd_Buffer[0] == 0x0110 || dvb_com.Cmd_Buffer[0] == 0x0410)
			 {
				 if (dvb_com.Cmd_Buffer[1] == 0x0005)
				 {
					 BYTE * pSource = (BYTE *)&dvb_com.Cmd_Buffer[3];

					 // Key from CA module
					 EnterCriticalSection(&csDecrypt);
					 if (v->fWarnAboutCSA)
					 {
						 v->fWarnAboutCSA = FALSE;
						 PostMessage(v->hWndMainWindow, WM_USER + 13, 0, 0);
					 }

					 switch(dvb_com.Cmd_Buffer[2])
					 {
					 case 0:	// even key
						 v->cwkey[0] = pSource[1]; v->cwkey[1] = pSource[0];
						 v->cwkey[2] = pSource[3]; v->cwkey[3] = pSource[2];
						 v->cwkey[4] = pSource[5]; v->cwkey[5] = pSource[4];
						 v->cwkey[6] = pSource[7]; v->cwkey[7] = pSource[6];
						 v->nGotKeys |= GOT_EVEN_KEY;
						 break;
					 case 1:	// odd key
						 v->cwkey[8 + 0] = pSource[1]; v->cwkey[8 + 1] = pSource[0];
						 v->cwkey[8 + 2] = pSource[3]; v->cwkey[8 + 3] = pSource[2];
						 v->cwkey[8 + 4] = pSource[5]; v->cwkey[8 + 5] = pSource[4];
						 v->cwkey[8 + 6] = pSource[7]; v->cwkey[8 + 7] = pSource[6];
						 v->nGotKeys |= GOT_ODD_KEY;
						 break;
					 }
					 if (v->nGotKeys == GOT_BOTH_KEYS)
					 {
						if (v->hFFCSA == NULL)
						{
							 if (ptr_set_cws != NULL)
								ptr_set_cws(v->cwkey, &v->key);
						}
					 }
					 LeaveCriticalSection(&csDecrypt);
				 }
			 }
		 }
		 return(TRUE);
#ifndef LITE
	 case TSREADER_MDAPI_GET_PIDS:
		 {
			int nPID;
			BYTE * bDataPointer = (BYTE *)lParam;

			if (bDataPointer == NULL)
				return FALSE;
			for (nPID = 0; nPID < 8192; nPID++)
			{
				if (v->lnPIDCounter[nPID])
				{
					if (v->fPIDScrambled[nPID])
						bDataPointer[nPID] = 2;
					else
						bDataPointer[nPID] = 1;
				}
				else
					bDataPointer[nPID] = 0;
			}
		 }
		 return TRUE;
	 case TSREADER_MDAPI_SWITCH_IP_MODE:
		 {
			int * nEnable = (int *)lParam;

			if (nEnable == NULL)
				return FALSE;
			if (nEnable[0] == 0x1fff)
			{
				IPDVBModeOff(v->hDlgSIParser);
			}
			else
			{
				int nOffset = 0;
				memset(&v->nIPMonitorPID[0], -1, sizeof(v->nIPMonitorPID[0]) * 8192);
				while (nOffset < MAX_RECORD_BUFFERS && nEnable[nOffset] >= 0 && nEnable[nOffset] < 0x1fff)
				{
					v->nIPMonitorPID[nEnable[nOffset]] = nOffset;
					nOffset++;
				}
				IPDVBModeOn(v->hDlgSIParser);
			}
		 }
		 return TRUE;
	 case TSREADER_MDAPI_DIALOG_MESSAGE_ENABLE:
		 return MD__EnableDialogMessage((HWND)lParam, TRUE);
	 case TSREADER_MDAPI_DIALOG_MESSAGE_DISABLE:
		 return MD__EnableDialogMessage((HWND)lParam, FALSE);
#endif LITE
	 }
	 
	 return (FALSE);
}

void MD__ChannelChange(int nProgramNumber,
					   int nVideoPID, int nAudioPID, int nTeletextPID, int nPCRPID,
					   int nPMTPID, int nECMPID, struct TCA_System * CA,
					   char * szChannelName)
{
	int i;
	int nCACount = 0;

/*
	char              Name[30];
	char              Anbieter[30];
	char              Land[30];
    unsigned long     freq;
    unsigned char     Typ;
	unsigned char     volt;              
	unsigned char     afc;
	unsigned char     diseqc;            
	unsigned int      srate;         
	unsigned char     qam;               
	unsigned char     fec;   
	unsigned char     norm;
*	unsigned short    tp_id;        
*	unsigned short    Video_pid;        
*	unsigned short    Audio_pid;
*   unsigned short    TeleText_pid;          // Teletext PID 
*	unsigned short    PMT_pid;
*   unsigned short    PCR_pid;
	unsigned short    ECM_PID;
*	unsigned short    SID_pid;
*	unsigned short    AC3_pid;
*	unsigned char     TVType; //  == 00 PAL ; 11 == NTSC    
*	unsigned char     ServiceTyp;
    unsigned char     CA_ID;
	unsigned short    Temp_Audio;
	unsigned short    Filteranzahl;
    struct PIDFilters Filters[MAX_PID_IDS];
	unsigned short    CA_Anzahl;
    struct TCA_System CA_System[MAX_CA_SYSTEMS];
    char    CA_Land[5];
    unsigned char Merker;
    unsigned short Link_TP;
    unsigned short Link_SID;
    unsigned char Dynamisch;

    char Extern_Buffer[16];

*/
	v->nGotKeys = GOT_NO_KEYS;
	memset(bCurrentKeys, 0, 16);
	memset(&csaCurrent.odd_ck[0], 0, 8);
	memset(&csaCurrent.even_ck[0], 0, 8);

	memset(&Programm[0], 0, sizeof(Programm[0]));
	Programm[0].Link_SID = Programm[0].SID_pid = nProgramNumber;
	Programm[0].tp_id = v->pat.nTransportStreamID;
	Programm[0].freq = v->ss.nFrequency;
	Programm[0].Link_TP = 0x00;
	Programm[0].PMT_pid = nPMTPID;
	Programm[0].Video_pid = nVideoPID;
	Programm[0].PCR_pid = nPCRPID;
	Programm[0].Audio_pid = nAudioPID;
	Programm[0].TeleText_pid = nTeletextPID;
	Programm[0].AC3_pid = 0x1fff;
	//Programm[0].AC3_pid = 0;
	Programm[0].ECM_PID = nECMPID;
	//Programm[0].TVType = 0x03;		// 11 = NTSC
	Programm[0].TVType = 0x00;
	Programm[0].Typ = 'D';		// D is for "digital"!
	//Programm[0].Typ = 0;
	Programm[0].ServiceTyp = 1;	// digital video
	//Programm[0].ServiceTyp = 0;
	Programm[0].CA_ID = 0;	
//	if (v->fUsePreferedCAID)
//		Programm[0].CA_ID = v->nPrefereredCAID;	
	lstrcpy(Programm[0].Name, szChannelName);

	for (i = 0; i < MAX_CA_SYSTEMS; i++)
	{
		if (CA[i].CA_Typ != 0)
		{
			memcpy(&Programm[0].CA_System[nCACount], &CA[i], sizeof(struct TCA_System));
			nCACount++;
		}
	}
	Programm[0].CA_Anzahl = nCACount;	
	//Programm[0].CA_Anzahl = MAX_CA_SYSTEMS;	
	for ( i = 0 ; i < External_Dll_Count ; i++ )
	{
		if ( Ext_Dll[i].Extern_Channel_Change != NULL )
			(Ext_Dll[i].Extern_Channel_Change)(Programm[0]);
	}
}

typedef int (* Extern_Set_Key)(char * szName, char * szKey, BOOL fForce, BOOL fCurrent);

static FARPROC FindExport(char * szFunction)
{
	FARPROC Function = NULL;
	int i;

	for (i = 0; i < External_Dll_Count && v->fMDPluginsLoaded && Function == NULL; i++)
	{
		if (Ext_Dll[i].Externe_DLL != NULL)
			Function = GetProcAddress(Ext_Dll[i].Externe_DLL, szFunction);
	}
	return Function;
}

BOOL MD__CanSetKey()
{
	return FindExport("On_Set_Key") != NULL;
}

BOOL MD__HasKey(char * szChannelName)
{
	BOOL (* HasKey)(char *) = (BOOL (*)(char *))FindExport("On_Has_Key");

	return HasKey != NULL && HasKey(szChannelName);
}

int MD__SetKey(int nProgramNumber, char * szChannelName, char * szKey, BOOL fForce, BOOL fCurrent)
{
	Extern_Set_Key SetKey = (Extern_Set_Key)FindExport("On_Set_Key");

	return SetKey == NULL ? -1 : SetKey(szChannelName, szKey, fForce, fCurrent);
}

void PotentiallyDecrypt(BYTE * pData, int nPID, int nPacketCounter)
{
	int j;

	EnterCriticalSection(&csDecrypt);
	if (v->nGotKeys == GOT_BOTH_KEYS)
	{
		for (j = 0; j < v->nDecryptPIDCounter; j++)
		{
			if (v->nDecryptPIDs[j] == nPID)
			{
				if ((pData[3] & 0x80))
				{
					if (v->hFFCSA == NULL)
					{
						// Standard CSA - descramble for now
						if (v->hCSA != NULL)
							ptr_decrypt(&v->key, pData);
					}
					else
					{
						// Fast CSA - copy keys for now - decrypt comes later
						memcpy(&pKeys[nPacketCounter * 16], v->cwkey, 16);
					}
					break;
				}
			}
		}
	}
	LeaveCriticalSection(&csDecrypt);
}

void FFDecrypt(BYTE ** pClusters, int nClusterCount)
{
	int nOffset = 0;
	int nOriginalClusterCount = nClusterCount;
	BYTE ** pCopyClusters = LocalAlloc(LPTR, sizeof(BYTE *) * (nClusterCount * 2 + 2));

	memcpy(pCopyClusters, pClusters, sizeof(BYTE *) * (nOriginalClusterCount * 2 + 2));
	while (nClusterCount)
	{
		int nDecrypted = decrypt_packets(&pClusters[nOffset], v->pFFKeySpace);
		if (nDecrypted == 0)
		{
			OutputDebugString("MDAPI: FFCSA decrypt error - 0 packets decrypted\n");
			break;		// oops
		}
		nOffset += nDecrypted * 2;
		nClusterCount -= nDecrypted;
		if (nClusterCount)
			memcpy(pClusters, pCopyClusters, sizeof(BYTE *) * (nOriginalClusterCount * 2 + 2));
	}

	LocalFree(pCopyClusters);
}

BOOL NullKey(BYTE * pKeys)
{
	int i;

	if (pKeys == NULL)
		return FALSE;

	for (i = 0; i < 16; i++)
	{
		if (pKeys[i] != 0x00)
			return FALSE;
	}
	return TRUE;
}

// nCapacity: of the buffer. Returns TRUE if a plugin has changed the stream; there may be nothing left of it then
BOOL MD__DataToFilters(BYTE * pData, int * nSize, int * nPacketLength, int nCapacity)
{
	BOOL fChanged = FALSE;
	int i;
	int nPacketCounter = 0;
	BYTE * pOriginalData = pData;
	
#ifndef LITE
	// All data hook
	i = *nPacketLength;
	fChanged = MDFilters_Block(pData, nSize, nPacketLength, nCapacity);
	if (*nSize <= 0)
		return fChanged;
	if (i != *nPacketLength)
	{
		v->nNullPID = *nPacketLength == 188 ? 0x1fff : 0;
		v->nMuxRatePID = 0;
		if (*nPacketLength == 188)		// just switched back to MPEG-2 mode
			PostMessage(v->hWndMainWindow, WM_COMMAND, ID_HELP_RESETALL, 0);
	}
#endif LITE

	// A plugin gets each packet of its PIDs by itself, most of them only the 184 bytes without the TS header
	if (v->hFFCSA != NULL)
		pKeys = LocalAlloc(LPTR, (*nSize / *nPacketLength) * 16);

	for (i = 0; i + *nPacketLength <= *nSize; i += *nPacketLength)
	{
		int nPID;

		if (*nPacketLength == 188)
			nPID = (pData[1] << 8 | pData[2]) & 0x1fff;
		else 
			nPID = (pData[1] << 8 | pData[2]) & 0x0fff;
		
		MDFilters_Packet(nPID, pData, *nPacketLength);
		if (nPID != v->nNullPID)
			PotentiallyDecrypt(pData, nPID, nPacketCounter);
		pData += *nPacketLength;
		nPacketCounter++;
	}

	if (v->hFFCSA != NULL)
	{
		int nClusterCount = 0;
		int nClusterPointer = 0;
		int nPacketCount = 0;
		int nPackets = *nSize / *nPacketLength;
		BYTE ** pClusters = LocalAlloc(LPTR, sizeof(BYTE *) * ((v->nFFCSAPackets * 2) + 2)); // move to v->

		for (nPacketCount = 0; nPacketCount < nPackets; nPacketCount++)
		{
			if (NullKey(&pKeys[nPacketCount * 16]) == FALSE)
			{
				// Key present - check for first time
				if (NullKey(bCurrentKeys) == TRUE)
				{
					memcpy(bCurrentKeys, &pKeys[nPacketCount * 16], 16);
					set_control_words(&bCurrentKeys[0], &bCurrentKeys[8], v->pFFKeySpace);
				}

				// Key changed?
				if (memcmp(bCurrentKeys, &pKeys[nPacketCount * 16], 16) != 0)
				{
					// yes, decrypt existing packets scrambled
					// with the prior key
					if (nClusterCount)
					{
						pClusters[nClusterPointer] = NULL;
						FFDecrypt(pClusters, nClusterCount);
					}

					// update to the current key
					memcpy(bCurrentKeys, &pKeys[nPacketCount * 16], 16);
					set_control_words(&bCurrentKeys[0], &bCurrentKeys[8], v->pFFKeySpace);
					nClusterPointer = 0;
					nClusterCount = 0;
				}

				// Add to current cluster
				pClusters[nClusterPointer] = &pOriginalData[nPacketCount * *nPacketLength];
				if (pClusters[nClusterPointer] == NULL)
				{
					OutputDebugString("NULL pClusters[nClusterPointer] #1\n");
				}
				nClusterPointer++;
				pClusters[nClusterPointer] = &pOriginalData[(nPacketCount * *nPacketLength) + *nPacketLength];
				if (pClusters[nClusterPointer] == NULL)
				{
					OutputDebugString("NULL pClusters[nClusterPointer] #2\n");
				}
				nClusterPointer++;
				nClusterCount++;
				if (nClusterCount == v->nFFCSAPackets)
				{
					pClusters[nClusterPointer] = NULL;
					FFDecrypt(pClusters, nClusterCount);
					nClusterPointer = 0;
					nClusterCount = 0;
				}
			}
		}
		if (nClusterCount)
		{
			pClusters[nClusterPointer] = NULL;
			FFDecrypt(pClusters, nClusterCount);
		}

		LocalFree(pClusters);
		LocalFree(pKeys);
	}
	return fChanged;
}

// These are for plug-ins that were made for TSReader 2.8.57
void MD__SourceRestart()
{
	int i;

	for (i = 0; i < External_Dll_Count; i++)
	{
		if (Ext_Dll[i].Extern_Src_Restart_Function != NULL)
			(Ext_Dll[i].Extern_Src_Restart_Function)();
	}
	for (i = 0; i < External_Dll_Count; i++)
	{
		if (SourceRestart[i] != NULL)
			SourceRestart[i]();
	}
}

void MD__PIDClick(int nPID)
{
	int i, n;

	for (i = 0; i < External_Dll_Count; i++)
	{
		if (PIDClick[i] == NULL)
			continue;
		if (nPID != -1)
			PIDClick[i](nPID);
		else
		{
			for (n = 0; n < MAX_ESLIST_ENTRIES && v->nHighlightPIDs[n] != -1; n++)
				PIDClick[i](v->nHighlightPIDs[n]);
		}
	}
}

void MD__IPDataToFilters(int nPID, BYTE * pData, PMPEIPPACKET pmpeippacket)
{
	int i;

	for (i = 0; i < External_Dll_Count; i++)
	{
		if (ipdata[i] != NULL)
			ipdata[i](nPID, pData, pmpeippacket);
	}
}