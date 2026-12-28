// remote_stream_ce.h - the selected program as a small stream for the app (TSReader CE)
//
// The player (mpv) makes H.264 and AAC out of the packets of the program that is selected in the window. In the original quality the
// packets go out as they are, as far as the device can play them: then only the rest is converted, for example Dolby E. See
// TSReader_Remote/PROTOCOL.md, section 5, for what the app gets
#ifndef REMOTE_STREAM_CE_H
#define REMOTE_STREAM_CE_H

#define MAX_REMOTE_STREAMS 2

#define STREAM_1080P 0
#define STREAM_720P 1
#define STREAM_480P 2
#define STREAM_360P 3
#define STREAM_AUDIO 4					// only sound
#define STREAM_ORIGINAL 5

// What the device can play
#define DECODER_H264 0x1				// 8 bits, 4:2:0
#define DECODER_H264_10 0x2				// up to 10 bits
#define DECODER_H264_422 0x4
#define DECODER_HEVC 0x8
#define DECODER_HEVC_10 0x10
#define DECODER_MPEG2 0x20
#define DECODER_AAC 0x40
#define DECODER_AC3 0x80
#define DECODER_EAC3 0x100
#define DECODER_MP2 0x200
#define DECODER_NONE 0x80000000			// not even what every device can play

typedef struct tagREMOTESTREAM REMOTESTREAM;

// Any thread, and none of these waits for the player. The pointer and the event are gone after RemoteStream_Close(), so nothing else may
// be called for the stream at the same time as that
REMOTESTREAM * RemoteStream_Open(int nQuality, int nAudioPID, DWORD dwDecoders);	// NULL: there are too many. nAudioPID 0: the first one. dwDecoders 0: H.264 and AAC
void RemoteStream_Set(REMOTESTREAM * p, int nQuality, int nAudioPID, DWORD dwDecoders);	// -1, 0: as it is
HANDLE RemoteStream_GetEvent(REMOTESTREAM * p);	// is set as long as there's something to get
// The next frame, *pbType is 'J' (an event of the protocol, complete JSON in UTF-8) or 'D' (whole packets). Returns its length, 0 if there's
// none. What isn't fetched in time is dropped by whole groups of pictures, so a slow connection never holds up anything
#define REMOTE_STREAM_FRAME 65536		// so much room is needed
int RemoteStream_Get(REMOTESTREAM * p, BYTE * pbType, BYTE * pBuffer);
void RemoteStream_Close(REMOTESTREAM * p);
int RemoteStream_GetCount();

// Parser thread: a packet of 188 bytes, after decryption
void RemoteStream_Packet(int nPID, const BYTE * pPacket);
// Any thread: the PMTs are about to be freed
void RemoteStream_NewMux();
// Thread of the window
void RemoteStream_Select(int nPMTIndex, int nPID);	// nPID: a video or audio PID of the program, or 0 for its first video
void RemoteStream_Stop();				// the source is about to be closed. The streams stay open and wait

#endif
