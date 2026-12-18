// formatter_257.c
//
// Descriptor decoders added in TSReader 2.8.57, reconstructed from the decompiled 2.8.57
// binary (see re\FEATURE_GAP_2.8.57.md). DecodeMPEG2Descriptor() calls
// DecodeMPEG2Descriptor257() before its own switch; descriptors that are not handled here
// return FALSE and fall through to the original decoders.
//
// Output text and field layout follow 2.8.57. Known 2.8.57 slips are corrected and marked
// "2.8.57:" where they occur.

#include <windows.h>
#include <commctrl.h>
#include <winsock.h>
#include <stdio.h>
#include <stdarg.h>
#include "tsreader.h"
#include "bcdmux.h"
#include "util.h"
#include "formatter.h"

extern PVARIABLES v;

#define BITS(n)	get_bits(BM_USER_THREAD, (n))

// 32 bit reads are done as two 16 bit reads so they never depend on get_bits' 32 bit edge case
static unsigned int Bits32(void)
{
	unsigned int nHigh = BITS(16);
	return (nHigh << 16) | BITS(16);
}

static void Append(char * szOut, const char * szFormat, ...)
{
	char szTemp[2048];
	va_list args;

	va_start(args, szFormat);
	wvsprintf(szTemp, szFormat, args);
	va_end(args);
	lstrcat(szOut, szTemp);
}

// Appends szPrefix, the bytes as "%02x ", then CRLF (2.8.57's private data dump style)
static void AppendHexBytes(char * szOut, const char * szPrefix, int nCount)
{
	int i;

	if (nCount <= 0)
		return;
	lstrcat(szOut, szPrefix);
	for (i = 0; i < nCount; i++)
		Append(szOut, "%02x ", BITS(8));
	lstrcat(szOut, "\r\n");
}

// Reads nCount text bytes from the bit buffer into szText, replacing control characters.
// A leading DVB character table selector (< 0x20) is skipped.
static void ReadText(char * szText, int nCount, int nMax)
{
	int i;
	int n = 0;

	for (i = 0; i < nCount; i++)
	{
		BYTE c = (BYTE) BITS(8);

		if (i == 0 && c < 0x20 && nCount > 1)
			continue;
		if (c < 0x20 || c == 0x7f)
			c = '.';
		if (n < nMax - 1)
			szText[n++] = c;
	}
	szText[n] = '\0';
}

static void FormatPIDText(char * szOut, const char * szFormat, int nPID)
{
	char szMask[256];

	wsprintf(szMask, szFormat, v->szOutputPIDFlags);
	Append(szOut, szMask, nPID);
}

static double CentreFrequencyMHz(unsigned int nFrequency)
{
	return (double) nFrequency * 0.00001;	// units of 10 Hz
}

// ---------------------------------------------------------------------------------------
// MPEG (ISO/IEC 13818-1) descriptors
// ---------------------------------------------------------------------------------------

// 0x2a AVC timing and HRD descriptor. The 2.8.53 decoder read fields in the wrong order and
// printed nothing.
static void DecodeAVCTimingHRD(char * szOut)
{
	int hrd_management_valid_flag = BITS(1);
	int picture_and_timing_info_present;

	BITS(6);
	picture_and_timing_info_present = BITS(1);
	Append(szOut, " HRD Management Valid: %d Picture and Timing Info: %d\r\n", hrd_management_valid_flag, picture_and_timing_info_present);
	if (picture_and_timing_info_present)
	{
		int n90kHz_flag = BITS(1);

		BITS(7);
		Append(szOut, " 90 KHz flag: %d", n90kHz_flag);
		if (n90kHz_flag == 0)
		{
			unsigned int N = Bits32();
			unsigned int K = Bits32();
			Append(szOut, " N: %u K: %u", N, K);
		}
		Append(szOut, " Units in Tick: %u\r\n", Bits32());
	}
	{
		int fixed_frame_rate_flag = BITS(1);
		int temporal_poc_flag = BITS(1);
		int picture_to_display_conversion_flag = BITS(1);

		Append(szOut, " Fixed Frame Rate: %d Temporal poc: %d Picture to Display Conv: %d\r\n",
			   fixed_frame_rate_flag, temporal_poc_flag, picture_to_display_conversion_flag);
	}
}

// 0x2b MPEG-2 AAC audio descriptor
static void DecodeMPEG2AACAudio(char * szOut)
{
	static char * szProfile[] = { "Main profile", "Low Complexity profile (LC)", "Scalable Sampling Rate profile (SSR)", "Reserved" };
	int MPEG_2_AAC_profile = BITS(8);
	int MPEG_2_AAC_channel_configuration = BITS(8);
	int MPEG_2_AAC_additional_information = BITS(8);
	char szSpeakers[32] = "Reserved";
	char szAdditional[64] = "Reserved";

	if (MPEG_2_AAC_channel_configuration >= 1 && MPEG_2_AAC_channel_configuration <= 5)
		wsprintf(szSpeakers, "%d", MPEG_2_AAC_channel_configuration);
	else if (MPEG_2_AAC_channel_configuration == 6)
		lstrcpy(szSpeakers, "5.1");
	if (MPEG_2_AAC_additional_information == 0)
		lstrcpy(szAdditional, "AAC data");
	else if (MPEG_2_AAC_additional_information == 1)
		lstrcpy(szAdditional, "AAC data with Bandwidth Extension");

	// 2.8.57: indexed its 4 entry profile table without a range check
	Append(szOut, " Profile: %s Speakers: %s\r\n Additional Info: %s\r\n",
		   szProfile[MPEG_2_AAC_profile < 3 ? MPEG_2_AAC_profile : 3], szSpeakers, szAdditional);
}

// 0x38 HEVC video descriptor
static void DecodeHEVCVideo(char * szOut)
{
	int profile_space = BITS(2);
	int tier_flag = BITS(1);
	int profile_idc = BITS(5);
	unsigned int profile_compatibility_indication = Bits32();
	int progressive_source_flag = BITS(1);
	int interlaced_source_flag = BITS(1);
	int non_packed_constraint_flag = BITS(1);
	int frame_only_constraint_flag = BITS(1);
	int level_idc;
	int temporal_layer_subset_flag;
	int HEVC_still_present_flag;
	int HEVC_24hr_picture_present_flag;

	BITS(22);	// reserved_zero_44bits
	BITS(22);
	level_idc = BITS(8);
	temporal_layer_subset_flag = BITS(1);
	HEVC_still_present_flag = BITS(1);
	HEVC_24hr_picture_present_flag = BITS(1);
	BITS(5);

	Append(szOut, " Profile space: %d Tier Flag: %d Profile IDC: %d\r\n Profile Compatibility: 0x%04x Progessive: %d Interlaced: %d\r\n Non Packed: %d Frame Only: %d Level IDC: %d\r\n",
		   profile_space, tier_flag, profile_idc, profile_compatibility_indication,
		   progressive_source_flag, interlaced_source_flag,
		   non_packed_constraint_flag, frame_only_constraint_flag, level_idc);
	if (temporal_layer_subset_flag)
	{
		int temporal_id_min = BITS(3);
		int temporal_id_max;

		BITS(5);
		temporal_id_max = BITS(3);
		BITS(5);
		Append(szOut, " Temporal ID min: %d max: %d\r\n", temporal_id_min, temporal_id_max);
	}
	if (HEVC_still_present_flag || HEVC_24hr_picture_present_flag)
		Append(szOut, " HEVC still present: %d 24 hour picture: %d\r\n", HEVC_still_present_flag, HEVC_24hr_picture_present_flag);
}

