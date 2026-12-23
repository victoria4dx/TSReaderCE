#ifndef LITE
#include <windows.h>
#include <commctrl.h>
#include <limits.h>
#include "TSReader.h"
#include "util.h"

#include "resource.h"

// libmad
#include <mad.h>

extern PVARIABLES v;

// Variables
struct mad_stream	Stream[REAL_MAX_ES_PARSERS];
struct mad_frame	Frame[REAL_MAX_ES_PARSERS];
struct mad_synth	Synth[REAL_MAX_ES_PARSERS];
mad_timer_t			Timer[REAL_MAX_ES_PARSERS];

#define INPUT_BUFFER_SIZE	(4096)
#define MAXIMUM_INPUT		(256 * 1024)		// without enough audio in it there's no picture

BOOL MPEGAInit(int nES)
{
	// First the structures used by libmad must be initialized
	mad_stream_init(&Stream[nES]);
	mad_frame_init(&Frame[nES]);
	mad_synth_init(&Synth[nES]);
	mad_timer_reset(&Timer[nES]);

	return TRUE;
}

BOOL MPEGADeInit(int nES)
{

	mad_synth_finish(&Synth[nES]);
	mad_frame_finish(&Frame[nES]);
	mad_stream_finish(&Stream[nES]);

	return TRUE;
}

static signed short MadFixedToSshort(mad_fixed_t Fixed)
{
	// Clipping
	if(Fixed >= MAD_F_ONE)
		return(SHRT_MAX);
	if(Fixed <= -MAD_F_ONE)
		return(-SHRT_MAX);

	// Conversion
	Fixed=Fixed>>(MAD_F_FRACBITS-15);
	return((signed short)Fixed);
}

// The decoder knows better than the search for a header what the stream is
static void SetParsedMPEGAudio(const struct mad_header * pHeader, PPARSEDMPEGAUDIO pMPEG)
{
	static const int nBitRates[3][15] =
	{
		{0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448},
		{0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384},
		{0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320}
	};
	int i;

	if (pHeader->layer < MAD_LAYER_I || pHeader->layer > MAD_LAYER_III || (pHeader->flags & MAD_FLAG_LSF_EXT))
		return;
	pMPEG->layer = 4 - pHeader->layer;
	for (i = 1; i < 15; i++)
	{
		if (nBitRates[pHeader->layer - 1][i] == (int)(pHeader->bitrate / 1000))
			pMPEG->bitrate_index = i;
	}
	pMPEG->mode = 3 - pHeader->mode;
	switch (pHeader->samplerate)
	{
	case 44100:
		pMPEG->sampling_frequency = 0;
		break;
	case 48000:
		pMPEG->sampling_frequency = 1;
		break;
	case 32000:
		pMPEG->sampling_frequency = 2;
		break;
	}
}

