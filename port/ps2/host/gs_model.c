#include "gs_model.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VRAM_SIZE (4u * 1024u * 1024u)
static uint8_t sVram[VRAM_SIZE];

double GsModel_SampleBias = 0.5;
unsigned long GsModel_Quadwords, GsModel_Prims, GsModel_Pixels, GsModel_Anomalies;

typedef struct {
    uint64_t frame, zbuf, xyoffset, scissor, test, tex0, tex1, clamp;
    uint32_t clut[256]; /* decoded CLUT entries by logical texel index, loaded at TEX0 writes with CLD=1 */
} Ctx;

static Ctx sCtx[2];
static uint64_t sPrim, sRgbaq, sUv, sBitblt, sTrxpos, sTrxreg;
static struct { int x, y; uint32_t u, v; uint32_t rgba; } sVq[2];
static int sVqN;
static int sTrxActive;
static uint32_t sTrxX, sTrxY, sTrxLeft;

static void Anomaly(const char* what, unsigned long a, unsigned long b) {
    if (GsModel_Anomalies < 20) fprintf(stderr, "[gsmodel] ANOMALY: %s (0x%lx 0x%lx)\n", what, a, b);
    GsModel_Anomalies++;
}

void GsModel_Reset(void) {
    memset(sVram, 0xCD, sizeof(sVram)); /* garbage, so reading never-written memory is visible */
    memset(sCtx, 0, sizeof(sCtx));
    sPrim = sRgbaq = sUv = sBitblt = sTrxpos = sTrxreg = 0;
    sVqN = 0;
    sTrxActive = 0;
    GsModel_Quadwords = GsModel_Prims = GsModel_Pixels = GsModel_Anomalies = 0;
}

/* PSMCT32 uses the GS's real page/block/column swizzle: it matters because the CLUT images (8x2 / 16x16 pixels at buffer
 * width 1) must occupy a compact 64 B / 1 KB, which is what lets the renderer pack 34 CLUTs into 1 KB slots. The 16-bit and
 * 8/4-bit formats are modelled linearly (their buffers are big, page aligned, and always read with the geometry they were
 * written with). */
static const uint8_t kBlkT32[4][8] = { { 0, 1, 4, 5, 16, 17, 20, 21 }, { 2, 3, 6, 7, 18, 19, 22, 23 }, { 8, 9, 12, 13, 24, 25, 28, 29 }, { 10, 11, 14, 15, 26, 27, 30, 31 } };
static const uint8_t kColT32[8][8] = { { 0, 1, 4, 5, 8, 9, 12, 13 }, { 2, 3, 6, 7, 10, 11, 14, 15 }, { 16, 17, 20, 21, 24, 25, 28, 29 }, { 18, 19, 22, 23, 26, 27, 30, 31 },
                                       { 32, 33, 36, 37, 40, 41, 44, 45 }, { 34, 35, 38, 39, 42, 43, 46, 47 }, { 48, 49, 52, 53, 56, 57, 60, 61 }, { 50, 51, 54, 55, 58, 59, 62, 63 } };
static uint32_t Ct32Addr(uint32_t base, uint32_t fbw, uint32_t x, uint32_t y) {
    uint32_t page = (y / 32u) * fbw + x / 64u;
    uint32_t word = page * 2048u + kBlkT32[(y / 8u) & 3u][(x / 8u) & 7u] * 64u + kColT32[y & 7u][x & 7u];
    return base + word * 4u;
}

static uint32_t Ld32(uint32_t addr) {
    uint32_t v;
    if (addr + 4 > VRAM_SIZE) { Anomaly("read beyond VRAM", addr, 0); return 0; }
    memcpy(&v, sVram + addr, 4);
    return v;
}

static void St32(uint32_t addr, uint32_t v) {
    if (addr + 4 > VRAM_SIZE) { Anomaly("write beyond VRAM", addr, 0); return; }
    memcpy(sVram + addr, &v, 4);
}

/* ---------- transfers ---------- */

static unsigned PsmBits(unsigned psm) {
    switch (psm) {
        case 0x00: return 32;
        case 0x02: return 16;
        case 0x13: return 8;
        case 0x14: return 4;
        default: Anomaly("unsupported transfer/texture PSM", psm, 0); return 32;
    }
}