// 0x3f extension descriptor. Only the HEVC timing and HRD extension (3) is decoded,
// as in 2.8.57; the rest return FALSE and are hex dumped.
static BOOL DecodeISOExtension(char * szOut)
{
	int extension_descriptor_tag = BITS(8);

	if (extension_descriptor_tag != 3)
		return FALSE;
	{
		int hrd_management_valid_flag = BITS(1);
		int picture_and_timing_info_present_flag;

		BITS(6);
		picture_and_timing_info_present_flag = BITS(1);
		Append(szOut, " Management Valid: %d Picture/Timing Info: %d\r\n", hrd_management_valid_flag, picture_and_timing_info_present_flag);
		if (picture_and_timing_info_present_flag)
		{
			int n90kHz_flag = BITS(1);

			BITS(7);
			Append(szOut, " 90 KHz Flag: %d\r\n", n90kHz_flag);
			if (n90kHz_flag == 0)
			{
				unsigned int N = Bits32();
				unsigned int K = Bits32();
				Append(szOut, " N = %u K = %u\r\n", N, K);
			}
			Append(szOut, " Number of units in tick: %u\r\n", Bits32());
		}
	}
	return TRUE;
}

// ---------------------------------------------------------------------------------------
// DVB (EN 300 468) descriptors
// ---------------------------------------------------------------------------------------

// 0x4a linkage descriptor: 2.8.57 adds the event linkage types and the private data dump
static void DecodeLinkage(char * szOut, int descriptor_length)
{
	int transport_stream_id = BITS(16);
	int original_network_id = BITS(16);
	int service_id = BITS(16);
	int linkage_type = BITS(8);
	char szLinkageType[128];
	char szQuickNIT[128] = {0};
	static char * szTypes[] = {
		NULL,
		"information service",
		"Electronic Programme Guide (EPG) service",
		"CA replacement service",
		"transport stream containing complete Network/Bouquet SI",
		"service replacement service",
		"data broadcast service",
		"RCS Map",
		"mobile hand-over",
		"System Software Update Service",
		"TS containing SSU BAT or NIT",
		"IP/MAC Notification Service",
		"TS containing INT BAT or NIT",
		"Event linkage",
	};

	if (linkage_type >= 1 && linkage_type <= 0x0d)
		lstrcpy(szLinkageType, szTypes[linkage_type]);
	else if (linkage_type >= 0x0e && linkage_type <= 0x1f)
		lstrcpy(szLinkageType, "Extended event linkage");
	else if (linkage_type == 0 || linkage_type == 0xff || linkage_type <= 0x7f)
		wsprintf(szLinkageType, "reserved for future use (0x%x)", linkage_type);
	else
		wsprintf(szLinkageType, "user defined (0x%x)", linkage_type);

	QuickFormatNIT(szQuickNIT, transport_stream_id, FALSE);
	Append(szOut, " Transport Stream ID: %d (0x%04x) %s\r\n Original Network ID: %d (0x%04x)\r\n Service ID: %d\r\n Linkage Type: %s\r\n",
		   transport_stream_id, transport_stream_id, szQuickNIT,
		   original_network_id, original_network_id, service_id, szLinkageType);
	AppendHexBytes(szOut, " Linkage Private: ", descriptor_length - 7);
}

// 0x59 subtitling descriptor. 2.8.57 printed only the first entry, without a line end.
static void DecodeSubtitling(char * szOut, int descriptor_length)
{
	while (descriptor_length >= 8)
	{
		int l1 = BITS(8);
		int l2 = BITS(8);
		int l3 = BITS(8);
		int subtitling_type = BITS(8);
		int composition_page_id = BITS(16);
		int ancillary_page_id = BITS(16);

		Append(szOut, " Language code: %c%c%c\r\n Type: %s\r\n Composition Page ID: %d Ancillary Page ID: %d\r\n",
			   l1, l2, l3, DecodeComponentAndStreamContent(3, subtitling_type), composition_page_id, ancillary_page_id);
		descriptor_length -= 8;
	}
}

// 0x6c cell list descriptor (the 2.8.53 subcell line dropped the latitude)
static void DecodeCellList(char * szOut, int descriptor_length)
{
	while (descriptor_length >= 10)
	{
		int cell_id = BITS(16);
		int cell_latitude = BITS(16);
		int cell_longitude = BITS(16);
		int cell_extent_of_latitude = BITS(12);
		int cell_extent_of_longitude = BITS(12);
		int subcell_info_loop_length = BITS(8);

		descriptor_length -= 10;
		Append(szOut, " Cell ID: %d Latitude: %d Longitude: %d Extend Latitude: %d Extend Longitude: %d\r\n",
			   cell_id, cell_latitude, cell_longitude, cell_extent_of_latitude, cell_extent_of_longitude);
		while (subcell_info_loop_length >= 8 && descriptor_length >= 8)
		{
			int cell_id_extension = BITS(8);
			int subcell_latitude = BITS(16);
			int subcell_longitude = BITS(16);
			int subcell_extent_of_latitude = BITS(12);
			int subcell_extent_of_longitude = BITS(12);

			subcell_info_loop_length -= 8;
			descriptor_length -= 8;
			Append(szOut, " Subcell ID: %d Latitude %d Longitude: %d Extend Latitude: %d Extend Longitude: %d\r\n",
				   cell_id_extension, subcell_latitude, subcell_longitude,
				   subcell_extent_of_latitude, subcell_extent_of_longitude);
		}
	}
}

// 0x6f application signalling descriptor
static void DecodeApplicationSignalling(char * szOut, int descriptor_length)
{
	while (descriptor_length >= 3)
	{
		int application_type;
		int AIT_version_number;

		BITS(1);
		application_type = BITS(15);
		BITS(3);
		AIT_version_number = BITS(5);
		Append(szOut, " Application Type: %d AIT Version: %d\r\n", application_type, AIT_version_number);
		descriptor_length -= 3;
	}
}

// 0x79 S2 satellite delivery system descriptor
static void DecodeS2SatelliteDelivery(char * szOut)
{
	int scrambling_sequence_selector = BITS(1);
	int multiple_input_stream_flag = BITS(1);
	int backwards_compatibility_indicator = BITS(1);

	BITS(5);
	Append(szOut, " Backwards Compatbility: %d\r\n", backwards_compatibility_indicator);
	if (scrambling_sequence_selector)
	{
		int scrambling_sequence_index;

		BITS(6);
		scrambling_sequence_index = BITS(18);
		Append(szOut, " Scrambling Sequence Index; %d\r\n", scrambling_sequence_index);
	}
	if (multiple_input_stream_flag)
		Append(szOut, " Input Stream Identifier: %d\r\n", BITS(8));
}

