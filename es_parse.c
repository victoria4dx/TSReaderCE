// es_parse.c
//
// Elementary stream header parsers for the details TSReader 2.8.57 shows for H.264, H.265,
// E-AC-3 and AAC. The set of fields and the names follow 2.8.57; the
// parsing follows the specifications: H.264 7.3.2.1 / E.1.1, H.265 7.3.2.2 / E.2.1,
// ETSI TS 102 366 annex E, ISO/IEC 14496-3 1.6 / 1.7 and 13818-7 6.2.
//
// Differences from 2.8.57:
//  - 2.8.57 gets the H.264 details from a newer TSReader_ForVid.dll; here they come from the SPS
//  - the picture size has the cropping/conformance window applied (1080 lines, not 1088)
//  - H.265 VUI is read for streams that have short-term reference picture sets in the SPS;
//    2.8.57 stops there and shows "Not defined"
//  - all reads are bounds checked; a truncated header is rejected

#include <windows.h>
#include <commctrl.h>
#include <winsock.h>
#include <stdio.h>
#include "TSReader.h"
#include "es_parse.h"

// ------------------------------------------------------------------------------------
// Bit reader

typedef struct _tagBits
{
	const BYTE * pData;
	int nBits;			// total bits available
	int nPos;
	BOOL fError;		// read past the end, or a nonsensical value was found
} BITS;

static void BitsInit(BITS * b, const BYTE * pData, int nBytes)
{
	b->pData = pData;
	b->nBits = nBytes * 8;
	b->nPos = 0;
	b->fError = FALSE;
}

static unsigned int U(BITS * b, int nCount)
{
	unsigned int nValue = 0;

	if (nCount > b->nBits - b->nPos)
	{
		b->fError = TRUE;
		b->nPos = b->nBits;
		return 0;
	}
	while (nCount-- > 0)
	{
		nValue = (nValue << 1) | ((b->pData[b->nPos >> 3] >> (7 - (b->nPos & 7))) & 1);
		b->nPos++;
	}
	return nValue;
}

static void Skip(BITS * b, int nCount)
{
	if (nCount > b->nBits - b->nPos)
	{
		b->fError = TRUE;
		b->nPos = b->nBits;
	}
	else
		b->nPos += nCount;
}

static unsigned int UE(BITS * b)
{
	int nZeros = 0;

	while (!b->fError && U(b, 1) == 0)
		nZeros++;
	if (b->fError || nZeros > 31)
	{
		b->fError = TRUE;
		return 0;
	}
	return nZeros ? ((1u << nZeros) - 1) + U(b, nZeros) : 0;
}

static int SE(BITS * b)
{
	unsigned int nValue = UE(b);
	return (nValue & 1) ? (int)((nValue >> 1) + 1) : -(int)(nValue >> 1);
}

// UE for a value that is used as a loop count or shift
static int UEMax(BITS * b, int nMaximum)
{
	unsigned int nValue = UE(b);
	if (nValue > (unsigned int)nMaximum)
	{
		b->fError = TRUE;
		return 0;
	}
	return (int)nValue;
}

// ------------------------------------------------------------------------------------
// NAL units

#define MAX_SPS_SIZE 1024

// Offset of the byte after the next 00 00 01 at or after nOffset, or -1
static int NextNAL(const BYTE * pData, int nLength, int nOffset)
{
	for (; nOffset + 3 < nLength; nOffset++)
	{
		if (pData[nOffset] == 0 && pData[nOffset + 1] == 0 && pData[nOffset + 2] == 1)
			return nOffset + 3;
	}
	return -1;
}

// Copy a NAL payload without its emulation prevention bytes (00 00 03), up to the next start code
static int UnescapeNAL(const BYTE * pData, int nLength, BYTE * pOutput, int nOutputSize)
{
	int nZeros = 0;
	int nOut = 0;
	int i;

	for (i = 0; i < nLength && nOut < nOutputSize; i++)
	{
		if (nZeros >= 2)
		{
			if (pData[i] == 3)
			{
				nZeros = 0;
				continue;
			}
			if (pData[i] < 3)
				break;		// 00 00 00 or 00 00 01: end of this NAL
		}
		nZeros = (pData[i] == 0) ? nZeros + 1 : 0;
		pOutput[nOut++] = pData[i];
	}
	return nOut;
}

// ------------------------------------------------------------------------------------
// H.264

static void SkipH264ScalingList(BITS * b, int nSize)
{
	int nLast = 8, nNext = 8;
	int j;

	for (j = 0; j < nSize && !b->fError; j++)
	{
		if (nNext != 0)
			nNext = (nLast + SE(b) + 256) & 0xff;
		nLast = (nNext == 0) ? nLast : nNext;
	}
}

