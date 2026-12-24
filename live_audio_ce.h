// live_audio_ce.h - sound for the live video: Dolby E and pairs of channels that belong together (TSReader CE)
#ifndef LIVE_AUDIO_CE_H
#define LIVE_AUDIO_CE_H

#define MAX_LIVE_PAIRS 4

// What a PES packet with SMPTE 302M carries
#define LIVEAUDIO_UNKNOWN 0				// not SMPTE 302M, or cut off
#define LIVEAUDIO_PCM 1					// or a Dolby E frame that doesn't start in this packet
#define LIVEAUDIO_DOLBY_E 2
int LiveAudio_Probe302M(const BYTE * pPayload, int nLength, int * pnChannels, int * pnConfiguration);

// Programs of a Dolby E configuration: their number, and the first channel and number of channels of each
int LiveAudio_DolbyEPrograms(int nConfiguration);
BOOL LiveAudio_DolbyEProgram(int nConfiguration, int nProgram, int * pnFirst, int * pnCount);

// Decodes up to four MPEG layer II pairs and puts them together, sample by sample as their time stamps say. The result is
// SMPTE 302M in packets of a transport stream
typedef struct tagLIVEMIXER LIVEMIXER;
typedef BOOL (* LIVEMIXER_OUTPUT)(void * pContext, const BYTE * pPacket);
LIVEMIXER * LiveMixer_Create(int nPairs, int nOutputPID, LIVEMIXER_OUTPUT Output, void * pContext);
BOOL LiveMixer_Packet(LIVEMIXER * m, int nPair, const BYTE * pPacket);	// FALSE when the output returned FALSE
BOOL LiveMixer_Unsupported(LIVEMIXER * m);	// not MPEG layer II with 48 kHz
void LiveMixer_Free(LIVEMIXER * m);

#endif
