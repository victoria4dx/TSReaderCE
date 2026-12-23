// network_257.c - network tables that TSReader 2.8.57 knows and 2.8.53h doesn't: SCTE 65
// (cable networks), the megaframe initialization packet of DVB-T and the IIP of ISDB-T
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include "TSReader.h"
#include "util.h"
#include "formatter.h"
#include "charset_257.h"
#include "network_257.h"

extern VARIABLES * v;
HTREEITEM AddItemToSITree(HWND hwndTV, LPTSTR lpszItem, int nLevel, int lParam, int nIconIndex, HTREEITEM hParent, HTREEITEM hInsertAfter);

#define ICON_NETWORK 9
#define ICON_TIME 13
#define ICON_IIP 15

static SCTE65CDS cds[SCTE65_MAX_REFERENCES];
static SCTE65MMS mms[SCTE65_MAX_REFERENCES];
static SCTE65NAME names[SCTE65_MAX_ENTRIES];
static SCTE65CHANNEL channels[SCTE65_MAX_ENTRIES];
static int nCDS, nMMS, nNames, nChannels;
static int nNITProtocol, nNTTProtocol, nSVCTProtocol, nLanguage;
static HTREEITEM hNTTItem, hNITItem, hSVCTItem;
static HTREEITEM hCDSItems[SCTE65_MAX_REFERENCES], hMMSItems[SCTE65_MAX_REFERENCES];

static MIP mip;
static HTREEITEM hMIPRootItem, hMIPItem;

static BYTE bIIPBranchSeen[256];
static int nIIPLastBranch;
static HTREEITEM hIIPRootItem;

void Network_ResetTree()
{
	int i;

	hNTTItem = hNITItem = hSVCTItem = NULL;
	hMIPRootItem = hMIPItem = NULL;
	hIIPRootItem = NULL;
	memset(hCDSItems, 0, sizeof(hCDSItems));
	memset(hMMSItems, 0, sizeof(hMMSItems));
	for (i = 0; i < nNames; i++)
		names[i].hTreeItem = NULL;
	for (i = 0; i < nChannels; i++)
		channels[i].hTreeItem = NULL;
}

void Network_Reset()
{
	nCDS = nMMS = nNames = nChannels = 0;
	nNITProtocol = nNTTProtocol = nSVCTProtocol = nLanguage = 0;
	memset(&mip, 0, sizeof(mip));
	memset(bIIPBranchSeen, 0, sizeof(bIIPBranchSeen));
	nIIPLastBranch = 0;
	Network_ResetTree();
}

///////////////////////////////////////////////////////////////////////////////////////////////////
// Reading a section. Behind the end there are zeros and fOverrun is set

typedef struct
{
	BYTE * pData;
	int nPosition, nEnd;
	BOOL fOverrun;
} READER;

static void Open(READER * r, BYTE * pSection, int nLength)
{
	r->pData = pSection;
	r->nPosition = 3;
	r->nEnd = nLength - 4;			// the CRC
	r->fOverrun = FALSE;
}

static int GetByte(READER * r)
{
	if (r->nPosition >= r->nEnd)
	{
		r->fOverrun = TRUE;
		return 0;
	}
	return r->pData[r->nPosition++];
}

static int GetWord(READER * r)
{
	int nHigh = GetByte(r);

	return nHigh << 8 | GetByte(r);
}

static DWORD GetDword(READER * r)
{
	DWORD dwHigh = GetWord(r);

	return dwHigh << 16 | GetWord(r);
}

static BYTE * Skip(READER * r, int nBytes)
{
	BYTE * pData = &r->pData[r->nPosition];

	if (nBytes > r->nEnd - r->nPosition)
	{
		r->fOverrun = TRUE;
		return NULL;
	}
	r->nPosition += nBytes;
	return pData;
}

// Returns their number
static int SkipDescriptors(READER * r)
{
	int nCount = GetByte(r);
	int i;

	for (i = 0; i < nCount && !r->fOverrun; i++)
	{
		GetByte(r);					// tag
		Skip(r, GetByte(r));
	}
	return nCount;
}

BOOL Scte65_IsTable(int nTableID)
{
	return (nTableID >= 0xc2 && nTableID <= 0xca) || nTableID == 0xd8;
}

///////////////////////////////////////////////////////////////////////////////////////////////////
// The tables

static void AddCDS(SCTE65CDS * pCDS, int nProtocol, SCTE65NEWENTRY pfnNew)
{
	int i;

	for (i = 0; i < nCDS; i++)
	{
		if (memcmp(&cds[i], pCDS, sizeof(cds[i])) == 0)
			return;
	}
	if (nCDS == SCTE65_MAX_REFERENCES)
		return;
	cds[nCDS] = *pCDS;
	if (nCDS == 0 && nMMS == 0)
		nNITProtocol = nProtocol;
	nCDS++;
	pfnNew(SCTE65_CDS + nCDS - 1);
}

static void AddMMS(SCTE65MMS * pMMS, int nProtocol, SCTE65NEWENTRY pfnNew)
{
	int i;

	for (i = 0; i < nMMS; i++)
	{
		if (memcmp(&mms[i], pMMS, sizeof(mms[i])) == 0)
			return;
	}
	if (nMMS == SCTE65_MAX_REFERENCES)
		return;
	mms[nMMS] = *pMMS;
	if (nCDS == 0 && nMMS == 0)
		nNITProtocol = nProtocol;
	nMMS++;
	pfnNew(SCTE65_MMS + nMMS - 1);
}