static BOOL ParseH264SPS(BITS * b, PPARSEDH264VIDEO pH264)
{
	PARSEDH264VIDEO h = {0};
	int chroma_format_idc = 1;
	int nLumaDepth = 8, nChromaDepth = 8;
	int separate_colour_plane_flag = 0;
	int pic_order_cnt_type;
	int nWidthMBs, nHeightMapUnits, frame_mbs_only_flag;
	int nCropLeft = 0, nCropRight = 0, nCropTop = 0, nCropBottom = 0;
	int nCropUnitX, nCropUnitY;

	h.frame_rate = -1.0f;
	h.aspect_ratio_idc = VIDEO_VUI_NOT_PRESENT;

	h.profile_idc = U(b, 8);
	Skip(b, 16);							// constraint flags, level_idc
	UEMax(b, 31);							// seq_parameter_set_id
	switch(h.profile_idc)
	{
	case 100: case 110: case 122: case 244: case 44: case 83: case 86:
	case 118: case 128: case 138: case 139: case 134: case 135:
		chroma_format_idc = UEMax(b, 3);
		if (chroma_format_idc == 3)
			separate_colour_plane_flag = U(b, 1);
		nLumaDepth = 8 + UEMax(b, 6);		// bit_depth_luma_minus8
		nChromaDepth = 8 + UEMax(b, 6);		// bit_depth_chroma_minus8
		Skip(b, 1);							// qpprime_y_zero_transform_bypass_flag
		if (U(b, 1))						// seq_scaling_matrix_present_flag
		{
			int i;
			for (i = 0; i < ((chroma_format_idc != 3) ? 8 : 12); i++)
			{
				if (U(b, 1))
					SkipH264ScalingList(b, (i < 6) ? 16 : 64);
			}
		}
		break;
	}
	UEMax(b, 12);							// log2_max_frame_num_minus4
	pic_order_cnt_type = UEMax(b, 2);
	if (pic_order_cnt_type == 0)
		UEMax(b, 12);						// log2_max_pic_order_cnt_lsb_minus4
	else if (pic_order_cnt_type == 1)
	{
		int nCount;

		Skip(b, 1);							// delta_pic_order_always_zero_flag
		SE(b);								// offset_for_non_ref_pic
		SE(b);								// offset_for_top_to_bottom_field
		nCount = UEMax(b, 255);
		while (nCount-- > 0 && !b->fError)
			SE(b);
	}
	UE(b);									// max_num_ref_frames
	Skip(b, 1);								// gaps_in_frame_num_value_allowed_flag
	nWidthMBs = UEMax(b, 1023) + 1;
	nHeightMapUnits = UEMax(b, 1023) + 1;
	frame_mbs_only_flag = U(b, 1);
	if (!frame_mbs_only_flag)
		Skip(b, 1);							// mb_adaptive_frame_field_flag
	Skip(b, 1);								// direct_8x8_inference_flag
	if (U(b, 1))							// frame_cropping_flag
	{
		nCropLeft = UEMax(b, 16383);
		nCropRight = UEMax(b, 16383);
		nCropTop = UEMax(b, 16383);
		nCropBottom = UEMax(b, 16383);
	}
	if (b->fError)
		return FALSE;

	if (chroma_format_idc == 0 || separate_colour_plane_flag)
	{
		nCropUnitX = 1;
		nCropUnitY = 2 - frame_mbs_only_flag;
	}
	else
	{
		nCropUnitX = (chroma_format_idc == 3) ? 1 : 2;
		nCropUnitY = ((chroma_format_idc == 1) ? 2 : 1) * (2 - frame_mbs_only_flag);
	}
	h.horizontal_size_value = nWidthMBs * 16 - (nCropLeft + nCropRight) * nCropUnitX;
	h.vertical_size_value = nHeightMapUnits * 16 * (2 - frame_mbs_only_flag) - (nCropTop + nCropBottom) * nCropUnitY;
	h.interlaced = !frame_mbs_only_flag;
	h.chroma_format_idc = chroma_format_idc;
	h.bit_depth = max(nLumaDepth, nChromaDepth);
	if (h.horizontal_size_value <= 0 || h.vertical_size_value <= 0)
		return FALSE;

	if (U(b, 1))							// vui_parameters_present_flag
	{
		if (U(b, 1))						// aspect_ratio_info_present_flag
		{
			h.aspect_ratio_idc = U(b, 8);
			if (h.aspect_ratio_idc == 255)
			{
				h.sar_width = U(b, 16);
				h.sar_height = U(b, 16);
			}
		}
		if (U(b, 1))						// overscan_info_present_flag
			Skip(b, 1);
		if (U(b, 1))						// video_signal_type_present_flag
		{
			Skip(b, 4);
			if (U(b, 1))					// colour_description_present_flag
				Skip(b, 24);
		}
		if (U(b, 1))						// chroma_loc_info_present_flag
		{
			UE(b);
			UE(b);
		}
		if (U(b, 1))						// timing_info_present_flag
		{
			unsigned int num_units_in_tick = U(b, 32);
			unsigned int time_scale = U(b, 32);
			if (!b->fError && num_units_in_tick && time_scale)
				h.frame_rate = (float)((double)time_scale / (2.0 * (double)num_units_in_tick));
		}
	}
	// The size is good even when the VUI turned out to be damaged
	*pH264 = h;
	return TRUE;
}

BOOL ParseH264SequenceHeader(const BYTE * pData, int nLength, PPARSEDH264VIDEO pH264)
{
	int nOffset = 0;

	while ((nOffset = NextNAL(pData, nLength, nOffset)) != -1)
	{
		if ((pData[nOffset] & 0x9f) == 7)		// forbidden_zero_bit 0, nal_unit_type SPS
		{
			BYTE bSPS[MAX_SPS_SIZE];
			BITS b;

			BitsInit(&b, bSPS, UnescapeNAL(&pData[nOffset + 1], nLength - nOffset - 1, bSPS, sizeof(bSPS)));
			if (ParseH264SPS(&b, pH264))
				return TRUE;
		}
	}
	return FALSE;
}

