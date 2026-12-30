// tuner_ce.c - what the tuner itself tells: level, SNR, lock and modulation, and its blindscan
//
// The BDA modules for TBS cards only know "quality" and "signal" in percent. The driver has properties with the level in
// dBm, the SNR in dB, the modulation and a blindscan; the tuner filter with them is found in the filter graph of the
// module. The StreamReader modules get the level from SignalInfo() of StreamReader.dll. Other modules can have functions
// of their own for the same, see sources.h. Nothing here is sent to the dish
#define COBJMACROS
#include <windows.h>
#include <commctrl.h>
#include <strmif.h>
#include <bdaiface.h>
#include <stdio.h>
#include <math.h>
#include "TSReader.h"
#include "source_257.h"
#include "tuner_ce.h"
#include "fastscan_ce.h"
#include "devicepick_ce.h"

extern PVARIABLES v;
extern BOOL (* GetDescription)(char * szDescription, char * szCommandLineParameters, BOOL * fCanBeStopped, int * nMaxPIDs, DWORD * dwCapabilities);

static const GUID guidFilterGraph = {0xe436ebb3, 0x524f, 0x11ce, {0x9f, 0x53, 0x00, 0x20, 0xaf, 0x0b, 0xa7, 0x70}};
static const GUID guidFilterGraphNoThread = {0xe436ebb8, 0x524f, 0x11ce, {0x9f, 0x53, 0x00, 0x20, 0xaf, 0x0b, 0xa7, 0x70}};
static const GUID guidIFilterGraph = {0x56a8689f, 0x0ad4, 0x11ce, {0xb0, 0x3a, 0x00, 0x20, 0xaf, 0x0b, 0xa7, 0x70}};
static const GUID guidIBDATopology = {0x79b56888, 0x7fea, 0x4690, {0xb4, 0x5d, 0x38, 0xfd, 0x3c, 0x78, 0x49, 0xbe}};
static const GUID guidIBDASignalStatistics = {0x1347d106, 0xcf3a, 0x428a, {0xa5, 0xcb, 0xac, 0x0d, 0x9a, 0x2a, 0x43, 0x38}};
static const GUID guidIKsPropertySet = {0x31efac30, 0x515c, 0x11d0, {0xa9, 0xaa, 0x00, 0xaa, 0x00, 0x61, 0xbe, 0x93}};

// Property sets of the TBS drivers: PCI(e) cards and USB boxes. The scan of the boxes isn't known to work like this
static const GUID guidTBS = {0xfaa8f3e5, 0x31d4, 0x4e41, {0x88, 0xef, 0xd9, 0xeb, 0x71, 0x6f, 0x6e, 0xc9}};
static const GUID guidTBSBox = {0xc6efe5eb, 0x855a, 0x4f1b, {0xb7, 0xaa, 0x87, 0xb5, 0xe1, 0xdc, 0x41, 0x13}};
static struct { const GUID * pSet; DWORD dwStatus, dwMediaInfo, dwScan; } tbs[] = {{&guidTBS, 6, 12, 11}, {&guidTBSBox, 11, 15, 0}};
#define PROPERTY_DWORDS 18

static char * szStandard[] = {"", "DVB-S", "DVB-S2", "DSS", "Turbo", "DVB-S2X"};
static char * szModulation[] = {"", "QPSK", "8PSK", "16APSK", "32APSK"};
// Numbered as in Microsoft's BinaryConvolutionCodeRate
static char * szFEC[] = {"", "1/2", "2/3", "3/4", "3/5", "4/5", "5/6", "5/11", "7/8", "1/4", "1/3", "2/5", "6/7", "8/9", "9/10"};
#define FEC_COUNT (sizeof(szFEC) / sizeof(szFEC[0]))

// Es/N0 in dB that is needed at least. DVB-S2: table 13 of EN 302 307 (quasi error free, normal frames).
// DVB-S: table 3 of EN 300 421, converted from Eb/N0; these include 0.8 dB for the receiver
static struct { BYTE bStandard, bModulation, bFEC; float fSNR; } minimum[] = {
	{SOURCE_STANDARD_DVBS2, SOURCE_MOD_QPSK, 9, -2.35f}, {SOURCE_STANDARD_DVBS2, SOURCE_MOD_QPSK, 10, -1.24f},
	{SOURCE_STANDARD_DVBS2, SOURCE_MOD_QPSK, 11, -0.30f}, {SOURCE_STANDARD_DVBS2, SOURCE_MOD_QPSK, 1, 1.00f},
	{SOURCE_STANDARD_DVBS2, SOURCE_MOD_QPSK, 4, 2.23f}, {SOURCE_STANDARD_DVBS2, SOURCE_MOD_QPSK, 2, 3.10f},
	{SOURCE_STANDARD_DVBS2, SOURCE_MOD_QPSK, 3, 4.03f}, {SOURCE_STANDARD_DVBS2, SOURCE_MOD_QPSK, 5, 4.68f},
	{SOURCE_STANDARD_DVBS2, SOURCE_MOD_QPSK, 6, 5.18f}, {SOURCE_STANDARD_DVBS2, SOURCE_MOD_QPSK, 13, 6.20f},
	{SOURCE_STANDARD_DVBS2, SOURCE_MOD_QPSK, 14, 6.42f},
	{SOURCE_STANDARD_DVBS2, SOURCE_MOD_8PSK, 4, 5.50f}, {SOURCE_STANDARD_DVBS2, SOURCE_MOD_8PSK, 2, 6.62f},
	{SOURCE_STANDARD_DVBS2, SOURCE_MOD_8PSK, 3, 7.91f}, {SOURCE_STANDARD_DVBS2, SOURCE_MOD_8PSK, 6, 9.35f},
	{SOURCE_STANDARD_DVBS2, SOURCE_MOD_8PSK, 13, 10.69f}, {SOURCE_STANDARD_DVBS2, SOURCE_MOD_8PSK, 14, 10.98f},
	{SOURCE_STANDARD_DVBS2, SOURCE_MOD_16APSK, 2, 8.97f}, {SOURCE_STANDARD_DVBS2, SOURCE_MOD_16APSK, 3, 10.21f},
	{SOURCE_STANDARD_DVBS2, SOURCE_MOD_16APSK, 5, 11.03f}, {SOURCE_STANDARD_DVBS2, SOURCE_MOD_16APSK, 6, 11.61f},
	{SOURCE_STANDARD_DVBS2, SOURCE_MOD_16APSK, 13, 12.89f}, {SOURCE_STANDARD_DVBS2, SOURCE_MOD_16APSK, 14, 13.13f},
	{SOURCE_STANDARD_DVBS2, SOURCE_MOD_32APSK, 3, 12.73f}, {SOURCE_STANDARD_DVBS2, SOURCE_MOD_32APSK, 5, 13.64f},
	{SOURCE_STANDARD_DVBS2, SOURCE_MOD_32APSK, 6, 14.28f}, {SOURCE_STANDARD_DVBS2, SOURCE_MOD_32APSK, 13, 15.69f},
	{SOURCE_STANDARD_DVBS2, SOURCE_MOD_32APSK, 14, 16.05f},
	{SOURCE_STANDARD_DVBS, SOURCE_MOD_QPSK, 1, 4.1f}, {SOURCE_STANDARD_DVBS, SOURCE_MOD_QPSK, 2, 5.9f},
	{SOURCE_STANDARD_DVBS, SOURCE_MOD_QPSK, 3, 6.9f}, {SOURCE_STANDARD_DVBS, SOURCE_MOD_QPSK, 6, 7.9f},
	{SOURCE_STANDARD_DVBS, SOURCE_MOD_QPSK, 8, 8.5f}};