void Scte65_ParseNIT(BYTE * pSection, int nLength, SCTE65NEWENTRY pfnNew)
{
	READER r;
	int nProtocol, nIndex, nRecords, nSubtype;

	Open(&r, pSection, nLength);
	nProtocol = GetByte(&r) & 0x1f;
	nIndex = GetByte(&r);			// the reference of the first record. The next ones follow it
	nRecords = GetByte(&r);
	nSubtype = GetByte(&r) & 0x0f;
	if (nSubtype != 1 && nSubtype != 2)
		return;
	if (nIndex == 0)				// isn't allowed
		nIndex = 1;

	for (; nRecords > 0; nRecords--)
	{
		if (nSubtype == 1)			// carrier definition
		{
			SCTE65CDS entry;
			int nValue;

			memset(&entry, 0, sizeof(entry));
			entry.nIndex = nIndex;
			entry.nCarriers = GetByte(&r);
			nValue = GetWord(&r);
			entry.nSpacingUnit = (nValue & 0x8000) ? 125000 : 10000;
			entry.nSpacing = (nValue & 0x3fff) * entry.nSpacingUnit;
			nValue = GetWord(&r);
			entry.nFrequencyUnit = (nValue & 0x8000) ? 125000 : 10000;
			entry.nFirstCarrier = (int)min((__int64)(nValue & 0x7fff) * entry.nFrequencyUnit, 0x7fffffff);
			SkipDescriptors(&r);
			if (r.fOverrun)
				return;
			AddCDS(&entry, nProtocol, pfnNew);
			nIndex += entry.nCarriers;
		}
		else						// modulation mode
		{
			SCTE65MMS entry;
			int nValue;

			memset(&entry, 0, sizeof(entry));
			entry.nIndex = nIndex;
			nValue = GetByte(&r);
			entry.nTransmissionSystem = nValue >> 4;
			entry.nInnerCoding = nValue & 0x0f;
			nValue = GetByte(&r);
			entry.nSplitStream = nValue >> 7;
			entry.nModulation = nValue & 0x1f;
			entry.nSymbolRate = GetDword(&r) & 0x0fffffff;
			SkipDescriptors(&r);
			if (r.fOverrun)
				return;
			AddMMS(&entry, nProtocol, pfnNew);
			nIndex++;
		}
	}
}

// Adds a character as UTF-8
static int AddCharacter(char * szOutput, int nOutput, int nCharacter)
{
	if (nCharacter < 0x20 || (nCharacter >= 0x7f && nCharacter < 0xa0) || (nCharacter >= 0xd800 && nCharacter < 0xe000))
		return nOutput;
	if (nOutput > SCTE65_NAME_SIZE - 4)
		return nOutput;
	if (nCharacter < 0x80)
		szOutput[nOutput++] = (char)nCharacter;
	else
	{
		if (nCharacter < 0x800)
			szOutput[nOutput++] = (char)(0xc0 | nCharacter >> 6);
		else
		{
			szOutput[nOutput++] = (char)(0xe0 | nCharacter >> 12);
			szOutput[nOutput++] = (char)(0x80 | (nCharacter >> 6 & 0x3f));
		}
		szOutput[nOutput++] = (char)(0x80 | (nCharacter & 0x3f));
	}
	szOutput[nOutput] = '\0';
	return nOutput;
}

// A multilingual text string: segments with a mode, a length and the text. Below 0x3f the mode is
// the high byte of the characters, 0x3f is 16 bits for each, from 0x40 on it's a format command,
// from 0xa0 on one with data
static void DecodeName(char * szOutput, BYTE * pText, int nLength)
{
	int nOutput = 0;
	int i = 0;

	szOutput[0] = '\0';
	while (i < nLength)
	{
		int nMode = pText[i++];
		int nBytes, j;

		if (nMode >= 0x40 && nMode < 0xa0)
			continue;
		if (i == nLength || pText[i] > nLength - i - 1)
			break;
		nBytes = pText[i++];
		if (nMode < 0x3f)
		{
			for (j = 0; j < nBytes; j++)
				nOutput = AddCharacter(szOutput, nOutput, nMode << 8 | pText[i + j]);
		}
		else if (nMode == 0x3f)
		{
			for (j = 0; j + 1 < nBytes; j += 2)
				nOutput = AddCharacter(szOutput, nOutput, pText[i + j] << 8 | pText[i + j + 1]);
		}
		i += nBytes;
	}
	if (i == nLength && nOutput)
		return;

	// Something else, perhaps just the text. 2.8.57 always does it this way
	szOutput[0] = '\0';
	for (i = nOutput = 0; i < nLength; i++)
	{
		if (pText[i] < 0x7f)
			nOutput = AddCharacter(szOutput, nOutput, pText[i]);
	}
}

