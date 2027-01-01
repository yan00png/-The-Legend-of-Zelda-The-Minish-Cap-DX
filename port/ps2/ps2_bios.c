/* PS2 replacement for the SDL/ImGui frame loop of port_bios.c (VBlankIntrWait).
 * The portable BIOS calls (LZ77, CpuSet, Div, ...) stay in port_bios.c.
 * Chooses, per frame, between the GS PPU (gs_ppu.c: the GS draws the GBA picture from VRAM/OAM/palettes) and the software PPU
 * (reference, handles every case), and hosts a tiny performance HUD (toggle: L3) because the EE cannot be profiled from outside. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "global.h"
#include "main.h"
#include "gba/io_reg.h"
#include "port_gba_mem.h"
#include "port_hdma.h"
#include <cpu/mode1.h>
#include <virtuappu.h>
#include "port_ps2.h"
#include "gs_ppu.h"
#include "ps2_audio.h"
#include "ps2_m4a.h"
#ifdef TMC_PS2_HOSTTEST
extern void Port_PS2_HostGsCheck(void);
#endif

extern void VBlankIntr(void);

/* Same binding port_ppu.cpp does in Port_PPU_Init(): point the PPU at the engine's GBA memory. */
void Port_PS2_PpuBind(void) {
    VirtuaPPUMode1GbaMemory memory = {
        gIoMem, gVram, gBgPltt, gObjPltt, gOamMem,
    };
    virtuappu_mode1_bind_gba_memory(&memory);
    virtuappu_registers.frame_width = PS2_GBA_W;
    virtuappu_registers.frame_pitch = MODE1_GBA_WIDTH;
    virtuappu_registers.mode = 1;
}

/* ---- performance HUD: F = frame period, L = game logic, P = PPU render, U = present (includes the vsync wait) ----
 * The text is drawn by Port_PS2_Present as GS rectangles over the picture (it is no longer baked into the PPU buffer). */
static int sHud;
static uint32_t sPrevEntry, sLastExit, sAccF, sAccL, sAccP, sAccU, sN;
static unsigned sShowF, sShowL, sShowP, sShowU;
static unsigned sUsF, sUsL, sUsP, sUsU; /* same averages in microseconds (console log) */

static void HudNum(char** p, unsigned v) { /* fixed width (3): the HUD box always covers the same pixels */
    if (v > 999)
        v = 999;
    *(*p)++ = v >= 100 ? (char)('0' + v / 100) : ' ';
    *(*p)++ = v >= 10 ? (char)('0' + (v / 10) % 10) : ' ';
    *(*p)++ = (char)('0' + v % 10);
}

static const char* HudString(void) {
    static char buf[40];
    char* p = buf;
    *p++ = 'F'; HudNum(&p, sShowF);
    *p++ = ' '; *p++ = 'L'; HudNum(&p, sShowL);
    *p++ = ' '; *p++ = 'P'; HudNum(&p, sShowP);
    *p++ = ' '; *p++ = 'U'; HudNum(&p, sShowU);
    *p = '\0';
    return buf;
}

/* ---- skip the (expensive) software PPU when nothing it reads has changed since the last rendered frame ----
 * Output is identical by construction: same inputs -> same picture. Only used when no HDMA is running (HDMA
 * rewrites registers per scanline from tables we do not snapshot). Disable with TMC_NOSKIP=1 on the host. */
static uint8_t sPrevIo[0x60] __attribute__((aligned(64)));
static uint8_t sPrevPal[0x400] __attribute__((aligned(64)));
static uint8_t sPrevOam[0x400] __attribute__((aligned(64)));
static uint8_t sPrevVram[0x18000] __attribute__((aligned(64)));
static int sHavePrev, sNoSkip = -1;
static unsigned sFramesTotal, sFramesSkipped, sFramesGs;
static int sPicInSw = 1, sSwFresh; /* where the picture in the GS target came from / is the software frame new */
static uint32_t sSwReasons;

