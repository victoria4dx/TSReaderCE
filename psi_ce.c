// psi_ce.c - reads the services of a transponder and their PIDs from packets, see psi_ce.h
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include "TSReader.h"
#include "charset_257.h"
#include "psi_ce.h"

void DecodeStreamType(int nStreamType, char * szStreamTypeEnglish, int nPMTIndex, int nESIndex);

#define MAX_SERVICES 512
#define MAX_SECTION 4096
#define PID_PAT 0x0000
#define PID_NIT 0x0010
#define PID_SDT 0x0011
#define PID_ATSC 0x1ffb

typedef struct tagSECTION
{
	int nHave;						// bytes in b[], -1: wait for the next beginning
	int nContinuity;
	BYTE b[MAX_SECTION + 184];
} SECTION;

typedef struct tagTABLE				// one with several sections
{
	int nVersion;					// -1: nothing yet
	BYTE bSeen[32];
	int nSeen, nLast;
} TABLE;

typedef struct tagNAME
{
	int nService, nType;
	BOOL fFreeCA;
	char szName[128], szProvider[128];
} NAME;

struct tagPSI
{
	SECTION * pSection[8192];		// only for the PIDs that have been asked for
	BYTE bSeen[8192];				// 1: packets, 2: scrambled ones
	TABLE pat, sdt, nit, vct;
	int nTransportStreamID, nOriginalNetworkID, nPMTs;
	char szNetwork[128];
	PSISERVICE * pServices;
	int nServices, nServiceSpace;
	NAME * pNames;
	int nNames, nNameSpace;
	DWORD64 lnPackets;
};

static BOOL Listen(PSI * p, int nPID)
{
	nPID &= 0x1fff;
	if (p->pSection[nPID] == NULL)
	{
		p->pSection[nPID] = LocalAlloc(LMEM_FIXED, sizeof(SECTION));
		if (p->pSection[nPID] != NULL)
		{
			p->pSection[nPID]->nHave = -1;
			p->pSection[nPID]->nContinuity = -1;
		}
	}
	return p->pSection[nPID] != NULL;
}

PSI * Psi_Open()
{
	PSI * p = LocalAlloc(LPTR, sizeof(PSI));

	if (p == NULL)
		return NULL;
	p->pat.nVersion = p->sdt.nVersion = p->nit.nVersion = p->vct.nVersion = -1;
	p->nTransportStreamID = p->nOriginalNetworkID = -1;
	if (!Listen(p, PID_PAT) || !Listen(p, PID_NIT) || !Listen(p, PID_SDT) || !Listen(p, PID_ATSC))
	{
		Psi_Close(p);
		return NULL;
	}
	return p;
}

void Psi_Close(PSI * p)
{
	int i;

	if (p == NULL)
		return;
	for (i = 0; i < 8192; i++)
		LocalFree(p->pSection[i]);
	LocalFree(p->pServices);
	LocalFree(p->pNames);
	LocalFree(p);
}

static BOOL IsCRCGood(BYTE * p, int nLength)
{
	DWORD dwCRC = 0xffffffff;
	int i;

	while (nLength-- > 0)
	{
		dwCRC ^= (DWORD)*p++ << 24;
		for (i = 0; i < 8; i++)
			dwCRC = dwCRC & 0x80000000 ? dwCRC << 1 ^ 0x04c11db7 : dwCRC << 1;
	}
	return dwCRC == 0;
}

// One more entry of a list that grows. The new entry is empty
static void * AddEntry(void ** ppList, int * pnCount, int * pnSpace, int nSize, int nMaximum)
{
	BYTE * pNew;

	if (*pnCount >= nMaximum)
		return NULL;
	if (*pnCount == *pnSpace)
	{
		int nSpace = *pnSpace + 16;

		pNew = LocalAlloc(LPTR, nSpace * nSize);
		if (pNew == NULL)
			return NULL;
		if (*ppList != NULL)
			memcpy(pNew, *ppList, *pnCount * nSize);
		LocalFree(*ppList);
		*ppList = pNew;
		*pnSpace = nSpace;
	}
	return (BYTE *)*ppList + nSize * (*pnCount)++;
}

static PSISERVICE * FindService(PSI * p, int nProgram)
{
	int i;

	for (i = 0; i < p->nServices; i++)
		if (p->pServices[i].nProgram == nProgram)
			return &p->pServices[i];
	return NULL;
}

static NAME * FindName(PSI * p, int nService)
{
	int i;

	for (i = 0; i < p->nNames; i++)
		if (p->pNames[i].nService == nService)
			return &p->pNames[i];
	return NULL;
}

