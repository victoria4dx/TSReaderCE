// live_video_ce.h - live video of the selected program in place of its thumbnail (TSReader CE)
#ifndef LIVE_VIDEO_CE_H
#define LIVE_VIDEO_CE_H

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
void LiveVideo_EndLayout();
void LiveVideo_Resized();
// Keeps the thumbnails from being painted over the video
void LiveVideo_ExcludeClip(HDC hDC);
// The option has changed. Returns FALSE and tells the user if there's no player
BOOL LiveVideo_Enable(HWND hWnd, BOOL fEnable);
void LiveVideo_Close();

#endif
