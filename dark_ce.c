// dark_ce.c - dark mode
//
// Windows has dark versions of the scroll bars, push buttons, lists and menus, but a program only gets them on request, and there
// are none for dialogs, check boxes, group boxes, the menu bar and the status bar. So every window of the program gets a procedure in
// front of its own one, which answers the questions for colors and paints the rest. A hook does that when a window is created: this
// way all dialogs have it, also the ones of the source modules and the message boxes. Without dark mode nothing of this is installed
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <commctrl.h>
#include <uxtheme.h>
#include <vssym32.h>
#include "dark_ce.h"

// One setting for all profiles: the profile browser comes before one is loaded
#define DARK_KEY "Software\\TSReaderPro"
#define DARK_VALUE "DarkMode"
#define SUBCLASS_ID 0x4441524B

#define COLOR_BACK RGB(32, 32, 32)			// dialogs
#define COLOR_FIELD RGB(43, 43, 43)			// lists and edit fields
#define COLOR_BAR RGB(45, 45, 45)			// menu and status bar
#define COLOR_HOT RGB(65, 65, 65)
#define COLOR_LINE RGB(90, 90, 90)
#define COLOR_FRONT RGB(230, 230, 230)
#define COLOR_GRAY RGB(140, 140, 140)

// What Windows sends to a window for its menu bar. Not documented, but unchanged since Windows Vista
#define WM_UAHDRAWMENU 0x0091
#define WM_UAHDRAWMENUITEM 0x0092
typedef struct { HMENU hMenu; HDC hDC; DWORD dwFlags; } UAHMENU;
typedef struct { DRAWITEMSTRUCT dis; UAHMENU um; int iPosition; } UAHDRAWMENUITEM;	// more follows

static BOOL fOn;
static DWORD dwHookSlot = TLS_OUT_OF_INDEXES;
static HBRUSH hBack, hField, hBar, hHot, hLine;
static int (WINAPI * SetPreferredAppMode)(int);
static BOOL (WINAPI * AllowDarkModeForWindow)(HWND, BOOL);
static void (WINAPI * FlushMenuThemes)();
static HRESULT (WINAPI * SetAttribute)(HWND, DWORD, LPCVOID, DWORD);

static LRESULT CALLBACK DarkProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam, UINT_PTR nID, DWORD_PTR dwKind);
#define WM_DARK_IMAGES (WM_APP + 0x3D44)	// to DarkProc of a tree: the mode has changed

enum { KIND_NONE, KIND_WINDOW, KIND_BUTTON, KIND_EDIT, KIND_LISTBOX, KIND_COMBO, KIND_LISTVIEW, KIND_HEADER, KIND_TREE, KIND_STATUS, KIND_TOOLBAR, KIND_REBAR, KIND_PROGRESS, KIND_TOOLTIP, KIND_STATIC, KIND_SCROLLBAR };

COLORREF Dark_Color(int nIndex)
{
	if (!fOn)
		return GetSysColor(nIndex);
	switch (nIndex)
	{
	case COLOR_WINDOW:
		return COLOR_FIELD;
	case COLOR_WINDOWTEXT:
	case COLOR_BTNTEXT:
	case COLOR_MENUTEXT:
		return COLOR_FRONT;
	case COLOR_GRAYTEXT:
		return COLOR_GRAY;
	}
	return COLOR_BACK;
}

COLORREF Dark_Text(COLORREF color)
{
	int r = GetRValue(color), g = GetGValue(color), b = GetBValue(color);

	if (fOn)
		while (r * 30 + g * 59 + b * 11 < 130 * 100)
			r += (255 - r) / 4, g += (255 - g) / 4, b += (255 - b) / 4;
	return RGB(r, g, b);
}

HBRUSH Dark_Brush(int nIndex)
{
	return !fOn ? GetSysColorBrush(nIndex) : nIndex == COLOR_WINDOW ? hField : hBack;
}

BOOL Dark_IsOn()
{
	return fOn;
}

static int KindOf(HWND hWnd)
{
	static struct { char * szClass; int nKind; } kinds[] = {{"#32770", KIND_WINDOW}, {"Button", KIND_BUTTON}, {"Edit", KIND_EDIT}, {"ListBox", KIND_LISTBOX},
		{"ComboLBox", KIND_LISTBOX}, {"ComboBox", KIND_COMBO}, {WC_LISTVIEWA, KIND_LISTVIEW}, {WC_HEADERA, KIND_HEADER}, {WC_TREEVIEWA, KIND_TREE},
		{STATUSCLASSNAMEA, KIND_STATUS}, {TOOLBARCLASSNAMEA, KIND_TOOLBAR}, {REBARCLASSNAMEA, KIND_REBAR}, {PROGRESS_CLASSA, KIND_PROGRESS},
		{TOOLTIPS_CLASSA, KIND_TOOLTIP}, {"Static", KIND_STATIC}, {"ScrollBar", KIND_SCROLLBAR}};
	char szClass[64] = "";
	int i;

	GetClassNameA(hWnd, szClass, sizeof(szClass));
	for (i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++)
		if (lstrcmpiA(szClass, kinds[i].szClass) == 0)
			return kinds[i].nKind;
	// The program's own windows: only the ones with a title bar. The others paint everything themselves
	return (GetWindowLongPtr(hWnd, GWLP_HINSTANCE) == (LONG_PTR)GetModuleHandle(NULL) && (GetWindowLong(hWnd, GWL_STYLE) & WS_CHILD) == 0) ? KIND_WINDOW : KIND_NONE;
}

