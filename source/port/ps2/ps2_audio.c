/* audsrv/SPU2 streaming. Only this worker renders PCM; the game enqueues m4a
 * commands. Startup MUST send a block before waiting for queue space:
 * set_format leaves only half the ring free and the stopped reader cannot
 * advance until play_audio is called. Waiting for 60% free first deadlocks. */
#include <audsrv.h>
#include <kernel.h>
#include <loadfile.h>
#include <sifrpc.h>
#include <sbv_patches.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <tamtypes.h>

#include "port_m4a_backend.h"
#include "ps2_audio.h"
#include "ps2_m4a.h"

extern unsigned char audsrv_irx[], libsd_irx[];
extern unsigned int size_audsrv_irx, size_libsd_irx;
extern void* _gp;
extern uint32_t Port_PS2_NowUs(void);

#define PS2_AUDSRV_RPC_ID 0x870884e

static uint8_t sAudioStack[128 * 1024] __attribute__((aligned(16)));
static int16_t sAudioBuf[PS2_AUDIO_MAX_CHUNK_FRAMES * 2] __attribute__((aligned(64)));
static int sWaitBytes, sChunkFrames, sChunkBytes;
static volatile Ps2AudioStats sStats;
static volatile int sVolPct = 100, sMono; /* menu: master volume 0..100, mono downmix */

void Port_PS2_AudioSetVolume(int pct) { sVolPct = pct < 0 ? 0 : pct > 100 ? 100 : pct; }
void Port_PS2_AudioSetMono(int on) { sMono = on != 0; }

/* master volume + mono applied to the mixed block just before it goes to audsrv */
static void ApplyOutput(int16_t* b, int frames) {
    const int vol = sVolPct, mono = sMono;
    if (vol >= 100 && !mono) return;
    for (int i = 0; i < frames; i++) {
        int l = b[2 * i], r = b[2 * i + 1];
        if (mono) l = r = (l + r) / 2;
        b[2 * i] = (int16_t)(l * vol / 100);
        b[2 * i + 1] = (int16_t)(r * vol / 100);
    }
}

void Port_PS2_AudioGetStats(Ps2AudioStats* stats) {
    if (stats) *stats = sStats; /* diagnostic snapshot, each field is one EE word */
}

static void AudioThread(void* arg) {
    unsigned failures = 0;
    int offset = 0, haveBuffer = 0;
    (void)arg;
    for (;;) {
        int r = audsrv_wait_audio(haveBuffer ? sChunkBytes - offset : sWaitBytes);
        if (r != AUDSRV_ERR_NOERROR) {
            sStats.errors++;
            if (++failures >= 8) break;
            continue;
        }
        if (!haveBuffer) {
            const uint32_t start = Port_PS2_NowUs();
            Port_PS2_M4A_RenderS16(sAudioBuf, (uint32_t)sChunkFrames);
            ApplyOutput(sAudioBuf, sChunkFrames);
            const uint32_t elapsed = Port_PS2_NowUs() - start;
            sStats.renderLastUs = elapsed;
            if (elapsed > sStats.renderMaxUs) sStats.renderMaxUs = elapsed;
            if (elapsed > 10666u) sStats.deadlineMisses++;
            haveBuffer = 1;
        }
        /* audsrv copies to its aligned RPC buffer and performs cache handling.
         * Flushing this source separately would write back the same PCM twice. */
        r = audsrv_play_audio((const char*)sAudioBuf + offset, sChunkBytes - offset);
        if (r <= 0 || r > sChunkBytes - offset) {
            sStats.errors++;
            if (++failures >= 8) break;
            /* Keep the pending block, including when zero bytes were sent. */
        } else {
            offset += r;
            failures = 0;
            if (offset == sChunkBytes) {
                offset = 0;
                haveBuffer = 0;
                sStats.buffers++;
            } else {
                sStats.shortWrites++;
            }
        }
    }
    sStats.state = -7;
    Port_M4A_Backend_Shutdown();
    audsrv_stop_audio();
    printf("[AUDIO] stream stopped after repeated RPC failures\n");
    ExitDeleteThread();
}

static void BusyDelay(void) {
    volatile unsigned i;
    for (i = 0; i < 2000000u; i++) {}
}

static int InitFailure(int stage, int haveAudsrv) {
    sStats.state = stage;
    Port_M4A_Backend_Shutdown();
    if (haveAudsrv) audsrv_quit();
    return stage;
}