static void PixelWrite(unsigned psm, uint32_t base, uint32_t stride, uint32_t x, uint32_t y, uint32_t value) {
    uint64_t idx = (uint64_t)y * stride + x;
    switch (PsmBits(psm)) {
        case 32: St32(Ct32Addr(base, stride / 64u, x, y), value); break;
        case 16: if (base + idx * 2 + 2 <= VRAM_SIZE) memcpy(sVram + base + idx * 2, &value, 2); else Anomaly("w16 oob", base, 0); break;
        case 8: if (base + idx < VRAM_SIZE) sVram[base + idx] = (uint8_t)value; else Anomaly("w8 oob", base, 0); break;
        case 4: {
            uint32_t a = base + (uint32_t)(idx >> 1);
            if (a >= VRAM_SIZE) { Anomaly("w4 oob", base, 0); break; }
            if (idx & 1) sVram[a] = (uint8_t)((sVram[a] & 0x0F) | (value << 4));
            else sVram[a] = (uint8_t)((sVram[a] & 0xF0) | (value & 0x0F));
        } break;
    }
}

static void ImageData(const uint8_t* data, uint32_t bytes) {
    unsigned dpsm = (unsigned)((sBitblt >> 56) & 0x3F), bits = PsmBits(dpsm);
    uint32_t dbp = (uint32_t)((sBitblt >> 32) & 0x3FFF) * 256u, dbw = (uint32_t)((sBitblt >> 48) & 0x3F);
    uint32_t rrw = (uint32_t)(sTrxreg & 0xFFF), pos = 0;
    if (!sTrxActive) { Anomaly("IMAGE data without an active transfer", 0, 0); return; }
    if (rrw == 0 || dbw == 0) { Anomaly("bad transfer rect/buffer width", rrw, dbw); return; }
    while (sTrxLeft && pos < bytes * 8u) {
        uint32_t v = 0;
        if (bits == 32) { memcpy(&v, data + pos / 8, 4); }
        else if (bits == 16) { memcpy(&v, data + pos / 8, 2); }
        else if (bits == 8) { v = data[pos / 8]; }
        else { v = (data[pos / 8] >> (pos & 4u)) & 0xF; } /* low nibble first */
        pos += bits;
        PixelWrite(dpsm, dbp, dbw * 64u, sTrxX, sTrxY, v);
        if (++sTrxX == (uint32_t)((sTrxpos >> 32) & 0x7FF) + rrw) { sTrxX = (uint32_t)((sTrxpos >> 32) & 0x7FF); sTrxY++; }
        sTrxLeft--;
    }
    if (sTrxLeft == 0) sTrxActive = 0;
}

/* ---------- textures ---------- */

typedef struct { unsigned r, g, b, a; } Rgba;

static Rgba FromWord(uint32_t w) {
    Rgba c = { w & 0xFF, (w >> 8) & 0xFF, (w >> 16) & 0xFF, (w >> 24) & 0xFF };
    return c;
}

static void ClutLoad(Ctx* cx) {
    unsigned psm = (unsigned)((cx->tex0 >> 20) & 0x3F), cpsm = (unsigned)((cx->tex0 >> 51) & 0xF);
    unsigned csm = (unsigned)((cx->tex0 >> 55) & 1), csa = (unsigned)((cx->tex0 >> 56) & 0x1F);
    uint32_t base = (uint32_t)((cx->tex0 >> 37) & 0x3FFF) * 256u;
    unsigned i;
    if (psm != 0x13 && psm != 0x14) return; /* not an indexed texture: nothing to load */
    if (cpsm != 0 || csm != 0 || csa != 0) { Anomaly("CLUT mode not modelled (needs CT32, CSM1, CSA 0)", cpsm, csm | csa << 4); return; }
    if (psm == 0x14) { /* 16 entries: 8x2 CT32 image, buffer width 1 (64 px) */
        for (i = 0; i < 16; i++) cx->clut[i] = Ld32(Ct32Addr(base, 1, i & 7u, i >> 3));
    } else { /* 256 entries: 16x16 CT32 image, storage order has bits 3 and 4 of the index swapped */
        for (i = 0; i < 256; i++) {
            unsigned pos = (i & 0xE7u) | ((i & 8u) << 1) | ((i & 16u) >> 1);
            cx->clut[i] = Ld32(Ct32Addr(base, 1, pos & 15u, pos >> 4));
        }
    }
}

