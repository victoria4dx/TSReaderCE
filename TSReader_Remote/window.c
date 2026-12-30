// window.c - window, pairing dialog and tray icon of the host (TSReader CE)
#include <winsock2.h>
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "remote.h"
#include "crypto.h"
#include "qr_ce.h"
#include "../dark_ce.h"
#include "resource.h"

#define TITLE L"TSReader Remote"

#define WM_TRAY (WM_APP + 1)
#define WM_CHANGED (WM_APP + 2)			// connections or devices are different now
#define TRAY_ICON 1
#define TIMER_REFRESH 1
#define TIMER_PAIR 2
#define TIMER_RETRY 3
#define RETRY_INTERVAL 10000			// until the port is tried again when another program had it

#define MIN_WIDTH 520					// at 96 dpi, like all measures here
#define MIN_HEIGHT 520
#define MARGIN 12
#define PAIR_WIDTH 400
#define QR_BORDER 4						// white modules around the code

UINT uShowMessage;
WCHAR szWindowClass[96];
static UINT uTaskbarCreated;

static HINSTANCE hInstance;
static HWND hWndTray;					// never visible: owns the icon and gets the messages of the other threads
static HWND hDlgMain, hDlgPair;
static HICON hIconLarge, hIconSmall;
static SETTINGS settings;
static BOOL fPaused;
static BOOL fRefreshing;				// the program changes the controls, not the user
static WCHAR szServerError[256];		// why the port isn't open

typedef struct tagFONTS
{
	HFONT hNormal, hBold, hCode;
	int nDPI;
	int nLine;							// height of a line of text in pixels
} FONTS;

static FONTS fontsMain, fontsPair;

static DEVICE deviceShown[MAX_DEVICES];	// in the order of the list
static int nDevicesShown;

static QRCODE qr;
static BOOL fQR;
static BOOL fPairActive;				// the dialog shows a code that is valid

#define COLOR_GOOD RGB(0, 110, 0)
#define COLOR_BAD RGB(176, 0, 0)

// ---- server

static int GetPort()
{
	return options.nPort != 0 ? options.nPort : settings.nPort;
}

// Opens or closes the port as the settings want it
static void UpdateServer(BOOL fRestart)
{
	SERVERSTATE state;
	BOOL fWanted = settings.fEnabled && !fPaused;
	HCURSOR hCursor = SetCursor(LoadCursorW(NULL, IDC_WAIT));

	Server_GetState(&state);
	if (state.fListening && (!fWanted || fRestart))
		Server_Stop();
	szServerError[0] = L'\0';
	if (fWanted && !Server_Start(GetPort(), szServerError, _countof(szServerError)))
		SetTimer(hWndTray, TIMER_RETRY, RETRY_INTERVAL, NULL);
	else
		KillTimer(hWndTray, TIMER_RETRY);
	SetCursor(hCursor);
	Window_Changed();
}

static void GetStateText(WCHAR * szText, int nSize, BOOL * pfGood, BOOL * pfBad)
{
	SERVERSTATE state;
	WCHAR szNames[400] = {0}, szName[128];
	int i, j;

	*pfGood = *pfBad = FALSE;
	Server_GetState(&state);
	if (!settings.fEnabled)
		lstrcpynW(szText, L"Remote control is off. No device can connect.", nSize);
	else if (szServerError[0])
	{
		lstrcpynW(szText, szServerError, nSize);
		*pfBad = TRUE;
	}
	else if (fPaused)
		lstrcpynW(szText, L"Paused. No device can connect until you choose Resume in the menu of the tray icon.", nSize);
	else if (state.fListening && state.fCertificateNew && nDevicesShown > 0)
	{
		_snwprintf(szText, nSize - 1, L"Ready on port %d, but the certificate for the encryption was lost and had to be renewed. Remove the devices and pair them again.", state.nPort);
		*pfBad = TRUE;
	}
	else if (state.fListening && state.nDevices == 0)
	{
		_snwprintf(szText, nSize - 1, L"Ready on port %d. No device is connected.", state.nPort);
		*pfGood = TRUE;
	}
	else if (state.fListening)
	{
		for (i = 0; i < min(state.nDevices, (int)_countof(state.szDevice)); i++)
			for (j = 0; j < nDevicesShown; j++)
				if (strcmp(state.szDevice[i], deviceShown[j].szID) == 0)
				{
					FromUTF8(deviceShown[j].szName, szName, 128);
					if (szNames[0])
						wcsncat(szNames, L", ", _countof(szNames) - 1 - wcslen(szNames));
					wcsncat(szNames, szName, _countof(szNames) - 1 - wcslen(szNames));
				}
		if (state.nDevices == 1)
			_snwprintf(szText, nSize - 1, L"Ready on port %d. 1 device is connected: %s", state.nPort, szNames);
		else
			_snwprintf(szText, nSize - 1, L"Ready on port %d. %d devices are connected: %s", state.nPort, state.nDevices, szNames);
		*pfGood = TRUE;
	}
	else
		lstrcpynW(szText, L"Starting...", nSize);
	szText[nSize - 1] = L'\0';
}

// ---- layout

static int Scale(const FONTS * pFonts, int n)
{
	return MulDiv(n, pFonts->nDPI, 96);
}

static void FreeFonts(FONTS * pFonts)
{
	if (pFonts->hNormal != NULL)
		DeleteObject(pFonts->hNormal);
	if (pFonts->hBold != NULL)
		DeleteObject(pFonts->hBold);
	if (pFonts->hCode != NULL)
		DeleteObject(pFonts->hCode);
	memset(pFonts, 0, sizeof(*pFonts));
}

static BOOL CALLBACK SetChildFont(HWND hWnd, LPARAM lParam)
{
	SendMessageW(hWnd, WM_SETFONT, lParam, FALSE);
	return TRUE;
}

