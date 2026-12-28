// json_ce.c - small JSON reader and writer with fixed limits (TSReader CE)
#include <windows.h>
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "json_ce.h"

#define BLOCK_VALUES 32				// values that are allocated at once

typedef struct tagJSONBLOCK
{
	struct tagJSONBLOCK * pNext;
	JSONVALUE value[BLOCK_VALUES];
} JSONBLOCK;

typedef struct tagJSONDOCUMENT
{
	JSONVALUE root;					// has to be the first: the caller only knows this
	JSONBLOCK * pBlocks;
	int nUsed;						// in the first block
	int nLeft;						// values that may still come
	char szText[1];					// the strings are decoded in here, they never get longer
} JSONDOCUMENT;

typedef struct tagJSONREADER
{
	JSONDOCUMENT * pDocument;
	char * p;
	const char * pEnd;				// here is a zero
} JSONREADER;

// Length of a valid UTF-8 character, 0 if it isn't one
static int GetCharacterLength(const char * pText, const char * pEnd)
{
	const BYTE * p = (const BYTE *)pText;
	int nLength, i;
	DWORD dwCharacter;

	if (p[0] < 0x80)
		return 1;
	if (p[0] >= 0xc2 && p[0] <= 0xdf)
		nLength = 2;
	else if (p[0] >= 0xe0 && p[0] <= 0xef)
		nLength = 3;
	else if (p[0] >= 0xf0 && p[0] <= 0xf4)
		nLength = 4;
	else
		return 0;
	if (pEnd - pText < nLength)
		return 0;
	dwCharacter = p[0] & (0x7f >> nLength);
	for (i = 1; i < nLength; i++)
	{
		if ((p[i] & 0xc0) != 0x80)
			return 0;
		dwCharacter = dwCharacter << 6 | (p[i] & 0x3f);
	}
	// Longer than needed, half of a pair, or too large
	if ((nLength == 3 && dwCharacter < 0x800) || (nLength == 4 && dwCharacter < 0x10000))
		return 0;
	if ((dwCharacter >= 0xd800 && dwCharacter <= 0xdfff) || dwCharacter > 0x10ffff)
		return 0;
	return nLength;
}

static int PutCharacter(char * pOutput, DWORD dwCharacter)
{
	if (dwCharacter < 0x80)
	{
		pOutput[0] = (char)dwCharacter;
		return 1;
	}
	if (dwCharacter < 0x800)
	{
		pOutput[0] = (char)(0xc0 | dwCharacter >> 6);
		pOutput[1] = (char)(0x80 | (dwCharacter & 0x3f));
		return 2;
	}
	if (dwCharacter < 0x10000)
	{
		pOutput[0] = (char)(0xe0 | dwCharacter >> 12);
		pOutput[1] = (char)(0x80 | (dwCharacter >> 6 & 0x3f));
		pOutput[2] = (char)(0x80 | (dwCharacter & 0x3f));
		return 3;
	}
	pOutput[0] = (char)(0xf0 | dwCharacter >> 18);
	pOutput[1] = (char)(0x80 | (dwCharacter >> 12 & 0x3f));
	pOutput[2] = (char)(0x80 | (dwCharacter >> 6 & 0x3f));
	pOutput[3] = (char)(0x80 | (dwCharacter & 0x3f));
	return 4;
}

static DWORD HashName(const char * szName)
{
	DWORD dwHash = 2166136261u;

	while (*szName)
		dwHash = (dwHash ^ (BYTE)*szName++) * 16777619u;
	return dwHash;
}

static JSONVALUE * NewValue(JSONDOCUMENT * pDocument)
{
	JSONVALUE * pValue;

	if (pDocument->nLeft <= 0)
		return NULL;
	if (pDocument->pBlocks == NULL || pDocument->nUsed == BLOCK_VALUES)
	{
		JSONBLOCK * pBlock = malloc(sizeof(JSONBLOCK));

		if (pBlock == NULL)
			return NULL;
		pBlock->pNext = pDocument->pBlocks;
		pDocument->pBlocks = pBlock;
		pDocument->nUsed = 0;
	}
	pDocument->nLeft--;
	pValue = &pDocument->pBlocks->value[pDocument->nUsed++];
	memset(pValue, 0, sizeof(*pValue));
	return pValue;
}

static void SkipSpace(JSONREADER * pReader)
{
	while (*pReader->p == ' ' || *pReader->p == '\t' || *pReader->p == '\r' || *pReader->p == '\n')
		pReader->p++;
}

