#ifdef PRO

#include <windows.h>
#include <commctrl.h>
#include <winsock.h>
#include <stdio.h>
#include <stdlib.h>

#include "TSReader.h"
#include "resource.h"
#include "bcdmux.h"
#include "util.h"

extern PVARIABLES v;

void Base64Encode(char * szEncoded, char * szPlain)
{
	int i,hiteof= FALSE;
	BYTE dtable[256];

	for(i= 0;i<9;i++)
	{
		dtable[i]= 'A'+i;
		dtable[i+9]= 'J'+i;
		dtable[26+i]= 'a'+i;
		dtable[26+i+9]= 'j'+i;
	}
	for(i= 0;i<8;i++)
	{
		dtable[i+18]= 'S'+i;
		dtable[26+i+18]= 's'+i;
	}
	for(i= 0;i<10;i++)
	{
		dtable[52+i]= '0'+i;
	}
	dtable[62]= '+';
	dtable[63]= '/';

	while(!hiteof)
	{
		byte igroup[3],ogroup[4];
		int c,n;

		igroup[0]= igroup[1]= igroup[2]= 0;
		for(n= 0;n<3;n++)
		{
			c = *szPlain++;
			if(c == 0)
			{
				hiteof= TRUE;
				break;
			}
			igroup[n]= (byte)c;
		}
		if(n> 0)
		{
			ogroup[0]= dtable[igroup[0]>>2];
			ogroup[1]= dtable[((igroup[0]&3)<<4)|(igroup[1]>>4)];
			ogroup[2]= dtable[((igroup[1]&0xF)<<2)|(igroup[2]>>6)];
			ogroup[3]= dtable[igroup[2]&0x3F];

			if(n<3)
			{
				ogroup[3]= '=';
				if(n<2)
				{
					ogroup[2]= '=';
				}
			}
			for(i= 0;i<4;i++)
			{
				*szEncoded++ = ogroup[i];
			}
		}
	}
}

void Base64Decode(char * szPlain, char * szEncoded)
{
	int i;
	BYTE dtable[256];

	for(i= 0;i<255;i++)
		dtable[i]= 0x80;
	for(i= 'A';i<='I';i++)
		dtable[i]= 0+(i-'A');
	for(i= 'J';i<='R';i++)
		dtable[i]= 9+(i-'J');
	for(i= 'S';i<='Z';i++)
		dtable[i]= 18+(i-'S');
	for(i= 'a';i<='i';i++)
		dtable[i]= 26+(i-'a');
	for(i= 'j';i<='r';i++)
		dtable[i]= 35+(i-'j');
	for(i= 's';i<='z';i++)
		dtable[i]= 44+(i-'s');
	for(i= '0';i<='9';i++)
		dtable[i]= 52+(i-'0');
	dtable['+']= 62;
	dtable['/']= 63;
	dtable['=']= 0;

	while(TRUE)
	{
		int j;
		BYTE a[4],b[4],o[3];

		for(i= 0;i < 4;i++)
		{
			int c = *szEncoded++;

			if(c == 0)
				return;
			if(dtable[c]&0x80)
			{
				i--;
				continue;
			}
			a[i]= (byte)c;
			b[i]= (byte)dtable[c];
		}
		o[0]= (b[0]<<2)|(b[1]>>4);
		o[1]= (b[1]<<4)|(b[2]>>2);
		o[2]= (b[2]<<6)|b[3];
		i = a[2] == '='?1:(a[3] == '=' ? 2:3);
		for (j = 0; j < i; j++)
			*szPlain++ = o[j];
		if(i<3)
			return;
	}
}

BOOL ReadSMTPSocket(SOCKET mysocket, char * szBuffer, int nSize)
{
	char c;
	int nCounter = 0;
	int nrecvRetVal;
	char szTemp[2];

	szTemp[1] = '\0';

	memset(szBuffer, 0, nSize);
	do
	{
		nrecvRetVal = recv(mysocket, &c, 1, 0);
		if ( (nrecvRetVal == 0) || (nrecvRetVal == SOCKET_ERROR) )
			return FALSE;
		szTemp[0] = c;
		if (c == '\n')
			return TRUE;
		if (c != '\r')
		{
			*szBuffer++ = c;
			nCounter++;
			if (nCounter >= nSize - 1)
				return TRUE;
		}
	} while (TRUE);
	return FALSE;			// should never get here
}