// 0x7a enhanced AC-3 descriptor
static void DecodeEnhancedAC3(char * szOut, int descriptor_length)
{
	int component_type_flag = BITS(1);
	int bsid_flag = BITS(1);
	int mainid_flag = BITS(1);
	int asvc_flag = BITS(1);
	int mixinfoexists = BITS(1);
	int substream1_flag = BITS(1);
	int substream2_flag = BITS(1);
	int substream3_flag = BITS(1);
	int nRemaining = descriptor_length - 1;

	(void) mixinfoexists;
	if (component_type_flag)
	{
		static char * szService[] = {
			"Complete Main (CM)", "Music and Effects (ME)", "Visually Impaired (VI)", "Hearing Impaired (HI)",
			"Dialogue (D)", "Commentary (C)", "Emergency (E)", NULL };
		static char * szChannels[] = {
			"Mono", "1+1 Mode", "2 channel (stereo)", "2 channel Dolby Surround encoded (stereo)",
			"Multichannel audio (> 2 channels)", "Multichannel audio (> 5.1 channels)", "Multiple programs", "Reserved" };
		int enhanced_ac3 = BITS(1);
		int full_service = BITS(1);
		int service_type = BITS(3);
		int number_of_channels = BITS(3);
		char * szServiceType = szService[service_type];

		if (service_type == 7)
			szServiceType = full_service ? "Karaoke" : "Voiceover (VO)";
		Append(szOut, " Type: %s Full Service: %s Service: %s Channels: %s\r\n",
			   enhanced_ac3 ? "Enhanced AC-3" : "AC-3", full_service ? "Full" : "Associated",
			   szServiceType, szChannels[number_of_channels]);
		nRemaining--;
	}
	if (bsid_flag && nRemaining > 0)
	{
		int n = BITS(8);
		Append(szOut, " BSID: %d (0x%02x)\r\n", n, n);
		nRemaining--;
	}
	if (mainid_flag && nRemaining > 0)
	{
		int n = BITS(8);
		Append(szOut, " Main ID: %d (0x%02x)\r\n", n, n);
		nRemaining--;
	}
	if (asvc_flag && nRemaining > 0)
	{
		int n = BITS(8);
		Append(szOut, " ASVC: %d (0x%02x)\r\n", n, n);
		nRemaining--;
	}
	if (substream1_flag && nRemaining > 0)
	{
		int n = BITS(8);
		Append(szOut, " Substream 1: %d (0x%02x)\r\n", n, n);
		nRemaining--;
	}
	if (substream2_flag && nRemaining > 0)
	{
		int n = BITS(8);
		Append(szOut, " Substream 2: %d (0x%02x)\r\n", n, n);
		nRemaining--;
	}
	if (substream3_flag && nRemaining > 0)
	{
		int n = BITS(8);
		Append(szOut, " Substream 3: %d (0x%02x)\r\n", n, n);
		nRemaining--;
	}
	AppendHexBytes(szOut, " Additional Info Byte: ", nRemaining);
}

// MPEG-4 audio profile and level (ISO/IEC 14496-3), used by the DVB AAC descriptor
void FormatMPEG4AudioProfileAndLevel(int nProfileAndLevel, char * szOut)
{
	static const struct { BYTE nFirst; BYTE nLast; BYTE nFirstLevel; char * szProfile; } ranges[] = {
		{ 0x10, 0x13, 1, "Main profile" },
		{ 0x18, 0x1b, 1, "Scalable profile" },
		{ 0x20, 0x21, 1, "Speech profile" },
		{ 0x28, 0x2a, 1, "Synthesis profile" },
		{ 0x30, 0x37, 1, "High quality audio profile" },
		{ 0x38, 0x3f, 1, "Low delay audio profile" },
		{ 0x40, 0x43, 1, "Natural audio profile" },
		{ 0x48, 0x4d, 1, "Mobile audio internetworking profile" },
		{ 0x58, 0x5d, 2, "High efficiency AAC profile" },
		{ 0x60, 0x65, 2, "High efficiency AAC v2 profile" },
		{ 0x68, 0x6b, 1, "Extended HE AAC profile" },
	};
	static const BYTE nAACLevels[] = { 1, 2, 4, 5, 6, 7 };	// AAC profile has no level 3
	int i;

	if (nProfileAndLevel == 0x0f)
	{
		lstrcpy(szOut, "No audio profile and level defined for the associated MPEG-4 audio stream");
		return;
	}
	if (nProfileAndLevel >= 0x50 && nProfileAndLevel <= 0x55)
	{
		wsprintf(szOut, "AAC profile, level %d", nAACLevels[nProfileAndLevel - 0x50]);
		return;
	}
	for (i = 0; i < sizeof(ranges) / sizeof(ranges[0]); i++)
	{
		if (nProfileAndLevel >= ranges[i].nFirst && nProfileAndLevel <= ranges[i].nLast)
		{
			wsprintf(szOut, "%s, level %d", ranges[i].szProfile, ranges[i].nFirstLevel + nProfileAndLevel - ranges[i].nFirst);
			return;
		}
	}
	lstrcpy(szOut, "reserved");
}