static BOOL ReadHex(const char * p, DWORD * pdwValue)
{
	int i;

	*pdwValue = 0;
	for (i = 0; i < 4; i++)
	{
		char c = p[i];				// the zero at the end isn't a digit, so this never goes too far

		if (c >= '0' && c <= '9')
			c -= '0';
		else if (c >= 'a' && c <= 'f')
			c -= 'a' - 10;
		else if (c >= 'A' && c <= 'F')
			c -= 'A' - 10;
		else
			return FALSE;
		*pdwValue = *pdwValue << 4 | (DWORD)c;
	}
	return TRUE;
}

// p is behind the first quotation mark
static const char * ReadString(JSONREADER * pReader, int * pnLength)
{
	char * p = pReader->p;
	char * pStart = p;
	char * pOutput = p;

	while (*p != '"')
	{
		if ((BYTE)*p < 0x20)
			return NULL;			// also at the end of the text
		if (*p == '\\')
		{
			DWORD dwCharacter, dwLow;

			p++;
			switch (*p)
			{
			case '"':
			case '\\':
			case '/':
				*pOutput++ = *p;
				break;
			case 'b':
				*pOutput++ = '\b';
				break;
			case 'f':
				*pOutput++ = '\f';
				break;
			case 'n':
				*pOutput++ = '\n';
				break;
			case 'r':
				*pOutput++ = '\r';
				break;
			case 't':
				*pOutput++ = '\t';
				break;
			case 'u':
				if (!ReadHex(p + 1, &dwCharacter) || dwCharacter == 0 || (dwCharacter >= 0xdc00 && dwCharacter <= 0xdfff))
					return NULL;
				p += 4;
				if (dwCharacter >= 0xd800 && dwCharacter <= 0xdbff)
				{
					if (p[1] != '\\' || p[2] != 'u' || !ReadHex(p + 3, &dwLow) || dwLow < 0xdc00 || dwLow > 0xdfff)
						return NULL;
					p += 6;
					dwCharacter = 0x10000 + ((dwCharacter - 0xd800) << 10) + (dwLow - 0xdc00);
				}
				pOutput += PutCharacter(pOutput, dwCharacter);
				break;
			default:
				return NULL;
			}
			p++;
		}
		else
		{
			int nLength = GetCharacterLength(p, pReader->pEnd);

			if (nLength == 0)
				return NULL;
			while (nLength-- > 0)
				*pOutput++ = *p++;
		}
	}
	pReader->p = p + 1;
	*pOutput = '\0';				// at the latest on the quotation mark
	*pnLength = (int)(pOutput - pStart);
	return pStart;
}

static BOOL IsDigit(char c)
{
	return c >= '0' && c <= '9';
}

// Not strtod(): that follows the decimal point of the locale, which another part of the program may have set
static BOOL ReadNumber(JSONREADER * pReader, double * pdValue)
{
	static const double dPower[] = {1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22};
	const char * p = pReader->p;
	BOOL fNegative = FALSE, fExponentNegative = FALSE;
	unsigned __int64 ullDigits = 0;
	int nExponent = 0, nGiven = 0;
	double d;

	if (*p == '-')
	{
		fNegative = TRUE;
		p++;
	}
	if (!IsDigit(*p) || (p[0] == '0' && IsDigit(p[1])))
		return FALSE;
	for (; IsDigit(*p); p++)
	{
		if (ullDigits < 100000000000000000ui64)
			ullDigits = ullDigits * 10 + (*p - '0');
		else
			nExponent++;			// more digits than a double can hold
	}
	if (*p == '.')
	{
		p++;
		if (!IsDigit(*p))
			return FALSE;
		for (; IsDigit(*p); p++)
		{
			if (ullDigits < 100000000000000000ui64)
			{
				ullDigits = ullDigits * 10 + (*p - '0');
				nExponent--;
			}
		}
	}
	if (*p == 'e' || *p == 'E')
	{
		p++;
		if (*p == '+' || *p == '-')
			fExponentNegative = *p++ == '-';
		if (!IsDigit(*p))
			return FALSE;
		for (; IsDigit(*p); p++)
			if (nGiven < 100000)
				nGiven = nGiven * 10 + (*p - '0');
		nExponent += fExponentNegative ? -nGiven : nGiven;
	}
	d = (double)ullDigits;
	if (ullDigits != 0)
	{
		// Exact as long as the digits fit in 53 bits and the power of ten is in the table, otherwise the last digits can differ
		while (nExponent > 0 && d <= DBL_MAX)
		{
			int n = min(nExponent, 22);

			d *= dPower[n];
			nExponent -= n;
		}
		while (nExponent < 0 && d > 0)
		{
			int n = min(-nExponent, 22);

			d /= dPower[n];
			nExponent += n;
		}
	}
	if (!(d <= DBL_MAX))
		return FALSE;
	*pdValue = fNegative ? -d : d;
	pReader->p = (char *)p;
	return TRUE;
}

