/* GS-PPU vs software-PPU differential fuzzer (host).
 *
 * Builds random GBA memory (tiles, tilemaps, palettes, OAM, I/O) inside the subset GsPpu_Classify() accepts, renders it
 * with the reference software PPU and with gs_ppu.c executed on the GS model, and requires the two 240x160 pictures to
 * be identical at the GBA's 5 bits per channel. State persists across iterations and is mutated a little at a time, so
 * the atlas/CLUT dirty tracking is exercised too (including frames the GS path skipped).
 *
 *   gsppu_fuzz [iterations] [seed]      env GS_BIAS=0.0|0.5 (texture sample point), GS_VERBOSE=1
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cpu/mode1.h>
#include <virtuappu.h>

#include "../gs_ppu.h"
#include "../host/gs_model.h"

static unsigned sWildPct; /* per regeneration: how many OAM entries / registers get unrestricted values */
static int sWild; /* env GS_WILD=1: unrestricted registers/OAM; states GsPpu_Classify() accepts must still match */
static unsigned sKnob; /* env GS_KNOBS bitmask: 1 no OBJ, 2 no BG, 4 4bpp only, 8 no flips, 16 no scroll, 32 one BG only */
static uint8_t gIoMem[0x400] __attribute__((aligned(4)));
static uint8_t gVram[0x18000] __attribute__((aligned(4)));
static uint16_t gBgPltt[256], gObjPltt[256], gOamMem[512];

static uint64_t sRng = 0x9E3779B97F4A7C15ull;
static uint32_t Rnd(void) {
    sRng ^= sRng >> 12; sRng ^= sRng << 25; sRng ^= sRng >> 27;
    return (uint32_t)((sRng * 0x2545F4914F6CDD1Dull) >> 32);
}
static uint32_t RndN(uint32_t n) { return Rnd() % n; }
static int Chance(uint32_t pct) { return RndN(100) < pct; }

static void W16(unsigned off, unsigned v) { gIoMem[off] = (uint8_t)v; gIoMem[off + 1] = (uint8_t)(v >> 8); }
static unsigned R16(unsigned off) { return gIoMem[off] | (gIoMem[off + 1] << 8); }

static unsigned RndScroll(void);
static void FillTile(uint8_t* t, unsigned bytes) {
    unsigned i, kind = RndN(10);
    if (kind < 3) { memset(t, 0, bytes); return; }               /* blank tile */
    for (i = 0; i < bytes; i++) {
        uint8_t v = (uint8_t)Rnd();
        if (kind < 6) v &= (uint8_t)Rnd() & (uint8_t)Rnd();      /* sparse: lots of transparent texels */
        t[i] = v;
    }
}

static void RandomVram(void) {
    unsigned i;
    for (i = 0; i < 0x18000; i += 32) FillTile(gVram + i, 32);
}

static void RandomPalettes(void) {
    unsigned i;
    for (i = 0; i < 256; i++) { gBgPltt[i] = (uint16_t)(Rnd() & 0x7FFF); gObjPltt[i] = (uint16_t)(Rnd() & 0x7FFF); }
    if (Chance(30)) gBgPltt[RndN(256)] = gBgPltt[0];
}

static void RandomOamEntry(unsigned i) {
    unsigned a0, a1, a2, shape, size;
    if (Chance(25)) { gOamMem[i * 4] = 0x0200; gOamMem[i * 4 + 1] = 0; gOamMem[i * 4 + 2] = 0; return; } /* hidden */
    shape = Chance(3) ? 3 : RndN(3);
    size = RndN(4);
    {
        int y = (int)RndN(250) - 80, x = (int)RndN(330) - 80; /* mostly on screen, some off every edge */
        a0 = (unsigned)(y & 0xFF) | (shape << 14);
        a1 = (unsigned)(x & 0x1FF) | (size << 14) | ((!(sKnob & 8) && Chance(40)) ? 1u << 12 : 0u) | ((!(sKnob & 8) && Chance(40)) ? 1u << 13 : 0u);
    }
    {
        unsigned mode = RndN(10) < 8 ? 0u : (Chance(50) ? 2u : 3u); /* normal, OBJ-window (invisible here), prohibited(=normal) */
        int bpp8 = !(sKnob & 4) && Chance(15);
        unsigned tile = RndN(1024);
        a0 |= mode << 10;
        if (bpp8) { a0 |= 1u << 13; tile &= ~1u; }
        a2 = tile | (RndN(4) << 10) | (RndN(16) << 12);
    }
    gOamMem[i * 4] = (uint16_t)a0; gOamMem[i * 4 + 1] = (uint16_t)a1; gOamMem[i * 4 + 2] = (uint16_t)a2;
}

