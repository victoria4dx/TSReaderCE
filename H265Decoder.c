// H265Decoder.c
//
// H.265 thumbnails. 2.8.57 decodes H.265 with a private DLL; this uses the HEVC decoder that
// Windows makes available through Media Foundation (the "HEVC Video Extensions" package, or one
// installed with a GPU driver). mfplat.dll is loaded on demand so TSReader still starts on
// Windows editions without Media Foundation. Without a decoder the stream details are still
// shown and the thumbnail says why there is no picture.

#ifndef LITE

#define COBJMACROS
#include <windows.h>
#include <commctrl.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mftransform.h>
#include <mferror.h>
#include "TSReader.h"
#include "resource.h"
#include "util.h"
#include "still_ce.h"

extern PVARIABLES v;

#define MAX_H265_THUMBNAIL_BYTES (30 * 1024 * 1024)
#define MAX_H265_THUMBNAIL_PACKETS 250

typedef struct _tagMFFunctions
{
	HMODULE hDLL;
	HRESULT (STDAPICALLTYPE * Startup)(ULONG Version, DWORD dwFlags);
	HRESULT (STDAPICALLTYPE * Shutdown)(void);
	HRESULT (STDAPICALLTYPE * TEnumEx)(GUID guidCategory, UINT32 Flags, const MFT_REGISTER_TYPE_INFO * pInputType,
									   const MFT_REGISTER_TYPE_INFO * pOutputType, IMFActivate *** pppMFTActivate, UINT32 * pnumMFTActivate);
	HRESULT (STDAPICALLTYPE * CreateMediaType)(IMFMediaType ** ppMFType);
	HRESULT (STDAPICALLTYPE * CreateSample)(IMFSample ** ppIMFSample);
	HRESULT (STDAPICALLTYPE * CreateMemoryBuffer)(DWORD cbMaxLength, IMFMediaBuffer ** ppBuffer);
} MFFUNCTIONS;

typedef struct _tagH265Decode
{
	MFFUNCTIONS mf;
	IMFTransform * pDecoder;
	BOOL fStarted;			// MFStartup succeeded
	int nWidth, nHeight;	// from the SPS, after cropping
	LONGLONG llTime;
	int nPictures;
	BYTE * pImage;			// RGB of the last picture
} H265DECODE;

static void SetFrameSize(IMFMediaType * pType, int nWidth, int nHeight)
{
	IMFMediaType_SetUINT64(pType, &MF_MT_FRAME_SIZE, ((UINT64)nWidth << 32) | (UINT32)nHeight);
}

static BOOL SetH265OutputType(H265DECODE * hd)
{
	IMFMediaType * pType;
	DWORD i;

	for (i = 0; SUCCEEDED(IMFTransform_GetOutputAvailableType(hd->pDecoder, 0, i, &pType)); i++)
	{
		GUID guidSubtype = {0};
		BOOL fSet = FALSE;

		IMFMediaType_GetGUID(pType, &MF_MT_SUBTYPE, &guidSubtype);
		if (IsEqualGUID(&guidSubtype, &MFVideoFormat_NV12) || IsEqualGUID(&guidSubtype, &MFVideoFormat_P010))
			fSet = SUCCEEDED(IMFTransform_SetOutputType(hd->pDecoder, 0, pType, 0));
		IMFMediaType_Release(pType);
		if (fSet)
			return TRUE;
	}
	return FALSE;
}