// The dialog has a list box in which a test message shows the conversation with the server
static void EmailTrace(PEVENTEMAILITEM pItem, char * szPrefix, char * szText)
{
	char szLine[1100];

	_snprintf(szLine, sizeof(szLine) - 1, "%s%s", szPrefix, szText);
	szLine[sizeof(szLine) - 1] = '\0';
	szLine[strcspn(szLine, "\r\n")] = '\0';
	if (pItem->hWndTrace != NULL && IsWindow(pItem->hWndTrace))
	{
		int nIndex = SendMessage(pItem->hWndTrace, LB_ADDSTRING, 0, (LPARAM)szLine);
		SendMessage(pItem->hWndTrace, LB_SETCURSEL, nIndex, 0);
	}
}

static void EmailError(PEVENTEMAILITEM pItem, char * szText)
{
	char szLine[256];

	wsprintf(szLine, "Email: %s\n", szText);
	OutputDebugString(szLine);
	EmailTrace(pItem, "", szText);
}

static BOOL EmailSendAll(SOCKET s, char * szText, int nLength)
{
	while (nLength > 0)
	{
		int n = send(s, szText, nLength, 0);

		if (n <= 0)
			return FALSE;
		szText += n;
		nLength -= n;
	}
	return TRUE;
}

// szShown is what the trace shows instead of the line, for passwords
static BOOL EmailSendLine(PEVENTEMAILITEM pItem, SOCKET s, char * szLine, char * szShown)
{
	EmailTrace(pItem, "> ", szShown != NULL ? szShown : szLine);
	return EmailSendAll(s, szLine, lstrlen(szLine)) && EmailSendAll(s, "\r\n", 2);
}

// Reads a reply, which can have several lines (nnn-text), and leaves the last one. TRUE when it has this code
static BOOL EmailReadReply(PEVENTEMAILITEM pItem, SOCKET s, char * szCode, char * szReply, int nSize)
{
	do
	{
		if (!ReadSMTPSocket(s, szReply, nSize))
		{
			EmailError(pItem, "The mail server closed the connection");
			return FALSE;
		}
		EmailTrace(pItem, "< ", szReply);
	} while (lstrlen(szReply) > 3 && szReply[3] == '-');
	return strncmp(szReply, szCode, 3) == 0;
}

static BOOL EmailLogin(PEVENTEMAILITEM pItem, SOCKET s, char * szReply, int nSize)
{
	char szPrompt[1024], szEncoded[MAX_PATH * 2];
	int i;

	if (!EmailSendLine(pItem, s, "AUTH LOGIN", NULL))
		return FALSE;
	for (i = 0; i < 4; i++)
	{
		if (EmailReadReply(pItem, s, "235", szReply, nSize))
			return TRUE;
		if (strncmp(szReply, "334", 3) != 0 || lstrlen(szReply) < 5)
			break;
		memset(szPrompt, 0, sizeof(szPrompt));
		Base64Decode(szPrompt, &szReply[4]);
		strlwr(szPrompt);
		memset(szEncoded, 0, sizeof(szEncoded));
		if (strstr(szPrompt, "username") != NULL)
			Base64Encode(szEncoded, pItem->szUsername);
		else if (strstr(szPrompt, "password") != NULL)
			Base64Encode(szEncoded, pItem->szPassword);
		else
			break;
		if (!EmailSendLine(pItem, s, szEncoded, "********"))
			return FALSE;
	}
	EmailError(pItem, "The mail server didn't accept the username and password");
	return FALSE;
}

// The message may not have a line with only a dot in it: one that starts with a dot gets another
static BOOL EmailSendBody(SOCKET s, char * szText)
{
	while (*szText)
	{
		int nLength = strcspn(szText, "\n");

		if (szText[nLength] == '\n')
			nLength++;
		if (*szText == '.' && !EmailSendAll(s, ".", 1))
			return FALSE;
		if (!EmailSendAll(s, szText, nLength))
			return FALSE;
		szText += nLength;
	}
	return TRUE;
}

static void EmailAddressLine(char * szLine, char * szField, char * szName, char * szAddress)
{
	if (lstrlen(szName))
		wsprintf(szLine, "%s: \"%s\" <%s>", szField, szName, szAddress);
	else
		wsprintf(szLine, "%s: %s", szField, szAddress);
}

