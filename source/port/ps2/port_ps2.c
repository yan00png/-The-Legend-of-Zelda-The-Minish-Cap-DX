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
#include "gfx_backend.h"
#include "gfx_cache.h"

static int gGsToggleReq, gHudReq;
static void UiHook(void);
static char gPadArea[256] __attribute__((aligned(64)));
static int gPadOk;
static int gMcReady;
static int gSaveWarn;
static void (*gOverlay)(void);                /* menu: drawn over the picture (GS rectangles) */
static int gMenuReq, gSawSS;                  /* Start+Select chord */
static char gBaseDir[200];
/* GBA A, B, L, R -> index in kPadBits (default: Circle, Cross, L1, R1) */
static uint8_t gPadMap[4] = { 0, 1, 4, 5 };
static const uint16_t kPadBits[8] = { PAD_CIRCLE, PAD_CROSS, PAD_SQUARE, PAD_TRIANGLE, PAD_L1, PAD_R1, PAD_L2, PAD_R2 };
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

    GfxCacheInit();                    /* layer buffers must exist before the video setup points GS textures at them */
    BeInit();                          /* GS video (backend_gs.c): sets up dmaKit and gsKit itself */
    BeSetUiHook(UiHook);
    modules_init();
    mc_init();
    Port_PS2_AudioInit(); /* non-fatal: without audsrv the game just runs silent */
    return pad_init();
}

/* menu UI: rectangle in a virtual 320x224 screen, alpha 128 = opaque */
void Port_PS2_UiRect(int x, int y, int w, int h, uint32_t rgb, int a)
{
    BeUiRect(x, y, w, h, (int)((rgb >> 16) & 255), (int)((rgb >> 8) & 255), (int)(rgb & 255), a);
}

void Port_PS2_SetOverlay(void (*f)(void)) { gOverlay = f; }

/* performance HUD text and the red "save not persisted" marker, in the same virtual 320x224 space as the menu */
static void DrawHud(const char *s)
{
    int len = (int)strlen(s), i, r, c;
    Port_PS2_UiRect(2, 2, 2 + len * 8, 12, 0x000000, 128);
    for (i = 0; i < len; i++) {
        char ch = s[i];
        int g = (ch >= '0' && ch <= '9') ? ch - '0' : ch == 'L' ? 10 : ch == 'P' ? 11 : ch == 'U' ? 12 : ch == 'F' ? 13 : -1;
        if (g < 0) continue;
        for (r = 0; r < 5; r++) {
            for (c = 0; c < 3; c++) {
                int c0 = c;
                if (!((kFont[g][r] >> (2 - c)) & 1)) continue;
                while (c + 1 < 3 && ((kFont[g][r] >> (2 - (c + 1))) & 1)) c++;
                Port_PS2_UiRect(4 + i * 8 + c0 * 2, 4 + r * 2, (c - c0 + 1) * 2, 2, 0xFFFFFF, 128);
            }
        }
    }
}

static void UiHook(void)
{
    const char *hud = Port_PS2_HudText();
    if (gOverlay) gOverlay();
    if (hud) DrawHud(hud);
    if (gSaveWarn) Port_PS2_UiRect(320 - 10, 0, 10, 10, 0xFF0000, 128);   /* the save is NOT being persisted */
}

void Port_PS2_ApplyVideo(int mode, int aspect, int size, int fx, int color)
{
    BeSetVideoMode(mode, aspect, 0);
    BeSetVideo(size, 0);
    BeSetScreenFx(fx);
    BeSetColorFx(color);
}