static BOOL ReadValue(JSONREADER * pReader, JSONVALUE * pValue, int nDepth);

// p is behind the bracket
static BOOL ReadList(JSONREADER * pReader, JSONVALUE * pList, char cEnd, int nDepth)
{
	JSONVALUE ** ppNext = &pList->u.pFirst;

	SkipSpace(pReader);
	if (*pReader->p == cEnd)
	{
		pReader->p++;
		return TRUE;
	}
	while (TRUE)
	{
		JSONVALUE * pValue = NewValue(pReader->pDocument);
		JSONVALUE * pOther;
		int nLength;

		if (pValue == NULL)
			return FALSE;
		SkipSpace(pReader);
		if (pList->nType == JSON_OBJECT)
		{
			if (*pReader->p != '"' || pList->nLength == JSON_MAX_MEMBERS)
				return FALSE;
			pReader->p++;
			pValue->szName = ReadString(pReader, &nLength);
			if (pValue->szName == NULL)
				return FALSE;
			pValue->dwNameHash = HashName(pValue->szName);
			for (pOther = pList->u.pFirst; pOther != NULL; pOther = pOther->pNext)
				if (pOther->dwNameHash == pValue->dwNameHash && strcmp(pOther->szName, pValue->szName) == 0)
					return FALSE;
			SkipSpace(pReader);
			if (*pReader->p != ':')
				return FALSE;
			pReader->p++;
			SkipSpace(pReader);
		}
		if (!ReadValue(pReader, pValue, nDepth))
			return FALSE;
		*ppNext = pValue;
		ppNext = &pValue->pNext;
		pList->nLength++;
		SkipSpace(pReader);
		if (*pReader->p == cEnd)
		{
			pReader->p++;
			return TRUE;
		}
		if (*pReader->p != ',')
			return FALSE;
		pReader->p++;
	}
}

static BOOL ReadWord(JSONREADER * pReader, const char * szWord)
{
	size_t nLength = strlen(szWord);

	if (strncmp(pReader->p, szWord, nLength) != 0)
		return FALSE;
	pReader->p += nLength;
	return TRUE;
}

// p is at the first character of the value. nDepth: of the list the value is in
static BOOL ReadValue(JSONREADER * pReader, JSONVALUE * pValue, int nDepth)
{
	switch (*pReader->p)
	{
	case '{':
	case '[':
		if (nDepth == JSON_MAX_DEPTH)
			return FALSE;
		pValue->nType = *pReader->p == '{' ? JSON_OBJECT : JSON_ARRAY;
		pReader->p++;
		return ReadList(pReader, pValue, pValue->nType == JSON_OBJECT ? '}' : ']', nDepth + 1);
	case '"':
		pValue->nType = JSON_STRING;
		pReader->p++;
		pValue->u.szValue = ReadString(pReader, &pValue->nLength);
		return pValue->u.szValue != NULL;
	case 't':
		pValue->nType = JSON_BOOL;
		pValue->u.fValue = TRUE;
		return ReadWord(pReader, "true");
	case 'f':
		pValue->nType = JSON_BOOL;
		return ReadWord(pReader, "false");
	case 'n':
		pValue->nType = JSON_NULL;
		return ReadWord(pReader, "null");
	default:
		pValue->nType = JSON_NUMBER;
		return ReadNumber(pReader, &pValue->u.dValue);
	}
}