// TRUE: not seen yet. A new version starts again
static BOOL NewSection(TABLE * pTable, BYTE * pSection)
{
	int nVersion = pSection[5] >> 1 & 31, nNumber = pSection[6];

	if ((pSection[5] & 1) == 0)
		return FALSE;				// only valid next
	if (pTable->nVersion != nVersion)
	{
		memset(pTable, 0, sizeof(*pTable));
		pTable->nVersion = nVersion;
	}
	pTable->nLast = pSection[7];
	if (nNumber > pTable->nLast || (pTable->bSeen[nNumber / 8] & 1 << nNumber % 8))
		return FALSE;
	pTable->bSeen[nNumber / 8] |= 1 << nNumber % 8;
	pTable->nSeen++;
	return TRUE;
}

static BOOL IsTableComplete(TABLE * pTable)
{
	return pTable->nVersion != -1 && pTable->nSeen == pTable->nLast + 1;
}

static BYTE * FindDescriptor(BYTE * p, int nLength, BYTE bTag, int * pnLength)
{
	while (nLength >= 2 && nLength >= p[1] + 2)
	{
		if (p[0] == bTag)
		{
			*pnLength = p[1];
			return p + 2;
		}
		nLength -= p[1] + 2;
		p += p[1] + 2;
	}
	return NULL;
}

static void ParsePAT(PSI * p, BYTE * b, int nLength)
{
	int i;

	if (b[0] != 0 || !NewSection(&p->pat, b))
		return;
	p->nTransportStreamID = b[3] << 8 | b[4];
	for (i = 8; i + 4 <= nLength - 4; i += 4)
	{
		int nProgram = b[i] << 8 | b[i + 1], nPID = (b[i + 2] & 0x1f) << 8 | b[i + 3];
		PSISERVICE * pService;

		if (nProgram == 0)
		{
			if (nPID >= 0x10 && nPID != 0x1fff)
				Listen(p, nPID);
			continue;
		}
		if (FindService(p, nProgram) != NULL || nPID < 0x10 || nPID == 0x1fff)
			continue;
		pService = AddEntry((void **)&p->pServices, &p->nServices, &p->nServiceSpace, sizeof(PSISERVICE), MAX_SERVICES);
		if (pService == NULL)
			break;
		pService->nProgram = nProgram;
		pService->nPMTPID = nPID;
		pService->nPCRPID = 0x1fff;
		Listen(p, nPID);
	}
}

// Streams whose type says too little
static void DescribeStream(PSIPID * pPID, BYTE * pDescriptors, int nLength)
{
	static struct { BYTE bTag, bKind; char * szName; } tag[] = {{0x6a, PSI_KIND_AUDIO, "Dolby AC3 Audio"}, {0x7a, PSI_KIND_AUDIO, "Dolby E-AC3 Audio"},
		{0x7b, PSI_KIND_AUDIO, "DTS Audio"}, {0x7c, PSI_KIND_AUDIO, "MPEG AAC Audio"}, {0x59, PSI_KIND_OTHER, "DVB Subtitles"},
		{0x56, PSI_KIND_OTHER, "Teletext"}, {0x46, PSI_KIND_OTHER, "Teletext"}, {0x45, PSI_KIND_OTHER, "VBI Data"}, {0x6f, PSI_KIND_OTHER, "Application Information"}};
	static struct { char * szFormat; BYTE bKind; char * szName; } format[] = {{"AC-3", PSI_KIND_AUDIO, "Dolby AC3 Audio"}, {"EAC3", PSI_KIND_AUDIO, "Dolby E-AC3 Audio"},
		{"AC-4", PSI_KIND_AUDIO, "Dolby AC4 Audio"}, {"BSSD", PSI_KIND_AUDIO, "SMPTE 302M Audio"}, {"Opus", PSI_KIND_AUDIO, "Opus Audio"}, {"DTS1", PSI_KIND_AUDIO, "DTS Audio"},
		{"DTS2", PSI_KIND_AUDIO, "DTS Audio"}, {"DTS3", PSI_KIND_AUDIO, "DTS Audio"}, {"HEVC", PSI_KIND_VIDEO, "H.265 Video"}, {"VC-1", PSI_KIND_VIDEO, "VC1 Video"},
		{"KLVA", PSI_KIND_OTHER, "KLV Metadata"}, {"CUEI", PSI_KIND_OTHER, "CUE Messages"}};
	BYTE * pData;
	int i, n;

	for (i = 0; i < sizeof(tag) / sizeof(tag[0]); i++)
	{
		if (FindDescriptor(pDescriptors, nLength, tag[i].bTag, &n) != NULL)
		{
			strcpy(pPID->szName, tag[i].szName);
			pPID->bKind = tag[i].bKind;
			return;
		}
	}
	pData = FindDescriptor(pDescriptors, nLength, 0x7f, &n);
	if (pData != NULL && n > 0 && pData[0] == 0x15)
	{
		strcpy(pPID->szName, "Dolby AC4 Audio");
		pPID->bKind = PSI_KIND_AUDIO;
		return;
	}
	pData = FindDescriptor(pDescriptors, nLength, 0x05, &n);
	for (i = 0; pData != NULL && n >= 4 && i < sizeof(format) / sizeof(format[0]); i++)
	{
		if (memcmp(pData, format[i].szFormat, 4) == 0)
		{
			strcpy(pPID->szName, format[i].szName);
			pPID->bKind = format[i].bKind;
			return;
		}
	}
	strcpy(pPID->szName, "Private data");
}