static Rgba TexFetch(const Ctx* cx, int x, int y) {
    unsigned psm = (unsigned)((cx->tex0 >> 20) & 0x3F);
    uint32_t base = (uint32_t)(cx->tex0 & 0x3FFF) * 256u, stride = (uint32_t)((cx->tex0 >> 14) & 0x3F) * 64u;
    uint64_t idx = (uint64_t)y * stride + (uint64_t)x;
    Rgba c = { 0, 0, 0, 0 };
    switch (psm) {
        case 0x00: return FromWord(Ld32(Ct32Addr(base, stride / 64u, (uint32_t)x, (uint32_t)y)));
        case 0x02: {
            uint16_t w;
            memcpy(&w, sVram + base + idx * 2, 2);
            c.r = (w & 31u) << 3; c.g = ((w >> 5) & 31u) << 3; c.b = ((w >> 10) & 31u) << 3;
            c.a = (w & 0x8000u) ? 0x80u : 0u; /* TEXA: TA1 = 0x80, TA0 = 0 */
            return c;
        }
        case 0x13: return FromWord(cx->clut[sVram[base + idx]]);
        case 0x14: {
            uint8_t byte = sVram[base + (idx >> 1)];
            return FromWord(cx->clut[(idx & 1) ? (byte >> 4) : (byte & 15)]);
        }
        default: Anomaly("texture PSM not modelled", psm, 0); return c;
    }
}

/* ---------- drawing ---------- */

static int AlphaTestPass(uint64_t test, unsigned a) {
    unsigned ate = (unsigned)(test & 1), atst = (unsigned)((test >> 1) & 7), aref = (unsigned)((test >> 4) & 0xFF);
    if (!ate) return 1;
    switch (atst) {
        case 0: return 0;
        case 1: return 1;
        case 2: return a < aref;
        case 3: return a <= aref;
        case 4: return a == aref;
        case 5: return a >= aref;
        case 6: return a > aref;
        default: return a != aref;
    }
}

static void Plot(Ctx* cx, int x, int y, unsigned r, unsigned g, unsigned b, unsigned a) {
    uint32_t fbp = (uint32_t)(cx->frame & 0x1FF), fbw = (uint32_t)((cx->frame >> 16) & 0x3F);
    unsigned psm = (unsigned)((cx->frame >> 24) & 0x3F);
    uint32_t base = fbp * 8192u, stride = fbw * 64u;
    uint64_t idx;
    if (x < 0 || y < 0) return;
    idx = (uint64_t)y * stride + (uint64_t)x;
    if ((cx->frame >> 32) != 0) Anomaly("FBMSK not modelled", (unsigned long)(cx->frame >> 32), 0);
    if (psm == 0) {
        St32(Ct32Addr(base, fbw, (uint32_t)x, (uint32_t)y), r | (g << 8) | (b << 16) | (a << 24));
    } else if (psm == 2) {
        uint16_t w = (uint16_t)((r >> 3) | ((g >> 3) << 5) | ((b >> 3) << 10) | (((a >> 7) & 1u) << 15));
        if (base + idx * 2 + 2 <= VRAM_SIZE) memcpy(sVram + base + idx * 2, &w, 2); else Anomaly("fb oob", base, 0);
    } else {
        Anomaly("frame PSM not modelled", psm, 0);
    }
    GsModel_Pixels++;
}

