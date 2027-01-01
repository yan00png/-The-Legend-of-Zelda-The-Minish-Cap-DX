/* PS2 (EE) platform backend for Project Picori (zeldaret/tmc native port).
 * Video (picture lives in GS memory: drawn by the GS PPU or uploaded from the software PPU, then scaled to the screen),
 * pad -> GBA REG_KEYINPUT, memory card, timing.  Audio: ps2_audio.c / ps2_m4a.cpp. */
#ifndef PORT_PS2_H
#define PORT_PS2_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define PS2_GBA_W 240
#define PS2_GBA_H 160

/* GBA REG_KEYINPUT bits (active-low: 0 = pressed). */
#define PS2_KEY_A      0x0001
#define PS2_KEY_B      0x0002
#define PS2_KEY_SELECT 0x0004
#define PS2_KEY_START  0x0008
#define PS2_KEY_RIGHT  0x0010
#define PS2_KEY_LEFT   0x0020
#define PS2_KEY_UP     0x0040
#define PS2_KEY_DOWN   0x0080
#define PS2_KEY_R      0x0100
#define PS2_KEY_L      0x0200

int      Port_PS2_Init(void);                    /* GS + DMA + IOP modules + memory card + pad; 0 = ok */
/* Shows the 240x160 picture held in GS memory (vsynced: this is the frame pacing). `sw` is the software PPU's finished
 * frame (ABGR8888) when that is where the picture came from, NULL when the GS PPU drew it; `swChanged` != 0 means `sw` is
 * new since the last call and must be uploaded. `hud` = text for the performance overlay (NULL = none). */
void     Port_PS2_Present(const uint32_t *sw, int swChanged, const char *hud);
void     Port_PS2_SubmitGif(const uint64_t *qwords, uint32_t qwc); /* GsPpuSubmitFn: GIF packets -> GS (DMA, blocking) */
int      Port_PS2_GsPpuEnabled(void);            /* 1 = draw eligible frames with the GS PPU (L3+R3 toggles at run time) */
int      Port_PS2_GsToggled(void);               /* 1 once per L3+R3 chord */
uint16_t Port_PS2_PadPoll(void);                 /* value to store in REG_KEYINPUT (0x03FF = idle) */
int      Port_PS2_HudToggled(void);              /* 1 once per L3 press (alone): toggles the performance HUD. R3 alone: scale mode */

int      Port_PS2_McReady(void);                 /* 1 if mc0:/TMC/ exists and a test file could be written there */
void     Port_PS2_SetSaveWarning(int on);        /* red marker (top-right) while saves cannot be persisted */
uint32_t Port_PS2_NowUs(void);                   /* monotonic microseconds (wraps; use differences) */

#ifdef __cplusplus
}
#endif
#endif