static BYTE KindOfStream(int nStreamType)
{
	static BYTE bVideo[] = {0x01, 0x02, 0x10, 0x1b, 0x1e, 0x1f, 0x20, 0x21, 0x24, 0x32, 0x33, 0x42, 0x80, 0xea};
	static BYTE bAudio[] = {0x03, 0x04, 0x0f, 0x11, 0x1c, 0x2d, 0x2e, 0x81, 0x83, 0x85, 0x87, 0xe6};

	return memchr(bVideo, nStreamType, sizeof(bVideo)) != NULL ? PSI_KIND_VIDEO : memchr(bAudio, nStreamType, sizeof(bAudio)) != NULL ? PSI_KIND_AUDIO : PSI_KIND_OTHER;
}

static void ParsePMT(PSI * p, BYTE * b, int nLength)
{
	PSISERVICE * pService;
	int i, n, nEnd = nLength - 4;

	if (b[0] != 2 || nLength < 16 || (b[5] & 1) == 0)
		return;
	pService = FindService(p, b[3] << 8 | b[4]);
	if (pService == NULL || pService->fPMT)
		return;
	pService->nPCRPID = (b[8] & 0x1f) << 8 | b[9];
	n = (b[10] & 0x0f) << 8 | b[11];
	if (12 + n > nEnd)
		return;
	pService->fScrambled = FindDescriptor(b + 12, n, 0x09, &i) != NULL;
	for (i = 12 + n; i + 5 <= nEnd && pService->nPIDs < PSI_MAX_PIDS; i += 5 + n)
	{
		PSIPID * pPID = &pService->pid[pService->nPIDs];
		char szName[256] = {0};
		BYTE * pLanguage;
		int nLanguage;

		n = (b[i + 3] & 0x0f) << 8 | b[i + 4];
		if (i + 5 + n > nEnd)
			break;
		pPID->bStreamType = b[i];
		pPID->nPID = (b[i + 1] & 0x1f) << 8 | b[i + 2];
		pPID->bKind = KindOfStream(b[i]);
		DecodeStreamType(b[i], szName, -1, -1);
		lstrcpyn(pPID->szName, szName, sizeof(pPID->szName));
		if (b[i] == 0x06 || (b[i] >= 0x80 && pPID->bKind == PSI_KIND_OTHER && FindDescriptor(b + i + 5, n, 0x05, &nLanguage) != NULL))
			DescribeStream(pPID, b + i + 5, n);
		pLanguage = FindDescriptor(b + i + 5, n, 0x0a, &nLanguage);
		if (pLanguage != NULL && nLanguage >= 3 && pLanguage[0] >= 'A' && pLanguage[0] <= 'z' && pLanguage[1] >= 'A' && pLanguage[1] <= 'z' && pLanguage[2] >= 'A' && pLanguage[2] <= 'z')
			memcpy(pPID->szLanguage, pLanguage, 3);
		if (FindDescriptor(b + i + 5, n, 0x09, &nLanguage) != NULL)
			pService->fScrambled = TRUE;
		pService->nPIDs++;
	}
	pService->fPMT = TRUE;
	p->nPMTs++;
}

