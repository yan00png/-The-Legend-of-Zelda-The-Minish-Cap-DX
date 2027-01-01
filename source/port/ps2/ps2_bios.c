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
#include "port_ps2.h"
#include "gfx_backend.h"
#include "ps2_audio.h"
#include "ps2_menu.h"
#include "ps2_m4a.h"

extern void VBlankIntr(void);

/* The old software PPU is not used any more; kept so the startup code does not change. */
void Port_PS2_PpuBind(void) {}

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

/* ---- renderer ----
 * Everything is drawn natively by the layer renderer (gbarender.c + gfx_cache.c + backend_gs.c): the picture is built from
 * VRAM / OAM / palettes / IO registers with GS quads. There is no software PPU in the frame path. */
static unsigned sFramesTotal;

void Port_PS2_FrameStats(unsigned* total, unsigned* skipped) {
    *total = sFramesTotal;
    *skipped = 0;
}

/* draws one finished frame (the vsync inside BeEndFrame is the frame pacing) */
static void RenderAndPresent(uint32_t* tPpu, uint32_t* tPresent) {
    uint32_t a = Port_PS2_NowUs();
    sFramesTotal++;
    GbaRenderFrame(); /* ends with the GS flip + vsync */
    *tPpu = Port_PS2_NowUs() - a;
    *tPresent = 0;
}

/* menu: the game is frozen, draw the same picture again (the menu overlay is added by the backend's UI hook) */
void Port_PS2_Redraw(void) { GbaRenderFrame(); }

void Port_PS2_Invalidate(void) {}
int Port_PS2_HudGet(void) { return sHud; }
void Port_PS2_HudSet(int on) { sHud = on != 0; }
const char* Port_PS2_HudText(void) { return sHud ? HudString() : NULL; }
void Port_PS2_PerfUs(unsigned* frameUs, unsigned* logicUs, unsigned* ppuUs, unsigned* presentUs) {
    *frameUs = sUsF; *logicUs = sUsL; *ppuUs = sUsP; *presentUs = sUsU;
}

void VBlankIntrWait(void) {
    uint32_t t0 = Port_PS2_NowUs(), tPpu, tPresent;
    if (sPrevEntry) {
        sAccF += t0 - sPrevEntry;
        sAccL += t0 - sLastExit;
        sN++;
    }
    sPrevEntry = t0;

    RenderAndPresent(&tPpu, &tPresent);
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
            printf("PERF us/frame: F=%u L=%u P=%u U=%u  (frames: %u)\n", sUsF, sUsL, sUsP, sUsU, sFramesTotal);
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
    if (Port_PS2_MenuRequested()) {
        MenuRun();               /* Start+Select: game frozen here, picture stays on screen */
        sPrevEntry = 0;          /* do not count the time in the menu as a slow frame */
        *(vu16*)(gIoMem + REG_OFFSET_KEYINPUT) = 0x03FF;
    }
    if (Port_PS2_HudToggled())
        sHud ^= 1; /* overlay only: no re-render needed */
    VBlankIntr();
    sLastExit = Port_PS2_NowUs();
}
