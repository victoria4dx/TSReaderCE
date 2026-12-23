// charset_257.c - the character sets of DVB text (EN 300 468 annex A), after TSReader 2.8.57
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include "TSReader.h"
#include "resource.h"
#include "util.h"
#include "charset_257.h"

extern PVARIABLES v;
extern char gszAppName[];

#define MAX_TEXT 16384

// Windows doesn't have these two, from 0xa0 on. 0 is a character that isn't used
static const WCHAR w8859_10[96] =
{
	0x00a0, 0x0104, 0x0112, 0x0122, 0x012a, 0x0128, 0x0136, 0x00a7, 0x013b, 0x0110, 0x0160, 0x0166,
	0x017d, 0x00ad, 0x016a, 0x014a, 0x00b0, 0x0105, 0x0113, 0x0123, 0x012b, 0x0129, 0x0137, 0x00b7,
	0x013c, 0x0111, 0x0161, 0x0167, 0x017e, 0x2015, 0x016b, 0x014b, 0x0100, 0x00c1, 0x00c2, 0x00c3,
	0x00c4, 0x00c5, 0x00c6, 0x012e, 0x010c, 0x00c9, 0x0118, 0x00cb, 0x0116, 0x00cd, 0x00ce, 0x00cf,
	0x00d0, 0x0145, 0x014c, 0x00d3, 0x00d4, 0x00d5, 0x00d6, 0x0168, 0x00d8, 0x0172, 0x00da, 0x00db,
	0x00dc, 0x00dd, 0x00de, 0x00df, 0x0101, 0x00e1, 0x00e2, 0x00e3, 0x00e4, 0x00e5, 0x00e6, 0x012f,
	0x010d, 0x00e9, 0x0119, 0x00eb, 0x0117, 0x00ed, 0x00ee, 0x00ef, 0x00f0, 0x0146, 0x014d, 0x00f3,
	0x00f4, 0x00f5, 0x00f6, 0x0169, 0x00f8, 0x0173, 0x00fa, 0x00fb, 0x00fc, 0x00fd, 0x00fe, 0x0138
};
static const WCHAR w8859_14[96] =
{
	0x00a0, 0x1e02, 0x1e03, 0x00a3, 0x010a, 0x010b, 0x1e0a, 0x00a7, 0x1e80, 0x00a9, 0x1e82, 0x1e0b,
	0x1ef2, 0x00ad, 0x00ae, 0x0178, 0x1e1e, 0x1e1f, 0x0120, 0x0121, 0x1e40, 0x1e41, 0x00b6, 0x1e56,
	0x1e81, 0x1e57, 0x1e83, 0x1e60, 0x1ef3, 0x1e84, 0x1e85, 0x1e61, 0x00c0, 0x00c1, 0x00c2, 0x00c3,
	0x00c4, 0x00c5, 0x00c6, 0x00c7, 0x00c8, 0x00c9, 0x00ca, 0x00cb, 0x00cc, 0x00cd, 0x00ce, 0x00cf,
	0x0174, 0x00d1, 0x00d2, 0x00d3, 0x00d4, 0x00d5, 0x00d6, 0x1e6a, 0x00d8, 0x00d9, 0x00da, 0x00db,
	0x00dc, 0x00dd, 0x0176, 0x00df, 0x00e0, 0x00e1, 0x00e2, 0x00e3, 0x00e4, 0x00e5, 0x00e6, 0x00e7,
	0x00e8, 0x00e9, 0x00ea, 0x00eb, 0x00ec, 0x00ed, 0x00ee, 0x00ef, 0x0175, 0x00f1, 0x00f2, 0x00f3,
	0x00f4, 0x00f5, 0x00f6, 0x1e6b, 0x00f8, 0x00f9, 0x00fa, 0x00fb, 0x00fc, 0x00fd, 0x0177, 0x00ff
};
// ISO 6937 with the Euro sign of DVB. 0xc1 to 0xcf are the accents, they come before the letter
static const WCHAR w6937[96] =
{
	0x00a0, 0x00a1, 0x00a2, 0x00a3, 0x20ac, 0x00a5, 0x0000, 0x00a7, 0x00a4, 0x2018, 0x201c, 0x00ab,
	0x2190, 0x2191, 0x2192, 0x2193, 0x00b0, 0x00b1, 0x00b2, 0x00b3, 0x00d7, 0x00b5, 0x00b6, 0x00b7,
	0x00f7, 0x2019, 0x201d, 0x00bb, 0x00bc, 0x00bd, 0x00be, 0x00bf, 0x0000, 0x0000, 0x0000, 0x0000,
	0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x2015, 0x00b9, 0x00ae, 0x00a9, 0x2122, 0x266a, 0x00ac, 0x00a6, 0x0000, 0x0000, 0x0000, 0x0000,
	0x215b, 0x215c, 0x215d, 0x215e, 0x2126, 0x00c6, 0x0110, 0x00aa, 0x0126, 0x0000, 0x0132, 0x013f,
	0x0141, 0x00d8, 0x0152, 0x00ba, 0x00de, 0x0166, 0x014a, 0x0149, 0x0138, 0x00e6, 0x0111, 0x00f0,
	0x0127, 0x0131, 0x0133, 0x0140, 0x0142, 0x00f8, 0x0153, 0x00df, 0x00fe, 0x0167, 0x014b, 0x00ad
};
static const WCHAR w6937Accents[16] =
{
	0, 0x0300, 0x0301, 0x0302, 0x0303, 0x0304, 0x0306, 0x0307, 0x0308, 0, 0x030a, 0x0327, 0, 0x030b, 0x0328, 0x030c
};

