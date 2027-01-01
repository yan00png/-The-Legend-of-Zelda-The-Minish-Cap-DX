#ifndef PPU_API_H
#define PPU_API_H
#include <stdint.h>
typedef struct {
    uint8_t io[0x400];
    uint8_t vram[0x18000];
    uint16_t bgpal[256];
    uint16_t objpal[256];
    uint16_t oam[512];
    int mode;       /* VPPU mode: 1 = tiled, 2 = affine BG2 */
    int hdma;       /* 0 = none; >0 = deterministic per-line IO writer (pre-line callback) */
    uint32_t seed;  /* parameter for the callback */
    int strobe;     /* bit0 = bg2x hdma strobe, bit1 = bg2y */
} PpuState;
#define PPU_W 240
#define PPU_H 160
void ref_run(PpuState* s, uint32_t* out);
void new_run(PpuState* s, uint32_t* out);
#endif
