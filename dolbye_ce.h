// dolbye_ce.h - which streams with SMPTE 302M carry Dolby E instead of PCM (TSReader CE)
#ifndef DOLBYE_CE_H
#define DOLBYE_CE_H

// Parser thread: a packet of 188 bytes, after decryption. When a stream turns out to be Dolby E, or not to be it anymore,
// the SI window gets WM_USER + 9 with the PID in lParam
void DolbyE_Packet(int nPID, const BYTE * pPacket);
// The PMTs are about to be freed
void DolbyE_NewMux();
// Any thread
BOOL DolbyE_IsStream(int nPMTIndex, int nESIndex);

#endif