// The list of the options dialog, the setting is the index + 1
static const struct
{
	char * szName;
	int nCharSet;
} forcedsets[] =
{
	{"ISO/IEC 8859-1 (West European)", CHARSET_8859 | 1},
	{"ISO/IEC 8859-2 (East European)", CHARSET_8859 | 2},
	{"ISO/IEC 8859-3 (South European)", CHARSET_8859 | 3},
	{"ISO/IEC 8859-4 (North and North-East European)", CHARSET_8859 | 4},
	{"ISO/IEC 8859-5 (Latin/Cyrillic)", CHARSET_8859 | 5},
	{"ISO/IEC 8859-6 (Latin/Arabic)", CHARSET_8859 | 6},
	{"ISO/IEC 8859-7 (Latin/Greek)", CHARSET_8859 | 7},
	{"ISO/IEC 8859-8 (Latin/Hebrew)", CHARSET_8859 | 8},
	{"ISO/IEC 8859-9 (West European & Turkish)", CHARSET_8859 | 9},
	{"ISO/IEC 8859-10 (North European)", CHARSET_8859 | 10},
	{"ISO/IEC 8859-11 (Thai)", CHARSET_8859 | 11},
	{"ISO/IEC 8859-13 (Baltic)", CHARSET_8859 | 13},
	{"ISO/IEC 8859-14 (Celtic)", CHARSET_8859 | 14},
	{"ISO/IEC 8859-15 (West European)", CHARSET_8859 | 15},
	{"ARIB Set (ISDB Japan)", CHARSET_ARIB},
	{"ISO 10646 (UTF-8 coded Unicode)", CHARSET_UTF8},
	{"ISO 10646 (UCS-2 coded Unicode)", CHARSET_UCS2},
	{"ISO 10646 Big 5 (Traditional Chinese)", CHARSET_BIG5},
	{"KSX-1001 (Korean)", CHARSET_KSX1001},
	{"GB2312 (Simplified Chinese)", CHARSET_GB2312},
	{"ISO/IEC 6937", CHARSET_6937}
};
#define FORCED_SETS (sizeof(forcedsets) / sizeof(forcedsets[0]))

typedef int (__cdecl * ARIBTOSTRING)(WCHAR * szOutput, int nOutputSize, BYTE * pText, int nLength);
static ARIBTOSTRING ARIBToString;
static BOOL fARIBSeen;

// ---- Freesat ----

// The tables are text files next to the program: character before, bits, character
typedef struct _tagFreesatCode
{
	DWORD dwBits;
	BYTE bLength;
	BYTE bNext;
} FREESATCODE;

static FREESATCODE * pFreesatCodes[2][256];
static int nFreesatCodes[2][256];
static CRITICAL_SECTION csLoad;
static LONG nLoadState;					// 1 while the critical section is set up, 2 after that
static BOOL fFreesatLoaded, fARIBLoaded;

static void EnterLoad()
{
	if (InterlockedCompareExchange(&nLoadState, 1, 0) == 0)
	{
		InitializeCriticalSection(&csLoad);
		InterlockedExchange(&nLoadState, 2);
	}
	while (InterlockedCompareExchange(&nLoadState, 2, 2) != 2)
		Sleep(1);
	EnterCriticalSection(&csLoad);
}

static BOOL FreesatCharacter(char * szName, BYTE * pbCharacter)
{
	unsigned int n;

	if (strcmp(szName, "START") == 0 || strcmp(szName, "STOP") == 0)
		*pbCharacter = 0;
	else if (strcmp(szName, "ESCAPE") == 0)
		*pbCharacter = 1;
	else if (sscanf(szName, "0x%02x", &n) == 1)
		*pbCharacter = (BYTE)n;
	else if (szName[0] != '\0')
		*pbCharacter = (BYTE)szName[0];
	else
		return FALSE;
	return TRUE;
}

static void LoadFreesatTable(int nTable)
{
	char szFilename[MAX_PATH + 16], szLine[256];
	FILE * f;

	GetModuleFileName(NULL, szFilename, MAX_PATH);
	if (strrchr(szFilename, '\\') != NULL)
		strrchr(szFilename, '\\')[1] = '\0';
	wsprintf(szFilename + lstrlen(szFilename), "freesat.t%d", nTable + 1);
	f = fopen(szFilename, "r");
	if (f == NULL)
	{
		OutputDebugString("TSReader: Freesat table is missing\n");
		return;
	}
	while (fgets(szLine, sizeof(szLine), f) != NULL)
	{
		// A colon itself is written as 0x3a
		char * szBits = szLine[0] == '#' ? NULL : strchr(szLine, ':');
		char * szNext = szBits == NULL ? NULL : strchr(szBits + 1, ':');
		char * szEnd = szNext == NULL ? NULL : strchr(szNext + 1, ':');
		BYTE bBefore;
		FREESATCODE code;
		FREESATCODE * pNew;
		int i;

		if (szEnd == NULL)
			continue;
		*szBits++ = *szNext++ = *szEnd = '\0';
		memset(&code, 0, sizeof(code));
		if (!FreesatCharacter(szLine, &bBefore) || !FreesatCharacter(szNext, &code.bNext) || strlen(szBits) > 32)
			continue;
		for (i = 0; szBits[i] != '\0'; i++)
		{
			if (szBits[i] == '1')
				code.dwBits |= 0x80000000 >> i;
		}
		code.bLength = (BYTE)i;
		if (i == 0)
			continue;
		pNew = realloc(pFreesatCodes[nTable][bBefore], (nFreesatCodes[nTable][bBefore] + 1) * sizeof(FREESATCODE));
		if (pNew == NULL)
			break;
		pNew[nFreesatCodes[nTable][bBefore]++] = code;
		pFreesatCodes[nTable][bBefore] = pNew;
	}
	fclose(f);
}

