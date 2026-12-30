// arcwindow_ce.c - the window of "Blindscan the Belt", see arcscan_ce.h
#include <windows.h>
#include <commctrl.h>
#include <windowsx.h>
#include <stdio.h>
#include <stdlib.h>
#include "TSReader.h"
#include "resource.h"
#include "util.h"
#include "charset_257.h"
#include "dark_ce.h"
#include "record_ce.h"
#include "still_ce.h"
#include "satposition_ce.h"
#include "arcscan_ce.h"
#include "arclink_ce.h"

extern PVARIABLES v;
extern char gszAppName[];

// lParam in the tree. The services and PIDs have 0, they belong to the transponder above them
#define NODE_SATELLITE 0x10000000
#define NODE_ITEM 0x20000000
#define NODE_NUMBER 0x0fffffff

#define PICTURE_WIDTH 192				// on the screen at 96 dpi
#define PICTURE_HEIGHT 108
#define IMAGE_WAITING 0
#define IMAGE_NONE 1

static HWND hDlgArc;
static HIMAGELIST hImages;
static int nImageWidth, nImageHeight;
static int nShownVersion, nShownRun, nShownRunning;
static ARCSATELLITE * pSatellites;		// the ones in the list with the check boxes
static int nSatellites;
static ARCSETTINGS settings;
static int nOther = -1;				// an item for ArcLink_Tune(), its tuner isn't free yet
static char szSettingsProfile[MAX_PATH];
static BOOL fFilling, fSelecting;