/* Word/doubleword loops: the EE libc memcmp/memcpy are not worth trusting for 100 KB per frame. Falls back to the
 * libc versions if a buffer is not 8-byte aligned. n is a multiple of 8. */
static int Eq64(const void* a, const void* b, unsigned n) {
    if ((((uintptr_t)a | (uintptr_t)b) & 7u) != 0u)
        return memcmp(a, b, n) == 0;
    {
        const uint64_t* x = (const uint64_t*)a;
        const uint64_t* y = (const uint64_t*)b;
        unsigned i;
        for (i = 0; i < n / 8u; i++)
            if (x[i] != y[i])
                return 0;
    }
    return 1;
}
static void Cp64(void* d, const void* s, unsigned n) {
    if ((((uintptr_t)d | (uintptr_t)s) & 7u) != 0u) {
        memcpy(d, s, n);
        return;
    }
    {
        uint64_t* x = (uint64_t*)d;
        const uint64_t* y = (const uint64_t*)s;
        unsigned i;
        for (i = 0; i < n / 8u; i++)
            x[i] = y[i];
    }
}

static int Eq32x1(const uint8_t* a, const uint8_t* b) { /* IO bytes 0x00-0x03 (DISPCNT + its unused half) */
    return a[0] == b[0] && a[1] == b[1] && a[2] == b[2] && a[3] == b[3];
}

static int FrameUnchanged(void) {
    if (sNoSkip < 0) {
        const char* e = getenv("TMC_NOSKIP");
        sNoSkip = (e && *e && *e != '0');
    }
    if (sNoSkip || !sHavePrev || port_hdma_has_active_channels())
        return 0;
    /* Cheapest first (IO video regs, OAM, palettes), the 96 KB VRAM last. IO 0x00-0x57 = DISPCNT, BG control/scroll/
     * affine, windows, mosaic, blending; the rest (sound, DMA, timers, KEYINPUT, IRQ) never reaches the picture.
     * DISPSTAT/VCOUNT (0x04-0x07) are rewritten every frame: skip them. */
    return Eq32x1(gIoMem, sPrevIo) &&
           Eq64(gIoMem + 0x08, sPrevIo + 0x08, 0x50) && Eq64(gOamMem, sPrevOam, 0x400) &&
           Eq64(gBgPltt, sPrevPal, 0x200) && Eq64(gObjPltt, sPrevPal + 0x200, 0x200) && Eq64(gVram, sPrevVram, 0x18000);
}

static void RememberFrameInputs(void) {
    Cp64(sPrevIo, gIoMem, 0x58);
    Cp64(sPrevPal, gBgPltt, 0x200);
    Cp64(sPrevPal + 0x200, gObjPltt, 0x200);
    Cp64(sPrevOam, gOamMem, 0x400);
    Cp64(sPrevVram, gVram, 0x18000);
    sHavePrev = 1;
}

void Port_PS2_GsFrameStats(unsigned* gsFrames, unsigned* reasons) {
    *gsFrames = sFramesGs;
    *reasons = sSwReasons;
}

void Port_PS2_FrameStats(unsigned* total, unsigned* skipped) {
    *total = sFramesTotal;
    *skipped = sFramesSkipped;
}