// The font of Windows for messages, in the size for the screen the window is on
static void MakeFonts(HWND hDlg, FONTS * pFonts)
{
	FONTS old = *pFonts;
	NONCLIENTMETRICSW metrics = {sizeof(metrics)};
	LOGFONTW lf;
	TEXTMETRICW tm;
	HDC hDC;
	HGDIOBJ hOld;

	pFonts->nDPI = GetDpiForWindow(hDlg);
	if (pFonts->nDPI == 0)
		pFonts->nDPI = 96;
	SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, pFonts->nDPI);
	lf = metrics.lfMessageFont;
	pFonts->hNormal = CreateFontIndirectW(&lf);
	lf.lfWeight = FW_SEMIBOLD;
	pFonts->hBold = CreateFontIndirectW(&lf);
	lf.lfHeight = lf.lfHeight * 2;
	lf.lfPitchAndFamily = FIXED_PITCH | FF_MODERN;
	lstrcpyW(lf.lfFaceName, L"Consolas");
	pFonts->hCode = CreateFontIndirectW(&lf);
	hDC = GetDC(hDlg);
	hOld = SelectObject(hDC, pFonts->hNormal);
	GetTextMetricsW(hDC, &tm);
	SelectObject(hDC, hOld);
	ReleaseDC(hDlg, hDC);
	pFonts->nLine = tm.tmHeight;
	SendMessageW(hDlg, WM_SETFONT, (WPARAM)pFonts->hNormal, FALSE);
	EnumChildWindows(hDlg, SetChildFont, (LPARAM)pFonts->hNormal);
	FreeFonts(&old);
}