// Returns the length of the text. pText starts with 0x1f and the table
static int DecodeFreesat(BYTE * pText, int nLength, char * szOutput, int nOutputSize)
{
	int nTable = pText[1] - 1, nBit = 16, nBits = nLength * 8, nOutput = 0;
	BYTE bBefore = 0;

	EnterLoad();
	if (!fFreesatLoaded)
	{
		LoadFreesatTable(0);
		LoadFreesatTable(1);
		fFreesatLoaded = TRUE;
	}
	LeaveCriticalSection(&csLoad);

	while (nBit < nBits && nOutput < nOutputSize - 1)
	{
		DWORD dwNext = 0;
		int i;

		for (i = 0; i < 32; i++)
		{
			if (nBit + i < nBits && pText[(nBit + i) >> 3] & (0x80 >> ((nBit + i) & 7)))
				dwNext |= 0x80000000 >> i;
		}
		if (bBefore == 1)
		{
			// Characters that aren't in the table are written out, until one that is below 0x80
			BYTE b = (BYTE)(dwNext >> 24);

			nBit += 8;
			if (b == 0 || nBit > nBits)
				break;
			szOutput[nOutput++] = (char)b;
			if (b < 0x80)
				bBefore = b;
		}
		else
		{
			FREESATCODE * pCode = pFreesatCodes[nTable][bBefore];

			for (i = 0; i < nFreesatCodes[nTable][bBefore]; i++, pCode++)
			{
				if (((dwNext ^ pCode->dwBits) >> (32 - pCode->bLength)) == 0)
					break;
			}
			if (i == nFreesatCodes[nTable][bBefore])
				break;
			nBit += pCode->bLength;
			bBefore = pCode->bNext;
			if (bBefore == 0 || nBit > nBits)
				break;
			if (bBefore != 1)
				szOutput[nOutput++] = (char)bBefore;
		}
	}
	szOutput[nOutput] = '\0';
	return nOutput;
}

// ---- Conversion ----

static int ForcedCharSet()
{
	return v->nForcedCharacterSet >= 1 && v->nForcedCharacterSet <= FORCED_SETS ? forcedsets[v->nForcedCharacterSet - 1].nCharSet : 0;
}

static BOOL HasARIB()
{
	EnterLoad();
	if (!fARIBLoaded)
	{
		HMODULE hARIB = LoadLibrary("TSReader_ARIBStrings.dll");

		if (hARIB != NULL)
			ARIBToString = (ARIBTOSTRING)GetProcAddress(hARIB, "TSReader_ARIBToString");
		fARIBLoaded = TRUE;
	}
	LeaveCriticalSection(&csLoad);
	return ARIBToString != NULL;
}

void Text_Reset()
{
	fARIBSeen = FALSE;
}

// What the first bytes select, and how many they are
static int SelectedCharSet(BYTE * pText, int nLength, int * pnSelector)
{
	*pnSelector = 0;
	if (nLength < 1 || pText[0] >= 0x20)
		return CHARSET_DEFAULT;
	*pnSelector = 1;
	if (pText[0] == 0x10)
	{
		*pnSelector = min(nLength, 3);
		return nLength >= 3 && pText[1] == 0 && pText[2] >= 1 && pText[2] <= 15 ? CHARSET_8859 | pText[2] : CHARSET_DEFAULT;
	}
	if (pText[0] >= 0x01 && pText[0] <= 0x0b)
		return CHARSET_8859 | (pText[0] + 4);
	if (pText[0] >= CHARSET_UCS2 && pText[0] <= CHARSET_UTF8)
		return pText[0];
	if (pText[0] == CHARSET_FREESAT)
	{
		if (nLength >= 2 && (pText[1] == 1 || pText[1] == 2))
			return CHARSET_FREESAT;
		*pnSelector = min(nLength, 2);				// encoding_type_id
	}
	return CHARSET_DEFAULT;
}

static BOOL IsARIBText(BYTE * pText, int nLength)
{
	int i;

	if (v->fIgnoreARIBCharacters)
		return FALSE;
	if (v->fISDB && fARIBSeen)
		return HasARIB();
	for (i = 0; i < nLength; i++)
	{
		if (pText[i] == 0x0e || pText[i] == 0x0f || pText[i] == 0x19 || pText[i] == 0x1b || pText[i] == 0x1d)
		{
			if (v->fISDB)
				fARIBSeen = TRUE;
			return HasARIB();
		}
	}
	return FALSE;
}

