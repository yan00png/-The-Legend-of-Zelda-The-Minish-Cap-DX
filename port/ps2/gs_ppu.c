/* See gs_ppu.h. */
#include <stdint.h>
#include <string.h>

#include "gs_ppu.h"
#include <cpu/mode1.h>

/* defined in port/ppu/src/mode1.c, not declared in a header */
extern int virtuappu_mode1_obj_clip_enable;

#define GS_W 240
#define GS_H 160

static uint16_t Rd16(const uint8_t* p, unsigned off) {
    return (uint16_t)(p[off] | (p[off + 1] << 8));
}

/* Whole-screen brightness is a palette transform, including the backdrop.
 * Preserve GBA 5-bit rounding exactly; partial-layer fades and alpha still
 * use the software reference. No approximation with GS alpha blending. */
static int GlobalFadeKey(const GsPpuInputs* in) {
    const unsigned bldcnt = Rd16(in->io, MODE1_IO_BLDCNT);
    const unsigned effect = (bldcnt >> 6) & 3u;
    unsigned level;
    if (effect == 0) return 0;
    if (effect == 1 || (bldcnt & 0x3fu) != 0x3fu) return -1;
    level = Rd16(in->io, MODE1_IO_BLDY) & 31u;
    if (level > 16) level = 16;
    return level ? (int)((effect << 5) | level) : 0;
}

static uint16_t FadeColor(uint16_t color, int key) {
    unsigned r = color & 31u, g = (color >> 5) & 31u, b = (color >> 10) & 31u;
    const unsigned level = (unsigned)key & 31u;
    if (key == 0) return color;
    if ((key >> 5) == 2) {
        r += ((31u - r) * level) >> 4;
        g += ((31u - g) * level) >> 4;
        b += ((31u - b) * level) >> 4;
    } else {
        r -= (r * level) >> 4;
        g -= (g * level) >> 4;
        b -= (b * level) >> 4;
    }
    return (uint16_t)(r | (g << 5) | (b << 10));
}

static const uint8_t kObjW[3][4] = { { 8, 16, 32, 64 }, { 16, 32, 32, 64 }, { 8, 8, 16, 32 } };
static const uint8_t kObjH[3][4] = { { 8, 16, 32, 64 }, { 8, 8, 16, 32 }, { 16, 32, 32, 64 } };

typedef struct {
    int x, y, w, h;      /* on-screen rectangle (x/y may be negative), bounds incl. double-size */
    int tw, th;          /* sprite size in pixels (without double-size) */
    int affine, bpp8, prio, pal, mode, mosaic, hflip, vflip;
    unsigned tile;
} ObjInfo;

/* Decodes one OAM entry exactly like virtuappu_mode1_render_obj_line. Returns 0 if the entry draws nothing at all. */
static int ObjDecode(const uint8_t* oam, int i, ObjInfo* o) {
    uint16_t a0 = Rd16(oam, (unsigned)i * 8u), a1 = Rd16(oam, (unsigned)i * 8u + 2u), a2 = Rd16(oam, (unsigned)i * 8u + 4u);
    int affine = (a0 >> 8) & 1, dbl = affine && ((a0 >> 9) & 1);
    unsigned shape = (a0 >> 14) & 3u, size = (a1 >> 14) & 3u;
    int bw, bh, ox, oy;
    if (!affine && ((a0 >> 9) & 1)) return 0; /* hidden */
    if (shape >= 3) return 0;
    o->tw = kObjW[shape][size];
    o->th = kObjH[shape][size];
    bw = o->tw * (dbl ? 2 : 1);
    bh = o->th * (dbl ? 2 : 1);
    oy = a0 & 0xFF;
    if (oy >= GS_H) oy -= 256;
    ox = a1 & 0x1FF;
    if (ox >= GS_W) ox -= 512;
    if (ox + bw <= 0 || ox >= GS_W) return 0;
    if (oy + bh <= 0 || oy >= GS_H) return 0;
    o->x = ox; o->y = oy; o->w = bw; o->h = bh;
    o->affine = affine;
    o->bpp8 = (a0 >> 13) & 1;
    o->prio = (a2 >> 10) & 3;
    o->pal = (a2 >> 12) & 0xF;
    o->mode = (a0 >> 10) & 3;
    o->mosaic = (a0 >> 12) & 1;
    o->hflip = !affine && ((a1 >> 12) & 1);
    o->vflip = !affine && ((a1 >> 13) & 1);
    o->tile = a2 & 0x3FFu;
    return 1;
}

uint32_t GsPpu_Classify(const GsPpuInputs* in) {
    uint32_t r = 0;
    const uint16_t dispcnt = Rd16(in->io, MODE1_IO_DISPCNT);
    const int affine = ((dispcnt & 7) == 1) || ((dispcnt & 7) == 2); /* RenderAndPresent: modes 1,2 -> VPPU mode 2 */
    const uint16_t mosaic = Rd16(in->io, MODE1_IO_MOSAIC);
    int b, i;

    if (dispcnt & MODE1_DISP_FORCED_BLANK) return 0; /* plain white frame, nothing else is read */

    if (in->hdma_active) r |= GSR_HDMA;
    if (affine && (dispcnt & MODE1_DISP_BG2_ON)) r |= GSR_AFFINE_BG;
    if (dispcnt & (MODE1_DISP_WIN0_ON | MODE1_DISP_WIN1_ON | MODE1_DISP_OBJWIN_ON)) r |= GSR_WINDOW;
    if (GlobalFadeKey(in) < 0) r |= GSR_EFFECT;

    for (b = 0; b < 4; b++) {
        uint16_t bgcnt;
        if (!(dispcnt & (MODE1_DISP_BG0_ON << b))) continue;
        if (affine && b >= 2) continue; /* BG2 handled above, BG3 is never drawn in affine mode */
        bgcnt = Rd16(in->io, (unsigned)(MODE1_IO_BG0CNT + b * 2));
        if (((bgcnt >> 6) & 1) && ((mosaic & 0xFF) != 0)) r |= GSR_MOSAIC;
        if (virtuappu_mode1_ws_shadow[b] != NULL) r |= GSR_WIDESCREEN;
    }

    if (dispcnt & MODE1_DISP_OBJ_ON) {
        if (virtuappu_mode1_obj_clip_enable) r |= GSR_OBJ_CLIP;
        for (i = 0; i < MODE1_GBA_OAM_COUNT; i++) {
            ObjInfo o;
            if (!ObjDecode(in->oam, i, &o)) continue;
            if (o.mode == 1) r |= GSR_OBJ_SEMI;
            if (o.affine) r |= GSR_OBJ_AFFINE;
            if (o.mosaic && (mosaic & 0xFF00) != 0) r |= GSR_MOSAIC;
            if (o.bpp8 && (o.tile & 1u)) r |= GSR_OBJ_8BPP_ODD;
        }
    }
    return r;
}