static int GetTextHeight(HWND hDlg, int nID, HFONT hFont, int nWidth)
{
	WCHAR szText[1024];
	RECT rc = {0, 0, nWidth, 0};
	HDC hDC = GetDC(hDlg);
	HGDIOBJ hOld = SelectObject(hDC, hFont);

	GetDlgItemTextW(hDlg, nID, szText, 1024);
	DrawTextW(hDC, szText, -1, &rc, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
	SelectObject(hDC, hOld);
	ReleaseDC(hDlg, hDC);
	return rc.bottom;
}

static int GetTextWidth(HWND hDlg, int nID, HFONT hFont)
{
	WCHAR szText[256];
	RECT rc = {0};
	HDC hDC = GetDC(hDlg);
	HGDIOBJ hOld = SelectObject(hDC, hFont);

	GetDlgItemTextW(hDlg, nID, szText, 256);
	DrawTextW(hDC, szText, -1, &rc, DT_CALCRECT | DT_SINGLELINE);
	SelectObject(hDC, hOld);
	ReleaseDC(hDlg, hDC);
	return rc.right;
}

static void Place(HWND hDlg, int nID, int x, int y, int nWidth, int nHeight)
{
	SetWindowPos(GetDlgItem(hDlg, nID), NULL, x, y, max(nWidth, 0), max(nHeight, 0), SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
}

static void LayoutMain(HWND hDlg)
{
	const FONTS * pFonts = &fontsMain;
	RECT rc;
	int nMargin = Scale(pFonts, MARGIN), nGap = Scale(pFonts, 6), nLine = pFonts->nLine;
	int nEdit = nLine + Scale(pFonts, 8), nButton = nLine + Scale(pFonts, 11), nButtonWidth = Scale(pFonts, 96), nCheck = nLine + Scale(pFonts, 4);
	int nIndent = Scale(pFonts, 18);
	int nWidth, nInner, nLabel, nHeight, nTop, y, x;

	GetClientRect(hDlg, &rc);
	nWidth = rc.right - 2 * nMargin;
	nInner = nWidth - 2 * nMargin;
	x = 2 * nMargin;
	y = nMargin;
	Place(hDlg, IDC_ENABLE, nMargin, y, nWidth, nCheck);
	y += nCheck + Scale(pFonts, 2);
	// Always room for two lines, so that nothing jumps when the state changes
	Place(hDlg, IDC_STATE, nMargin + nIndent, y, nWidth - nIndent, 2 * nLine + 2);
	y += 2 * nLine + nGap;

	nTop = y;
	nLabel = max(GetTextWidth(hDlg, IDC_LOCAL_LABEL, pFonts->hNormal), GetTextWidth(hDlg, IDC_EXTERNAL_LABEL, pFonts->hNormal)) + 2 * nGap;
	y += nLine + nGap;
	Place(hDlg, IDC_PORT_LABEL, x, y + Scale(pFonts, 4), nLabel, nLine);
	Place(hDlg, IDC_PORT, x + nLabel, y, Scale(pFonts, 70), nEdit);
	y += nEdit + nGap;
	Place(hDlg, IDC_LOCAL_LABEL, x, y, nLabel, nLine);
	Place(hDlg, IDC_LOCAL, x + nLabel + Scale(pFonts, 3), y, nInner - nLabel, nLine);
	y += nLine + nGap;
	Place(hDlg, IDC_EXTERNAL_LABEL, x, y + Scale(pFonts, 4), nLabel, nLine);
	Place(hDlg, IDC_EXTERNAL, x + nLabel, y, nInner - nLabel - nButtonWidth - nGap, nEdit);
	Place(hDlg, IDC_APPLY, x + nInner - nButtonWidth, y + (nEdit - nButton) / 2, nButtonWidth, nButton);
	y += nEdit + Scale(pFonts, 8);
	nHeight = GetTextHeight(hDlg, IDC_HELP_TEXT, pFonts->hNormal, nInner);
	Place(hDlg, IDC_HELP_TEXT, x, y, nInner, nHeight);
	y += nHeight + nMargin;
	Place(hDlg, IDC_GROUP_CONNECTION, nMargin, nTop, nWidth, y - nTop);
	y += nGap;
	Place(hDlg, IDC_AUTOSTART, nMargin, y, nWidth, nCheck);
	y += nCheck + nGap;

	nTop = y;
	y = rc.bottom - nMargin - nButton;
	Place(hDlg, IDOK, rc.right - nMargin - nButtonWidth, y, nButtonWidth, nButton);
	y -= nMargin;
	Place(hDlg, IDC_GROUP_DEVICES, nMargin, nTop, nWidth, y - nTop);
	y -= nMargin + nButton;
	Place(hDlg, IDC_PAIR, x, y, nButtonWidth + Scale(pFonts, 24), nButton);
	Place(hDlg, IDC_REMOVE, x + nButtonWidth + Scale(pFonts, 24) + nGap, y, nButtonWidth, nButton);
	nTop += nLine + nGap;
	Place(hDlg, IDC_DEVICES, x, nTop, nInner, y - nGap - nTop);

	// The name gets what is left
	{
		HWND hList = GetDlgItem(hDlg, IDC_DEVICES);
		int nSeen = Scale(pFonts, 125), nAddress = Scale(pFonts, 115), nDish = Scale(pFonts, 118);

		GetClientRect(hList, &rc);
		ListView_SetColumnWidth(hList, 0, nDish);
		ListView_SetColumnWidth(hList, 2, nSeen);
		ListView_SetColumnWidth(hList, 3, nAddress);
		ListView_SetColumnWidth(hList, 1, max(rc.right - nSeen - nAddress - nDish, Scale(pFonts, 90)));
	}
	InvalidateRect(hDlg, NULL, TRUE);
}

// The smallest size in which everything fits
static void GetMinimum(HWND hDlg, POINT * pSize)
{
	RECT rc = {0, 0, Scale(&fontsMain, MIN_WIDTH), Scale(&fontsMain, MIN_HEIGHT)};

	AdjustWindowRectExForDpi(&rc, GetWindowLongW(hDlg, GWL_STYLE), FALSE, GetWindowLongW(hDlg, GWL_EXSTYLE), fontsMain.nDPI);
	pSize->x = rc.right - rc.left;
	pSize->y = rc.bottom - rc.top;
}

static void Center(HWND hDlg, HWND hOwner, int nWidth, int nHeight)
{
	MONITORINFO monitor = {sizeof(monitor)};
	RECT rc;
	int x, y;

	if (options.fOffScreen)
	{
		SetWindowPos(hDlg, NULL, -20000, -20000, nWidth, nHeight, SWP_NOZORDER | SWP_NOACTIVATE);
		return;
	}
	GetMonitorInfoW(MonitorFromWindow(hOwner != NULL ? hOwner : hDlg, MONITOR_DEFAULTTOPRIMARY), &monitor);
	if (hOwner == NULL || !GetWindowRect(hOwner, &rc))
		rc = monitor.rcWork;
	x = (rc.left + rc.right - nWidth) / 2;
	y = (rc.top + rc.bottom - nHeight) / 2;
	x = max(monitor.rcWork.left, min(x, monitor.rcWork.right - nWidth));
	y = max(monitor.rcWork.top, min(y, monitor.rcWork.bottom - nHeight));
	SetWindowPos(hDlg, NULL, x, y, nWidth, nHeight, SWP_NOZORDER | SWP_NOACTIVATE);
}

static void ShowDialog(HWND hDlg)
{
	if (options.fOffScreen)
		ShowWindow(hDlg, SW_SHOWNOACTIVATE);
	else
	{
		ShowWindow(hDlg, IsIconic(hDlg) ? SW_RESTORE : SW_SHOW);
		SetForegroundWindow(hDlg);
	}
}

// ---- pairing dialog

static void AppendEncoded(char * szOutput, int nSize, const char * szText)
{
	size_t nLength = strlen(szOutput);

	for (; *szText && nLength + 4 < (size_t)nSize; szText++)
	{
		if ((*szText >= 'a' && *szText <= 'z') || (*szText >= 'A' && *szText <= 'Z') || (*szText >= '0' && *szText <= '9') || strchr("-._~", *szText) != NULL)
			szOutput[nLength++] = *szText;
		else
			nLength += sprintf(szOutput + nLength, "%%%02X", (BYTE)*szText);
	}
	szOutput[nLength] = '\0';
}

static BOOL MakeQR(const char * szCode)
{
	static const char szDigits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
	char szAddress[MAX_ADDRESSES][ADDRESS_SIZE], szURL[2048], szName[256], szHash[48], szPort[8];
	BYTE bHash[HASH_SIZE + 1] = {0};
	int nAddresses, nSkip, i, j;

	if (!Server_GetCertificateHash(bHash))
		return FALSE;
	for (i = j = 0; i < 43; i++)		// 43 digits with 6 bits for 256 bits
	{
		int nBit = i * 6;

		szHash[j++] = szDigits[(bHash[nBit / 8] << 8 | bHash[nBit / 8 + 1]) >> (10 - nBit % 8) & 0x3f];
	}
	szHash[j] = '\0';
	Settings_GetComputerName(szName, sizeof(szName));
	nAddresses = Settings_GetAddresses(GetPort(), szAddress, MAX_ADDRESSES);
	sprintf(szPort, ":%d", GetPort());
	// If it gets too long, addresses are left out. The last one stays, that is the one on the Internet
	for (nSkip = 0; nSkip < max(nAddresses, 1); nSkip++)
	{
		int nLength = _snprintf(szURL, 1000, "tsreader://pair?v=1&c=%s&f=%s&p=%d&a=", szCode, szHash, GetPort());

		if (nLength < 0)
			return FALSE;
		for (i = 0, j = 0; i < nAddresses; i++)
		{
			char * szOne = szAddress[i];
			size_t nPort = strlen(szPort);

			if (i < nAddresses - 1 && i >= nAddresses - 1 - nSkip)
				continue;
			if (j++ > 0)
				strcat(szURL, ",");
			// The port is there already
			if (strlen(szOne) > nPort && strcmp(szOne + strlen(szOne) - nPort, szPort) == 0)
				strncat(szURL, szOne, strlen(szOne) - nPort);
			else
				strcat(szURL, szOne);
		}
		strcat(szURL, "&n=");
		AppendEncoded(szURL, sizeof(szURL), szName);
		if (QR_Create(&qr, szURL, (int)strlen(szURL)))
			break;
	}
	SecureZeroMemory(szURL, sizeof(szURL));
	return nSkip < max(nAddresses, 1);
}

static void NewCode(HWND hDlg)
{
	char szCode[PAIR_CODE_LENGTH + 1];
	WCHAR szText[32];
	SERVERSTATE state;

	Server_GetState(&state);
	fQR = FALSE;
	fPairActive = state.fListening && Pairing_Start(options.nCodeSeconds, szCode);
	if (fPairActive)
	{
		_snwprintf(szText, 31, L"%.4S-%.4S-%.4S", szCode, szCode + 4, szCode + 8);
		szText[31] = L'\0';
		SetDlgItemTextW(hDlg, IDC_PAIR_CODE, szText);
		fQR = MakeQR(szCode);
		SecureZeroMemory(szText, sizeof(szText));
		SecureZeroMemory(szCode, sizeof(szCode));
	}
	EnableWindow(GetDlgItem(hDlg, IDC_PAIR_QR), fQR);
	InvalidateRect(GetDlgItem(hDlg, IDC_PAIR_QR), NULL, TRUE);
}

static void UpdatePair(HWND hDlg)
{
	WCHAR szText[256], szOld[256], szName[128];
	char szDevice[DEVICE_NAME_SIZE];
	DWORD dwSeconds;
	BOOL fActive = Pairing_IsActive(&dwSeconds);

	if (fActive)
		_snwprintf(szText, 255, L"Valid for %u:%02u", dwSeconds / 60, dwSeconds % 60);
	else if (Pairing_GetDevice(szDevice, sizeof(szDevice)))
	{
		FromUTF8(szDevice, szName, 128);
		_snwprintf(szText, 255, L"\"%s\" is paired now.", szName);
	}
	else if (!settings.fEnabled || fPaused || szServerError[0])
		lstrcpyW(szText, L"Remote control is off.");
	else
		lstrcpyW(szText, L"This code isn't valid any more. Click on \"New code\".");
	szText[255] = L'\0';
	GetDlgItemTextW(hDlg, IDC_PAIR_TIME, szOld, 256);
	if (wcscmp(szText, szOld) != 0)
		SetDlgItemTextW(hDlg, IDC_PAIR_TIME, szText);
	if (!fActive && fPairActive)
	{
		// It was used, or its time is over: it must not be scanned any more
		fPairActive = fQR = FALSE;
		SetDlgItemTextW(hDlg, IDC_PAIR_CODE, L"----");
		InvalidateRect(GetDlgItem(hDlg, IDC_PAIR_QR), NULL, TRUE);
	}
}

static void DrawQR(const DRAWITEMSTRUCT * pDraw)
{
	HBRUSH hBlack = GetStockObject(BLACK_BRUSH);
	int nSize = min(pDraw->rcItem.right, pDraw->rcItem.bottom), nModule, nOffset, i, j;

	FillRect(pDraw->hDC, &pDraw->rcItem, fQR ? (HBRUSH)GetStockObject(WHITE_BRUSH) : Dark_Brush(COLOR_BTNFACE));
	if (!fQR)
		return;
	nModule = max(nSize / (qr.nSize + 2 * QR_BORDER), 1);
	nOffset = (nSize - nModule * qr.nSize) / 2;
	for (i = 0; i < qr.nSize; i++)
		for (j = 0; j < qr.nSize; j++)
			if (qr.bModule[i][j])
			{
				RECT rc = {nOffset + j * nModule, nOffset + i * nModule, nOffset + (j + 1) * nModule, nOffset + (i + 1) * nModule};

				FillRect(pDraw->hDC, &rc, hBlack);
			}
}

static void LayoutPair(HWND hDlg)
{
	const FONTS * pFonts = &fontsPair;
	int nMargin = Scale(pFonts, MARGIN), nGap = Scale(pFonts, 6), nLine = pFonts->nLine, nButton = nLine + Scale(pFonts, 11), nButtonWidth = Scale(pFonts, 96);
	int nWidth = Scale(pFonts, PAIR_WIDTH), nInner = nWidth - 2 * nMargin, nQR = Scale(pFonts, 300), nCode, nHeight, y = nMargin;
	RECT rc = {0};
	LOGFONTW lf;

	SendDlgItemMessageW(hDlg, IDC_PAIR_CODE, WM_SETFONT, (WPARAM)pFonts->hCode, FALSE);
	SendDlgItemMessageW(hDlg, IDC_PAIR_TIME, WM_SETFONT, (WPARAM)pFonts->hBold, FALSE);
	GetObjectW(pFonts->hCode, sizeof(lf), &lf);
	nCode = abs(lf.lfHeight) * 5 / 4;
	nHeight = GetTextHeight(hDlg, IDC_PAIR_TEXT, pFonts->hNormal, nInner);
	Place(hDlg, IDC_PAIR_TEXT, nMargin, y, nInner, nHeight);
	y += nHeight + nMargin;
	Place(hDlg, IDC_PAIR_QR, (nWidth - nQR) / 2, y, nQR, nQR);
	y += nQR + nMargin;
	Place(hDlg, IDC_PAIR_OR, nMargin, y, nInner, nLine);
	y += nLine + nGap / 2;
	Place(hDlg, IDC_PAIR_CODE, nMargin, y, nInner, nCode);
	y += nCode + nGap / 2;
	nHeight = GetTextHeight(hDlg, IDC_PAIR_ADDRESS, pFonts->hNormal, nInner);
	Place(hDlg, IDC_PAIR_ADDRESS, nMargin, y, nInner, nHeight);
	y += nHeight + nGap;
	Place(hDlg, IDC_PAIR_TIME, nMargin, y, nInner, nLine);
	y += nLine + nMargin;
	Place(hDlg, IDC_PAIR_NEW, nMargin, y, nButtonWidth, nButton);
	Place(hDlg, IDCANCEL, nWidth - nMargin - nButtonWidth, y, nButtonWidth, nButton);
	y += nButton + nMargin;
	rc.right = nWidth;
	rc.bottom = y;
	AdjustWindowRectExForDpi(&rc, GetWindowLongW(hDlg, GWL_STYLE), FALSE, GetWindowLongW(hDlg, GWL_EXSTYLE), pFonts->nDPI);
	Center(hDlg, hDlgMain, rc.right - rc.left, rc.bottom - rc.top);
}

static INT_PTR CALLBACK PairDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	switch (uMsg)
	{
	case WM_INITDIALOG:
		{
			char szAddress[MAX_ADDRESSES][ADDRESS_SIZE], szHost[ADDRESS_SIZE];
			WCHAR szText[ADDRESS_SIZE + 64];

			hDlgPair = hDlg;
			SetDialogDpiChangeBehavior(hDlg, DDC_DISABLE_ALL, DDC_DISABLE_ALL);
			SetDlgItemTextW(hDlg, IDC_PAIR_TEXT, L"Open the TSReader app on your phone or tablet, choose \"Add PC\" and point the camera at this code.");
			if (Settings_GetAddresses(GetPort(), szAddress, MAX_ADDRESSES) > 0)
			{
				lstrcpynA(szHost, szAddress[0], sizeof(szHost));
				if (strrchr(szHost, ':') != NULL)
					*strrchr(szHost, ':') = '\0';
				_snwprintf(szText, _countof(szText) - 1, L"Address %S, port %d", szHost, GetPort());
				szText[_countof(szText) - 1] = L'\0';
				SetDlgItemTextW(hDlg, IDC_PAIR_ADDRESS, szText);
			}
			MakeFonts(hDlg, &fontsPair);
			LayoutPair(hDlg);
			NewCode(hDlg);
			UpdatePair(hDlg);
			SetTimer(hDlg, TIMER_PAIR, 500, NULL);
		}
		return TRUE;
	case WM_TIMER:
		UpdatePair(hDlg);
		return TRUE;
	case WM_DRAWITEM:
		DrawQR((DRAWITEMSTRUCT *)lParam);
		return TRUE;
	case WM_DPICHANGED:
		MakeFonts(hDlg, &fontsPair);
		LayoutPair(hDlg);
		return TRUE;
	case WM_COMMAND:
		switch (LOWORD(wParam))
		{
		case IDC_PAIR_NEW:
			NewCode(hDlg);
			UpdatePair(hDlg);
			break;
		case IDOK:
		case IDCANCEL:
			DestroyWindow(hDlg);
			break;
		}
		return TRUE;
	case WM_DESTROY:
		KillTimer(hDlg, TIMER_PAIR);
		Pairing_Stop();
		fPairActive = fQR = FALSE;
		SecureZeroMemory(&qr, sizeof(qr));
		hDlgPair = NULL;
		FreeFonts(&fontsPair);
		if (hDlgMain != NULL)
			EnableWindow(hDlgMain, TRUE);
		return TRUE;
	}
	return FALSE;
}

// ---- main window

static void FormatTime(ULONGLONG ullTime, WCHAR * szText, int nSize)
{
	ULARGE_INTEGER uli;
	FILETIME ft;
	SYSTEMTIME stUTC, st;
	WCHAR szDate[64], szTime[64];

	szText[0] = L'\0';
	if (ullTime == 0)
		return;
	uli.QuadPart = (ullTime + 11644473600ui64) * 10000000;
	ft.dwLowDateTime = uli.LowPart;
	ft.dwHighDateTime = uli.HighPart;
	if (!FileTimeToSystemTime(&ft, &stUTC) || !SystemTimeToTzSpecificLocalTime(NULL, &stUTC, &st))
		return;
	GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &st, NULL, szDate, 64, NULL);
	GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &st, NULL, szTime, 64);
	_snwprintf(szText, nSize - 1, L"%s %s", szDate, szTime);
	szText[nSize - 1] = L'\0';
}