// Returns the number of characters. The control codes are emphasis and the end of a line
static int ToWide(BYTE * pText, int nLength, int nCharSet, WCHAR * szOutput, int nOutputSize)
{
	int i, n = 0;
	int nCodePage = 0;

	nOutputSize--;									// for the end
	switch (nCharSet)
	{
	case CHARSET_ARIB:
		if (HasARIB() && nLength > 0)
		{
			n = ARIBToString(szOutput, nOutputSize, pText, nLength);
			n = max(0, min(n, nOutputSize));
		}
		szOutput[n] = 0;
		return n;
	case CHARSET_UCS2:
	case CHARSET_BIG5:
		for (i = 0; i + 1 < nLength && n < nOutputSize; i += 2)
		{
			WCHAR c = pText[i] << 8 | pText[i + 1];

			if (c == 0xe08a)
				c = ' ';
			if (c >= 0x20 && !(c >= 0x7f && c < 0xa0) && !(c >= 0xe080 && c < 0xe0a0) && c < 0xfffe)
				szOutput[n++] = c;
		}
		szOutput[n] = 0;
		return n;
	case CHARSET_UTF8:		nCodePage = CP_UTF8; break;
	case CHARSET_KSX1001:	nCodePage = 949; break;
	case CHARSET_GB2312:	nCodePage = 936; break;
	}
	if (nCodePage != 0)
	{
		int nWide = nLength > 0 ? MultiByteToWideChar(nCodePage, 0, (char *)pText, nLength, szOutput, nOutputSize) : 0;

		for (i = 0; i < nWide; i++)
		{
			WCHAR c = szOutput[i];

			if (c == 0xe08a || c == 0x8a)
				c = ' ';
			if ((c >= 0x20 || c == '\r' || c == '\n' || c == '\t') && !(c >= 0x7f && c < 0xa0) && !(c >= 0xe080 && c < 0xe0a0))
				szOutput[n++] = c;
		}
		szOutput[n] = 0;
		return n;
	}

	if (nCharSet & CHARSET_8859)
	{
		nCodePage = 28590 + (nCharSet & 0xff);
		if (nCodePage == 28601)
			nCodePage = 874;						// ISO 8859-11 is the Windows Thai page without its additions
	}
	for (i = 0; i < nLength && n < nOutputSize; i++)
	{
		BYTE b = pText[i];
		WCHAR c = b;

		if (b < 0x20)
		{
			if (b != '\r' && b != '\n' && b != '\t')
				continue;
		}
		else if (b == 0x7f || b == 0x86 || b == 0x87)
			continue;
		else if (b == 0x8a)
			c = ' ';
		else if (b >= 0x80 && b < 0xa0)
		{
			// Unused in all of them. Some send Windows characters
			if (nCharSet != CHARSET_DEFAULT || MultiByteToWideChar(1252, 0, (char *)&b, 1, &c, 1) != 1 || c < 0xa0)
				continue;
		}
		else if (b >= 0xa0)
		{
			if (nCharSet == CHARSET_6937)
			{
				WCHAR wAccent = b >= 0xc0 && b < 0xd0 ? w6937Accents[b & 0x0f] : 0;

				c = w6937[b - 0xa0];
				if (wAccent != 0 && i + 1 < nLength && pText[i + 1] > 0x20 && pText[i + 1] < 0x7f && n + 1 < nOutputSize)
				{
					WCHAR wPair[2], wSingle[4];

					wPair[0] = pText[++i];
					wPair[1] = wAccent;
					if (FoldStringW(MAP_PRECOMPOSED, wPair, 2, wSingle, 4) == 1)
						c = wSingle[0];
					else
					{
						szOutput[n++] = wPair[0];
						c = wAccent;
					}
				}
			}
			else if (nCodePage == 28600)
				c = w8859_10[b - 0xa0];
			else if (nCodePage == 28604)
				c = w8859_14[b - 0xa0];
			else if (nCodePage != 0 && nCodePage != 28591)
			{
				if (MultiByteToWideChar(nCodePage, MB_ERR_INVALID_CHARS, (char *)&b, 1, &c, 1) != 1 || (c >= 0xe000 && c < 0xf900))
					c = 0;
				// Windows has the first edition of these two
				if (nCodePage == 28597 && b <= 0xaa)
					c = b == 0xa1 ? 0x2018 : b == 0xa2 ? 0x2019 : b == 0xa4 ? 0x20ac : b == 0xa5 ? 0x20af : b == 0xaa ? 0x037a : c;
				else if (nCodePage == 28598 && b >= 0xaf)
					c = b == 0xaf ? 0x00af : b == 0xfd ? 0x200e : b == 0xfe ? 0x200f : c;
			}
			if (c == 0)
				continue;
		}
		szOutput[n++] = c;
	}
	szOutput[n] = 0;
	return n;
}

// Leaves out the characters that don't fit
static void StoreUTF8(char * szOutput, int nOutputSize, WCHAR * szText)
{
	int nLength = nOutputSize > 1 ? lstrlenW(szText) : 0;
	int n = 0;

	while (nLength > 0 && (n = WideCharToMultiByte(CP_UTF8, 0, szText, nLength, szOutput, nOutputSize - 1, NULL, NULL)) == 0)
	{
		nLength--;
		if (nLength > 0 && szText[nLength - 1] >= 0xd800 && szText[nLength - 1] < 0xdc00)
			nLength--;
	}
	szOutput[n] = '\0';
}