static void RandomOamEntry(unsigned i);
static void RandomIo(void);
static void RandomOamEntryWild(unsigned i) {
    if (!Chance(sWildPct)) { RandomOamEntry(i); return; }
    if (Chance(35)) { gOamMem[i * 4] = 0x0200; gOamMem[i * 4 + 1] = 0; gOamMem[i * 4 + 2] = 0; return; }
    {
        int y = (int)RndN(250) - 80, x = (int)RndN(330) - 80;
        unsigned a0 = (unsigned)(y & 0xFF) | (Rnd() & 0xFF00u), a1 = (unsigned)(x & 0x1FF) | (Rnd() & 0xFE00u), a2 = Rnd() & 0xFFFFu;
        if (Chance(80)) a0 &= ~0x0100u;              /* mostly regular sprites */
        if (Chance(80)) a0 = (a0 & ~0x0C00u) | ((Chance(50) ? 0u : (Chance(50) ? 2u : 3u)) << 10); /* mostly modes 0/2/3, rarely 1 */
        if (Chance(85)) a0 &= ~0x1000u;              /* mosaic bit */
        if (Chance(85)) a0 &= ~0x2000u | (Rnd() & 0x2000u);
        gOamMem[i * 4] = (uint16_t)a0; gOamMem[i * 4 + 1] = (uint16_t)a1; gOamMem[i * 4 + 2] = (uint16_t)a2; /* includes odd 8bpp tiles */
    }
}

static void RandomIoWild(void) {
    static const unsigned kPct[] = { 0, 0, 0, 1, 2, 5, 20, 60 };
    unsigned b, w;
    sWildPct = kPct[RndN(8)];
    w = sWildPct * 3;
    RandomIo(); /* eligible baseline, then sprinkle unrestricted register values on top */
    if (Chance(w)) W16(0, R16(0) | (Rnd() & 0xE000u));                 /* windows */
    if (Chance(w)) W16(0, (R16(0) & ~7u) | RndN(8));                   /* any BG mode incl. affine / bitmap */
    if (Chance(w)) W16(0, R16(0) | 0x0400u);                           /* BG2 on (affine in modes 1/2) */
    if (Chance(w)) W16(0x50, Rnd() & 0xFFFFu);                         /* BLDCNT: effects */
    if (Chance(w)) W16(0x4C, Rnd() & 0xFFFFu);                         /* MOSAIC */
    if (Chance(w)) for (b = 0; b < 4; b++) W16(0x08 + b * 2, R16(0x08 + b * 2) ^ (Rnd() & 0xFFFFu));
    if (Chance(w)) for (b = 0x40; b < 0x50; b += 2) W16(b, Rnd() & 0xFFFFu); /* window rectangles / controls */
}

static unsigned RndScroll(void) {
    switch (RndN(5)) { case 0: return RndN(64) * 8; case 1: return 508 + RndN(4); case 2: return RndN(4); default: return RndN(512); }
}