static int GetSelected(HWND hDlg)
{
	int nSelected = ListView_GetNextItem(GetDlgItem(hDlg, IDC_DEVICES), -1, LVNI_SELECTED);

	return nSelected >= 0 && nSelected < nDevicesShown ? nSelected : -1;
}

static void SetItem(HWND hList, int nItem, int nColumn, const WCHAR * szText)
{
	WCHAR szOld[256];

	// Only what is different, so that nothing flickers
	ListView_GetItemText(hList, nItem, nColumn, szOld, 256);
	if (wcscmp(szOld, szText) != 0)
		ListView_SetItemText(hList, nItem, nColumn, (WCHAR *)szText);
}

static void RefreshDevices(HWND hDlg)
{
	HWND hList = GetDlgItem(hDlg, IDC_DEVICES);
	DEVICE * pNew = malloc(MAX_DEVICES * sizeof(DEVICE));
	int nNew, i;

	if (pNew == NULL)
		return;
	nNew = Devices_GetList(pNew, MAX_DEVICES);
	fRefreshing = TRUE;
	for (i = 0; i < nNew && i < nDevicesShown && strcmp(pNew[i].szID, deviceShown[i].szID) == 0; i++)
		;
	if (i < nNew || i < nDevicesShown)
	{
		// Other devices than before
		ListView_DeleteAllItems(hList);
		for (i = 0; i < nNew; i++)
		{
			LVITEMW item = {0};

			item.mask = LVIF_TEXT;
			item.iItem = i;
			item.pszText = L"";
			ListView_InsertItem(hList, &item);
		}
	}
	memcpy(deviceShown, pNew, nNew * sizeof(DEVICE));
	nDevicesShown = nNew;
	free(pNew);
	for (i = 0; i < nDevicesShown; i++)
	{
		const DEVICE * pDevice = &deviceShown[i];
		WCHAR szText[256];

		SetItem(hList, i, 0, pDevice->fAllowPositioner ? L"Yes" : L"No");
		if ((ListView_GetCheckState(hList, i) != 0) != (pDevice->fAllowPositioner != 0))
			ListView_SetCheckState(hList, i, pDevice->fAllowPositioner);
		FromUTF8(pDevice->szName, szText, 256);
		SetItem(hList, i, 1, szText);
		if (Server_IsConnected(pDevice->szID))
			lstrcpyW(szText, L"Connected");
		else
			FormatTime(pDevice->ullLastSeen, szText, 256);
		SetItem(hList, i, 2, szText);
		FromUTF8(pDevice->szLastAddress, szText, 256);
		SetItem(hList, i, 3, szText);
	}
	fRefreshing = FALSE;
	EnableWindow(GetDlgItem(hDlg, IDC_REMOVE), GetSelected(hDlg) >= 0);
}