int Text_Store(char * szOutput, int nOutputSize, BYTE * pText, int nLength)
{
	int nSelector;
	int nCharSet = SelectedCharSet(pText, nLength, &nSelector);
	int nForced = ForcedCharSet();
	int i, n = 0;
	WCHAR szWide[MAX_TEXT / 8];						// a descriptor has 255 bytes, Freesat text gets longer

	szOutput[0] = '\0';
	if (nLength < 1)
		return CHARSET_DEFAULT;

	if (nCharSet == CHARSET_FREESAT)
	{
		char szText[MAX_TEXT / 8];

		nLength = DecodeFreesat(pText, nLength, szText, sizeof(szText));
		ToWide((BYTE *)szText, nLength, CHARSET_DEFAULT, szWide, MAX_TEXT / 8);
		StoreUTF8(szOutput, nOutputSize, szWide);
		return CHARSET_UTF8;
	}
	if (nForced != 0)
		nCharSet = nForced;
	else if (nCharSet == CHARSET_DEFAULT && IsARIBText(pText, nLength))
		nCharSet = CHARSET_ARIB;
	else if (nCharSet & CHARSET_8859 && IsARIBText(pText + nSelector, nLength - nSelector))
		nCharSet = CHARSET_ARIB;					// the selector itself can have codes of ARIB

	switch (nCharSet)
	{
	case CHARSET_ARIB:
		nSelector = 0;
	case CHARSET_UCS2:
	case CHARSET_BIG5:
	case CHARSET_KSX1001:
	case CHARSET_GB2312:
		ToWide(pText + nSelector, nLength - nSelector, nCharSet, szWide, MAX_TEXT / 8);
		StoreUTF8(szOutput, nOutputSize, szWide);
		return CHARSET_UTF8;
	}

	pText += nSelector;
	nLength -= nSelector;
	for (i = 0; i < nLength && n < nOutputSize - 1; i++)
	{
		if (pText[i] >= ' ' && (nCharSet == CHARSET_UTF8 || (pText[i] != 0x86 && pText[i] != 0x87)))
			szOutput[n++] = pText[i];
	}
	szOutput[n] = '\0';
	if (nCharSet == CHARSET_UTF8 && i < nLength)
	{
		// Not half of the last character
		while (n > 0 && (szOutput[n - 1] & 0xc0) == 0x80)
			n--;
		if (n > 0 && szOutput[n - 1] & 0x80)
			n--;
		szOutput[n] = '\0';
	}
	// The text could be shown with another set later, so this isn't the forced one
	if (nForced != 0 && nForced != CHARSET_UTF8)
	{
		nCharSet = SelectedCharSet(pText - nSelector, nLength + nSelector, &nSelector);
		if (nCharSet != CHARSET_DEFAULT && !(nCharSet & CHARSET_8859))
			nCharSet = CHARSET_DEFAULT;
	}
	return nCharSet;
}

void Text_Append(char * szOutput, int nOutputSize, int * pnCharSet, BYTE * pText, int nLength)
{
	char szPart[MAX_TEXT / 8];
	int nPart, nUsed = lstrlen(szOutput);

	if (nLength < 1)
		return;
	nPart = Text_Store(szPart, sizeof(szPart), pText, nLength);
	if (nUsed == 0)
		*pnCharSet = nPart;
	else if (nPart != *pnCharSet && !(nPart == CHARSET_DEFAULT && pText[0] >= 0x20))
	{
		// Another set: both as UTF-8. Without a selector it's the rest of the text before it
		if (*pnCharSet != CHARSET_UTF8)
		{
			Text_Copy(szOutput, nOutputSize, Text_UTF8(szOutput, *pnCharSet));
			nUsed = lstrlen(szOutput);
			*pnCharSet = CHARSET_UTF8;
		}
		if (nPart != CHARSET_UTF8)
			Text_Copy(szPart, sizeof(szPart), Text_UTF8(szPart, nPart));
	}
	if (*pnCharSet == CHARSET_UTF8)
		Text_Copy(szOutput + nUsed, nOutputSize - nUsed, szPart);
	else
		lstrcpyn(szOutput + nUsed, szPart, nOutputSize - nUsed);
}

WCHAR * Text_ToWide(char * szText, int nCharSet)
{
	int nLength = lstrlen(szText);
	int nForced = ForcedCharSet();
	int nSize = nLength * 2 + 16;					// ARIB text can get longer
	WCHAR * szWide = LocalAlloc(LPTR, nSize * sizeof(WCHAR));

	if (nForced != 0 && nCharSet != CHARSET_UTF8)
		nCharSet = nForced;
	if (szWide != NULL)
		ToWide((BYTE *)szText, nLength, nCharSet, szWide, nSize);
	return szWide;
}

// ---- Text for the screen ----

static char * NextBuffer()
{
	static char szBuffers[64][MAX_TEXT];
	static LONG nNext = 0;

	return szBuffers[InterlockedIncrement(&nNext) & 63];
}

char * Text_UTF8(char * szText, int nCharSet)
{
	char * szBuffer = NextBuffer();
	WCHAR * szWide = Text_ToWide(szText, nCharSet);

	szBuffer[0] = '\0';
	if (szWide != NULL)
		StoreUTF8(szBuffer, MAX_TEXT, szWide);
	LocalFree(szWide);
	return szBuffer;
}