// Code rate and modulation of the 28 MODCODs of DVB-S2
static BYTE bMODCODRate[29] = {0, 9, 10, 11, 1, 4, 2, 3, 5, 6, 13, 14, 4, 2, 3, 6, 13, 14, 2, 3, 5, 6, 13, 14, 3, 5, 6, 13, 14};
#define MODCOD_MODULATION(n) ((n) <= 11 ? SOURCE_MOD_QPSK : (n) <= 17 ? SOURCE_MOD_8PSK : (n) <= 23 ? SOURCE_MOD_16APSK : SOURCE_MOD_32APSK)
// Code rates of DVB-S as the drivers number them
static BYTE bDVBSRate[] = {1, 2, 3, 5, 6, 12, 8, 13};

// Of the source module. Not our reference: the graph has to go away when the module closes it. So only the graph made while
// the source is being opened counts (its dialogs make others for a moment), and only until the module closes it
static IFilterGraph * pGraph;
static IKsPropertySet * pTuner;	// our reference, only between Tuner_Open() and Tuner_Close()
static IBDA_SignalStatistics * pStatistics;	// the same. NULL: the driver doesn't have them
static int nTunerSet;			// index into tbs[]
static BOOL fFirstQuestion;		// after Tuner_Open()

// The question for level, SNR and error rate (dwStatus) can crash the PC. The driver of the TBS 6904SE (1.0.0.4, 1.1.0.4) divides by the
// bits it has counted without looking whether there are any: when it's asked for the first time before the first frame after
// tuning, the second question is a division by zero in the kernel, with a lock too. When the chip reports a frame type without a
// length, one question is enough. All tuners of all cards with this driver share these numbers, so other programs count as well,
// and no pause between the questions makes it safe. Nothing in this process can catch that.
// So only the drivers that have been looked through are asked, for the modules in szChecked. The lock, the quality and
// the strength come from other functions, without the error rate. For the 6904SE level and SNR are calculated from them.
// The 6909 isn't in the list as its driver always answers with zeros, the 6909X as a register of the chip may be the divisor
static char * szChecked[] = {"_TBS6903A.", "_TBS6903B.", "_TBS6908"};
#define PERCENT_DRIVER "_TBS6904SE"

// The file name of the module that is loaded, in capital letters. Not v->szSourceName: the dialog for the source writes the new
// name while the old module still runs, and a folder can have the name of a card too
static char szModule[MAX_PATH];

HRESULT WINAPI Tuner_CoCreateInstance(REFCLSID rclsid, LPUNKNOWN pUnkOuter, DWORD dwClsContext, REFIID riid, LPVOID * ppv)
{
	HRESULT hr = CoCreateInstance(rclsid, pUnkOuter, dwClsContext, riid, ppv);

	if (SUCCEEDED(hr) && ppv != NULL && *ppv != NULL && Source_IsOpening() && (IsEqualGUID(rclsid, &guidFilterGraph) || IsEqualGUID(rclsid, &guidFilterGraphNoThread)))
	{
		pGraph = NULL;
		if (SUCCEEDED(IUnknown_QueryInterface((IUnknown *)*ppv, &guidIFilterGraph, (void **)&pGraph)))
			IFilterGraph_Release(pGraph);
	}
	if (SUCCEEDED(hr))
		DevicePick_Created(rclsid, ppv);
	return hr;
}

void Tuner_ForgetGraph()
{
	pGraph = NULL;
}

// After it has been loaded
void Tuner_SetModule()
{
	char szFile[MAX_PATH] = {0};
	char * szName;

	if (v->hSource == NULL || GetModuleFileName(v->hSource, szFile, sizeof(szFile)) == 0)
		lstrcpyn(szFile, v->szSourceName, sizeof(szFile));
	szName = strrchr(szFile, '\\');
	lstrcpyn(szModule, szName != NULL ? szName + 1 : szFile, sizeof(szModule));
	strupr(szModule);
}

static FARPROC ModuleFunction(char * szName)
{
	return v->hSource != NULL ? GetProcAddress(v->hSource, szName) : NULL;
}

// The old modules for StreamReader.dll
BOOL Tuner_IsStreamReader()
{
	return strstr(szModule, "STREAMREADER") != NULL && ModuleFunction("TSReader_GetSignalDetails") == NULL;	// those of TSReader CE tell it themselves
}

// The module that is loaded, also when its filter graph doesn't exist
BOOL Tuner_IsTBSModule()
{
	return strstr(szModule, "TSREADER_BDASOURCE_TBS") != NULL;
}

// Other drivers use the numbers of the properties for something else
static BOOL IsTBS()
{
	return strstr(szModule, "BDASOURCE_TBS") != NULL && pGraph != NULL;
}

BOOL Tuner_MayTell()
{
	return Tuner_IsStreamReader() || ModuleFunction("TSReader_GetSignalDetails") != NULL || IsTBS();
}

static BOOL TryObject(IUnknown * pObject)
{
	IKsPropertySet * p;
	int i;

	if (FAILED(IUnknown_QueryInterface(pObject, &guidIKsPropertySet, (void **)&p)))
		return FALSE;
	for (i = 0; i < sizeof(tbs) / sizeof(tbs[0]); i++)
	{
		DWORD dwSupport = 0;

		if (SUCCEEDED(IKsPropertySet_QuerySupported(p, tbs[i].pSet, tbs[i].dwStatus, &dwSupport)) && (dwSupport & KSPROPERTY_SUPPORT_GET))
		{
			pTuner = p;
			nTunerSet = i;
			return TRUE;
		}
	}
	IKsPropertySet_Release(p);
	return FALSE;
}