static void SetText(HWND hDlg, int nID, const WCHAR * szText)
{
	WCHAR szOld[1024];

	GetDlgItemTextW(hDlg, nID, szOld, 1024);
	if (wcscmp(szOld, szText) != 0)
		SetDlgItemTextW(hDlg, nID, szText);
}

// Address of this PC and what has to be entered in the router
static void RefreshAddresses(HWND hDlg)
{
	char szAddress[MAX_ADDRESSES][ADDRESS_SIZE];
	WCHAR szText[1024] = {0}, szOld[1024];
	int nCount = Settings_GetLocalAddresses(szAddress, MAX_ADDRESSES), i;

	for (i = 0; i < nCount; i++)
		_snwprintf(szText + wcslen(szText), 64, i > 0 ? L", %S" : L"%S", szAddress[i]);
	SetText(hDlg, IDC_LOCAL, nCount > 0 ? szText : L"This PC isn't in a network.");
	_snwprintf(szText, 1023, L"At home nothing else is needed. To use the app away from home, open the settings of your router and forward the TCP port %d to this PC: "
		       L"address %S, port %d. Then enter here the address or DNS name under which your router can be reached from the Internet. "
			   L"Forward only this one port. The other ports of TSReader and Windows aren't protected.", GetPort(), nCount > 0 ? szAddress[0] : "of this PC", GetPort());
	szText[1023] = L'\0';
	GetDlgItemTextW(hDlg, IDC_HELP_TEXT, szOld, 1024);
	if (wcscmp(szOld, szText) != 0)
	{
		SetDlgItemTextW(hDlg, IDC_HELP_TEXT, szText);
		LayoutMain(hDlg);
	}
}