char * Text_ANSI(char * szText, int nCharSet)
{
	char * szBuffer = NextBuffer();
	WCHAR * szWide = Text_ToWide(szText, nCharSet);

	szBuffer[0] = '\0';
	if (szWide != NULL)
	{
		BOOL fNotAll = FALSE;

		// Question marks would make the same name of all of them
		if (WideCharToMultiByte(CP_ACP, 0, szWide, -1, szBuffer, MAX_TEXT, NULL, &fNotAll) == 0 || fNotAll)
			StoreUTF8(szBuffer, MAX_TEXT, szWide);
	}
	LocalFree(szWide);
	return szBuffer;
}

void Text_Copy(char * szOutput, int nOutputSize, char * szText)
{
	int nLength = lstrlen(szText);

	if (nOutputSize < 1)
		return;
	if (nLength >= nOutputSize)
	{
		nLength = nOutputSize - 1;
		if (((BYTE)szText[nLength] & 0xc0) == 0x80)
		{
			int n = nLength;

			while (n > 0 && nLength - n < 3 && ((BYTE)szText[n] & 0xc0) == 0x80)
				n--;
			if ((BYTE)szText[n] >= 0xc2)
				nLength = n;
		}
	}
	memcpy(szOutput, szText, nLength);
	szOutput[nLength] = '\0';
}

char * Text_Descriptor(BYTE * pText, int nLength)
{
	char szText[MAX_TEXT / 8];
	int nCharSet = Text_Store(szText, sizeof(szText), pText, nLength);

	return Text_UTF8(szText, nCharSet);
}

char * Text_ShortName(int nProgramNumber)
{
	PEITCHANNELDATA pChannel = v->pChannelData[nProgramNumber & 0xffff];

	return pChannel == NULL ? "" : Text_UTF8(pChannel->szShortName, pChannel->nShortNameCharSet);
}

char * Text_LongName(int nProgramNumber)
{
	PEITCHANNELDATA pChannel = v->pChannelData[nProgramNumber & 0xffff];

	return pChannel == NULL ? "" : Text_UTF8(pChannel->szLongName, pChannel->nLongNameCharSet);
}

char * Text_ShortNameANSI(int nProgramNumber)
{
	PEITCHANNELDATA pChannel = v->pChannelData[nProgramNumber & 0xffff];

	return pChannel == NULL ? "" : Text_ANSI(pChannel->szShortName, pChannel->nShortNameCharSet);
}

// ---- Mixed text ----

// The length of the UTF-8 character at p, 0 if it isn't one
static int UTF8Length(BYTE * p, int nLeft, DWORD * pdwCharacter)
{
	int nLength, i;
	DWORD dw;

	if (p[0] >= 0xc2 && p[0] < 0xe0)
		nLength = 2, dw = p[0] & 0x1f;
	else if (p[0] >= 0xe0 && p[0] < 0xf0)
		nLength = 3, dw = p[0] & 0x0f;
	else if (p[0] >= 0xf0 && p[0] < 0xf5)
		nLength = 4, dw = p[0] & 0x07;
	else
		return 0;
	if (nLength > nLeft)
		return 0;
	for (i = 1; i < nLength; i++)
	{
		if ((p[i] & 0xc0) != 0x80)
			return 0;
		dw = dw << 6 | (p[i] & 0x3f);
	}
	if ((nLength == 3 && dw < 0x800) || (nLength == 4 && (dw < 0x10000 || dw > 0x10ffff)) || (dw >= 0xd800 && dw < 0xe000))
		return 0;
	*pdwCharacter = dw;
	return nLength;
}

WCHAR * Mixed_ToWide(char * szText, int nLength)
{
	WCHAR * szWide;
	int i = 0, n = 0;

	if (nLength < 0)
		nLength = lstrlen(szText);
	szWide = LocalAlloc(LMEM_FIXED, (nLength + 1) * sizeof(WCHAR));
	if (szWide == NULL)
		return NULL;
	while (i < nLength)
	{
		BYTE * p = (BYTE *)szText + i;
		DWORD dw;
		int nBytes;

		if (*p < 0x80)
		{
			szWide[n++] = *p;
			i++;
		}
		else if ((nBytes = UTF8Length(p, nLength - i, &dw)) != 0)
		{
			if (dw >= 0x10000)
			{
				szWide[n++] = (WCHAR)(0xd800 + ((dw - 0x10000) >> 10));
				szWide[n++] = (WCHAR)(0xdc00 + ((dw - 0x10000) & 0x3ff));
			}
			else
				szWide[n++] = (WCHAR)dw;
			i += nBytes;
		}
		else
		{
			nBytes = IsDBCSLeadByte(*p) && i + 1 < nLength ? 2 : 1;
			n += MultiByteToWideChar(CP_ACP, 0, (char *)p, nBytes, szWide + n, nBytes);
			i += nBytes;
		}
	}
	szWide[n] = 0;
	return szWide;
}