// ------------------------------------------------------------------------------------
// H.265

#define MAX_SHORT_TERM_RPS 64
#define MAX_RPS_PICTURES 16

typedef struct _tagShortTermRPS
{
	int nCount;
	int nDeltaPoc[MAX_RPS_PICTURES];		// negative ones nearest first, then positive ones nearest first
} SHORTTERMRPS;

static void SkipH265ProfileTierLevel(BITS * b, int max_sub_layers_minus1, int * pnInterlacedProgressive)
{
	int nProfilePresent[8], nLevelPresent[8];
	int nProgressive, nInterlaced;
	int i;

	Skip(b, 8 + 32);						// profile space, tier, profile_idc, compatibility flags
	nProgressive = U(b, 1);
	nInterlaced = U(b, 1);
	*pnInterlacedProgressive = nInterlaced << 1 | nProgressive;
	Skip(b, 46 + 8);						// rest of the constraint flags, general_level_idc
	for (i = 0; i < max_sub_layers_minus1; i++)
	{
		nProfilePresent[i] = U(b, 1);
		nLevelPresent[i] = U(b, 1);
	}
	if (max_sub_layers_minus1 > 0)
		Skip(b, 2 * (8 - max_sub_layers_minus1));
	for (i = 0; i < max_sub_layers_minus1; i++)
	{
		if (nProfilePresent[i])
			Skip(b, 88);
		if (nLevelPresent[i])
			Skip(b, 8);
	}
}

static void SkipH265ScalingListData(BITS * b)
{
	int nSizeID, nMatrixID, i;

	for (nSizeID = 0; nSizeID < 4; nSizeID++)
	{
		for (nMatrixID = 0; nMatrixID < 6; nMatrixID += (nSizeID == 3) ? 3 : 1)
		{
			if (!U(b, 1))					// scaling_list_pred_mode_flag
				UE(b);						// scaling_list_pred_matrix_id_delta
			else
			{
				int nCoefficients = min(64, 1 << (4 + (nSizeID << 1)));
				if (nSizeID > 1)
					SE(b);					// scaling_list_dc_coef_minus8
				for (i = 0; i < nCoefficients && !b->fError; i++)
					SE(b);
			}
		}
	}
}

static void AddRPSPicture(SHORTTERMRPS * rps, int nDeltaPoc)
{
	int i;

	if (rps->nCount == MAX_RPS_PICTURES)
		return;
	for (i = rps->nCount; i > 0; i--)
	{
		int nOther = rps->nDeltaPoc[i - 1];
		BOOL fBefore = (nDeltaPoc < 0) ? (nOther > 0 || nOther < nDeltaPoc) : (nOther > nDeltaPoc);
		if (!fBefore)
			break;
		rps->nDeltaPoc[i] = nOther;
	}
	rps->nDeltaPoc[i] = nDeltaPoc;
	rps->nCount++;
}

static void ParseShortTermRPS(BITS * b, SHORTTERMRPS * rps, int nIndex)
{
	SHORTTERMRPS * pNew = &rps[nIndex];

	pNew->nCount = 0;
	if (nIndex > 0 && U(b, 1))				// inter_ref_pic_set_prediction_flag
	{
		SHORTTERMRPS * pReference = &rps[nIndex - 1];
		int nSign = U(b, 1);
		int nDeltaRPS = UEMax(b, 32767) + 1;
		int j;

		if (nSign)
			nDeltaRPS = -nDeltaRPS;
		for (j = 0; j <= pReference->nCount; j++)
		{
			BOOL fUse = TRUE;
			if (!U(b, 1))					// used_by_curr_pic_flag
				fUse = U(b, 1);				// use_delta_flag
			if (fUse)
			{
				int nDeltaPoc = ((j < pReference->nCount) ? pReference->nDeltaPoc[j] : 0) + nDeltaRPS;
				if (nDeltaPoc != 0)
					AddRPSPicture(pNew, nDeltaPoc);
			}
		}
	}
	else
	{
		int nNegative = UEMax(b, MAX_RPS_PICTURES);
		int nPositive = UEMax(b, MAX_RPS_PICTURES);
		int nDeltaPoc = 0;
		int i;

		if (nNegative + nPositive > MAX_RPS_PICTURES)
		{
			b->fError = TRUE;
			return;
		}
		for (i = 0; i < nNegative + nPositive; i++)
		{
			if (i == nNegative)
				nDeltaPoc = 0;
			if (i < nNegative)
				nDeltaPoc -= UEMax(b, 32767) + 1;
			else
				nDeltaPoc += UEMax(b, 32767) + 1;
			Skip(b, 1);						// used_by_curr_pic_flag
			AddRPSPicture(pNew, nDeltaPoc);
		}
	}
}

