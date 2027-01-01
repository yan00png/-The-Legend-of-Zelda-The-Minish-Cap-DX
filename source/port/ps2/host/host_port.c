/* Headless host stand-in for port_ps2.c, used only to validate the TMC_PS2 core configuration
 * (32-bit pointers, little-endian, ROM resident in RAM, no PC asset loader) without a PS2.
 * Build with gcc -m32.  Env: TMC_FRAMES=<n> run length, TMC_DUMP=<f1,f2,...> frames to write as PPM. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../port_ps2.h"
#include "../ps2_m4a.h"
#include "../ps2_audio.h"
#include "../gs_ppu.h"
#include "gs_model.h"
#include <virtuappu.h>
#include "port_m4a_backend.h"

extern unsigned char gIoMem[], gVram[], gBgPltt[], gObjPltt[], gOamMem[];
static unsigned sFrame;
static uint64_t sChain = 1469598103934665603ull;
extern void Port_PS2_FrameStats(unsigned* total, unsigned* skipped);
extern void Port_PS2_GsFrameStats(unsigned* gsFrames, unsigned* reasons);

/* GS PPU on the software GS model. Off by default (the video regression chain hashes the software PPU's own frames);
 *   TMC_GS=1      draw eligible frames with gs_ppu.c on the model (the hash then covers the model's 5-bit picture)
 *   TMC_GSDIFF=1  as TMC_GS, and render every GS frame in software too, requiring identical pictures (the real-game test)
 *   TMC_GSBIAS=0.5|0.0  where the model samples textures inside a pixel (both must pass) */
static GsPpuLayout sLay = { 0x000000, 0x020000, 0x050000, 0x070000, 0x090000 };
static int sGsOn, sGsDiff;
static unsigned long sDiffFrames, sDiffBadFrames, sDiffBadPixels;
static void HostSubmit(const uint64_t* q, uint32_t n) { GsModel_Submit(q, n); }
void Port_PS2_SubmitGif(const uint64_t* q, uint32_t n) { GsModel_Submit(q, n); }
int Port_PS2_GsPpuEnabled(void) { return sGsOn; }
void Port_PS2_SetGsPpu(int on) { sGsOn = on; }
int Port_PS2_GsToggled(void) { return 0; }
void Port_PS2_HostGsCheck(void) { /* called right after a frame was drawn by the GS PPU */
    static uint32_t hw[PS2_GBA_W * PS2_GBA_H];
    unsigned bad = 0;
    int x, y;
    if (!sGsDiff) return;
    GsModel_ReadT(sLay.t_addr, hw);
    virtuappu_render_frame(); /* software reference (HDMA is off for eligible frames, so no per-line callback is involved) */
    for (y = 0; y < PS2_GBA_H; y++)
        for (x = 0; x < PS2_GBA_W; x++) {
            uint32_t sw = virtuappu_frame_buffer[y * PS2_GBA_W + x], g = hw[y * PS2_GBA_W + x];
            if (((sw ^ g) & 0x00F8F8F8u) != 0) {
                if (bad == 0) fprintf(stderr, "[host-gs] frame %u: first mismatch at (%d,%d): software %06x  gs %06x\n", sFrame + 1, x, y, sw & 0xFFFFFF, g & 0xFFFFFF);
                bad++;
            }
        }
    sDiffFrames++;
    if (bad) { sDiffBadFrames++; sDiffBadPixels += bad; }
}
static void ReportAtExit(void) {
    unsigned t, k, g, r;
    Port_PS2_FrameStats(&t, &k);
    Port_PS2_GsFrameStats(&g, &r);
    fprintf(stderr, "[host] frames=%u skipped=%u chain=%016llx\n", t, k, (unsigned long long)sChain);
    if (sGsOn) {
        fprintf(stderr, "[host-gs] %u frames drawn by the GS PPU (software reasons seen: 0x%x), model: %lu quadwords, %lu primitives, %lu anomalies\n", g, r,
                GsModel_Quadwords, GsModel_Prims, GsModel_Anomalies);
        if (sGsDiff) fprintf(stderr, "[host-gs] compared %lu frames against the software PPU: %lu differ (%lu pixels)\n", sDiffFrames, sDiffBadFrames, sDiffBadPixels);
    }
}
static unsigned sMax = 900;
/* Audio (TMC_WAV=out.wav): runs the real m4a backend, pumps 400 frames at 24 kHz per video frame.
 * TMC_AUDIO_RATE=48000 selects 800 frames for byte-exact comparison with milestone 2.
 * Without TMC_WAV the backend stays uninitialised (silent), exactly like before, so the video chain is unchanged. */