char * Mixed_ToHTML(char * szText, BOOL fUTF8)
{
	int nLength = lstrlen(szText);
	char * szOutput = LocalAlloc(LMEM_FIXED, nLength * 4 + 1);
	char * pOut = szOutput;
	int i = 0;

	if (szOutput == NULL)
		return NULL;
	while (i < nLength)
	{
		BYTE * p = (BYTE *)szText + i;
		DWORD dw;
		int nBytes = *p < 0x80 ? 0 : UTF8Length(p, nLength - i, &dw);

		if (nBytes == 0)
		{
			nBytes = 1;
			dw = *p;								// ISO 8859-1
		}
		else if (fUTF8)
		{
			memcpy(pOut, p, nBytes);
			pOut += nBytes;
			i += nBytes;
			continue;
		}
		if (dw < 0x80 || (dw < 0x100 && !fUTF8))
			*pOut++ = (char)dw;
		else if (fUTF8)
		{
			*pOut++ = (char)(0xc0 | dw >> 6);
			*pOut++ = (char)(0x80 | (dw & 0x3f));
		}
		else
			pOut += wsprintf(pOut, "&#%u;", dw);
		i += nBytes;
	}
	*pOut = '\0';
	return szOutput;
}

void Mixed_SetWindowText(HWND hWnd, char * szText)
{
	WCHAR * szWide = Mixed_ToWide(szText, -1);

	if (szWide != NULL && IsWindowUnicode(hWnd))
		SetWindowTextW(hWnd, szWide);
	else if (szWide != NULL)
	{
		int nSize = lstrlenW(szWide) * 2 + 1;
		char * szANSI = LocalAlloc(LPTR, nSize);

		if (szANSI != NULL)
		{
			WideCharToMultiByte(CP_ACP, 0, szWide, -1, szANSI, nSize, NULL, NULL);
			SetWindowText(hWnd, szANSI);
			LocalFree(szANSI);
		}
	}
	else
		SetWindowText(hWnd, szText);
	LocalFree(szWide);
}

void Mixed_SetDetails(HWND hDlg, char * szText)
{
	HWND hWnd = GetDlgItem(hDlg, IDC_SI_TEXT);

	if (v->fForceASCIIDetails)
	{
		// One byte for each character
		WCHAR * szWide = Mixed_ToWide(szText, -1);

		if (szWide != NULL)
		{
			int nLength = lstrlenW(szWide);
			char * szASCII = LocalAlloc(LPTR, nLength + 1);
			int i;

			for (i = 0; szASCII != NULL && i < nLength; i++)
				szASCII[i] = szWide[i] < 0x100 ? (char)szWide[i] : '?';
			if (szASCII != NULL)
				SetWindowText(hWnd, szASCII);
			LocalFree(szASCII);
			LocalFree(szWide);
			return;
		}
	}
	Mixed_SetWindowText(hWnd, szText);
}

HTREEITEM Mixed_InsertTreeItem(HWND hWndTree, TV_INSERTSTRUCT * ptvins)
{
	TV_INSERTSTRUCTW tvins;
	WCHAR * szWide = Mixed_ToWide(ptvins->item.pszText, -1);
	HTREEITEM hItem;

	if (szWide == NULL)
		return NULL;
	memcpy(&tvins, ptvins, sizeof(tvins));			// they only differ in the type of the text
	tvins.item.pszText = szWide;
	tvins.item.cchTextMax = lstrlenW(szWide);
	hItem = (HTREEITEM)SendMessage(hWndTree, TVM_INSERTITEMW, 0, (LPARAM)&tvins);
	LocalFree(szWide);
	return hItem;
}

void Mixed_SetTreeItemText(HWND hWndTree, HTREEITEM hItem, char * szText)
{
	TVITEMW tvi;

	memset(&tvi, 0, sizeof(tvi));
	tvi.mask = TVIF_TEXT;
	tvi.hItem = hItem;
	tvi.pszText = Mixed_ToWide(szText, -1);
	if (tvi.pszText != NULL)
		SendMessage(hWndTree, TVM_SETITEMW, 0, (LPARAM)&tvi);
	LocalFree(tvi.pszText);
}

BOOL Mixed_TextOut(HDC hDC, int x, int y, char * szText, int nLength)
{
	WCHAR * szWide = Mixed_ToWide(szText, nLength);
	BOOL fRetVal = szWide != NULL && TextOutW(hDC, x, y, szWide, lstrlenW(szWide));

	LocalFree(szWide);
	return fRetVal;
}

BOOL Mixed_GetTextExtent(HDC hDC, char * szText, int nLength, SIZE * pSize)
{
	WCHAR * szWide = Mixed_ToWide(szText, nLength);
	BOOL fRetVal = szWide != NULL && GetTextExtentPoint32W(hDC, szWide, lstrlenW(szWide), pSize);

	if (!fRetVal)
		pSize->cx = pSize->cy = 0;
	LocalFree(szWide);
	return fRetVal;
}

// Upper and lower case are the same
BOOL Text_Contains(char * szText, int nCharSet, char * szSearch)
{
	WCHAR * szWide = Text_ToWide(szText, nCharSet);
	WCHAR * szWideSearch = Mixed_ToWide(szSearch, -1);
	BOOL fRetVal = FALSE;

	if (szWide != NULL && szWideSearch != NULL)
	{
		CharLowerW(szWide);
		CharLowerW(szWideSearch);
		fRetVal = wcsstr(szWide, szWideSearch) != NULL;
	}
	LocalFree(szWide);
	LocalFree(szWideSearch);
	return fRetVal;
}

int Mixed_DrawText(HDC hDC, char * szText, int nLength, RECT * prc, UINT nFormat)
{
	WCHAR * szWide = Mixed_ToWide(szText, nLength);
	int nHeight = szWide != NULL ? DrawTextW(hDC, szWide, -1, prc, nFormat) : 0;

	LocalFree(szWide);
	return nHeight;
}