static int ButtonType(HWND hWnd)
{
	DWORD dwStyle = GetWindowLong(hWnd, GWL_STYLE);

	return dwStyle & BS_PUSHLIKE ? BS_PUSHBUTTON : dwStyle & BS_TYPEMASK;
}

static BOOL IsCheckBox(int nType)
{
	return nType == BS_CHECKBOX || nType == BS_AUTOCHECKBOX || nType == BS_3STATE || nType == BS_AUTO3STATE;
}

static BOOL IsRadioButton(int nType)
{
	return nType == BS_RADIOBUTTON || nType == BS_AUTORADIOBUTTON;
}

static void SetTitleBar(HWND hWnd)
{
	BOOL f = fOn;

	if ((GetWindowLong(hWnd, GWL_STYLE) & WS_CHILD) == 0 && SetAttribute != NULL && FAILED(SetAttribute(hWnd, 20, &f, sizeof(f))))
		SetAttribute(hWnd, 19, &f, sizeof(f));	// before Windows 10 2004
}

// The icons of the tree are inverted onto a white background in part, and look wrong on a dark one. The copy has them as they look on
// white. A place that changes with the background as it is belongs to the background
static HIMAGELIST CopyImages(HIMAGELIST hImages)
{
	int i, n, x, y, cx, cy, nCount = ImageList_GetImageCount(hImages);
	HIMAGELIST hCopy;
	HDC hScreen = GetDC(NULL), hDC = CreateCompatibleDC(hScreen);
	BITMAPINFO bmi = {0};
	HBITMAP hBitmap[2];
	DWORD * dwBits[2] = {NULL, NULL};

	ImageList_SetBkColor(hImages, CLR_NONE);	// the tree has mixed its own color into the images
	ImageList_GetIconSize(hImages, &cx, &cy);
	hCopy = ImageList_Create(cx, cy, ILC_COLOR32, nCount, 1);
	bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
	bmi.bmiHeader.biWidth = cx;
	bmi.bmiHeader.biHeight = -cy;
	bmi.bmiHeader.biPlanes = 1;
	bmi.bmiHeader.biBitCount = 32;
	for (n = 0; n < 2; n++)
		hBitmap[n] = CreateDIBSection(NULL, &bmi, DIB_RGB_COLORS, &dwBits[n], NULL, 0);
	for (i = 0; i < nCount && dwBits[0] != NULL && dwBits[1] != NULL; i++)
	{
		HBITMAP hOld;

		for (n = 0; n < 2; n++)
		{
			hOld = SelectObject(hDC, hBitmap[n]);
			PatBlt(hDC, 0, 0, cx, cy, n ? BLACKNESS : WHITENESS);
			ImageList_Draw(hImages, i, hDC, 0, 0, ILD_TRANSPARENT);
			SelectObject(hDC, hOld);
		}
		GdiFlush();
		for (y = 0; y < cy; y++)
			for (x = 0; x < cx; x++)
			{
				DWORD dwOnWhite = dwBits[0][y * cx + x] & 0xFFFFFF;

				dwBits[0][y * cx + x] = (dwOnWhite == 0xFFFFFF && (dwBits[1][y * cx + x] & 0xFFFFFF) == 0) ? 0 : dwOnWhite | 0xFF000000;
			}
		ImageList_Add(hCopy, hBitmap[0], NULL);
	}
	for (n = 0; n < 2; n++)
		DeleteObject(hBitmap[n]);
	DeleteDC(hDC);
	ReleaseDC(NULL, hScreen);
	return hCopy;
}

#define PROP_ORIGINAL "TSReaderDarkImages"	// the images that the program has set, while the copy is shown

// Not from inside of the procedure for TVM_SETIMAGELIST: this sends one itself
static void ChangeImages(HWND hWnd, HIMAGELIST hOriginal, BOOL f)
{
	HIMAGELIST hCopy = GetPropA(hWnd, PROP_ORIGINAL) != NULL ? (HIMAGELIST)DefSubclassProc(hWnd, TVM_GETIMAGELIST, TVSIL_NORMAL, 0) : NULL;

	RemovePropA(hWnd, PROP_ORIGINAL);
	if (f && hOriginal != NULL)
		SetPropA(hWnd, PROP_ORIGINAL, hOriginal);
	DefSubclassProc(hWnd, TVM_SETIMAGELIST, TVSIL_NORMAL, (LPARAM)(f && hOriginal != NULL ? CopyImages(hOriginal) : hOriginal));
	if (hCopy != NULL)
		ImageList_Destroy(hCopy);
}