int Port_PS2_AudioInit(void) {
    int id, ret = 0, i, bound = 0;
    SifRpcClientData_t cd;
    audsrv_fmt_t fmt;
    ee_thread_t th;
    ee_thread_status_t st;
    int me = GetThreadId();
    int mainPrio = 64, audioPrio;

    if (sStats.state == 1) return 0;
    memset((void*)&sStats, 0, sizeof(sStats));
    /* Original retail LOADFILE does not expose LoadModuleBuffer over RPC.
     * Launchers sometimes patch it themselves, but a standalone ELF must too. */
    ret = sbv_patch_enable_lmb();
    if (ret < 0) printf("[AUDIO] LOADFILE patch returned %d; checking module/RPC availability\n", ret);

    id = SifLoadModule("rom0:LIBSD", 0, NULL);
    if (id < 0) {
        id = SifExecModuleBuffer(libsd_irx, size_libsd_irx, 0, NULL, &ret);
        if (id < 0 || ret == 1)
            printf("[AUDIO] libsd load: id=%d result=%d\n", id, ret);
    }
    id = SifExecModuleBuffer(audsrv_irx, size_audsrv_irx, 0, NULL, &ret);
    if (id < 0 || ret == 1)
        printf("[AUDIO] audsrv load: id=%d result=%d\n", id, ret);

    memset(&cd, 0, sizeof(cd));
    for (i = 0; i < 60 && !bound; i++) {
        if (SifBindRpc(&cd, PS2_AUDSRV_RPC_ID, 0) >= 0 && cd.server != NULL) bound = 1;
        else BusyDelay();
    }
    if (!bound) {
        printf("[AUDIO] audsrv RPC server not found\n");
        return InitFailure(-1, 0);
    }
    if (audsrv_init() != 0) {
        printf("[AUDIO] init failed: %s\n", audsrv_get_error_string());
        return InitFailure(-2, 0);
    }
    audsrv_stop_audio(); /* also handles an audsrv instance inherited from a launcher */
    fmt.freq = PS2_AUDIO_RATE;
    fmt.bits = 16;
    fmt.channels = 2;
    if (audsrv_set_format(&fmt) != AUDSRV_ERR_NOERROR) {
        fmt.freq = PS2_AUDIO_FALLBACK_RATE;
        if (audsrv_set_format(&fmt) != AUDSRV_ERR_NOERROR) {
            printf("[AUDIO] format failed: %s\n", audsrv_get_error_string());
            return InitFailure(-3, 1);
        }
    }
    sStats.sampleRate = (uint32_t)fmt.freq;
    sChunkFrames = 512 * fmt.freq / 48000;
    sChunkBytes = sChunkFrames * 4;
    sWaitBytes = sChunkBytes * (10 - PS2_AUDIO_QUEUE_FEEDS);
    if (audsrv_set_volume(MAX_VOLUME) != AUDSRV_ERR_NOERROR)
        return InitFailure(-3, 1);
    if (!Port_M4A_Backend_Init((uint32_t)fmt.freq)) return InitFailure(-4, 1);

    /* Prime BEFORE the high-water wait. With playing=false the ring has
     * five feeds free, whereas sWaitBytes asks for six. */
    memset(sAudioBuf, 0, sizeof(sAudioBuf));
    if (audsrv_play_audio((const char*)sAudioBuf, sChunkBytes) != sChunkBytes) {
        printf("[AUDIO] failed to prime stream\n");
        return InitFailure(-7, 1);
    }

    if (ReferThreadStatus(me, &st) >= 0) mainPrio = st.current_priority;
    if (mainPrio < 16) {
        ChangeThreadPriority(me, 40);
        mainPrio = 40;
    }
    audioPrio = mainPrio > 8 ? mainPrio - 8 : 1;
    memset(&th, 0, sizeof(th));
    th.func = (void*)AudioThread;
    th.stack = sAudioStack;
    th.stack_size = sizeof(sAudioStack);
    th.gp_reg = &_gp;
    th.initial_priority = audioPrio;
    id = CreateThread(&th);
    if (id < 0) return InitFailure(-5, 1);
    sStats.state = 1;
    ret = StartThread(id, NULL);
    if (ret < 0) {
        DeleteThread(id);
        return InitFailure(-6, 1);
    }
    printf("[AUDIO] streaming: %d Hz stereo, %d frames/block, prio %d, queue ~43-53 ms\n",
           fmt.freq, sChunkFrames, audioPrio);
    return 0;
}
