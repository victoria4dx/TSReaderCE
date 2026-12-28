// live_video_ce.h - live video in place of thumbnails (TSReader CE)
#ifndef LIVE_VIDEO_CE_H
#define LIVE_VIDEO_CE_H

#include "live_audio_ce.h"

// Parser thread: a packet of 188 bytes, after decryption
void LiveVideo_Packet(int nPID, const BYTE * pPacket);
// Any thread: the PMTs are about to be freed
void LiveVideo_NewMux();

// The others belong to the thread of the window.
// nPID: a video or audio PID of the program, or 0 for its first video
void LiveVideo_Select(int nPMTIndex, int nPID);
// UpdateVideoPix() tells where the thumbnails are
void LiveVideo_BeginLayout();
void LiveVideo_Thumbnail(int nPMTIndex, int nESIndex, const RECT * prc, char * szLabel);
// x, y: the next free place in the area of the thumbnails, nRowHeight: of the thumbnails in the row at y
void LiveVideo_EndLayout(int x, int y, int nRowHeight, BOOL fOutOfRoom);
void LiveVideo_Resized();
// Keeps the thumbnails from being painted over the video
void LiveVideo_ExcludeClip(HDC hDC);
// The program of the live video at a position in the SI window, -1 if there's none
int LiveVideo_FindAt(int x, int y);
// Menu for the sound at a position on the screen, with the items of hMore at the end. Returns one of these, or 0
int LiveVideo_Menu(HWND hWnd, int nPMTIndex, int x, int y, HMENU hMore);
// An option has changed. Returns FALSE and tells the user if there's no player
BOOL LiveVideo_Enable(HWND hWnd, BOOL fEnable);
void LiveVideo_Close();

/////////////////////////////////////////////////////////////////////////////
// What remote_stream_ce.c uses as well. Any thread. Those with an index into the PMT need v->csThumbnails, as a new version
// of the PMT frees the descriptors

#define MAX_ES_DESCRIPTORS 200

typedef struct tagLIVESTREAM
{
	int nPID;							// 0: none
	int nStreamType;					// as the player needs it
	int nDescriptorsLength;
	BYTE bDescriptors[MAX_ES_DESCRIPTORS];
} LIVESTREAM;

typedef struct tagLIVESOUND
{
	int nStreams;						// 0: no sound. More than one: pairs that are put together
	LIVESTREAM stream[MAX_LIVE_PAIRS];
	BOOL f302M;
	char szFilter[128];					// of the player, which channels to take
} LIVESOUND;

// Looks at a stream with SMPTE 302M: is it Dolby E?
typedef struct tagSOUNDPROBE
{
	int nPID;							// 0: free
	BOOL fCollect, fInPES;
	int nLength;
	BYTE bPES[16384];
	int nWithoutFrame;
	int nKind, nChannels, nConfiguration;	// LIVEAUDIO_UNKNOWN: not known yet
	DWORD dwCreated, dwLast;
	BOOL fWanted;
} SOUNDPROBE;

BOOL LiveVideo_IsVideoType(int nStreamType);
BOOL LiveVideo_IsAudio(int nPMTIndex, int nESIndex);
BOOL LiveVideo_Is302M(int nPMTIndex, int nESIndex);
void LiveVideo_CopyStream(LIVESTREAM * pStream, int nPMTIndex, int nESIndex);
void LiveVideo_GetLanguage(char * szLanguage, int nPMTIndex, int nESIndex);	// needs 8 bytes, empty if there's none
void LiveVideo_ProbePacket(SOUNDPROBE * pProbe, const BYTE * pPacket);
void LiveVideo_SetSound302M(LIVESOUND * pSound, int nKind, int nConfiguration, int nProgram);
// A PAT and a PMT as packets, at most 8. pVideo or pSound may be NULL. Returns the number of packets
int LiveVideo_MakeTables(BYTE * pOutput, int nPMTPID, const LIVESTREAM * pVideo, const LIVESTREAM * pSound, int * pnPATContinuity, int * pnPMTContinuity);

#endif
