#include <tamtypes.h>
#include <kernel.h>
#include <sifrpc.h>
#include <loadfile.h>
#include <libpad.h>
#include <libmc.h>
#include <dmaKit.h>
#include <gsKit.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <unistd.h>
#include "port_ps2.h"
#include "ps2_audio.h"
#include "gs_ppu.h"

static GSGLOBAL *gGs;
static GSTEXTURE gTex; /* CT16 view of the picture target T in GS memory (see gs_ppu.h) */
static GsPpuLayout gLay;
static int gGsPpuOk, gGsPpuOn = 1, gGsToggleReq, gHudReq;
static char gPadArea[256] __attribute__((aligned(64)));
static int gPadOk;
static int gMcReady;
static int gSaveWarn;
static int gScaleMode; /* R3 toggles fit (nearest) <-> integer scale */
static int gSawL3, gSawR3, gSawChord; /* L3 / R3 / both pressed since the sticks were last released */

/* performance HUD font (3x5), drawn as GS rectangles over the picture */
static const uint8_t kFont[14][5] = {
    { 7, 5, 5, 5, 7 }, { 2, 6, 2, 2, 7 }, { 7, 1, 7, 4, 7 }, { 7, 1, 7, 1, 7 }, { 5, 5, 7, 1, 1 },
    { 7, 4, 7, 1, 7 }, { 7, 4, 7, 5, 7 }, { 7, 1, 2, 2, 2 }, { 7, 5, 7, 5, 7 }, { 7, 5, 7, 1, 7 },
    { 4, 4, 4, 4, 7 }, /* L */ { 7, 5, 7, 4, 4 }, /* P */ { 5, 5, 5, 5, 7 }, /* U */ { 7, 4, 7, 4, 4 }, /* F */
};

static void modules_init(void)
{
    /* rom0: modules exist on every PS2; no IOP reset so host:/ps2client keeps working.
     * A launcher may already have loaded some (the load then fails harmlessly): the init calls are the real checks. */
    SifLoadModule("rom0:SIO2MAN", 0, NULL);
    SifLoadModule("rom0:MCMAN", 0, NULL);
    SifLoadModule("rom0:MCSERV", 0, NULL);
    SifLoadModule("rom0:PADMAN", 0, NULL);
}

/* Writing mc0:/TMC/tmc.tmp is the real test of "can we save here"; libmc's own state is only informational. */
static int mc_probe(void)
{
    FILE *f = fopen("mc0:/TMC/tmc.tmp", "wb");
    int ok;
    if (!f) return 0;
    fputc(0x55, f);
    ok = (fclose(f) == 0);
    remove("mc0:/TMC/tmc.tmp");
    return ok;
}

static void mc_init(void)
{
    /* libmc's mcInit() spins forever when the MCSERV RPC server is not registered, so only call it after a
     * bounded bind check (an unfreezable boot matters more than a status line). */
    SifRpcClientData_t cd;
    int bound = 0;
    memset(&cd, 0, sizeof(cd));
    for (int i = 0; i < 10 && !bound; i++) {
        if (SifBindRpc(&cd, 0x80000400, 0) >= 0 && cd.server != 0) bound = 1;
        else gsKit_vsync_wait();
    }
    if (bound && mcInit(MC_TYPE_MC) >= 0) {
        int type = 0, freeKb = 0, fmt = 0, ret = -99;
        for (int i = 0; i < 2; i++) { /* the first query after init may only report "card changed" */
            mcGetInfo(0, 0, &type, &freeKb, &fmt);
            mcSync(0, NULL, &ret);
        }
        printf("PS2: memory card slot 1: result=%d type=%d free=%dKB format=%d\n", ret, type, freeKb, fmt);
    } else {
        printf("PS2: libmc not initialised (RPC server %s)\n", bound ? "bound, mcInit failed" : "not found");
    }
    mkdir("mc0:/TMC", 0777); /* fails harmlessly if it already exists */
    gMcReady = mc_probe();
    printf("PS2: mc0:/TMC writable: %s\n", gMcReady ? "yes" : "NO");
}

static int pad_init(void)
{
    if (padInit(0) != 1) return -1;
    if (!padPortOpen(0, 0, gPadArea)) return -1;
    for (int i = 0; i < 600 && padGetState(0, 0) != PAD_STATE_STABLE; i++)
        gsKit_vsync_wait();
    gPadOk = (padGetState(0, 0) == PAD_STATE_STABLE);
    return 0;
}