static void ParseH265VUI(BITS * b, PPARSEDH265VIDEO h)
{
	int field_seq_flag;

	if (U(b, 1))							// aspect_ratio_info_present_flag
	{
		h->aspect_ratio_idc = U(b, 8);
		if (h->aspect_ratio_idc == 255)
		{
			h->sar_width = U(b, 16);
			h->sar_height = U(b, 16);
		}
	}
	if (U(b, 1))							// overscan_info_present_flag
		Skip(b, 1);
	if (U(b, 1))							// video_signal_type_present_flag
	{
		Skip(b, 4);
		if (U(b, 1))						// colour_description_present_flag
		{
			h->colour_primaries = U(b, 8);
			h->transfer_characteristics = U(b, 8);
			h->matrix_coefficients = U(b, 8);
		}
	}
	if (U(b, 1))							// chroma_loc_info_present_flag
	{
		UE(b);
		UE(b);
	}
	Skip(b, 1);								// neutral_chroma_indication_flag
	field_seq_flag = U(b, 1);
	Skip(b, 1);								// frame_field_info_present_flag
	if (U(b, 1))							// default_display_window_flag
	{
		UE(b);
		UE(b);
		UE(b);
		UE(b);
	}
	if (U(b, 1))							// vui_timing_info_present_flag
	{
		unsigned int num_units_in_tick = U(b, 32);
		unsigned int time_scale = U(b, 32);
		if (!b->fError && num_units_in_tick && time_scale)
		{
			h->frame_rate = (float)((double)time_scale / (double)num_units_in_tick);
			if (field_seq_flag)
				h->frame_rate /= 2.0f;		// each picture is a field
		}
	}
}

static BOOL ParseH265SPS(BITS * b, PPARSEDH265VIDEO pH265)
{
	PARSEDH265VIDEO h = {0};
	SHORTTERMRPS rps[MAX_SHORT_TERM_RPS];
	int max_sub_layers_minus1;
	int log2_max_poc_lsb;
	int nCount, i;

	h.frame_rate = -1.0f;
	h.aspect_ratio_idc = VIDEO_VUI_NOT_PRESENT;
	h.colour_primaries = VIDEO_VUI_NOT_PRESENT;
	h.transfer_characteristics = VIDEO_VUI_NOT_PRESENT;
	h.matrix_coefficients = VIDEO_VUI_NOT_PRESENT;

	Skip(b, 4);								// sps_video_parameter_set_id
	max_sub_layers_minus1 = U(b, 3);
	if (max_sub_layers_minus1 > 6)
		return FALSE;
	Skip(b, 1);								// sps_temporal_id_nesting_flag
	SkipH265ProfileTierLevel(b, max_sub_layers_minus1, &h.interlaced_progressive);
	UEMax(b, 15);							// sps_seq_parameter_set_id
	h.chroma_format_idc = UEMax(b, 3);
	if (h.chroma_format_idc == 3)
		Skip(b, 1);							// separate_colour_plane_flag
	h.horizontal_size_value = UEMax(b, 16384);
	h.vertical_size_value = UEMax(b, 16384);
	if (U(b, 1))							// conformance_window_flag
	{
		int nUnitX = (h.chroma_format_idc == 1 || h.chroma_format_idc == 2) ? 2 : 1;
		int nUnitY = (h.chroma_format_idc == 1) ? 2 : 1;
		int nHorizontal = UEMax(b, 16384);
		int nVertical;

		nHorizontal += UEMax(b, 16384);
		nVertical = UEMax(b, 16384);
		nVertical += UEMax(b, 16384);
		h.horizontal_size_value -= nHorizontal * nUnitX;
		h.vertical_size_value -= nVertical * nUnitY;
	}
	h.bit_depth_luma_minus8 = UEMax(b, 8);
	h.bit_depth_chroma_minus8 = UEMax(b, 8);
	log2_max_poc_lsb = UEMax(b, 12) + 4;
	if (b->fError || h.horizontal_size_value <= 0 || h.vertical_size_value <= 0)
		return FALSE;
	*pH265 = h;								// good enough to show, whatever happens below

	for (i = U(b, 1) ? 0 : max_sub_layers_minus1; i <= max_sub_layers_minus1; i++)
	{
		UE(b);								// sps_max_dec_pic_buffering_minus1
		UE(b);								// sps_max_num_reorder_pics
		UE(b);								// sps_max_latency_increase_plus1
	}
	for (i = 0; i < 6; i++)
		UE(b);								// block sizes and transform hierarchy depths
	if (U(b, 1) && U(b, 1))					// scaling_list_enabled_flag, sps_scaling_list_data_present_flag
		SkipH265ScalingListData(b);
	Skip(b, 2);								// amp_enabled_flag, sample_adaptive_offset_enabled_flag
	if (U(b, 1))							// pcm_enabled_flag
	{
		Skip(b, 8);
		UE(b);
		UE(b);
		Skip(b, 1);
	}
	nCount = UEMax(b, MAX_SHORT_TERM_RPS);
	for (i = 0; i < nCount && !b->fError; i++)
		ParseShortTermRPS(b, rps, i);
	if (U(b, 1))							// long_term_ref_pics_present_flag
	{
		nCount = UEMax(b, 32);
		Skip(b, nCount * (log2_max_poc_lsb + 1));
	}
	Skip(b, 2);								// sps_temporal_mvp_enabled_flag, strong_intra_smoothing_enabled_flag
	if (U(b, 1))							// vui_parameters_present_flag
		ParseH265VUI(b, &h);
	if (!b->fError)
		*pH265 = h;
	return TRUE;
}

