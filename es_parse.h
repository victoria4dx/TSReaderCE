// es_parse.h - elementary stream header parsers (es_parse.c)
//
// These only look at the bytes passed in: no access to the global VARIABLES, so they can be
// built into re\test\test_es_parse.c. Include after TSReader.h. All return FALSE and leave the
// output untouched when no valid header is found.

#ifndef ES_PARSE_H
#define ES_PARSE_H

#define VIDEO_VUI_NOT_PRESENT -1

__int64 ReadPESTimestamp(const BYTE * p);		// the 5 bytes of a PTS or DTS

BOOL ParseH264SequenceHeader(const BYTE * pData, int nLength, PPARSEDH264VIDEO pH264);
BOOL ParseH265SequenceHeader(const BYTE * pData, int nLength, PPARSEDH265VIDEO pH265);
// Calls pCallback for every registered (ITU-T T.35, US) user data SEI message, with the data that
// follows the provider code: "GA94" captions and "DTG1" AFD
typedef void (* td_SEIUserData)(BYTE * pUserData, int nLength, void * pContext);
void ParseSEIUserData(const BYTE * pData, int nLength, BOOL fH265, td_SEIUserData pCallback, void * pContext);

// Calls pCallback for the data of every MPEG-2 user_data start code
void ParseMPEG2UserData(const BYTE * pData, int nLength, td_SEIUserData pCallback, void * pContext);
// The start codes (MPEG-2) or NAL unit types (H.264, H.265) from *pnOffset on. Returns their number; when it's
// nMaxCodes there may be more, *pnOffset is where to go on
int GetVideoStartCodes(const BYTE * pData, int nLength, BOOL fH264, BOOL fH265, int * pnOffset, BYTE * pCodes, int nMaxCodes);

// The captions of H.264 and H.265 pictures until it's their turn
#define MAX_CAPTION_PICTURES 300
#define MAX_CAPTION_USER_DATA 128

typedef struct _tagCaptionPicture
{
	__int64 nPTS;
	int nLength;
	BYTE bUserData[MAX_CAPTION_USER_DATA];
} CAPTIONPICTURE;

typedef struct _tagCaptionQueue					// starts as zeros
{
	__int64 nPTS, nDTS;							// of the last picture
	int nPictures;
	CAPTIONPICTURE picture[MAX_CAPTION_PICTURES];	// sorted by PTS
} CAPTIONQUEUE, *PCAPTIONQUEUE;

// Takes the user data of a picture and calls pCallback for everything that is complete, in the order the
// pictures are shown. nPTS -1: the PES packet had none
void CaptionQueue_Picture(PCAPTIONQUEUE pQueue, const BYTE * pES, int nLength, BOOL fH265, __int64 nPTS, __int64 nDTS, td_SEIUserData pCallback, void * pContext);
void CaptionQueue_Flush(PCAPTIONQUEUE pQueue, td_SEIUserData pCallback, void * pContext);
BOOL ParseEAC3Header(const BYTE * pData, int nLength, PPARSEDEAC3AUDIO pEAC3);
BOOL ParseAACADTSHeader(const BYTE * pData, int nLength, PPARSEDAACAUDIO pAAC, int * pnOffset);	// pnOffset (may be NULL): where the frame starts
BOOL ParseAACLATMHeader(const BYTE * pData, int nLength, PPARSEDAACAUDIO pAAC);

const char * GetVideoAspectRatioIDC(int aspect_ratio_idc);
const char * GetH264ProfileName(int profile_idc);
const char * GetH265ChromaFormat(int chroma_format_idc);
const char * GetH265ColourPrimaries(int colour_primaries);
const char * GetH265TransferCharacteristics(int transfer_characteristics);
const char * GetH265MatrixCoefficients(int matrix_coefficients);
const char * GetAACChannelConfiguration(int channel_configuration);
const char * GetAACHeaderProfile(PPARSEDAACAUDIO pAAC);
const char * GetAACHeaderType(PPARSEDAACAUDIO pAAC);
void FormatVideoRateAndAspect(char * szOutput, const char * szCodec, float fFrameRate, int aspect_ratio_idc, int sar_width, int sar_height);

#endif