static BOOL EmailSendMessage(PEVENTEMAILITEM pItem, SOCKET s)
{
	char szReply[1024], szLine[1100], szHostname[MAX_PATH] = {"localhost"};

	if (!EmailReadReply(pItem, s, "220", szReply, sizeof(szReply)))
		return FALSE;
	gethostname(szHostname, sizeof(szHostname));
	wsprintf(szLine, "%s %s", pItem->fAuthenticate ? "EHLO" : "HELO", szHostname);
	if (!EmailSendLine(pItem, s, szLine, NULL) || !EmailReadReply(pItem, s, "250", szReply, sizeof(szReply)))
		return FALSE;
	if (pItem->fAuthenticate && !EmailLogin(pItem, s, szReply, sizeof(szReply)))
		return FALSE;

	wsprintf(szLine, "MAIL FROM:<%s>", pItem->szEmailFrom);
	if (!EmailSendLine(pItem, s, szLine, NULL) || !EmailReadReply(pItem, s, "250", szReply, sizeof(szReply)))
		return FALSE;
	wsprintf(szLine, "RCPT TO:<%s>", pItem->szEmailAddress);
	if (!EmailSendLine(pItem, s, szLine, NULL) || (!EmailReadReply(pItem, s, "250", szReply, sizeof(szReply)) && strncmp(szReply, "251", 3) != 0))
		return FALSE;
	if (!EmailSendLine(pItem, s, "DATA", NULL) || !EmailReadReply(pItem, s, "354", szReply, sizeof(szReply)))
		return FALSE;

	EmailAddressLine(szLine, "From", pItem->szEmailFromName, pItem->szEmailFrom);
	EmailSendLine(pItem, s, szLine, NULL);
	EmailAddressLine(szLine, "To", pItem->szEmailAddressName, pItem->szEmailAddress);
	EmailSendLine(pItem, s, szLine, NULL);
	if (pItem->el.nEventType != EVENT_ICON_BODY_ONLY)
	{
		SYSTEMTIME stLocal, * pst = &pItem->el.stEvent;
		char * szType = pItem->el.nEventType == EVENT_ICON_WARNING ? "Warning" : pItem->el.nEventType == EVENT_ICON_STOP ? "Error" : "Info";

		wsprintf(szLine, "Subject: %s%s", pItem->szSubjectPrefix, szType);
		EmailSendLine(pItem, s, szLine, NULL);
		if (pItem->el.nEventType != EVENT_ICON_INFORMATION)
			EmailSendLine(pItem, s, "Importance: High", NULL);
		EmailSendLine(pItem, s, "", NULL);
		SystemTimeToTzSpecificLocalTime(NULL, pst, &stLocal);
		wsprintf(szLine, "%04d/%02d/%02d %02d:%02d:%02d (local) %04d/%02d/%02d %02d:%02d:%02d (UTC)",
				 stLocal.wYear, stLocal.wMonth, stLocal.wDay, stLocal.wHour, stLocal.wMinute, stLocal.wSecond,
				 pst->wYear, pst->wMonth, pst->wDay, pst->wHour, pst->wMinute, pst->wSecond);
		EmailSendLine(pItem, s, szLine, NULL);
		EmailSendBody(s, pItem->el.szShort);
		EmailSendAll(s, "\r\n", 2);
		EmailSendBody(s, pItem->el.szLong);
	}
	else if (pItem->szMessageBody != NULL)
		EmailSendBody(s, pItem->szMessageBody);
	EmailSendAll(s, "\r\n", 2);
	if (!EmailSendLine(pItem, s, ".", NULL) || !EmailReadReply(pItem, s, "250", szReply, sizeof(szReply)))
		return FALSE;
	EmailSendLine(pItem, s, "QUIT", NULL);
	return TRUE;
}

DWORD WINAPI EmailThread(LPVOID pPtr)
{
	PEVENTEMAILITEM pItem = (PEVENTEMAILITEM)pPtr;
	SOCKADDR_IN sin;
	SOCKET s;
	char szServer[MAX_PATH], * szColon;
	int nPort = 25, nTimeout = 60000;

	lstrcpy(szServer, pItem->szSMTPServer);
	szColon = strchr(szServer, ':');
	if (szColon != NULL)
	{
		*szColon = '\0';
		nPort = atoi(szColon + 1);
	}
	s = socket(AF_INET, SOCK_STREAM, 0);
	if (s != INVALID_SOCKET)
	{
		setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (char *)&nTimeout, sizeof(nTimeout));
		setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (char *)&nTimeout, sizeof(nTimeout));
		if (lstrlen(szServer) == 0 || FillAddr(&sin, szServer, (u_short)nPort) == FALSE)
			EmailError(pItem, "Unable to resolve the mail server address");
		else if (connect(s, (PSOCKADDR)&sin, sizeof(sin)) == SOCKET_ERROR)
			EmailError(pItem, "Unable to connect to the mail server");
		else if (EmailSendMessage(pItem, s))
			EmailTrace(pItem, "", "The message was sent");
		else
			EmailError(pItem, "The message was not sent");
		closesocket(s);
	}
	if (pItem->szMessageBody != NULL)
		LocalFree(pItem->szMessageBody);
	LocalFree(pItem);
	return 0;
}