// 0x7f DVB extension descriptor
static BOOL DecodeDVBExtension(char * szOut, int descriptor_length)
{
	int descriptor_tag_extension = BITS(8);
	int nRemaining = descriptor_length - 1;

	switch(descriptor_tag_extension)
	{
	case 0x00:	// image icon
		{
			int descriptor_number = BITS(4);
			int last_descriptor_number = BITS(4);
			int icon_id;

			BITS(5);
			icon_id = BITS(3);
			nRemaining -= 2;
			Append(szOut, " Descriptor Number: %d Last Descriptor: %d Icon ID: %d\r\n", descriptor_number, last_descriptor_number, icon_id);
			if (descriptor_number == 0)
			{
				int icon_transport_mode = BITS(2);
				int position_flag = BITS(1);
				int icon_type_length;
				char szText[256];

				if (position_flag)
				{
					static char * szCoordinates[] = { "720x576", "1280x720", "1920x1080", "DVB reserved", "DVB reserved", "DVB reserved", "DVB reserved", "User Private" };
					int coordinate_system = BITS(3);
					int icon_horizontal_origin;
					int icon_vertical_origin;

					BITS(2);
					icon_horizontal_origin = BITS(12);
					icon_vertical_origin = BITS(12);
					nRemaining -= 3;
					Append(szOut, " Coordinate System: %s Icon Origin %dx%d\r\n", szCoordinates[coordinate_system], icon_horizontal_origin, icon_vertical_origin);
				}
				else
					BITS(5);
				nRemaining -= 1;
				icon_type_length = BITS(8);
				nRemaining -= 1;
				if (icon_type_length > nRemaining)
					icon_type_length = nRemaining > 0 ? nRemaining : 0;
				nRemaining -= icon_type_length;
				ReadText(szText, icon_type_length, sizeof(szText));
				Append(szOut, " Icon Type: %s\r\n", szText);
				if (icon_transport_mode == 0)
				{
					int icon_data_length = BITS(8);
					Append(szOut, " Icon Data: %d bytes\r\n", icon_data_length);
				}
				else if (icon_transport_mode == 1)
				{
					int url_length = BITS(8);
					if (url_length > nRemaining - 1)
						url_length = nRemaining > 1 ? nRemaining - 1 : 0;
					ReadText(szText, url_length, sizeof(szText));
					Append(szOut, " Icon URL: %s\r\n", szText);
				}
			}
			else
			{
				int icon_data_length = BITS(8);
				Append(szOut, " Icon Data: %d bytes\r\n", icon_data_length);
			}
		}
		return TRUE;
	case 0x04:	// T2 delivery system
		{
			int plp_id = BITS(8);
			int T2_system_id = BITS(16);

			Append(szOut, " PLP ID: %d T2 system ID: %d\r\n", plp_id, T2_system_id);
			nRemaining -= 3;
			if (nRemaining >= 2)
			{
				static char * szBandwidth[] = { "8 MHz", "7 MHz", "6 MHz", "5 MHz", "10 MHz", "1.712 MHz" };
				static char * szGuard[] = { "1/32", "1/16", "1/8", "1/4", "1/128", "19/128", "19/256", "Reserved" };
				static char * szTransmission[] = { "2k", "8k", "4k", "1k", "16k", "32k" };
				int SISO_MISO = BITS(2);
				int bandwidth = BITS(4);
				int guard_interval;
				int transmission_mode;
				int tfs_flag;

				BITS(2);
				guard_interval = BITS(3);
				transmission_mode = BITS(3);
				BITS(1);	// other_frequency_flag
				tfs_flag = BITS(1);
				nRemaining -= 2;
				Append(szOut, " Mode: %s Bandwidth: %s Guard-Interval: %s\r\n Transmission Mode: %s\r\n",
					   SISO_MISO == 0 ? "SISO" : SISO_MISO == 1 ? "MISO" : "Reserved",
					   bandwidth < 6 ? szBandwidth[bandwidth] : "Reserved",
					   szGuard[guard_interval],
					   transmission_mode < 6 ? szTransmission[transmission_mode] : "Reserved");
				while (nRemaining >= 2)
				{
					char szFrequency[64];
					int subcell_info_loop_length;

					Append(szOut, " Cell ID: %d Frequency: ", BITS(16));
					nRemaining -= 2;
					if (tfs_flag)
					{
						int frequency_loop_length = BITS(8);

						nRemaining -= 1 + frequency_loop_length;
						for (; frequency_loop_length >= 4; frequency_loop_length -= 4)
						{
							sprintf(szFrequency, "%.3f MHz ", CentreFrequencyMHz(Bits32()));
							lstrcat(szOut, szFrequency);
						}
					}
					else
					{
						sprintf(szFrequency, "%.3f MHz", CentreFrequencyMHz(Bits32()));
						lstrcat(szOut, szFrequency);
						nRemaining -= 4;
					}
					lstrcat(szOut, "\r\n");
					if (nRemaining < 1)
						break;
					subcell_info_loop_length = BITS(8);
					nRemaining -= 1 + subcell_info_loop_length;
					if (subcell_info_loop_length >= 5)
					{
						lstrcat(szOut, " Subcells: ");
						for (; subcell_info_loop_length >= 5; subcell_info_loop_length -= 5)
						{
							int cell_id_extension = BITS(8);
							sprintf(szFrequency, "Cell ID: %d Frequency: %.3f MHz ", cell_id_extension, CentreFrequencyMHz(Bits32()));
							lstrcat(szOut, szFrequency);
						}
						lstrcat(szOut, "\r\n");
					}
				}
			}
		}
		return TRUE;
	case 0x06:	// supplementary audio
		{
			static char * szEditorial[] = { "Main audio", "Visually impaired description", "Clean visually impaired", "Spoken subtitles" };
			int mix_type = BITS(1);
			int editorial_classification = BITS(5);
			int language_code_present;
			char * szClassification;

			BITS(1);
			language_code_present = BITS(1);
			nRemaining -= 1;
			if (editorial_classification < 4)
				szClassification = szEditorial[editorial_classification];
			else if (editorial_classification == 0x17)
				szClassification = "User defined";
			else
				szClassification = "Reserved for future use";
			Append(szOut, " Mix Type: %s stream\r\n Editorial Classification: %s\r\n",
				   mix_type ? "complete and independent" : "supplementary", szClassification);
			if (language_code_present)
			{
				int l1 = BITS(8), l2 = BITS(8), l3 = BITS(8);
				Append(szOut, " Language code: %c%c%c\r\n", l1, l2, l3);
				nRemaining -= 3;
			}
			AppendHexBytes(szOut, " Private Data: ", nRemaining);
		}
		return TRUE;
	case 0x09:	// target region
		{
			int c1 = BITS(8), c2 = BITS(8), c3 = BITS(8);

			Append(szOut, " Country code: %c%c%c\r\n", c1, c2, c3);
			nRemaining -= 3;
			while (nRemaining >= 1)
			{
				int country_code_flag;
				int region_depth;

				BITS(5);
				country_code_flag = BITS(1);
				region_depth = BITS(2);
				nRemaining--;
				if (country_code_flag)
				{
					c1 = BITS(8); c2 = BITS(8); c3 = BITS(8);
					Append(szOut, " Country code: %c%c%c\r\n", c1, c2, c3);
					nRemaining -= 3;
				}
				if (region_depth >= 1)
				{
					Append(szOut, " Primary region code: %d\r\n", BITS(8));
					nRemaining--;
				}
				if (region_depth >= 2)
				{
					Append(szOut, " Secondary region code: %d\r\n", BITS(8));
					nRemaining--;
				}
				if (region_depth >= 3)
				{
					Append(szOut, " Tertiary region code: %d\r\n", BITS(16));
					nRemaining -= 2;
				}
			}
		}
		return TRUE;
	case 0x0a:	// target region name
		{
			int c1 = BITS(8), c2 = BITS(8), c3 = BITS(8);
			int l1 = BITS(8), l2 = BITS(8), l3 = BITS(8);

			Append(szOut, " Country Code: %c%c%c Language Code: %c%c%c\r\n", c1, c2, c3, l1, l2, l3);
			nRemaining -= 6;
			while (nRemaining >= 2)
			{
				int region_depth = BITS(2);
				int region_name_length = BITS(6);
				char szName[80];

				if (region_name_length > nRemaining - 2)
					break;
				ReadText(szName, region_name_length, sizeof(szName));
				Append(szOut, " Primary Region Code: %d Region Name: %s\r\n", BITS(8), szName);
				nRemaining -= 2 + region_name_length;
				if (region_depth >= 2)
				{
					Append(szOut, " Secondary region code: %d\r\n", BITS(8));
					nRemaining--;
				}
				if (region_depth == 3)
				{
					Append(szOut, " Tertiary region code: %d\r\n", BITS(16));
					nRemaining -= 2;
				}
			}
		}
		return TRUE;
	case 0x11:	// T2-MI
		{
			int t2mi_stream_id;
			int num_t2mi_streams_minus_one;
			int pcr_iscr_common_clock_flag;

			BITS(5);
			t2mi_stream_id = BITS(3);
			BITS(5);
			num_t2mi_streams_minus_one = BITS(3);
			BITS(7);
			pcr_iscr_common_clock_flag = BITS(1);
			Append(szOut, " T2-MI Stream ID: %d Number of T2-MI Streams: %d PCR/ISCR clock flag: %d\r\n",
				   t2mi_stream_id, num_t2mi_streams_minus_one + 1, pcr_iscr_common_clock_flag);
		}
		return TRUE;
	case 0x15:	// AC-4
		{
			int ac4_config_flag = BITS(1);
			int ac4_toc_flag = BITS(1);

			BITS(6);
			nRemaining--;
			if (ac4_config_flag)
			{
				static char * szChannelMode[] = { "Mono content", "Stereo content", "Multichannel content", "Reserved for future use" };
				int ac4_dialog_enhancement_enabled = BITS(1);
				int ac4_channel_mode = BITS(2);

				BITS(5);
				nRemaining--;
				Append(szOut, " Dialog Enhancement Enabled: %d Channel Mode: %s\r\n", ac4_dialog_enhancement_enabled, szChannelMode[ac4_channel_mode]);
			}
			if (ac4_toc_flag && nRemaining > 0)
			{
				int ac4_toc_len = BITS(8);
				int i;

				for (i = 0; i < ac4_toc_len; i++)
					BITS(8);
				nRemaining -= 1 + ac4_toc_len;
			}
			if (nRemaining > 0)
			{
				lstrcat(szOut, " Additional Info Bytes: ");
				AppendHexBytes(szOut, "", nRemaining);
			}
		}
		return TRUE;
	}
	return FALSE;
}

// ---------------------------------------------------------------------------------------
// ATSC (A/65, A/52) descriptors
// ---------------------------------------------------------------------------------------

