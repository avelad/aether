/* The Helix MP3 decoder is a managed component that only exists for the device
 * build. Music's UI -- library, playlist, now-playing, ID3 and cover art -- is
 * worth looking at, and none of it needs a decoder; playback does, and there is
 * no audio here anyway. So: the API, doing nothing. */
#pragma once
#include <stdint.h>

typedef void *HMP3Decoder;

#define ERR_MP3_NONE                 0
#define ERR_MP3_INDATA_UNDERFLOW    -1
#define ERR_MP3_MAINDATA_UNDERFLOW  -2

typedef struct {
    int bitrate, nChans, samprate, bitsPerSample, outputSamps, layer, version;
} MP3FrameInfo;

static inline HMP3Decoder MP3InitDecoder(void) { return (HMP3Decoder)1; }
static inline void MP3FreeDecoder(HMP3Decoder d) { (void)d; }
static inline int MP3FindSyncWord(unsigned char *buf, int nBytes) { (void)buf; (void)nBytes; return -1; }
static inline int MP3Decode(HMP3Decoder d, unsigned char **inbuf, int *bytesLeft,
                            short *outbuf, int useSize)
{ (void)d; (void)inbuf; (void)bytesLeft; (void)outbuf; (void)useSize; return -1; }
static inline void MP3GetLastFrameInfo(HMP3Decoder d, MP3FrameInfo *fi)
{ (void)d; if (fi) { fi->bitrate = 0; fi->nChans = 2; fi->samprate = 44100;
                     fi->bitsPerSample = 16; fi->outputSamps = 0; fi->layer = 3; fi->version = 1; } }