/* ============================================================================================================
 * GS renderer
 *
 * Per frame:  A) walk the tilemaps / OAM and collect tile draws (validating each referenced tile against the atlas the
 *                GS holds: the atlas IS the dirty-tracking shadow, so only tiles that really change are re-sent);
 *             B) emit GIF packets: dirty CLUTs, dirty atlas bands, state, backdrop clear, OBJ layer, then the
 *                painter's order of software mode1_fast_line: for p = 3..0 { BG b = 3..0 with priority p; OBJ of priority p }.
 *
 * Why this equals the software PPU: the target T is PSMCT16 (the GBA's own 5 bits per channel, and the GS stores
 * colour>>3 in 16-bit buffers), tiles are 1:1 8x8 textured sprites, texel 0 of every (sub)palette is transparent via the
 * CLUT alpha + alpha test, and the OBJ layer is resolved OBJ-vs-OBJ by OAM order in its own buffer (alpha = priority
 * code) before it is merged by priority with an alpha-EQUAL test.
 * ============================================================================================================ */

/* ---- GS register addresses / PRIM / helpers ---- */
enum {
    R_PRIM = 0x00, R_RGBAQ = 0x01, R_UV = 0x03, R_XYZ2 = 0x05, R_TEX0_2 = 0x07, R_CLAMP_2 = 0x09, R_TEX1_2 = 0x15,
    R_XYOFFSET_2 = 0x19, R_PRMODECONT = 0x1A, R_TEXFLUSH = 0x3F, R_SCISSOR_2 = 0x41, R_TEST_2 = 0x48, R_FRAME_2 = 0x4D,
    R_ZBUF_2 = 0x4F, R_BITBLTBUF = 0x50, R_TRXPOS = 0x51, R_TRXREG = 0x52, R_TRXDIR = 0x53
};
#define PRIM_SPRITE_FLAT 0x206u /* sprite, context 2 */
#define PRIM_SPRITE_TEX 0x316u  /* sprite | TME | FST (UV) | context 2 */
#define PSM_CT32 0x00u
#define PSM_CT16 0x02u
#define PSM_T8 0x13u
#define PSM_T4 0x14u
#define ATLAS_W 256
#define ATLAS_COLS 31
#define ATLAS_ORG 8 /* first tile at pixel (8,8): keeps flipped-tile UVs (u0 - 0.25) positive */
#define TILES4 (0x18000 / 32)
#define TILES8 (0x18000 / 64)
#define ATLAS4_H 816
#define ATLAS8_H 416
#define MAX_BG_TILES 704
#define MAX_OBJ_TILES 2048
#define GIF_QW 16384

#define GIF_TAG(nloop, eop, pre, prim, flg, nreg)                                                                    \
    ((uint64_t)(nloop) | ((uint64_t)(eop) << 15) | ((uint64_t)(pre) << 46) | ((uint64_t)(prim) << 47) |               \
     ((uint64_t)(flg) << 58) | ((uint64_t)(nreg) << 60))

typedef struct {
    int16_t x, y;   /* screen position of the tile's top-left pixel */
    uint16_t u, v;  /* atlas pixel origin of the tile */
    uint8_t flip;   /* bit0 = horizontal, bit1 = vertical */
    uint8_t key;    /* BG: palette bank (4bpp) / 0 ; OBJ: texture key (bank, or 16 = 8bpp) */
    uint8_t prio;   /* OBJ priority */
    uint8_t pad;
} TileDraw;

static GsPpuLayout sL;
static GsPpuSubmitFn sSubmit;
static int sReady, sHwOk;

static uint64_t sGif[GIF_QW * 2] __attribute__((aligned(64)));
static uint32_t sGifQw;

static uint8_t sAtlas4[(ATLAS_W / 2) * ATLAS4_H] __attribute__((aligned(64)));
static uint8_t sAtlas8[ATLAS_W * ATLAS8_H] __attribute__((aligned(64)));
static uint8_t sBlank4[TILES4], sBlank8[TILES8];
static uint16_t sEpoch4[TILES4], sEpoch8[TILES8];
static uint16_t sEpoch;
/* Keep separate dirty bands: an animated BG tile and a distant OBJ tile
 * must not upload all the unchanged texture rows between them. */
static uint8_t sDirty4[ATLAS4_H / 16], sDirty8[ATLAS8_H / 16];

static uint8_t sPalShadow[0x400] __attribute__((aligned(4)));
static uint64_t sClutDirty; /* bit per CLUT slot: 0..15 BG4 banks, 16..31 OBJ4 banks, 32 BG8, 33 OBJ8 */
static int sFadeKey;