void Mixed_CutLast(char * szText)
{
	int nLength = lstrlen(szText);
	int nBytes;

	for (nBytes = min(4, nLength); nBytes > 1; nBytes--)
	{
		DWORD dw;

		if (UTF8Length((BYTE *)szText + nLength - nBytes, nBytes, &dw) == nBytes)
			break;
	}
	if (nLength > 0)
		szText[nLength - nBytes] = '\0';
}

// The longest beginning that is less wide than nWidth
void Mixed_FitWidth(HDC hDC, char * szText, int nWidth)
{
	SIZE size;

	while (szText[0] != '\0' && Mixed_GetTextExtent(hDC, szText, -1, &size) && size.cx >= nWidth)
	{
		// Quickly to about twice the length that fits, then one at a time
		int nLength = lstrlen(szText);

		if (nWidth > 0 && size.cx > nWidth * 4 && nLength > 32)
			szText[nLength / 2 + 1] = '\0';
		Mixed_CutLast(szText);
	}
}

// ---- Details window and options ----

HWND Text_CreateDetailsWindow(HWND hDlg)
{
	HWND hOld = GetDlgItem(hDlg, IDC_SI_TEXT);
	HWND hNew;
	RECT rc = {245, 0, 245 + 385, 222};				// as 2.8.57, in pixels

	if (hOld == NULL)
		return hOld;
	// The control takes the border out of its style and draws it itself, so the old style doesn't have it
	hNew = CreateWindowExW(0, L"EDIT", L"", GetWindowLong(hOld, GWL_STYLE) | WS_BORDER,
						   rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top,
						   hDlg, (HMENU)IDC_SI_TEXT, v->hInstance, NULL);
	if (hNew == NULL)
		return hOld;								// then with the characters of Windows only
	SendMessage(hNew, WM_SETFONT, (WPARAM)v->hDetailsFont, FALSE);
	SendMessage(hNew, EM_LIMITTEXT, SendMessage(hOld, EM_GETLIMITTEXT, 0, 0), 0);
	SetWindowPos(hNew, hOld, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
	DestroyWindow(hOld);
	return hNew;
}

void Text_SetTreeFont(HWND hWndTree)
{
	RECT rc;

	SendMessage(hWndTree, WM_SETFONT, (WPARAM)v->hDetailsFont, TRUE);
	// A thin border and the width as in 2.8.57. The dialog makes a thick edge out of WS_BORDER
	SetWindowLong(hWndTree, GWL_EXSTYLE, GetWindowLong(hWndTree, GWL_EXSTYLE) & ~WS_EX_CLIENTEDGE);
	SetWindowLong(hWndTree, GWL_STYLE, GetWindowLong(hWndTree, GWL_STYLE) | WS_BORDER);
	GetWindowRect(hWndTree, &rc);
	SetWindowPos(hWndTree, NULL, 0, 0, 240, rc.bottom - rc.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

static BOOL CALLBACK CharSetOptionsDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	switch (uMsg)
	{
	case WM_INITDIALOG:
		{
			int i;

			for (i = 0; i < FORCED_SETS; i++)
				SendDlgItemMessage(hDlg, IDC_CHARSET_LIST, CB_ADDSTRING, 0, (LPARAM)forcedsets[i].szName);
			SendDlgItemMessage(hDlg, IDC_CHARSET_LIST, CB_SETCURSEL, ForcedCharSet() != 0 ? v->nForcedCharacterSet - 1 : 0, 0);
			CheckDlgButton(hDlg, IDC_CHARSET_IGNORE_ARIB, v->fIgnoreARIBCharacters);
			CheckDlgButton(hDlg, IDC_CHARSET_FORCE, ForcedCharSet() != 0);
			CheckDlgButton(hDlg, IDC_CHARSET_ASCII_DETAILS, v->fForceASCIIDetails);
			EnableWindow(GetDlgItem(hDlg, IDC_CHARSET_LIST), ForcedCharSet() != 0);
		}
		return TRUE;
	case WM_COMMAND:
		switch (LOWORD(wParam))
		{
		case IDC_CHARSET_FORCE:
			EnableWindow(GetDlgItem(hDlg, IDC_CHARSET_LIST), IsDlgButtonChecked(hDlg, IDC_CHARSET_FORCE));
			break;
		case IDOK:
			v->fIgnoreARIBCharacters = IsDlgButtonChecked(hDlg, IDC_CHARSET_IGNORE_ARIB);
			v->fForceASCIIDetails = IsDlgButtonChecked(hDlg, IDC_CHARSET_ASCII_DETAILS);
			v->nForcedCharacterSet = IsDlgButtonChecked(hDlg, IDC_CHARSET_FORCE) ? SendDlgItemMessage(hDlg, IDC_CHARSET_LIST, CB_GETCURSEL, 0, 0) + 1 : 0;
			EndDialog(hDlg, TRUE);
			break;
		case IDCANCEL:
			EndDialog(hDlg, FALSE);
			break;
		}
		break;
	}
	return FALSE;
}

void Text_OptionsDialog(HWND hWnd)
{
	DialogBox(v->hInstance, MAKEINTRESOURCE(IDD_CHARSET_OPTIONS), hWnd, CharSetOptionsDlgProc);
}