// Where the modules ask for the lock
static void FindStatistics(IBaseFilter * pFilter)
{
	IBDA_Topology * pTopology;
	IUnknown * pNode;

	if (FAILED(IBaseFilter_QueryInterface(pFilter, &guidIBDATopology, (void **)&pTopology)))
		return;
	if (SUCCEEDED(IBDA_Topology_GetControlNode(pTopology, 0, 1, 0, &pNode)))
	{
		if (FAILED(IUnknown_QueryInterface(pNode, &guidIBDASignalStatistics, (void **)&pStatistics)))
			pStatistics = NULL;
		IUnknown_Release(pNode);
	}
	IBDA_Topology_Release(pTopology);
}

// The property is at a filter or at one of its pins, depending on the card
BOOL Tuner_Open()
{
	IEnumFilters * pFilters;
	IBaseFilter * pFilter;

	fFirstQuestion = TRUE;
	if (Tuner_IsStreamReader() || ModuleFunction("TSReader_GetSignalDetails") != NULL)
		return TRUE;
	if (pTuner != NULL)
		return TRUE;
	if (!IsTBS() || FAILED(IFilterGraph_EnumFilters(pGraph, &pFilters)))
		return FALSE;
	while (pTuner == NULL && IEnumFilters_Next(pFilters, 1, &pFilter, NULL) == S_OK)
	{
		IEnumPins * pPins;
		IPin * pPin;

		if (!TryObject((IUnknown *)pFilter) && SUCCEEDED(IBaseFilter_EnumPins(pFilter, &pPins)))
		{
			while (pTuner == NULL && IEnumPins_Next(pPins, 1, &pPin, NULL) == S_OK)
			{
				TryObject((IUnknown *)pPin);
				IPin_Release(pPin);
			}
			IEnumPins_Release(pPins);
		}
		if (pTuner != NULL)
			FindStatistics(pFilter);
		IBaseFilter_Release(pFilter);
	}
	IEnumFilters_Release(pFilters);
	return pTuner != NULL;
}

void Tuner_Close()
{
	Tuner_FastClose();
	if (pTuner != NULL)
	{
		IKsPropertySet_Release(pTuner);
		pTuner = NULL;
	}
	if (pStatistics != NULL)
	{
		IBDA_SignalStatistics_Release(pStatistics);
		pStatistics = NULL;
	}
}

void Tuner_Abandon()
{
	pTuner = NULL;
	pStatistics = NULL;
}

// p: not the static one. After Tuner_Abandon() a thread may still be on its way through ReadTBS()
static BOOL GetProperty(IKsPropertySet * p, DWORD dwProperty, DWORD * pdw)
{
	DWORD dwReturned = 0;

	memset(pdw, 0, PROPERTY_DWORDS * sizeof(DWORD));
	return SUCCEEDED(IKsPropertySet_Get(p, tbs[nTunerSet].pSet, dwProperty, pdw, PROPERTY_DWORDS * sizeof(DWORD), pdw, PROPERTY_DWORDS * sizeof(DWORD), &dwReturned));
}

static BOOL IsSatelliteModule()
{
	static char * szOther[] = {"DVBT", "DVBC", "ISDBT", "QAM", "ASI", "ATSC"};
	int i;

	for (i = 0; i < sizeof(szOther) / sizeof(szOther[0]); i++)
		if (strstr(szModule, szOther[i]) != NULL)
			return FALSE;
	return TRUE;
}

static void ReadTBSType(SOURCESIGNAL * p, IKsPropertySet * pProperties)
{
	DWORD dw[PROPERTY_DWORDS];

	p->nStandard = p->nModulation = p->nCodeRate = 0;
	if (!GetProperty(pProperties, tbs[nTunerSet].dwMediaInfo, dw) || (dw[0] == 0 && dw[1] == 0))
		return;						// the driver of the 6904SE says that all is well, but it doesn't write anything
	switch (dw[2])
	{
	case 0:
		p->nStandard = SOURCE_STANDARD_DVBS;
		p->nModulation = dw[5] == 2 ? SOURCE_MOD_8PSK : SOURCE_MOD_QPSK;	// the 6908 doesn't say it: it can't receive any other
		p->nCodeRate = dw[4] < sizeof(bDVBSRate) ? bDVBSRate[dw[4]] : 0;
		break;
	case 1:
		p->nStandard = SOURCE_STANDARD_DVBS2;
		if (dw[3] >= 1 && dw[3] <= 28)
		{
			p->nModulation = MODCOD_MODULATION(dw[3]);
			p->nCodeRate = bMODCODRate[dw[3]];
		}
		break;
	case 2:
	case 3:
		p->nStandard = dw[2] == 2 ? SOURCE_STANDARD_DSS : SOURCE_STANDARD_TURBO;
		p->nModulation = dw[2] == 2 || dw[5] == 1 ? SOURCE_MOD_QPSK : dw[5] == 2 ? SOURCE_MOD_8PSK : 0;
		p->nCodeRate = dw[4] < sizeof(bDVBSRate) ? bDVBSRate[dw[4]] : 0;
		break;
	}
}

static BOOL MayAskLevel()
{
	int i;

	for (i = 0; i < sizeof(szChecked) / sizeof(szChecked[0]); i++)
		if (strstr(szModule, szChecked[i]) != NULL)
			return TRUE;
	return FALSE;
}

// How the driver of the TBS 6904SE makes the strength from the level: three straight lines, and with a lock nothing below 20
static int LevelFromStrength(int nStrength, BOOL fLocked)
{
	double dLevel;					// dB below 0 dBm, the middle of what it can be

	if (fLocked && nStrength < 40)
		nStrength = max(0, (nStrength - 20) * 2);
	if (nStrength >= 90)
		dLevel = 45.0 - (nStrength - 90) * 5.0 - 2.5;
	else if (nStrength >= 60)
		dLevel = 65.0 - (nStrength - 60 + 0.5) / 1.5;
	else
		dLevel = 85.0 - (nStrength + 0.5) / 3.0;
	return (int)floor(0.5 - dLevel);
}

// And the quality from the SNR: DVB-S2 in whole dB from -5 to 20, always rounded down, DVB-S by the ratio itself, up to 15 dB
static BOOL SNRFromQuality(int nQuality, int nStandard, double * pdSNR)
{
	int n;

	if (nQuality < 30)
		return FALSE;
	if (nStandard == SOURCE_STANDARD_DVBS2 || nStandard == SOURCE_STANDARD_DVBS2X)
	{
		for (n = 20; n > -5 && (n + 5) * 70 / 25 + 30 > nQuality; n--)
			;
		*pdSNR = n;
		return TRUE;
	}
	if (nStandard != SOURCE_STANDARD_DVBS)
		return FALSE;
	*pdSNR = floor(10.0 * log10(max(1, (nQuality - 30 + 0.5) * 256 / 70 / 8)) + 0.5);
	return TRUE;
}

void Tuner_SetType(TUNERSIGNAL * p, int nStandard, int nModulation, int nCodeRate)
{
	p->s.nStandard = nStandard;
	p->s.nModulation = nModulation;
	p->s.nCodeRate = nCodeRate;
	if (p->fRough && !SNRFromQuality(p->s.nQuality, nStandard, &p->s.dSNR))
		p->s.nStandard = p->s.nModulation = p->s.nCodeRate = 0;
}