static void UpdateTray(DWORD dwMessage)
{
	NOTIFYICONDATAW data = {sizeof(data)};
	WCHAR szState[256];
	BOOL fGood, fBad;

	if (options.fOffScreen)
		return;
	GetStateText(szState, _countof(szState), &fGood, &fBad);
	data.hWnd = hWndTray;
	data.uID = TRAY_ICON;
	data.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
	data.uCallbackMessage = WM_TRAY;
	data.hIcon = hIconSmall;
	_snwprintf(data.szTip, _countof(data.szTip) - 1, TITLE L"\n%s", szState);
	Shell_NotifyIconW(dwMessage, &data);
	if (dwMessage == NIM_ADD)
	{
		data.uVersion = NOTIFYICON_VERSION_4;
		Shell_NotifyIconW(NIM_SETVERSION, &data);
	}
}

static void Refresh()
{
	WCHAR szState[512];
	SERVERSTATE state;
	BOOL fGood, fBad;

	if (hDlgMain != NULL)
	{
		RefreshDevices(hDlgMain);
		GetStateText(szState, _countof(szState), &fGood, &fBad);
		SetText(hDlgMain, IDC_STATE, szState);
		Server_GetState(&state);
		EnableWindow(GetDlgItem(hDlgMain, IDC_PAIR), state.fListening);
		RefreshAddresses(hDlgMain);
	}
	if (hDlgPair != NULL)
		UpdatePair(hDlgPair);
	UpdateTray(NIM_MODIFY);
}

static void ShowProblem(HWND hDlg, int nControl, const WCHAR * szTitle, const WCHAR * szText)
{
	EDITBALLOONTIP tip = {sizeof(tip), szTitle, szText, TTI_WARNING};

	if (!options.fOffScreen)
	{
		SetFocus(GetDlgItem(hDlg, nControl));
		SendDlgItemMessageW(hDlg, nControl, EM_SHOWBALLOONTIP, 0, (LPARAM)&tip);
	}
}

// Port and external address from the window. FALSE if something isn't valid
static BOOL Apply(HWND hDlg)
{
	SETTINGS newSettings = settings;
	WCHAR szWide[256];
	char * pStart;
	BOOL fOK, fRestart;
	int nPort = GetDlgItemInt(hDlg, IDC_PORT, &fOK, FALSE);

	if (!fOK || nPort < 1 || nPort > 65535)
	{
		ShowProblem(hDlg, IDC_PORT, L"Port", L"Enter a number from 1 to 65535. 14390 is a good choice.");
		return FALSE;
	}
	GetDlgItemTextW(hDlg, IDC_EXTERNAL, szWide, 256);
	if (!ToUTF8(szWide, newSettings.szExternalAddress, sizeof(newSettings.szExternalAddress)))
		return FALSE;
	pStart = newSettings.szExternalAddress + strspn(newSettings.szExternalAddress, " ");
	memmove(newSettings.szExternalAddress, pStart, strlen(pStart) + 1);
	while (newSettings.szExternalAddress[0] && newSettings.szExternalAddress[strlen(newSettings.szExternalAddress) - 1] == ' ')
		newSettings.szExternalAddress[strlen(newSettings.szExternalAddress) - 1] = '\0';
	if (!Settings_IsAddressValid(newSettings.szExternalAddress))
	{
		ShowProblem(hDlg, IDC_EXTERNAL, L"Address on the Internet", L"Enter only the address or name, for example home.example.org. If the router uses another port, add it: home.example.org:24390");
		return FALSE;
	}
	newSettings.nPort = nPort;
	fRestart = nPort != settings.nPort && options.nPort == 0;
	settings = newSettings;
	Settings_Save(&settings);
	EnableWindow(GetDlgItem(hDlg, IDC_APPLY), FALSE);
	if (fRestart)
		UpdateServer(TRUE);
	else
		Window_Changed();
	return TRUE;
}

static void RemoveDevice(HWND hDlg)
{
	int nSelected = GetSelected(hDlg);
	WCHAR szName[128], szText[256];
	char szID[DEVICE_ID_SIZE];

	if (nSelected < 0)
		return;
	lstrcpyA(szID, deviceShown[nSelected].szID);
	FromUTF8(deviceShown[nSelected].szName, szName, 128);
	_snwprintf(szText, 255, L"Remove \"%s\"?\n\nIt is disconnected at once and has to be paired again before it can be used.", szName);
	szText[255] = L'\0';
	if (!options.fOffScreen && MessageBoxW(hDlg, szText, TITLE, MB_ICONQUESTION | MB_YESNO | MB_DEFBUTTON2) != IDYES)
		return;
	Devices_Remove(szID);			// before the connections end, so that it can't log in again
	Server_Disconnect(szID);
	Refresh();
}

static void CloseMain(HWND hDlg)
{
	if (IsWindowEnabled(GetDlgItem(hDlg, IDC_APPLY)) && !Apply(hDlg))
		return;
	if (hDlgPair != NULL)
		DestroyWindow(hDlgPair);
	if (!settings.fEnabled)
	{
		DestroyWindow(hWndTray);	// there is nothing to do in the background
		return;
	}
	ShowWindow(hDlg, SW_HIDE);
	KillTimer(hDlg, TIMER_REFRESH);
}