static void FormatATSCSampleRate(int sample_rate_code, char * szOut)
{
	static char * szRates[] = { "48", "44.1", "32", "reserved", "48 or 44.1", "48 or 32", "44.1 or 32", "48 or 44.1 or 32" };
	lstrcpy(szOut, szRates[sample_rate_code & 7]);
}

static void FormatATSCNumChannels(int num_channels, char * szOut)
{
	static char * szUpTo[] = { "1", "<= 2", "<= 3", "<= 4", "<= 5", "<= 6" };

	if (num_channels < 8)
		GetAC3acmod(num_channels, szOut);
	else if (num_channels < 14)
		lstrcpy(szOut, szUpTo[num_channels - 8]);
	else
		lstrcpy(szOut, "reserved");
}

// 0x81 ATSC AC-3 audio descriptor (2.8.53 only printed the descriptor name)
static void DecodeATSCAC3Audio(char * szOut)
{
	static const int nBitrates[] = { 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384, 448, 512, 576, 640 };
	int sample_rate_code = BITS(3);
	int bsid = BITS(5);
	int bit_rate_code = BITS(6);
	int surround_mode = BITS(2);
	int bsmod = BITS(3);
	int num_channels = BITS(4);
	int full_svc = BITS(1);
	char szSampleRate[32];
	char szBSMod[64];
	char szChannels[64];
	char * szLimit = "exact";

	(void) bsid; (void) surround_mode; (void) full_svc;
	FormatATSCSampleRate(sample_rate_code, szSampleRate);
	GetAC3bsmod(bsmod, num_channels == 1 ? 0 : 1, szBSMod);
	FormatATSCNumChannels(num_channels, szChannels);
	if (bit_rate_code & 0x20)
	{
		bit_rate_code &= 0x1f;
		szLimit = "upper limit";
	}
	lstrcat(szOut, "ATSC AC3 Descriptor\r\n");
	Append(szOut, " Sample Rate: %s KHz Bitrate: %d Kbps (%s)\r\n Bitstream mode: %s Audio Coding Mode: %s\r\n",
		   szSampleRate, bit_rate_code < 19 ? nBitrates[bit_rate_code] : 0, szLimit, szBSMod, szChannels);
}

// 0xab ATSC genre descriptor
static const char * ATSCGenreName(int nGenre)
{
	static const char * szGenres[] = {
		"Education", "Entertainment", "Movie", "News", "Religious", "Sports", "Other", "Action",
		"Advertisement", "Animated", "Anthology", "Automobile", "Awards", "Baseball", "Basketball", "Bulletin",
		"Business", "Classical", "College", "Combat", "Comedy", "Commentary", "Concert", "Consumer",
		"Contemporary", "Crime", "Dance", "Documentary", "Drama", "Elementary", "Erotica", "Exercise",
		"Fantasy", "Farm", "Fashion", "Fiction", "Food", "Football", "Foreign", "Fund Raiser",
		"Game/Quiz", "Garden", "Golf", "Government", "Health", "High School", "History", "Hobby",
		"Hockey", "Home", "Horror", "Information", "Instruction", "International", "Interview", "Language",
		"Legal", "Live", "Local", "Math", "Medical", "Meeting", "Military", "Miniseries",
		"Music", "Mystery", "National", "Nature", "Police", "Politics", "Premier", "Prerecorded",
		"Product", "Professional", "Public", "Racing", "Reading", "Repair", "Repeat", "Review",
		"Romance", "Science", "Series", "Service", "Shopping", "Soap Opera", "Special", "Suspense",
		"Talk", "Technical", "Tennis", "Travel", "Variety", "Video", "Weather", "Western",
		"Art", "Auto Racing", "Aviation", "Biography", "Boating", "Bowling", "Boxing", "Cartoon",
		"Children", "Classic Film", "Community", "Computers", "Country Music", "Court", "Extreme Sports", "Family",
		"Financial", "Gymnastics", "Headlines", "Horse Racing", "Hunting/Fishing/Outdoors", "Independent", "Jazz", "Magazine",
		"Motorcycle Racing", "Music/Film/Books", "News-International", "News-Local", "News-National", "News-Regional", "Olympics", "Original",
		"Performing Arts", "Pets/Animals", "Pop", "Rock & Roll", "Sci-Fi", "Self Improvement", "Sitcom", "Skating",
		"Skiing", "Soccer", "Track/Field", "True", "Volleyball", "Wrestling",
	};

	if (nGenre == 0)
		return "Not Available";
	if (nGenre < 0x20)
		return "Reserved (Basic)";
	if (nGenre <= 0xad)
		return szGenres[nGenre - 0x20];
	if (nGenre == 0xff)
		return "Null (not a category)";
	return "Reserved (Detailed)";
}

static void DecodeATSCGenre(char * szOut)
{
	int attribute_count;
	int i;

	BITS(3);
	attribute_count = BITS(5);
	lstrcat(szOut, " Genres: ");
	for (i = 0; i < attribute_count; i++)
	{
		lstrcat(szOut, ATSCGenreName(BITS(8)));
		lstrcat(szOut, " ");
	}
	lstrcat(szOut, "\r\n");
}

// ---------------------------------------------------------------------------------------
// ISDB / ARIB (STD-B10) descriptors
// ---------------------------------------------------------------------------------------

static void FormatMJDDate(int nMJD, char * szOut)
{
	int nYear, nMonth, nDay;

	ConvertDVBDate(nMJD, &nYear, &nMonth, &nDay);
	wsprintf(szOut, "%04d/%02d/%02d", nYear, nMonth, nDay);
}

static const char * ARIBAudioComponentType(int component_type)
{
	static const char * szHEAAC[] = {
		"Reserved for future",
		"HE-AAC MPEG4 audio, 1/0 mode (single mono)", "HE-AAC MPEG4 audio, 1/0 +1/0 mode (dual mono)",
		"HE-AAC MPEG4 audio, 2/0 mode (stereo)", "HE-AAC MPEG4 audio, 2/1 mode", "HE-AAC MPEG4 audio, 3/0 mode",
		"HE-AAC MPEG4 audio, 2/2 mode", "HE-AAC MPEG4 audio, 3/1 mode", "HE-AAC MPEG4 audio, 3/2 mode",
		"HE-AAC MPEG4 audio, 3/2 + LFE mode" };
	static const char * szHEAACSpecial[] = {
		"HE-AAC MPEG4 pure audio description for the visually impaired", "HE-AAC MPEG4 audio for the hard of hearing",
		"HE-AAC MPEG4 mixed audio description for the visually impaired", "HE-AAC v2 MPEG4 audio, 1/0 mode (single mono)",
		"HE-AAC v2 MPEG4 audio, 2/0 mode (stereo)", "HE-AAC v2 MPEG4 pure audio description for the visually impaired",
		"HE-AAC v2 MPEG4 audio for the hard of hearing", "HE-AAC v2 MPEG4 mixed audio description for the visually impaired" };
	static const char * szAAC[] = {
		"AAC MPEG4 audio, 1/0 mode (single mono)", "AAC MPEG4 audio, 1/0 + 1/0 mode (dual mono)",
		"AAC MPEG4 audio, 2/0 mode (stereo)", "AAC MPEG4 audio, 2/1 mode", "AAC MPEG4 audio, 3/0 mode",
		"AAC MPEG4 audio, 2/2 mode", "AAC MPEG4 audio, 3/1 mode", "AAC MPEG4 audio, 3/2 mode",
		"AAC MPEG4 audio, 3/2 + LFE mode" };
	static const char * szAACSpecial[] = {
		"AAC MPEG4 pure audio description for the visually impaired", "AAC MPEG4 audio for the hard of hearing",
		"AAC MPEG4 mixed audio description for the visually impaired" };

	if (component_type <= 9)
		return szHEAAC[component_type];
	if (component_type >= 0x40 && component_type <= 0x47)
		return szHEAACSpecial[component_type - 0x40];
	if (component_type >= 0x51 && component_type <= 0x59)
		return szAAC[component_type - 0x51];
	if (component_type >= 0x9f && component_type <= 0xa1)
		return szAACSpecial[component_type - 0x9f];
	if (component_type >= 0xaf && component_type <= 0xfe)
		return "User defined";
	return "Reserved for future use";
}