static BOOL Confirm(HWND hDlg, char * szText)
{
	return MessageBox(hDlg, szText, gszAppName, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES;
}

// ---- The options and the satellites ----

static void ReadDialog(HWND hDlg)
{
	HWND hWndList = GetDlgItem(hDlg, IDC_ARC_SATELLITES);
	char szText[32];
	int i;

	settings.nFrom = GetDlgItemInt(hDlg, IDC_ARC_FROM, NULL, FALSE);
	settings.nTo = GetDlgItemInt(hDlg, IDC_ARC_TO, NULL, FALSE);
	settings.nPolarity = SendDlgItemMessage(hDlg, IDC_ARC_POLARITY, CB_GETCURSEL, 0, 0);
	settings.fPeak = IsDlgButtonChecked(hDlg, IDC_ARC_PEAK) == BST_CHECKED;
	GetDlgItemText(hDlg, IDC_ARC_SPEED, szText, sizeof(szText));
	if (strchr(szText, ',') != NULL)
		*strchr(szText, ',') = '.';
	i = (int)(atof(szText) * 10 + 0.5);
	settings.nSpeed = i < 1 || i > 200 ? 5 : i;
	if (nSatellites == 0)
		return;							// for example another tuner for a moment
	settings.fSatellites = TRUE;
	settings.szSatellites[0] = '\0';
	for (i = 0; i < nSatellites && strlen(settings.szSatellites) < sizeof(settings.szSatellites) - 8; i++)
		if (ListView_GetCheckState(hWndList, i))
			sprintf(settings.szSatellites + strlen(settings.szSatellites), "%s%04d", settings.szSatellites[0] != '\0' ? "," : "", pSatellites[i].nOrbital);
}

static void Save(HWND hDlg)
{
	if (strcmp(szSettingsProfile, v->szProfileName) != 0)
		return;							// they are for the other one
	ReadDialog(hDlg);
	ArcScan_SaveSettings(&settings);
}

static void ShowTuners(HWND hDlg)
{
	char szText[MAX_PATH + 64], szMotor[MAX_PATH];

	if (settings.nMotor == 0)
		lstrcpyn(szMotor, v->szProfileName[0] != '\0' ? v->szProfileName : "Default", sizeof(szMotor));
	else
		lstrcpyn(szMotor, settings.tuner[settings.nMotor - 1].szProfile[0] != '\0' ? settings.tuner[settings.nMotor - 1].szProfile : "Default", sizeof(szMotor));
	if (settings.nTuners == 0)
		strcpy(szText, "Only this one");
	else
		sprintf(szText, "%d tuners, the dish is moved by %s", settings.nTuners + 1, szMotor);
	SetDlgItemText(hDlg, IDC_ARC_TUNERS_TEXT, szText);
}

static void ShowOptions(HWND hDlg)
{
	char szText[32];
	int nFrom, nTo;

	ArcScan_GetSettings(&settings);
	lstrcpyn(szSettingsProfile, v->szProfileName, sizeof(szSettingsProfile));
	BlindScan_GetRange(&nFrom, &nTo);
	SetDlgItemInt(hDlg, IDC_ARC_FROM, settings.nFrom > 0 ? settings.nFrom : nFrom, FALSE);
	SetDlgItemInt(hDlg, IDC_ARC_TO, settings.nTo > 0 ? settings.nTo : nTo, FALSE);
	SendDlgItemMessage(hDlg, IDC_ARC_POLARITY, CB_SETCURSEL, settings.nPolarity >= SCAN_VERTICAL && settings.nPolarity <= SCAN_NONE ? settings.nPolarity : SCAN_BOTH, 0);
	CheckDlgButton(hDlg, IDC_ARC_PEAK, settings.fPeak ? BST_CHECKED : BST_UNCHECKED);
	sprintf(szText, "%d.%d", settings.nSpeed / 10, settings.nSpeed % 10);
	SetDlgItemText(hDlg, IDC_ARC_SPEED, szText);
	ShowTuners(hDlg);
}

static void SetRowText(HWND hWndList, int nRow, int nColumn, char * szText)
{
	WCHAR * szWide = Mixed_ToWide(szText, -1);
	LVITEMW lvi = {0};

	if (szWide == NULL)
		return;
	lvi.iSubItem = nColumn;
	lvi.pszText = szWide;
	SendMessage(hWndList, LVM_SETITEMTEXTW, nRow, (LPARAM)&lvi);
	LocalFree(szWide);
}

static void CountSatellites(HWND hDlg)
{
	HWND hWndList = GetDlgItem(hDlg, IDC_ARC_SATELLITES);
	char szText[128];
	int i, nChecked = 0;

	for (i = 0; i < nSatellites; i++)
		nChecked += ListView_GetCheckState(hWndList, i) != 0;
	if (nSatellites == 0)
		strcpy(szText, "No stored satellites");
	else
		sprintf(szText, "%d of %d satellites", nChecked, nSatellites);
	SetDlgItemText(hDlg, IDC_ARC_COUNT, szText);
}

static const char * NameOfTuner(int nTuner)
{
	const char * sz = nTuner == 0 ? v->szProfileName : settings.tuner[nTuner - 1].szProfile;

	return sz[0] != '\0' ? sz : "Default";
}

// The tuners that leave out this satellite
static void ShowSkipped(HWND hWndList, int nRow)
{
	char szText[512] = "";
	int i;

	for (i = 0; settings.nTuners > 0 && i <= settings.nTuners; i++)
		if (ArcScan_IsSkipped(&settings, i, pSatellites[nRow].nOrbital) && strlen(szText) < 200)
			sprintf(szText + strlen(szText), "%s%.200s", szText[0] != '\0' ? ", " : "", NameOfTuner(i));
	SetRowText(hWndList, nRow, 2, szText);
}

static void SetColumns(HWND hWndList)
{
	RECT rc = {0, 0, 184, 1};			// what fits beside the scroll bar
	int nPosition, nSkipped;

	MapDialogRect(GetParent(hWndList), &rc);
	nPosition = rc.right * 22 / 184;
	nSkipped = settings.nTuners > 0 ? rc.right * 62 / 184 : 0;	// there's nothing to choose with one tuner
	ListView_SetColumnWidth(hWndList, 0, rc.right - nPosition - nSkipped);
	ListView_SetColumnWidth(hWndList, 1, nPosition);
	ListView_SetColumnWidth(hWndList, 2, nSkipped);
}

static void ShowSatellites(HWND hDlg)
{
	HWND hWndList = GetDlgItem(hDlg, IDC_ARC_SATELLITES);
	char szText[200];
	int i;

	free(pSatellites);
	pSatellites = ArcScan_GetSatellites(&settings, &nSatellites);
	fFilling = TRUE;
	SendMessage(hWndList, WM_SETREDRAW, FALSE, 0);
	ListView_DeleteAllItems(hWndList);
	SetColumns(hWndList);
	for (i = 0; i < nSatellites; i++)
	{
		LVITEM lvi = {0};
		char szOrbital[16];

		lvi.iItem = i;
		ListView_InsertItem(hWndList, &lvi);
		SatPosition_Format(szOrbital, pSatellites[i].nOrbital);
		sprintf(szText, "%s  %s", szOrbital, pSatellites[i].szName);
		SetRowText(hWndList, i, 0, szText);
		sprintf(szText, "%d", pSatellites[i].nPosition);
		SetRowText(hWndList, i, 1, szText);
		ShowSkipped(hWndList, i);
		ListView_SetCheckState(hWndList, i, ArcScan_IsWanted(&settings, pSatellites[i].nOrbital));
	}
	SendMessage(hWndList, WM_SETREDRAW, TRUE, 0);
	InvalidateRect(hWndList, NULL, TRUE);
	fFilling = FALSE;
	CountSatellites(hDlg);
}

// The user chooses which of the tuners scan the selected satellites: often there's nothing on one of the bands
static void WithMenu(HWND hDlg, int x, int y)
{
	HWND hWndList = GetDlgItem(hDlg, IDC_ARC_SATELLITES);
	HMENU hMenu = CreatePopupMenu();
	int i, nRow, nTuner, nSelected = 0, nSkipped[ARC_MAX_TUNERS] = {0};

	for (nRow = -1; (nRow = ListView_GetNextItem(hWndList, nRow, LVNI_SELECTED)) != -1; nSelected++)
		for (i = 0; i <= settings.nTuners; i++)
			nSkipped[i] += ArcScan_IsSkipped(&settings, i, pSatellites[nRow].nOrbital);
	for (i = 0; i <= settings.nTuners; i++)
	{
		char szText[MAX_PATH + 32];
		BOOL fScans = (i == 0 ? settings.nPolarity : settings.tuner[i - 1].nPolarity) != SCAN_NONE;

		sprintf(szText, "Scan with %s", NameOfTuner(i));
		AppendMenu(hMenu, MF_STRING | (nSelected == 0 || !fScans || settings.nTuners == 0 ? MF_GRAYED : 0) | (nSkipped[i] == 0 && fScans ? MF_CHECKED : 0), i + 1, szText);
	}
	nTuner = TrackPopupMenu(hMenu, TPM_LEFTALIGN | TPM_RIGHTBUTTON | TPM_RETURNCMD, x, y, 0, hDlg, NULL) - 1;
	DestroyMenu(hMenu);
	if (nTuner < 0 || nTuner > settings.nTuners || ArcScan_IsRunning())
		return;
	for (nRow = -1; (nRow = ListView_GetNextItem(hWndList, nRow, LVNI_SELECTED)) != -1;)
	{
		ArcScan_SetSkipped(&settings, nTuner, pSatellites[nRow].nOrbital, nSkipped[nTuner] == 0);
		ShowSkipped(hWndList, nRow);
	}
	Save(hDlg);
}

// Another profile, or new positions in the window of the positioner
static void Refresh(HWND hDlg)
{
	if (ArcScan_IsRunning())
		return;
	if (strcmp(szSettingsProfile, v->szProfileName) != 0)
		ShowOptions(hDlg);
	else
		ReadDialog(hDlg);
	ShowSatellites(hDlg);
}

static void CheckAll(HWND hDlg, BOOL f)
{
	fFilling = TRUE;
	ListView_SetCheckState(GetDlgItem(hDlg, IDC_ARC_SATELLITES), -1, f);
	fFilling = FALSE;
	CountSatellites(hDlg);
}

// ---- The pictures ----

static int AddImage(const ARCPICTURE * p, char * szText)
{
	BITMAPINFO bmi = {0};
	HDC hDC = GetDC(NULL), hMemory = CreateCompatibleDC(hDC);
	HBITMAP hBitmap = CreateCompatibleBitmap(hDC, nImageWidth, nImageHeight), hOldBitmap = SelectObject(hMemory, hBitmap);
	RECT rc = {0, 0, nImageWidth, nImageHeight};
	int nResult;

	FillRect(hMemory, &rc, GetStockObject(BLACK_BRUSH));
	if (p != NULL)
	{
		int nLine = (p->nWidth * 3 + 3) & ~3, x, y, nWidth = nImageWidth, nHeight = nImageHeight;
		BYTE * pBits = malloc(nLine * p->nHeight);

		if (p->nWidth * nImageHeight > p->nHeight * nImageWidth)
			nHeight = MulDiv(nImageWidth, p->nHeight, p->nWidth);
		else
			nWidth = MulDiv(nImageHeight, p->nWidth, p->nHeight);
		for (y = 0; pBits != NULL && y < p->nHeight; y++)
			for (x = 0; x < p->nWidth; x++)
			{
				const BYTE * pFrom = p->pRGB + (y * p->nWidth + x) * 3;
				BYTE * pTo = pBits + y * nLine + x * 3;

				pTo[0] = pFrom[2];
				pTo[1] = pFrom[1];
				pTo[2] = pFrom[0];
			}
		bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
		bmi.bmiHeader.biWidth = p->nWidth;
		bmi.bmiHeader.biHeight = -p->nHeight;
		bmi.bmiHeader.biPlanes = 1;
		bmi.bmiHeader.biBitCount = 24;
		SetStretchBltMode(hMemory, HALFTONE);
		SetBrushOrgEx(hMemory, 0, 0, NULL);
		if (pBits != NULL)
			StretchDIBits(hMemory, (nImageWidth - nWidth) / 2, (nImageHeight - nHeight) / 2, nWidth, nHeight, 0, 0, p->nWidth, p->nHeight, pBits, &bmi, DIB_RGB_COLORS, SRCCOPY);
		free(pBits);
	}
	else
	{
		HFONT hOldFont = SelectObject(hMemory, GetStockObject(DEFAULT_GUI_FONT));

		SetBkMode(hMemory, TRANSPARENT);
		SetTextColor(hMemory, RGB(160, 160, 160));
		DrawText(hMemory, szText, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
		SelectObject(hMemory, hOldFont);
	}
	SelectObject(hMemory, hOldBitmap);
	nResult = ImageList_Add(hImages, hBitmap, NULL);
	DeleteObject(hBitmap);
	DeleteDC(hMemory);
	ReleaseDC(NULL, hDC);
	return nResult;
}

static int ImageOf(ARCPICTURE * p)
{
	if (p->nState == ARC_PICTURE_WAITING)
		return IMAGE_WAITING;
	if (p->nState == ARC_PICTURE_THERE && p->nImage == -1)
		p->nImage = AddImage(p, NULL);
	return p->nState == ARC_PICTURE_THERE && p->nImage != -1 ? p->nImage : IMAGE_NONE;
}

#define PICTURE_PARAM(nItem, nPicture) ((LPARAM)((nItem) << 8 | (nPicture)))

static int CALLBACK ComparePictures(LPARAM lParam1, LPARAM lParam2, LPARAM lParamSort)
{
	ARCSTATE * p = (ARCSTATE *)lParamSort;
	ARCITEM * p1 = p->ppItems[lParam1 >> 8], * p2 = p->ppItems[lParam2 >> 8];

	if (p1->nSatellite != p2->nSatellite)
		return p1->nSatellite - p2->nSatellite;
	return p1->item.nFrequency != p2->item.nFrequency ? p1->item.nFrequency - p2->item.nFrequency : (int)(lParam1 - lParam2);
}

static LPARAM RowParam(HWND hWndList, int nRow)
{
	LVITEM lvi = {0};

	lvi.mask = LVIF_PARAM;
	lvi.iItem = nRow;
	return ListView_GetItem(hWndList, &lvi) ? lvi.lParam : -1;
}

static void ShowPicturesOf(HWND hWndList, ARCSTATE * p, int nItem)
{
	ARCITEM * pItem = p->ppItems[nItem];
	int i;

	for (i = ListView_GetItemCount(hWndList) - 1; i >= 0; i--)
		if ((RowParam(hWndList, i) >> 8) == nItem)
			ListView_DeleteItem(hWndList, i);
	for (i = 0; i < pItem->nPictures && !pItem->fHidden; i++)
	{
		LVITEMW lvi = {0};
		char szText[256];

		_snprintf(szText, sizeof(szText), "%s  %.1f %c", pItem->picture[i].szName, pItem->item.nFrequency / 1000.0, BlindScan_PolarityLetter(pItem->item.nPolarity));
		szText[sizeof(szText) - 1] = '\0';
		lvi.mask = LVIF_TEXT | LVIF_IMAGE | LVIF_PARAM | LVIF_GROUPID;
		lvi.iItem = ListView_GetItemCount(hWndList);
		lvi.pszText = Mixed_ToWide(szText, -1);
		lvi.iImage = ImageOf(&pItem->picture[i]);
		lvi.lParam = PICTURE_PARAM(nItem, i);
		lvi.iGroupId = pItem->nSatellite + 1;
		SendMessage(hWndList, LVM_INSERTITEMW, 0, (LPARAM)&lvi);
		LocalFree(lvi.pszText);
	}
}

static void AddGroup(HWND hWndList, ARCSATELLITE * p, int nSatellite)
{
	LVGROUP group = {0};
	char szText[200], szOrbital[16];

	SatPosition_Format(szOrbital, p->nOrbital);
	sprintf(szText, "%s  %s", szOrbital, p->szName);
	group.cbSize = sizeof(group);
	group.mask = LVGF_HEADER | LVGF_GROUPID;
	group.pszHeader = Mixed_ToWide(szText, -1);
	group.iGroupId = nSatellite + 1;
	ListView_InsertGroup(hWndList, -1, &group);
	LocalFree(group.pszHeader);
}

// Windows draws the titles of the groups in dark blue, which can't be read in dark mode
static LRESULT DrawGroup(NMLVCUSTOMDRAW * p)
{
	HWND hWndList = p->nmcd.hdr.hwndFrom;
	WCHAR szTitle[256] = {0};
	LVGROUP group = {0};
	RECT rc = {0, LVGGR_HEADER, 0, 0};
	HFONT hFont, hOldFont;

	if (p->dwItemType != LVCDI_GROUP || p->nmcd.dwDrawStage != CDDS_PREPAINT)
		return CDRF_DODEFAULT;
	group.cbSize = sizeof(group);
	group.mask = LVGF_HEADER;
	group.pszHeader = szTitle;
	group.cchHeader = 256;
	if (SendMessage(hWndList, LVM_GETGROUPINFO, p->nmcd.dwItemSpec, (LPARAM)&group) == -1 || !SendMessage(hWndList, LVM_GETGROUPRECT, p->nmcd.dwItemSpec, (LPARAM)&rc))
		return CDRF_DODEFAULT;
	hFont = (HFONT)SendMessage(hWndList, WM_GETFONT, 0, 0);
	hOldFont = SelectObject(p->nmcd.hdc, hFont != NULL ? hFont : GetStockObject(DEFAULT_GUI_FONT));
	FillRect(p->nmcd.hdc, &rc, Dark_Brush(COLOR_WINDOW));
	SetBkMode(p->nmcd.hdc, TRANSPARENT);
	SetTextColor(p->nmcd.hdc, Dark_Text(RGB(0, 51, 153)));
	rc.left += 8;
	DrawTextW(p->nmcd.hdc, szTitle, -1, &rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
	SelectObject(p->nmcd.hdc, hOldFont);
	return CDRF_SKIPDEFAULT;
}

// ---- The tree ----

static HTREEITEM AddNode(HWND hWndTree, HTREEITEM hParent, char * szText, LPARAM lParam)
{
	TV_INSERTSTRUCT tvins = {0};

	tvins.hParent = hParent;
	tvins.hInsertAfter = TVI_LAST;
	tvins.item.mask = TVIF_TEXT | TVIF_PARAM;
	tvins.item.lParam = lParam;
	tvins.item.pszText = szText;
	return Mixed_InsertTreeItem(hWndTree, &tvins);
}

static void SatelliteText(ARCSTATE * p, int nSatellite, char * szText)
{
	ARCSATELLITE * pSatellite = &p->pSatellites[nSatellite];
	int i, nItems = 0, nLocked = 0;

	for (i = 0; i < p->nItems; i++)
		if (p->ppItems[i]->nSatellite == nSatellite && !p->ppItems[i]->fHidden)
		{
			nItems++;
			nLocked += p->ppItems[i]->item.fLocked != 0;
		}
	SatPosition_Format(szText, pSatellite->nOrbital);
	sprintf(szText + strlen(szText), "  %s", pSatellite->szName);
	if (pSatellite->nState == ARC_WAITING)
		strcat(szText, "  -  waiting");
	else
	{
		sprintf(szText + strlen(szText), "  -  %d transponder%s", nItems, nItems == 1 ? "" : "s");
		if (nItems > 0)
			sprintf(szText + strlen(szText), ", %d locked", nLocked);
		if (pSatellite->nSkipped > 0)
			sprintf(szText + strlen(szText), ", %d ignored", pSatellite->nSkipped);
		if (pSatellite->szPeak[0] != '\0')
			sprintf(szText + strlen(szText), ", %s", pSatellite->szPeak);
		if (pSatellite->nState == ARC_RUNNING)
			strcat(szText, "  -  scanning...");
		else if (pSatellite->nState == ARC_STOPPED)
			strcat(szText, "  -  stopped");
		else if (pSatellite->szError[0] != '\0')	// also when only one of the tuners had it
			sprintf(szText + strlen(szText), "  -  %s", pSatellite->szError);
	}
}

static void ItemText(SCANITEM * p, char * szText, int nTextSize)
{
	int i, nScrambled = 0;
	char szServices[512] = "";

	for (i = 0; i < p->psi.nServices; i++)
		nScrambled += p->psi.pServices[i].fScrambled != 0;
	if (p->psi.nServices > 0)
		strcpy(szServices, nScrambled == p->psi.nServices ? "scrambled: " : nScrambled > 0 ? "partly scrambled: " : "");
	else if (p->fLocked)
		strcpy(szServices, "no services");
	for (i = 0; i < p->psi.nServices; i++)
	{
		char szName[128];

		BlindScan_ServiceName(&p->psi.pServices[i], szName, sizeof(szName));
		if (strlen(szServices) + strlen(szName) > 150)	// a tree doesn't show more than 260 characters, and the signal comes after them
		{
			strcat(szServices, i > 0 ? ", ..." : "...");
			break;
		}
		if (i > 0)
			strcat(szServices, ", ");
		strcat(szServices, szName);
		if (p->psi.pServices[i].szName[0] != '\0')	// otherwise it's in there already
			sprintf(szServices + strlen(szServices), " (%d)", p->psi.pServices[i].nProgram);
	}
	BlindScan_FormatItem(p, szServices, szText, nTextSize);
}

static int CALLBACK CompareNodes(LPARAM lParam1, LPARAM lParam2, LPARAM lParamSort)
{
	ARCSTATE * p = (ARCSTATE *)lParamSort;
	SCANITEM * p1 = &p->ppItems[lParam1 & NODE_NUMBER]->item, * p2 = &p->ppItems[lParam2 & NODE_NUMBER]->item;

	return p1->nFrequency != p2->nFrequency ? p1->nFrequency - p2->nFrequency : p2->nPolarity - p1->nPolarity;
}

static void DeleteChildren(HWND hWndTree, HTREEITEM hItem)
{
	HTREEITEM hChild;

	while ((hChild = TreeView_GetChild(hWndTree, hItem)) != NULL)
		TreeView_DeleteItem(hWndTree, hChild);
}

// Only what has changed. Within ArcScan_Lock()
static void ShowResults(HWND hDlg, ARCSTATE * p)
{
	HWND hWndTree = GetDlgItem(hDlg, IDC_ARC_TREE), hWndList = GetDlgItem(hDlg, IDC_ARC_PICTURES);
	char szText[1024];
	BOOL fSortPictures = FALSE;
	int i, j;

	fSelecting = TRUE;
	SendMessage(hWndTree, WM_SETREDRAW, FALSE, 0);
	SendMessage(hWndList, WM_SETREDRAW, FALSE, 0);
	if (p->nRun != nShownRun)
	{
		nShownRun = p->nRun;
		TreeView_DeleteAllItems(hWndTree);
		ListView_DeleteAllItems(hWndList);
		ListView_RemoveAllGroups(hWndList);
		ImageList_RemoveAll(hImages);
		AddImage(NULL, "decoding...");
		AddImage(NULL, "no picture");
		for (i = 0; i < p->nSatellites; i++)
		{
			p->pSatellites[i].hItem = NULL;
			p->pSatellites[i].nShown = -1;
			AddGroup(hWndList, &p->pSatellites[i], i);
		}
		for (i = 0; i < p->nItems; i++)
		{
			p->ppItems[i]->hItem = NULL;
			p->ppItems[i]->nShown = -1;
			for (j = 0; j < p->ppItems[i]->nPictures; j++)
				p->ppItems[i]->picture[j].nImage = -1;
		}
	}
	for (i = 0; i < p->nSatellites; i++)
	{
		ARCSATELLITE * pSatellite = &p->pSatellites[i];
		BOOL fSort = FALSE, fFirst = FALSE;

		if (pSatellite->nShown == pSatellite->nVersion)
			continue;
		pSatellite->nShown = pSatellite->nVersion;
		SatelliteText(p, i, szText);
		if (pSatellite->hItem == NULL)
		{
			TVITEM tvi = {0};

			pSatellite->hItem = AddNode(hWndTree, TVI_ROOT, szText, NODE_SATELLITE | i);
			tvi.mask = TVIF_STATE;
			tvi.hItem = pSatellite->hItem;
			tvi.state = tvi.stateMask = TVIS_BOLD;
			TreeView_SetItem(hWndTree, &tvi);
		}
		else
			Mixed_SetTreeItemText(hWndTree, pSatellite->hItem, szText);
		fFirst = TreeView_GetChild(hWndTree, pSatellite->hItem) == NULL;
		for (j = 0; j < p->nItems; j++)
		{
			ARCITEM * pItem = p->ppItems[j];

			if (pItem->nSatellite != i || pItem->nShown == pItem->nVersion)
				continue;
			pItem->nShown = pItem->nVersion;
			if (pItem->fHidden)
			{
				if (pItem->hItem != NULL)
					TreeView_DeleteItem(hWndTree, pItem->hItem);
				pItem->hItem = NULL;
			}
			else
			{
				ItemText(&pItem->item, szText, 256);
				if (pItem->hItem == NULL)
					pItem->hItem = AddNode(hWndTree, pSatellite->hItem, szText, NODE_ITEM | j);
				else
				{
					Mixed_SetTreeItemText(hWndTree, pItem->hItem, szText);
					DeleteChildren(hWndTree, pItem->hItem);
				}
				BlindScan_AddServices(hWndTree, pItem->hItem, &pItem->item);
				fSort = TRUE;
			}
			ShowPicturesOf(hWndList, p, j);
			fSortPictures = TRUE;
		}
		if (fSort)
		{
			TVSORTCB sort = {0};

			sort.hParent = pSatellite->hItem;
			sort.lpfnCompare = CompareNodes;
			sort.lParam = (LPARAM)p;
			TreeView_SortChildrenCB(hWndTree, &sort, 0);
			if (fFirst)
				TreeView_Expand(hWndTree, pSatellite->hItem, TVE_EXPAND);
		}
	}
	for (i = ListView_GetItemCount(hWndList) - 1; i >= 0; i--)
	{
		LVITEM lvi = {0};
		int nImage;

		lvi.mask = LVIF_PARAM | LVIF_IMAGE;
		lvi.iItem = i;
		if (!ListView_GetItem(hWndList, &lvi))
			continue;
		nImage = ImageOf(&p->ppItems[lvi.lParam >> 8]->picture[lvi.lParam & 0xff]);
		if (nImage != lvi.iImage)
		{
			lvi.mask = LVIF_IMAGE;
			lvi.iImage = nImage;
			ListView_SetItem(hWndList, &lvi);
		}
	}
	if (fSortPictures)
		ListView_SortItems(hWndList, ComparePictures, (LPARAM)p);
	SendMessage(hWndTree, WM_SETREDRAW, TRUE, 0);
	SendMessage(hWndList, WM_SETREDRAW, TRUE, 0);
	InvalidateRect(hWndTree, NULL, TRUE);
	InvalidateRect(hWndList, NULL, TRUE);
	fSelecting = FALSE;
}

// -1: none. A service or PID counts as its transponder
static int GetSelectedItem(HWND hDlg)
{
	HWND hWndTree = GetDlgItem(hDlg, IDC_ARC_TREE);
	HTREEITEM hItem = TreeView_GetSelection(hWndTree);

	while (hItem != NULL)
	{
		TVITEM tvi = {0};

		tvi.mask = TVIF_PARAM;
		tvi.hItem = hItem;
		if (!TreeView_GetItem(hWndTree, &tvi) || (tvi.lParam & NODE_SATELLITE))
			return -1;
		if (tvi.lParam & NODE_ITEM)
			return (int)(tvi.lParam & NODE_NUMBER);
		hItem = TreeView_GetParent(hWndTree, hItem);
	}
	return -1;
}

static void SelectPictureOf(HWND hDlg, int nItem)
{
	HWND hWndList = GetDlgItem(hDlg, IDC_ARC_PICTURES);
	int i;

	fSelecting = TRUE;
	ListView_SetItemState(hWndList, -1, 0, LVIS_SELECTED);
	for (i = 0; nItem != -1 && i < ListView_GetItemCount(hWndList); i++)
		if ((RowParam(hWndList, i) >> 8) == nItem)
		{
			ListView_SetItemState(hWndList, i, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
			ListView_EnsureVisible(hWndList, i, FALSE);
			break;
		}
	fSelecting = FALSE;
}

static void SelectNodeOf(HWND hDlg, int nRow)
{
	LPARAM lParam = RowParam(GetDlgItem(hDlg, IDC_ARC_PICTURES), nRow);
	ARCSTATE * p;
	HTREEITEM hItem = NULL;

	if (lParam == -1)
		return;
	p = ArcScan_Lock();
	if ((lParam >> 8) < p->nItems)
		hItem = p->ppItems[lParam >> 8]->hItem;
	ArcScan_Unlock();
	fSelecting = TRUE;
	if (hItem != NULL)
		TreeView_SelectItem(GetDlgItem(hDlg, IDC_ARC_TREE), hItem);
	fSelecting = FALSE;
}

static void EnableButtons(HWND hDlg)
{
	BOOL fItem = GetSelectedItem(hDlg) != -1;

	EnableWindow(GetDlgItem(hDlg, IDC_ARC_TUNE), fItem && !BlindScan_IsActive());
	EnableWindow(GetDlgItem(hDlg, IDC_ARC_IGNORE), fItem);
	EnableWindow(GetDlgItem(hDlg, IDC_ARC_WITH), settings.nTuners > 0 && !ArcScan_IsRunning() && ListView_GetSelectedCount(GetDlgItem(hDlg, IDC_ARC_SATELLITES)) > 0);
}

static void Update(HWND hDlg)
{
	static int nControls[] = {IDC_ARC_SATELLITES, IDC_ARC_ALL, IDC_ARC_NONE, IDC_ARC_FROM, IDC_ARC_TO, IDC_ARC_POLARITY, IDC_ARC_PEAK, IDC_ARC_SPEED, IDC_ARC_START, IDC_ARC_TUNERS};
	ARCSTATE * p = ArcScan_Lock();
	char szText[400], szOld[400];
	int i, nPercent, nWaiting = ArcScan_GetWaiting(), nRunning = ArcScan_IsRunning();

	if (p->nVersion != nShownVersion)
	{
		nShownVersion = p->nVersion;
		ShowResults(hDlg, p);
	}
	ArcScan_Unlock();
	ArcScan_GetStatus(szText, 300, &nPercent);
	if (nWaiting > 0)
		sprintf(szText + strlen(szText), "  (%d picture%s to decode)", nWaiting, nWaiting == 1 ? "" : "s");
	else if (szText[0] == '\0')
		strcpy(szText, nSatellites == 0 ? "Store the positions of your satellites in File, DiSEqC Positioner first" :
			!Still_Available() ? "There will be no pictures: mpv.exe is missing" : "Moves the dish to each of the checked satellites and scans them");
	GetDlgItemText(hDlg, IDC_ARC_STATUS, szOld, sizeof(szOld));
	if (strcmp(szOld, szText) != 0)
		SetDlgItemText(hDlg, IDC_ARC_STATUS, szText);
	SendDlgItemMessage(hDlg, IDC_ARC_PROGRESS, PBM_SETPOS, nPercent, 0);
	if (nRunning != nShownRunning)
	{
		nShownRunning = nRunning;
		for (i = 0; i < sizeof(nControls) / sizeof(nControls[0]); i++)
			EnableWindow(GetDlgItem(hDlg, nControls[i]), !nRunning);
	}
	EnableWindow(GetDlgItem(hDlg, IDC_ARC_STOP), nRunning);
	EnableWindow(GetDlgItem(hDlg, IDC_ARC_THERE), nRunning && ArcScan_IsMoving());
	EnableButtons(hDlg);
}

// ---- Commands ----

static void ShowError(HWND hDlg, int nError)
{
	MessageBox(hDlg, nError == SCAN_NOT_SUPPORTED ? "This only works with a DVB-S tuner that can send DiSEqC commands to a motor." : BlindScan_ErrorText(nError), gszAppName, MB_ICONINFORMATION);
}

static void StartButton(HWND hDlg)
{
	HWND hWndList = GetDlgItem(hDlg, IDC_ARC_SATELLITES);
	ARCSATELLITE * p;
	int i, nCount = 0, nResult;

	Save(hDlg);
	p = calloc(nSatellites + 1, sizeof(ARCSATELLITE));
	if (p == NULL)
		return;
	for (i = 0; i < nSatellites; i++)
		if (ListView_GetCheckState(hWndList, i))
			p[nCount++] = pSatellites[i];
	if (nCount == 0)
		MessageBox(hDlg, nSatellites == 0 ? "No satellite has a stored position of the motor yet. Assign the positions to the satellites in File, DiSEqC Positioner first." :
			"Check the satellites that you want to scan first.", gszAppName, MB_ICONINFORMATION);
	else
	{
		BOOL fScans = FALSE;

		for (i = 0; i < nCount; i++)
			fScans |= ArcScan_HasTuner(&settings, p[i].nOrbital);
		if (!fScans)
		{
			MessageBox(hDlg, "None of the tuners scans the checked satellites. Choose a polarity for at least one of them, and which satellites it scans.", gszAppName, MB_ICONINFORMATION);
			free(p);
			return;
		}
		if (settings.nFrom <= 0 || settings.nTo <= 0)
			nResult = SCAN_BAD_RANGE;
		else
			nResult = ArcScan_Start(p, nCount, &settings, FALSE);
		if (nResult == SCAN_RECORDING)
			nResult = Confirm(hDlg, "A recording is running and would be stopped. Do you want to go on?") ? ArcScan_Start(p, nCount, &settings, TRUE) : SCAN_OK;
		if (nResult != SCAN_OK)
			ShowError(hDlg, nResult);
	}
	free(p);
	Update(hDlg);
}

// The transponder of another tuner is shown by a TSReader with its profile. FALSE: it's one of this program
static BOOL GetOther(int nItem, SCANITEM * pItem, char * szProfile)
{
	ARCSTATE * p = ArcScan_Lock();
	int nTuner = nItem >= 0 && nItem < p->nItems ? p->ppItems[nItem]->nTuner : 0;

	if (nTuner > 0)
	{
		*pItem = p->ppItems[nItem]->item;
		memset(&pItem->psi, 0, sizeof(pItem->psi));
		lstrcpyn(szProfile, ArcScan_GetProfileOf(nTuner), MAX_PATH);
	}
	ArcScan_Unlock();
	return nTuner > 0;
}

static void TuneOther(HWND hDlg)
{
	char szProfile[MAX_PATH], szText[MAX_PATH + 300];
	int nResult;
	SCANITEM item;

	if (nOther == -1)
		nOther = ArcScan_TakeOther();
	if (nOther == -1)
		return;
	if (!GetOther(nOther, &item, szProfile))
	{
		nOther = -1;
		return;
	}
	if (ArcLink_HasTuner(szProfile))
		return;							// later, see WM_TIMER
	nOther = -1;
	nResult = ArcLink_Tune(szProfile, &item, FALSE);
	if (nResult == SCAN_RECORDING)
		nResult = Confirm(hDlg, "A recording is running in the window of this tuner and would be stopped. Do you want to go on?") ? ArcLink_Tune(szProfile, &item, TRUE) : SCAN_OK;
	if (nResult != SCAN_OK)
	{
		sprintf(szText, "The TSReader window with the profile %s couldn't tune it. %s", szProfile[0] != '\0' ? szProfile : "Default", BlindScan_ErrorText(nResult));
		MessageBox(hDlg, szText, gszAppName, MB_ICONINFORMATION);
	}
}

int ArcScan_TuneOther(int nItem, BOOL fForce, char * szProfile)
{
	SCANITEM item;

	if (!GetOther(nItem, &item, szProfile))
		return SCAN_BAD_ITEM;
	if (!ArcLink_HasTuner(szProfile))
		return ArcLink_Tune(szProfile, &item, fForce);
	nOther = nItem;						// its tuner is just being closed
	return SCAN_OK;
}

// The app has started it, and nobody is there to answer a question
void ArcScan_Tick()
{
	char szProfile[MAX_PATH];
	int nItem;

	if (hDlgArc != NULL)
		return;
	if (nOther == -1)
		nOther = ArcScan_TakeOther();
	nItem = nOther;
	nOther = -1;
	if (nItem != -1)
		ArcScan_TuneOther(nItem, FALSE, szProfile);
}

static void TuneButton(HWND hDlg)
{
	int nItem = GetSelectedItem(hDlg), nWay, nResult;
	char szText[200], szOrbital[16];
	ARCSTATE * p;

	if (nItem == -1 || BlindScan_IsActive())
		return;
	nWay = ArcScan_GetWay(nItem);
	if (nWay > 0)
	{
		p = ArcScan_Lock();
		SatPosition_Format(szOrbital, p->pSatellites[p->ppItems[nItem]->nSatellite].nOrbital);
		ArcScan_Unlock();
		sprintf(szText, "The dish has to move to %s for this transponder, that takes up to %d seconds. Do you want to go on?", szOrbital, nWay);
		if (!Confirm(hDlg, szText))
			return;
	}
	nResult = ArcScan_Tune(nItem, FALSE);
	if (nResult == SCAN_RECORDING)
		nResult = Confirm(hDlg, "A recording is running and would be stopped. Do you want to go on?") ? ArcScan_Tune(nItem, TRUE) : SCAN_OK;
	if (nResult == ARC_TUNE_OTHER)
	{
		nOther = nItem;
		TuneOther(hDlg);
	}
	else if (nResult != SCAN_OK)
		ShowError(hDlg, nResult);
	Update(hDlg);
}

static void IgnoreButton(HWND hDlg)
{
	int nItem = GetSelectedItem(hDlg);

	if (nItem != -1)
		ArcScan_Ignore(nItem);
	Update(hDlg);
}

static ARCIGNORED * pShownIgnored;

static void ShowIgnored(HWND hDlg)
{
	HWND hWndList = GetDlgItem(hDlg, IDC_ARC_IGNORED_LIST);
	int i, nCount;
	char szText[200];

	free(pShownIgnored);
	pShownIgnored = ArcScan_GetIgnored(&nCount);
	ListView_DeleteAllItems(hWndList);
	for (i = 0; i < nCount; i++)
	{
		ARCIGNORED * p = &pShownIgnored[i];
		LVITEM lvi = {0};

		lvi.iItem = i;
		SatPosition_Format(szText, p->nOrbital);
		lvi.mask = LVIF_TEXT;
		lvi.pszText = szText;
		ListView_InsertItem(hWndList, &lvi);
		sprintf(szText, "%.1f %c", p->nFrequency / 1000.0, BlindScan_PolarityLetter(p->nPolarity));
		SetRowText(hWndList, i, 1, szText);
		sprintf(szText, "%d", p->nSymbolRate);
		SetRowText(hWndList, i, 2, szText);
		SetRowText(hWndList, i, 3, p->szName);
	}
	EnableWindow(GetDlgItem(hDlg, IDC_ARC_REMOVE), FALSE);
}

static BOOL CALLBACK IgnoredDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	static struct { char * szTitle; int nWidth; } column[4] = {{"Satellite", 36}, {"Transponder", 50}, {"Symbol Rate", 48}, {"Service", 82}};
	HWND hWndList = GetDlgItem(hDlg, IDC_ARC_IGNORED_LIST);
	int i;

	switch (uMsg)
	{
	case WM_INITDIALOG:
		ListView_SetExtendedListViewStyle(hWndList, LVS_EX_FULLROWSELECT);
		for (i = 0; i < 4; i++)
		{
			LV_COLUMN lvc = {0};
			RECT rc = {0, 0, column[i].nWidth, 1};

			MapDialogRect(hDlg, &rc);
			lvc.mask = LVCF_TEXT | LVCF_WIDTH;
			lvc.cx = rc.right;
			lvc.pszText = column[i].szTitle;
			ListView_InsertColumn(hWndList, i, &lvc);
		}
		ShowIgnored(hDlg);
		return TRUE;
	case WM_NOTIFY:
		if (((NMHDR *)lParam)->idFrom == IDC_ARC_IGNORED_LIST && ((NMHDR *)lParam)->code == LVN_ITEMCHANGED)
			EnableWindow(GetDlgItem(hDlg, IDC_ARC_REMOVE), ListView_GetSelectedCount(hWndList) > 0);
		return TRUE;
	case WM_COMMAND:
		if (LOWORD(wParam) == IDC_ARC_REMOVE)
		{
			for (i = -1; (i = ListView_GetNextItem(hWndList, i, LVNI_SELECTED)) != -1;)
				ArcScan_DontIgnore(&pShownIgnored[i]);
			ShowIgnored(hDlg);
		}
		else if (LOWORD(wParam) == IDOK || LOWORD(wParam) == IDCANCEL)
			EndDialog(hDlg, 0);
		return TRUE;
	}
	return FALSE;
}

// ---- The tuners ----

static ARCSETTINGS edited;
static int nOwnLNB;						// MHz, of this program
static ARCPROFILE * pProfiles;
static int nProfiles;
static BOOL fShowingTuner;
static char * szPolarity[4] = {"V / R", "H / L", "Both", "Nothing"};

static ARCPROFILE * ProfileOf(int nTuner)	// NULL: doesn't exist any more
{
	const char * szName = nTuner == 0 ? v->szProfileName : edited.tuner[nTuner - 1].szProfile;
	int i;

	for (i = 0; i < nProfiles; i++)
		if (_stricmp(pProfiles[i].szName, szName) == 0)
			return &pProfiles[i];
	return NULL;
}

// "3.7m C-V #1 [2]  (TBS6908B, device 0)"
static void TunerText(const ARCPROFILE * p, char * szText)
{
	char szModule[MAX_PATH], * sz;

	lstrcpyn(szModule, strstr(p->szModule, "BDASource_") != NULL ? strstr(p->szModule, "BDASource_") + 10 : p->szModule, sizeof(szModule));
	if ((sz = strrchr(szModule, '.')) != NULL)
		*sz = '\0';
	sprintf(szText, "%s  (%s, device %d)", p->szName[0] != '\0' ? p->szName : "Default", szModule, p->nIndex);
}

static int SelectedTuner(HWND hDlg)
{
	return ListView_GetNextItem(GetDlgItem(hDlg, IDC_ARC_TUNERS_LIST), -1, LVNI_SELECTED);
}

static void ShowTuner(HWND hDlg, int nTuner)	// its row
{
	HWND hWndList = GetDlgItem(hDlg, IDC_ARC_TUNERS_LIST);
	const ARCTUNER * p = nTuner > 0 ? &edited.tuner[nTuner - 1] : NULL;
	int nPolarity = p != NULL ? p->nPolarity : edited.nPolarity;
	ARCPROFILE * pProfile = ProfileOf(nTuner);
	char szText[MAX_PATH * 2 + 32];

	if (pProfile != NULL)
		TunerText(pProfile, szText);
	else
		sprintf(szText, "%s  (missing)", p != NULL && p->szProfile[0] != '\0' ? p->szProfile : "Default");
	SetRowText(hWndList, nTuner, 0, szText);
	SetRowText(hWndList, nTuner, 1, szPolarity[nPolarity & 3]);
	sprintf(szText, "%d - %d", p != NULL ? p->nFrom : edited.nFrom, p != NULL ? p->nTo : edited.nTo);
	SetRowText(hWndList, nTuner, 2, nPolarity == SCAN_NONE ? "" : szText);
	SetRowText(hWndList, nTuner, 3, nTuner == edited.nMotor ? "yes" : "");
}

static void ShowSelected(HWND hDlg)
{
	static int nControls[] = {IDC_ARC_POLARITY, IDC_ARC_FROM, IDC_ARC_TO, IDC_ARC_MOTOR};
	int i, nTuner = SelectedTuner(hDlg);

	for (i = 0; i < sizeof(nControls) / sizeof(nControls[0]); i++)
		EnableWindow(GetDlgItem(hDlg, nControls[i]), nTuner != -1);
	EnableWindow(GetDlgItem(hDlg, IDC_ARC_REMOVE), nTuner > 0);
	if (nTuner == -1)
		return;
	fShowingTuner = TRUE;
	SendDlgItemMessage(hDlg, IDC_ARC_POLARITY, CB_SETCURSEL, nTuner > 0 ? edited.tuner[nTuner - 1].nPolarity : edited.nPolarity, 0);
	SetDlgItemInt(hDlg, IDC_ARC_FROM, nTuner > 0 ? edited.tuner[nTuner - 1].nFrom : edited.nFrom, FALSE);
	SetDlgItemInt(hDlg, IDC_ARC_TO, nTuner > 0 ? edited.tuner[nTuner - 1].nTo : edited.nTo, FALSE);
	CheckDlgButton(hDlg, IDC_ARC_MOTOR, nTuner == edited.nMotor ? BST_CHECKED : BST_UNCHECKED);
	fShowingTuner = FALSE;
}

static void ChangeSelected(HWND hDlg)
{
	int nTuner = SelectedTuner(hDlg);
	int nPolarity = (int)SendDlgItemMessage(hDlg, IDC_ARC_POLARITY, CB_GETCURSEL, 0, 0);
	int nFrom = GetDlgItemInt(hDlg, IDC_ARC_FROM, NULL, FALSE), nTo = GetDlgItemInt(hDlg, IDC_ARC_TO, NULL, FALSE);

	if (fShowingTuner || nTuner == -1)
		return;
	if (nTuner > 0)
	{
		edited.tuner[nTuner - 1].nPolarity = nPolarity;
		edited.tuner[nTuner - 1].nFrom = nFrom;
		edited.tuner[nTuner - 1].nTo = nTo;
	}
	else
	{
		edited.nPolarity = nPolarity;
		edited.nFrom = nFrom;
		edited.nTo = nTo;
	}
	ShowTuner(hDlg, nTuner);
}

static void ShowAllTuners(HWND hDlg, int nSelect)
{
	HWND hWndList = GetDlgItem(hDlg, IDC_ARC_TUNERS_LIST), hWndCombo = GetDlgItem(hDlg, IDC_ARC_PROFILE);
	char szText[MAX_PATH * 2 + 32];
	int i, j;

	ListView_DeleteAllItems(hWndList);
	for (i = 0; i <= edited.nTuners; i++)
	{
		LVITEM lvi = {0};

		lvi.iItem = i;
		ListView_InsertItem(hWndList, &lvi);
		ShowTuner(hDlg, i);
	}
	ListView_SetItemState(hWndList, nSelect, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
	// The ones that can be added. Two profiles may be for the same tuner
	SendMessage(hWndCombo, CB_RESETCONTENT, 0, 0);
	for (i = 0; i < nProfiles; i++)
	{
		for (j = 0; j <= edited.nTuners; j++)
		{
			ARCPROFILE * p = ProfileOf(j);

			if (p != NULL && p->nIndex == pProfiles[i].nIndex && _stricmp(p->szModule, pProfiles[i].szModule) == 0)
				break;
		}
		if (j <= edited.nTuners || strstr(pProfiles[i].szModule, "BDASource") == NULL)
			continue;
		TunerText(&pProfiles[i], szText);
		SendMessage(hWndCombo, CB_SETITEMDATA, SendMessage(hWndCombo, CB_ADDSTRING, 0, (LPARAM)szText), i);
	}
	SendMessage(hWndCombo, CB_SETCURSEL, 0, 0);
	EnableWindow(GetDlgItem(hDlg, IDC_ARC_ADD), SendMessage(hWndCombo, CB_GETCOUNT, 0, 0) > 0 && edited.nTuners < ARC_MAX_TUNERS - 1);
	ShowSelected(hDlg);
}

static void AddTuner(HWND hDlg)
{
	HWND hWndCombo = GetDlgItem(hDlg, IDC_ARC_PROFILE);
	int nRow = (int)SendMessage(hWndCombo, CB_GETCURSEL, 0, 0);
	ARCTUNER * p = &edited.tuner[edited.nTuners];
	ARCPROFILE * pProfile;

	if (nRow == CB_ERR || edited.nTuners == ARC_MAX_TUNERS - 1)
		return;
	pProfile = &pProfiles[SendMessage(hWndCombo, CB_GETITEMDATA, nRow, 0)];
	memset(p, 0, sizeof(ARCTUNER));		// a removed one may have been here
	lstrcpyn(p->szProfile, pProfile->szName, sizeof(p->szProfile));
	p->nPolarity = pProfile->nPolarity;	// of its last transponder: an LNB with one connector for each has always the same
	if (pProfile->nLNBFrequency == nOwnLNB && edited.nFrom > 0)
	{
		p->nFrom = edited.nFrom;
		p->nTo = edited.nTo;
		if (edited.nTuners == 0 && edited.nPolarity == SCAN_BOTH)
			edited.nPolarity = p->nPolarity == SCAN_VERTICAL ? SCAN_HORIZONTAL : SCAN_VERTICAL;
	}
	else
		BlindScan_GetRangeOfLNB(pProfile->nLNBFrequency, &p->nFrom, &p->nTo);
	ShowAllTuners(hDlg, ++edited.nTuners);
}

static void RemoveTuner(HWND hDlg)
{
	int nTuner = SelectedTuner(hDlg);

	if (nTuner <= 0)
		return;
	memmove(&edited.tuner[nTuner - 1], &edited.tuner[nTuner], (edited.nTuners - nTuner) * sizeof(ARCTUNER));
	edited.nTuners--;
	if (edited.nMotor == nTuner)
		edited.nMotor = 0;
	else if (edited.nMotor > nTuner)
		edited.nMotor--;
	ShowAllTuners(hDlg, nTuner - 1);
}

static BOOL CheckTuners(HWND hDlg)
{
	char szText[MAX_PATH + 100];
	int i;

	for (i = 0; i <= edited.nTuners; i++)
	{
		int nFrom = i > 0 ? edited.tuner[i - 1].nFrom : edited.nFrom, nTo = i > 0 ? edited.tuner[i - 1].nTo : edited.nTo;
		int nPolarity = i > 0 ? edited.tuner[i - 1].nPolarity : edited.nPolarity;
		const char * szName = i > 0 ? edited.tuner[i - 1].szProfile : v->szProfileName;

		if (nPolarity == SCAN_NONE || (nFrom > 0 && nFrom < nTo))
			continue;
		sprintf(szText, "The range of %s isn't valid.", szName[0] != '\0' ? szName : "Default");
		ListView_SetItemState(GetDlgItem(hDlg, IDC_ARC_TUNERS_LIST), i, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
		MessageBox(hDlg, szText, gszAppName, MB_ICONINFORMATION);
		return FALSE;
	}
	return TRUE;
}

static BOOL CALLBACK TunersDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	static struct { char * szTitle; int nWidth; } column[4] = {{"Tuner", 162}, {"Scans", 34}, {"MHz", 56}, {"Motor", 32}};
	HWND hWndList = GetDlgItem(hDlg, IDC_ARC_TUNERS_LIST);
	int i;

	switch (uMsg)
	{
	case WM_INITDIALOG:
		ListView_SetExtendedListViewStyle(hWndList, LVS_EX_FULLROWSELECT);
		for (i = 0; i < 4; i++)
		{
			LV_COLUMN lvc = {0};
			RECT rc = {0, 0, column[i].nWidth, 1};

			MapDialogRect(hDlg, &rc);
			lvc.mask = LVCF_TEXT | LVCF_WIDTH;
			lvc.cx = rc.right;
			lvc.pszText = column[i].szTitle;
			ListView_InsertColumn(hWndList, i, &lvc);
			SendDlgItemMessage(hDlg, IDC_ARC_POLARITY, CB_ADDSTRING, 0, (LPARAM)szPolarity[i]);
		}
		nOwnLNB = v->ss.nLNBFrequency;
		pProfiles = ArcScan_ListProfiles(&nProfiles);
		// What is saved may be older than the source that is open now
		if (ProfileOf(0) != NULL)
		{
			ARCPROFILE * p = ProfileOf(0);

			lstrcpyn(p->szModule, strrchr(v->szSourceName, '\\') != NULL ? strrchr(v->szSourceName, '\\') + 1 : v->szSourceName, sizeof(p->szModule));
			p->nIndex = v->ss.nSourceIndex;
		}
		ShowAllTuners(hDlg, 0);
		return TRUE;
	case WM_NOTIFY:
		if (((NMHDR *)lParam)->idFrom == IDC_ARC_TUNERS_LIST && ((NMHDR *)lParam)->code == LVN_ITEMCHANGED && (((NMLISTVIEW *)lParam)->uChanged & LVIF_STATE))
			ShowSelected(hDlg);
		return TRUE;
	case WM_COMMAND:
		switch (LOWORD(wParam))
		{
		case IDC_ARC_POLARITY:
			if (HIWORD(wParam) == CBN_SELCHANGE)
				ChangeSelected(hDlg);
			break;
		case IDC_ARC_FROM:
		case IDC_ARC_TO:
			if (HIWORD(wParam) == EN_CHANGE)
				ChangeSelected(hDlg);
			break;
		case IDC_ARC_MOTOR:
			if (SelectedTuner(hDlg) != -1)	// always exactly one
			{
				edited.nMotor = IsDlgButtonChecked(hDlg, IDC_ARC_MOTOR) == BST_CHECKED ? SelectedTuner(hDlg) : 0;
				for (i = 0; i <= edited.nTuners; i++)
					ShowTuner(hDlg, i);
				ShowSelected(hDlg);
			}
			break;
		case IDC_ARC_ADD:
			AddTuner(hDlg);
			break;
		case IDC_ARC_REMOVE:
			RemoveTuner(hDlg);
			break;
		case IDOK:
			if (!CheckTuners(hDlg))
				break;
			// Fall through
		case IDCANCEL:
			EndDialog(hDlg, LOWORD(wParam) == IDOK);
			break;
		}
		return TRUE;
	case WM_DESTROY:
		free(pProfiles);
		pProfiles = NULL;
		nProfiles = 0;
		return TRUE;
	}
	return FALSE;
}

static void TunersButton(HWND hDlg)
{
	Save(hDlg);							// ShowOptions() reads them again
	edited = settings;
	if (DialogBox(v->hInstance, MAKEINTRESOURCE(IDD_ARC_TUNERS), hDlg, TunersDlgProc) != TRUE)
		return;
	ArcScan_SaveSettings(&edited);
	ShowOptions(hDlg);
	ShowSatellites(hDlg);				// they belong to the tuner that moves the dish
}

static void ContextMenu(HWND hDlg, HWND hWnd, int x, int y)
{
	HWND hWndTree = GetDlgItem(hDlg, IDC_ARC_TREE), hWndList = GetDlgItem(hDlg, IDC_ARC_PICTURES);
	HMENU hMenu;
	POINT pt = {x, y};

	if (x == -1 && y == -1)				// from the keyboard
	{
		pt.x = pt.y = 20;
		ClientToScreen(hWnd, &pt);
	}
	else if (hWnd == hWndTree)
	{
		TVHITTESTINFO hit = {0};

		hit.pt = pt;
		ScreenToClient(hWndTree, &hit.pt);
		if (TreeView_HitTest(hWndTree, &hit) != NULL)
			TreeView_SelectItem(hWndTree, hit.hItem);
	}
	if (hWnd == GetDlgItem(hDlg, IDC_ARC_SATELLITES))
	{
		if (settings.nTuners > 0 && !ArcScan_IsRunning() && ListView_GetSelectedCount(hWnd) > 0)
			WithMenu(hDlg, pt.x, pt.y);
		return;
	}
	if ((hWnd != hWndTree && hWnd != hWndList) || GetSelectedItem(hDlg) == -1)
		return;
	EnableButtons(hDlg);
	hMenu = CreatePopupMenu();
	AppendMenu(hMenu, MF_STRING | (IsWindowEnabled(GetDlgItem(hDlg, IDC_ARC_TUNE)) ? 0 : MF_GRAYED), IDC_ARC_TUNE, "Tune");
	AppendMenu(hMenu, MF_STRING, IDC_ARC_IGNORE, "Ignore This Transponder");
	TrackPopupMenu(hMenu, TPM_LEFTALIGN | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hDlg, NULL);
	DestroyMenu(hMenu);
}

// ---- The window ----

static void Place(HWND hDlg, int nID, int x, int y, int nW, int nH)
{
	SetWindowPos(GetDlgItem(hDlg, nID), NULL, x, y, nW, nH, SWP_NOZORDER | SWP_NOCOPYBITS | SWP_NOREDRAW);
}

#define OPTIONS_WIDTH 200				// in the units of dialogs, like the numbers in LayOut()

// The satellites and the options stay at the right edge, what has been found gets the space
static void LayOut(HWND hDlg)
{
	static struct { int nID, x, y, nW, nH; } control[] = {
		{IDC_ARC_ALL, 0, 144, 32, 14}, {IDC_ARC_NONE, 36, 144, 32, 14}, {IDC_ARC_WITH, 72, 144, 50, 14}, {IDC_ARC_COUNT, 127, 141, 73, 8},
		{IDC_ARC_TUNERS, 0, 125, 38, 14}, {IDC_ARC_TUNERS_TEXT, 43, 126, 157, 17},
		{IDC_ARC_LABEL_RANGE, 0, 103, 34, 8}, {IDC_ARC_FROM, 37, 105, 32, 12}, {IDC_ARC_LABEL_TO, 73, 103, 10, 8}, {IDC_ARC_TO, 85, 105, 32, 12}, {IDC_ARC_LABEL_MHZ, 121, 103, 18, 8},
		{IDC_ARC_LABEL_POLARITY, 0, 87, 34, 8}, {IDC_ARC_POLARITY, 37, 89, 48, 60}, {IDC_ARC_LABEL_SPEED, 0, 70, 40, 8}, {IDC_ARC_SPEED, 43, 72, 24, 12},
		{IDC_ARC_LABEL_DEGREES, 71, 70, 90, 8}, {IDC_ARC_PEAK, 0, 57, 160, 10}, {IDC_ARC_START, 0, 42, 50, 14}, {IDC_ARC_STOP, 54, 42, 50, 14}, {IDC_ARC_THERE, 108, 42, 53, 14},
		{IDCANCEL, OPTIONS_WIDTH - 50, 19, 50, 14}};
	RECT rc, rcUnit = {0, 0, 1000, 1000};
	int i, nLeft, nOptions, nW, nTop, nBottom, nSplit;

	GetClientRect(hDlg, &rc);
	MapDialogRect(hDlg, &rcUnit);
#define X(n) MulDiv(n, rcUnit.right, 1000)
#define Y(n) MulDiv(n, rcUnit.bottom, 1000)
	if (rc.right < X(OPTIONS_WIDTH + 100) || rc.bottom < Y(200))
		return;
	nOptions = rc.right - X(OPTIONS_WIDTH + 5);
	Place(hDlg, IDC_ARC_SATELLITES, nOptions, Y(5), X(OPTIONS_WIDTH), rc.bottom - Y(144 + 5 + 4));
	for (i = 0; i < sizeof(control) / sizeof(control[0]); i++)	// y: from the bottom
		Place(hDlg, control[i].nID, nOptions + X(control[i].x), rc.bottom - Y(control[i].y), X(control[i].nW), Y(control[i].nH));
	nLeft = X(5);
	nW = nOptions - X(7) - nLeft;
	Place(hDlg, IDC_ARC_STATUS, nLeft, Y(5), nW, Y(8));
	Place(hDlg, IDC_ARC_PROGRESS, nLeft, Y(16), nW, Y(7));
	nTop = Y(28);
	nBottom = rc.bottom - Y(24);
	nSplit = nTop + (nBottom - nTop) * 45 / 100;
	Place(hDlg, IDC_ARC_TREE, nLeft, nTop, nW, nSplit - nTop - Y(4));
	Place(hDlg, IDC_ARC_PICTURES, nLeft, nSplit, nW, nBottom - nSplit);
	Place(hDlg, IDC_ARC_TUNE, nLeft, rc.bottom - Y(19), X(50), Y(14));
	Place(hDlg, IDC_ARC_IGNORE, nLeft + X(54), rc.bottom - Y(19), X(50), Y(14));
	Place(hDlg, IDC_ARC_IGNORED, nLeft + X(108), rc.bottom - Y(19), X(62), Y(14));
#undef X
#undef Y
	ListView_Arrange(GetDlgItem(hDlg, IDC_ARC_PICTURES), LVA_DEFAULT);
	// Everything at once: Windows left pieces of the old places behind when it moved them one by one
	RedrawWindow(hDlg, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
}

static BOOL CALLBACK ArcDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	switch (uMsg)
	{
	case WM_INITDIALOG:
		{
			HWND hWndList = GetDlgItem(hDlg, IDC_ARC_SATELLITES), hWndPictures = GetDlgItem(hDlg, IDC_ARC_PICTURES);
			HDC hDC = GetDC(hDlg);
			LV_COLUMN lvc = {0};
			int i, nDPI = GetDeviceCaps(hDC, LOGPIXELSX);

			ReleaseDC(hDlg, hDC);
			hDlgArc = hDlg;
			SendMessage(hDlg, WM_SETICON, ICON_BIG, (LPARAM)v->hDialogIcon);
			ListView_SetExtendedListViewStyle(hWndList, LVS_EX_FULLROWSELECT | LVS_EX_CHECKBOXES | LVS_EX_DOUBLEBUFFER);
			lvc.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
			lvc.cx = 100;				// see SetColumns()
			lvc.pszText = "Satellite";
			ListView_InsertColumn(hWndList, 0, &lvc);
			lvc.fmt = LVCFMT_RIGHT;
			lvc.pszText = "Pos.";
			ListView_InsertColumn(hWndList, 1, &lvc);
			lvc.fmt = LVCFMT_LEFT;
			lvc.pszText = "Not Scanned By";
			ListView_InsertColumn(hWndList, 2, &lvc);
			nImageWidth = MulDiv(PICTURE_WIDTH, nDPI, 96);
			nImageHeight = MulDiv(PICTURE_HEIGHT, nDPI, 96);
			hImages = ImageList_Create(nImageWidth, nImageHeight, ILC_COLOR24, 16, 64);
			ListView_SetExtendedListViewStyle(hWndPictures, LVS_EX_DOUBLEBUFFER);
			ListView_SetImageList(hWndPictures, hImages, LVSIL_NORMAL);
			ListView_SetIconSpacing(hWndPictures, nImageWidth + MulDiv(12, nDPI, 96), nImageHeight + MulDiv(40, nDPI, 96));
			ListView_EnableGroupView(hWndPictures, TRUE);
			Text_SetTreeFont(GetDlgItem(hDlg, IDC_ARC_TREE));
			for (i = 0; i < 4; i++)
				SendDlgItemMessage(hDlg, IDC_ARC_POLARITY, CB_ADDSTRING, 0, (LPARAM)szPolarity[i]);
			LayOut(hDlg);
			ShowOptions(hDlg);
			ShowSatellites(hDlg);
			nShownVersion = nShownRun = nShownRunning = -1;
			Update(hDlg);
			SetTimer(hDlg, 1, 250, NULL);
		}
		return TRUE;
	case WM_TIMER:
		Update(hDlg);
		TuneOther(hDlg);
		return TRUE;
	case WM_ACTIVATE:
		if (LOWORD(wParam) != WA_INACTIVE && hDlgArc != NULL)
			Refresh(hDlg);
		return FALSE;
	case WM_SIZE:
		if (wParam != SIZE_MINIMIZED)
			LayOut(hDlg);
		return TRUE;
	case WM_GETMINMAXINFO:
		{
			RECT rc = {0, 0, 480, 260};

			MapDialogRect(hDlg, &rc);
			((MINMAXINFO *)lParam)->ptMinTrackSize.x = rc.right;
			((MINMAXINFO *)lParam)->ptMinTrackSize.y = rc.bottom;
		}
		return TRUE;
	case WM_CONTEXTMENU:
		ContextMenu(hDlg, (HWND)wParam, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
		return TRUE;
	case WM_NOTIFY:
		{
			NMHDR * pHeader = (NMHDR *)lParam;

			if (pHeader->idFrom == IDC_ARC_SATELLITES && pHeader->code == LVN_ITEMCHANGED && !fFilling && (((NMLISTVIEW *)lParam)->uChanged & LVIF_STATE))
			{
				CountSatellites(hDlg);
				EnableButtons(hDlg);
			}
			else if (pHeader->idFrom == IDC_ARC_TREE && pHeader->code == TVN_SELCHANGED)
			{
				if (!fSelecting)
					SelectPictureOf(hDlg, GetSelectedItem(hDlg));
				EnableButtons(hDlg);
			}
			else if (pHeader->idFrom == IDC_ARC_TREE && pHeader->code == NM_DBLCLK)
			{
				HTREEITEM hItem = TreeView_GetSelection(pHeader->hwndFrom);
				TVITEM tvi = {0};

				tvi.mask = TVIF_PARAM;
				tvi.hItem = hItem;
				if (hItem != NULL && TreeView_GetItem(pHeader->hwndFrom, &tvi) && (tvi.lParam & NODE_ITEM))
				{
					TuneButton(hDlg);
					SetWindowLongPtr(hDlg, DWLP_MSGRESULT, TRUE);	// it doesn't open the node
				}
			}
			else if (pHeader->idFrom == IDC_ARC_PICTURES && pHeader->code == LVN_ITEMCHANGED)
			{
				NMLISTVIEW * p = (NMLISTVIEW *)lParam;

				if (!fSelecting && (p->uNewState & LVIS_SELECTED) && !(p->uOldState & LVIS_SELECTED))
				{
					SelectNodeOf(hDlg, p->iItem);
					EnableButtons(hDlg);
				}
			}
			else if (pHeader->idFrom == IDC_ARC_PICTURES && pHeader->code == NM_DBLCLK && ((NMITEMACTIVATE *)lParam)->iItem != -1)
				TuneButton(hDlg);
			else if (pHeader->idFrom == IDC_ARC_PICTURES && pHeader->code == NM_CUSTOMDRAW && Dark_IsOn())
			{
				SetWindowLongPtr(hDlg, DWLP_MSGRESULT, DrawGroup((NMLVCUSTOMDRAW *)lParam));
			}
		}
		return TRUE;
	case WM_COMMAND:
		switch (LOWORD(wParam))
		{
		case IDC_ARC_START:
			StartButton(hDlg);
			break;
		case IDC_ARC_STOP:
			BlindScan_Stop();
			Update(hDlg);
			break;
		case IDC_ARC_THERE:
			ArcScan_DishIsThere();
			break;
		case IDC_ARC_ALL:
			CheckAll(hDlg, TRUE);
			break;
		case IDC_ARC_NONE:
			CheckAll(hDlg, FALSE);
			break;
		case IDC_ARC_TUNE:
			TuneButton(hDlg);
			break;
		case IDC_ARC_IGNORE:
			IgnoreButton(hDlg);
			break;
		case IDC_ARC_WITH:
			{
				RECT rc;

				GetWindowRect(GetDlgItem(hDlg, IDC_ARC_WITH), &rc);
				WithMenu(hDlg, rc.left, rc.bottom);
			}
			break;
		case IDC_ARC_TUNERS:
			TunersButton(hDlg);
			break;
		case IDC_ARC_IGNORED:
			DialogBox(v->hInstance, MAKEINTRESOURCE(IDD_ARC_IGNORED), hDlg, IgnoredDlgProc);
			Update(hDlg);
			break;
		case IDCANCEL:
			SendMessage(hDlg, WM_CLOSE, 0, 0);
			break;
		}
		return TRUE;
	case WM_CLOSE:
		if (ArcScan_IsRunning())
		{
			if (!Confirm(hDlg, "The scan is still running. Do you want to stop it?"))
				return TRUE;
			BlindScan_Stop();			// what has been found stays for the next time
		}
		DestroyWindow(hDlg);
		return TRUE;
	case WM_DESTROY:
		KillTimer(hDlg, 1);
		if (!IsIconic(hDlg) && !IsZoomed(hDlg))
		{
			RECT rc;

			GetWindowRect(hDlg, &rc);
			settings.nWindow[0] = rc.left;
			settings.nWindow[1] = rc.top;
			settings.nWindow[2] = rc.right - rc.left;
			settings.nWindow[3] = rc.bottom - rc.top;
		}
		Save(hDlg);
		hDlgArc = NULL;
		nOther = -1;
		ListView_SetImageList(GetDlgItem(hDlg, IDC_ARC_PICTURES), NULL, LVSIL_NORMAL);
		ImageList_Destroy(hImages);
		hImages = NULL;
		return TRUE;
	}
	return FALSE;
}

void ArcScan_Show(HWND hWnd)
{
	int nResult = BlindScan_IsSupported();

	if (hDlgArc != NULL)
	{
		if (IsIconic(hDlgArc))
			ShowWindow(hDlgArc, SW_RESTORE);
		SetForegroundWindow(hDlgArc);
		return;
	}
	if (nResult == SCAN_NOT_SUPPORTED)
	{
		ShowError(hWnd, nResult);
		return;
	}
	if (CreateDialog(v->hInstance, MAKEINTRESOURCE(IDD_ARC_SCAN), hWnd, ArcDlgProc) == NULL)
		return;
	if (settings.nWindow[2] > 0 && settings.nWindow[3] > 0)
	{
		int nX = settings.nWindow[0], nY = settings.nWindow[1];

		ValidateWindowXY(&nX, &nY);
		SetWindowPos(hDlgArc, NULL, nX, nY, settings.nWindow[2], settings.nWindow[3], SWP_NOZORDER);
	}
	ShowWindow(hDlgArc, SW_SHOW);
}

void ArcScan_Close()
{
	if (hDlgArc != NULL)
		DestroyWindow(hDlgArc);
	ArcLink_Close();
	ArcPicture_Close();
}

void ArcScan_SaveWindow()
{
	if (hDlgArc != NULL && !ArcScan_IsRunning())
		Save(hDlgArc);
}

void ArcScan_SettingsChanged()
{
	if (hDlgArc == NULL || ArcScan_IsRunning())
		return;
	ShowOptions(hDlgArc);
	ShowSatellites(hDlgArc);
	EnableButtons(hDlgArc);
}

BOOL ArcScan_DialogMessage(MSG * pMsg)
{
	return hDlgArc != NULL && (pMsg->hwnd == hDlgArc || IsChild(hDlgArc, pMsg->hwnd)) && IsDialogMessage(hDlgArc, pMsg);
}