static void ParseSDT(PSI * p, BYTE * b, int nLength)
{
	int i, n;

	if (b[0] != 0x42 || nLength < 15 || !NewSection(&p->sdt, b))
		return;
	p->nOriginalNetworkID = b[8] << 8 | b[9];
	for (i = 11; i + 5 <= nLength - 4; i += 5 + n)
	{
		int nService = b[i] << 8 | b[i + 1], nData;
		BYTE * pData;
		NAME * pName;

		n = (b[i + 3] & 0x0f) << 8 | b[i + 4];
		if (i + 5 + n > nLength - 4)
			break;
		pName = FindName(p, nService);
		if (pName == NULL)
			pName = AddEntry((void **)&p->pNames, &p->nNames, &p->nNameSpace, sizeof(NAME), 4096);
		if (pName == NULL)
			break;
		pName->nService = nService;
		pName->fFreeCA = (b[i + 3] & 0x10) != 0;
		pData = FindDescriptor(b + i + 5, n, 0x48, &nData);
		if (pData != NULL && nData >= 3 && 3 + pData[1] <= nData)
		{
			int nProvider = pData[1], nName = pData[2 + nProvider];

			pName->nType = pData[0];
			Text_Copy(pName->szProvider, sizeof(pName->szProvider), Text_Descriptor(pData + 2, nProvider));
			if (3 + nProvider + nName <= nData)
				Text_Copy(pName->szName, sizeof(pName->szName), Text_Descriptor(pData + 3 + nProvider, nName));
		}
	}
}

static void ParseNIT(PSI * p, BYTE * b, int nLength)
{
	BYTE * pData;
	int n, nData;

	if (b[0] != 0x40 || nLength < 14 || !NewSection(&p->nit, b))
		return;
	n = (b[8] & 0x0f) << 8 | b[9];
	if (10 + n > nLength - 4 || p->szNetwork[0] != '\0')
		return;
	pData = FindDescriptor(b + 10, n, 0x40, &nData);
	if (pData != NULL)
		Text_Copy(p->szNetwork, sizeof(p->szNetwork), Text_Descriptor(pData, nData));
}

static void ParseVCT(PSI * p, BYTE * b, int nLength)
{
	int i, j, n, nChannel;

	if ((b[0] != 0xc8 && b[0] != 0xc9) || nLength < 14 || !NewSection(&p->vct, b))
		return;
	for (i = 10, nChannel = 0; nChannel < b[9] && i + 32 <= nLength - 4; nChannel++, i += 32 + n)
	{
		int nProgram = b[i + 24] << 8 | b[i + 25];
		WCHAR szWide[8] = {0};
		NAME * pName;

		n = (b[i + 30] & 0x03) << 8 | b[i + 31];
		if (nProgram == 0 || nProgram == 0xffff || (pName = FindName(p, nProgram)) != NULL)
			continue;
		pName = AddEntry((void **)&p->pNames, &p->nNames, &p->nNameSpace, sizeof(NAME), 4096);
		if (pName == NULL)
			break;
		pName->nService = nProgram;
		pName->nType = (b[i + 27] & 0x3f) == 3 ? 2 : (b[i + 27] & 0x3f) == 4 ? 0x0c : 1;
		for (j = 0; j < 7; j++)
			szWide[j] = b[i + j * 2] << 8 | b[i + j * 2 + 1];
		WideCharToMultiByte(CP_UTF8, 0, szWide, -1, pName->szName, sizeof(pName->szName), NULL, NULL);
	}
}

static void ParseSection(PSI * p, int nPID, BYTE * b, int nLength)
{
	if (nLength < 12 || (b[1] & 0x80) == 0 || !IsCRCGood(b, nLength))
		return;
	if (nPID == PID_PAT)
		ParsePAT(p, b, nLength);
	else if (nPID == PID_SDT)
		ParseSDT(p, b, nLength);
	else if (nPID == PID_ATSC)
		ParseVCT(p, b, nLength);
	else if (b[0] == 0x40)
		ParseNIT(p, b, nLength);
	else
		ParsePMT(p, b, nLength);
}

static void AddPayload(PSI * p, int nPID, SECTION * pSection, BYTE * pData, int nLength)
{
	if (pSection->nHave < 0)
		return;
	memcpy(pSection->b + pSection->nHave, pData, nLength);	// nHave is below MAX_SECTION, there's room for a packet more
	pSection->nHave += nLength;
	while (pSection->nHave >= 3)
	{
		int nSection = ((pSection->b[1] & 0x0f) << 8 | pSection->b[2]) + 3;

		if (pSection->b[0] == 0xff || nSection > MAX_SECTION)
		{
			pSection->nHave = -1;	// stuffing until the next beginning
			return;
		}
		if (pSection->nHave < nSection)
			return;
		ParseSection(p, nPID, pSection->b, nSection);
		pSection->nHave -= nSection;
		memmove(pSection->b, pSection->b + nSection, pSection->nHave);
	}
}