static TileDraw sBgTiles[4][MAX_BG_TILES];
static unsigned sBgBankCnt[4][17]; /* tiles per palette bank, layout of sBgTiles[b] = sorted by bank */
static unsigned sBgBankBeg[4][17];
static TileDraw sObjTiles[MAX_OBJ_TILES];
static unsigned sObjCount;

/* ---------------- packet output ---------------- */

static void GifFlush(void) {
    if (sGifQw) {
        sSubmit(sGif, sGifQw);
        sGifQw = 0;
    }
}

static uint64_t* GifReserve(uint32_t qw) {
    uint64_t* p;
    if (sGifQw + qw > GIF_QW) GifFlush();
    p = &sGif[(size_t)sGifQw * 2];
    sGifQw += qw;
    return p;
}

typedef struct {
    uint64_t d[16][2];
    unsigned n;
} AdBuf;

static void AdAdd(AdBuf* a, unsigned reg, uint64_t data) {
    a->d[a->n][0] = data;
    a->d[a->n][1] = reg;
    a->n++;
}

static void AdSend(AdBuf* a) {
    unsigned i;
    uint64_t* p;
    if (!a->n) return;
    p = GifReserve(1 + a->n);
    p[0] = GIF_TAG(a->n, 1, 0, 0, 0, 1);
    p[1] = 0xE; /* A+D */
    for (i = 0; i < a->n; i++) {
        p[2 + 2 * i] = a->d[i][0];
        p[3 + 2 * i] = a->d[i][1];
    }
    a->n = 0;
}

static uint64_t Tex0(uint32_t tbp, uint32_t tbw, uint32_t psm, uint32_t tw, uint32_t th, uint32_t tcc, uint32_t tfx,
                     uint32_t cbp, uint32_t cpsm, uint32_t cld) {
    return (uint64_t)(tbp & 0x3FFF) | ((uint64_t)(tbw & 0x3F) << 14) | ((uint64_t)(psm & 0x3F) << 20) |
           ((uint64_t)(tw & 0xF) << 26) | ((uint64_t)(th & 0xF) << 30) | ((uint64_t)(tcc & 1) << 34) |
           ((uint64_t)(tfx & 3) << 35) | ((uint64_t)(cbp & 0x3FFF) << 37) | ((uint64_t)(cpsm & 0xF) << 51) |
           ((uint64_t)(cld & 7) << 61);
}

static uint64_t TestReg(unsigned ate, unsigned atst, unsigned aref) {
    return (uint64_t)(ate & 1) | ((uint64_t)(atst & 7) << 1) | ((uint64_t)(aref & 0xFF) << 4) | (1ull << 16) /* ZTE */ |
           (1ull << 17) /* ZTST = ALWAYS */;
}

static uint64_t FrameReg(uint32_t addr, uint32_t psm) {
    return (uint64_t)((addr >> 13) & 0x1FF) | ((uint64_t)4 << 16) /* FBW = 256 px */ | ((uint64_t)psm << 24);
}

static uint64_t XyzReg(int x, int y) {
    return (uint64_t)(((x + 2048) * 16) & 0xFFFF) | ((uint64_t)(((y + 2048) * 16) & 0xFFFF) << 16);
}

static uint64_t UvReg(int u16, int v16) { /* 1/16 texel units */
    return (uint64_t)(u16 & 0x3FFF) | ((uint64_t)(v16 & 0x3FFF) << 16);
}

static uint64_t RgbaReg(unsigned r, unsigned g, unsigned b, unsigned a) {
    return (uint64_t)r | ((uint64_t)g << 8) | ((uint64_t)b << 16) | ((uint64_t)a << 24) | ((uint64_t)0x3F800000u << 32);
}

static void EmitImage(uint32_t dbp_bytes, uint32_t dbw, uint32_t dpsm, uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                      const void* data, uint32_t bytes) {
    AdBuf a;
    uint64_t* p;
    uint32_t qw = bytes / 16u;
    a.n = 0;
    AdAdd(&a, R_BITBLTBUF, (uint64_t)((dbp_bytes / 256u) & 0x3FFF) << 32 | (uint64_t)dbw << 48 | (uint64_t)dpsm << 56);
    AdAdd(&a, R_TRXPOS, (uint64_t)x << 32 | (uint64_t)y << 48);
    AdAdd(&a, R_TRXREG, (uint64_t)w | (uint64_t)h << 32);
    AdAdd(&a, R_TRXDIR, 0);
    AdSend(&a);
    p = GifReserve(1 + qw);
    p[0] = GIF_TAG(qw, 1, 0, 0, 2, 0);
    p[1] = 0;
    memcpy(p + 2, data, bytes);
}

static void EmitSetup(AdBuf* a) {
    AdAdd(a, R_PRMODECONT, 1);
    AdAdd(a, R_ZBUF_2, (uint64_t)1 << 24 | (uint64_t)1 << 32); /* Z24, ZMSK = 1: never written */
    AdAdd(a, R_XYOFFSET_2, (uint64_t)(2048 * 16) | (uint64_t)(2048 * 16) << 32);
    AdAdd(a, R_SCISSOR_2, 0ull | (uint64_t)(GS_W - 1) << 16 | 0ull << 32 | (uint64_t)(GS_H - 1) << 48);
    AdAdd(a, R_TEX1_2, 1); /* LCM = 1, MMAG = MMIN = nearest */
    AdAdd(a, R_CLAMP_2, 1 | 1 << 2); /* clamp S and T */
    AdSend(a);
}