// A message with the server and the addresses of the settings. szBody is NULL for one that has an event in ->el;
// otherwise it comes from LocalAlloc, starts with the header lines and is freed when it is sent
PEVENTEMAILITEM NewEmail(char * szBody)
{
	PEVENTEMAILITEM pItem = LocalAlloc(LPTR, sizeof(EVENTEMAILITEM));

	if (pItem == NULL)
		return NULL;
	pItem->szMessageBody = szBody;
	lstrcpy(pItem->szSMTPServer, v->szSMTPServer);
	lstrcpy(pItem->szEmailAddress, v->szEmailDestination);
	lstrcpy(pItem->szEmailAddressName, v->szEmailDestinationName);
	lstrcpy(pItem->szEmailFrom, v->szEmailFrom);
	lstrcpy(pItem->szEmailFromName, v->szEmailFromName);
	pItem->fAuthenticate = v->fSMTPNeedsAuthentication;
	lstrcpyn(pItem->szUsername, v->szSMTPUsername, sizeof(pItem->szUsername));
	lstrcpyn(pItem->szPassword, v->szSMTPPassword, sizeof(pItem->szPassword));
	return pItem;
}

void SendEmail(PEVENTEMAILITEM pItem)
{
	DWORD dwThreadID;
	HANDLE hThread;

	if (pItem == NULL)
		return;
	hThread = CreateThread(NULL, 0, EmailThread, (LPVOID)pItem, CREATE_SUSPENDED, &dwThreadID);
	if (hThread == NULL)
	{
		if (pItem->szMessageBody != NULL)
			LocalFree(pItem->szMessageBody);
		LocalFree(pItem);
		return;
	}
	SetThreadPriority(hThread, THREAD_PRIORITY_BELOW_NORMAL);
	ResumeThread(hThread);
	CloseHandle(hThread);
}

static void EmailTest(HWND hDlg)
{
	char szMonitorPrefix[128], szArchivePrefix[128];
	char * szBody = LocalAlloc(LPTR, 1024);
	PEVENTEMAILITEM pItem = szBody != NULL ? NewEmail(szBody) : NULL;

	if (pItem == NULL)
		return;
	GetDlgItemText(hDlg, IDC_EMAIL_MONITOR_PREFIX, szMonitorPrefix, sizeof(szMonitorPrefix));
	GetDlgItemText(hDlg, IDC_EMAIL_ARCHIVE_PREFIX, szArchivePrefix, sizeof(szArchivePrefix));
	wsprintf(szBody, "Subject: Test\r\n\r\nTest email from TSReader CE\r\nMonitor Prefix: %s\r\nArchiver Prefix: %s\r\n", szMonitorPrefix, szArchivePrefix);

	// What the dialog shows, which isn't saved yet
	GetDlgItemText(hDlg, IDC_ARCHIVE_EMAIL, pItem->szEmailAddress, sizeof(pItem->szEmailAddress));
	GetDlgItemText(hDlg, IDC_EMAIL_DESTINATION_NAME, pItem->szEmailAddressName, sizeof(pItem->szEmailAddressName));
	GetDlgItemText(hDlg, IDC_ARCHIVE_SMTP_SERVER, pItem->szSMTPServer, sizeof(pItem->szSMTPServer));
	GetDlgItemText(hDlg, IDC_ARCHIVE_EMAIL_FROM, pItem->szEmailFrom, sizeof(pItem->szEmailFrom));
	GetDlgItemText(hDlg, IDC_EMAIL_FROM_NAME, pItem->szEmailFromName, sizeof(pItem->szEmailFromName));
	pItem->fAuthenticate = IsDlgButtonChecked(hDlg, IDC_ARCHIVE_SMTP_AUTHENTICATE);
	GetDlgItemText(hDlg, IDC_ARCHIVE_SMTP_USERNAME, pItem->szUsername, sizeof(pItem->szUsername));
	GetDlgItemText(hDlg, IDC_ARCHIVE_SMTP_PASSWORD, pItem->szPassword, sizeof(pItem->szPassword));
	pItem->hWndTrace = GetDlgItem(hDlg, IDC_MONITOR_LIST);
	SendMessage(pItem->hWndTrace, LB_RESETCONTENT, 0, 0);
	SendEmail(pItem);
}

