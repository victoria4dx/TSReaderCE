// livewall_ce.h - a window with live video of all programs (TSReader CE)
#ifndef LIVEWALL_CE_H
#define LIVEWALL_CE_H

// Parser thread: a packet of 188 bytes, after decryption
void LiveWall_Packet(int nPID, const BYTE * pPacket);
// Any thread: the PMTs are about to be freed
void LiveWall_NewMux();

// The others belong to the thread of the window
void LiveWall_Show(HWND hWnd);
void LiveWall_Stop();						// the source stops, the window stays
void LiveWall_Close();
BOOL LiveWall_DialogMessage(MSG * pMsg);

#endif