static void DrawSprite(unsigned ci) {
    Ctx* cx = &sCtx[ci];
    unsigned tme = (unsigned)((sPrim >> 4) & 1), abe = (unsigned)((sPrim >> 6) & 1), fst = (unsigned)((sPrim >> 8) & 1);
    int ofx = (int)(cx->xyoffset & 0xFFFF), ofy = (int)((cx->xyoffset >> 32) & 0xFFFF);
    double x1 = (sVq[0].x - ofx) / 16.0, x2 = (sVq[1].x - ofx) / 16.0, y1 = (sVq[0].y - ofy) / 16.0, y2 = (sVq[1].y - ofy) / 16.0;
    double xmin = x1 < x2 ? x1 : x2, xmax = x1 < x2 ? x2 : x1, ymin = y1 < y2 ? y1 : y2, ymax = y1 < y2 ? y2 : y1;
    int px0 = (int)ceil(xmin - 0.5), px1 = (int)ceil(xmax - 0.5) - 1, py0 = (int)ceil(ymin - 0.5), py1 = (int)ceil(ymax - 0.5) - 1;
    int sx0 = (int)(cx->scissor & 0x7FF), sx1 = (int)((cx->scissor >> 16) & 0x7FF), sy0 = (int)((cx->scissor >> 32) & 0x7FF),
        sy1 = (int)((cx->scissor >> 48) & 0x7FF);
    unsigned tw = 1u << ((cx->tex0 >> 26) & 0xF), th = 1u << ((cx->tex0 >> 30) & 0xF), tcc = (unsigned)((cx->tex0 >> 34) & 1),
             tfx = (unsigned)((cx->tex0 >> 35) & 3);
    unsigned wms = (unsigned)(cx->clamp & 3), wmt = (unsigned)((cx->clamp >> 2) & 3);
    uint32_t vc = sVq[1].rgba;
    unsigned vr = vc & 0xFF, vg = (vc >> 8) & 0xFF, vb = (vc >> 16) & 0xFF, va = (vc >> 24) & 0xFF;
    int px, py;
    double bias = GsModel_SampleBias;

    if (abe) Anomaly("alpha blending not modelled (ABE set)", 0, 0);
    if (tme && !fst) Anomaly("STQ texturing not modelled", 0, 0);
    if (((cx->test >> 16) & 1) && ((cx->test >> 17) & 3) == 0) Anomaly("Z test NEVER", 0, 0);
    GsModel_Prims++;
    if (px0 < sx0) px0 = sx0;
    if (py0 < sy0) py0 = sy0;
    if (px1 > sx1) px1 = sx1;
    if (py1 > sy1) py1 = sy1;
    for (py = py0; py <= py1; py++) {
        for (px = px0; px <= px1; px++) {
            unsigned r, g, b, a;
            if (tme) {
                double u = sVq[0].u / 16.0 + (px + bias - x1) * ((sVq[1].u - (double)sVq[0].u) / 16.0) / (x2 - x1);
                double v = sVq[0].v / 16.0 + (py + bias - y1) * ((sVq[1].v - (double)sVq[0].v) / 16.0) / (y2 - y1);
                long tx = (long)floor(u), ty = (long)floor(v);
                Rgba t;
                if (wms == 1) tx = tx < 0 ? 0 : (tx > (long)tw - 1 ? (long)tw - 1 : tx); else tx &= (long)tw - 1;
                if (wmt == 1) ty = ty < 0 ? 0 : (ty > (long)th - 1 ? (long)th - 1 : ty); else ty &= (long)th - 1;
                t = TexFetch(cx, (int)tx, (int)ty);
                if (tfx == 1) { /* DECAL */
                    r = t.r; g = t.g; b = t.b; a = tcc ? t.a : va;
                } else { /* MODULATE */
                    r = (t.r * vr) >> 7; g = (t.g * vg) >> 7; b = (t.b * vb) >> 7;
                    if (r > 255) r = 255;
                    if (g > 255) g = 255;
                    if (b > 255) b = 255;
                    a = tcc ? (t.a * va) >> 7 : va;
                    if (a > 255) a = 255;
                }
            } else {
                r = vr; g = vg; b = vb; a = va;
            }
            if (!AlphaTestPass(cx->test, a)) continue; /* AFAIL = KEEP (the only mode used) */
            if (((cx->test >> 12) & 3) != 0) Anomaly("AFAIL mode not modelled", 0, 0);
            Plot(cx, px, py, r, g, b, a);
        }
    }
}

/* ---------- registers ---------- */

static void WriteReg(unsigned reg, uint64_t d) {
    switch (reg) {
        case 0x00: sPrim = d & 0x7FF; sVqN = 0; break;
        case 0x01: sRgbaq = d; break;
        case 0x03: sUv = d; break;
        case 0x05: { /* XYZ2: vertex kick */
            unsigned ci = (unsigned)((sPrim >> 9) & 1);
            if ((sPrim & 7) != 6) { Anomaly("only SPRITE primitives are modelled", (unsigned long)(sPrim & 7), 0); break; }
            sVq[sVqN].x = (int)(d & 0xFFFF);
            sVq[sVqN].y = (int)((d >> 16) & 0xFFFF);
            sVq[sVqN].u = (uint32_t)(sUv & 0x3FFF);
            sVq[sVqN].v = (uint32_t)((sUv >> 16) & 0x3FFF);
            sVq[sVqN].rgba = (uint32_t)(sRgbaq & 0xFFFFFFFFu);
            if (++sVqN == 2) { DrawSprite(ci); sVqN = 0; }
        } break;
        case 0x06: case 0x07: {
            Ctx* cx = &sCtx[reg - 0x06];
            cx->tex0 = d;
            if (((d >> 61) & 7) == 1) ClutLoad(cx); /* CLD = 1: load unconditionally */
            else if (((d >> 61) & 7) != 0) Anomaly("CLD mode not modelled", (unsigned long)(d >> 61), 0);
        } break;
        case 0x08: case 0x09: sCtx[reg - 0x08].clamp = d; break;
        case 0x14: case 0x15: sCtx[reg - 0x14].tex1 = d; break;
        case 0x18: case 0x19: sCtx[reg - 0x18].xyoffset = d; break;
        case 0x1A: break; /* PRMODECONT: we always program PRIM */
        case 0x3F: break; /* TEXFLUSH: this model has no texture cache */
        case 0x40: case 0x41: sCtx[reg - 0x40].scissor = d; break;
        case 0x47: case 0x48: sCtx[reg - 0x47].test = d; break;
        case 0x4C: case 0x4D: sCtx[reg - 0x4C].frame = d; break;
        case 0x4E: case 0x4F: sCtx[reg - 0x4E].zbuf = d; break;
        case 0x50: sBitblt = d; break;
        case 0x51: sTrxpos = d; break;
        case 0x52: sTrxreg = d; break;
        case 0x53:
            if ((d & 3) != 0) { Anomaly("only host->local transfers are modelled", (unsigned long)d, 0); break; }
            sTrxActive = 1;
            sTrxX = (uint32_t)((sTrxpos >> 32) & 0x7FF);
            sTrxY = (uint32_t)((sTrxpos >> 48) & 0x7FF);
            sTrxLeft = (uint32_t)(sTrxreg & 0xFFF) * (uint32_t)((sTrxreg >> 32) & 0xFFF);
            break;
        default: Anomaly("write to unmodelled GS register", reg, (unsigned long)d); break;
    }
}

