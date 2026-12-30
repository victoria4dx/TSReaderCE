// still_ce.h - thumbnails of video the built-in decoders can't handle (TSReader CE)
#ifndef STILL_CE_H
#define STILL_CE_H

#define STILL_H264		0
#define STILL_H265		1
#define STILL_MPEG2		2
#define STILL_MPEG4		3

// mpv is there
BOOL Still_Available();
// Thread of a thumbnail: decodes a picture (RGB, to be released with LocalFree) from what the parser writes into the pipe, from now on.
// fHDR: HLG or PQ, fLengths: the length is in front of each packet. Returns NULL if there's no picture or the parser has moved on
BYTE * Still_Decode(int nES, int nPID, HANDLE hPipe, int nFormat, BOOL fHDR, BOOL fLengths, int * pnWidth, int * pnHeight);
// After a decoder that uses MMX, above all one that has crashed
void Still_ResetFPU();
// Makes the picture the thumbnail, and saves it if that's wanted
void Still_Show(int nES, int nPMTIndex, int nESIndex, BYTE * pImage, int nWidth, int nHeight);
// The end of a thread: tells the parser and closes the pipe
void Still_Finish(int nES, int nPID, HANDLE hReadPipe, HANDLE hWritePipe);
// Parser thread: there is video for a picture, it only takes some time
#ifdef LITE
#define Still_Busy(nES) FALSE
#else LITE
BOOL Still_Busy(int nES);
#endif LITE

// The same without the parser, for the belt scan: the video is collected in one thread and decoded in another one
typedef struct _tagStillDecode STILLDECODE;
STILLDECODE * Still_Open(int nFormat);		// NULL: no memory
void Still_AddVideo(STILLDECODE * s, const BYTE * pData, int nLength);	// elementary stream
void Still_TakeAny(STILLDECODE * s);		// there's no I picture, start with the next one
BOOL Still_HasEnough(STILLDECODE * s);
// RGB with the shape of the video, to be released with LocalFree
BYTE * Still_DecodeSmall(STILLDECODE * s, int nMaxWidth, int nMaxHeight, volatile BOOL * pfAbandon, int * pnWidth, int * pnHeight);
void Still_Free(STILLDECODE * s);

// Does the first picture after the sequence header need others? Streams with "intra refresh" have no I pictures at all
BOOL Still_StartsWithoutIntra(int nFormat, const BYTE * pPacket, int nLength);

#endif