BOOL ParseH265SequenceHeader(const BYTE * pData, int nLength, PPARSEDH265VIDEO pH265)
{
	int nOffset = 0;

	while ((nOffset = NextNAL(pData, nLength, nOffset)) != -1)
	{
		// nal_unit_type SPS_NUT in the base layer
		if (nOffset + 2 < nLength && (pData[nOffset] & 0xfe) == (33 << 1) && (pData[nOffset] & 1) == 0 && (pData[nOffset + 1] & 0xf8) == 0)
		{
			BYTE bSPS[MAX_SPS_SIZE];
			BITS b;

			BitsInit(&b, bSPS, UnescapeNAL(&pData[nOffset + 2], nLength - nOffset - 2, bSPS, sizeof(bSPS)));
			if (ParseH265SPS(&b, pH265))
				return TRUE;
		}
	}
	return FALSE;
}

// ------------------------------------------------------------------------------------
// Supplemental enhancement information

#define MAX_SEI_SIZE 4096
#define SEI_USER_DATA_REGISTERED 4

void ParseMPEG2UserData(const BYTE * pData, int nLength, td_SEIUserData pCallback, void * pContext)
{
	int nOffset = 0;

	while ((nOffset = NextNAL(pData, nLength, nOffset)) != -1)
	{
		int nEnd;

		if (pData[nOffset] != 0xb2)
			continue;
		nOffset++;
		nEnd = NextNAL(pData, nLength, nOffset);
		nEnd = nEnd == -1 ? nLength : nEnd - 3;
		if (nEnd > nOffset)
			pCallback((BYTE *)&pData[nOffset], nEnd - nOffset, pContext);
		nOffset = nEnd;
	}
}

int GetVideoStartCodes(const BYTE * pData, int nLength, BOOL fH264, BOOL fH265, int * pnOffset, BYTE * pCodes, int nMaxCodes)
{
	int nCodes = 0;
	int nOffset = *pnOffset;

	while (nCodes < nMaxCodes && (nOffset = NextNAL(pData, nLength, nOffset)) != -1)
	{
		pCodes[nCodes++] = fH264 ? pData[nOffset] & 0x1f : fH265 ? (pData[nOffset] >> 1) & 0x3f : pData[nOffset];
		*pnOffset = nOffset;
	}
	return nCodes;
}

void ParseSEIUserData(const BYTE * pData, int nLength, BOOL fH265, td_SEIUserData pCallback, void * pContext)
{
	int nOffset = 0;
	int nHeader = fH265 ? 2 : 1;

	while ((nOffset = NextNAL(pData, nLength, nOffset)) != -1)
	{
		int nType = fH265 ? (pData[nOffset] >> 1) & 0x3f : pData[nOffset] & 0x1f;

		if (nType == (fH265 ? 39 : 6) && nOffset + nHeader < nLength)
		{
			BYTE bSEI[MAX_SEI_SIZE + 256] = {0};	// the zeros let QuickParseUserData run on past a short message
			int nSEILength = UnescapeNAL(&pData[nOffset + nHeader], nLength - nOffset - nHeader, bSEI, MAX_SEI_SIZE);
			int nPos = 0;

			while (nPos + 2 < nSEILength)			// anything shorter is only the trailing bits
			{
				int nPayloadType = 0;
				int nPayloadSize = 0;

				while (nPos < nSEILength && bSEI[nPos] == 0xff)
				{
					nPayloadType += 255;
					nPos++;
				}
				nPayloadType += bSEI[nPos++];
				while (nPos < nSEILength && bSEI[nPos] == 0xff)
				{
					nPayloadSize += 255;
					nPos++;
				}
				nPayloadSize += bSEI[nPos++];
				if (nPos + nPayloadSize > nSEILength)
					break;
				if (nPayloadType == SEI_USER_DATA_REGISTERED && nPayloadSize > 3 && bSEI[nPos] == 0xb5)
					pCallback(&bSEI[nPos + 3], nPayloadSize - 3, pContext);
				nPos += nPayloadSize;
			}
		}
	}
}

__int64 ReadPESTimestamp(const BYTE * p)
{
	return ((__int64)((p[0] >> 1) & 7) << 30) | (p[1] << 22) | ((p[2] >> 1) << 15) | (p[3] << 7) | (p[4] >> 1);
}

// ------------------------------------------------------------------------------------
// Captions in display order

typedef struct _tagCaptionQueueContext
{
	PCAPTIONQUEUE pQueue;
	td_SEIUserData pCallback;
	void * pContext;
} CAPTIONQUEUECONTEXT;

static void CaptionQueue_Output(PCAPTIONQUEUE pQueue, int nCount, td_SEIUserData pCallback, void * pContext)
{
	int i;

	for (i = 0; i < nCount; i++)
		pCallback(pQueue->picture[i].bUserData, pQueue->picture[i].nLength, pContext);
	pQueue->nPictures -= nCount;
	memmove(&pQueue->picture[0], &pQueue->picture[nCount], sizeof(CAPTIONPICTURE) * pQueue->nPictures);
}

void CaptionQueue_Flush(PCAPTIONQUEUE pQueue, td_SEIUserData pCallback, void * pContext)
{
	CaptionQueue_Output(pQueue, pQueue->nPictures, pCallback, pContext);
}