static void RandomIo(void) {
    unsigned d, b;
    memset(gIoMem, 0, sizeof(gIoMem));
    {
        unsigned m = RndN(10);
        d = m < 6 ? 0 : m < 8 ? 1 : m < 9 ? 2 : 3 + RndN(3);
        for (b = 0; b < 4; b++) if (Chance(75)) d |= 0x100u << b;
        if (d & 7 && ((d & 7) == 1 || (d & 7) == 2)) d &= ~0x0400u; /* affine BG2 is a software-only frame */
        if (Chance(88)) d |= 0x1000; /* OBJ */
        if (Chance(50)) d |= 0x40;   /* 1D mapping */
        if (Chance(2)) d |= 0x80;    /* forced blank */
    }
    if (sKnob & 1) d &= ~0x1000u;
    if (sKnob & 2) d &= ~0x0F00u;
    if (sKnob & 32) d = (d & ~0x0F00u) | 0x0100u;
    W16(0, d);
    for (b = 0; b < 4; b++) {
        unsigned cnt = RndN(4) | (RndN(4) << 2) | (Chance(20) ? 1u << 6 : 0u) | (Chance(25) ? 1u << 7 : 0u) | (RndN(32) << 8) | (RndN(4) << 14);
        if (sKnob & 4) cnt &= ~(1u << 7);
        W16(0x08 + b * 2, cnt);
        W16(0x10 + b * 4, (sKnob & 16) ? 0 : RndScroll());
        W16(0x12 + b * 4, (sKnob & 16) ? 0 : RndScroll());
    }
    W16(0x50, RndN(0x3F) | (RndN(0x3F) << 8)); /* BLDCNT: targets random, effect 0 */
    W16(0x52, Rnd() & 0x1F1F);
    W16(0x54, Rnd() & 0x1F);
}

static void OnlyOne(void) {
    unsigned i;
    if (!(sKnob & 192)) return;
    for (i = 1; i < 128; i++) { gOamMem[i * 4] = 0x0200; gOamMem[i * 4 + 1] = 0; gOamMem[i * 4 + 2] = 0; }
    gOamMem[0] &= ~0x0200u;
    if (sKnob & 64) { gOamMem[0] |= 0x2000; gOamMem[2] &= ~1u; } else gOamMem[0] &= ~0x2000u;
}

static void MutateSome(void) {
    unsigned i, n;
    if (Chance(60)) for (n = 1 + RndN(24), i = 0; i < n; i++) FillTile(gVram + RndN(0x18000 / 32) * 32, 32);
    if (Chance(30)) for (n = 1 + RndN(10), i = 0; i < n; i++) { gBgPltt[RndN(256)] = (uint16_t)(Rnd() & 0x7FFF); gObjPltt[RndN(256)] = (uint16_t)(Rnd() & 0x7FFF); }
    if (Chance(40)) for (n = 1 + RndN(6), i = 0; i < n; i++) RandomOamEntry(RndN(128));
    if (Chance(50)) { unsigned b = RndN(4); W16(0x10 + b * 4, RndScroll()); W16(0x12 + b * 4, RndScroll()); }
    if (Chance(25)) { unsigned b = RndN(4); W16(0x08 + b * 2, (R16(0x08 + b * 2) & 0xFFFC) | RndN(4)); }
    if (Chance(10)) { unsigned d = R16(0) ^ (0x100u << RndN(4)); if (((d & 7) == 1 || (d & 7) == 2)) d &= ~0x0400u; W16(0, d); }
    if (Chance(15)) { unsigned b = RndN(4); W16(0x08 + b * 2, (R16(0x08 + b * 2) & 0xE0FF) | (RndN(32) << 8)); }
}

static uint32_t sSw[240 * 160], sHw[240 * 160];

static void RenderSoftware(void) {
    unsigned d = R16(0);
    virtuappu_registers.mode = (((d & 7) == 1) || ((d & 7) == 2)) ? 2 : 1;
    virtuappu_mode1_pre_line_callback = NULL;
    virtuappu_mode1_bg2x_hdma_strobe = 0;
    virtuappu_mode1_bg2y_hdma_strobe = 0;
    memset(virtuappu_frame_buffer, 0, sizeof(uint32_t) * 240 * 160);
    virtuappu_render_frame();
    memcpy(sSw, virtuappu_frame_buffer, sizeof(sSw));
}