BOOL Tuner_KnowsSNR(const TUNERSIGNAL * p)
{
	if (!p->fLevel)
		return FALSE;
	if (p->fLock && !p->s.fLocked)
		return p->s.dSNR != 0;		// 0: nothing the receiver could measure it with
	return !p->fRough || p->s.nStandard != 0;
}

// While the driver searches for a lock each answer may take seconds, so it ends between two questions when hStop is set
#define STOPPED() (hStop != NULL && WaitForSingleObject(hStop, 0) == WAIT_OBJECT_0)

static BOOL PrepareChip(FASTCHIP * p, IKsPropertySet * pProperties);

// The drivers of the 6903 and the 6908 say nothing without a lock, and nothing at the moment when a lock comes and goes. But the chip
// knows the level, and the SNR if there is a carrier
static void ReadChip(TUNERSIGNAL * p, IKsPropertySet * pProperties, HANDLE hStop)
{
	FASTCHIP receiver;
	double dLevel, dSNR;
	BOOL fSNR;

	if (!PrepareChip(&receiver, pProperties) || receiver.fMontage)
		return;						// this one tells enough without a lock
	receiver.hStop = hStop;
	if (!Fast_ReadSignal(&receiver, &dLevel, &dSNR, &fSNR) || dLevel < -120 || dLevel > 10)
		return;
	if (p->s.fLocked && !fSNR)
		return;						// a lock without an SNR would look like 0 dB
	p->fLevel = TRUE;
	p->s.nRF = (int)dLevel;
	p->s.dSNR = fSNR ? floor(dSNR * 10.0 + 0.5) / 10.0 : 0;
}

static void ReadTBS(TUNERSIGNAL * p, TUNERSIGNAL * pLast, BOOL fType, HANDLE hStop)
{
	IKsPropertySet * pProperties = pTuner;
	IBDA_SignalStatistics * pStats = pStatistics;
	DWORD dw[PROPERTY_DWORDS];
	BOOLEAN fLocked = FALSE;
	BOOL fStrength = FALSE, fMayAsk = MayAskLevel(), fPercent = strstr(szModule, PERCENT_DRIVER) != NULL;	// now: another module may come
	int nSNR;

	if (pStats != NULL && SUCCEEDED(IBDA_SignalStatistics_get_SignalLocked(pStats, &fLocked)))
	{
		LONG lQuality = 0, lStrength = 0;

		if (!STOPPED())
			IBDA_SignalStatistics_get_SignalQuality(pStats, &lQuality);
		if (!STOPPED())
			fStrength = SUCCEEDED(IBDA_SignalStatistics_get_SignalStrength(pStats, &lStrength));
		p->fLock = TRUE;
		p->s.fLocked = fLocked != FALSE;
		p->s.nQuality = max(0, min(100, lQuality));
		p->s.nStrength = max(0, min(100, lStrength));
	}
	if (fStrength && fPercent)
	{
		p->fLevel = p->fRough = TRUE;
		p->s.nRF = LevelFromStrength(p->s.nStrength, p->s.fLocked);
	}
	if (STOPPED() || !fMayAsk || !GetProperty(pProperties, tbs[nTunerSet].dwStatus, dw))
		return;
	nSNR = (int)dw[1];				// can be negative without a lock
	if ((int)dw[0] < -150 || (int)dw[0] > 50 || nSNR < -300 || nSNR > 600)
		return;						// not what the drivers of the satellite cards mean by these numbers
	if (dw[0] == 0 && nSNR == 0)
	{
		if (p->fLock && !STOPPED())
			ReadChip(p, pProperties, hStop);
		return;
	}
	p->fLevel = TRUE;
	p->s.nRF = (int)dw[0];
	p->s.dSNR = nSNR / 10.0;
	p->s.dBER = p->fLock && !p->s.fLocked ? 0 : dw[2] / 1e18;
	if ((p->fLock ? !p->s.fLocked : nSNR == 0) || !IsSatelliteModule())
		return;
	if (fType || pLast->s.nStandard == 0)
	{
		if (!STOPPED())
			ReadTBSType(&p->s, pProperties);
	}
	else
	{
		p->s.nStandard = pLast->s.nStandard;
		p->s.nModulation = pLast->s.nModulation;
		p->s.nCodeRate = pLast->s.nCodeRate;
	}
}

// StreamReader.dll asks the driver the same question for everything it tells about the signal, and its source module asks
// StreamReader.dll. Nobody can make them leave it out, so with a TBS 6904SE the program must ask neither of them. While they open
// and tune the device they don't ask it by themselves. The module has the name of the device in its description once it's open. If
// it doesn't know the name, a PC with this driver may have such a card. Other cards are asked as ever: nobody has seen this error
// with one of them, and without an answer there's no alarm for a lost lock
static volatile int nStreamReaderDevice;	// STREAMREADER_...

static BOOL DriverInstalled()
{
	static char * szFolder[] = {"Sysnative", "System32"};	// the first one for 32 bit programs with 64 bit Windows
	char szFile[MAX_PATH + 64];
	int i;

	for (i = 0; i < sizeof(szFolder) / sizeof(szFolder[0]); i++)
	{
		if (GetWindowsDirectory(szFile, MAX_PATH) == 0)
			return TRUE;
		sprintf(szFile + strlen(szFile), "\\%s\\drivers\\tbs6904se.sys", szFolder[i]);
		if (GetFileAttributes(szFile) != INVALID_FILE_ATTRIBUTES)
			return TRUE;
	}
	return FALSE;
}

// With this option StreamReader.dll calls its first satellite device a TBS 5925, and opens it whatever device was selected
static BOOL NameIsReplaced()
{
	char szFile[MAX_PATH + 32] = {0}, szValue[32];
	char * sz;

	GetModuleFileName(GetModuleHandle("StreamReader.dll"), szFile, MAX_PATH);
	if ((sz = strrchr(szFile, '\\')) == NULL)
		return FALSE;
	strcpy(sz + 1, "StreamReader.ini");
	GetPrivateProfileString("StreamReader", "4T2", "", szValue, sizeof(szValue), szFile);
	return stricmp(szValue, "YES") == 0 || atoi(szValue) != 0;
}

