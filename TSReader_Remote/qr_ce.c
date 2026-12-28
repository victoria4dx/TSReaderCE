// qr_ce.c - makes QR codes (ISO/IEC 18004) of bytes, error correction level M (TSReader CE)
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include "qr_ce.h"

// Of level M. The blocks at the end have one byte more if the data can't be divided
static const struct
{
	short nCodewords;				// data and error correction together
	BYTE bBlocks;
	BYTE bCorrection;				// bytes per block
	BYTE bAlignment[4];				// centres of the alignment patterns
} version[QR_MAX_VERSION + 1] = {{0, 0, 0, {0}},
	{26, 1, 10, {0}}, {44, 1, 16, {6, 18}}, {70, 1, 26, {6, 22}}, {100, 2, 18, {6, 26}}, {134, 2, 24, {6, 30}},
	{172, 4, 16, {6, 34}}, {196, 4, 18, {6, 22, 38}}, {242, 4, 22, {6, 24, 42}}, {292, 5, 22, {6, 26, 46}}, {346, 5, 26, {6, 28, 50}},
	{404, 5, 30, {6, 30, 54}}, {466, 8, 22, {6, 32, 58}}, {532, 9, 22, {6, 34, 62}}, {581, 9, 24, {6, 26, 46, 66}}, {655, 10, 24, {6, 26, 48, 70}}};

#define MAX_CODEWORDS 655
#define MAX_CORRECTION 30

#define RESERVED 2					// flag of modules that belong to a pattern, not to the data

static int GetDataBytes(int nVersion)
{
	return version[nVersion].nCodewords - version[nVersion].bBlocks * version[nVersion].bCorrection;
}

// In the field with the polynomial x^8 + x^4 + x^3 + x^2 + 1
static BYTE Multiply(BYTE b1, BYTE b2)
{
	int nResult = 0, i;

	for (i = 7; i >= 0; i--)
	{
		nResult = nResult << 1 ^ ((nResult >> 7) * 0x11d);
		if (b2 >> i & 1)
			nResult ^= b1;
	}
	return (BYTE)nResult;
}

// Remainder of the Reed-Solomon code
static void GetCorrection(const BYTE * pData, int nLength, BYTE * pCorrection, int nCorrection)
{
	BYTE bGenerator[MAX_CORRECTION] = {0};
	BYTE bRoot = 1;
	int i, j;

	bGenerator[nCorrection - 1] = 1;
	for (i = 0; i < nCorrection; i++)
	{
		for (j = 0; j < nCorrection; j++)
		{
			bGenerator[j] = Multiply(bGenerator[j], bRoot);
			if (j + 1 < nCorrection)
				bGenerator[j] ^= bGenerator[j + 1];
		}
		bRoot = Multiply(bRoot, 2);
	}
	memset(pCorrection, 0, nCorrection);
	for (i = 0; i < nLength; i++)
	{
		BYTE bFactor = pData[i] ^ pCorrection[0];

		memmove(pCorrection, pCorrection + 1, nCorrection - 1);
		pCorrection[nCorrection - 1] = 0;
		for (j = 0; j < nCorrection; j++)
			pCorrection[j] ^= Multiply(bGenerator[j], bFactor);
	}
}

static void PutBits(BYTE * pOutput, int * pnBits, DWORD dwValue, int nCount)
{
	while (nCount-- > 0)
	{
		if (dwValue >> nCount & 1)
			pOutput[*pnBits / 8] |= 0x80 >> *pnBits % 8;
		(*pnBits)++;
	}
}

// All codewords in the order in which they are drawn
static void MakeCodewords(int nVersion, const BYTE * pInput, int nLength, BYTE * pOutput)
{
	BYTE bData[MAX_CODEWORDS] = {0};
	BYTE bCorrection[10][MAX_CORRECTION];
	int nData = GetDataBytes(nVersion), nBlocks = version[nVersion].bBlocks, nCorrection = version[nVersion].bCorrection;
	int nShort = nData / nBlocks, nLong = nData % nBlocks;		// the last nLong blocks have nShort + 1 bytes
	int nBits = 0, i, j;

	PutBits(bData, &nBits, 4, 4);	// bytes
	PutBits(bData, &nBits, nLength, nVersion < 10 ? 8 : 16);
	for (i = 0; i < nLength; i++)
		PutBits(bData, &nBits, pInput[i], 8);
	// Behind it 4 zeros if there is room, then up to a whole byte: all zero already
	for (i = min((nBits + 4 + 7) / 8, nData), j = 0; i < nData; i++, j++)
		bData[i] = j % 2 ? 0x11 : 0xec;

	for (i = 0; i < nBlocks; i++)
		GetCorrection(bData + i * nShort + max(0, i - (nBlocks - nLong)), nShort + (i >= nBlocks - nLong), bCorrection[i], nCorrection);
	for (j = 0; j <= nShort; j++)
		for (i = 0; i < nBlocks; i++)
			if (j < nShort || i >= nBlocks - nLong)
				*pOutput++ = bData[i * nShort + max(0, i - (nBlocks - nLong)) + j];
	for (j = 0; j < nCorrection; j++)
		for (i = 0; i < nBlocks; i++)
			*pOutput++ = bCorrection[i][j];
}