// 0xc1 digital copy control descriptor
static void DecodeARIBDigitalCopyControl(char * szOut, int descriptor_length)
{
	static char * szControl[] = { "Copy can be done without control", "Defined by the service provider", "Copy may be done once", "Copy is forbidden" };
	int digital_recording_control_data = BITS(2);
	int maximum_bitrate_flag = BITS(1);
	int component_control_flag = BITS(1);
	int copy_control_type = BITS(2);
	int APS_control_data = BITS(2);
	int nRemaining = descriptor_length - 1;
	char szRate[64];

	Append(szOut, " Control: %s Copy Control Type: %d\r\n", szControl[digital_recording_control_data], copy_control_type);
	if (copy_control_type != 0)
		Append(szOut, " APS Control Data: %d\r\n", APS_control_data);
	if (maximum_bitrate_flag && nRemaining > 0)
	{
		// 2.8.57: multiplied by 4; the field is in units of 1/4 Mbps
		sprintf(szRate, " Maximum bitrate: %.3f Mbps\r\n", BITS(8) / 4.0);
		lstrcat(szOut, szRate);
		nRemaining--;
	}
	if (component_control_flag && nRemaining > 0)
	{
		int component_control_length = BITS(8);

		nRemaining--;
		while (component_control_length >= 2 && nRemaining >= 2)
		{
			int component_tag = BITS(8);
			int control_data = BITS(2);
			int bitrate_flag = BITS(1);
			int type;
			int aps;

			BITS(1);
			type = BITS(2);
			aps = BITS(2);
			component_control_length -= 2;
			nRemaining -= 2;
			Append(szOut, " Component Tag: %d Control: %s Copy Control Type: %d\r\n", component_tag, szControl[control_data], type);
			if (type != 0)
				Append(szOut, " APS Control Data: %d\r\n", aps);
			if (bitrate_flag && component_control_length > 0)
			{
				sprintf(szRate, " Maximum bitrate: %.3f Mbps\r\n", BITS(8) / 4.0);
				lstrcat(szOut, szRate);
				component_control_length--;
				nRemaining--;
			}
		}
	}
}

// 0xc4 audio component descriptor (ISDB)
static void DecodeARIBAudioComponent(char * szOut, int descriptor_length)
{
	static char * szQuality[] = { "Reserved for future use", "Mode 1", "Mode 2", "Mode 3" };
	static char * szSampling[] = { "Reserved for future use", "16 KHz", "22.05 KHz", "24 KHz", "unknown", "32 KHz", "44.1 KHz", "48 KHz" };
	int stream_content;
	int component_type;
	int component_tag;
	int stream_type;
	int simulcast_group_tag;
	int ES_multi_lingual_flag;
	int main_component_flag;
	int quality_indicator;
	int sampling_rate;
	int l1, l2, l3;
	int nTextLength;
	char szText[256];

	BITS(4);
	stream_content = BITS(4);
	component_type = BITS(8);
	component_tag = BITS(8);
	stream_type = BITS(8);
	simulcast_group_tag = BITS(8);
	ES_multi_lingual_flag = BITS(1);
	main_component_flag = BITS(1);
	quality_indicator = BITS(2);
	sampling_rate = BITS(3);
	BITS(1);
	l1 = BITS(8); l2 = BITS(8); l3 = BITS(8);
	nTextLength = descriptor_length - 9;

	Append(szOut, " Stream Content: %d Component Tag: %d\r\n Component Type: %s\r\n", stream_content, component_tag, ARIBAudioComponentType(component_type));
	Append(szOut, " Stream Type: 0x%02x Simulcast Tag Group 0x%02x\r\n Multi Lingual Flag: %d Main Component Flag: %d\r\n",
		   stream_type, simulcast_group_tag, ES_multi_lingual_flag, main_component_flag);
	Append(szOut, " Quality Indicator: %s Sampling Rate: %s\r\n", szQuality[quality_indicator], szSampling[sampling_rate]);
	Append(szOut, " Language: %c%c%c", l1, l2, l3);
	if (ES_multi_lingual_flag)
	{
		l1 = BITS(8); l2 = BITS(8); l3 = BITS(8);
		Append(szOut, " Language 2: %c%c%c", l1, l2, l3);
		nTextLength -= 3;
	}
	lstrcat(szOut, "\r\n");
	if (nTextLength > 0)
	{
		ReadText(szText, nTextLength, sizeof(szText));
		Append(szOut, " Text: %s\r\n", szText);
	}
}

// 0xc7 data content descriptor
static void DecodeARIBDataContent(char * szOut, int descriptor_length)
{
	int data_component_id = BITS(16);
	int entry_component = BITS(8);
	int selector_length = BITS(8);
	int num_of_component_ref;
	int i;
	int l1, l2, l3;
	int text_length;
	char szText[256];

	Append(szOut, " Data Component ID: %d Entry Component: %d\r\n", data_component_id, entry_component);
	AppendHexBytes(szOut, " Selector Data: ", selector_length);
	num_of_component_ref = BITS(8);
	if (num_of_component_ref)
	{
		lstrcat(szOut, " Component References: ");
		for (i = 0; i < num_of_component_ref; i++)
			Append(szOut, "%d ", BITS(8));
		lstrcat(szOut, "\r\n");
	}
	if (descriptor_length >= 5 + selector_length + num_of_component_ref + 4)
	{
		l1 = BITS(8); l2 = BITS(8); l3 = BITS(8);
		text_length = BITS(8);
		ReadText(szText, text_length, sizeof(szText));
		Append(szOut, " Language: %c%c%c Text: %s\r\n", l1, l2, l3, szText);
	}
}

// 0xc8 video decode control descriptor
static void DecodeARIBVideoDecodeControl(char * szOut)
{
	static char * szFormat[] = { "1080p", "1080i", "720p", "480p", "480i", "240p", "120p", "Reserved" };
	int still_picture_flag = BITS(1);
	int sequence_end_code_flag = BITS(1);
	int video_encode_format = BITS(4);

	BITS(2);
	Append(szOut, " Still Picture: %d Sequence End Code: %d Video Encode: %s\r\n", still_picture_flag, sequence_end_code_flag,
		   video_encode_format < 8 ? szFormat[video_encode_format] : "For future extension");
}

// 0xcd TS information descriptor
static void DecodeARIBTSInformation(char * szOut)
{
	int remote_control_key_id = BITS(8);
	int length_of_ts_name = BITS(6);
	int transmission_type_count = BITS(2);
	char szName[80];
	int i, j;

	(void) remote_control_key_id;
	ReadText(szName, length_of_ts_name, sizeof(szName));
	Append(szOut, " TS Name: %s\r\n", szName);
	for (i = 0; i < transmission_type_count; i++)
	{
		int transmission_type_info = BITS(8);
		int num_of_service = BITS(8);

		Append(szOut, " Transmission Type Info: %d\r\n", transmission_type_info);
		for (j = 0; j < num_of_service; j++)
			Append(szOut, " Service ID: %d\r\n", BITS(16));
	}
}