JSONVALUE * Json_Parse(const char * pText, int nLength, int nMaxValues)
{
	JSONDOCUMENT * pDocument;
	JSONREADER reader;

	// A zero in the text would look like its end
	if (pText == NULL || nLength <= 0 || nLength > 0x10000000 || memchr(pText, 0, nLength) != NULL)
		return NULL;
	pDocument = malloc(sizeof(JSONDOCUMENT) + nLength);
	if (pDocument == NULL)
		return NULL;
	memset(pDocument, 0, sizeof(*pDocument));
	pDocument->nLeft = nMaxValues - 1;
	memcpy(pDocument->szText, pText, nLength);
	pDocument->szText[nLength] = '\0';
	reader.pDocument = pDocument;
	reader.p = pDocument->szText;
	reader.pEnd = pDocument->szText + nLength;
	SkipSpace(&reader);
	if (ReadValue(&reader, &pDocument->root, 0))
	{
		SkipSpace(&reader);
		if (reader.p == reader.pEnd)
			return &pDocument->root;
	}
	Json_Free(&pDocument->root);
	return NULL;
}

void Json_Free(JSONVALUE * pRoot)
{
	JSONDOCUMENT * pDocument = (JSONDOCUMENT *)pRoot;

	if (pDocument == NULL)
		return;
	while (pDocument->pBlocks != NULL)
	{
		JSONBLOCK * pBlock = pDocument->pBlocks;

		pDocument->pBlocks = pBlock->pNext;
		free(pBlock);
	}
	free(pDocument);
}

const JSONVALUE * Json_Get(const JSONVALUE * pObject, const char * szName)
{
	const JSONVALUE * pValue;
	DWORD dwHash = HashName(szName);

	if (pObject == NULL || pObject->nType != JSON_OBJECT)
		return NULL;
	for (pValue = pObject->u.pFirst; pValue != NULL; pValue = pValue->pNext)
		if (pValue->dwNameHash == dwHash && strcmp(pValue->szName, szName) == 0)
			return pValue;
	return NULL;
}

const char * Json_GetString(const JSONVALUE * pObject, const char * szName, const char * szDefault)
{
	const JSONVALUE * pValue = Json_Get(pObject, szName);

	return pValue != NULL && pValue->nType == JSON_STRING ? pValue->u.szValue : szDefault;
}

double Json_GetNumber(const JSONVALUE * pObject, const char * szName, double dDefault)
{
	const JSONVALUE * pValue = Json_Get(pObject, szName);

	return pValue != NULL && pValue->nType == JSON_NUMBER ? pValue->u.dValue : dDefault;
}

BOOL Json_GetBool(const JSONVALUE * pObject, const char * szName, BOOL fDefault)
{
	const JSONVALUE * pValue = Json_Get(pObject, szName);

	return pValue != NULL && pValue->nType == JSON_BOOL ? pValue->u.fValue : fDefault;
}

BOOL Json_ValueToInt(const JSONVALUE * pValue, __int64 nMin, __int64 nMax, __int64 * pnValue)
{
	double d;

	if (pValue == NULL || pValue->nType != JSON_NUMBER)
		return FALSE;
	d = pValue->u.dValue;
	if (d < -9007199254740992.0 || d > 9007199254740992.0 || d != floor(d))
		return FALSE;
	if ((__int64)d < nMin || (__int64)d > nMax)
		return FALSE;
	*pnValue = (__int64)d;
	return TRUE;
}

BOOL Json_GetInt(const JSONVALUE * pObject, const char * szName, __int64 nMin, __int64 nMax, __int64 * pnValue)
{
	return Json_ValueToInt(Json_Get(pObject, szName), nMin, nMax, pnValue);
}

void JsonW_Init(JSONWRITER * p, int nMaxLength)
{
	memset(p, 0, sizeof(*p));
	p->nMaxLength = nMaxLength;
}

void JsonW_Free(JSONWRITER * p)
{
	free(p->pText);
	p->pText = NULL;
	p->nLength = p->nAllocated = 0;
	p->fError = TRUE;
}

char * JsonW_Detach(JSONWRITER * p, int * pnLength)
{
	char * pText = p->pText;

	if (p->fError || p->nDepth != 0 || pText == NULL)
	{
		JsonW_Free(p);
		return NULL;
	}
	if (pnLength != NULL)
		*pnLength = p->nLength;
	p->pText = NULL;
	JsonW_Free(p);
	return pText;
}

// Room for nLength more bytes and a zero
static char * MakeRoom(JSONWRITER * p, int nLength)
{
	if (p->fError)
		return NULL;
	if (nLength < 0 || nLength > p->nMaxLength - p->nLength)
	{
		p->fError = TRUE;
		return NULL;
	}
	if (p->nLength + nLength >= p->nAllocated)
	{
		int nNew = max(p->nLength + nLength + 1, min(p->nAllocated * 2, p->nMaxLength));
		char * pNew = realloc(p->pText, nNew = max(nNew, 256));

		if (pNew == NULL)
		{
			p->fError = TRUE;
			return NULL;
		}
		p->pText = pNew;
		p->nAllocated = nNew;
	}
	return p->pText + p->nLength;
}