void Scte65_ParseNTT(BYTE * pSection, int nLength, SCTE65NEWENTRY pfnNew)
{
	READER r;
	int nProtocol, nCode, nRecords;

	Open(&r, pSection, nLength);
	nProtocol = GetByte(&r) & 0x1f;
	nCode = GetByte(&r) << 16;
	nCode |= GetWord(&r);
	if ((GetByte(&r) & 0x0f) != 6)	// source names
		return;

	for (nRecords = GetByte(&r); nRecords > 0; nRecords--)
	{
		SCTE65NAME * pName;
		BOOL fApplication = GetByte(&r) >> 7;
		int nID = GetWord(&r);
		int nNameLength = GetByte(&r);
		BYTE * pText = Skip(&r, nNameLength);
		int nDescriptors = SkipDescriptors(&r);
		int i;

		if (r.fOverrun)
			return;
		for (i = 0; i < nNames; i++)
		{
			if (names[i].nID == nID && names[i].fApplication == fApplication)
				break;
		}
		if (i < nNames || nNames == SCTE65_MAX_ENTRIES)
			continue;
		pName = &names[nNames];
		memset(pName, 0, sizeof(*pName));
		pName->fApplication = fApplication;
		pName->nID = nID;
		pName->nDescriptors = nDescriptors;
		DecodeName(pName->szName, pText, nNameLength);
		if (nNames == 0)
		{
			nNTTProtocol = nProtocol;
			nLanguage = nCode;
		}
		nNames++;
		pfnNew(SCTE65_NTT + nNames - 1);
	}
}

void Scte65_ParseSVCT(BYTE * pSection, int nLength, SCTE65NEWENTRY pfnNew)
{
	READER r;
	int nProtocol, nSubtype, nVCTID, nRecords;
	BOOL fDescriptors;

	Open(&r, pSection, nLength);
	nProtocol = GetByte(&r) & 0x1f;
	nSubtype = GetByte(&r) & 0x0f;
	nVCTID = GetWord(&r);
	if (nSubtype != 0)				// the others have no channels
		return;
	fDescriptors = GetByte(&r) >> 5 & 1;
	GetByte(&r);					// splice
	GetDword(&r);					// activation time

	for (nRecords = GetByte(&r); nRecords > 0; nRecords--)
	{
		SCTE65CHANNEL entry;
		int nValue, i;

		memset(&entry, 0, sizeof(entry));
		entry.nVCTID = nVCTID;
		entry.nChannel = GetWord(&r) & 0x0fff;
		nValue = GetByte(&r);
		entry.fApplication = nValue >> 7;
		entry.nPathSelect = nValue >> 5 & 1;
		entry.fNonMPEG2 = nValue >> 4 & 1;
		entry.nChannelType = nValue & 0x0f;
		entry.nSourceID = GetWord(&r);
		entry.nCDSReference = GetByte(&r);
		if (entry.fNonMPEG2)
		{
			nValue = GetByte(&r);
			entry.nScrambled = nValue >> 7;
			entry.nVideoStandard = nValue & 0x0f;
			GetWord(&r);
		}
		else
		{
			entry.nProgramNumber = GetWord(&r);
			entry.nMMSReference = GetByte(&r);
		}
		if (fDescriptors)
			entry.nDescriptors = SkipDescriptors(&r);
		if (r.fOverrun)
			return;

		for (i = 0; i < nChannels; i++)
		{
			if (channels[i].nVCTID == nVCTID && channels[i].nChannel == entry.nChannel)
				break;
		}
		if (i < nChannels || nChannels == SCTE65_MAX_ENTRIES)
			continue;
		channels[nChannels] = entry;
		if (nChannels == 0)
			nSVCTProtocol = nProtocol;
		nChannels++;
		pfnNew(SCTE65_SVCT + nChannels - 1);
	}
}

BOOL Scte65_ParseSTT(BYTE * pSection, int nLength, SCTE65TIME * pTime)
{
	READER r;

	memset(pTime, 0, sizeof(*pTime));
	Open(&r, pSection, nLength);
	GetWord(&r);					// protocol version, zero
	pTime->dwSystemTime = GetDword(&r);
	pTime->nGPSOffset = GetByte(&r);
	if (r.fOverrun)
		return FALSE;
	while (r.nEnd - r.nPosition >= 2)
	{
		int nTag = GetByte(&r);
		int nBytes = GetByte(&r);
		BYTE * pData = Skip(&r, nBytes);

		if (pData == NULL)
			break;
		if (nTag == 0x96 && nBytes >= 2)	// daylight savings time. The bits are as in the ATSC table
			pTime->nDaylightSavings = pData[0] << 8 | pData[1];
	}
	return TRUE;
}

///////////////////////////////////////////////////////////////////////////////////////////////////

int Scte65_Count(int nList)
{
	switch(nList)
	{
	case SCTE65_NTT:
		return nNames;
	case SCTE65_MMS:
		return nMMS;
	case SCTE65_CDS:
		return nCDS;
	case SCTE65_SVCT:
		return nChannels;
	}
	return 0;
}

SCTE65CDS * Scte65_CDS(int nIndex)
{
	return nIndex >= 0 && nIndex < nCDS ? &cds[nIndex] : NULL;
}

SCTE65MMS * Scte65_MMS(int nIndex)
{
	return nIndex >= 0 && nIndex < nMMS ? &mms[nIndex] : NULL;
}