int Port_PS2_Init(void)
{
    SifInitRpc(0);

    dmaKit_init(D_CTRL_RELE_OFF, D_CTRL_MFD_OFF, D_CTRL_STS_UNSPEC, D_CTRL_STD_OFF, D_CTRL_RCYC_8, 1 << DMA_CHANNEL_GIF);
    dmaKit_chan_init(DMA_CHANNEL_GIF);

    gGs = gsKit_init_global();
    gGs->ZBuffering = GS_SETTING_OFF;
    gGs->DoubleBuffering = GS_SETTING_ON;
    gGs->PrimAlphaEnable = GS_SETTING_OFF;
    gGs->Dithering = GS_SETTING_OFF; /* the GS PPU relies on plain truncation to 5 bits when writing its 16-bit target */
    gsKit_init_screen(gGs);
    gsKit_mode_switch(gGs, GS_ONESHOT);

    /* GS memory for the picture pipeline. Render targets need 8 KB alignment: SYSBUFFER sizes are rounded up to pages. */
    gLay.t_addr = gsKit_vram_alloc(gGs, GSPPU_T_BYTES, GSKIT_ALLOC_SYSBUFFER);
    gLay.o_addr = gsKit_vram_alloc(gGs, GSPPU_O_BYTES, GSKIT_ALLOC_SYSBUFFER);
    gLay.atlas4_addr = gsKit_vram_alloc(gGs, GSPPU_ATLAS4_BYTES, GSKIT_ALLOC_SYSBUFFER);
    gLay.atlas8_addr = gsKit_vram_alloc(gGs, GSPPU_ATLAS8_BYTES, GSKIT_ALLOC_SYSBUFFER);
    gLay.clut_addr = gsKit_vram_alloc(gGs, GSPPU_CLUT_BYTES, GSKIT_ALLOC_SYSBUFFER);
    {
        int r = GsPpu_Init(&gLay, Port_PS2_SubmitGif);
        gGsPpuOk = r == 0;
        if (r < 0)
            printf("PS2: not enough GS memory for the picture buffers!\n");
        else
            GsPpu_ClearTarget(); /* black until the first frame */
        printf("PS2: GS PPU %s (T=%x O=%x atlas4=%x atlas8=%x clut=%x)\n",
               r == 0 ? "ready" : r > 0 ? "unavailable, software PPU only" : "NOT usable",
               (unsigned)gLay.t_addr, (unsigned)gLay.o_addr, (unsigned)gLay.atlas4_addr, (unsigned)gLay.atlas8_addr, (unsigned)gLay.clut_addr);
    }

    gTex.Width = PS2_GBA_W;
    gTex.Height = PS2_GBA_H;
    gTex.PSM = GS_PSM_CT16;               /* the GBA picture is 5 bits per channel; the GS reads it back as colour<<3 */
    gTex.Filter = GS_FILTER_NEAREST;      /* sharp pixels (no bilinear blur) */
    gTex.Mem = NULL;                      /* never uploaded from the EE: it already lives in GS memory */
    gTex.Vram = gLay.t_addr;

    modules_init();
    mc_init();
    Port_PS2_AudioInit(); /* non-fatal: without audsrv the game just runs silent */
    return pad_init();
}

void Port_PS2_SubmitGif(const uint64_t *qwords, uint32_t qwc)
{
    dmaKit_wait(DMA_CHANNEL_GIF, 0);                   /* gsKit's previous frame may still be streaming */
    dmaKit_send(DMA_CHANNEL_GIF, (void *)qwords, qwc); /* SyncDCache + normal-mode transfer */
    dmaKit_wait(DMA_CHANNEL_GIF, 0);                   /* the caller reuses its buffer as soon as we return */
}

int Port_PS2_GsPpuEnabled(void) { return gGsPpuOk && gGsPpuOn; }
void Port_PS2_SetGsPpu(int on) { gGsPpuOn = on != 0; }

int Port_PS2_GsToggled(void)
{
    int r = gGsToggleReq;
    gGsToggleReq = 0;
    return r;
}

static void HudRect(float ox, float oy, float scale, int x0, int y0, int x1, int y1, u64 color)
{
    gsKit_prim_sprite(gGs, ox + x0 * scale, oy + y0 * scale, ox + x1 * scale, oy + y1 * scale, 1, color);
}

/* Same box and glyphs the old framebuffer HUD drew (text at GBA pixel (2,2), 4 px per character), now as GS rectangles. */
static void DrawHud(const char *s, float ox, float oy, float scale)
{
    int len = (int)strlen(s), i, r, c;
    HudRect(ox, oy, scale, 1, 1, 2 + len * 4, 8, GS_SETREG_RGBAQ(0x00, 0x00, 0x00, 0x80, 0x00));
    for (i = 0; i < len; i++) {
        char ch = s[i];
        int g = (ch >= '0' && ch <= '9') ? ch - '0' : ch == 'L' ? 10 : ch == 'P' ? 11 : ch == 'U' ? 12 : ch == 'F' ? 13 : -1;
        if (g < 0) continue;
        for (r = 0; r < 5; r++) {
            for (c = 0; c < 3; c++) {
                int c0 = c;
                if (!((kFont[g][r] >> (2 - c)) & 1)) continue;
                while (c + 1 < 3 && ((kFont[g][r] >> (2 - (c + 1))) & 1)) c++; /* merge a horizontal run into one rectangle */
                HudRect(ox, oy, scale, 2 + i * 4 + c0, 2 + r, 2 + i * 4 + c + 1, 3 + r, GS_SETREG_RGBAQ(0xFF, 0xFF, 0xFF, 0x80, 0x00));
            }
        }
    }
}