static FILE* sWav;
static unsigned sAudioRate = PS2_AUDIO_RATE, sAudioFrames = PS2_AUDIO_RATE / 60;
static uint32_t sWavFrames, sWavNonZero, sWavClip;
static int sWavPeak;
static double sWavSq, sRenderMsSum, sRenderMsMax;
static void WavHeader(FILE* f, uint32_t frames) {
    uint32_t dataBytes = frames * 4, riff = 36 + dataBytes, rate = sAudioRate, byteRate = rate * 4, fmtLen = 16;
    uint16_t pcm = 1, ch = 2, align = 4, bits = 16;
    fseek(f, 0, SEEK_SET);
    fwrite("RIFF", 1, 4, f); fwrite(&riff, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f); fwrite(&fmtLen, 4, 1, f);
    fwrite(&pcm, 2, 1, f); fwrite(&ch, 2, 1, f); fwrite(&rate, 4, 1, f); fwrite(&byteRate, 4, 1, f);
    fwrite(&align, 2, 1, f); fwrite(&bits, 2, 1, f); fwrite("data", 1, 4, f); fwrite(&dataBytes, 4, 1, f);
}
static void WavClose(void) {
    if (!sWav) return;
    WavHeader(sWav, sWavFrames);
    fclose(sWav);
    sWav = NULL;
    fprintf(stderr, "[host-audio] frames=%u nonzero=%u peak=%d rms=%.1f clipped=%u dropped=%u\n", sWavFrames, sWavNonZero,
            sWavPeak, sWavFrames ? __builtin_sqrt(sWavSq / (2.0 * sWavFrames)) : 0.0, sWavClip, Port_PS2_M4A_Dropped());
    fprintf(stderr, "[host-audio] render per game frame (%u Hz, host): avg %.3f ms, max %.3f ms\n", sAudioRate, sRenderMsSum / (sWavFrames / (double)sAudioFrames), sRenderMsMax);
}
static double NowMs(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static void WavPump(void) {
    static int16_t buf[800 * 2];
    if (!sWav) return;
    double t0 = NowMs();
    Port_PS2_M4A_RenderS16(buf, sAudioFrames);
    double dt = NowMs() - t0;
    sRenderMsSum += dt; if (dt > sRenderMsMax) sRenderMsMax = dt;
    for (int i = 0; i < (int)sAudioFrames * 2; i++) {
        int v = buf[i], a = v < 0 ? -v : v;
        if (a) sWavNonZero++;
        if (a > sWavPeak) sWavPeak = a;
        if (a >= 32767) sWavClip++;
        sWavSq += (double)v * v;
    }
    fwrite(buf, sAudioFrames * 4, 1, sWav);
    sWavFrames += sAudioFrames;
}
static unsigned sDump[32];
static int sNDump;

int Port_PS2_Init(void) {
    const char* m = getenv("TMC_FRAMES");
    const char* d = getenv("TMC_DUMP");
    if (m) sMax = (unsigned)atoi(m);
    sGsDiff = getenv("TMC_GSDIFF") != NULL;
    sGsOn = sGsDiff || getenv("TMC_GS") != NULL;
    if (getenv("TMC_GSBIAS")) GsModel_SampleBias = atof(getenv("TMC_GSBIAS"));
    GsModel_Reset();
    GsPpu_Init(&sLay, HostSubmit);
    atexit(ReportAtExit);
    if (getenv("TMC_AUDIO_RATE") && atoi(getenv("TMC_AUDIO_RATE")) == 48000) sAudioRate = 48000;
    sAudioFrames = sAudioRate / 60;
    if (getenv("TMC_WAV")) {
        sWav = fopen(getenv("TMC_WAV"), "wb");
        if (sWav) { WavHeader(sWav, 0); Port_M4A_Backend_Init(sAudioRate); atexit(WavClose); }
    }
    while (d && *d && sNDump < 32) {
        sDump[sNDump++] = (unsigned)strtoul(d, (char**)&d, 10);
        if (*d == ',') d++;
    }
    return 0;
}

void Port_PS2_Present(const uint32_t* sw, int swChanged, const char* hud) {
    static uint32_t tbuf[PS2_GBA_W * PS2_GBA_H];
    const uint32_t* fb;
    (void)hud;
    sFrame++;
    WavPump();
    if (sw && swChanged && sGsOn) GsPpu_UploadSoftwareFrame(sw); /* keeps the model's target in step and exercises the upload path */
    if (sw) {
        fb = sw;
    } else {
        if (!sGsOn) exit(2);
        GsModel_ReadT(sLay.t_addr, tbuf);
        fb = tbuf;
    }
    for (int i = 0; i < PS2_GBA_W * PS2_GBA_H; i++) { sChain ^= fb[i]; sChain *= 1099511628211ull; }
    for (int i = 0; i < sNDump; i++) {
        if (sDump[i] == sFrame) {
            char name[64];
            snprintf(name, sizeof name, "frame_%04u.ppm", sFrame);
            FILE* f = fopen(name, "wb");
            fprintf(f, "P6\n%d %d\n255\n", PS2_GBA_W, PS2_GBA_H);
            for (int p = 0; p < PS2_GBA_W * PS2_GBA_H; p++) {
                uint32_t v = fb[p]; /* ABGR8888: R in the low byte */
                fputc(v & 0xFF, f); fputc((v >> 8) & 0xFF, f); fputc((v >> 16) & 0xFF, f);
            }
            fclose(f);
        }
    }
    {
        const char* r = getenv("TMC_RAWDUMP");
        if (r && (unsigned)atoi(r) == sFrame) {
            FILE* f;
            f = fopen("io.bin", "wb");   fwrite(gIoMem, 1, 0x400, f);   fclose(f);
            f = fopen("vram.bin", "wb"); fwrite(gVram, 1, 0x18000, f);  fclose(f);
            f = fopen("bgpal.bin", "wb");fwrite(gBgPltt, 1, 0x200, f);  fclose(f);
            f = fopen("objpal.bin","wb");fwrite(gObjPltt, 1, 0x200, f); fclose(f);
            f = fopen("oam.bin", "wb");  fwrite(gOamMem, 1, 0x400, f);  fclose(f);
        }
    }
    if (sFrame >= sMax) { fprintf(stderr, "[host] reached frame %u, stopping\n", sFrame); exit(0); }
}

/* Scripted pad: walk the menus (START/A), then keep advancing text (A) and wander with the D-pad. */
uint16_t Port_PS2_PadPoll(void) {
    uint16_t keys = 0x03FF;
    unsigned f = sFrame;
    if (f >= 600 && f < 5400) {
        unsigned ph = (f / 12) % 10;
        if (ph == 0) keys &= (uint16_t)~PS2_KEY_START;
        if (ph == 3 || ph == 6) keys &= (uint16_t)~PS2_KEY_A;
    } else if (f >= 5400) {
        unsigned ph = (f / 60) % 8;
        if (ph == 0 || ph == 1) keys &= (uint16_t)~PS2_KEY_UP;
        if (ph == 2 || ph == 3) keys &= (uint16_t)~PS2_KEY_RIGHT;
        if (ph == 4 || ph == 5) keys &= (uint16_t)~PS2_KEY_DOWN;
        if (ph == 6 || ph == 7) keys &= (uint16_t)~PS2_KEY_LEFT;
        if ((f % 40) < 4) keys &= (uint16_t)~PS2_KEY_A;
    }
    return keys;
}

/* ---- stand-ins for the memory card / timer / HUD APIs of port_ps2.c ---- */
int Port_PS2_McReady(void) { return 0; }
void Port_PS2_SetSaveWarning(int on) {
    static int last = -1;
    if (on != last) { fprintf(stderr, "[host] save warning marker %s\n", on ? "ON" : "off"); last = on; }
}
uint32_t Port_PS2_NowUs(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((unsigned long)ts.tv_sec * 1000000ul + (unsigned long)ts.tv_nsec / 1000ul);
}
int Port_PS2_HudToggled(void) {
    static int done;
    if (!done && getenv("TMC_HUD")) { done = 1; return 1; }
    return 0;
}

void Port_PS2_AudioGetStats(Ps2AudioStats* stats) {
    if (!stats) return;
    memset(stats, 0, sizeof(*stats));
    stats->state = sWav != NULL; stats->sampleRate = sAudioRate;
    stats->renderMaxUs = (uint32_t)(sRenderMsMax * 1000.0);
}

/* port menu: not part of the host check */
#include "../ps2_menu.h"
int Port_PS2_MenuRequested(void) { return 0; }
void MenuRun(void) {}
void MenuCfgLoad(void) {}
void MenuCfgSave(void) {}
void Port_PS2_SetBaseDir(const char* d) { (void)d; }