SCTE65NAME * Scte65_Name(int nIndex)
{
	return nIndex >= 0 && nIndex < nNames ? &names[nIndex] : NULL;
}

SCTE65CHANNEL * Scte65_Channel(int nIndex)
{
	return nIndex >= 0 && nIndex < nChannels ? &channels[nIndex] : NULL;
}

static int AddHz(int nBase, int nCount, int nStep)
{
	__int64 lnResult = nBase + (__int64)nCount * nStep;

	return (int)min(lnResult, 0x7fffffff);
}

// If a table changed, the last one with the reference is the right one
int Scte65_Frequency(int nCDSReference)
{
	int i;

	if (nCDSReference == 0)			// "not known"
		return 0;
	for (i = nCDS - 1; i >= 0; i--)
	{
		if (nCDSReference >= cds[i].nIndex && nCDSReference < cds[i].nIndex + cds[i].nCarriers)
			return AddHz(cds[i].nFirstCarrier, nCDSReference - cds[i].nIndex, cds[i].nSpacing);
	}
	return 0;
}

SCTE65MMS * Scte65_Mode(int nMMSReference)
{
	int i;

	for (i = nMMS - 1; i >= 0; i--)
	{
		if (mms[i].nIndex == nMMSReference)
			return &mms[i];
	}
	return NULL;
}

// The carriers from the first to the last
void Scte65_Range(SCTE65CDS * pCDS, int * pnFirst, int * pnLast)
{
	*pnFirst = *pnLast = pCDS->nFirstCarrier;
	if (pCDS->nCarriers > 1)
		*pnLast = AddHz(pCDS->nFirstCarrier, pCDS->nCarriers - 1, pCDS->nSpacing);
}

///////////////////////////////////////////////////////////////////////////////////////////////////
// Texts

static char * FromList(char ** szTexts, int nCount, int nIndex, char * szOther)
{
	return nIndex >= 0 && nIndex < nCount ? szTexts[nIndex] : szOther;
}
#define FROM_LIST(szTexts, nIndex, szOther) FromList(szTexts, sizeof(szTexts) / sizeof(szTexts[0]), nIndex, szOther)

static char * TransmissionSystem(int nSystem)
{
	static char * szTexts[] = {"unknown", "ITU-T annex A", "ITU-T annex B", "ITU-R", "ATSC", "DigiCipher", "ITU-T annex C", "ITU-T annex D"};

	return FROM_LIST(szTexts, nSystem, "reserved");
}

static char * Modulation(int nModulation)
{
	static char * szTexts[] = {"unknown", "QPSK", "BPSK", "OQPSK", "VSB 8", "VSB 16", "QAM 16", "QAM 32", "QAM 64", "QAM 80",
							   "QAM 96", "QAM 112", "QAM 128", "QAM 160", "QAM 192", "QAM 224", "QAM 256", "QAM 320", "QAM 384",
							   "QAM 448", "QAM 512", "QAM 640", "QAM 768", "QAM 896", "QAM 1024"};

	return FROM_LIST(szTexts, nModulation, "reserved");
}

static char * ChannelType(int nType)
{
	static char * szTexts[] = {"Normal", "Hidden"};

	return FROM_LIST(szTexts, nType, "Reserved");
}

static char * VideoStandard(int nStandard)
{
	static char * szTexts[] = {"NTSC", "PAL 625", "PAL 525", "SECAM", "MAC"};

	return FROM_LIST(szTexts, nStandard, "Reserved");
}

static char * SourceName(BOOL fApplication, int nID)
{
	int i;

	for (i = 0; i < nNames; i++)
	{
		if (names[i].nID == nID && names[i].fApplication == fApplication)
			return names[i].szName;
	}
	return "";
}

static char * IDType(BOOL fApplication)
{
	return fApplication ? "Application" : "Source";
}

static char LanguageCharacter(int nCharacter)
{
	nCharacter &= 0xff;
	return (char)(nCharacter >= 0x20 && nCharacter < 0x7f ? nCharacter : '?');
}

static void FormatHeading(char * szOutput, int nList)
{
	switch(nList)
	{
	case SCTE65_NTT:
		sprintf(szOutput, "NTT: %d items\r\nProtocol Version: %d\r\nLanguage Code: %c%c%c\r\n",
				nNames, nNTTProtocol, LanguageCharacter(nLanguage >> 16), LanguageCharacter(nLanguage >> 8), LanguageCharacter(nLanguage));
		break;
	case SCTE65_MMS:
	case SCTE65_CDS:
		sprintf(szOutput, "CDS: %d items\r\nMMS: %d items\r\nProtocol Version: %d\r\n", nCDS, nMMS, nNITProtocol);
		break;
	case SCTE65_SVCT:
		sprintf(szOutput, "S-VCT: %d items\r\nProtocol Version: %d\r\n", nChannels, nSVCTProtocol);
		break;
	}
}

static void FormatName(char * szOutput, SCTE65NAME * pName)
{
	sprintf(szOutput, "Source Name: %s\r\n%s ID: %d\r\nDescriptors: %d\r\n",
			pName->szName, IDType(pName->fApplication), pName->nID, pName->nDescriptors);
}