// The settings that a control keeps, or back to the ones of Windows
static void Apply(HWND hWnd, int nKind)
{
	WCHAR * szTheme = L"DarkMode_Explorer";

	if (AllowDarkModeForWindow != NULL)
		AllowDarkModeForWindow(hWnd, fOn);
	switch (nKind)
	{
	case KIND_WINDOW:
		SetTitleBar(hWnd);
		return;
	case KIND_COMBO:
		szTheme = L"DarkMode_CFD";
		break;
	case KIND_EDIT:
		if ((GetWindowLong(hWnd, GWL_STYLE) & (WS_VSCROLL | WS_HSCROLL)) == 0)
			szTheme = L"DarkMode_CFD";
		break;
	case KIND_HEADER:
		szTheme = L"DarkMode_ItemsView";
		break;
	case KIND_LISTVIEW:
		SendMessage(hWnd, LVM_SETBKCOLOR, 0, fOn ? COLOR_FIELD : GetSysColor(COLOR_WINDOW));
		SendMessage(hWnd, LVM_SETTEXTBKCOLOR, 0, fOn ? COLOR_FIELD : GetSysColor(COLOR_WINDOW));
		SendMessage(hWnd, LVM_SETTEXTCOLOR, 0, !fOn ? GetSysColor(COLOR_WINDOWTEXT) : IsWindowEnabled(hWnd) ? COLOR_FRONT : COLOR_GRAY);
		break;
	case KIND_TREE:
		SendMessage(hWnd, TVM_SETBKCOLOR, 0, fOn ? COLOR_FIELD : -1);
		SendMessage(hWnd, TVM_SETTEXTCOLOR, 0, fOn ? COLOR_FRONT : -1);
		SendMessage(hWnd, WM_DARK_IMAGES, 0, 0);
		break;
	case KIND_PROGRESS:
		SetWindowTheme(hWnd, fOn ? L"" : NULL, fOn ? L"" : NULL);
		SendMessage(hWnd, PBM_SETBKCOLOR, 0, fOn ? COLOR_FIELD : CLR_DEFAULT);
		SendMessage(hWnd, PBM_SETBARCOLOR, 0, fOn ? RGB(38, 160, 218) : CLR_DEFAULT);
		return;
	case KIND_REBAR:
		{
			REBARBANDINFO band = {sizeof(band), RBBIM_COLORS};
			int i;

			band.clrFore = Dark_Color(COLOR_BTNTEXT);
			band.clrBack = Dark_Color(COLOR_BTNFACE);
			for (i = (int)SendMessage(hWnd, RB_GETBANDCOUNT, 0, 0) - 1; i >= 0; i--)
				SendMessage(hWnd, RB_SETBANDINFO, i, (LPARAM)&band);
		}
		return;
	case KIND_STATUS:
	case KIND_STATIC:
		return;
	}
	SetWindowTheme(hWnd, fOn ? szTheme : NULL, NULL);
}

static void Attach(HWND hWnd)
{
	DWORD_PTR dwOld;
	int nKind = KindOf(hWnd);

	if (nKind != KIND_NONE && !GetWindowSubclass(hWnd, DarkProc, SUBCLASS_ID, &dwOld))
		SetWindowSubclass(hWnd, DarkProc, SUBCLASS_ID, nKind);
}

static LRESULT CALLBACK HookProc(int nCode, WPARAM wParam, LPARAM lParam)
{
	if (nCode == HCBT_CREATEWND && fOn)
		Attach((HWND)wParam);
	return CallNextHookEx(NULL, nCode, wParam, lParam);
}

static void FillLine(HDC hDC, int nLeft, int nTop, int nRight, int nBottom, HBRUSH hBrush)
{
	RECT rc;

	SetRect(&rc, nLeft, nTop, nRight, nBottom);
	FillRect(hDC, &rc, hBrush);
}

static void PaintMenuBar(HWND hWnd, HDC hDC)
{
	MENUBARINFO info = {sizeof(info)};
	RECT rcWindow;

	if (!GetMenuBarInfo(hWnd, OBJID_MENU, 0, &info))
		return;
	GetWindowRect(hWnd, &rcWindow);
	OffsetRect(&info.rcBar, -rcWindow.left, -rcWindow.top);
	FillRect(hDC, &info.rcBar, hBar);
}

static void DrawMenuBarItem(UAHDRAWMENUITEM * p)
{
	WCHAR szText[256] = L"";
	MENUITEMINFOW info = {sizeof(info), MIIM_STRING};
	UINT uState = p->dis.itemState;

	info.dwTypeData = szText;
	info.cch = sizeof(szText) / sizeof(szText[0]) - 1;
	GetMenuItemInfoW(p->um.hMenu, p->iPosition, TRUE, &info);
	FillRect(p->um.hDC, &p->dis.rcItem, uState & (ODS_HOTLIGHT | ODS_SELECTED) ? hHot : hBar);
	SetBkMode(p->um.hDC, TRANSPARENT);
	SetTextColor(p->um.hDC, uState & (ODS_GRAYED | ODS_DISABLED | ODS_INACTIVE) ? COLOR_GRAY : COLOR_FRONT);
	DrawTextW(p->um.hDC, szText, -1, &p->dis.rcItem, DT_CENTER | DT_VCENTER | DT_SINGLELINE | (uState & ODS_NOACCEL ? DT_HIDEPREFIX : 0));
}

// Windows draws a bright line between the menu bar and the window
static void DrawLineBelowMenu(HWND hWnd)
{
	RECT rc, rcWindow;
	HDC hDC;

	if (GetMenu(hWnd) == NULL || (GetWindowLong(hWnd, GWL_STYLE) & WS_CHILD))
		return;
	GetClientRect(hWnd, &rc);
	MapWindowPoints(hWnd, NULL, (POINT *)&rc, 2);
	GetWindowRect(hWnd, &rcWindow);
	OffsetRect(&rc, -rcWindow.left, -rcWindow.top);
	rc.bottom = rc.top;
	rc.top--;
	hDC = GetWindowDC(hWnd);
	FillRect(hDC, &rc, hBar);
	ReleaseDC(hWnd, hDC);
}

