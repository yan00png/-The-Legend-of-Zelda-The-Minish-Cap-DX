#ifndef PS2_AUDIO_H
#define PS2_AUDIO_H

#include <stdint.h>

/* Like the 3DS port, mix below the hardware output rate. audsrv supports an
 * exact 2:1 conversion on the IOP at 24 kHz; 48 kHz remains the fallback.
 * One block is one SPU2 feed (10.667 ms), independent of video frame time. */
#define PS2_AUDIO_RATE 24000
#define PS2_AUDIO_FALLBACK_RATE 48000
#define PS2_AUDIO_MAX_CHUNK_FRAMES 512
#define PS2_AUDIO_QUEUE_FEEDS 4

typedef struct {
    int state; /* 0 = off, 1 = streaming, negative = failing initialization stage */
    uint32_t sampleRate, buffers, renderLastUs, renderMaxUs, deadlineMisses;
    uint32_t errors, shortWrites;
} Ps2AudioStats;

/* Loads libsd+audsrv, configures the stream and starts the mixer thread. Returns 0 on success; on any failure the
 * game keeps running silently (the m4a backend stays uninitialised, so the game's sound calls are ignored). */
int Port_PS2_AudioInit(void);
void Port_PS2_AudioGetStats(Ps2AudioStats* stats);
void Port_PS2_AudioSetVolume(int pct); /* 0..100, applied to the mixed output (menu) */
void Port_PS2_AudioSetMono(int on);

#endif
