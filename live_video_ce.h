// live_video_ce.h - live video in place of thumbnails (TSReader CE)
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

#endif