static BOOL OpenH265Decoder(H265DECODE * hd)
{
	static const GUID * pSubtypes[] = {&MFVideoFormat_HEVC, &MFVideoFormat_HEVC_ES};
	int i;

	hd->mf.hDLL = LoadLibrary("mfplat.dll");
	if (hd->mf.hDLL == NULL)
		return FALSE;
	hd->mf.Startup = (void *)GetProcAddress(hd->mf.hDLL, "MFStartup");
	hd->mf.Shutdown = (void *)GetProcAddress(hd->mf.hDLL, "MFShutdown");
	hd->mf.TEnumEx = (void *)GetProcAddress(hd->mf.hDLL, "MFTEnumEx");
	hd->mf.CreateMediaType = (void *)GetProcAddress(hd->mf.hDLL, "MFCreateMediaType");
	hd->mf.CreateSample = (void *)GetProcAddress(hd->mf.hDLL, "MFCreateSample");
	hd->mf.CreateMemoryBuffer = (void *)GetProcAddress(hd->mf.hDLL, "MFCreateMemoryBuffer");
	if (!hd->mf.Startup || !hd->mf.Shutdown || !hd->mf.TEnumEx || !hd->mf.CreateMediaType || !hd->mf.CreateSample || !hd->mf.CreateMemoryBuffer)
		return FALSE;
	if (FAILED(hd->mf.Startup(MF_VERSION, MFSTARTUP_LITE)))
		return FALSE;
	hd->fStarted = TRUE;

	for (i = 0; i < 2 && hd->pDecoder == NULL; i++)
	{
		MFT_REGISTER_TYPE_INFO info;
		IMFActivate ** ppActivate = NULL;
		UINT32 nCount = 0;
		UINT32 j;

		info.guidMajorType = MFMediaType_Video;
		info.guidSubtype = *pSubtypes[i];
		if (FAILED(hd->mf.TEnumEx(MFT_CATEGORY_VIDEO_DECODER, MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_SORTANDFILTER, &info, NULL, &ppActivate, &nCount)))
			continue;
		for (j = 0; j < nCount; j++)
		{
			IMFMediaType * pType = NULL;

			if (hd->pDecoder == NULL && SUCCEEDED(IMFActivate_ActivateObject(ppActivate[j], &IID_IMFTransform, (void **)&hd->pDecoder)))
			{
				BOOL fReady = FALSE;

				if (SUCCEEDED(hd->mf.CreateMediaType(&pType)))
				{
					IMFMediaType_SetGUID(pType, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
					IMFMediaType_SetGUID(pType, &MF_MT_SUBTYPE, pSubtypes[i]);
					SetFrameSize(pType, hd->nWidth, hd->nHeight);
					fReady = SUCCEEDED(IMFTransform_SetInputType(hd->pDecoder, 0, pType, 0)) && SetH265OutputType(hd);
					IMFMediaType_Release(pType);
				}
				if (!fReady)
				{
					IMFTransform_Release(hd->pDecoder);
					hd->pDecoder = NULL;
				}
			}
			IMFActivate_Release(ppActivate[j]);
		}
		if (ppActivate != NULL)
			CoTaskMemFree(ppActivate);
	}
	if (hd->pDecoder == NULL)
		return FALSE;
	IMFTransform_ProcessMessage(hd->pDecoder, MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
	IMFTransform_ProcessMessage(hd->pDecoder, MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
	return TRUE;
}

static void CloseH265Decoder(H265DECODE * hd)
{
	if (hd->pDecoder != NULL)
		IMFTransform_Release(hd->pDecoder);
	if (hd->fStarted)
		hd->mf.Shutdown();
	if (hd->mf.hDLL != NULL)
		FreeLibrary(hd->mf.hDLL);
	hd->pDecoder = NULL;
	hd->fStarted = FALSE;
	hd->mf.hDLL = NULL;
}

// Convert a decoded NV12/P010 picture to RGB, without the padding below and right of the picture
static BOOL ConvertH265Picture(H265DECODE * hd, IMFSample * pSample)
{
	IMFMediaType * pType = NULL;
	IMFMediaBuffer * pBuffer = NULL;
	GUID guidSubtype = {0};
	UINT64 llSize = 0;
	UINT32 nStride = 0;
	int nPlaneWidth, nPlaneHeight, nWidth, nHeight;
	int nSampleSize;
	BYTE * pData;
	DWORD dwLength = 0;
	BOOL fRetVal = FALSE;

	if (FAILED(IMFTransform_GetOutputCurrentType(hd->pDecoder, 0, &pType)))
		return FALSE;
	IMFMediaType_GetGUID(pType, &MF_MT_SUBTYPE, &guidSubtype);
	IMFMediaType_GetUINT64(pType, &MF_MT_FRAME_SIZE, &llSize);
	IMFMediaType_GetUINT32(pType, &MF_MT_DEFAULT_STRIDE, &nStride);
	IMFMediaType_Release(pType);

	nPlaneWidth = (int)(llSize >> 32);
	nPlaneHeight = (int)(llSize & 0xffffffff);
	nSampleSize = IsEqualGUID(&guidSubtype, &MFVideoFormat_P010) ? 2 : 1;
	if ((int)nStride < nPlaneWidth * nSampleSize)
		nStride = nPlaneWidth * nSampleSize;
	nWidth = min(hd->nWidth, nPlaneWidth) & ~1;
	nHeight = min(hd->nHeight, nPlaneHeight) & ~1;
	if (nWidth <= 0 || nHeight <= 0)
		return FALSE;

	if (FAILED(IMFSample_ConvertToContiguousBuffer(pSample, &pBuffer)))
		return FALSE;
	if (SUCCEEDED(IMFMediaBuffer_Lock(pBuffer, &pData, NULL, &dwLength)))
	{
		if ((UINT64)dwLength >= (UINT64)nStride * nPlaneHeight * 3 / 2)
		{
			BYTE * pY = LocalAlloc(LMEM_FIXED, nWidth * nHeight * 3 / 2);
			BYTE * pImage = LocalAlloc(LMEM_FIXED, nWidth * nHeight * 3);

			if (pY != NULL && pImage != NULL)
			{
				BYTE * pU = pY + nWidth * nHeight;
				BYTE * pV = pU + nWidth * nHeight / 4;
				BYTE * pChroma = pData + nStride * nPlaneHeight;
				int nMSB = nSampleSize - 1;		// P010 is little endian with the data in the top bits
				int x, y;

				for (y = 0; y < nHeight; y++)
				{
					BYTE * pSource = pData + y * nStride + nMSB;
					for (x = 0; x < nWidth; x++)
						pY[y * nWidth + x] = pSource[x * nSampleSize];
				}
				for (y = 0; y < nHeight / 2; y++)
				{
					BYTE * pSource = pChroma + y * nStride + nMSB;
					for (x = 0; x < nWidth / 2; x++)
					{
						pU[y * (nWidth / 2) + x] = pSource[x * 2 * nSampleSize];
						pV[y * (nWidth / 2) + x] = pSource[(x * 2 + 1) * nSampleSize];
					}
				}
				YUVtoRGB(pImage, pY, pU, pV, nWidth, nHeight);
				if (hd->pImage != NULL)
					LocalFree(hd->pImage);
				hd->pImage = pImage;
				hd->nWidth = nWidth;
				hd->nHeight = nHeight;
				pImage = NULL;
				fRetVal = TRUE;
			}
			if (pY != NULL)
				LocalFree(pY);
			if (pImage != NULL)
				LocalFree(pImage);
		}
		IMFMediaBuffer_Unlock(pBuffer);
	}
	IMFMediaBuffer_Release(pBuffer);
	return fRetVal;
}

// Collect finished pictures. TRUE once there are enough for the thumbnail
static BOOL GetH265Pictures(H265DECODE * hd)
{
	int nFormatChanges = 0;

	while (TRUE)
	{
		MFT_OUTPUT_STREAM_INFO info = {0};
		MFT_OUTPUT_DATA_BUFFER output = {0};
		IMFSample * pOurSample = NULL;
		DWORD dwStatus = 0;
		HRESULT hr;
		BOOL fDone = FALSE;

		if (FAILED(IMFTransform_GetOutputStreamInfo(hd->pDecoder, 0, &info)))
			return FALSE;
		if (!(info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)))
		{
			IMFMediaBuffer * pBuffer = NULL;

			if (FAILED(hd->mf.CreateSample(&pOurSample)))
				return FALSE;
			if (FAILED(hd->mf.CreateMemoryBuffer(info.cbSize, &pBuffer)))
			{
				IMFSample_Release(pOurSample);
				return FALSE;
			}
			IMFSample_AddBuffer(pOurSample, pBuffer);
			IMFMediaBuffer_Release(pBuffer);
			output.pSample = pOurSample;
		}

		hr = IMFTransform_ProcessOutput(hd->pDecoder, 0, 1, &output, &dwStatus);
		if (output.pEvents != NULL)
			IMFCollection_Release(output.pEvents);
		if (SUCCEEDED(hr) && output.pSample != NULL)
		{
			if (++hd->nPictures >= v->nMaximumH265Pictures)
				fDone = ConvertH265Picture(hd, output.pSample);
		}
		if (output.pSample != NULL)
			IMFSample_Release(output.pSample);

		if (fDone)
			return TRUE;
		if (hr == MF_E_TRANSFORM_STREAM_CHANGE)
		{
			if (++nFormatChanges > 4 || !SetH265OutputType(hd))
				return FALSE;
		}
		else if (FAILED(hr))
			return FALSE;			// usually MF_E_TRANSFORM_NEED_MORE_INPUT
	}
}

static BOOL DecodeH265Packet(H265DECODE * hd, BYTE * pPacket, int nLength)
{
	IMFSample * pSample = NULL;
	IMFMediaBuffer * pBuffer = NULL;
	BOOL fDone = FALSE;

	if (SUCCEEDED(hd->mf.CreateMemoryBuffer(nLength, &pBuffer)))
	{
		BYTE * pData;

		if (SUCCEEDED(IMFMediaBuffer_Lock(pBuffer, &pData, NULL, NULL)))
		{
			memcpy(pData, pPacket, nLength);
			IMFMediaBuffer_Unlock(pBuffer);
			IMFMediaBuffer_SetCurrentLength(pBuffer, nLength);
			if (SUCCEEDED(hd->mf.CreateSample(&pSample)))
			{
				HRESULT hr;

				IMFSample_AddBuffer(pSample, pBuffer);
				IMFSample_SetSampleTime(pSample, hd->llTime);
				IMFSample_SetSampleDuration(pSample, 400000);
				hd->llTime += 400000;
				hr = IMFTransform_ProcessInput(hd->pDecoder, 0, pSample, 0);
				if (hr == MF_E_NOTACCEPTING)
				{
					fDone = GetH265Pictures(hd);
					if (!fDone)
						IMFTransform_ProcessInput(hd->pDecoder, 0, pSample, 0);
				}
				if (!fDone)
					fDone = GetH265Pictures(hd);
				IMFSample_Release(pSample);
			}
		}
		IMFMediaBuffer_Release(pBuffer);
	}
	return fDone;
}

static BOOL DecodeH265Thumbnail(H265DECODE * hd, int nES, int nMaximumPackets)
{
	BYTE * pPacket = LocalAlloc(LMEM_FIXED, ES_PARSE_BUFFER_SIZE);
	int nTotal = 0;
	int nPackets = 0;
	BOOL fDone = FALSE;

	while (pPacket != NULL && !fDone && nTotal < MAX_H265_THUMBNAIL_BYTES && nPackets++ < nMaximumPackets)
	{
		int nLength = 0;

		if (ReadFromMPEG2ESPipe((BYTE *)&nLength, sizeof(nLength), nES) == 0 || !v->fRunning)
			break;
		if (nLength <= 0 || nLength > ES_PARSE_BUFFER_SIZE)
			break;
		if (ReadFromMPEG2ESPipe(pPacket, nLength, nES) == 0 || !v->fRunning)
			break;
		nTotal += nLength;
		fDone = DecodeH265Packet(hd, pPacket, nLength);
	}
	if (pPacket != NULL)
		LocalFree(pPacket);
	return fDone;
}

DWORD WINAPI H265DecoderThread(LPVOID lpv)
{
	PESPARSERINFO esparserinfo = (PESPARSERINFO)lpv;
	int nES = esparserinfo->nES;
	int nPMTIndex, nESIndex, nPID;
	HANDLE hReadPipe, hWritePipe;
	H265DECODE hd = {0};
	PESLIST pES;
	BOOL fHavePlayer = Still_Available();
	BOOL fHaveDecoder = FALSE;
	BOOL fSupported = TRUE;
	BOOL fHDR = FALSE;
	BOOL fUseDecoder;
	BOOL fDone = FALSE;
	HRESULT hrCOM;
	char szTemp[128];

	wsprintf(szTemp, "TSReader: H265DecoderThread+ %d/%d\n", esparserinfo->nProgramNumber, nES);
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
	{
		PPARSEDH265VIDEO pH265 = (PPARSEDH265VIDEO)pES->pParsedData;
		hd.nWidth = pH265->horizontal_size_value;
		hd.nHeight = pH265->vertical_size_value;
		fSupported = (pH265->chroma_format_idc == 1);	// NV12 and P010 are 4:2:0
		fHDR = (pH265->transfer_characteristics == 16 || pH265->transfer_characteristics == 18);
	}
	LeaveCriticalSection(&v->esparserinfo[nES].csThreadSignal);

	// The decoder of Windows, if it's there and can handle the format. It leaves HDR dim
	fUseDecoder = fSupported && !((pES->fDecodeWithPlayer || fHDR) && fHavePlayer);
	hrCOM = CoInitializeEx(NULL, COINIT_MULTITHREADED);
	__try
	{
		if (fUseDecoder)
			fHaveDecoder = OpenH265Decoder(&hd);
		if (fHaveDecoder)
			fDone = DecodeH265Thumbnail(&hd, nES, fHavePlayer ? MAX_H265_THUMBNAIL_PACKETS / 2 : MAX_H265_THUMBNAIL_PACKETS);
	} __except(EXCEPTION_EXECUTE_HANDLER)
	{
		OutputDebugString("TSReader: H265DecoderThread: the decoder crashed\n");
		fDone = FALSE;
	}

	if (!fDone && v->fRunning && fHavePlayer)
	{
		int nWidth, nHeight;
		BYTE * pImage = Still_Decode(nES, nPID, hReadPipe, STILL_H265, fHDR, TRUE, &nWidth, &nHeight);

		if (pImage != NULL)
		{
			if (hd.pImage != NULL)
				LocalFree(hd.pImage);
			hd.pImage = pImage;
			hd.nWidth = nWidth;
			hd.nHeight = nHeight;
			fDone = TRUE;
			if (v->fRunning)
				pES->fDecodeWithPlayer = TRUE;	// for the next thumbnails
		}
	}

	if (v->fRunning && v->nESParsePID[nES] == nPID)
	{
		if (fDone)
			Still_Show(nES, nPMTIndex, nESIndex, hd.pImage, hd.nWidth, hd.nHeight);
		else if (pES->pRGBVideoFrame == NULL)	// the last picture is better than a message
			SetupMessageThumbnail(nPMTIndex, nESIndex, fHavePlayer || fHaveDecoder ? "Unable to decode H.265"
			                      : fSupported ? "H.265 needs mpv" : "H.265 4:2:2 needs mpv");
	}

	if (hd.pImage != NULL)
		LocalFree(hd.pImage);
	__try
	{
		CloseH265Decoder(&hd);
	} __except(EXCEPTION_EXECUTE_HANDLER)
	{
	}
	if (SUCCEEDED(hrCOM))
		CoUninitialize();

	Still_Finish(nES, nPID, hReadPipe, hWritePipe);

	wsprintf(szTemp, "TSReader: H265DecoderThread- %d/%d pictures=%d\n", esparserinfo->nProgramNumber, nES, hd.nPictures);
	OutputDebugString(szTemp);
	return 0;
}

#endif