static void EmitFlatRect(AdBuf* a, int x0, int y0, int x1, int y1, unsigned r, unsigned g, unsigned b, unsigned al) {
    AdAdd(a, R_PRIM, PRIM_SPRITE_FLAT);
    AdAdd(a, R_RGBAQ, RgbaReg(r, g, b, al));
    AdAdd(a, R_XYZ2, XyzReg(x0, y0));
    AdAdd(a, R_XYZ2, XyzReg(x1, y1));
    AdSend(a);
}

/* 1:1 textured rectangle from the texture currently in TEX0_2 (texel (x,y) -> pixel (x,y)) */
static void EmitCopyRect(AdBuf* a, int x0, int y0, int x1, int y1) {
    AdAdd(a, R_PRIM, PRIM_SPRITE_TEX);
    AdAdd(a, R_RGBAQ, RgbaReg(0x80, 0x80, 0x80, 0x80));
    AdAdd(a, R_UV, UvReg(x0 * 16 + 4, y0 * 16 + 4));
    AdAdd(a, R_XYZ2, XyzReg(x0, y0));
    AdAdd(a, R_UV, UvReg(x1 * 16 + 4, y1 * 16 + 4));
    AdAdd(a, R_XYZ2, XyzReg(x1, y1));
    AdSend(a);
}

/* A run of 8x8 tile sprites sharing one texture/CLUT state: 2 quadwords each (UV,XYZ,UV,XYZ). The 1/4-texel bias keeps
 * the sampled texel right whether the GS samples at the pixel centre or the pixel corner, and survives interpolation
 * rounding; flipping swaps the UV end points (flipped tiles run u0+7.75 -> u0-0.25). */
static void EmitTiles(const TileDraw* t, unsigned n) {
    while (n) {
        unsigned chunk = n > 4000u ? 4000u : n, i;
        uint64_t* p = GifReserve(1 + chunk * 2);
        p[0] = GIF_TAG(chunk, 1, 1, PRIM_SPRITE_TEX, 1, 4);
        p[1] = 0x5353; /* UV XYZ2 UV XYZ2 */
        p += 2;
        for (i = 0; i < chunk; i++, t++, p += 4) {
            int u1 = t->u * 16 + 4, u2 = t->u * 16 + 132, v1 = t->v * 16 + 4, v2 = t->v * 16 + 132;
            if (t->flip & 1) { u1 = t->u * 16 + 124; u2 = t->u * 16 - 4; }
            if (t->flip & 2) { v1 = t->v * 16 + 124; v2 = t->v * 16 - 4; }
            p[0] = UvReg(u1, v1);
            p[1] = XyzReg(t->x, t->y);
            p[2] = UvReg(u2, v2);
            p[3] = XyzReg(t->x + 8, t->y + 8);
        }
        n -= chunk;
    }
}

/* ---------------- atlas (tile data) ---------------- */

static void MarkDirty(uint8_t* bands, int row) {
    bands[row / 16] = 1; /* tiles start on an 8-row boundary, never cross a band */
}

/* Merge adjacent dirty bands to retain efficient bulk transfers on room loads. */
static void UploadDirtyBands(uint8_t* bands, unsigned count, const uint8_t* pixels,
                             unsigned rowBytes, uint32_t address, uint32_t psm) {
    unsigned first = 0;
    while (first < count) {
        unsigned end;
        if (!bands[first]) { first++; continue; }
        end = first;
        do { bands[end++] = 0; } while (end < count && bands[end]);
        EmitImage(address, 4, psm, 0, first * 16, ATLAS_W, (end - first) * 16,
                  pixels + first * 16 * rowBytes, (end - first) * 16 * rowBytes);
        first = end;
    }
}

/* Brings 4bpp tile `id` of the 96 KB VRAM up to date in the atlas; returns 1 if it is blank (all texel 0). */
static int Touch4(const uint8_t* vram, unsigned id) {
    if (sEpoch4[id] != sEpoch) {
        const uint32_t* src = (const uint32_t*)(vram + (size_t)id * 32u);
        unsigned col = id % ATLAS_COLS, row = ATLAS_ORG + (id / ATLAS_COLS) * 8u;
        uint32_t* dst = (uint32_t*)(sAtlas4 + (size_t)row * (ATLAS_W / 2) + (ATLAS_ORG / 2) + col * 4u);
        uint32_t acc = 0;
        int changed = 0, r;
        for (r = 0; r < 8; r++) {
            uint32_t s = src[r];
            if (dst[r * (ATLAS_W / 8)] != s) {
                dst[r * (ATLAS_W / 8)] = s;
                changed = 1;
            }
            acc |= s;
        }
        sEpoch4[id] = sEpoch;
        if (changed) {
            sBlank4[id] = acc == 0;
            MarkDirty(sDirty4, (int)row);
        }
    }
    return sBlank4[id];
}

static int Touch8(const uint8_t* vram, unsigned id) {
    if (sEpoch8[id] != sEpoch) {
        const uint32_t* src = (const uint32_t*)(vram + (size_t)id * 64u);
        unsigned col = id % ATLAS_COLS, row = ATLAS_ORG + (id / ATLAS_COLS) * 8u;
        uint32_t* dst = (uint32_t*)(sAtlas8 + (size_t)row * ATLAS_W + ATLAS_ORG + col * 8u);
        uint32_t acc = 0;
        int changed = 0, r;
        for (r = 0; r < 8; r++) {
            uint32_t s0 = src[r * 2], s1 = src[r * 2 + 1];
            if (dst[r * (ATLAS_W / 4)] != s0 || dst[r * (ATLAS_W / 4) + 1] != s1) {
                dst[r * (ATLAS_W / 4)] = s0;
                dst[r * (ATLAS_W / 4) + 1] = s1;
                changed = 1;
            }
            acc |= s0 | s1;
        }
        sEpoch8[id] = sEpoch;
        if (changed) {
            sBlank8[id] = acc == 0;
            MarkDirty(sDirty8, (int)row);
        }
    }
    return sBlank8[id];
}