// The dark push button is right as it is, but the text of check boxes and radio buttons stays black
static LRESULT DrawCheckBox(NMCUSTOMDRAW * p)
{
	HWND hWnd = p->hdr.hwndFrom;
	DWORD dwStyle = GetWindowLong(hWnd, GWL_STYLE);
	int nType = ButtonType(hWnd), nState, nPart, nCheck, nText;
	RECT rc, rcBox, rcText;
	WCHAR szText[512];
	SIZE size = {13, 13};
	HTHEME hTheme;
	HFONT hFont, hOld;
	UINT uFormat;
	BOOL fRight = (dwStyle & BS_LEFTTEXT) != 0;

	if (!IsCheckBox(nType) && !IsRadioButton(nType))
		return CDRF_DODEFAULT;
	if (p->dwDrawStage != CDDS_PREPAINT)
		return CDRF_DODEFAULT;
	hTheme = OpenThemeData(hWnd, L"Button");	// the dark one, as it was set for this window
	if (hTheme == NULL)
		return CDRF_DODEFAULT;
	GetClientRect(hWnd, &rc);
	FillRect(p->hdc, &rc, hBack);

	nCheck = (int)SendMessage(hWnd, BM_GETCHECK, 0, 0);
	nPart = IsCheckBox(nType) ? BP_CHECKBOX : BP_RADIOBUTTON;
	nState = dwStyle & WS_DISABLED ? 4 : p->uItemState & CDIS_SELECTED ? 3 : p->uItemState & CDIS_HOT ? 2 : 1;
	nState += nCheck == BST_CHECKED ? 4 : nCheck == BST_INDETERMINATE ? 8 : 0;
	GetThemePartSize(hTheme, p->hdc, nPart, nState, NULL, TS_DRAW, &size);
	hFont = (HFONT)SendMessage(hWnd, WM_GETFONT, 0, 0);
	hOld = SelectObject(p->hdc, hFont != NULL ? hFont : GetStockObject(SYSTEM_FONT));

	// One line stands in the middle, more of them begin where the style says
	rcBox = rcText = rc;
	if (fRight)
		rcBox.left = rc.right - size.cx, rcText.right = rcBox.left - 3;
	else
		rcBox.right = rc.left + size.cx, rcText.left = rcBox.right + 3;
	uFormat = (dwStyle & BS_CENTER) == BS_RIGHT ? DT_RIGHT : (dwStyle & BS_CENTER) == BS_CENTER ? DT_CENTER : DT_LEFT;
	uFormat |= (dwStyle & BS_MULTILINE) ? DT_WORDBREAK : DT_SINGLELINE;
	if (SendMessage(hWnd, WM_QUERYUISTATE, 0, 0) & UISF_HIDEACCEL)
		uFormat |= DT_HIDEPREFIX;
	nText = GetWindowTextW(hWnd, szText, sizeof(szText) / sizeof(szText[0]));
	{
		RECT rcNeeded = rcText;
		int nHeight, nSpace;

		DrawTextW(p->hdc, szText, nText, &rcNeeded, uFormat | DT_CALCRECT);
		nHeight = rcNeeded.bottom - rcNeeded.top;
		nSpace = rc.bottom - rc.top - nHeight;
		if ((dwStyle & BS_VCENTER) == BS_TOP)
			nSpace = 0;
		else if ((dwStyle & BS_VCENTER) != BS_BOTTOM)
			nSpace /= 2;
		rcText.top += nSpace;
		rcText.bottom = rcText.top + nHeight;
		rcBox.top = (dwStyle & BS_VCENTER) == BS_TOP ? rcText.top : rc.top + (rc.bottom - rc.top - size.cy) / 2;
		rcBox.bottom = rcBox.top + size.cy;
	}
	DrawThemeBackground(hTheme, p->hdc, nPart, nState, &rcBox, NULL);
	CloseThemeData(hTheme);
	SetBkMode(p->hdc, TRANSPARENT);
	SetTextColor(p->hdc, dwStyle & WS_DISABLED ? COLOR_GRAY : COLOR_FRONT);
	DrawTextW(p->hdc, szText, nText, &rcText, uFormat);
	if ((p->uItemState & CDIS_FOCUS) && nText && (SendMessage(hWnd, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS) == 0)
	{
		SetBkColor(p->hdc, COLOR_BACK);
		DrawFocusRect(p->hdc, &rcText);
	}
	SelectObject(p->hdc, hOld);
	return CDRF_SKIPDEFAULT;
}

static void DrawGroupBox(HWND hWnd)
{
	PAINTSTRUCT ps;
	HDC hDC = BeginPaint(hWnd, &ps);
	HFONT hFont = (HFONT)SendMessage(hWnd, WM_GETFONT, 0, 0), hOld;
	WCHAR szText[256];
	SIZE size = {0};
	RECT rc, rcText;
	int nText = GetWindowTextW(hWnd, szText, sizeof(szText) / sizeof(szText[0]));

	hOld = SelectObject(hDC, hFont != NULL ? hFont : GetStockObject(SYSTEM_FONT));
	GetClientRect(hWnd, &rc);
	GetTextExtentPoint32W(hDC, nText ? szText : L"X", nText ? nText : 1, &size);
	rcText = rc;
	rcText.left += 9;
	rcText.right = min(rcText.left + size.cx, rc.right - 4);
	rcText.bottom = rcText.top + size.cy;
	rc.top += size.cy / 2;
	if (nText)
	{
		FillLine(hDC, rc.left, rc.top, rcText.left - 2, rc.top + 1, hLine);
		FillLine(hDC, rcText.right + 2, rc.top, rc.right, rc.top + 1, hLine);
		FillRect(hDC, &rcText, hBack);
		SetBkMode(hDC, TRANSPARENT);
		SetTextColor(hDC, IsWindowEnabled(hWnd) ? COLOR_FRONT : COLOR_GRAY);
		DrawTextW(hDC, szText, nText, &rcText, DT_SINGLELINE | (SendMessage(hWnd, WM_QUERYUISTATE, 0, 0) & UISF_HIDEACCEL ? DT_HIDEPREFIX : 0));
	}
	else
		FillLine(hDC, rc.left, rc.top, rc.right, rc.top + 1, hLine);
	FillLine(hDC, rc.left, rc.top, rc.left + 1, rc.bottom, hLine);
	FillLine(hDC, rc.right - 1, rc.top, rc.right, rc.bottom, hLine);
	FillLine(hDC, rc.left, rc.bottom - 1, rc.right, rc.bottom, hLine);
	SelectObject(hDC, hOld);
	EndPaint(hWnd, &ps);
}

static void DrawStatusBar(HWND hWnd)
{
	PAINTSTRUCT ps;
	RECT rc, rcPart;
	HDC hScreen = BeginPaint(hWnd, &ps), hDC;
	HBITMAP hBitmap, hOldBitmap;
	HFONT hFont = (HFONT)SendMessage(hWnd, WM_GETFONT, 0, 0), hOld;
	int i, nParts = (int)SendMessage(hWnd, SB_GETPARTS, 0, 0);

	GetClientRect(hWnd, &rc);
	hDC = CreateCompatibleDC(hScreen);
	hBitmap = CreateCompatibleBitmap(hScreen, max(rc.right, 1), max(rc.bottom, 1));
	hOldBitmap = SelectObject(hDC, hBitmap);
	hOld = SelectObject(hDC, hFont != NULL ? hFont : GetStockObject(DEFAULT_GUI_FONT));
	FillRect(hDC, &rc, hBar);
	SetBkMode(hDC, TRANSPARENT);
	SetTextColor(hDC, COLOR_FRONT);
	for (i = 0; i < nParts; i++)
	{
		DWORD dwLength = (DWORD)SendMessageW(hWnd, SB_GETTEXTLENGTHW, i, 0);

		HICON hIcon = (HICON)SendMessage(hWnd, SB_GETICON, i, 0);

		SendMessage(hWnd, SB_GETRECT, i, (LPARAM)&rcPart);
		if (i < nParts - 1)
			FillLine(hDC, rcPart.right, rcPart.top + 2, rcPart.right + 1, rcPart.bottom - 2, hLine);
		if (hIcon != NULL)
		{
			DrawIconEx(hDC, rcPart.left + 2, (rcPart.top + rcPart.bottom - GetSystemMetrics(SM_CYSMICON)) / 2, hIcon, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0, NULL, DI_NORMAL);
			rcPart.left += GetSystemMetrics(SM_CXSMICON) + 2;
		}
		if (HIWORD(dwLength) & SBT_OWNERDRAW)
		{
			DRAWITEMSTRUCT dis = {0};

			dis.CtlID = GetDlgCtrlID(hWnd);
			dis.itemID = i;
			dis.itemAction = ODA_DRAWENTIRE;
			dis.hwndItem = hWnd;
			dis.hDC = hDC;
			dis.rcItem = rcPart;
			dis.itemData = SendMessageW(hWnd, SB_GETTEXTW, i, 0);
			SendMessage(GetParent(hWnd), WM_DRAWITEM, dis.CtlID, (LPARAM)&dis);
		}
		else if (LOWORD(dwLength) > 0)
		{
			WCHAR * szText = LocalAlloc(LPTR, (LOWORD(dwLength) + 1) * sizeof(WCHAR));

			if (szText != NULL)
			{
				SendMessageW(hWnd, SB_GETTEXTW, i, (LPARAM)szText);
				rcPart.left += 3;
				DrawTextW(hDC, szText, -1, &rcPart, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
				LocalFree(szText);
			}
		}
	}
	BitBlt(hScreen, 0, 0, rc.right, rc.bottom, hDC, 0, 0, SRCCOPY);
	SelectObject(hDC, hOld);
	SelectObject(hDC, hOldBitmap);
	DeleteObject(hBitmap);
	DeleteDC(hDC);
	EndPaint(hWnd, &ps);
}

// Disabled text would get the bright shadow of the old look. FALSE: Windows can draw it
static BOOL DrawDisabledText(HWND hWnd)
{
	DWORD dwType = GetWindowLong(hWnd, GWL_STYLE) & SS_TYPEMASK;
	HFONT hFont = (HFONT)SendMessage(hWnd, WM_GETFONT, 0, 0), hOld;
	WCHAR szText[512];
	PAINTSTRUCT ps;
	RECT rc;
	HDC hDC;

	if (IsWindowEnabled(hWnd) || (dwType > SS_RIGHT && dwType != SS_LEFTNOWORDWRAP))
		return FALSE;
	GetWindowTextW(hWnd, szText, sizeof(szText) / sizeof(szText[0]));
	hDC = BeginPaint(hWnd, &ps);
	GetClientRect(hWnd, &rc);
	FillRect(hDC, &rc, hBack);
	hOld = SelectObject(hDC, hFont != NULL ? hFont : GetStockObject(SYSTEM_FONT));
	SetBkMode(hDC, TRANSPARENT);
	SetTextColor(hDC, COLOR_GRAY);
	DrawTextW(hDC, szText, -1, &rc, DT_EXPANDTABS | (dwType == SS_LEFTNOWORDWRAP ? 0 : DT_WORDBREAK) | (dwType == SS_CENTER ? DT_CENTER : dwType == SS_RIGHT ? DT_RIGHT : DT_LEFT));
	SelectObject(hDC, hOld);
	EndPaint(hWnd, &ps);
	return TRUE;
}

// The frame of lists and large edit fields is white in the dark theme
static void DrawFrame(HWND hWnd)
{
	RECT rc;
	HDC hDC;
	BOOL fSunken = (GetWindowLong(hWnd, GWL_EXSTYLE) & WS_EX_CLIENTEDGE) != 0;

	if (!fSunken && (GetWindowLong(hWnd, GWL_STYLE) & WS_BORDER) == 0)
		return;
	hDC = GetWindowDC(hWnd);
	GetWindowRect(hWnd, &rc);
	OffsetRect(&rc, -rc.left, -rc.top);
	FrameRect(hDC, &rc, hLine);
	if (fSunken)
	{
		InflateRect(&rc, -1, -1);
		FrameRect(hDC, &rc, hField);
	}
	ReleaseDC(hWnd, hDC);
}

// A message box paints a bright strip behind its buttons
static BOOL IsMessageBox(HWND hWnd)
{
	return GetWindowLongPtr(hWnd, GWLP_HINSTANCE) == (LONG_PTR)GetModuleHandleA("user32.dll") && KindOf(hWnd) == KIND_WINDOW;
}

// The pictures of the buttons are made for a bright background: their dark lines become bright
static LRESULT DrawToolbar(NMTBCUSTOMDRAW * p)
{
	HDC hDC = p->nmcd.hdc;
	int x, y;

	switch (p->nmcd.dwDrawStage)
	{
	case CDDS_PREPAINT:
		return CDRF_NOTIFYITEMDRAW;
	case CDDS_ITEMPREPAINT:
		if (p->nmcd.uItemState & (CDIS_CHECKED | CDIS_HOT | CDIS_SELECTED))
			FillRect(hDC, &p->nmcd.rc, hHot);
		return TBCDRF_NOBACKGROUND | TBCDRF_NOEDGES | TBCDRF_NOOFFSET | CDRF_NOTIFYPOSTPAINT;
	case CDDS_ITEMPOSTPAINT:
		for (y = p->nmcd.rc.top; y < p->nmcd.rc.bottom; y++)
			for (x = p->nmcd.rc.left; x < p->nmcd.rc.right; x++)
			{
				COLORREF color = GetPixel(hDC, x, y);

				if (color != CLR_INVALID && color != COLOR_BACK && color != COLOR_HOT && Dark_Text(color) != color)
					SetPixelV(hDC, x, y, Dark_Text(color));
			}
	}
	return CDRF_DODEFAULT;
}

static LRESULT DrawHeader(NMCUSTOMDRAW * p)
{
	if (p->dwDrawStage == CDDS_PREPAINT)
		return CDRF_NOTIFYITEMDRAW;
	if (p->dwDrawStage == CDDS_ITEMPREPAINT)
		SetTextColor(p->hdc, COLOR_FRONT);
	return CDRF_DODEFAULT;
}

static LRESULT CALLBACK DarkProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam, UINT_PTR nID, DWORD_PTR dwKind)
{
	LRESULT lResult;

	switch (uMsg)
	{
	case WM_DARK_IMAGES:
		{
			HIMAGELIST hOriginal = (HIMAGELIST)GetPropA(hWnd, PROP_ORIGINAL);

			if (hOriginal == NULL)
				hOriginal = (HIMAGELIST)DefSubclassProc(hWnd, TVM_GETIMAGELIST, TVSIL_NORMAL, 0);
			if (hOriginal != NULL)
				ChangeImages(hWnd, hOriginal, fOn);
		}
		return 0;
	case WM_NCDESTROY:
		if (GetPropA(hWnd, PROP_ORIGINAL) != NULL)
			ChangeImages(hWnd, NULL, FALSE);
		RemoveWindowSubclass(hWnd, DarkProc, SUBCLASS_ID);
		return DefSubclassProc(hWnd, uMsg, wParam, lParam);
	case WM_CREATE:
		lResult = DefSubclassProc(hWnd, uMsg, wParam, lParam);
		if (lResult != -1)
			Apply(hWnd, (int)dwKind);
		return lResult;
	}
	if (!fOn)
		return DefSubclassProc(hWnd, uMsg, wParam, lParam);

	switch (dwKind)
	{
	case KIND_WINDOW:
		switch (uMsg)
		{
		case WM_CTLCOLORSTATIC:
			// The window may have a color of its own for this text. It tells it with a brush of Dark_Brush()
			lResult = DefSubclassProc(hWnd, uMsg, wParam, lParam);
			if (lResult == (LRESULT)hBack || lResult == (LRESULT)hField)
				return lResult;
			// Fall through
		case WM_CTLCOLORDLG:
		case WM_CTLCOLORBTN:
		case WM_CTLCOLORSCROLLBAR:
			SetTextColor((HDC)wParam, COLOR_FRONT);
			SetBkColor((HDC)wParam, COLOR_BACK);
			return (LRESULT)hBack;
		case WM_CTLCOLOREDIT:
		case WM_CTLCOLORLISTBOX:
			SetTextColor((HDC)wParam, COLOR_FRONT);
			SetBkColor((HDC)wParam, COLOR_FIELD);
			return (LRESULT)hField;
		case WM_ERASEBKGND:
			{
				char szClass[16] = "";
				RECT rc;

				GetClassNameA(hWnd, szClass, sizeof(szClass));
				if (lstrcmpA(szClass, "#32770") == 0 || GetClassLongPtr(hWnd, GCLP_HBRBACKGROUND) == (ULONG_PTR)GetStockObject(BLACK_BRUSH))
					break;
				GetClientRect(hWnd, &rc);
				FillRect((HDC)wParam, &rc, hBack);
			}
			return TRUE;
		case WM_NOTIFY:
			if (((NMHDR *)lParam)->code == NM_CUSTOMDRAW && KindOf(((NMHDR *)lParam)->hwndFrom) == KIND_BUTTON)
				return DrawCheckBox((NMCUSTOMDRAW *)lParam);
			break;
		// Newer versions of Windows send these for the menus below the bar too, which are dark by themselves
		case WM_UAHDRAWMENU:
			if (((UAHMENU *)lParam)->hMenu != GetMenu(hWnd))
				break;
			PaintMenuBar(hWnd, ((UAHMENU *)lParam)->hDC);
			return 0;
		case WM_UAHDRAWMENUITEM:
			if (((UAHDRAWMENUITEM *)lParam)->um.hMenu != GetMenu(hWnd))
				break;
			DrawMenuBarItem((UAHDRAWMENUITEM *)lParam);
			return 0;
		case WM_PAINT:
			if (IsMessageBox(hWnd))
			{
				PAINTSTRUCT ps;
				RECT rc;

				BeginPaint(hWnd, &ps);
				GetClientRect(hWnd, &rc);
				FillRect(ps.hdc, &rc, hBack);
				EndPaint(hWnd, &ps);
				return 0;
			}
			break;
		case WM_NCPAINT:
		case WM_NCACTIVATE:
			lResult = DefSubclassProc(hWnd, uMsg, wParam, lParam);
			DrawLineBelowMenu(hWnd);
			return lResult;
		}
		break;
	case KIND_BUTTON:
		if (uMsg == WM_PAINT && ButtonType(hWnd) == BS_GROUPBOX)
		{
			DrawGroupBox(hWnd);
			return 0;
		}
		break;
	case KIND_STATIC:
		if (uMsg == WM_PAINT && DrawDisabledText(hWnd))
			return 0;
		break;
	case KIND_LISTBOX:
	case KIND_EDIT:
		if (uMsg == WM_NCPAINT && (dwKind == KIND_LISTBOX || (GetWindowLong(hWnd, GWL_STYLE) & (WS_VSCROLL | WS_HSCROLL))))
		{
			lResult = DefSubclassProc(hWnd, uMsg, wParam, lParam);
			DrawFrame(hWnd);
			return lResult;
		}
		break;
	case KIND_LISTVIEW:
		if (uMsg == WM_ENABLE)
		{
			// A disabled list paints itself in the bright colors of Windows. So it doesn't get to know that it is, and gets gray text
			DefSubclassProc(hWnd, LVM_SETTEXTCOLOR, 0, wParam ? COLOR_FRONT : COLOR_GRAY);
			InvalidateRect(hWnd, NULL, TRUE);
			return 0;
		}
		if (uMsg == WM_NOTIFY && ((NMHDR *)lParam)->code == NM_CUSTOMDRAW && KindOf(((NMHDR *)lParam)->hwndFrom) == KIND_HEADER)
			return DrawHeader((NMCUSTOMDRAW *)lParam);
		break;
	case KIND_TREE:
		if (uMsg == TVM_SETIMAGELIST && wParam == TVSIL_NORMAL)
		{
			ChangeImages(hWnd, (HIMAGELIST)lParam, TRUE);
			return 0;
		}
		break;
	case KIND_STATUS:
		if (uMsg == WM_ERASEBKGND)
			return TRUE;
		if (uMsg == WM_PAINT)
		{
			DrawStatusBar(hWnd);
			return 0;
		}
		break;
	case KIND_REBAR:
		if (uMsg == WM_NOTIFY && ((NMHDR *)lParam)->code == NM_CUSTOMDRAW && KindOf(((NMHDR *)lParam)->hwndFrom) == KIND_TOOLBAR)
			return DrawToolbar((NMTBCUSTOMDRAW *)lParam);
		if (uMsg == WM_ERASEBKGND)
		{
			RECT rc;

			GetClientRect(hWnd, &rc);
			FillRect((HDC)wParam, &rc, hBack);
			return TRUE;
		}
		break;
	}
	return DefSubclassProc(hWnd, uMsg, wParam, lParam);
}

static void HookThread(BOOL f)
{
	HHOOK hHook;

	if (dwHookSlot == TLS_OUT_OF_INDEXES)
		return;
	hHook = TlsGetValue(dwHookSlot);
	if (f && hHook == NULL)
		TlsSetValue(dwHookSlot, SetWindowsHookEx(WH_CBT, HookProc, NULL, GetCurrentThreadId()));
	else if (!f && hHook != NULL)
	{
		UnhookWindowsHookEx(hHook);
		TlsSetValue(dwHookSlot, NULL);
	}
}

static BOOL CALLBACK ChangeWindow(HWND hWnd, LPARAM lParam)
{
	DWORD_PTR dwKind;

	BOOL fDisabledList = !IsWindowEnabled(hWnd) && KindOf(hWnd) == KIND_LISTVIEW;

	if (fOn && fDisabledList && !GetWindowSubclass(hWnd, DarkProc, SUBCLASS_ID, &dwKind))
		SendMessage(hWnd, WM_ENABLE, TRUE, 0);	// see DarkProc()
	if (fOn)
		Attach(hWnd);
	if (GetWindowSubclass(hWnd, DarkProc, SUBCLASS_ID, &dwKind))
	{
		Apply(hWnd, (int)dwKind);
		if (!fOn)
			RemoveWindowSubclass(hWnd, DarkProc, SUBCLASS_ID);
		if (!fOn && fDisabledList)
			SendMessage(hWnd, WM_ENABLE, FALSE, 0);
	}
	return TRUE;
}

static BOOL CALLBACK ChangeTopWindow(HWND hWnd, LPARAM lParam)
{
	ChangeWindow(hWnd, 0);
	EnumChildWindows(hWnd, ChangeWindow, 0);
	SetWindowPos(hWnd, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
	RedrawWindow(hWnd, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
	return TRUE;
}

static void Switch(BOOL f)
{
	if (f && hBack == NULL)
	{
		hBack = CreateSolidBrush(COLOR_BACK);
		hField = CreateSolidBrush(COLOR_FIELD);
		hBar = CreateSolidBrush(COLOR_BAR);
		hHot = CreateSolidBrush(COLOR_HOT);
		hLine = CreateSolidBrush(COLOR_LINE);
	}
	fOn = f;
	SetPreferredAppMode(f ? 2 : 0);		// always dark, whatever is set in Windows, or as every program
	if (FlushMenuThemes != NULL)
		FlushMenuThemes();
	HookThread(f);
}

BOOL Dark_IsPossible()
{
	static int nPossible = -1;

	if (nPossible == -1)
	{
		void (WINAPI * GetVersionNumbers)(DWORD *, DWORD *, DWORD *) = (void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "RtlGetNtVersionNumbers");
		DWORD dwMajor = 0, dwMinor = 0, dwBuild = 0;
		HMODULE hTheme;

		nPossible = 0;
		if (GetVersionNumbers != NULL)
			GetVersionNumbers(&dwMajor, &dwMinor, &dwBuild);
		// The functions only have numbers, and before that build others have them
		if (dwMajor >= 10 && (dwBuild & 0x0FFFFFFF) >= 18362 && (hTheme = LoadLibraryExA("uxtheme.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32)) != NULL)
		{
			SetPreferredAppMode = (void *)GetProcAddress(hTheme, MAKEINTRESOURCEA(135));
			AllowDarkModeForWindow = (void *)GetProcAddress(hTheme, MAKEINTRESOURCEA(133));
			FlushMenuThemes = (void *)GetProcAddress(hTheme, MAKEINTRESOURCEA(136));
			SetAttribute = (void *)GetProcAddress(LoadLibraryExA("dwmapi.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32), "DwmSetWindowAttribute");
			nPossible = SetPreferredAppMode != NULL;
		}
	}
	return nPossible;
}

void Dark_Thread()
{
	if (fOn)
		HookThread(TRUE);
}

static BOOL IsWanted()
{
	DWORD dwValue = 0, dwSize = sizeof(dwValue);

	return RegGetValueA(HKEY_CURRENT_USER, DARK_KEY, DARK_VALUE, RRF_RT_REG_DWORD, NULL, &dwValue, &dwSize) == ERROR_SUCCESS && dwValue != 0 && Dark_IsPossible();
}

void Dark_Start()
{
	dwHookSlot = TlsAlloc();
	if (IsWanted())
		Switch(TRUE);
}

void Dark_Refresh()
{
	BOOL f = IsWanted();

	if (f == fOn)
		return;
	Switch(f);
	EnumThreadWindows(GetCurrentThreadId(), ChangeTopWindow, 0);
}

BOOL Dark_Set(BOOL f)
{
	DWORD dwValue = f != FALSE;

	if (!Dark_IsPossible())
		return FALSE;
	if (dwValue != (DWORD)fOn)
	{
		Switch(dwValue);
		EnumThreadWindows(GetCurrentThreadId(), ChangeTopWindow, 0);
	}
	return RegSetKeyValueA(HKEY_CURRENT_USER, DARK_KEY, DARK_VALUE, REG_DWORD, &dwValue, sizeof(dwValue)) == ERROR_SUCCESS;
}
