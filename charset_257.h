// charset_257.h - the character sets of DVB text (EN 300 468 annex A), after TSReader 2.8.57
//
// Names and event texts are kept as they are sent, without the bytes that select the character
// set; those give the "character set" next to them. The sets that need more than one byte for a
// character are kept as UTF-8. Text for the screen is made with Text_UTF8() and goes through the
// functions that take "mixed" text: UTF-8, where bytes that aren't UTF-8 are Windows characters.
#ifndef CHARSET_257_H
#define CHARSET_257_H

#define CHARSET_DEFAULT 0
#define CHARSET_UCS2 0x11
#define CHARSET_KSX1001 0x12
#define CHARSET_GB2312 0x13
#define CHARSET_BIG5 0x14				// the Big5 part of ISO 10646, two bytes for a character
#define CHARSET_UTF8 0x15
#define CHARSET_FREESAT 0x1f
#define CHARSET_8859 0x100				// plus the part of ISO 8859
#define CHARSET_ARIB 0x200
#define CHARSET_6937 0x201

// Copies text of a descriptor and returns its character set
int Text_Store(char * szOutput, int nOutputSize, BYTE * pText, int nLength);
// Adds a part of a text that comes in several descriptors. *pnCharSet is the set of what is there
void Text_Append(char * szOutput, int nOutputSize, int * pnCharSet, BYTE * pText, int nLength);
// After tuning: the ISDB text isn't known to be ARIB text yet
void Text_Reset();

// Stored text as Unicode, free it with LocalFree
WCHAR * Text_ToWide(char * szText, int nCharSet);
// These return one of a number of buffers that are used in turn
char * Text_UTF8(char * szText, int nCharSet);
// For file names, titles and the charts. UTF-8 if Windows doesn't have the characters
char * Text_ANSI(char * szText, int nCharSet);
char * Text_Descriptor(BYTE * pText, int nLength);
char * Text_ShortName(int nProgramNumber);		// "" if there's no such channel
char * Text_LongName(int nProgramNumber);
char * Text_ShortNameANSI(int nProgramNumber);
// Like lstrcpyn, but not with half of a UTF-8 character at the end
void Text_Copy(char * szOutput, int nOutputSize, char * szText);
BOOL Text_Contains(char * szText, int nCharSet, char * szSearch);

// Functions that take mixed text
WCHAR * Mixed_ToWide(char * szText, int nLength);	// free it with LocalFree
char * Mixed_ToHTML(char * szText, BOOL fUTF8);		// the same. Otherwise ISO 8859-1 and entities
void Mixed_SetWindowText(HWND hWnd, char * szText);
void Mixed_SetDetails(HWND hDlg, char * szText);	// IDC_SI_TEXT
HTREEITEM Mixed_InsertTreeItem(HWND hWndTree, TV_INSERTSTRUCT * ptvins);
void Mixed_SetTreeItemText(HWND hWndTree, HTREEITEM hItem, char * szText);
BOOL Mixed_TextOut(HDC hDC, int x, int y, char * szText, int nLength);
BOOL Mixed_GetTextExtent(HDC hDC, char * szText, int nLength, SIZE * pSize);
int Mixed_DrawText(HDC hDC, char * szText, int nLength, RECT * prc, UINT nFormat);
void Mixed_CutLast(char * szText);					// removes the last character
void Mixed_FitWidth(HDC hDC, char * szText, int nWidth);

// Makes the details window one that can show all characters. Before it's subclassed
HWND Text_CreateDetailsWindow(HWND hDlg);
// A font with the characters of all languages in place of the bitmap font of the dialog
void Text_SetTreeFont(HWND hWndTree);
void Text_OptionsDialog(HWND hWnd);

#endif