static void CaptionQueue_Add(BYTE * pUserData, int nLength, void * pContext)
{
	CAPTIONQUEUECONTEXT * pQueueContext = pContext;
	PCAPTIONQUEUE pQueue = pQueueContext->pQueue;
	CAPTIONPICTURE * pPicture;
	int i;

	// Too long for captions (HDR10+ for example): the order doesn't matter
	if (nLength > MAX_CAPTION_USER_DATA)
	{
		pQueueContext->pCallback(pUserData, nLength, pQueueContext->pContext);
		return;
	}
	if (pQueue->nPictures == MAX_CAPTION_PICTURES)
		CaptionQueue_Flush(pQueue, pQueueContext->pCallback, pQueueContext->pContext);
	for (i = pQueue->nPictures; i > 0 && pQueue->picture[i - 1].nPTS > pQueue->nPTS; i--)
		pQueue->picture[i] = pQueue->picture[i - 1];
	pQueue->nPictures++;
	pPicture = &pQueue->picture[i];
	pPicture->nPTS = pQueue->nPTS;
	pPicture->nLength = nLength;
	memset(pPicture->bUserData, 0, sizeof(pPicture->bUserData));
	memcpy(pPicture->bUserData, pUserData, nLength);
}

// Pictures that are decoded from now on aren't shown before nDTS, so everything up to there is complete
void CaptionQueue_Picture(PCAPTIONQUEUE pQueue, const BYTE * pES, int nLength, BOOL fH265, __int64 nPTS, __int64 nDTS, td_SEIUserData pCallback, void * pContext)
{
	CAPTIONQUEUECONTEXT context;
	int nReady = 0;

	if (nPTS >= 0)
	{
		// The clock wraps at 33 bits, starts again or jumps: nothing before it can follow
		if (nDTS + 90000 < pQueue->nDTS || nPTS > pQueue->nPTS + 10 * 90000)
			CaptionQueue_Flush(pQueue, pCallback, pContext);
		pQueue->nPTS = nPTS;
		pQueue->nDTS = nDTS;
		while (nReady < pQueue->nPictures && pQueue->picture[nReady].nPTS < nDTS)
			nReady++;
		if (nReady)
			CaptionQueue_Output(pQueue, nReady, pCallback, pContext);
	}
	context.pQueue = pQueue;
	context.pCallback = pCallback;
	context.pContext = pContext;
	ParseSEIUserData(pES, nLength, fH265, CaptionQueue_Add, &context);
}

// ------------------------------------------------------------------------------------
// E-AC-3

BOOL ParseEAC3Header(const BYTE * pData, int nLength, PPARSEDEAC3AUDIO pEAC3)
{
	static const int nRates[3] = {48000, 44100, 32000};
	static const int nChannels[8] = {2, 1, 2, 3, 3, 4, 4, 5};
	int nOffset;

	for (nOffset = 0; nOffset + 6 <= nLength; nOffset++)
	{
		BITS b;
		int strmtyp, substreamid, nFrameSize, fscod, nRate, acmod, lfeon, bsid, dialnorm;

		if (pData[nOffset] != 0x0b || pData[nOffset + 1] != 0x77)
			continue;
		BitsInit(&b, &pData[nOffset + 2], nLength - nOffset - 2);
		strmtyp = U(&b, 2);
		substreamid = U(&b, 3);
		nFrameSize = (U(&b, 11) + 1) * 2;
		fscod = U(&b, 2);
		if (fscod == 3)
		{
			int fscod2 = U(&b, 2);
			if (fscod2 == 3)
				continue;
			nRate = nRates[fscod2] / 2;
		}
		else
		{
			Skip(&b, 2);					// numblkscod
			nRate = nRates[fscod];
		}
		acmod = U(&b, 3);
		lfeon = U(&b, 1);
		bsid = U(&b, 5);
		dialnorm = U(&b, 5);
		if (b.fError || bsid < 11 || bsid > 16 || strmtyp == 1 || strmtyp == 3 || substreamid != 0)
			continue;						// want the first independent substream
		// The next frame has to start where this one says it ends
		if (nOffset + nFrameSize + 2 <= nLength &&
			(pData[nOffset + nFrameSize] != 0x0b || pData[nOffset + nFrameSize + 1] != 0x77))
			continue;

		pEAC3->channels = nChannels[acmod];
		pEAC3->samplerate = nRate;
		pEAC3->lfeon = lfeon;
		pEAC3->dialnorm = dialnorm;
		return TRUE;
	}
	return FALSE;
}

// ------------------------------------------------------------------------------------
// AAC

static const int nAACSampleRates[16] = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050,
										16000, 12000, 11025, 8000, 7350, 0, 0, 0};