// After the source has been opened, before the first question
void Tuner_CheckStreamReader()
{
	char szDevice[1024] = {0}, szParameters[1024] = {0};
	BOOL fCanBeStopped;
	int nMaxPIDs, nDevice = STREAMREADER_ASK;
	DWORD dwCapabilities = 0;

	if (Tuner_IsStreamReader())
	{
		if (v->hSource != NULL && GetDescription != NULL)
			GetDescription(szDevice, szParameters, &fCanBeStopped, &nMaxPIDs, &dwCapabilities);
		if (strstr(szDevice, "6904SE") != NULL)
			nDevice = STREAMREADER_6904SE;
		else if ((szDevice[0] == '\0' || strstr(szDevice, "StreamReader") != NULL || NameIsReplaced()) && DriverInstalled())
			nDevice = STREAMREADER_UNKNOWN;		// this is the name of the module
		if (nDevice != STREAMREADER_ASK)
			OutputDebugString("TSReader: StreamReader isn't asked for the signal because of the driver of the TBS 6904SE\n");
	}
	nStreamReaderDevice = nDevice;
}

int Tuner_StreamReaderDevice()
{
	return nStreamReaderDevice;
}

static void ReadStreamReader(TUNERSIGNAL * p)
{
	static BYTE bRate[] = {0, 1, 2, 3, 5, 6, 12, 8, 13, 14, 9, 10, 11, 4};
	static BYTE bModulation[] = {0, SOURCE_MOD_QPSK, SOURCE_MOD_8PSK, SOURCE_MOD_16APSK, SOURCE_MOD_32APSK, SOURCE_MOD_QPSK, 0, SOURCE_MOD_8PSK, 0, SOURCE_MOD_QPSK};
	HMODULE hModule = GetModuleHandle("StreamReader.dll");
	BOOL (* SignalInfo)(void * pInfo) = hModule != NULL ? (BOOL (*)(void *))GetProcAddress(hModule, "SignalInfo") : NULL;
	union { DWORD dw[128]; double d[64]; } info;		// more than it needs

	if (SignalInfo == NULL || nStreamReaderDevice != STREAMREADER_ASK)
		return;
	memset(&info, 0, sizeof(info));
	if (!SignalInfo(&info))
		return;
	if (info.dw[0] != 0 && (info.dw[4] < 1 || info.dw[4] > 4))
		return;						// not a satellite
	if ((int)info.dw[21] < -150 || (int)info.dw[21] > 50 || !(info.d[11] > -30.0 && info.d[11] < 60.0))
		return;
	p->fLevel = p->fLock = TRUE;
	p->s.fLocked = info.dw[0] != 0;
	p->s.nRF = (int)info.dw[21];
	p->s.dSNR = info.d[11];
	if (!p->s.fLocked)
	{
		p->fLevel = p->s.nRF != 0;
		if (p->s.dSNR <= -10.0)
			p->s.dSNR = 0;			// it means "not measured" by that
		return;
	}
	p->s.dBER = info.d[12];
	p->s.nStandard = info.dw[4];
	p->s.nModulation = info.dw[5] < sizeof(bModulation) ? bModulation[info.dw[5]] : 0;
	p->s.nCodeRate = info.dw[6] < sizeof(bRate) ? bRate[info.dw[6]] : 0;
}

BOOL Tuner_Read(TUNERSIGNAL * p, BOOL fType, HANDLE hStop)
{
	TUNERSIGNAL last = *p;
	BOOL (__cdecl * GetSignalDetails)(PSOURCESIGNAL pSignal) = (BOOL (__cdecl *)(PSOURCESIGNAL))ModuleFunction("TSReader_GetSignalDetails");

	if (fFirstQuestion)
		fType = TRUE;
	fFirstQuestion = FALSE;
	memset(p, 0, sizeof(*p));
	if (GetSignalDetails != NULL)
	{
		p->fLevel = p->fLock = GetSignalDetails(&p->s);
		if (!p->fLevel)
			memset(p, 0, sizeof(*p));
		else if (!p->s.fLocked)
			p->s.nStandard = p->s.nModulation = p->s.nCodeRate = 0;
	}
	else if (Tuner_IsStreamReader())
		ReadStreamReader(p);
	else if (pTuner != NULL)
		ReadTBS(p, &last, fType, hStop);
	return p->fLevel || p->fLock;
}

// ---- Blindscan ----
// The driver searches in a thread of its own. The formats come from the drivers of the TBS 6903, 6904SE and 6908
#define SCAN_MAXIMUM 200
#define SCAN_FINISHED 5				// or stopped. Other values don't mean anything
#define SCAN_STOP_TIME 5000			// ms the thread of the driver may still need after it has been told to stop

typedef struct tagTBSSCAN
{
	DWORD dwCount, dwStatus;
	struct { DWORD dwFrequency, dwSymbolRate, dwModulation, dwStandard, dwFEC; } carrier[SCAN_MAXIMUM];
} TBSSCAN;							// the driver doesn't check the length: it always writes all of it

static DWORD dwScan[5];				// 18 V, first and last frequency in kHz, start, 22 kHz tone
static BOOL fScanning;

// The driver of the 6909 says that it can, but it never starts
BOOL Tuner_CanScan()
{
	DWORD dwSupport = 0;

	if (ModuleFunction("TSReader_BlindScanStart") != NULL && ModuleFunction("TSReader_BlindScanGet") != NULL && ModuleFunction("TSReader_BlindScanStop") != NULL)
		return TRUE;
	return pTuner != NULL && tbs[nTunerSet].dwScan != 0 && IsSatelliteModule() && strstr(szModule, "_TBS6909") == NULL &&
		   SUCCEEDED(IKsPropertySet_QuerySupported(pTuner, tbs[nTunerSet].pSet, tbs[nTunerSet].dwScan, &dwSupport)) &&
		   (dwSupport & (KSPROPERTY_SUPPORT_GET | KSPROPERTY_SUPPORT_SET)) == (KSPROPERTY_SUPPORT_GET | KSPROPERTY_SUPPORT_SET);
}

// Sometimes the thread in the driver of the 6904SE needs longer, and it would start another one beside it
#define SCAN_REST_TIME 15000
static DWORD dwScanStopped;

int Tuner_ScanRest()
{
	DWORD dwTime = GetTickCount() - dwScanStopped;

	return dwScanStopped == 0 || dwTime >= SCAN_REST_TIME ? 0 : SCAN_REST_TIME - dwTime;
}

BOOL Tuner_ScanStart(int nVoltage, BOOL f22KHz, DWORD dwStart, DWORD dwStop)
{
	BOOL (__cdecl * Start)(int, BOOL, DWORD, DWORD) = (BOOL (__cdecl *)(int, BOOL, DWORD, DWORD))ModuleFunction("TSReader_BlindScanStart");

	if (dwStart < 950000 || dwStop > 2150000 || dwStart >= dwStop || fScanning)
		return FALSE;				// the driver doesn't check it
	if (Start != NULL)
		fScanning = Start(nVoltage, f22KHz, dwStart, dwStop);
	else if (pTuner != NULL)
	{
		dwScan[0] = nVoltage == 1;
		dwScan[1] = dwStart;
		dwScan[2] = dwStop;
		dwScan[3] = 1;
		dwScan[4] = f22KHz != FALSE;
		fScanning = SUCCEEDED(IKsPropertySet_Set(pTuner, tbs[nTunerSet].pSet, tbs[nTunerSet].dwScan, dwScan, sizeof(dwScan), dwScan, sizeof(dwScan)));
	}
	return fScanning;
}