static void FormatMMS(char * szOutput, SCTE65MMS * pMMS)
{
	char szInnerCoding[32];

	DecodeFEC(pMMS->nInnerCoding, szInnerCoding, TRUE);
	sprintf(szOutput, "Transmission System: %s\r\nInner Coding: %s\r\nModulation Format: %s Split Stream: %d\r\nSymbol Rate: %.3f MSps (%d Sps)\r\n",
			TransmissionSystem(pMMS->nTransmissionSystem), szInnerCoding, Modulation(pMMS->nModulation), pMMS->nSplitStream,
			pMMS->nSymbolRate / 1e6, pMMS->nSymbolRate);
}

static void FormatCDS(char * szOutput, SCTE65CDS * pCDS)
{
	int nFirst, nLast;

	Scte65_Range(pCDS, &nFirst, &nLast);
	sprintf(szOutput, "Number of carriers: %d Spacing Unit: %d Hz\r\nFrequency Spacing: %d Hz Frequency Unit: %d Hz\r\nFirst Carrier: %d Hz Range: %.3f-%.3f MHz\r\n",
			pCDS->nCarriers, pCDS->nSpacingUnit, pCDS->nSpacing, pCDS->nFrequencyUnit, pCDS->nFirstCarrier, nFirst / 1e6, nLast / 1e6);
}

static void FormatChannel(char * szOutput, SCTE65CHANNEL * pChannel)
{
	szOutput += sprintf(szOutput, "VCT ID: %d\r\nVirtual Channel Number: %d\r\n%s ID %d %s\r\nTransport Type: %sMPEG-2 Path Select: %d\r\nChannel Type: %s CDS Reference: %d (%.3f MHz)\r\n",
						pChannel->nVCTID, pChannel->nChannel, IDType(pChannel->fApplication), pChannel->nSourceID,
						SourceName(pChannel->fApplication, pChannel->nSourceID), pChannel->fNonMPEG2 ? "non-" : "", pChannel->nPathSelect,
						ChannelType(pChannel->nChannelType), pChannel->nCDSReference, Scte65_Frequency(pChannel->nCDSReference) / 1e6);
	if (pChannel->fNonMPEG2)
		szOutput += sprintf(szOutput, "Scrambled: %d Video Standard: %s\r\n", pChannel->nScrambled, VideoStandard(pChannel->nVideoStandard));
	else
	{
		SCTE65MMS * pMMS = Scte65_Mode(pChannel->nMMSReference);

		szOutput += sprintf(szOutput, "Program Number: %d MMS Reference %d (%s %.3f MSps)\r\n",
							pChannel->nProgramNumber, pChannel->nMMSReference,
							Modulation(pMMS ? pMMS->nModulation : 0), pMMS ? pMMS->nSymbolRate / 1e6 : 0.0);
	}
	sprintf(szOutput, "Descriptors: %d\r\n", pChannel->nDescriptors);
}

void Scte65_Format(char * szOutput, int nItem)
{
	int nIndex = SCTE65_INDEX(nItem);

	szOutput[0] = '\0';
	if (nIndex == SCTE65_HEADING)
		FormatHeading(szOutput, SCTE65_LIST(nItem));
	else if (nIndex < Scte65_Count(SCTE65_LIST(nItem)))
	{
		switch(SCTE65_LIST(nItem))
		{
		case SCTE65_NTT:
			FormatName(szOutput, &names[nIndex]);
			break;
		case SCTE65_MMS:
			FormatMMS(szOutput, &mms[nIndex]);
			break;
		case SCTE65_CDS:
			FormatCDS(szOutput, &cds[nIndex]);
			break;
		case SCTE65_SVCT:
			FormatChannel(szOutput, &channels[nIndex]);
			break;
		}
	}
}

///////////////////////////////////////////////////////////////////////////////////////////////////
// The tree

static HTREEITEM AddHeading(HWND hWndTree, HTREEITEM * phItem, char * szText, int nItem)
{
	if (*phItem == NULL)
	{
		*phItem = AddItemToSITree(hWndTree, szText, 2, SI_PARSER_NIT + nItem, ICON_NETWORK, v->hNITRootTreeItem, TVI_LAST);
		TreeView_Expand(hWndTree, v->hNITRootTreeItem, TVE_EXPAND);
	}
	return *phItem;
}

static HTREEITEM AddRoot(HWND hWndTree, char * szTable, int nPID, int nItem, int nIcon)
{
	char szMask[128], szTemp[128];

	wsprintf(szMask, "%s PID %s", szTable, v->szOutputPIDFlags);
	wsprintf(szTemp, szMask, nPID);
	return AddItemToSITree(hWndTree, szTemp, 1, nItem, nIcon, NULL, v->pat.hPATTreeItem ? v->pat.hPATTreeItem : TVI_LAST);
}

// The names are sorted by the ID
static void AddNameItem(HWND hWndTree, int nIndex)
{
	SCTE65NAME * pName = &names[nIndex];
	HTREEITEM hAfter = TVI_FIRST;
	int nBefore = -1;
	char szTemp[SCTE65_NAME_SIZE + 32];
	int i;

	for (i = 0; i < nNames; i++)
	{
		if (names[i].hTreeItem != NULL && names[i].nID <= pName->nID && names[i].nID > nBefore)
		{
			nBefore = names[i].nID;
			hAfter = names[i].hTreeItem;
		}
	}
	sprintf(szTemp, pName->fApplication ? "App: %d - %s" : "%d - %s", pName->nID, pName->szName);
	pName->hTreeItem = AddItemToSITree(hWndTree, szTemp, 3, SI_PARSER_NIT + SCTE65_NTT + nIndex, ICON_NETWORK,
									   AddHeading(hWndTree, &hNTTItem, "NTT", SCTE65_NTT + SCTE65_HEADING), hAfter);
}