BOOL ParseAACADTSHeader(const BYTE * pData, int nLength, PPARSEDAACAUDIO pAAC, int * pnOffset)
{
	int nOffset;

	for (nOffset = 0; nOffset + 7 <= nLength; nOffset++)
	{
		const BYTE * p = &pData[nOffset];
		int nRateIndex = (p[2] >> 2) & 0x0f;
		int nFrameLength = (p[3] & 3) << 11 | p[4] << 3 | p[5] >> 5;

		if (p[0] != 0xff || (p[1] & 0xf6) != 0xf0)		// syncword, layer 0
			continue;
		if (nAACSampleRates[nRateIndex] == 0 || nFrameLength < 7)
			continue;
		if (nOffset + nFrameLength + 2 <= nLength)
		{
			if (p[nFrameLength] != 0xff || (p[nFrameLength + 1] & 0xf6) != 0xf0)
				continue;
		}
		else if (nOffset != 0 && nOffset + nFrameLength != nLength)
			continue;		// no next frame to check: the sync word turns up in LATM and in audio data too

		pAAC->stream_header = (p[1] & 8) ? AAC_STREAM_HEADER_ADTS_MPEG2 : AAC_STREAM_HEADER_ADTS_MPEG4;
		pAAC->stream_profile = p[2] >> 6;
		pAAC->stream_samplerate = nAACSampleRates[nRateIndex];
		pAAC->stream_channels = (p[2] & 1) << 2 | p[3] >> 6;
		if (pnOffset != NULL)
			*pnOffset = nOffset;
		return TRUE;
	}
	return FALSE;
}

static unsigned int LATMGetValue(BITS * b)
{
	unsigned int nValue = 0;
	int nBytes = U(b, 2) + 1;

	while (nBytes-- > 0)
		nValue = nValue << 8 | U(b, 8);
	return nValue;
}

static int GetAACSampleRate(BITS * b)
{
	int nIndex = U(b, 4);
	return (nIndex == 15) ? (int)U(b, 24) : nAACSampleRates[nIndex];
}

BOOL ParseAACLATMHeader(const BYTE * pData, int nLength, PPARSEDAACAUDIO pAAC)
{
	int nOffset;

	for (nOffset = 0; nOffset + 3 < nLength; nOffset++)
	{
		const BYTE * p = &pData[nOffset];
		int nFrameLength = 3 + ((p[1] & 0x1f) << 8 | p[2]);
		int audioMuxVersion;
		int nObjectType, nRate, nChannels;
		BITS b;

		if (p[0] != 0x56 || (p[1] & 0xe0) != 0xe0)		// LOAS syncword
			continue;
		if (nOffset + nFrameLength + 2 <= nLength && (p[nFrameLength] != 0x56 || (p[nFrameLength + 1] & 0xe0) != 0xe0))
			continue;

		BitsInit(&b, &p[3], min(nFrameLength, nLength - nOffset) - 3);
		if (U(&b, 1))						// useSameStreamMux: no configuration in this frame
			continue;
		audioMuxVersion = U(&b, 1);
		if (audioMuxVersion && U(&b, 1))	// audioMuxVersionA is reserved
			continue;
		if (audioMuxVersion)
			LATMGetValue(&b);				// taraBufferFullness
		Skip(&b, 1 + 6 + 4 + 3);			// allStreamsSameTimeFraming, numSubFrames, numProgram, numLayer
		if (audioMuxVersion)
			LATMGetValue(&b);				// ascLen

		// AudioSpecificConfig
		nObjectType = U(&b, 5);
		if (nObjectType == 31)
			nObjectType = 32 + U(&b, 6);
		nRate = GetAACSampleRate(&b);
		nChannels = U(&b, 4);
		if (nObjectType == 5 || nObjectType == 29)
			nRate = GetAACSampleRate(&b);	// SBR: the output rate
		if (b.fError || nObjectType == 0 || nRate == 0)
			continue;

		pAAC->stream_header = AAC_STREAM_HEADER_LATM;
		pAAC->stream_profile = nObjectType;
		pAAC->stream_samplerate = nRate;
		pAAC->stream_channels = nChannels;
		return TRUE;
	}
	return FALSE;
}

// ------------------------------------------------------------------------------------
// Names (2.8.57 tables)

#define TABLE_NAME(table, index, other) \
	(((index) >= 0 && (index) < (int)(sizeof(table) / sizeof(table[0]))) ? table[index] : (other))

static const char szReserved[] = "Reserved";
static const char szNotDefined[] = "Not defined";

const char * GetVideoAspectRatioIDC(int aspect_ratio_idc)
{
	static const char * szNames[] = {"Undefined", "1:1 (square)", "12:11", "10:11", "16:11", "40:33", "24:11", "20:11",
									 "32:11", "80:33", "18:11", "15:11", "64:33", "160:99", "4:3", "3:2", "2:1"};

	if (aspect_ratio_idc == VIDEO_VUI_NOT_PRESENT)
		return szNotDefined;
	if (aspect_ratio_idc == 255)
		return "Extended SAR";
	return TABLE_NAME(szNames, aspect_ratio_idc, szReserved);
}

const char * GetH264ProfileName(int profile_idc)
{
	switch(profile_idc)
	{
	case 66:	return "Baseline";
	case 77:	return "Main";
	case 88:	return "Extended";
	case 100:	return "High";
	case 110:	return "High 10";
	case 122:	return "High 4:2:2";
	case 244:	return "High 4:4:4";
	}
	return NULL;
}

const char * GetH265ChromaFormat(int chroma_format_idc)
{
	static const char * szNames[] = {"Monochrome", "4:2:0", "4:2:2", "4:4:4"};
	return TABLE_NAME(szNames, chroma_format_idc, szReserved);
}