void Psi_Packets(PSI * p, BYTE * pData, int nLength)
{
	for (; nLength >= 188; nLength -= 188, pData += 188)
	{
		int nPID = (pData[1] & 0x1f) << 8 | pData[2], nOffset = 4, nContinuity = pData[3] & 15;
		SECTION * pSection;

		if (pData[0] != 0x47 || (pData[1] & 0x80))
			continue;
		p->lnPackets++;
		p->bSeen[nPID] |= pData[3] & 0xc0 ? 2 : 1;
		pSection = p->pSection[nPID];
		if (pSection == NULL || (pData[3] & 0xc0) || (pData[3] & 0x10) == 0)
			continue;
		if (pData[3] & 0x20)
			nOffset += 1 + pData[4];
		if (nOffset >= 188 || nContinuity == pSection->nContinuity)
			continue;				// nothing in it, or sent twice
		if (nContinuity != ((pSection->nContinuity + 1) & 15))
			pSection->nHave = -1;
		pSection->nContinuity = nContinuity;
		if (pData[1] & 0x40)
		{
			int nPointer = pData[nOffset++];

			if (nOffset + nPointer >= 188)
			{
				pSection->nHave = -1;
				continue;
			}
			AddPayload(p, nPID, pSection, pData + nOffset, nPointer);
			pSection->nHave = 0;
			nOffset += nPointer;
		}
		AddPayload(p, nPID, pSection, pData + nOffset, 188 - nOffset);
	}
}

DWORD64 Psi_GetPacketCount(PSI * p)
{
	return p->lnPackets;
}

BOOL Psi_HasPAT(PSI * p)
{
	return IsTableComplete(&p->pat);
}

BOOL Psi_HasNames(PSI * p)
{
	return p->nNames > 0;
}

BOOL Psi_HasPIDs(PSI * p)
{
	return Psi_HasPAT(p) && p->nPMTs == p->nServices;
}

BOOL Psi_IsComplete(PSI * p)
{
	return Psi_HasPIDs(p) && (IsTableComplete(&p->sdt) || IsTableComplete(&p->vct) || p->nServices == 0);
}

void Psi_GetResult(PSI * p, PSIRESULT * pResult)
{
	int i, j;

	memset(pResult, 0, sizeof(*pResult));
	pResult->nTransportStreamID = p->nTransportStreamID;
	pResult->nOriginalNetworkID = p->nOriginalNetworkID;
	strcpy(pResult->szNetwork, p->szNetwork);
	if (p->nServices == 0 || (pResult->pServices = LocalAlloc(LMEM_FIXED, p->nServices * sizeof(PSISERVICE))) == NULL)
		return;
	memcpy(pResult->pServices, p->pServices, p->nServices * sizeof(PSISERVICE));
	pResult->nServices = p->nServices;
	for (i = 0; i < pResult->nServices; i++)
	{
		PSISERVICE * pService = &pResult->pServices[i];
		NAME * pName = FindName(p, pService->nProgram);
		BOOL fVideo = FALSE, fAudio = FALSE, fSeen = FALSE, fScrambled = FALSE;

		for (j = 0; j < pService->nPIDs; j++)
		{
			PSIPID * pPID = &pService->pid[j];

			if (pPID->bKind == PSI_KIND_OTHER)
				continue;
			fVideo |= pPID->bKind == PSI_KIND_VIDEO;
			fAudio |= pPID->bKind == PSI_KIND_AUDIO;
			fSeen |= p->bSeen[pPID->nPID] != 0;
			fScrambled |= (p->bSeen[pPID->nPID] & 2) != 0;
		}
		pService->nKind = fVideo ? PSI_SERVICE_TV : fAudio ? PSI_SERVICE_RADIO : PSI_SERVICE_DATA;
		if (pName != NULL)
		{
			strcpy(pService->szName, pName->szName);
			strcpy(pService->szProvider, pName->szProvider);
			pService->fScrambled |= pName->fFreeCA;
			if (!pService->fPMT)
				pService->nKind = pName->nType == 2 || pName->nType == 0x0a ? PSI_SERVICE_RADIO : pName->nType == 0x0c || pName->nType == 0 ? PSI_SERVICE_DATA : PSI_SERVICE_TV;
		}
		if (fSeen)
			pService->fScrambled = fScrambled;	// the packets know better than the tables, with BISS there's nothing in these
	}
}