// The channels by the table and their number
static void AddChannelItem(HWND hWndTree, int nIndex)
{
	SCTE65CHANNEL * pChannel = &channels[nIndex];
	__int64 lnNumber = (__int64)pChannel->nVCTID << 16 | pChannel->nChannel;
	__int64 lnBefore = -1;
	HTREEITEM hAfter = TVI_FIRST;
	char szTemp[64];
	int i;

	for (i = 0; i < nChannels; i++)
	{
		__int64 lnOther = (__int64)channels[i].nVCTID << 16 | channels[i].nChannel;

		if (channels[i].hTreeItem != NULL && lnOther < lnNumber && lnOther > lnBefore)
		{
			lnBefore = lnOther;
			hAfter = channels[i].hTreeItem;
		}
	}
	sprintf(szTemp, "%d/%d", pChannel->nVCTID, pChannel->nChannel);
	pChannel->hTreeItem = AddItemToSITree(hWndTree, szTemp, 3, SI_PARSER_NIT + SCTE65_SVCT + nIndex, ICON_NETWORK,
										  AddHeading(hWndTree, &hSVCTItem, "S-VCT", SCTE65_SVCT + SCTE65_HEADING), hAfter);
}

void Scte65_AddTreeItem(HWND hWndTree, int nItem)
{
	int nIndex = SCTE65_INDEX(nItem);
	char szTemp[128];

	// The message may be from before tuning
	if (nIndex >= Scte65_Count(SCTE65_LIST(nItem)))
		return;
	if (v->hNITRootTreeItem == NULL)
		v->hNITRootTreeItem = AddRoot(hWndTree, "NIT", SCTE65_PID, SI_PARSER_NIT + 0x0fffffff, ICON_NETWORK);

	switch(SCTE65_LIST(nItem))
	{
	case SCTE65_NTT:
		if (names[nIndex].hTreeItem == NULL)
			AddNameItem(hWndTree, nIndex);
		break;
	case SCTE65_MMS:
		if (hMMSItems[nIndex] != NULL)
			break;
		sprintf(szTemp, "MMS: %s %.3f MSps", Modulation(mms[nIndex].nModulation), mms[nIndex].nSymbolRate / 1e6);
		hMMSItems[nIndex] = AddItemToSITree(hWndTree, szTemp, 3, SI_PARSER_NIT + nItem, ICON_NETWORK,
											AddHeading(hWndTree, &hNITItem, "NIT", SCTE65_CDS + SCTE65_HEADING), TVI_LAST);
		break;
	case SCTE65_CDS:
		{
			int nFirst, nLast;

			if (hCDSItems[nIndex] != NULL)
				break;
			Scte65_Range(&cds[nIndex], &nFirst, &nLast);
			if (nFirst == nLast)
				sprintf(szTemp, "CDS: %.1f MHz", nFirst / 1e6);
			else
				sprintf(szTemp, "CDS: %.1f-%.1f MHz", nFirst / 1e6, nLast / 1e6);
			hCDSItems[nIndex] = AddItemToSITree(hWndTree, szTemp, 3, SI_PARSER_NIT + nItem, ICON_NETWORK,
												AddHeading(hWndTree, &hNITItem, "NIT", SCTE65_CDS + SCTE65_HEADING), TVI_LAST);
		}
		break;
	case SCTE65_SVCT:
		if (channels[nIndex].hTreeItem == NULL)
			AddChannelItem(hWndTree, nIndex);
		break;
	}
}

///////////////////////////////////////////////////////////////////////////////////////////////////
// Export

static void XMLNumber(HANDLE hFile, char * szTag, int nValue)
{
	char szTemp[128];

	sprintf(szTemp, "    <%s>%d</%s>", szTag, nValue, szTag);
	WriteHTMLLine(hFile, szTemp);
}

static void XMLText(HANDLE hFile, char * szTag, char * szText)
{
	char szTemp[128 + SCTE65_NAME_SIZE * 6];
	int nOutput = sprintf(szTemp, "    <%s>", szTag);

	for (; *szText != '\0'; szText++)
	{
		switch(*szText)
		{
		case '&':
			nOutput += sprintf(&szTemp[nOutput], "&amp;");
			break;
		case '<':
			nOutput += sprintf(&szTemp[nOutput], "&lt;");
			break;
		case '>':
			nOutput += sprintf(&szTemp[nOutput], "&gt;");
			break;
		default:
			szTemp[nOutput++] = *szText;
		}
	}
	sprintf(&szTemp[nOutput], "</%s>", szTag);
	WriteHTMLLine(hFile, szTemp);
}