// The tuner of the 6904SE gives a value that is up to 3 too low
static DWORD NiceSymbolRate(DWORD dwSymbolRate)
{
	DWORD dwRounded = (dwSymbolRate + 3) / 100 * 100;

	if (dwRounded >= dwSymbolRate)
		return dwRounded;
	dwRounded = (dwSymbolRate + 2) / 25 * 25;
	return dwRounded >= dwSymbolRate ? dwRounded : dwSymbolRate;
}

static void SetMODCOD(PSOURCECARRIER p, DWORD dwMODCOD)
{
	if (dwMODCOD < 1 || dwMODCOD > 28)
		return;
	p->nModulation = MODCOD_MODULATION(dwMODCOD);
	p->nCodeRate = bMODCODRate[dwMODCOD];
}

static BOOL ConvertCarrier(TBSSCAN * pScan, int i, PSOURCECARRIER p)
{
	DWORD dwStandard = pScan->carrier[i].dwStandard, dwModulation = pScan->carrier[i].dwModulation, dwFEC = pScan->carrier[i].dwFEC;

	memset(p, 0, sizeof(*p));
	p->dwFrequency = pScan->carrier[i].dwFrequency;
	p->dwSymbolRate = pScan->carrier[i].dwSymbolRate;
	if (p->dwFrequency < 900000 || p->dwFrequency > 2200000 || p->dwSymbolRate == 0)
		return FALSE;
	if (dwStandard >= 0x40)			// the chip of the 6904SE, with its own numbers
	{
		static BYTE bRate[] = {0, 9, 10, 11, 1, 4, 2, 3, 5, 6, 8, 13, 14};

		p->dwSymbolRate = NiceSymbolRate(p->dwSymbolRate) * 1000;
		p->nStandard = dwStandard == 0x40 ? SOURCE_STANDARD_DVBS : dwStandard == 0x41 ? SOURCE_STANDARD_DVBS2 : dwStandard == 0x42 ? SOURCE_STANDARD_DVBS2X : 0;
		p->nModulation = dwModulation >= 8 && dwModulation <= 11 ? dwModulation - 8 + SOURCE_MOD_QPSK : 0;
		p->nCodeRate = dwFEC < sizeof(bRate) ? bRate[dwFEC] : 0;
	}
	else if (dwStandard == 1)
	{
		p->nStandard = SOURCE_STANDARD_DVBS2;
		SetMODCOD(p, dwModulation);
	}
	else if (dwStandard == 0 || dwStandard == 2)
	{
		p->nStandard = dwStandard == 0 ? SOURCE_STANDARD_DVBS : SOURCE_STANDARD_DSS;
		p->nModulation = SOURCE_MOD_QPSK;
		p->nCodeRate = dwFEC < sizeof(bDVBSRate) - 1 ? bDVBSRate[dwFEC] : 0;
	}
	return p->dwSymbolRate >= 100000;
}

int Tuner_ScanGet(PSOURCECARRIER pCarriers, int nMaximum, BOOL * pfDone)
{
	int (__cdecl * Get)(PSOURCECARRIER, int, BOOL *) = (int (__cdecl *)(PSOURCECARRIER, int, BOOL *))ModuleFunction("TSReader_BlindScanGet");
	TBSSCAN * pScan;
	DWORD dwReturned = 0;
	int i, nCount = -1;

	*pfDone = FALSE;
	if (Get != NULL)
	{
		nCount = Get(pCarriers, nMaximum, pfDone);
		return nCount > nMaximum ? nMaximum : nCount;
	}
	if (pTuner == NULL || !fScanning)
		return -1;
	pScan = LocalAlloc(LPTR, sizeof(TBSSCAN));
	if (pScan == NULL)
		return -1;
	if (SUCCEEDED(IKsPropertySet_Get(pTuner, tbs[nTunerSet].pSet, tbs[nTunerSet].dwScan, pScan, sizeof(TBSSCAN), pScan, sizeof(TBSSCAN), &dwReturned)))
	{
		*pfDone = pScan->dwStatus == SCAN_FINISHED;
		for (i = nCount = 0; i < (int)min(pScan->dwCount, SCAN_MAXIMUM) && nCount < nMaximum; i++)
			if (ConvertCarrier(pScan, i, &pCarriers[nCount]))
				nCount++;
	}
	LocalFree(pScan);
	return nCount;
}

void Tuner_ScanStop()
{
	BOOL (__cdecl * Stop)() = (BOOL (__cdecl *)())ModuleFunction("TSReader_BlindScanStop");
	SOURCECARRIER carrier;
	BOOL fDone = FALSE;

	if (!fScanning)
		return;
	if (Stop != NULL)
		Stop();
	else if (pTuner != NULL && (Tuner_ScanGet(&carrier, 1, &fDone) < 0 || !fDone))
	{
		dwScan[3] = 0;
		IKsPropertySet_Set(pTuner, tbs[nTunerSet].pSet, tbs[nTunerSet].dwScan, dwScan, sizeof(dwScan), dwScan, sizeof(dwScan));
		Sleep(SCAN_STOP_TIME);		// its thread says that it's finished at once, but it isn't
		dwScanStopped = GetTickCount() | 1;
	}
	fScanning = FALSE;
}

// ---- Fast blindscan ----
// The driver has a property to reach the chips of the card. It only checks that the first byte is one of the two addresses, so
// everything else has to be right here. Only the cards whose driver has been looked through: those with an STV0910 and an STV6120,
// where two tuners share a pair of chips. The others have the first half, and Fast_Open() makes sure that it's the right one. The
// 6904SE has an M88RS6060 for each tuner (fMontage). Chips of the wrong kind are never asked, as even reading can write to them
#define PROPERTY_I2C 25
static struct { char * szModule; int nPath; BOOL fMontage; } fast[] = {{"_TBS6903A.", 0}, {"_TBS6903B.", 1}, {"_TBS6908A.", 0}, {"_TBS6908B.", 1}, {"_TBS6908C.", 0}, {"_TBS6908D.", 1},
	{"_TBS6904SEA.", 0, TRUE}, {"_TBS6904SEB.", 0, TRUE}, {"_TBS6904SEC.", 0, TRUE}, {"_TBS6904SED.", 0, TRUE}};

#pragma pack(push, 1)
typedef struct tagTBSI2C
{
	BYTE bChip;
	BYTE bWrite[128], bWriteLength;
	BYTE bRead[128], bReadLength;
} TBSI2C;							// the driver doesn't check the length of this either, and it always writes all of it
#pragma pack(pop)