static void InitMain(HWND hDlg)
{
	static const WCHAR * const szColumns[] = {L"May move the dish", L"Name", L"Last seen", L"Address"};
	static const int nOrder[] = {1, 2, 3, 0};
	HWND hList = GetDlgItem(hDlg, IDC_DEVICES);
	WCHAR szText[256];
	POINT size;
	int i;

	SetDialogDpiChangeBehavior(hDlg, DDC_DISABLE_ALL, DDC_DISABLE_ALL);
	SendMessageW(hDlg, WM_SETICON, ICON_BIG, (LPARAM)hIconLarge);
	SendMessageW(hDlg, WM_SETICON, ICON_SMALL, (LPARAM)hIconSmall);
	fRefreshing = TRUE;
	// The check box belongs to the first column, which is shown as the last one
	ListView_SetExtendedListViewStyle(hList, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
	for (i = 0; i < _countof(szColumns); i++)
	{
		LVCOLUMNW column = {0};

		column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
		column.pszText = (WCHAR *)szColumns[i];
		column.cx = 100;
		column.iSubItem = i;
		ListView_InsertColumn(hList, i, &column);
	}
	ListView_SetColumnOrderArray(hList, _countof(nOrder), nOrder);
	CheckDlgButton(hDlg, IDC_ENABLE, settings.fEnabled);
	CheckDlgButton(hDlg, IDC_AUTOSTART, Settings_GetAutostart());
	SendDlgItemMessageW(hDlg, IDC_PORT, EM_LIMITTEXT, 5, 0);
	SendDlgItemMessageW(hDlg, IDC_EXTERNAL, EM_LIMITTEXT, 200, 0);
	SendDlgItemMessageW(hDlg, IDC_EXTERNAL, EM_SETCUEBANNER, TRUE, (LPARAM)L"optional, for example home.example.org");
	SetDlgItemInt(hDlg, IDC_PORT, GetPort(), FALSE);
	EnableWindow(GetDlgItem(hDlg, IDC_PORT), options.nPort == 0);
	FromUTF8(settings.szExternalAddress, szText, 256);
	SetDlgItemTextW(hDlg, IDC_EXTERNAL, szText);
	fRefreshing = FALSE;
	MakeFonts(hDlg, &fontsMain);
	SendDlgItemMessageW(hDlg, IDC_ENABLE, WM_SETFONT, (WPARAM)fontsMain.hBold, FALSE);
	GetMinimum(hDlg, &size);
	Center(hDlg, NULL, size.x + Scale(&fontsMain, 60), size.y + Scale(&fontsMain, 40));
}

static INT_PTR CALLBACK MainDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	switch (uMsg)
	{
	case WM_INITDIALOG:
		InitMain(hDlg);
		return TRUE;
	case WM_SIZE:
		if (wParam != SIZE_MINIMIZED && fontsMain.nDPI != 0)
			LayoutMain(hDlg);
		return TRUE;
	case WM_GETMINMAXINFO:
		if (fontsMain.nDPI != 0)
			GetMinimum(hDlg, &((MINMAXINFO *)lParam)->ptMinTrackSize);
		return TRUE;
	case WM_DPICHANGED:
		{
			const RECT * pRect = (const RECT *)lParam;

			MakeFonts(hDlg, &fontsMain);
			SendDlgItemMessageW(hDlg, IDC_ENABLE, WM_SETFONT, (WPARAM)fontsMain.hBold, FALSE);
			SetWindowPos(hDlg, NULL, pRect->left, pRect->top, pRect->right - pRect->left, pRect->bottom - pRect->top, SWP_NOZORDER | SWP_NOACTIVATE);
			LayoutMain(hDlg);
		}
		return TRUE;
	case WM_TIMER:
		Dark_Refresh();					// it's an option of TSReader
		Refresh();
		return TRUE;
	case WM_CTLCOLORSTATIC:
		if ((HWND)lParam == GetDlgItem(hDlg, IDC_STATE))
		{
			WCHAR szState[512];
			BOOL fGood, fBad;

			GetStateText(szState, _countof(szState), &fGood, &fBad);
			if (fGood || fBad)
			{
				SetTextColor((HDC)wParam, Dark_Text(fGood ? COLOR_GOOD : COLOR_BAD));
				SetBkMode((HDC)wParam, TRANSPARENT);
				return (INT_PTR)Dark_Brush(COLOR_BTNFACE);
			}
		}
		return FALSE;
	case WM_NOTIFY:
		if (((NMHDR *)lParam)->idFrom == IDC_DEVICES && ((NMHDR *)lParam)->code == LVN_ITEMCHANGED && !fRefreshing)
		{
			const NMLISTVIEW * p = (const NMLISTVIEW *)lParam;

			if ((p->uNewState ^ p->uOldState) & LVIS_STATEIMAGEMASK && p->iItem >= 0 && p->iItem < nDevicesShown)
			{
				Devices_SetPositioner(deviceShown[p->iItem].szID, (p->uNewState & LVIS_STATEIMAGEMASK) == INDEXTOSTATEIMAGEMASK(2));
				Window_Changed();
			}
			EnableWindow(GetDlgItem(hDlg, IDC_REMOVE), GetSelected(hDlg) >= 0);
		}
		return TRUE;
	case WM_COMMAND:
		switch (LOWORD(wParam))
		{
		case IDC_ENABLE:
			// The port that is in the window counts, also if "Apply" wasn't clicked
			if (IsWindowEnabled(GetDlgItem(hDlg, IDC_APPLY)) && !Apply(hDlg))
			{
				CheckDlgButton(hDlg, IDC_ENABLE, settings.fEnabled);
				break;
			}
			settings.fEnabled = IsDlgButtonChecked(hDlg, IDC_ENABLE) == BST_CHECKED;
			fPaused = FALSE;
			Settings_Save(&settings);
			UpdateServer(FALSE);
			break;
		case IDC_PORT:
		case IDC_EXTERNAL:
			if (HIWORD(wParam) == EN_CHANGE && !fRefreshing)
				EnableWindow(GetDlgItem(hDlg, IDC_APPLY), TRUE);
			break;
		case IDC_APPLY:
			Apply(hDlg);
			break;
		case IDC_AUTOSTART:
			Settings_SetAutostart(IsDlgButtonChecked(hDlg, IDC_AUTOSTART) == BST_CHECKED);
			CheckDlgButton(hDlg, IDC_AUTOSTART, Settings_GetAutostart());		// what really is in the registry
			break;
		case IDC_PAIR:
			if (hDlgPair == NULL)
			{
				CreateDialogParamW(hInstance, MAKEINTRESOURCEW(IDD_PAIR), hDlg, PairDlgProc, 0);
				if (hDlgPair != NULL)
				{
					EnableWindow(hDlg, FALSE);
					ShowDialog(hDlgPair);
				}
			}
			break;
		case IDC_REMOVE:
			RemoveDevice(hDlg);
			break;
		case IDOK:
		case IDCANCEL:
			CloseMain(hDlg);
			break;
		}
		return TRUE;
	case WM_DESTROY:
		KillTimer(hDlg, TIMER_REFRESH);
		return TRUE;
	}
	return FALSE;
}

