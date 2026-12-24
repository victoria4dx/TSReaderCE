#ifndef LITE

#include <windows.h>
#include <commctrl.h>
#include "TSReader.h"
#include "resource.h"
#include "util.h"
#include "bcdmux.h"
#include "parser.h"
#include "still_ce.h"

extern PVARIABLES v;

typedef struct _tagH264Decode
{
	unsigned char * pY;
	unsigned char * pU;
	unsigned char * pV;
	int x, y;
	int interlaced;
	int maximum_pictures;
	HWND hWndST;
	td_QuickParseUserData UserFunction;
} H264DECODE, *PH264DECODE;

typedef int (* td_H264) (HANDLE hInPipe, PH264DECODE hd);

static void IgnoreUserData(BYTE * pData, int user_data_len, int nESParsePMTIndex, int nESParseESIndex, int nES)
{
}

// TSReader_ForVid.dll handles 8 bit 4:2:0. Returns FALSE if there's no picture
static BOOL DecodeWithForVid(int nES, HANDLE hPipe, PPARSEDH264VIDEO pParsed, H264DECODE * hd)
{
	HMODULE hDLL;
	td_H264 H264;
	int nPictureSize = 1920 * 1088;

	hDLL = LoadLibrary("TSReader_ForVid.dll");
	if (hDLL == NULL)
	{
		OutputDebugString("TSReader: H264DecoderThread: Unable to load H.264 decoder DLL (TSReader_ForVid.dll)\n");
		return FALSE;
	}
	H264 = (td_H264)GetProcAddress(hDLL, "ForVid");

	// The DLL copies the whole picture without knowing the size of these buffers
	nPictureSize = max(nPictureSize, (pParsed->horizontal_size_value + 64) * (pParsed->vertical_size_value + 64));
	hd->pY = LocalAlloc(LMEM_FIXED, nPictureSize);
	hd->pU = LocalAlloc(LMEM_FIXED, nPictureSize / 2);
	hd->pV = LocalAlloc(LMEM_FIXED, nPictureSize / 2);
	hd->hWndST = v->hWndST;
	hd->UserFunction = IgnoreUserData;	// DecodeH264Video() has already looked at it
	hd->maximum_pictures = v->nMaximumH264Pictures;
	__try
	{
		H264(hPipe, hd);
	} __except(EXCEPTION_EXECUTE_HANDLER )
	{
		OutputDebugString("TSReader: H264DecoderThread: the decoder crashed\n");
		hd->x = hd->y = 0;
	}
	// It uses MMX. After that, above all when it was in the middle of something, floating point calculations would go wrong
	Still_ResetFPU();
	FreeLibrary(hDLL);
	return hd->x > 0 && hd->y > 0;
}