static GsPpuLayout sLayout = { 0x000000, 0x020000, 0x050000, 0x070000, 0x090000 };

static void Submit(const uint64_t* q, uint32_t n) { GsModel_Submit(q, n); }

static const uint8_t kW[3][4] = { { 8, 16, 32, 64 }, { 16, 32, 32, 64 }, { 8, 8, 16, 32 } };
static const uint8_t kH[3][4] = { { 8, 16, 32, 64 }, { 8, 8, 16, 32 }, { 16, 32, 32, 64 } };
static void WhoCovers(int px, int py) {
    unsigned i;
    for (i = 0; i < 128; i++) {
        unsigned a0 = gOamMem[i * 4], a1 = gOamMem[i * 4 + 1], a2 = gOamMem[i * 4 + 2], sh = a0 >> 14, sz = a1 >> 14;
        int x, y, w, h;
        if ((a0 & 0x200) || sh > 2) continue;
        w = kW[sh][sz]; h = kH[sh][sz]; y = a0 & 0xFF; if (y >= 160) y -= 256; x = a1 & 0x1FF; if (x >= 240) x -= 512;
        if (px >= x && px < x + w && py >= y && py < y + h)
            fprintf(stderr, "    covers: #%u a0=%04x a1=%04x a2=%04x  %dx%d at (%d,%d) %s prio %u pal %u tile %u mode %u%s%s\n", i, a0, a1, a2, w, h, x, y,
                    (a0 & 0x2000) ? "8bpp" : "4bpp", (a2 >> 10) & 3, a2 >> 12, a2 & 0x3FF, (a0 >> 10) & 3, (a1 & 0x1000) ? " hflip" : "", (a1 & 0x2000) ? " vflip" : "");
    }
}
static int Compare(const char* what, unsigned long iter) {
    int x, y, bad = 0;
    for (y = 0; y < 160; y++)
        for (x = 0; x < 240; x++) {
            uint32_t s = sSw[y * 240 + x], h = sHw[y * 240 + x];
            if (((s ^ h) & 0x00F8F8F8u) != 0) {
                if (bad < 3) {
                    fprintf(stderr, "  %s mismatch iter %lu at (%d,%d): software %06x  gs %06x\n", what, iter, x, y, s & 0xFFFFFF, h & 0xFFFFFF);
                    WhoCovers(x, y);
                }
                bad++;
            }
        }
    return bad;
}

static void DumpState(void) {
    unsigned b, i, n;
    fprintf(stderr, "  DISPCNT=%04x", R16(0));
    for (b = 0; b < 4; b++) fprintf(stderr, "  BG%u cnt=%04x h=%u v=%u", b, R16(0x08 + b * 2), R16(0x10 + b * 4), R16(0x12 + b * 4));
    fprintf(stderr, "\n  sprites (non-hidden):");
    for (i = 0, n = 0; i < 128 && n < 6; i++) if (!(gOamMem[i * 4] & 0x200)) n++, fprintf(stderr, " #%u[%04x %04x %04x]", i, gOamMem[i * 4], gOamMem[i * 4 + 1], gOamMem[i * 4 + 2]);
    fprintf(stderr, "\n");
}