static void SetPattern(QRCODE * p, int nRow, int nColumn, BOOL fBlack)
{
	if (nRow >= 0 && nRow < p->nSize && nColumn >= 0 && nColumn < p->nSize)
		p->bModule[nRow][nColumn] = (BYTE)(RESERVED | (fBlack ? 1 : 0));
}

static void DrawFinder(QRCODE * p, int nRow, int nColumn)
{
	int i, j;

	for (i = -4; i <= 4; i++)
		for (j = -4; j <= 4; j++)
		{
			int nDistance = max(abs(i), abs(j));

			SetPattern(p, nRow + i, nColumn + j, nDistance != 2 && nDistance != 4);
		}
}

static void DrawFormat(QRCODE * p, int nMask)
{
	int nRemainder = nMask, nBits, i;		// level M is 0

	for (i = 0; i < 10; i++)
		nRemainder = nRemainder << 1 ^ ((nRemainder >> 9) * 0x537);
	nBits = (nMask << 10 | nRemainder) ^ 0x5412;
	for (i = 0; i < 15; i++)
	{
		BOOL fBlack = nBits >> i & 1;

		// Around the finder at the top left
		if (i < 6)
			SetPattern(p, i, 8, fBlack);
		else if (i < 8)
			SetPattern(p, i + 1, 8, fBlack);
		else
			SetPattern(p, 8, i == 8 ? 7 : 14 - i, fBlack);
		// Once more at the two others
		if (i < 8)
			SetPattern(p, 8, p->nSize - 1 - i, fBlack);
		else
			SetPattern(p, p->nSize - 15 + i, 8, fBlack);
	}
	SetPattern(p, p->nSize - 8, 8, TRUE);
}

static void DrawPatterns(QRCODE * p)
{
	const BYTE * pAlignment = version[p->nVersion].bAlignment;
	int nAlignment = p->nVersion == 1 ? 0 : p->nVersion / 7 + 2;
	int i, j, k, l;

	for (i = 0; i < p->nSize; i++)
	{
		SetPattern(p, 6, i, i % 2 == 0);
		SetPattern(p, i, 6, i % 2 == 0);
	}
	DrawFinder(p, 3, 3);
	DrawFinder(p, 3, p->nSize - 4);
	DrawFinder(p, p->nSize - 4, 3);
	for (i = 0; i < nAlignment; i++)
		for (j = 0; j < nAlignment; j++)
		{
			if ((i == 0 && j == 0) || (i == 0 && j == nAlignment - 1) || (i == nAlignment - 1 && j == 0))
				continue;			// there are the finders
			for (k = -2; k <= 2; k++)
				for (l = -2; l <= 2; l++)
					SetPattern(p, pAlignment[i] + k, pAlignment[j] + l, max(abs(k), abs(l)) != 1);
		}
	DrawFormat(p, 0);				// keeps the place free
	if (p->nVersion >= 7)
	{
		int nRemainder = p->nVersion, nBits;

		for (i = 0; i < 12; i++)
			nRemainder = nRemainder << 1 ^ ((nRemainder >> 11) * 0x1f25);
		nBits = p->nVersion << 12 | nRemainder;
		for (i = 0; i < 18; i++)
		{
			SetPattern(p, i / 3, p->nSize - 11 + i % 3, nBits >> i & 1);
			SetPattern(p, p->nSize - 11 + i % 3, i / 3, nBits >> i & 1);
		}
	}
}

// In columns of two from the right to the left, up and down in turn
static void DrawCodewords(QRCODE * p, const BYTE * pCodewords, int nCodewords)
{
	int nBit = 0, nColumn, i, j;
	BOOL fUp = TRUE;

	for (nColumn = p->nSize - 1; nColumn >= 1; nColumn -= 2, fUp = !fUp)
	{
		if (nColumn == 6)
			nColumn = 5;			// the column with the timing pattern is left out
		for (i = 0; i < p->nSize; i++)
			for (j = 0; j < 2; j++)
			{
				BYTE * pModule = &p->bModule[fUp ? p->nSize - 1 - i : i][nColumn - j];

				if (!(*pModule & RESERVED) && nBit < nCodewords * 8)
				{
					*pModule = pCodewords[nBit / 8] >> (7 - nBit % 8) & 1;
					nBit++;
				}
			}
	}
}