static void Put(JSONWRITER * p, const char * pText, int nLength)
{
	char * pOutput = MakeRoom(p, nLength);

	if (pOutput != NULL)
	{
		memcpy(pOutput, pText, nLength);
		pOutput[nLength] = '\0';
		p->nLength += nLength;
	}
}

static void PutQuoted(JSONWRITER * p, const char * szText)
{
	const char * pEnd = szText + strlen(szText);
	const char * pStart = szText;

	Put(p, "\"", 1);
	while (szText < pEnd && !p->fError)
	{
		int nLength = GetCharacterLength(szText, pEnd);
		char szEscape[8];

		if (nLength != 0 && (BYTE)*szText >= 0x20 && *szText != '"' && *szText != '\\' && *szText != 0x7f)
		{
			szText += nLength;
			continue;
		}
		Put(p, pStart, (int)(szText - pStart));
		if (nLength == 0)
			strcpy(szEscape, "\xef\xbf\xbd");
		else if (*szText == '"' || *szText == '\\')
			sprintf(szEscape, "\\%c", *szText);
		else if (*szText == '\n')
			strcpy(szEscape, "\\n");
		else
			sprintf(szEscape, "\\u%04x", *szText);
		Put(p, szEscape, (int)strlen(szEscape));
		pStart = ++szText;
	}
	Put(p, pStart, (int)(szText - pStart));
	Put(p, "\"", 1);
}

// The comma before a value, and its name
static void PutName(JSONWRITER * p, const char * szName)
{
	if (p->bCount[p->nDepth] != 0)
		Put(p, ",", 1);
	p->bCount[p->nDepth] = 1;
	if (szName != NULL)
	{
		PutQuoted(p, szName);
		Put(p, ":", 1);
	}
}

static void PutBracket(JSONWRITER * p, const char * szName, const char * szBracket)
{
	if (p->fError || p->nDepth == JSON_MAX_DEPTH)
	{
		p->fError = TRUE;
		return;
	}
	PutName(p, szName);
	Put(p, szBracket, 1);
	p->bCount[++p->nDepth] = 0;
}

static void PutEnd(JSONWRITER * p, const char * szBracket)
{
	if (p->fError || p->nDepth == 0)
	{
		p->fError = TRUE;
		return;
	}
	Put(p, szBracket, 1);
	p->nDepth--;
}

void JsonW_Object(JSONWRITER * p, const char * szName)
{
	PutBracket(p, szName, "{");
}

void JsonW_EndObject(JSONWRITER * p)
{
	PutEnd(p, "}");
}

void JsonW_Array(JSONWRITER * p, const char * szName)
{
	PutBracket(p, szName, "[");
}

void JsonW_EndArray(JSONWRITER * p)
{
	PutEnd(p, "]");
}

void JsonW_String(JSONWRITER * p, const char * szName, const char * szValue)
{
	PutName(p, szName);
	PutQuoted(p, szValue != NULL ? szValue : "");
}

void JsonW_StringW(JSONWRITER * p, const char * szName, const WCHAR * szValue)
{
	int nLength = WideCharToMultiByte(CP_UTF8, 0, szValue, -1, NULL, 0, NULL, NULL);
	char * szText = nLength > 0 ? malloc(nLength) : NULL;

	if (szText == NULL)
	{
		p->fError = TRUE;
		return;
	}
	WideCharToMultiByte(CP_UTF8, 0, szValue, -1, szText, nLength, NULL, NULL);
	JsonW_String(p, szName, szText);
	free(szText);
}

void JsonW_Int(JSONWRITER * p, const char * szName, __int64 nValue)
{
	char szText[32];

	PutName(p, szName);
	Put(p, szText, sprintf(szText, "%I64d", nValue));
}

void JsonW_Number(JSONWRITER * p, const char * szName, double dValue, int nDecimals)
{
	char szText[400];
	char * pPoint;

	if (!(dValue >= -DBL_MAX && dValue <= DBL_MAX))
	{
		JsonW_Null(p, szName);		// JSON has no infinity
		return;
	}
	if (nDecimals >= 0)
		_snprintf(szText, sizeof(szText) - 1, "%.*f", min(nDecimals, 15), dValue);
	else if (dValue == floor(dValue) && fabs(dValue) < 9007199254740992.0)
		_snprintf(szText, sizeof(szText) - 1, "%.0f", dValue);
	else
		_snprintf(szText, sizeof(szText) - 1, "%.17g", dValue);
	szText[sizeof(szText) - 1] = '\0';
	for (pPoint = szText; *pPoint; pPoint++)
		if (strchr("0123456789+-e", *pPoint) == NULL)
			*pPoint = '.';			// a comma in some locales
	PutName(p, szName);
	Put(p, szText, (int)strlen(szText));
}