BOOL CALLBACK EmailSetupDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	BOOL fAuthenticate;

	switch(uMsg)
	{
	case WM_INITDIALOG:
		SendDlgItemMessage(hDlg, IDC_EMAIL_MONITOR_PREFIX, EM_LIMITTEXT, sizeof(v->szStreamMonitorMailSubjectPrefix) - 1, 0);
		SendDlgItemMessage(hDlg, IDC_EMAIL_ARCHIVE_PREFIX, EM_LIMITTEXT, sizeof(v->szArchiveMailSubjectPrefix) - 1, 0);
		SetDlgItemText(hDlg, IDC_ARCHIVE_EMAIL, v->szEmailDestination);
		SetDlgItemText(hDlg, IDC_EMAIL_DESTINATION_NAME, v->szEmailDestinationName);
		SetDlgItemText(hDlg, IDC_ARCHIVE_SMTP_SERVER, v->szSMTPServer);
		SetDlgItemText(hDlg, IDC_ARCHIVE_EMAIL_FROM, v->szEmailFrom);
		SetDlgItemText(hDlg, IDC_EMAIL_FROM_NAME, v->szEmailFromName);
		SetDlgItemText(hDlg, IDC_EMAIL_MONITOR_PREFIX, v->szStreamMonitorMailSubjectPrefix);
		SetDlgItemText(hDlg, IDC_EMAIL_ARCHIVE_PREFIX, v->szArchiveMailSubjectPrefix);
		CheckDlgButton(hDlg, IDC_ARCHIVE_SMTP_AUTHENTICATE, v->fSMTPNeedsAuthentication);
		SetDlgItemText(hDlg, IDC_ARCHIVE_SMTP_USERNAME, v->szSMTPUsername);
		SetDlgItemText(hDlg, IDC_ARCHIVE_SMTP_PASSWORD, v->szSMTPPassword);
		EnableWindow(GetDlgItem(hDlg, IDC_ARCHIVE_SMTP_USERNAME), v->fSMTPNeedsAuthentication);
		EnableWindow(GetDlgItem(hDlg, IDC_ARCHIVE_SMTP_PASSWORD), v->fSMTPNeedsAuthentication);
		SetFocus(GetDlgItem(hDlg, IDOK));
		break;
	case WM_COMMAND:
		switch(LOWORD(wParam))
		{
		case IDOK:
			GetDlgItemText(hDlg, IDC_ARCHIVE_EMAIL, v->szEmailDestination, sizeof(v->szEmailDestination));
			GetDlgItemText(hDlg, IDC_EMAIL_DESTINATION_NAME, v->szEmailDestinationName, sizeof(v->szEmailDestinationName));
			GetDlgItemText(hDlg, IDC_ARCHIVE_SMTP_SERVER, v->szSMTPServer, sizeof(v->szSMTPServer));
			GetDlgItemText(hDlg, IDC_ARCHIVE_EMAIL_FROM, v->szEmailFrom, sizeof(v->szEmailFrom));
			GetDlgItemText(hDlg, IDC_EMAIL_FROM_NAME, v->szEmailFromName, sizeof(v->szEmailFromName));
			GetDlgItemText(hDlg, IDC_EMAIL_MONITOR_PREFIX, v->szStreamMonitorMailSubjectPrefix, sizeof(v->szStreamMonitorMailSubjectPrefix));
			GetDlgItemText(hDlg, IDC_EMAIL_ARCHIVE_PREFIX, v->szArchiveMailSubjectPrefix, sizeof(v->szArchiveMailSubjectPrefix));
			v->fSMTPNeedsAuthentication = IsDlgButtonChecked(hDlg, IDC_ARCHIVE_SMTP_AUTHENTICATE);
			GetDlgItemText(hDlg, IDC_ARCHIVE_SMTP_USERNAME, v->szSMTPUsername, sizeof(v->szSMTPUsername));
			GetDlgItemText(hDlg, IDC_ARCHIVE_SMTP_PASSWORD, v->szSMTPPassword, sizeof(v->szSMTPPassword));
			EndDialog(hDlg, TRUE);
			break;
		case IDCANCEL:
			EndDialog(hDlg, FALSE);
			break;
		case IDC_EMAIL_TEST:
			EmailTest(hDlg);
			break;
		case IDC_ARCHIVE_SMTP_AUTHENTICATE:
			fAuthenticate = IsDlgButtonChecked(hDlg, IDC_ARCHIVE_SMTP_AUTHENTICATE);
			EnableWindow(GetDlgItem(hDlg, IDC_ARCHIVE_SMTP_USERNAME), fAuthenticate);
			EnableWindow(GetDlgItem(hDlg, IDC_ARCHIVE_SMTP_PASSWORD), fAuthenticate);
			break;
		}
		break;
	case WM_CLOSE:
		EndDialog(hDlg, FALSE);
		break;
	}

	return FALSE;
}

#endif PRO