/* ---------------- CLUTs ---------------- */

enum { SLOT_BG4 = 0, SLOT_OBJ4 = 16, SLOT_BG8 = 32, SLOT_OBJ8 = 33 };

/* RGB part of a CLUT entry (GS CT32 byte order R,G,B,A as a little-endian word); alpha is added by the caller */
static uint32_t ClutRgb(const uint8_t* pal, unsigned idx) {
    uint16_t c = FadeColor((uint16_t)(pal[idx * 2] | (pal[idx * 2 + 1] << 8)), sFadeKey);
    return (uint32_t)(c & 31u) << 3 | (uint32_t)((c >> 5) & 31u) << 11 | (uint32_t)((c >> 10) & 31u) << 19;
}

static void UploadClut(const GsPpuInputs* in, unsigned slot) {
    uint32_t img[256];
    unsigned i;
    uint32_t addr = sL.clut_addr + slot * 1024u;
    if (slot < 32u) { /* 16-entry sub-palette: 8x2 CT32 image, entry i at word i; entry 0 transparent */
        const uint8_t* pal = (slot < 16u ? in->bgpal : in->objpal) + (slot & 15u) * 32u;
        for (i = 0; i < 16; i++) img[i] = ClutRgb(pal, i) | (i ? 0x80000000u : 0u); /* texel 0 = transparent (A=0), others A=0x80 */
        EmitImage(addr, 1, PSM_CT32, 0, 0, 8, 2, img, 64);
    } else { /* 256 entries: 16x16 CT32 image with bits 3 and 4 of the index swapped (CSM1 storage order) */
        const uint8_t* pal = slot == 32u ? in->bgpal : in->objpal;
        for (i = 0; i < 256; i++) {
            unsigned pos = (i & 0xE7u) | ((i & 8u) << 1) | ((i & 16u) >> 1);
            img[pos] = ClutRgb(pal, i) | (i ? 0x80000000u : 0u);
        }
        EmitImage(addr, 1, PSM_CT32, 0, 0, 16, 16, img, 1024);
    }
}

/* ---------------- frame collection ---------------- */