void Scte65_ExportXML(HANDLE hFile)
{
	int i;

	WriteHTMLLine(hFile, " <SCTE-NIT>");
	WriteHTMLLine(hFile, "  <NTT>");
	for (i = 0; i < nNames; i++)
	{
		WriteHTMLLine(hFile, "   <NTT-ITEM>");
		XMLNumber(hFile, "NUMBER", i + 1);
		XMLNumber(hFile, names[i].fApplication ? "APPLICATION-ID" : "SOURCE-ID", names[i].nID);
		XMLText(hFile, "NAME", names[i].szName);
		WriteHTMLLine(hFile, "   </NTT-ITEM>");
	}
	WriteHTMLLine(hFile, "  </NTT>");

	WriteHTMLLine(hFile, "  <MMS>");
	for (i = 0; i < nMMS; i++)
	{
		char szInnerCoding[32];

		DecodeFEC(mms[i].nInnerCoding, szInnerCoding, TRUE);
		WriteHTMLLine(hFile, "   <MMS-ITEM>");
		XMLNumber(hFile, "NUMBER", mms[i].nIndex);
		XMLText(hFile, "INNER-CODING", szInnerCoding);
		XMLText(hFile, "TRANSMISSION-SYSTEM", TransmissionSystem(mms[i].nTransmissionSystem));
		XMLText(hFile, "MODULATION-FORMAT", Modulation(mms[i].nModulation));
		XMLNumber(hFile, "SPLIT-STREAM-MODE", mms[i].nSplitStream);
		XMLNumber(hFile, "SYMBOL-RATE", mms[i].nSymbolRate);
		WriteHTMLLine(hFile, "   </MMS-ITEM>");
	}
	WriteHTMLLine(hFile, "  </MMS>");

	WriteHTMLLine(hFile, "  <CDS>");
	for (i = 0; i < nCDS; i++)
	{
		int nFirst, nLast;

		Scte65_Range(&cds[i], &nFirst, &nLast);
		WriteHTMLLine(hFile, "   <CDS-ITEM>");
		XMLNumber(hFile, "NUMBER", cds[i].nIndex);
		XMLNumber(hFile, "NUMBER-OF-CARRIERS", cds[i].nCarriers);
		XMLNumber(hFile, "SPACING-MULTIPLIER-HZ", cds[i].nSpacingUnit);
		XMLNumber(hFile, "FREQUENCY-SPACING-HZ", cds[i].nSpacing);
		XMLNumber(hFile, "FREQUENCY-MULTIPLIER-HZ", cds[i].nFrequencyUnit);
		XMLNumber(hFile, "FIRST-CARRIER-HZ", cds[i].nFirstCarrier);
		XMLNumber(hFile, "START-FREQUENCY-HZ", nFirst);
		XMLNumber(hFile, "END-FREQUENCY-HZ", nLast);
		WriteHTMLLine(hFile, "   </CDS-ITEM>");
	}
	WriteHTMLLine(hFile, "  </CDS>");

	WriteHTMLLine(hFile, "  <SVCT>");
	for (i = 0; i < nChannels; i++)
	{
		SCTE65CHANNEL * pChannel = &channels[i];

		WriteHTMLLine(hFile, "   <SVCT-ITEM>");
		XMLNumber(hFile, "NUMBER", i + 1);
		XMLNumber(hFile, "VCT-ID", pChannel->nVCTID);
		XMLNumber(hFile, "VIRTUAL-CHANNEL-NUMBER", pChannel->nChannel);
		XMLNumber(hFile, pChannel->fApplication ? "APPLICATION-ID" : "SOURCE-ID", pChannel->nSourceID);
		XMLText(hFile, "CHANNEL-TYPE", ChannelType(pChannel->nChannelType));
		XMLNumber(hFile, "TRANSPORT-TYPE", pChannel->fNonMPEG2);
		XMLNumber(hFile, "PATH-SELECT", pChannel->nPathSelect);
		XMLNumber(hFile, "CDS-REFERENCE", pChannel->nCDSReference);
		if (pChannel->fNonMPEG2)
		{
			XMLText(hFile, "VIDEO-STANDARD", VideoStandard(pChannel->nVideoStandard));
			XMLNumber(hFile, "SCRAMBLED", pChannel->nScrambled);
		}
		else
		{
			XMLNumber(hFile, "MMS-REFERENCE", pChannel->nMMSReference);
			XMLNumber(hFile, "PROGRAM-NUMBER", pChannel->nProgramNumber);
		}
		WriteHTMLLine(hFile, "   </SVCT-ITEM>");
	}
	WriteHTMLLine(hFile, "  </SVCT>");
	WriteHTMLLine(hFile, " </SCTE-NIT>");
}

void Scte65_ExportHTML(HANDLE hFile)
{
	static int nLists[] = {SCTE65_NTT, SCTE65_MMS, SCTE65_CDS, SCTE65_SVCT};
	BOOL fNeedLine = FALSE;
	int i, j;

	WriteHTMLLine(hFile, "<A NAME=\"nit\">");
	WriteHTMLLine(hFile, "<H3>SCTE Network Information Table</H3>");
	for (i = 0; i < sizeof(nLists) / sizeof(nLists[0]); i++)
	{
		for (j = 0; j < Scte65_Count(nLists[i]); j++)
		{
			char szTemp[2048];

			if (fNeedLine)
				WriteHTMLLine(hFile, "<HR ALIGN=LEFT>");
			Scte65_Format(szTemp, nLists[i] + j);
			WriteHTMLASCII(hFile, szTemp);
			fNeedLine = TRUE;
		}
	}
}