static FASTCHIP chip;
static BOOL fFast;
static HANDLE hSearchTurn, hChipTurn;	// for all programs of this user
static char szTurnOf[MAX_PATH + 40];

// Tuners that share a pair of chips have the same name: TBS6908A and B, C and D. For the drivers that search themselves it's the whole
// card, as nobody knows what two searches at the same time do there
static void OpenTurns()
{
	char szName[MAX_PATH + 40], szFull[MAX_PATH + 80], * sz = strstr(szModule, "_TBS69");
	int i, nPair = 0;

	if (sz != NULL)
	{
		for (i = 0; i < sizeof(fast) / sizeof(fast[0]); i++)
			if (strstr(szModule, fast[i].szModule) != NULL && !fast[i].fMontage)
				nPair = i / 2 + 1;
		sprintf(szName, "%.8s %d %d", sz + 1, nPair, nPair > 0 ? v->ss.nSourceIndex : 0);
		szName[7] = ' ';				// not the letter of the tuner
	}
	else
		sprintf(szName, "%s %d", szModule, v->ss.nSourceIndex);
	if (hSearchTurn != NULL && strcmp(szName, szTurnOf) == 0)
		return;
	if (hSearchTurn != NULL)
		CloseHandle(hSearchTurn);
	if (hChipTurn != NULL)
		CloseHandle(hChipTurn);
	strcpy(szTurnOf, szName);
	sprintf(szFull, "TSReaderCE search %s", szName);
	hSearchTurn = CreateMutex(NULL, FALSE, szFull);
	sprintf(szFull, "TSReaderCE chip %s", szName);
	hChipTurn = CreateMutex(NULL, FALSE, szFull);
}

static BOOL WaitForTurn(HANDLE hMutex, DWORD dwWait)
{
	return hMutex == NULL || WaitForSingleObject(hMutex, dwWait) != WAIT_TIMEOUT;	// also when a program has ended without giving it back
}

BOOL Tuner_BeginSearch(DWORD dwWait)
{
	OpenTurns();
	return WaitForTurn(hSearchTurn, dwWait);
}

void Tuner_EndSearch()
{
	if (hSearchTurn != NULL)
		ReleaseMutex(hSearchTurn);
}

static void (* FastFound)(PSOURCECARRIER pCarrier, double dDone);

static BOOL AskDriver(void * pContext, BYTE bChip, const BYTE * pWrite, int nWrite, BYTE * pRead, int nRead)
{
	IKsPropertySet * p = pContext;
	TBSI2C in, out;
	DWORD dwReturned = 0;

	if (nWrite < 1 || nWrite > 16 || nRead < 0 || nRead > 64)
		return FALSE;
	memset(&in, 0, sizeof(in));
	in.bChip = bChip;
	memcpy(in.bWrite, pWrite, nWrite);
	in.bWriteLength = (BYTE)nWrite;
	in.bReadLength = (BYTE)nRead;
	out = in;
	if (nRead == 0)
		return SUCCEEDED(IKsPropertySet_Set(p, &guidTBS, PROPERTY_I2C, &in, sizeof(in), &out, sizeof(out)));
	if (FAILED(IKsPropertySet_Get(p, &guidTBS, PROPERTY_I2C, &in, sizeof(in), &out, sizeof(out), &dwReturned)))
		return FALSE;
	memcpy(pRead, out.bRead, nRead);
	return TRUE;
}

// With another number of bytes for the register before reading the driver writes something to the chip
static BOOL FastTransfer(void * pContext, BYTE bChip, const BYTE * pWrite, int nWrite, BYTE * pRead, int nRead)
{
	if ((bChip != 0xD0 && bChip != 0xC0) || nRead > 4 || (nRead > 0 && nWrite != (bChip == 0xD0 ? 2 : 1)))
		return FALSE;
	return AskDriver(pContext, bChip, pWrite, nWrite, pRead, nRead);
}

// The 6904SE. Its driver reads 4 bytes at a time and goes on until it has them all, so 64 aren't a problem
static BOOL MontageTransfer(void * pContext, BYTE bChip, const BYTE * pWrite, int nWrite, BYTE * pRead, int nRead)
{
	if ((bChip != 0xD2 && bChip != 0x58) || nWrite > 2 || (nRead > 0 && nWrite != 1))
		return FALSE;
	return AskDriver(pContext, bChip, pWrite, nWrite, pRead, nRead);
}

// While the driver tunes it doesn't answer this
static void MontageFinish(void * pContext)
{
	LONG lStrength;

	if (pStatistics != NULL)
		IBDA_SignalStatistics_get_SignalStrength(pStatistics, &lStrength);
}

// FALSE: not a card with these chips, or its driver doesn't have the property
static BOOL PrepareChip(FASTCHIP * p, IKsPropertySet * pProperties)
{
	DWORD dwSupport = 0;
	int i;

	if (pProperties == NULL || tbs[nTunerSet].pSet != &guidTBS || sizeof(TBSI2C) != 259)
		return FALSE;
	for (i = 0; i < sizeof(fast) / sizeof(fast[0]) && strstr(szModule, fast[i].szModule) == NULL; i++)
		;
	if (i == sizeof(fast) / sizeof(fast[0]) || FAILED(IKsPropertySet_QuerySupported(pProperties, &guidTBS, PROPERTY_I2C, &dwSupport)) ||
		(dwSupport & (KSPROPERTY_SUPPORT_GET | KSPROPERTY_SUPPORT_SET)) != (KSPROPERTY_SUPPORT_GET | KSPROPERTY_SUPPORT_SET))
		return FALSE;
	memset(p, 0, sizeof(*p));
	p->Transfer = fast[i].fMontage ? MontageTransfer : FastTransfer;
	p->Finish = fast[i].fMontage ? MontageFinish : NULL;
	p->pContext = pProperties;
	p->nPath = fast[i].nPath;
	p->fMontage = fast[i].fMontage;
	return TRUE;
}

BOOL Tuner_FastOpen(DWORD dwFrequency, DWORD dwSymbolRate, volatile BOOL * pfStop)
{
	BOOL fTurn;

	Tuner_FastClose();
	if (!PrepareChip(&chip, pTuner))
		return FALSE;
	chip.pfStop = pfStop;
	OpenTurns();
	fTurn = WaitForTurn(hChipTurn, 2000);	// it changes one bit of a register that also has one for the other tuner
	fFast = Fast_Open(&chip, dwFrequency / 1000.0, dwSymbolRate / 1000000.0);
	if (fTurn && hChipTurn != NULL)
		ReleaseMutex(hChipTurn);
	return fFast;
}