uint16_t Port_PS2_PadPoll(void)
{
    uint16_t keys = 0x03FF;
    struct padButtonStatus st;
    int l3 = 0, r3 = 0;
#ifdef TMC_AUTOPLAY
    {   /* teste sem controle: aperta Start/A em ciclo ate chegar no jogo, depois anda */
        static int f;
        int ph = f % 90; f++;
        if (f < AUTO_WALK) { if (ph < 4) keys &= ~PS2_KEY_START; else if (ph >= 45 && ph < 49) keys &= ~PS2_KEY_A; return keys; }
#ifdef TEST_WARP_ROOM
        { extern int Port_TestForceWarp(unsigned char,unsigned char);
          static int done; if (!done) { if (f > AUTO_WALK + 60 && Port_TestForceWarp(0x48, TEST_WARP_ROOM)) done = f; if ((f & 7) < 3) keys &= ~PS2_KEY_A; return keys; }
          if (f > done + 200 && (f & 7) < 3) keys &= ~PS2_KEY_A; return keys; }
#endif
        { int t = f - AUTO_WALK, d = -1;   /* sai da casa (baixo, direita, baixo) e depois anda pela cidade */
          if (t < 70) d = 1; else if (t < 175) d = 0; else if (t < 330) d = 1; else d = ((t - 330) / 200) % 4 == 0 ? 0 : ((t - 330) / 200) % 4 == 1 ? 1 : ((t - 330) / 200) % 4 == 2 ? 0 : 3;
          keys &= ~(d == 0 ? PS2_KEY_RIGHT : d == 1 ? PS2_KEY_DOWN : d == 2 ? PS2_KEY_LEFT : PS2_KEY_UP); if (ph < 3) keys &= ~PS2_KEY_A; return keys; }
    }
#endif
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
        gSawL3 = gSawR3 = gSawChord = 0;
    }
    if (p & kPadBits[gPadMap[0]]) keys &= ~PS2_KEY_A;
    if (p & kPadBits[gPadMap[1]]) keys &= ~PS2_KEY_B;
    if (p & PAD_SELECT) keys &= ~PS2_KEY_SELECT;
    if (p & PAD_START)  keys &= ~PS2_KEY_START;
    if (p & PAD_RIGHT)  keys &= ~PS2_KEY_RIGHT;
    if (p & PAD_LEFT)   keys &= ~PS2_KEY_LEFT;
    if (p & PAD_UP)     keys &= ~PS2_KEY_UP;
    if (p & PAD_DOWN)   keys &= ~PS2_KEY_DOWN;
    if (p & kPadBits[gPadMap[3]]) keys &= ~PS2_KEY_R;
    if (p & kPadBits[gPadMap[2]]) keys &= ~PS2_KEY_L;
    /* Start+Select (not together with A+B: that is the game's soft reset) opens the port menu; the game never sees it. */
    {
        int ss = (p & PAD_START) && (p & PAD_SELECT) && ((keys & (PS2_KEY_A | PS2_KEY_B)) != 0);
        if (ss && !gSawSS) gMenuReq = 1;
        gSawSS = ss;
        if (gMenuReq) keys = 0x03FF;
    }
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

/* ---- menu support ---- */
int Port_PS2_MenuRequested(void) { int r = gMenuReq; gMenuReq = 0; return r; }
uint16_t Port_PS2_PadRaw(void)
{
    struct padButtonStatus st;
    if (!gPadOk || padGetState(0, 0) != PAD_STATE_STABLE || !padRead(0, 0, &st)) return 0;
    return (uint16_t)~st.btns;
}
uint8_t *Port_PS2_PadMap(void) { return gPadMap; }
int Port_PS2_PadChoices(void) { return 8; }
const char *Port_PS2_PadChoiceName(int i)
{
    static const char *const n[8] = { "CIRCLE", "CROSS", "SQUARE", "TRIANGLE", "L1", "R1", "L2", "R2" };
    return n[i & 7];
}
void Port_PS2_SetBaseDir(const char *d) { snprintf(gBaseDir, sizeof gBaseDir, "%s", d ? d : ""); }
/* where the menu settings live: memory card when it is writable, else next to the ELF */
const char *Port_PS2_CfgPath(void)
{
    static char p[240];
    if (gMcReady) snprintf(p, sizeof p, "mc0:/TMC/menu.cfg");
    else snprintf(p, sizeof p, "%smenu.cfg", gBaseDir);
    return p;
}