void GsModel_Submit(const uint64_t* q, uint32_t qwc) {
    uint32_t i = 0;
    GsModel_Quadwords += qwc;
    while (i < qwc) {
        uint64_t lo = q[2 * i], hi = q[2 * i + 1];
        uint32_t nloop = (uint32_t)(lo & 0x7FFF), pre = (uint32_t)((lo >> 46) & 1), flg = (uint32_t)((lo >> 58) & 3);
        uint32_t nreg = (uint32_t)((lo >> 60) & 0xF), k;
        if (nreg == 0) nreg = 16;
        i++;
        if (pre) WriteReg(0x00, (lo >> 47) & 0x7FF);
        if (flg == 0) { /* PACKED */
            for (k = 0; k < nloop; k++) {
                uint32_t r;
                for (r = 0; r < nreg; r++) {
                    unsigned desc = (unsigned)((hi >> (4 * r)) & 0xF);
                    if (i >= qwc) { Anomaly("packet ends inside a PACKED tag", 0, 0); return; }
                    if (desc == 0xE) WriteReg((unsigned)(q[2 * i + 1] & 0xFF), q[2 * i]);
                    else Anomaly("PACKED register descriptor not modelled", desc, 0);
                    i++;
                }
            }
        } else if (flg == 1) { /* REGLIST: 64-bit values, padded to a quadword at the end */
            uint32_t total = nloop * nreg;
            for (k = 0; k < total; k++) {
                unsigned desc = (unsigned)((hi >> (4 * (k % nreg))) & 0xF);
                uint32_t qi = i + k / 2;
                uint64_t val = (k & 1) ? q[2 * qi + 1] : q[2 * qi];
                if (qi >= qwc) { Anomaly("packet ends inside a REGLIST tag", 0, 0); return; }
                switch (desc) {
                    case 0x0: WriteReg(0x00, val); break;
                    case 0x1: WriteReg(0x01, val); break;
                    case 0x3: WriteReg(0x03, val); break;
                    case 0x5: WriteReg(0x05, val); break;
                    case 0xF: break;
                    default: Anomaly("REGLIST register descriptor not modelled", desc, 0); break;
                }
            }
            i += (total + 1) / 2;
        } else { /* IMAGE */
            if (i + nloop > qwc) { Anomaly("packet ends inside IMAGE data", 0, 0); return; }
            ImageData((const uint8_t*)&q[2 * i], nloop * 16u);
            i += nloop;
        }
    }
}

void GsModel_ReadT(uint32_t t_addr, uint32_t* abgr) {
    int x, y;
    for (y = 0; y < 160; y++) {
        for (x = 0; x < 240; x++) {
            uint16_t w;
            memcpy(&w, sVram + t_addr + ((uint32_t)y * 256u + (uint32_t)x) * 2u, 2);
            abgr[y * 240 + x] = 0xFF000000u | (uint32_t)((w & 31u) << 3) | (uint32_t)(((w >> 5) & 31u) << 11) |
                                (uint32_t)(((w >> 10) & 31u) << 19);
        }
    }
}