const char * GetH265ColourPrimaries(int colour_primaries)
{
	static const char * szNames[] = {"Reserved", "ITU-R BT.709-5", "Unspecified", "Reserved", "ITU-R BT.470-6 M",
									 "ITU-R BT.470-6 B/G", "ITU-R BT.601-6", "SMPTE 240M", "Generic film", "ITU-R BT.2020"};
	if (colour_primaries == VIDEO_VUI_NOT_PRESENT)
		return szNotDefined;
	return TABLE_NAME(szNames, colour_primaries, szReserved);
}

const char * GetH265TransferCharacteristics(int transfer_characteristics)
{
	static const char * szNames[] = {"Reserved", "ITU-R BT.709-5", "Unspecified", "Reserved", "ITU-R BT.470-6 M",
									 "ITU-R BT.470-6 B/G", "ITU-R BT.601-6", "SMPTE 240M", "Linear transfer characteristics",
									 "Logarithmic transfer characteristic (100:1 range)",
									 "Logarithmic transfer characteristic (100 * Sqrt(10):1 range)",
									 "IEC 61966-2-4", "ITU-R BT.1361", "IEC 61966-2-1", "ITU-R BT.2020 10-bit",
									 "ITU-R BT.2020 12-bit", "PQ", "Reserved", "HLG"};
	if (transfer_characteristics == VIDEO_VUI_NOT_PRESENT)
		return szNotDefined;
	return TABLE_NAME(szNames, transfer_characteristics, szReserved);
}

const char * GetH265MatrixCoefficients(int matrix_coefficients)
{
	static const char * szNames[] = {"IEC 61966-2-1 (sRGB)", "ITU-R Rec. BT.709-5", "Unspecified", "Reserved", "FCC 73.682",
									 "ITU-R Rec. BT.470-6", "ITU-R Rec. BT.601-6", "SMPTE 240M", "YCgCo",
									 "ITU-R BT.2020 NCL Y'CbCr", "ITU-R BT.2020 constant luminance",
									 "Reserved", "Reserved", "Reserved", "CI ICtCp"};
	if (matrix_coefficients == VIDEO_VUI_NOT_PRESENT)
		return szNotDefined;
	return TABLE_NAME(szNames, matrix_coefficients, szReserved);
}

const char * GetAACChannelConfiguration(int channel_configuration)
{
	static const char * szNames[] = {"-", "1", "2", "3", "4", "5", "5.1", "7.1"};
	return TABLE_NAME(szNames, channel_configuration, szReserved);
}

const char * GetAACHeaderType(PPARSEDAACAUDIO pAAC)
{
	switch(pAAC->stream_header)
	{
	case AAC_STREAM_HEADER_ADTS_MPEG4:	return "MPEG-4 ADTS";
	case AAC_STREAM_HEADER_ADTS_MPEG2:	return "MPEG-2 ADTS";
	case AAC_STREAM_HEADER_LATM:		return "MPEG-4 LATM";
	}
	return "Unknown";
}

const char * GetAACHeaderProfile(PPARSEDAACAUDIO pAAC)
{
	static const char * szMPEG4ADTS[] = {"AAC Main", "AAC LC", "AAC SSR", "AAC LTP"};
	static const char * szMPEG2ADTS[] = {"Main profile", "Low Complexity profile (LC)",
										 "Scalable Sampling Rate profile (SSR)", "Reserved"};
	static const char * szObjectTypes[] = {"Null", "AAC Main", "AAC LC", "AAC SSR", "AAC LTP", "HE-AAC (SBR)", "AAC Scalable",
										   "Twin VQ", "CELP", "HVXC", "Reserved", "Reserved", "TTSI", "Main synthetic",
										   "Wavetable synthesis", "General MIDI", "Algorithmic Synthesis and Audio FX",
										   "ER AAC LC", "Reserved", "ER AAC LTP", "ER AAC Scalable", "ER Twin VQ", "ER BSAC",
										   "ER AAC LD", "ER CELP", "ER HVXC", "ER HILN", "ER Parametric", "Reserved",
										   "HE-AAC v2 (SBR and PS)"};

	switch(pAAC->stream_header)
	{
	case AAC_STREAM_HEADER_ADTS_MPEG4:	return TABLE_NAME(szMPEG4ADTS, pAAC->stream_profile, szReserved);
	case AAC_STREAM_HEADER_ADTS_MPEG2:	return TABLE_NAME(szMPEG2ADTS, pAAC->stream_profile, szReserved);
	case AAC_STREAM_HEADER_LATM:		return TABLE_NAME(szObjectTypes, pAAC->stream_profile, szReserved);
	}
	return "Unknown";
}

void FormatVideoRateAndAspect(char * szOutput, const char * szCodec, float fFrameRate, int aspect_ratio_idc, int sar_width, int sar_height)
{
	char szRate[32] = "Not defined";
	char szSAR[32] = "";

	if (fFrameRate > 0.0f)
		sprintf(szRate, "%.3f", fFrameRate);
	if (aspect_ratio_idc == 255)
		sprintf(szSAR, " %d:%d", sar_width, sar_height);
	sprintf(szOutput, "%s Video: Framerate: %s Aspect Ratio: %s%s\r\n", szCodec, szRate, GetVideoAspectRatioIDC(aspect_ratio_idc), szSAR);
}