void Window_Show()
{
	if (hDlgMain == NULL)
		return;
	Dark_Refresh();
	Refresh();
	SetTimer(hDlgMain, TIMER_REFRESH, 3000, NULL);
	ShowDialog(hDlgMain);
	if (hDlgPair != NULL)
		ShowDialog(hDlgPair);
}

// ---- tray

static void ShowMenu(int x, int y)
{
	HMENU hMenu = LoadMenuW(hInstance, MAKEINTRESOURCEW(IDM_TRAY));
	HMENU hPopup = GetSubMenu(hMenu, 0);

	Dark_Refresh();
	SetMenuDefaultItem(hPopup, ID_TRAY_OPEN, FALSE);
	ModifyMenuW(hPopup, ID_TRAY_PAUSE, MF_BYCOMMAND | (settings.fEnabled ? 0 : MF_GRAYED), ID_TRAY_PAUSE, fPaused ? L"&Resume" : L"&Pause");
	SetForegroundWindow(hWndTray);		// otherwise the menu stays when somebody clicks beside it
	TrackPopupMenu(hPopup, TPM_RIGHTBUTTON, x, y, 0, hWndTray, NULL);
	PostMessageW(hWndTray, WM_NULL, 0, 0);
	DestroyMenu(hMenu);
}

static LRESULT CALLBACK TrayWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	static BOOL fChanging;

	if (uMsg == uShowMessage && uMsg != 0)
	{
		Window_Show();
		return 0;
	}
	if (uMsg == uTaskbarCreated && uMsg != 0)
	{
		UpdateTray(NIM_ADD);			// Explorer was restarted
		return 0;
	}
	switch (uMsg)
	{
	case WM_TRAY:
		switch (LOWORD(lParam))
		{
		case NIN_SELECT:
		case NIN_KEYSELECT:
			Window_Show();
			break;
		case WM_CONTEXTMENU:
			ShowMenu(GET_X_LPARAM(wParam), GET_Y_LPARAM(wParam));
			break;
		}
		return 0;
	case WM_CHANGED:
		if (!fChanging)
		{
			fChanging = TRUE;
			Refresh();
			fChanging = FALSE;
		}
		return 0;
	case WM_COMMAND:
		switch (LOWORD(wParam))
		{
		case ID_TRAY_OPEN:
			Window_Show();
			break;
		case ID_TRAY_PAUSE:
			fPaused = !fPaused;
			UpdateServer(FALSE);
			break;
		case ID_TRAY_EXIT:
			DestroyWindow(hWnd);
			break;
		}
		return 0;
	case WM_TIMER:
		if (wParam == TIMER_RETRY)
			UpdateServer(FALSE);		// nobody may be there to do something about it
		return 0;
	case WM_ENDSESSION:
		if (wParam)
			Server_Stop();
		if (wParam && (lParam & ENDSESSION_CLOSEAPP))
			DestroyWindow(hWnd);		// the installer wants to replace this program, Windows goes on
		return 0;
	case WM_DESTROY:
		{
			NOTIFYICONDATAW data = {sizeof(data)};

			data.hWnd = hWnd;
			data.uID = TRAY_ICON;
			if (!options.fOffScreen)
				Shell_NotifyIconW(NIM_DELETE, &data);
			hWndTray = NULL;
			PostQuitMessage(0);
		}
		return 0;
	}
	return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

void Window_Changed()
{
	HWND hWnd = hWndTray;

	if (hWnd != NULL)
		PostMessageW(hWnd, WM_CHANGED, 0, 0);
}

BOOL Window_IsMessage(MSG * pMessage)
{
	return (hDlgPair != NULL && IsDialogMessageW(hDlgPair, pMessage)) || (hDlgMain != NULL && IsDialogMessageW(hDlgMain, pMessage));
}

BOOL Window_Create(HINSTANCE hNewInstance)
{
	WNDCLASSEXW wc = {sizeof(wc)};

	hInstance = hNewInstance;
	Settings_Load(&settings);
	if (options.fTray && !settings.fEnabled)
		return FALSE;					// started with Windows, but there is nothing to do
	LoadIconMetric(hInstance, MAKEINTRESOURCEW(IDI_REMOTE), LIM_LARGE, &hIconLarge);
	LoadIconMetric(hInstance, MAKEINTRESOURCEW(IDI_REMOTE), LIM_SMALL, &hIconSmall);
	Dark_Start();
	uTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
	wc.lpfnWndProc = TrayWndProc;
	wc.hInstance = hInstance;
	wc.hIcon = hIconLarge;
	wc.lpszClassName = szWindowClass;
	if (!RegisterClassExW(&wc))
		return FALSE;
	hWndTray = CreateWindowExW(0, szWindowClass, TITLE, WS_POPUP, 0, 0, 0, 0, NULL, NULL, hInstance, NULL);
	if (hWndTray == NULL)
		return FALSE;
	UpdateTray(NIM_ADD);
	hDlgMain = CreateDialogParamW(hInstance, MAKEINTRESOURCEW(IDD_MAIN), NULL, MainDlgProc, 0);
	if (hDlgMain == NULL)
		return FALSE;
	UpdateServer(FALSE);
	Refresh();
	if (!options.fTray)
		Window_Show();
	return TRUE;
}

void Window_Destroy()
{
	if (hDlgPair != NULL)
		DestroyWindow(hDlgPair);
	if (hDlgMain != NULL)
		DestroyWindow(hDlgMain);
	hDlgMain = NULL;
	FreeFonts(&fontsMain);
}