//DWORD WINAPI H264DecoderThread_DEBUG(LPVOID lpv)
DWORD WINAPI H264DecoderThread(LPVOID lpv)
{
	PESPARSERINFO esparserinfo = (PESPARSERINFO)lpv;
	int nES = esparserinfo->nES;
	int nPMTIndex, nESIndex, nPID;
	HANDLE hReadPipe, hWritePipe;
	H264DECODE hd = {0};
	PARSEDH264VIDEO h264 = {0};
	PESLIST pES;
	BYTE * pImage = NULL;
	int nWidth = 0, nHeight = 0;
	BOOL fSupported;
	char szTemp[128];

	wsprintf(szTemp, "TSReader: H264DecoderThread+ %d/%d\n", esparserinfo->nProgramNumber, nES);
	OutputDebugString(szTemp);

	EnterCriticalSection(&v->esparserinfo[nES].csThreadSignal);
	v->fMPEG2DecoderThreadRunning[nES] = TRUE;
	nPMTIndex = v->nESParsePMTIndex[nES];
	nESIndex = v->nESParseESIndex[nES];
	nPID = v->nESParsePID[nES];
	hReadPipe = v->hMPEGDecoderReadPipe[nES];
	hWritePipe = v->hMPEGDecoderWritePipe[nES];
	pES = &v->pat.pmt[nPMTIndex].es[nESIndex];
	if (pES->pParsedData != NULL)
		h264 = *(PPARSEDH264VIDEO)pES->pParsedData;
	LeaveCriticalSection(&v->esparserinfo[nES].csThreadSignal);

	// The built-in decoder crashes with anything else than 8 bit 4:2:0, and with some interlaced video
	fSupported = (h264.chroma_format_idc == 1 && h264.bit_depth == 8);
	if (fSupported && !((pES->fDecodeWithPlayer || h264.interlaced) && Still_Available()))
	{
		if (DecodeWithForVid(nES, hReadPipe, &h264, &hd))
		{
			nWidth = hd.x;
			nHeight = hd.y;
			pImage = LocalAlloc(LPTR, nWidth * nHeight * 3);
			if (pImage != NULL)
				YUVtoRGB(pImage, hd.pY, hd.pU, hd.pV, nWidth, nHeight);
		}
		LocalFree(hd.pY);
		LocalFree(hd.pU);
		LocalFree(hd.pV);
	}
	if (pImage == NULL && v->fRunning && Still_Available())
	{
		pImage = Still_Decode(nES, nPID, hReadPipe, STILL_H264, FALSE, FALSE, &nWidth, &nHeight);
		if (pImage != NULL && v->fRunning)
			pES->fDecodeWithPlayer = TRUE;		// for the next thumbnails
	}

	if (v->fRunning && v->nESParsePID[nES] == nPID)
	{
		if (pImage != NULL)
			Still_Show(nES, nPMTIndex, nESIndex, pImage, nWidth, nHeight);
		else if (pES->pRGBVideoFrame == NULL)	// the last picture is better than a message
			SetupMessageThumbnail(nPMTIndex, nESIndex, Still_Available() ? "Unable to decode H.264"
			                      : h264.chroma_format_idc == 2 ? "H.264 4:2:2 needs mpv" : h264.bit_depth > 8 ? "H.264 10 bit needs mpv" : "This H.264 needs mpv");
	}
	if (pImage != NULL)
		LocalFree(pImage);
	Still_Finish(nES, nPID, hReadPipe, hWritePipe);

	wsprintf(szTemp, "TSReader: H264DecoderThread- %d/%d\n", esparserinfo->nProgramNumber, nES);
	OutputDebugString(szTemp);
	return 0;	
}

#ifdef _DEBUG
int ReadFromH264ESPipe(BYTE * pBuffer, int nLength, int nES)
{
	int nRequestedLength = nLength;
	DWORD dwRead;

	while (nLength)
	{
		ReadFile(v->hMPEGDecoderReadPipe[nES], pBuffer, nLength, &dwRead, NULL);
		if (dwRead == 0)
			return 0;
		pBuffer += dwRead;
		nLength -= dwRead;
	}

	return nRequestedLength;
}

DWORD WINAPI H264DecoderThread_DEBUG(LPVOID lpv)
//DWORD WINAPI H264DecoderThread(LPVOID lpv)
{
	PESPARSERINFO esparserinfo = (PESPARSERINFO)lpv;
	HANDLE hDebug = INVALID_HANDLE_VALUE;
	char szDebugName[MAX_PATH];

	OutputDebugString("TSReader: DEBUG: H264DecoderThread+\n");
	wsprintf(szDebugName, "c:\\MPEG-ES\\%08x.h264", GetTickCount());
	hDebug = CreateFile(szDebugName, GENERIC_WRITE, 0, (LPSECURITY_ATTRIBUTES) NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, (HANDLE) NULL);
	do
	{
		int nRead;
		DWORD dwWritten;
		BYTE buffer[1024];
		nRead = ReadFromH264ESPipe(buffer, 1024, esparserinfo->nES);
		if (nRead != 1024)
			break;
		WriteFile(hDebug, buffer, nRead, &dwWritten, NULL);
	} while (TRUE);
	
	CloseHandle(hDebug);
	CloseHandle(v->hMPEGDecoderReadPipe[esparserinfo->nES]);
	CloseHandle(v->hMPEGDecoderWritePipe[esparserinfo->nES]);
	
	EnterCriticalSection(&v->esparserinfo[esparserinfo->nES].csThreadSignal);	
	v->fESParseDecoderCompletedLibMPEG[esparserinfo->nES] = TRUE;
	v->fMPEG2DecoderThreadRunning[esparserinfo->nES] = FALSE;
	LeaveCriticalSection(&v->esparserinfo[esparserinfo->nES].csThreadSignal);

	OutputDebugString("TSReader: DEBUG: H264DecoderThread-\n");
	
	return 0;
}
#endif _DEBUG

#endif LITE

