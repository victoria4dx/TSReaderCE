// epg_257.h - Media Highway 2 EPG, XMLTV export and XMLTV feed ported from TSReader 2.8.57
#ifndef EPG_257_H
#define EPG_257_H

#define MHW2_PID_CHANNELS 0x231			// also the themes
#define MHW2_PID_TITLES 0x234
#define MHW2_PID_SUMMARIES 0x236

// For XML: converted and escaped. Free it with LocalFree
char * EPG_TextToXML(char * szText, int nCharSet, BOOL fUTF8);
void EPG_GetRating(PEITEVENT pEvent, char * szRating, int nSize);

void MHW2_Reset();
void MHW2_Parse(BYTE * pData, int nLength);
char * MHW2_GetCategory(int nCategory);

#define XMLTV_FLAG_UTC 0x01
#define XMLTV_FLAG_SCRIPT 0x02
#define XMLTV_FLAG_REMAP 0x04
#define XMLTV_FLAG_CHANNELS_FIRST 0x08	// -X+ switch
#define XMLTV_FLAG_NO_SIGNAL_INFO 0x08	// EXPORT XMLTV-n
#define XMLTV_FLAG_COMMAND 0x10
#define XMLTV_FLAG_TIME_OFFSET 0x20
BOOL XMLTV_Export(HWND hWnd, HANDLE hFile, BOOL fQuiet);
void XMLTV_ExportDialog(HWND hWnd);
void CS__ExportXMLTV(int nFlags, char * szParameters);	// szParameters NULL: over the connection
void CS__XMLTV(char * szParameters);

// The DVB-C or DVB-T muxes of the NIT as a list for the source modules. FALSE if there aren't any
BOOL NIT_ExportList(HWND hWnd);

#endif
