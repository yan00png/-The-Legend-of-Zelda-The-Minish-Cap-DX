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
uint16_t Port_PS2_PadPoll(void);                 /* value to store in REG_KEYINPUT (0x03FF = idle) */
int      Port_PS2_HudToggled(void);              /* 1 once per L3 press (alone): toggles the performance HUD. R3 alone: scale mode */

int      Port_PS2_McReady(void);                 /* 1 if mc0:/TMC/ exists and a test file could be written there */
void     Port_PS2_SetSaveWarning(int on);        /* red marker (top-right) while saves cannot be persisted */
uint32_t Port_PS2_NowUs(void);                   /* monotonic microseconds (wraps; use differences) */

/* ---- menu support (ps2_menu.c) ---- */
int      Port_PS2_MenuRequested(void);                 /* 1 once per Start+Select chord (not together with A+B) */
uint16_t Port_PS2_PadRaw(void);                        /* libpad bits, 1 = pressed (PAD_* from libpad.h) */
void     Port_PS2_SetOverlay(void (*f)(void));         /* drawn over the picture on every Present */
void     Port_PS2_UiRect(int x, int y, int w, int h, uint32_t rgb, int a); /* virtual 320x224, a = 128 opaque */
void     Port_PS2_ApplyVideo(int mode, int aspect, int size, int fx, int color); /* mode 0 160p, 1 480i, 2 480p, 3 1080i */
void     Port_PS2_Redraw(void);                        /* menu: draw the frozen picture again (+ overlay, + vsync) */
const char *Port_PS2_HudText(void);
uint8_t *Port_PS2_PadMap(void);                        /* GBA A, B, L, R -> PS2 button index */
int      Port_PS2_PadChoices(void);
const char *Port_PS2_PadChoiceName(int i);
void     Port_PS2_SetBaseDir(const char *dir);
const char *Port_PS2_CfgPath(void);

#ifdef __cplusplus
}
#endif
#endif