void JsonW_Bool(JSONWRITER * p, const char * szName, BOOL fValue)
{
	PutName(p, szName);
	if (fValue)
		Put(p, "true", 4);
	else
		Put(p, "false", 5);
}

void JsonW_Null(JSONWRITER * p, const char * szName)
{
	PutName(p, szName);
	Put(p, "null", 4);
}

static const char szAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

void JsonW_Base64(JSONWRITER * p, const char * szName, const void * pData, int nLength)
{
	const BYTE * pInput = pData;
	char * pOutput;
	int i, nOutput;

	PutName(p, szName);
	if (nLength < 0 || nLength > 0x10000000)
	{
		p->fError = TRUE;
		return;
	}
	nOutput = (nLength + 2) / 3 * 4 + 2;
	pOutput = MakeRoom(p, nOutput);
	if (pOutput == NULL)
		return;
	*pOutput++ = '"';
	for (i = 0; i < nLength; i += 3)
	{
		DWORD dw = pInput[i] << 16 | (i + 1 < nLength ? pInput[i + 1] << 8 : 0) | (i + 2 < nLength ? pInput[i + 2] : 0);

		*pOutput++ = szAlphabet[dw >> 18];
		*pOutput++ = szAlphabet[dw >> 12 & 0x3f];
		*pOutput++ = i + 1 < nLength ? szAlphabet[dw >> 6 & 0x3f] : '=';
		*pOutput++ = i + 2 < nLength ? szAlphabet[dw & 0x3f] : '=';
	}
	*pOutput++ = '"';
	*pOutput = '\0';
	p->nLength += nOutput;
}

void JsonW_Value(JSONWRITER * p, const char * szName, const JSONVALUE * pValue)
{
	const JSONVALUE * pChild;

	if (pValue == NULL)
	{
		JsonW_Null(p, szName);
		return;
	}
	switch (pValue->nType)
	{
	case JSON_NULL:
		JsonW_Null(p, szName);
		break;
	case JSON_BOOL:
		JsonW_Bool(p, szName, pValue->u.fValue);
		break;
	case JSON_NUMBER:
		JsonW_Number(p, szName, pValue->u.dValue, -1);
		break;
	case JSON_STRING:
		JsonW_String(p, szName, pValue->u.szValue);
		break;
	case JSON_ARRAY:
	case JSON_OBJECT:
		PutBracket(p, szName, pValue->nType == JSON_OBJECT ? "{" : "[");
		for (pChild = pValue->u.pFirst; pChild != NULL && !p->fError; pChild = pChild->pNext)
			JsonW_Value(p, pChild->szName, pChild);
		PutEnd(p, pValue->nType == JSON_OBJECT ? "}" : "]");
		break;
	}
}

int Base64_Decode(const char * szText, void * pOutput, int nMaxOutput)
{
	size_t nLength = strlen(szText), i;
	BYTE * pBytes = pOutput;
	int nOutput = 0;

	if (nLength % 4 != 0)
		return -1;
	for (i = 0; i < nLength; i += 4)
	{
		DWORD dw = 0;
		int j, nPadding = 0;

		for (j = 0; j < 4; j++)
		{
			const char * pFound = strchr(szAlphabet, szText[i + j]);

			if (szText[i + j] == '=' && i + 4 == nLength && j >= 2)
				nPadding++;
			else if (nPadding == 0 && pFound != NULL && *pFound != '\0')
				dw |= (DWORD)(pFound - szAlphabet) << (18 - 6 * j);
			else
				return -1;
		}
		if ((nPadding == 1 && (dw & 0xff)) || (nPadding == 2 && (dw & 0xffff)))
			return -1;				// the same bytes would have two spellings
		if (nOutput + 3 - nPadding > nMaxOutput)
			return -1;
		for (j = 0; j < 3 - nPadding; j++)
			pBytes[nOutput++] = (BYTE)(dw >> (16 - 8 * j));
	}
	return nOutput;
}