int main(int argc, char** argv) {
    unsigned long iters = argc > 1 ? strtoul(argv[1], 0, 0) : 2000, it, hwFrames = 0, swOnly = 0, ineligible = 0, fails = 0, uploads = 0;
    unsigned reasonHist[16] = { 0 };
    VirtuaPPUMode1GbaMemory mem = { gIoMem, gVram, gBgPltt, gObjPltt, gOamMem };
    GsPpuInputs in = { gIoMem, gVram, (const uint8_t*)gBgPltt, (const uint8_t*)gObjPltt, (const uint8_t*)gOamMem, 0 };
    const char* bias = getenv("GS_BIAS");
    sWild = getenv("GS_WILD") != NULL;
    if (getenv("GS_KNOBS")) sKnob = (unsigned)strtoul(getenv("GS_KNOBS"), 0, 0);
    if (argc > 2) sRng ^= (uint64_t)strtoull(argv[2], 0, 0) * 0xD1B54A32D192ED03ull;
    if (bias) GsModel_SampleBias = atof(bias);

    virtuappu_mode1_bind_gba_memory(&mem);
    virtuappu_registers.frame_width = 240;
    virtuappu_registers.frame_pitch = MODE1_GBA_WIDTH;
    GsModel_Reset();
    GsPpu_Init(&sLayout, Submit);
    RandomVram(); RandomPalettes(); RandomIo();
    for (it = 0; it < iters; it++) {
        uint32_t reasons;
        int bad, i;
        if (Chance(35)) {
            if (Chance(50)) RandomVram();
            if (Chance(50)) RandomPalettes();
            if (sWild) { RandomIoWild(); for (i = 0; i < 128; i++) RandomOamEntryWild((unsigned)i); }
            else { RandomIo(); for (i = 0; i < 128; i++) RandomOamEntry((unsigned)i); }
        }
        else MutateSome();
        if (Chance(1)) { GsModel_Reset(); GsPpu_Invalidate(); } /* GS memory lost */
        OnlyOne();
        if (getenv("GS_FADE")) {
            /* Cross fade -> no effect -> reverse fade without changing palette
             * bytes; this detects stale CLUTs, including deferred/unused banks. */
            const unsigned mode = (it / 32) % 3;
            W16(0x50, mode ? 0x3fu | ((mode + 1u) << 6) : 0u);
            W16(0x54, it % 32); /* tests the GBA clamp above coefficient 16 */
        }
        reasons = GsPpu_Classify(&in);
        for (i = 0; i < 10; i++) if (reasons & (1u << i)) reasonHist[i]++;
        RenderSoftware();
        if (reasons != 0) { ineligible++; continue; }
        if (Chance(18)) { swOnly++; continue; } /* a frame the software path handled: VRAM/palettes move on without the GS seeing it */
        if (GsPpu_RenderFrame(&in) != 0) { ineligible++; continue; }
        hwFrames++;
        GsModel_ReadT(sLayout.t_addr, sHw);
        bad = Compare("GS path", it);
        if (bad) { fprintf(stderr, "FAIL: %d pixels differ (iteration %lu)\n", bad, it); DumpState(); fails++; if (fails >= 3) break; }
        if (Chance(10)) { /* software frame -> T */
            GsPpu_UploadSoftwareFrame(sSw);
            GsModel_ReadT(sLayout.t_addr, sHw);
            uploads++;
            bad = Compare("software upload", it);
            if (bad) { fprintf(stderr, "FAIL: software-frame upload differs (iteration %lu)\n", it); fails++; }
        }
    }
    printf("gsppu_fuzz: %lu iterations, %lu GS frames compared, %lu software-only gaps, %lu ineligible, %lu upload checks, %lu failures, model anomalies %lu\n",
           it, hwFrames, swOnly, ineligible, uploads, fails, GsModel_Anomalies);
    printf("  reasons seen: HDMA=%u AFFBG=%u WIN=%u FX=%u SEMI=%u OAFF=%u MOS=%u CLIP=%u WS=%u ODD8=%u\n", reasonHist[0], reasonHist[1],
           reasonHist[2], reasonHist[3], reasonHist[4], reasonHist[5], reasonHist[6], reasonHist[7], reasonHist[8], reasonHist[9]);
    printf("  GS work: %lu primitives, %lu pixels, %lu quadwords (%.1f KB/frame)\n", GsModel_Prims, GsModel_Pixels, GsModel_Quadwords,
           hwFrames ? GsModel_Quadwords * 16.0 / 1024.0 / hwFrames : 0.0);
    return (fails || GsModel_Anomalies) ? 1 : 0;
}