static void RenderAndPresent(uint32_t* tPpu, uint32_t* tPresent, int* tChanged) {
    u16 dispcnt = (u16)(gIoMem[0x00] | (gIoMem[0x01] << 8));
    uint32_t a, b, c;
    switch (dispcnt & 7) {
        case 1:
        case 2:
            virtuappu_registers.mode = 2;
            break;
        default:
            virtuappu_registers.mode = 1;
            break;
    }
    virtuappu_mode1_pre_line_callback = port_hdma_has_active_channels() ? port_hdma_step_line : NULL;
    virtuappu_mode1_bg2x_hdma_strobe = port_hdma_dest_overlaps(gIoMem + 0x28, gIoMem + 0x2C) != 0;
    virtuappu_mode1_bg2y_hdma_strobe = port_hdma_dest_overlaps(gIoMem + 0x2C, gIoMem + 0x30) != 0;
    a = Port_PS2_NowUs();
    sFramesTotal++;
    if (FrameUnchanged()) {
        sFramesSkipped++; /* the picture held by the GS (or virtuappu_frame_buffer) is still identical */
        *tChanged = 0;
    } else {
        int doneHw = 0;
        if (Port_PS2_GsPpuEnabled()) {
            GsPpuInputs gi = { gIoMem, gVram, (const uint8_t*)gBgPltt, (const uint8_t*)gObjPltt, (const uint8_t*)gOamMem,
                               port_hdma_has_active_channels() };
            uint32_t why = GsPpu_Classify(&gi);
            if (why == 0 && GsPpu_RenderFrame(&gi) == 0) {
                doneHw = 1;
                sFramesGs++;
#ifdef TMC_PS2_HOSTTEST
                Port_PS2_HostGsCheck(); /* TMC_GSDIFF: renders the same frame in software and compares */
#endif
            } else {
                sSwReasons |= why ? why : 0x8000u;
            }
        }
        if (!doneHw) {
            virtuappu_render_frame();
            sSwFresh = 1;
        }
        sPicInSw = !doneHw;
        RememberFrameInputs();
        *tChanged = 1;
    }
    b = Port_PS2_NowUs();
    Port_PS2_Present(sPicInSw ? virtuappu_frame_buffer : NULL, sSwFresh, sHud ? HudString() : NULL); /* blocks until vblank: this is the frame pacing */
    sSwFresh = 0;
    c = Port_PS2_NowUs();
    *tPpu = b - a;
    *tPresent = c - b;
}

void VBlankIntrWait(void) {
    uint32_t t0 = Port_PS2_NowUs(), tPpu, tPresent;
    int changed;
    if (sPrevEntry) {
        sAccF += t0 - sPrevEntry;
        sAccL += t0 - sLastExit;
        sN++;
    }
    sPrevEntry = t0;

    RenderAndPresent(&tPpu, &tPresent, &changed);
    sAccP += tPpu;
    sAccU += tPresent;
    if (sN >= 30) {
        sUsF = sAccF / sN;
        sUsL = sAccL / sN;
        sUsP = sAccP / sN;
        sUsU = sAccU / sN;
        sShowF = (sAccF / sN + 500) / 1000;
        sShowL = (sAccL / sN + 500) / 1000;
        sShowP = (sAccP / sN + 500) / 1000;
        sShowU = (sAccU / sN + 500) / 1000;
        if (sHud)
            printf("PERF us/frame: F=%u L=%u P=%u U=%u  (frames: %u total, %u skipped, %u by GS; software reasons so far 0x%x)\n", sUsF, sUsL, sUsP, sUsU, sFramesTotal, sFramesSkipped, sFramesGs, (unsigned)sSwReasons);
        if (sHud) {
            Ps2AudioStats stats;
            Port_PS2_AudioGetStats(&stats);
            printf("AUDIO state=%d rate=%u blocks=%u mix=%u us max=%u us late=%u errors=%u short=%u dropped=%u\n",
                   stats.state, stats.sampleRate, stats.buffers, stats.renderLastUs, stats.renderMaxUs,
                   stats.deadlineMisses, stats.errors, stats.shortWrites, Port_PS2_M4A_Dropped());
        }
        sAccF = sAccL = sAccP = sAccU = 0;
        sN = 0;
    }

    port_hdma_vblank_reset();
    *(vu16*)(gIoMem + REG_OFFSET_KEYINPUT) = Port_PS2_PadPoll();
    if (Port_PS2_HudToggled())
        sHud ^= 1; /* overlay only: no re-render needed */
    if (Port_PS2_GsToggled()) {
        extern void Port_PS2_SetGsPpu(int on);
        Port_PS2_SetGsPpu(!Port_PS2_GsPpuEnabled());
        sHavePrev = 0; /* redraw the current picture with the other path */
        printf("PPU: %s\n", Port_PS2_GsPpuEnabled() ? "GS (hardware)" : "software");
    }
    VBlankIntr();
    sLastExit = Port_PS2_NowUs();
}