DWORD WINAPI MPEGAudioDecoderThread(LPVOID lpv)
{
	PESPARSERINFO esparserinfo = (PESPARSERINFO)lpv;
	int nSampleCount = 0;
	int nDestWidth = 240;
	int nDestHeight = 52;
	int nInput = 0;
	BOOL fNeedData = TRUE;
	int nSampleWriteIndex = 0;
	BYTE * pThumbnail;
	signed short * pSamples;
	BYTE InputBuffer[INPUT_BUFFER_SIZE+MAD_BUFFER_GUARD];

	EnterCriticalSection(&v->esparserinfo[esparserinfo->nES].csThreadSignal);
	v->fMPEG2DecoderThreadRunning[esparserinfo->nES] = TRUE;
	LeaveCriticalSection(&v->esparserinfo[esparserinfo->nES].csThreadSignal);
	
	switch(v->nThumbnailSize)
	{
	case 1:
		nDestWidth *= 2; nDestWidth /= 3;
		break;
	case 2:
		nDestWidth *= 2;
		break;
	}

	pThumbnail = LocalAlloc(LPTR, nDestWidth * nDestHeight * 3);
	pSamples = LocalAlloc(LPTR, sizeof(signed short) * SAMPLES_REQUIRED);

	MPEGAInit(esparserinfo->nES);
	do
	{
		int i;

		if (v->fRunning == FALSE)
			break;

		if (fNeedData)
		{
			// What wasn't used goes to the start of the buffer, new data follows
			int nRemaining = 0;

			if (Stream[esparserinfo->nES].next_frame != NULL)
			{
				nRemaining = Stream[esparserinfo->nES].bufend - Stream[esparserinfo->nES].next_frame;
				if (nRemaining >= INPUT_BUFFER_SIZE)
					nRemaining = 0;			// no frame is this long
				memmove(InputBuffer, Stream[esparserinfo->nES].next_frame, nRemaining);
			}
			nInput += INPUT_BUFFER_SIZE - nRemaining;
			if (nInput > MAXIMUM_INPUT)
				break;
			if (ReadFromMPEG2ESPipe(InputBuffer + nRemaining, INPUT_BUFFER_SIZE - nRemaining, esparserinfo->nES) == 0)
				break;
			mad_stream_buffer(&Stream[esparserinfo->nES], InputBuffer, INPUT_BUFFER_SIZE);
			Stream[esparserinfo->nES].error = 0;
			fNeedData = FALSE;
		}
		if (mad_frame_decode(&Frame[esparserinfo->nES], &Stream[esparserinfo->nES]))
		{
			if (!MAD_RECOVERABLE(Stream[esparserinfo->nES].error))
				fNeedData = TRUE;			// MAD_ERROR_BUFLEN: the buffer has no complete frame any more
			continue;
		}

		mad_timer_add(&Timer[esparserinfo->nES], Frame[esparserinfo->nES].header.duration);
		mad_synth_frame(&Synth[esparserinfo->nES], &Frame[esparserinfo->nES]);

		if (++nSampleCount < 4)
			continue;

		for(i=0; i < Synth[esparserinfo->nES].pcm.length; i++)
		{
			signed short Sample;

			// Left channel
			pSamples[nSampleWriteIndex++] = Sample = MadFixedToSshort(Synth[esparserinfo->nES].pcm.samples[0][i]);

			// Right channel. If the decoded stream is monophonic then
			// the right output channel is the same as the left one.
			if(MAD_NCHANNELS(&Frame[esparserinfo->nES].header)==2)
				Sample = MadFixedToSshort(Synth[esparserinfo->nES].pcm.samples[1][i]);
			pSamples[nSampleWriteIndex++] = Sample;
			if (nSampleWriteIndex == SAMPLES_REQUIRED)
				break;
		}
		if (nSampleWriteIndex == SAMPLES_REQUIRED)
			break;
	} while (TRUE);

	if (nSampleCount && v->fRunning)
	{
		PPARSEDMPEGAUDIO pMPEG = (PPARSEDMPEGAUDIO)v->pat.pmt[v->nESParsePMTIndex[esparserinfo->nES]].es[v->nESParseESIndex[esparserinfo->nES]].pParsedData;

		if (pMPEG != NULL)
			SetParsedMPEGAudio(&Frame[esparserinfo->nES].header, pMPEG);
	}
	GenerateAudioThumbnail(pSamples, MAD_NCHANNELS(&Frame[esparserinfo->nES].header), nDestWidth, nDestHeight, pThumbnail,
		                   v->nESParsePMTIndex[esparserinfo->nES], v->nESParseESIndex[esparserinfo->nES]);

	LocalFree(pSamples);
	CloseHandle(v->hMPEGDecoderReadPipe[esparserinfo->nES]);
	CloseHandle(v->hMPEGDecoderWritePipe[esparserinfo->nES]);
	EnterCriticalSection(&v->esparserinfo[esparserinfo->nES].csThreadSignal);
	v->fESParseDecoderCompletedLibMPEG[esparserinfo->nES] = TRUE;
	v->fMPEG2DecoderThreadRunning[esparserinfo->nES] = FALSE;
	LeaveCriticalSection(&v->esparserinfo[esparserinfo->nES].csThreadSignal);
	MPEGADeInit(esparserinfo->nES);
	return 0;
}
#endif LITE