void Port_PS2_Present(const uint32_t *sw, int swChanged, const char *hud)
{
    if (sw && swChanged)
        GsPpu_UploadSoftwareFrame(sw); /* software PPU picture -> GS target (5 bits per channel, like the GBA) */

    /* Fit the 3:2 GBA picture inside the current mode, letterboxed; R3 = whole-number scale (perfectly even pixels). */
    float sw_ = (float)gGs->Width, sh = (float)gGs->Height;
    float scale = sw_ / PS2_GBA_W;
    if (PS2_GBA_H * scale > sh) scale = sh / PS2_GBA_H;
    if (gScaleMode) { int k = (int)scale; if (k < 1) k = 1; scale = (float)k; }
    float w = PS2_GBA_W * scale, h = PS2_GBA_H * scale;
    float x = (float)(int)((sw_ - w) * 0.5f), y = (float)(int)((sh - h) * 0.5f);

    gsKit_clear(gGs, GS_SETREG_RGBAQ(0x00, 0x00, 0x00, 0x00, 0x00));
    gsKit_prim_sprite_texture(gGs, &gTex, x, y, 0.0f, 0.0f,
                              x + w, y + h, (float)PS2_GBA_W, (float)PS2_GBA_H,
                              1, GS_SETREG_RGBAQ(0x80, 0x80, 0x80, 0x80, 0x00));
    if (gSaveWarn) /* 8x8 red square, top-right: the save is NOT being persisted */
        HudRect(x, y, scale, PS2_GBA_W - 8, 0, PS2_GBA_W, 8, GS_SETREG_RGBAQ(0xFF, 0x00, 0x00, 0x80, 0x00));
    if (hud)
        DrawHud(hud, x, y, scale);
    gsKit_queue_exec(gGs);
    gsKit_sync_flip(gGs);
}

uint16_t Port_PS2_PadPoll(void)
{
    uint16_t keys = 0x03FF;
    struct padButtonStatus st;
    int l3 = 0, r3 = 0;
    if (!gPadOk || padGetState(0, 0) != PAD_STATE_STABLE || !padRead(0, 0, &st))
        return keys;

    uint16_t p = (uint16_t)~st.btns;      /* libpad: 0 = pressed -> invert */
    l3 = (p & PAD_L3) != 0;
    r3 = (p & PAD_R3) != 0;
    /* L3 = HUD, R3 = scale mode, L3+R3 together = GS PPU on/off. Decided when both are released, so pressing the two
     * "at once" (never exactly simultaneous) cannot also trigger the single-button actions. */
    if (l3) gSawL3 = 1;
    if (r3) gSawR3 = 1;
    if (l3 && r3) gSawChord = 1;
    if (!l3 && !r3 && (gSawL3 || gSawR3)) {
        if (gSawChord) gGsToggleReq = 1;
        else if (gSawL3) gHudReq = 1;
        else gScaleMode ^= 1;
        gSawL3 = gSawR3 = gSawChord = 0;
    }
    /* Nintendo-style: Circle = A (right), Cross = B (bottom). */
    if (p & PAD_CIRCLE) keys &= ~PS2_KEY_A;
    if (p & PAD_CROSS)  keys &= ~PS2_KEY_B;
    if (p & PAD_SELECT) keys &= ~PS2_KEY_SELECT;
    if (p & PAD_START)  keys &= ~PS2_KEY_START;
    if (p & PAD_RIGHT)  keys &= ~PS2_KEY_RIGHT;
    if (p & PAD_LEFT)   keys &= ~PS2_KEY_LEFT;
    if (p & PAD_UP)     keys &= ~PS2_KEY_UP;
    if (p & PAD_DOWN)   keys &= ~PS2_KEY_DOWN;
    if (p & PAD_R1)     keys &= ~PS2_KEY_R;
    if (p & PAD_L1)     keys &= ~PS2_KEY_L;
    return keys;
}

int Port_PS2_HudToggled(void)
{
    int r = gHudReq;
    gHudReq = 0;
    return r;
}

int Port_PS2_McReady(void) { return gMcReady; }

void Port_PS2_SetSaveWarning(int on) { gSaveWarn = on; }

uint32_t Port_PS2_NowUs(void)
{
    struct timespec ts;
    ts.tv_sec = 0; ts.tv_nsec = 0;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return (uint32_t)((unsigned long long)clock() * 1000000ull / CLOCKS_PER_SEC);
    return (uint32_t)((unsigned long)ts.tv_sec * 1000000ul + (unsigned long)ts.tv_nsec / 1000ul);
}
