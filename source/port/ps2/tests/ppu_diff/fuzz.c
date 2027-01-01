/* Differential test: reference PPU (original code, symbols renamed ref_*) vs the PPU under test.
 * usage: fuzz fuzz <iterations> [seed]     random states covering every register/feature
 *        fuzz dumps <dir> <iters>          real captured game state (io.bin vram.bin bgpal.bin objpal.bin oam.bin) + timing */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "ppu_api.h"
static uint32_t rs = 1;
static uint32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return rs; }
static void w16(PpuState* s, int off, unsigned v) { s->io[off] = (uint8_t)v; s->io[off + 1] = (uint8_t)(v >> 8); }
static void gen(PpuState* s) {
    int i, style = (int)(rnd() % 10);
    memset(s, 0, sizeof *s);
    for (i = 0; i < 256; i++) { s->bgpal[i] = (uint16_t)(rnd() & 0x7FFF); s->objpal[i] = (uint16_t)(rnd() & 0x7FFF); }
    if (rnd() % 4 == 0) { s->bgpal[0] = 0; }
    { /* VRAM: tiles with random density, some fully blank; tilemap-ish regions biased to small indices */
        int dens = (int)(rnd() % 4); int t;
        for (t = 0; t < 0x18000 / 32; t++) {
            int blank = (rnd() % 100) < (unsigned)(dens * 20 + 10);
            for (i = 0; i < 32; i++) s->vram[t * 32 + i] = blank ? 0 : ((rnd() % 100) < (unsigned)(dens * 25) ? 0 : (uint8_t)rnd());
        }
        if (rnd() % 2) { /* make screenblocks look like tilemaps: 10-bit tile index <= 0x2FF, valid palbank */
            for (i = 0; i < 0x10000; i += 2) { unsigned e = (rnd() % 700) | ((rnd() & 0xF) << 12) | ((rnd() % 4) << 10); s->vram[i] = (uint8_t)e; s->vram[i + 1] = (uint8_t)(e >> 8); }
        }
    }
    if (rnd() % 2) { /* sparse tilemaps: blank 64-byte rows and a blank tile 0, like HUD / mostly-empty layers */
        for (i = 0; i < 0x10000; i += 64) if (rnd() % 100 < 45) memset(s->vram + i, 0, 64);
        if (rnd() % 100 < 70) { int cb; for (cb = 0; cb < 4; cb++) memset(s->vram + cb * 0x4000, 0, 64); }
    }
    for (i = 0; i < 128; i++) { /* OAM */
        unsigned a0, a1, a2;
        if (rnd() % 100 < 65) { a0 = 0x200 | (rnd() & 0xFF); } /* hidden */
        else { a0 = (rnd() & 0xFF) | ((rnd() % 4) << 10) | ((rnd() & 1) << 12) | ((rnd() & 1) << 13) | ((rnd() % 3) << 14) | ((rnd() & 1) << 8) | ((rnd() & 1) << 9); }
        a1 = (rnd() & 0x1FF) | ((rnd() & 1) << 12) | ((rnd() & 1) << 13) | ((rnd() & 3) << 14);
        a2 = (rnd() & 0x3FF) | ((rnd() & 3) << 10) | ((rnd() & 15) << 12);
        s->oam[i * 4 + 0] = (uint16_t)a0; s->oam[i * 4 + 1] = (uint16_t)a1; s->oam[i * 4 + 2] = (uint16_t)a2; s->oam[i * 4 + 3] = (uint16_t)rnd(); /* affine params live in the 4th halfwords */
    }
    s->mode = (rnd() % 5 == 0) ? 2 : 1;
    { unsigned d = (rnd() & 0xFF1F) & ~0x80u; if (rnd() % 40 == 0) d |= 0x80; if (style < 5) d &= ~0xE000u; /* style<5: no windows */ if (rnd() % 8) d |= 0x1000; /* OBJ on mostly */ w16(s, 0, d); }
    for (i = 0; i < 4; i++) { w16(s, 8 + i * 2, rnd() & 0xFFFF); w16(s, 0x10 + i * 4, rnd() & 0x1FF); w16(s, 0x12 + i * 4, rnd() & 0x1FF); }
    for (i = 0x20; i < 0x30; i += 2) w16(s, i, rnd() & 0xFFFF);
    for (i = 0x30; i < 0x40; i += 2) w16(s, i, rnd() & 0xFFFF);
    for (i = 0x40; i < 0x50; i += 2) w16(s, i, rnd() & 0xFFFF);
    w16(s, 0x4C, rnd() & 0xFFFF);
    { unsigned b = rnd() & 0x3FFF; if (style < 6) b &= ~0xC0u; /* style<6: no color effect */ w16(s, 0x50, b); }
    w16(s, 0x52, rnd() & 0x1F1F); w16(s, 0x54, rnd() & 0x1F);
    if (rnd() % 3 == 0) s->hdma = 1 + (int)(rnd() % 7);
    s->seed = rnd(); s->strobe = (int)(rnd() & 3);
}
static int cmp(PpuState* s, uint32_t* a, uint32_t* b, const char* tag) {
    int i;
    static PpuState c1, c2; /* the HDMA callback mutates its IO: give each renderer its own copy */
    c1 = *s; c2 = *s;
    ref_run(&c1, a); new_run(&c2, b);
    if (memcmp(a, b, PPU_W * PPU_H * 4) == 0) return 0;
    for (i = 0; i < PPU_W * PPU_H; i++) if (a[i] != b[i]) break;
    printf("MISMATCH %s at x=%d y=%d ref=%08x new=%08x  DISPCNT=%04x BLDCNT=%04x mode=%d hdma=%d\n", tag, i % PPU_W, i / PPU_W, a[i], b[i],
           s->io[0] | (s->io[1] << 8), s->io[0x50] | (s->io[0x51] << 8), s->mode, s->hdma);
    { FILE* f = fopen("fail_state.bin", "wb"); if (f) { fwrite(s, 1, sizeof *s, f); fclose(f); } }
    return 1;
}
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }
static int load(const char* dir, const char* n, void* p, size_t len) {
    char path[512]; FILE* f; snprintf(path, sizeof path, "%s/%s", dir, n); f = fopen(path, "rb");
    if (!f) return -1; len = fread(p, 1, len, f); fclose(f); return 0;
}
int main(int argc, char** argv) {
    static PpuState st; static uint32_t A[PPU_W * PPU_H], B[PPU_W * PPU_H];
    if (argc >= 3 && !strcmp(argv[1], "fuzz")) {
        int n = atoi(argv[2]), i, bad = 0; if (argc > 3) rs = (uint32_t)atoi(argv[3]); if (!rs) rs = 1;
        for (i = 0; i < n; i++) { gen(&st); if (cmp(&st, A, B, "fuzz")) { printf("iteration %d (seed arg %s)\n", i, argc > 3 ? argv[3] : "1"); bad++; if (bad >= 3) break; } }
        printf("fuzz: %d states, %d mismatches\n", i, bad); return bad != 0;
    }
    if (argc >= 4 && !strcmp(argv[1], "newonly")) { /* profile only the PPU under test */
        int iters = atoi(argv[3]), i;
        memset(&st, 0, sizeof st); st.mode = 1;
        if (load(argv[2], "io.bin", st.io, 0x400) || load(argv[2], "vram.bin", st.vram, 0x18000) || load(argv[2], "bgpal.bin", st.bgpal, 0x200) ||
            load(argv[2], "objpal.bin", st.objpal, 0x200) || load(argv[2], "oam.bin", st.oam, 0x400)) return 2;
        for (i = 0; i < iters; i++) new_run(&st, B);
        return 0;
    }
    if (argc >= 4 && !strcmp(argv[1], "dumps")) {
        const char* dir = argv[2]; int iters = atoi(argv[3]), i; double t0, tr, tn;
        memset(&st, 0, sizeof st); st.mode = 1;
        if (load(argv[2], "io.bin", st.io, 0x400) || load(dir, "vram.bin", st.vram, 0x18000) || load(dir, "bgpal.bin", st.bgpal, 0x200) ||
            load(dir, "objpal.bin", st.objpal, 0x200) || load(dir, "oam.bin", st.oam, 0x400)) { printf("cannot load dumps from %s\n", dir); return 2; }
        if (cmp(&st, A, B, "dump")) return 1;
        t0 = now(); for (i = 0; i < iters; i++) ref_run(&st, A); tr = now() - t0;
        t0 = now(); for (i = 0; i < iters; i++) new_run(&st, B); tn = now() - t0;
        printf("%-28s identical; ref %.3f ms/frame  new %.3f ms/frame  speedup %.2fx\n", dir, tr * 1000 / iters, tn * 1000 / iters, tr / tn);
        return 0;
    }
    if (argc >= 3 && !strcmp(argv[1], "selfcheck")) { /* is the REFERENCE deterministic? run it twice on identical state copies */
        int n = atoi(argv[2]), i, bad = 0; rs = argc > 3 ? (uint32_t)atoi(argv[3]) : 1;
        for (i = 0; i < n; i++) {
            static PpuState c1, c2; gen(&st); c1 = st; c2 = st;
            ref_run(&c1, A); ref_run(&c2, B);
            if (memcmp(A, B, PPU_W * PPU_H * 4)) { int k; for (k = 0; k < PPU_W * PPU_H && A[k] == B[k]; k++); printf("ref!=ref iter %d hdma=%d first diff pixel %d,%d\n", i, st.hdma, k % PPU_W, k / PPU_W); if (++bad >= 3) break; }
        }
        printf("selfcheck: %d states, %d non-deterministic\n", i, bad); return bad != 0;
    }
    printf("usage: fuzz fuzz N [seed] | fuzz dumps DIR ITERS | fuzz selfcheck N [seed]\n"); return 2;
}
