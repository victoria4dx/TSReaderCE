// viewers_257.h - user data, start code and Nielsen code viewers ported from TSReader 2.8.57
#ifndef VIEWERS_257_H
#define VIEWERS_257_H

#define VIDEO_CODEC_MPEG2 0
#define VIDEO_CODEC_H264 1
#define VIDEO_CODEC_H265 2

// View, User Data... and Video Start Codes...: the first video stream of the selected program
void VideoData_Show(HWND hWnd, BOOL fStartCodes);
// The stream to collect, -1 for none, and a complete PES packet of it. Parser thread
int VideoData_PID();
void VideoData_ES(const BYTE * pES, int nLength);

// The Nielsen decoder: AudioSDKDecoderSample.exe of the Nielsen SDK in the folder of TSReader
BOOL Nielsen_Available();
BOOL Nielsen_Active();
void Nielsen_Toggle(HWND hWnd, int nPMTIndex, int nESIndex);	// nESIndex -1: the first AC-3 stream of the program
void Nielsen_Stop();
// Called on the parser thread for every 188 byte packet
void Nielsen_Packet(int nPID, const BYTE * pPacket);

// Another mux: the PIDs mean something else now
void Viewers_NewMux();

typedef struct _tagNielsenCodes
{
	struct
	{
		SYSTEMTIME stSeen;					// UTC, wYear 0: never
		int nProgramSID, nFinalSID;			// 0: none
	} row[4];								// N2 channel 0 and 1, N6 channel 0 and 1
} NIELSENCODES, *PNIELSENCODES;

// Reads a result of the decoder. nRow is the index into NIELSENCODES.row
BOOL Nielsen_ParseFile(const char * szFile, int nRow, PNIELSENCODES pCodes);

#endif
