/* Execute the actual EE streaming code against a deterministic audsrv model.
 * The model follows ps2sdk: set_format leaves readpos five feeds ahead;
 * stopped playback does not move readpos; play_audio starts it. */
#include <assert.h>
#include <setjmp.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "audio_mock/sdk_mock.h"
#include "port_m4a_backend.h"
#include "ps2_audio.h"

unsigned char audsrv_irx[16], libsd_irx[16];
unsigned int size_audsrv_irx = 16, size_libsd_irx = 16;
void* _gp;
static jmp_buf escape;
static void (*worker)(void*);
static int rate, feed, freeBytes, playing, patched, playCalls, renderCalls, quits;
static int fail24, failFormat, failCreate, failStart, shortWrite, zeroWrites, primeFail;
static int backendRate, shutdowns, waits, unsafeWaits, targetWrites, dataWrites;
static uint32_t now;

int sbv_patch_enable_lmb(void) { patched++; return 0; }
int SifLoadModule(const char* p, int n, const char* a) { (void)p;(void)n;(void)a; return 1; }
int SifExecModuleBuffer(void* p, unsigned n, unsigned m, const char* a, int* r) {
    (void)p;(void)n;(void)m;(void)a; *r=0; return 2;
}
int SifBindRpc(SifRpcClientData_t* c, unsigned id, int mode) {
    (void)mode; assert(id == 0x870884e); c->server=c; return 0;
}
int audsrv_init(void) { return 0; }
int audsrv_quit(void) { quits++; playing=0; return 0; }
int audsrv_stop_audio(void) { playing=0; return 0; }
int audsrv_set_format(audsrv_fmt_t* f) {
    if (failFormat || (fail24 && f->freq==24000)) return 1;
    assert(f->bits==16 && f->channels==2);
    rate=f->freq; feed=512*rate/48000*4; freeBytes=5*feed; return 0;
}
int audsrv_set_volume(int v) { assert(v==MAX_VOLUME); return 0; }
const char* audsrv_get_error_string(void) { return "injected test error"; }
int audsrv_wait_audio(int bytes) {
    waits++;
    if (!playing && bytes>freeBytes) { unsafeWaits++; return 1; }
    while (freeBytes<bytes) { assert(playing); freeBytes+=feed; }
    return 0;
}
int audsrv_play_audio(const char* p, int bytes) {
    playCalls++;
    if (primeFail) return 0;
    if (playCalls>1 && zeroWrites>0) { zeroWrites--; return 0; }
    playing=1;
    assert(bytes<=freeBytes && bytes>0);
    if (playCalls>1) {
        /* Every rendered block contains a serial number; a short/zero write
         * must retry that exact block, not render and discard the remainder. */
        for (int i=0;i<bytes;i++) assert((unsigned char)p[i]==(unsigned char)renderCalls);
        if (shortWrite) { bytes/=2; shortWrite=0; }
        dataWrites++;
    }
    freeBytes-=bytes;
    if (targetWrites && dataWrites>=targetWrites) longjmp(escape,1);
    return bytes;
}
int GetThreadId(void) { return 1; }
int ReferThreadStatus(int id, ee_thread_status_t* s) { (void)id; s->current_priority=64; return 0; }
int ChangeThreadPriority(int id, int p) { (void)id;(void)p; return 0; }
int CreateThread(ee_thread_t* t) { worker=(void(*)(void*))t->func; assert(t->initial_priority<64); return failCreate ? -1 : 2; }
int StartThread(int id, void* a) { (void)id;(void)a; return failStart ? -1 : 0; }
int DeleteThread(int id) { (void)id; return 0; }
void ExitDeleteThread(void) { longjmp(escape,2); }
void SyncDCache(void* p, void* q) { (void)p;(void)q; }
uint32_t Port_PS2_NowUs(void) { now+=100; return now; }
bool Port_M4A_Backend_Init(uint32_t r) { backendRate=r; return true; }
void Port_M4A_Backend_Shutdown(void) { shutdowns++; }
void Port_PS2_M4A_RenderS16(int16_t* p, uint32_t frames) {
    assert(frames==512u*(unsigned)rate/48000u);
    renderCalls++; memset(p, renderCalls, frames*4);
}

int main(int argc, char** argv) {
    const char* scenario=argc>1 ? argv[1] : "normal";
    fail24=!strcmp(scenario,"fallback");
    failFormat=!strcmp(scenario,"format-fail");
    failCreate=!strcmp(scenario,"create-fail");
    failStart=!strcmp(scenario,"start-fail");
    primeFail=!strcmp(scenario,"prime-fail");
    shortWrite=!strcmp(scenario,"partial");
    zeroWrites=!strcmp(scenario,"zero") ? 1 : !strcmp(scenario,"stream-fail") ? 20 : 0;
    int r=Port_PS2_AudioInit();
    assert(patched==1);
    if (failFormat||failCreate||failStart||primeFail) {
        assert(r<0 && quits==1 && shutdowns==1);
        Ps2AudioStats stats; Port_PS2_AudioGetStats(&stats); assert(stats.state==r);
    } else {
        assert(r==0 && playing && playCalls==1 && waits==0);
        assert(backendRate==(fail24 ? 48000 : 24000));
        targetWrites=zeroWrites==20 ? 0 : 12;
        int stopped=setjmp(escape);
        if (!stopped) worker(NULL);
        assert(unsafeWaits==0);
        Ps2AudioStats stats; Port_PS2_AudioGetStats(&stats);
        if (!targetWrites) { assert(stopped==2 && stats.state==-7 && stats.errors==8 && renderCalls==1); }
        else { assert(stopped==1 && renderCalls>=11 && stats.state==1); }
    }
    printf("audio_stream_test %s: PASS\n",scenario);
    return 0;
}