///////////////////////////////////////////////////////////////////////////////////////////////////
// The megaframe initialization packet

int Mip_Length(BYTE * pPacket)
{
	// The bytes up to the end of the CRC. It has to have the fields up to the length of the
	// individual addressing and the CRC, and there's no adaptation field
	int nLength = pPacket[5] + 6;

	if ((pPacket[3] & 0x30) != 0x10 || nLength < 24 || nLength > 188)
		return 0;
	return nLength;
}

void Mip_Parse(BYTE * pPacket)
{
	MIP entry;

	entry.nSynchronizationID = pPacket[4];
	entry.fPeriodic = pPacket[8] >> 7;
	entry.nTimestamp = pPacket[10] << 16 | pPacket[11] << 8 | pPacket[12];
	entry.nMaximumDelay = pPacket[13] << 16 | pPacket[14] << 8 | pPacket[15];
	entry.nConstellation = pPacket[16] >> 6;
	entry.nHierarchy = pPacket[16] >> 3 & 7;
	entry.nCodeRate = pPacket[16] & 7;
	entry.nGuardInterval = pPacket[17] >> 6;
	entry.nTransmissionMode = pPacket[17] >> 4 & 3;
	entry.nBandwidth = pPacket[17] >> 2 & 3;
	entry.nPriority = pPacket[17] >> 1 & 1;
	mip = entry;
}

void Mip_Format(char * szOutput)
{
	static char * szBandwidths[] = {"7 MHz", "8 MHz", "6 MHz", "other"};
	char szConstellation[64], szHierarchy[64], szCodeRate[64], szGuardInterval[64], szMode[64];

	FormatDVBTConstellation(szConstellation, mip.nConstellation);
	FormatDVBTHierarchyInformation(szHierarchy, mip.nHierarchy);
	FormatDVBTCodeRate(szCodeRate, mip.nCodeRate);
	FormatDVBTGuardInterval(szGuardInterval, mip.nGuardInterval);
	FormatDVBTTransmissionMode(szMode, mip.nTransmissionMode);
	sprintf(szOutput, "Synchronization ID: 0x%02x Periodic Mode: %s\r\nSynchronization Timestamp: %d Maximum Delay: %d\r\nConstellation: %s Hierarchy: %s\r\nCode Rate: %s Guard Interval: %s\r\nTransmission Mode: %s Bandwidth: %s\r\nPriority: %s Priority TS\r\n",
			mip.nSynchronizationID, mip.fPeriodic ? "periodic" : "aperiodic", mip.nTimestamp, mip.nMaximumDelay,
			szConstellation, szHierarchy, szCodeRate, szGuardInterval, szMode, szBandwidths[mip.nBandwidth],
			mip.nPriority ? "Non-hierarchical or High" : "Low");
}

// Shows the time of the last one
void Mip_AddTreeItem(HWND hWndTree)
{
	char szTemp[64];

	sprintf(szTemp, "%.6f secs", mip.nTimestamp * 1e-7);
	if (hMIPRootItem == NULL)
	{
		hMIPRootItem = AddRoot(hWndTree, "MIP", MIP_PID, SI_PARSER_NOP, ICON_TIME);
		hMIPItem = AddItemToSITree(hWndTree, szTemp, 2, SI_PARSER_SIT, ICON_TIME, hMIPRootItem, TVI_LAST);
		TreeView_Expand(hWndTree, hMIPRootItem, TVE_EXPAND);
	}
	else
	{
		TVITEM tvi;

		memset(&tvi, 0, sizeof(tvi));
		tvi.hItem = hMIPItem;
		tvi.mask = TVIF_TEXT;
		tvi.pszText = szTemp;
		TreeView_SetItem(hWndTree, &tvi);
	}
}

///////////////////////////////////////////////////////////////////////////////////////////////////
// The ISDB-T information packet. As in 2.8.57 only the number of the branch is used

int Iip_Parse(BYTE * pPacket)
{
	// Header, pointer, 20 bytes of modulation control, branch, last branch, length
	int nBranch = pPacket[26];

	if ((pPacket[3] & 0x30) != 0x10 || 29 + pPacket[28] > 188)
		return -1;
	nIIPLastBranch = pPacket[27];
	if (bIIPBranchSeen[nBranch])
		return -1;
	bIIPBranchSeen[nBranch] = TRUE;
	return nBranch;
}

void Iip_Format(char * szOutput, int nBranch)
{
	sprintf(szOutput, "IIP Branch Number: %d Last Branch Number: %d\r\n", nBranch, nIIPLastBranch);
}

void Iip_AddTreeItem(HWND hWndTree, int nBranch)
{
	char szTemp[64];

	if (hIIPRootItem == NULL)
		hIIPRootItem = AddRoot(hWndTree, "IIP", IIP_PID, SI_PARSER_NOP, ICON_IIP);
	sprintf(szTemp, "Index %d", nBranch);
	AddItemToSITree(hWndTree, szTemp, 2, SI_PARSER_CDT + nBranch, ICON_IIP, hIIPRootItem, TVI_LAST);
}