// 0xce extended broadcaster descriptor
static void DecodeARIBExtendedBroadcaster(char * szOut)
{
	int broadcaster_type = BITS(4);
	int nAffiliations;
	int nBroadcasters;
	int i;

	BITS(4);
	if (broadcaster_type == 1)
	{
		Append(szOut, " Terrestrial Broadcaster ID: %d\r\n", BITS(16));
		nAffiliations = BITS(4);
		nBroadcasters = BITS(4);
		for (i = 0; i < nAffiliations; i++)
			Append(szOut, " Affiliation ID: %d\r\n", BITS(8));
	}
	else if (broadcaster_type == 2)
	{
		Append(szOut, " Terrestrial Sound Broadcaster ID: %d\r\n", BITS(16));
		nAffiliations = BITS(4);
		nBroadcasters = BITS(4);
		for (i = 0; i < nAffiliations; i++)
			Append(szOut, " Sound Broadcast Affiliation ID: %d\r\n", BITS(8));
	}
	else
		return;
	for (i = 0; i < nBroadcasters; i++)
	{
		int original_network_id = BITS(16);
		int broadcaster_id = BITS(8);
		Append(szOut, " Original Network ID: %d Broadaster ID: %d\r\n", original_network_id, broadcaster_id);
	}
}

// 0xcf logo transmission descriptor
static void DecodeARIBLogoTransmission(char * szOut, int descriptor_length)
{
	int logo_transmission_type = BITS(8);

	Append(szOut, " Logo Transmission Type: 0x%02x\r\n", logo_transmission_type);
	if (logo_transmission_type == 1)
	{
		int logo_id;
		int logo_version;

		BITS(7);
		logo_id = BITS(9);
		BITS(4);
		logo_version = BITS(12);
		Append(szOut, " Logo ID: %d Logo Version: %d Download Data ID: %d\r\n", logo_id, logo_version, BITS(16));
	}
	else if (logo_transmission_type == 2)
	{
		BITS(7);
		Append(szOut, " Logo ID: %d\r\n", BITS(9));
	}
	else if (logo_transmission_type == 3)
		AppendHexBytes(szOut, " Logo bytes: ", descriptor_length - 1);
}

// 0xd5 series descriptor
static void DecodeARIBSeries(char * szOut, int descriptor_length)
{
	int series_id = BITS(16);
	int repeat_label = BITS(4);
	int program_pattern = BITS(3);
	int expire_date_valid_flag = BITS(1);
	int expire_date = BITS(16);
	int episode_number = BITS(12);
	int last_episode_number = BITS(12);
	char szText[256];

	Append(szOut, " Series ID: %d Repeat Label: %d Program Pattern: %d\r\n", series_id, repeat_label, program_pattern);
	if (expire_date_valid_flag)
	{
		FormatMJDDate(expire_date, szText);
		Append(szOut, " Expire Date: %s\r\n", szText);
	}
	Append(szOut, " Episode Number: %d Last Episode: %d\r\n", episode_number, last_episode_number);
	if (descriptor_length > 8)
	{
		ReadText(szText, descriptor_length - 8, sizeof(szText));
		Append(szOut, " Series Name: %s\r\n", szText);
	}
}

// 0xd6 event group descriptor
static void DecodeARIBEventGroup(char * szOut, int descriptor_length)
{
	int group_type = BITS(4);
	int event_count = BITS(4);
	int nRemaining = descriptor_length - 1 - event_count * 4;
	int i;

	Append(szOut, " Group Type: %d Event Count: %d\r\n", group_type, event_count);
	for (i = 0; i < event_count; i++)
	{
		int service_id = BITS(16);
		Append(szOut, " Event: Service ID: %d Event ID: %d\r\n", service_id, BITS(16));
	}
	if (group_type == 4 || group_type == 5)
	{
		for (; nRemaining >= 8; nRemaining -= 8)
		{
			int original_network_id = BITS(16);
			int transport_stream_id = BITS(16);
			int service_id = BITS(16);
			int event_id = BITS(16);

			Append(szOut, " Group: Original Network ID: %d TS ID: %d\r\n", original_network_id, transport_stream_id);
			Append(szOut, " Group: Service ID: %d Event ID: %d\r\n", service_id, event_id);
		}
	}
	else
		AppendHexBytes(szOut, " Private Data: ", nRemaining);
}

// 0xd7 SI parameter descriptor
static void DecodeARIBSIParameter(char * szOut, int descriptor_length)
{
	int parameter_version = BITS(8);
	int update_time = BITS(16);
	int nRemaining = descriptor_length - 3;
	char szDate[32];

	FormatMJDDate(update_time, szDate);
	Append(szOut, " Parameter Version: %d Update Time: %s\r\n", parameter_version, szDate);
	while (nRemaining >= 2)
	{
		int table_id = BITS(8);
		int table_description_length = BITS(8);
		int i;

		nRemaining -= 2 + table_description_length;
		Append(szOut, " Table ID: %d Data: ", table_id);
		for (i = 0; i < table_description_length; i++)
			Append(szOut, "%02x", BITS(8));
		lstrcat(szOut, "\r\n");
	}
}

// 0xde content availability descriptor
static void DecodeARIBContentAvailability(char * szOut)
{
	static char * szRetention[] = { "No limit", "1 week", "2 days", "1 day", "12 hours", "6 hours", "3 hours", "1 hour and half" };
	int copy_restriction_mode;
	int image_constraint_token;
	int retention_mode;
	int retention_state;
	int encryption_mode;

	BITS(1);
	copy_restriction_mode = BITS(1);
	image_constraint_token = BITS(1);
	retention_mode = BITS(1);
	retention_state = BITS(3);
	encryption_mode = BITS(1);
	(void) copy_restriction_mode;
	Append(szOut, " Image Constraint Token: %d Retention Mode: %d Encryption Mode: %d\r\n", image_constraint_token, retention_mode, encryption_mode);
	Append(szOut, " Retention State: %s\r\n", szRetention[retention_state]);
}

// 0xfa terrestrial (ISDB-T) delivery system descriptor
static void DecodeARIBTerrestrialDelivery(char * szOut, int descriptor_length)
{
	static char * szGuard[] = { "1/32", "1/16", "1/8", "1/4" };
	static char * szMode[] = { "Mode 1", "Mode 2", "Mode 3", "Undefined" };
	int area_code = BITS(12);
	int guard_interval = BITS(2);
	int transmission_mode = BITS(2);
	int nRemaining = descriptor_length - 2;
	char szFrequency[64];

	Append(szOut, " Area Code: %d Guard: %s Mode: %s\r\n", area_code, szGuard[guard_interval], szMode[transmission_mode]);
	for (; nRemaining >= 2; nRemaining -= 2)
	{
		sprintf(szFrequency, " Frequency: %.3f MHz\r\n", BITS(16) / 7.0);	// units of 1/7 MHz
		lstrcat(szOut, szFrequency);
	}
}