static uint32_t Ld32(const void* p) { /* source data may not be 4-byte aligned (palette arrays are u16) */
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

static int Differs(const uint8_t* a, const uint8_t* b, unsigned n) {
    unsigned i;
    for (i = 0; i < n; i += 4)
        if (Ld32(a + i) != Ld32(b + i)) return 1;
    return 0;
}

static TileDraw sTmp[MAX_BG_TILES];

/* Collects the visible tiles of text BG `b` (blank tiles dropped), sorted by palette bank. */
static void CollectBg(const GsPpuInputs* in, int b, uint64_t* usedClut) {
    const uint8_t* io = in->io;
    const uint8_t* vram = in->vram;
    uint16_t bgcnt = Rd16(io, (unsigned)(MODE1_IO_BG0CNT + b * 2));
    unsigned char_base = ((bgcnt >> 2) & 3u) * 0x4000u;
    int bpp8 = (bgcnt >> 7) & 1;
    unsigned screen_base = ((bgcnt >> 8) & 0x1Fu) * 0x800u;
    unsigned size = (bgcnt >> 14) & 3u;
    int wt = (size & 1u) ? 64 : 32, ht = (size & 2u) ? 64 : 32;
    int hofs = Rd16(io, (unsigned)(MODE1_IO_BG0HOFS + b * 4)) & 0x1FF;
    int vofs = Rd16(io, (unsigned)(MODE1_IO_BG0VOFS + b * 4)) & 0x1FF;
    int sx = hofs & 7, sy = vofs & 7, c0 = hofs >> 3, r0 = vofs >> 3;
    int ncols = sx ? 31 : 30, nrows = sy ? 21 : 20;
    unsigned n = 0, k, cnt[17];
    int i, j;

    memset(cnt, 0, sizeof(cnt));
    for (j = 0; j < nrows; j++) {
        int row = (r0 + j) & (ht - 1);
        unsigned local_row = (unsigned)(row & 31), sby = (unsigned)(row >> 5);
        for (i = 0; i < ncols; i++) {
            int col = (c0 + i) & (wt - 1);
            unsigned sbi = (unsigned)(col >> 5) + sby * (unsigned)(wt / 32);
            unsigned map_addr = screen_base + sbi * 0x800u + (local_row * 32u + (unsigned)(col & 31)) * 2u;
            unsigned e = (unsigned)(vram[map_addr] | (vram[map_addr + 1u] << 8));
            unsigned tn = e & 0x3FFu, id;
            TileDraw* t;
            if (bpp8) {
                id = char_base / 64u + tn;
                if (id >= TILES8 || Touch8(vram, id)) continue;
            } else {
                id = char_base / 32u + tn;
                if (id >= TILES4 || Touch4(vram, id)) continue;
            }
            t = &sTmp[n++];
            t->x = (int16_t)(i * 8 - sx);
            t->y = (int16_t)(j * 8 - sy);
            t->u = (uint16_t)(ATLAS_ORG + (id % ATLAS_COLS) * 8u);
            t->v = (uint16_t)(ATLAS_ORG + (id / ATLAS_COLS) * 8u);
            t->flip = (uint8_t)(((e >> 10) & 1u) | (((e >> 11) & 1u) << 1));
            t->key = bpp8 ? 0 : (uint8_t)(e >> 12);
            t->prio = 0;
            cnt[t->key]++;
        }
    }
    /* counting sort by bank (stable) */
    {
        unsigned beg = 0;
        for (k = 0; k < 16; k++) {
            sBgBankBeg[b][k] = beg;
            sBgBankCnt[b][k] = cnt[k];
            beg += cnt[k];
            cnt[k] = sBgBankBeg[b][k];
            if (cnt[k] != sBgBankBeg[b][k] + 0 || sBgBankCnt[b][k]) {
                if (sBgBankCnt[b][k]) *usedClut |= 1ull << ((bpp8 ? SLOT_BG8 : SLOT_BG4 + k));
            }
        }
        for (k = 0; k < n; k++) sBgTiles[b][cnt[sTmp[k].key]++] = sTmp[k];
    }
}

static int sObjBBox[4][4]; /* per priority: x0,y0,x1,y1 (exclusive end), x0 > x1 when empty */

/* Collects the OBJ tiles in OAM order 127..0 (so a later, lower-index sprite is drawn over an earlier one). Returns
 * nonzero when there are more tiles than the GS path is sized for. */
static int CollectObj(const GsPpuInputs* in, int obj1d, uint64_t* usedClut) {
    const uint8_t* vram = in->vram;
    int i, p;
    sObjCount = 0;
    for (p = 0; p < 4; p++) {
        sObjBBox[p][0] = GS_W; sObjBBox[p][1] = GS_H; sObjBBox[p][2] = 0; sObjBBox[p][3] = 0;
    }
    for (i = MODE1_GBA_OAM_COUNT - 1; i >= 0; i--) {
        ObjInfo o;
        int tiles_w, tiles_h, tx, ty;
        if (!ObjDecode(in->oam, i, &o)) continue;
        if (o.mode == 2) continue; /* OBJ-window sprite: invisible (the OBJ window itself is a GSR_WINDOW frame) */
        tiles_w = o.tw / 8;
        tiles_h = o.th / 8;
        for (ty = 0; ty < tiles_h; ty++) {
            for (tx = 0; tx < tiles_w; tx++) {
                unsigned tile_index, id;
                int px = o.x + (o.hflip ? o.tw - 8 - 8 * tx : 8 * tx);
                int py = o.y + (o.vflip ? o.th - 8 - 8 * ty : 8 * ty);
                TileDraw* t;
                if (px + 8 <= 0 || px >= GS_W || py + 8 <= 0 || py >= GS_H) continue;
                if (obj1d)
                    tile_index = o.bpp8 ? o.tile + (unsigned)(ty * tiles_w + tx) * 2u : o.tile + (unsigned)(ty * tiles_w + tx);
                else
                    tile_index = o.bpp8 ? o.tile + (unsigned)ty * 32u + (unsigned)tx * 2u : o.tile + (unsigned)ty * 32u + (unsigned)tx;
                tile_index &= 0xFFFFu;
                if (o.bpp8) {
                    id = 1024u + tile_index / 2u; /* 0x10000 + tile_index*32 bytes, 64-byte aligned (checked by GsPpu_Classify) */
                    if (id >= TILES8 || Touch8(vram, id)) continue;
                } else {
                    id = 2048u + tile_index; /* 0x10000 / 32 */
                    if (id >= TILES4 || Touch4(vram, id)) continue;
                }
                if (sObjCount >= MAX_OBJ_TILES) return 1;
                t = &sObjTiles[sObjCount++];
                t->x = (int16_t)px;
                t->y = (int16_t)py;
                t->u = (uint16_t)(ATLAS_ORG + (id % ATLAS_COLS) * 8u);
                t->v = (uint16_t)(ATLAS_ORG + (id / ATLAS_COLS) * 8u);
                t->flip = (uint8_t)((o.hflip ? 1 : 0) | (o.vflip ? 2 : 0));
                t->key = o.bpp8 ? 16 : (uint8_t)o.pal;
                t->prio = (uint8_t)o.prio;
                *usedClut |= 1ull << (o.bpp8 ? SLOT_OBJ8 : SLOT_OBJ4 + o.pal);
                {
                    int* bb = sObjBBox[o.prio];
                    int x0 = px < 0 ? 0 : px, y0 = py < 0 ? 0 : py, x1 = px + 8 > GS_W ? GS_W : px + 8,
                        y1 = py + 8 > GS_H ? GS_H : py + 8;
                    if (x0 < bb[0]) bb[0] = x0;
                    if (y0 < bb[1]) bb[1] = y0;
                    if (x1 > bb[2]) bb[2] = x1;
                    if (y1 > bb[3]) bb[3] = y1;
                }
            }
        }
    }
    return 0;
}

/* ---------------- frame emission ---------------- */

static uint64_t BgTex0(int bpp8, unsigned bank) {
    uint32_t clut = (sL.clut_addr + (bpp8 ? SLOT_BG8 : SLOT_BG4 + bank) * 1024u) / 256u;
    return bpp8 ? Tex0(sL.atlas8_addr / 256u, 4, PSM_T8, 8, 9, 1, 0, clut, PSM_CT32, 1)
                : Tex0(sL.atlas4_addr / 256u, 4, PSM_T4, 8, 10, 1, 0, clut, PSM_CT32, 1);
}

static uint64_t ObjTex0(unsigned key) {
    uint32_t clut = (sL.clut_addr + (key == 16u ? SLOT_OBJ8 : SLOT_OBJ4 + key) * 1024u) / 256u;
    return key == 16u ? Tex0(sL.atlas8_addr / 256u, 4, PSM_T8, 8, 9, 1, 0, clut, PSM_CT32, 1)
                      : Tex0(sL.atlas4_addr / 256u, 4, PSM_T4, 8, 10, 1, 0, clut, PSM_CT32, 1);
}

static void EmitBgLayer(AdBuf* a, int b, int bpp8) {
    unsigned k;
    AdAdd(a, R_TEST_2, TestReg(1, 6, 0)); /* alpha > 0 passes: CLUT alpha 0 = texel 0 = transparent */
    AdAdd(a, R_RGBAQ, RgbaReg(0x80, 0x80, 0x80, 0x80));
    AdSend(a);
    for (k = 0; k < 16; k++) {
        if (!sBgBankCnt[b][k]) continue;
        AdAdd(a, R_TEX0_2, BgTex0(bpp8, k));
        AdSend(a);
        EmitTiles(&sBgTiles[b][sBgBankBeg[b][k]], sBgBankCnt[b][k]);
    }
}

int GsPpu_RenderFrame(const GsPpuInputs* in) {
    const uint16_t dispcnt = Rd16(in->io, MODE1_IO_DISPCNT);
    const int affine = ((dispcnt & 7) == 1) || ((dispcnt & 7) == 2);
    const int obj1d = (dispcnt & MODE1_DISP_OBJ_1D) != 0;
    const int fadeKey = GlobalFadeKey(in);
    const uint16_t bd = FadeColor(Rd16(in->bgpal, 0), fadeKey < 0 ? 0 : fadeKey);
    const unsigned br = (bd & 31u) << 3, bgc = ((bd >> 5) & 31u) << 3, bb = ((bd >> 10) & 31u) << 3;
    int bgOn[4], bgBpp8[4], bgPri[4], b, p;
    uint64_t usedClut = 0;
    AdBuf a;

    if (!sReady || !sHwOk) return 1;
    a.n = 0;

    if (dispcnt & MODE1_DISP_FORCED_BLANK) { /* white (31,31,31) */
        EmitSetup(&a);
        AdAdd(&a, R_FRAME_2, FrameReg(sL.t_addr, PSM_CT16));
        AdAdd(&a, R_TEST_2, TestReg(0, 1, 0));
        AdSend(&a);
        EmitFlatRect(&a, 0, 0, GS_W, GS_H, 0xF8, 0xF8, 0xF8, 0x80);
        AdAdd(&a, R_TEXFLUSH, 0);
        AdSend(&a);
        GifFlush();
        return 0;
    }

    if (fadeKey < 0) return 1;
    if (sFadeKey != fadeKey) {
        sFadeKey = fadeKey;
        sClutDirty = (1ull << 34) - 1;
    }

    if (++sEpoch == 0) { /* 16-bit epoch wrapped: forget which tiles were validated */
        memset(sEpoch4, 0, sizeof(sEpoch4));
        memset(sEpoch8, 0, sizeof(sEpoch8));
        sEpoch = 1;
    }

    /* A) collect */
    for (b = 0; b < 4; b++) {
        uint16_t bgcnt = Rd16(in->io, (unsigned)(MODE1_IO_BG0CNT + b * 2));
        bgOn[b] = (dispcnt & (MODE1_DISP_BG0_ON << b)) != 0 && !(affine && b >= 2);
        bgBpp8[b] = (bgcnt >> 7) & 1;
        bgPri[b] = bgcnt & 3;
        if (bgOn[b]) CollectBg(in, b, &usedClut);
        else memset(sBgBankCnt[b], 0, sizeof(sBgBankCnt[b]));
    }
    sObjCount = 0;
    for (p = 0; p < 4; p++) { sObjBBox[p][0] = GS_W; sObjBBox[p][1] = GS_H; sObjBBox[p][2] = 0; sObjBBox[p][3] = 0; }
    if ((dispcnt & MODE1_DISP_OBJ_ON) && CollectObj(in, obj1d, &usedClut)) return 1; /* too many sprite tiles */

    /* palette changes -> CLUT slots whose GS copy is stale */
    if (Differs(in->bgpal, sPalShadow, 0x200)) {
        memcpy(sPalShadow, in->bgpal, 0x200);
        sClutDirty |= 0xFFFFull | (1ull << SLOT_BG8);
    }
    if (Differs(in->objpal, sPalShadow + 0x200, 0x200)) {
        memcpy(sPalShadow + 0x200, in->objpal, 0x200);
        sClutDirty |= 0xFFFF0000ull | (1ull << SLOT_OBJ8);
    }

    /* B) emit: uploads first (CLUTs + atlas bands), then drawing */
    for (b = 0; b < 34; b++) {
        if (((usedClut >> b) & 1u) && ((sClutDirty >> b) & 1u)) {
            UploadClut(in, (unsigned)b);
            sClutDirty &= ~(1ull << b);
        }
    }
    UploadDirtyBands(sDirty4, sizeof(sDirty4), sAtlas4, ATLAS_W / 2, sL.atlas4_addr, PSM_T4);
    UploadDirtyBands(sDirty8, sizeof(sDirty8), sAtlas8, ATLAS_W, sL.atlas8_addr, PSM_T8);

    EmitSetup(&a);
    AdAdd(&a, R_FRAME_2, FrameReg(sL.t_addr, PSM_CT16));
    AdAdd(&a, R_TEST_2, TestReg(0, 1, 0));
    AdSend(&a);
    EmitFlatRect(&a, 0, 0, GS_W, GS_H, br, bgc, bb, 0x80); /* backdrop */

    if (sObjCount) { /* OBJ layer: colour + priority code (alpha), OBJ-vs-OBJ decided by draw order */
        unsigned i = 0;
        AdAdd(&a, R_FRAME_2, FrameReg(sL.o_addr, PSM_CT32));
        AdAdd(&a, R_TEST_2, TestReg(0, 1, 0));
        AdSend(&a);
        EmitFlatRect(&a, 0, 0, GS_W, GS_H, 0, 0, 0, 0);
        AdAdd(&a, R_TEST_2, TestReg(1, 6, 0));
        AdSend(&a);
        while (i < sObjCount) {
            unsigned j = i + 1;
            while (j < sObjCount && sObjTiles[j].key == sObjTiles[i].key && sObjTiles[j].prio == sObjTiles[i].prio) j++;
            AdAdd(&a, R_TEX0_2, ObjTex0(sObjTiles[i].key));
            AdAdd(&a, R_RGBAQ, RgbaReg(0x80, 0x80, 0x80, 0x10u * (sObjTiles[i].prio + 1u)));
            AdSend(&a);
            EmitTiles(&sObjTiles[i], j - i);
            i = j;
        }
        AdAdd(&a, R_TEXFLUSH, 0);
        AdAdd(&a, R_FRAME_2, FrameReg(sL.t_addr, PSM_CT16));
        AdSend(&a);
    }

    for (p = 3; p >= 0; p--) { /* painter's order, as in mode1_fast_line */
        for (b = 3; b >= 0; b--)
            if (bgOn[b] && bgPri[b] == p) EmitBgLayer(&a, b, bgBpp8[b]);
        if (sObjBBox[p][2] > sObjBBox[p][0]) {
            AdAdd(&a, R_TEX0_2, Tex0(sL.o_addr / 256u, 4, PSM_CT32, 8, 8, 1, 1 /* DECAL */, 0, 0, 0));
            AdAdd(&a, R_TEST_2, TestReg(1, 4, 0x10u * (unsigned)(p + 1))); /* only OBJ pixels of this priority */
            AdSend(&a);
            EmitCopyRect(&a, sObjBBox[p][0], sObjBBox[p][1], sObjBBox[p][2], sObjBBox[p][3]);
        }
    }
    AdAdd(&a, R_TEXFLUSH, 0);
    AdSend(&a);
    GifFlush();
    return 0;
}

void GsPpu_UploadSoftwareFrame(const uint32_t* abgr) {
    AdBuf a;
    if (!sReady) return;
    a.n = 0;
    EmitImage(sL.o_addr, 4, PSM_CT32, 0, 0, GS_W, GS_H, abgr, GS_W * GS_H * 4);
    EmitSetup(&a);
    AdAdd(&a, R_FRAME_2, FrameReg(sL.t_addr, PSM_CT16));
    AdAdd(&a, R_TEST_2, TestReg(0, 1, 0));
    AdAdd(&a, R_TEX0_2, Tex0(sL.o_addr / 256u, 4, PSM_CT32, 8, 8, 0, 1 /* DECAL */, 0, 0, 0));
    AdSend(&a);
    EmitCopyRect(&a, 0, 0, GS_W, GS_H);
    AdAdd(&a, R_TEXFLUSH, 0);
    AdSend(&a);
    GifFlush();
}

void GsPpu_ClearTarget(void) {
    AdBuf a;
    if (!sReady) return;
    a.n = 0;
    EmitSetup(&a);
    AdAdd(&a, R_FRAME_2, FrameReg(sL.t_addr, PSM_CT16));
    AdAdd(&a, R_TEST_2, TestReg(0, 1, 0));
    AdSend(&a);
    EmitFlatRect(&a, 0, 0, GS_W, GS_H, 0, 0, 0, 0x80);
    AdAdd(&a, R_TEXFLUSH, 0);
    AdSend(&a);
    GifFlush();
}

void GsPpu_Invalidate(void) {
    memset(sAtlas4, 0, sizeof(sAtlas4));
    memset(sAtlas8, 0, sizeof(sAtlas8));
    memset(sBlank4, 1, sizeof(sBlank4));
    memset(sBlank8, 1, sizeof(sBlank8));
    memset(sEpoch4, 0, sizeof(sEpoch4));
    memset(sEpoch8, 0, sizeof(sEpoch8));
    sEpoch = 0;
    memset(sDirty4, 0, sizeof(sDirty4));
    memset(sDirty8, 0, sizeof(sDirty8));
    memset(sPalShadow, 0, sizeof(sPalShadow));
    sClutDirty = (1ull << 34) - 1;
    sFadeKey = -1;
}

static int RegionOk(uint32_t a, uint32_t n) {
    return a != 0xFFFFFFFFu && (a & 8191u) == 0 && a + n <= 4u * 1024u * 1024u;
}

static int Overlap(uint32_t a, uint32_t an, uint32_t b, uint32_t bn) {
    return a < b + bn && b < a + an;
}

int GsPpu_Init(const GsPpuLayout* layout, GsPpuSubmitFn submit) {
    struct { uint32_t a, n; } r[5];
    int i, j;
    sReady = sHwOk = 0;
    if (!layout || !submit) return -1;
    sL = *layout;
    sSubmit = submit;
    sGifQw = 0;
    r[0].a = sL.t_addr;       r[0].n = GSPPU_T_BYTES;
    r[1].a = sL.o_addr;       r[1].n = GSPPU_O_BYTES;
    r[2].a = sL.atlas4_addr;  r[2].n = GSPPU_ATLAS4_BYTES;
    r[3].a = sL.atlas8_addr;  r[3].n = GSPPU_ATLAS8_BYTES;
    r[4].a = sL.clut_addr;    r[4].n = GSPPU_CLUT_BYTES;
    if (!RegionOk(r[0].a, r[0].n) || !RegionOk(r[1].a, r[1].n) || Overlap(r[0].a, r[0].n, r[1].a, r[1].n)) return -1;
    sHwOk = 1;
    for (i = 2; i < 5; i++) {
        if (!RegionOk(r[i].a, r[i].n)) sHwOk = 0;
        for (j = 0; j < i && sHwOk; j++)
            if (Overlap(r[i].a, r[i].n, r[j].a, r[j].n)) sHwOk = 0;
    }
    GsPpu_Invalidate();
    sReady = 1;
    return sHwOk ? 0 : 1;
}
