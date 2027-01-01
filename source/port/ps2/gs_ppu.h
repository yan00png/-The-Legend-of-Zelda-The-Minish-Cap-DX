/* GBA PPU on the PS2 Graphics Synthesizer ("PPU in hardware").
 *
 * The software PPU (port/ppu/src/mode1.c) stays the reference: every frame whose registers fall inside the subset the
 * GS reproduces EXACTLY is drawn by the GS from the GBA's own VRAM/palette/OAM data; every other frame (HDMA, windows,
 * colour effects, affine layers, mosaic...) goes through the software PPU as before. GsPpu_Classify() is the single
 * place that decides, and tests/gsppu_diff (host) checks that the GS output equals the software output pixel for pixel.
 */
#ifndef GS_PPU_H
#define GS_PPU_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Why a frame cannot (yet) be drawn by the GS. 0 = the GS path renders it exactly. */
enum {
    GSR_HDMA = 1u << 0,       /* registers rewritten per scanline by HDMA */
    GSR_AFFINE_BG = 1u << 1,  /* rotation/scaling BG2 (DISPCNT mode 1/2 with BG2 on) */
    GSR_WINDOW = 1u << 2,     /* WIN0 / WIN1 / OBJ window */
    GSR_EFFECT = 1u << 3,     /* alpha / partial-layer brightness (global brightness is supported) */
    GSR_OBJ_SEMI = 1u << 4,   /* visible semi-transparent OBJ */
    GSR_OBJ_AFFINE = 1u << 5, /* visible rotating/scaling OBJ */
    GSR_MOSAIC = 1u << 6,     /* BG or OBJ mosaic with block > 1 */
    GSR_OBJ_CLIP = 1u << 7,   /* port-side per-sprite clip (swamp sink) */
    GSR_WIDESCREEN = 1u << 8, /* port widescreen shadow tilemaps */
    GSR_OBJ_8BPP_ODD = 1u << 9 /* 8bpp OBJ whose tile data is not 64-byte aligned */
};

typedef struct {
    const uint8_t* io;     /* 0x400 bytes  : GBA I/O registers */
    const uint8_t* vram;   /* 0x18000 bytes */
    const uint8_t* bgpal;  /* 0x200 bytes  : BG palette (BGR555) */
    const uint8_t* objpal; /* 0x200 bytes  : OBJ palette */
    const uint8_t* oam;    /* 0x400 bytes */
    int hdma_active;       /* port_hdma_has_active_channels() */
} GsPpuInputs;

uint32_t GsPpu_Classify(const GsPpuInputs* in);

/* ---- GS memory map and packet sink (provided by the platform) ----
 * All addresses are byte addresses inside the GS's 4 MB local memory. Render targets must be 8 KB aligned, textures
 * 256 B aligned (we align everything to 8 KB). */
/* Sizes are in whole 8 KB GS pages, because the GS stores a surface page by page (a 256-wide CT16 picture of 160 rows spans
 * 4 x 3 pages of 64x64 pixels, not 80 KB): a smaller allocation would overlap its neighbour on real hardware.
 *   page size in pixels: CT32 64x32 | CT16 64x64 | T8 128x64 | T4 128x128 */
#define GSPPU_T_BYTES      (4 * 3 * 8192)     /* PSMCT16 256x160 target: the picture (stride 256)            : 4 x 3 pages  */
#define GSPPU_O_BYTES      (4 * 5 * 8192)     /* PSMCT32 256x160: OBJ layer (colour + priority code) / staging : 4 x 5 pages  */
#define GSPPU_ATLAS4_BYTES (2 * 7 * 8192)     /* PSMT4  256x816 : every 4bpp tile of the 96 KB VRAM            : 2 x 7 pages  */
#define GSPPU_ATLAS8_BYTES (2 * 7 * 8192)     /* PSMT8  256x416 : every 8bpp tile of the 96 KB VRAM            : 2 x 7 pages  */
#define GSPPU_CLUT_BYTES   (34 * 1024)        /* 16+16 4bpp banks + BG8 + OBJ8, 1 KB slots (a CT32 16x16 image is 4 blocks)  */

typedef struct {
    uint32_t t_addr, o_addr, atlas4_addr, atlas8_addr, clut_addr;
} GsPpuLayout;

/* Receives complete GIF packets (qwc 128-bit quadwords) and must have handed them to the GS before returning
 * (PS2: DMA channel 2 + wait; host test: the software GS model). */
typedef void (*GsPpuSubmitFn)(const uint64_t* qwords, uint32_t qwc);

/* Validates the layout (8 KB aligned, inside 4 MB, no two surfaces overlapping, sized with the GSPPU_*_BYTES above).
 * Returns 0: GS path fully usable. 1: only the picture target and staging buffer are valid, so GsPpu_UploadSoftwareFrame /
 * GsPpu_ClearTarget work but GsPpu_RenderFrame always declines. -1: unusable (no picture target). */
int GsPpu_Init(const GsPpuLayout* layout, GsPpuSubmitFn submit);

/* Draws the frame described by `in` into the target T. Only call when GsPpu_Classify(in) == 0. Returns 0 if the frame
 * was drawn, nonzero if it could not be (too many sprite tiles...): the caller must then use the software PPU. */
int GsPpu_RenderFrame(const GsPpuInputs* in);

/* Copies a finished 240x160 ABGR8888 software frame into T (quantised to 5 bits per channel, like the GBA). */
void GsPpu_UploadSoftwareFrame(const uint32_t* abgr);

/* Fills the target T with black (boot / error screens). */
void GsPpu_ClearTarget(void);

/* Forget everything cached in GS memory (call after the GS memory may have been overwritten, e.g. a video mode switch). */
void GsPpu_Invalidate(void);

#ifdef __cplusplus
}
#endif
#endif