// 0xfe system management descriptor
static void DecodeARIBSystemManagement(char * szOut, int descriptor_length)
{
	int broadcasting_flag = BITS(2);
	int broadcasting_identifier = BITS(6);
	int additional_broadcasting_identification = BITS(8);
	char * szFlag;
	char * szIdentifier;

	if (broadcasting_flag == 0)
		szFlag = "Broadcasting";
	else if (broadcasting_flag <= 2)
		szFlag = "Non Broadcasting";
	else
		szFlag = "Undefined";
	if (broadcasting_identifier == 3)
		szIdentifier = "ISDB System";
	else if (broadcasting_identifier >= 1 && broadcasting_identifier <= 6)
		szIdentifier = "Not Used";
	else
		szIdentifier = "Undefined";
	Append(szOut, " Broadcasting Flag: %s Broadcasting Identifier: %s\r\n", szFlag, szIdentifier);
	Append(szOut, " Additional Broadcasting Identification %d\r\n", additional_broadcasting_identification);
	AppendHexBytes(szOut, " Additional Identification Info: ", descriptor_length - 2);
}

// ---------------------------------------------------------------------------------------

// Decodes the descriptors added or reworked in 2.8.57. Returns TRUE when the descriptor was
// decoded into szOut, FALSE to let DecodeMPEG2Descriptor() handle it.
BOOL DecodeMPEG2Descriptor257(BYTE * pDescriptorData, char * szOut)
{
	int descriptor_tag = pDescriptorData[0];
	int descriptor_length = pDescriptorData[1];
	BOOL fDVB = (v->nNetworkPID == 0x0010 || v->nNetworkPID == -1);
	BOOL fATSC = (v->nNetworkPID == 0x1ffb);
	char szText[512];

	set_buf(BM_USER_THREAD, pDescriptorData, 0, FALSE);
	BITS(8);	// descriptor_tag
	BITS(8);	// descriptor_length

	switch(descriptor_tag)
	{
	case 0x2a:
		DecodeAVCTimingHRD(szOut);
		return TRUE;
	case 0x2b:
		DecodeMPEG2AACAudio(szOut);
		return TRUE;
	case 0x38:
		if (descriptor_length < 13)
			return FALSE;
		DecodeHEVCVideo(szOut);
		return TRUE;
	case 0x3f:
		if (descriptor_length < 1)
			return FALSE;
		return DecodeISOExtension(szOut);
	case 0x4a:
		if (v->nNetworkPID != 0x0010 || descriptor_length < 7)
			return FALSE;
		DecodeLinkage(szOut, descriptor_length);
		return TRUE;
	case 0x59:
		if (!fDVB)
			return FALSE;
		DecodeSubtitling(szOut, descriptor_length);
		return TRUE;
	case 0x6c:
		if (v->nNetworkPID != 0x0010)
			return FALSE;
		DecodeCellList(szOut, descriptor_length);
		return TRUE;
	case 0x6f:
		if (v->nNetworkPID != 0x0010)
			return FALSE;
		DecodeApplicationSignalling(szOut, descriptor_length);
		return TRUE;
	case 0x79:
		if (descriptor_length < 1)
			return FALSE;
		DecodeS2SatelliteDelivery(szOut);
		return TRUE;
	case 0x7a:
		if (descriptor_length < 1)
			return FALSE;
		DecodeEnhancedAC3(szOut, descriptor_length);
		return TRUE;
	case 0x7c:
		if (descriptor_length < 1)
			return FALSE;
		FormatMPEG4AudioProfileAndLevel(BITS(8), szText);
		Append(szOut, " %s\r\n", szText);
		return TRUE;
	case 0x7f:
		if (!fDVB || descriptor_length < 1)
			return FALSE;
		return DecodeDVBExtension(szOut, descriptor_length);
	case 0x81:
		if (!fATSC || descriptor_length < 3)
			return FALSE;
		DecodeATSCAC3Audio(szOut);
		return TRUE;
	case 0xab:
		if (!fATSC)
			return FALSE;
		DecodeATSCGenre(szOut);
		return TRUE;
	}

	if (v->nNetworkPID == 0x0010 && (descriptor_tag == 0xc3 || descriptor_tag == 0xc4))
	{
		if (descriptor_tag == 0xc4 && v->fISDB)
		{
			DecodeARIBAudioComponent(szOut, descriptor_length);
			return TRUE;
		}
		BITS(3);
		FormatPIDText(szOut, descriptor_tag == 0xc3 ? " Auxiliary PAT PID: %s\r\n" : " Auxiliary CAT PID: %s\r\n", BITS(13));
		return TRUE;
	}

	if (!v->fISDB)
		return FALSE;

	switch(descriptor_tag)
	{
	case 0xc0:	// hierarchical transmission
		{
			int quality_level;

			BITS(7);
			quality_level = BITS(1);
			BITS(3);
			wsprintf(szText, " Quality Level: %d PID %s\r\n", quality_level, v->szOutputPIDFlags);
			Append(szOut, szText, BITS(13));
		}
		return TRUE;
	case 0xc1:
		DecodeARIBDigitalCopyControl(szOut, descriptor_length);
		return TRUE;
	case 0xc7:
		DecodeARIBDataContent(szOut, descriptor_length);
		return TRUE;
	case 0xc8:
		DecodeARIBVideoDecodeControl(szOut);
		return TRUE;
	case 0xcd:
		DecodeARIBTSInformation(szOut);
		return TRUE;
	case 0xce:
		DecodeARIBExtendedBroadcaster(szOut);
		return TRUE;
	case 0xcf:
		DecodeARIBLogoTransmission(szOut, descriptor_length);
		return TRUE;
	case 0xd5:
		DecodeARIBSeries(szOut, descriptor_length);
		return TRUE;
	case 0xd6:
		DecodeARIBEventGroup(szOut, descriptor_length);
		return TRUE;
	case 0xd7:
		DecodeARIBSIParameter(szOut, descriptor_length);
		return TRUE;
	case 0xd8:	// broadcaster name
		ReadText(szText, descriptor_length, sizeof(szText));
		Append(szOut, " Broadcaster Name: %s\r\n", szText);
		return TRUE;
	case 0xde:
		DecodeARIBContentAvailability(szOut);
		return TRUE;
	case 0xfa:
		DecodeARIBTerrestrialDelivery(szOut, descriptor_length);
		return TRUE;
	case 0xfb:	// partial reception
		{
			int i;
			for (i = 0; i + 2 <= descriptor_length; i += 2)
				Append(szOut, " Service ID: %d\r\n", BITS(16));
		}
		return TRUE;
	case 0xfd:	// data component
		Append(szOut, " Data Component ID: %d\r\n", BITS(16));
		AppendHexBytes(szOut, " Additional Component Info: ", descriptor_length - 2);
		return TRUE;
	case 0xfe:
		DecodeARIBSystemManagement(szOut, descriptor_length);
		return TRUE;
	}
	return FALSE;
}

// ATSC service_type names (A/53, A/90, A/103) used by the VCT display
void FormatATSCServiceType(char * szOut, int nServiceType)
{
	static char * szTypes[] = {
		NULL, "Analog television channels", "ATSC digital television", "ATSC audio", "ATSC data only service",
		"Software Download", "Unassociated/Small Screen Service", "Parameterized Services", "ATSC NRT Service" };

	if (nServiceType >= 1 && nServiceType <= 8)
		lstrcpy(szOut, szTypes[nServiceType]);
	else
		wsprintf(szOut, "ATSC Reserved (0x%04x)", nServiceType);
}

// ATSC virtual channel number: one-part numbers are signalled with major_channel_number 0x3fx
void FormatATSCChannelNumber(char * szOut, int nMajor, int nMinor)
{
	if ((nMajor & 0x3f0) == 0x3f0)
		wsprintf(szOut, "%d", ((nMajor & 0x0f) << 10) + nMinor);
	else
		wsprintf(szOut, "%d.%d", nMajor, nMinor);
}