static void FastCarrier(void * pContext, const FASTCARRIER * pFound, double dDone)
{
	SOURCECARRIER carrier = {0};

	if (pFound != NULL)
	{
		carrier.dwFrequency = (DWORD)(pFound->dFrequency * 1000.0 + 0.5);
		carrier.dwSymbolRate = (DWORD)(pFound->dSymbolRate * 1000000.0 + 0.5);
		carrier.nStandard = pFound->fDVBS2 ? SOURCE_STANDARD_DVBS2 : SOURCE_STANDARD_DVBS;
		if (pFound->fDVBS2)
			SetMODCOD(&carrier, pFound->nMODCOD);
		else
			carrier.nModulation = SOURCE_MOD_QPSK;
	}
	FastFound(pFound != NULL ? &carrier : NULL, dDone);
}

int Tuner_FastSearch(DWORD dwStart, DWORD dwStop, void (* Found)(PSOURCECARRIER pCarrier, double dDone))
{
	if (!fFast)
		return -1;
	FastFound = Found;
	return Fast_Search(&chip, dwStart / 1000.0, dwStop / 1000.0, FastCarrier, NULL);
}

BOOL Tuner_FastLock(PSOURCECARRIER pCarrier, DWORD dwTime)
{
	FASTCARRIER carrier = {0};

	carrier.dFrequency = pCarrier->dwFrequency / 1000.0;
	carrier.dSymbolRate = pCarrier->dwSymbolRate / 1000000.0;
	return fFast && Fast_Lock(&chip, &carrier, dwTime);
}

// The same, known at once with a 6904SE
BOOL Tuner_FastIsWeak()
{
	return fFast && chip.fWeak;
}

// After Tuner_FastLock(): the receiver follows the carrier, but there are too many errors for the error correction
BOOL Tuner_FastTooWeak()
{
	BOOL fDecodes;
	int i;

	for (i = 0; i < 10; i++)
	{
		if (!fFast || !Fast_IsFollowing(&chip, &fDecodes) || fDecodes)
			return FALSE;
		Sleep(20);
	}
	return TRUE;
}

void Tuner_FastClose()
{
	if (fFast && pTuner != NULL)
		Fast_Close(&chip);
	fFast = FALSE;
}

// ---- Text ----

BOOL Tuner_FormatType(int nStandard, int nModulation, int nCodeRate, char * szOutput)
{
	if (nStandard < 1 || nStandard >= sizeof(szStandard) / sizeof(szStandard[0]))
		return FALSE;
	strcpy(szOutput, szStandard[nStandard]);
	if (nModulation >= 1 && nModulation < sizeof(szModulation) / sizeof(szModulation[0]))
		sprintf(szOutput + strlen(szOutput), " %s", szModulation[nModulation]);
	if (nCodeRate >= 1 && nCodeRate < FEC_COUNT)
		sprintf(szOutput + strlen(szOutput), " %s", szFEC[nCodeRate]);
	return TRUE;
}

// Bits of the transport stream per symbol: DVB-S with its Reed-Solomon code, DVB-S2 with or without pilots, in normal or short
// frames. 0: doesn't exist
static double GetBitsPerSymbol(int nStandard, int nModulation, int nCodeRate, BOOL fPilots, BOOL fShort)
{
	static WORD wNormal[] = {0, 32208, 43040, 48408, 38688, 51648, 53840, 0, 0, 16008, 21408, 25728, 0, 57472, 58192};
	static WORD wShort[] = {0, 7032, 10632, 11712, 9552, 12432, 13152, 0, 0, 3072, 5232, 6312, 0, 14232, 0};
	static double dRate[] = {0, 1.0 / 2, 2.0 / 3, 3.0 / 4, 0, 0, 5.0 / 6, 0, 7.0 / 8};
	int nBits = fShort ? wShort[nCodeRate] : wNormal[nCodeRate], nSlots = (fShort ? 16200 : 64800) / 90 / (nModulation + 1);

	if (nStandard == SOURCE_STANDARD_DVBS)
		return fPilots || fShort ? 0 : 2 * dRate[nCodeRate] * 188 / 204;
	return nBits == 0 ? 0 : (nBits - 80.0) / (90 * (nSlots + 1) + (fPilots ? (nSlots - 1) / 16 * 36 : 0));
}

BOOL Tuner_FindType(double dBitsPerSymbol, int * pnStandard, int * pnModulation, int * pnCodeRate)
{
	double dBest = 1, dNext = 1, dDVBS = 1;	// how far away, as a part of it: the nearest type, the next one, the nearest of DVB-S
	int i, j, nBest = 0;

	*pnStandard = *pnModulation = *pnCodeRate = 0;
	if (dBitsPerSymbol < 0.35 || dBitsPerSymbol > 4.5)
		return FALSE;
	for (i = 0; i < sizeof(minimum) / sizeof(minimum[0]); i++)
	{
		double d = 1;

		for (j = 0; j < 4; j++)
		{
			double dBits = GetBitsPerSymbol(minimum[i].bStandard, minimum[i].bModulation, minimum[i].bFEC, j & 1, j & 2);

			if (dBits > 0)
				d = min(d, fabs(dBitsPerSymbol / dBits - 1));
		}
		if (minimum[i].bStandard == SOURCE_STANDARD_DVBS)
			dDVBS = min(dDVBS, d);
		if (d < dBest)
		{
			dNext = dBest;
			dBest = d;
			nBest = i;
		}
		else
			dNext = min(dNext, d);
	}
	// The symbol rate is often rounded a bit
	if (dBest <= 0.001 && dNext >= dBest * 3 + 0.0004)
	{
		*pnStandard = minimum[nBest].bStandard;
		*pnModulation = minimum[nBest].bModulation;
		*pnCodeRate = minimum[nBest].bFEC;
	}
	else if (dDVBS > 0.003)			// DVB-S only has these five, everything else is DVB-S2, for example with several types at once
		*pnStandard = SOURCE_STANDARD_DVBS2;
	return *pnStandard != 0;
}

char * Tuner_FormatNumber(double d, BOOL fRough, char * szOutput)
{
	sprintf(szOutput, fRough ? "~%.0f" : "%.1f", d);
	return szOutput;
}

double Tuner_GetMargin(double dSNR, double dMinimum, BOOL fRough)
{
	if (fRough)
		return max(0, floor(dSNR - dMinimum + 0.5));	// there is a lock
	return floor(dSNR * 10.0 + 0.5) / 10.0 - dMinimum;
}

BOOL Tuner_GetMinimum(int nStandard, int nModulation, int nCodeRate, double * pdSNR)
{
	int i;

	for (i = 0; i < sizeof(minimum) / sizeof(minimum[0]); i++)
	{
		if (minimum[i].bStandard == nStandard && minimum[i].bModulation == nModulation && minimum[i].bFEC == nCodeRate)
		{
			*pdSNR = floor(minimum[i].fSNR * 10.0 + 0.5) / 10.0;
			return TRUE;
		}
	}
	return FALSE;
}
