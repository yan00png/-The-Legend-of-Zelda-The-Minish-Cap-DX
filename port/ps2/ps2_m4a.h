/* Glue between the m4a backend (ps2_m4a.cpp) and whoever pulls PCM: the PS2 audio thread (ps2_audio.c) or a host test. */
#ifndef PS2_M4A_H
#define PS2_M4A_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Renders `frames` stereo frames (interleaved int16) at Port_PS2_M4A_SampleRate(). Drains the game's command ring
 * first. Must only be called from ONE thread (the audio thread); never from the game thread. */
void Port_PS2_M4A_RenderS16(int16_t* out, uint32_t frames);
uint32_t Port_PS2_M4A_Dropped(void); /* commands lost to a full ring (diagnostic; expected 0) */
uint32_t Port_PS2_M4A_SampleRate(void);

#ifdef __cplusplus
}
#endif
#endif