static BOOL IsMasked(int nMask, int nRow, int nColumn)
{
	switch (nMask)
	{
	case 0:
		return (nRow + nColumn) % 2 == 0;
	case 1:
		return nRow % 2 == 0;
	case 2:
		return nColumn % 3 == 0;
	case 3:
		return (nRow + nColumn) % 3 == 0;
	case 4:
		return (nRow / 2 + nColumn / 3) % 2 == 0;
	case 5:
		return nRow * nColumn % 2 + nRow * nColumn % 3 == 0;
	case 6:
		return (nRow * nColumn % 2 + nRow * nColumn % 3) % 2 == 0;
	default:
		return ((nRow + nColumn) % 2 + nRow * nColumn % 3) % 2 == 0;
	}
}

// Drawing the same mask twice removes it
static void DrawMask(QRCODE * p, int nMask)
{
	int i, j;

	for (i = 0; i < p->nSize; i++)
		for (j = 0; j < p->nSize; j++)
			if (!(p->bModule[i][j] & RESERVED) && IsMasked(nMask, i, j))
				p->bModule[i][j] ^= 1;
}

static BOOL IsBlack(const QRCODE * p, BOOL fColumns, int nLine, int nPosition)
{
	if (nPosition < 0 || nPosition >= p->nSize)
		return FALSE;				// the white border
	return (fColumns ? p->bModule[nPosition][nLine] : p->bModule[nLine][nPosition]) & 1;
}

// How hard the code is to read, by the rules of the standard
static int GetPenalty(const QRCODE * p)
{
	static const BYTE bFinder[] = {1, 0, 1, 1, 1, 0, 1};
	int nPenalty = 0, nBlack = 0, nDirection, i, j, k;

	for (nDirection = 0; nDirection < 2; nDirection++)
		for (i = 0; i < p->nSize; i++)
		{
			int nRun = 0;

			for (j = 0; j < p->nSize; j++)
			{
				if (j > 0 && IsBlack(p, nDirection, i, j) == IsBlack(p, nDirection, i, j - 1))
					nRun++;
				else
					nRun = 1;
				if (nRun == 5)
					nPenalty += 3;
				else if (nRun > 5)
					nPenalty++;
				// Looks like a finder, with four white modules on one side
				for (k = 0; k < 7 && j + 6 < p->nSize && IsBlack(p, nDirection, i, j + k) == bFinder[k]; k++)
					;
				if (k == 7)
				{
					BOOL fBefore = TRUE, fBehind = TRUE;

					for (k = 1; k <= 4; k++)
					{
						fBefore = fBefore && !IsBlack(p, nDirection, i, j - k);
						fBehind = fBehind && !IsBlack(p, nDirection, i, j + 6 + k);
					}
					nPenalty += (fBefore ? 40 : 0) + (fBehind ? 40 : 0);
				}
			}
		}
	for (i = 0; i < p->nSize; i++)
		for (j = 0; j < p->nSize; j++)
		{
			nBlack += p->bModule[i][j] & 1;
			if (i > 0 && j > 0 && (p->bModule[i][j] & 1) == (p->bModule[i - 1][j] & 1) && (p->bModule[i][j] & 1) == (p->bModule[i][j - 1] & 1) &&
				(p->bModule[i][j] & 1) == (p->bModule[i - 1][j - 1] & 1))
				nPenalty += 3;
		}
	return nPenalty + abs(nBlack * 20 - p->nSize * p->nSize * 10) / (p->nSize * p->nSize) * 10;
}

BOOL QR_Create(QRCODE * pCode, const void * pData, int nLength)
{
	BYTE bCodewords[MAX_CODEWORDS];
	int nVersion, nMask, nBest = 0, nBestPenalty = 0x7fffffff, i, j;

	memset(pCode, 0, sizeof(*pCode));
	for (nVersion = 1; nVersion <= QR_MAX_VERSION; nVersion++)
		if (nLength <= GetDataBytes(nVersion) - (nVersion < 10 ? 2 : 3))
			break;
	if (nLength < 0 || nVersion > QR_MAX_VERSION)
		return FALSE;
	pCode->nVersion = nVersion;
	pCode->nSize = 17 + 4 * nVersion;
	MakeCodewords(nVersion, pData, nLength, bCodewords);
	DrawPatterns(pCode);
	DrawCodewords(pCode, bCodewords, version[nVersion].nCodewords);
	for (nMask = 0; nMask < 8; nMask++)
	{
		int nPenalty;

		DrawMask(pCode, nMask);
		DrawFormat(pCode, nMask);
		nPenalty = GetPenalty(pCode);
		if (nPenalty < nBestPenalty)
		{
			nBestPenalty = nPenalty;
			nBest = nMask;
		}
		DrawMask(pCode, nMask);
	}
	DrawMask(pCode, nBest);
	DrawFormat(pCode, nBest);
	for (i = 0; i < pCode->nSize; i++)
		for (j = 0; j < pCode->nSize; j++)
			pCode->bModule[i][j] &= 1;
	return TRUE;
}
