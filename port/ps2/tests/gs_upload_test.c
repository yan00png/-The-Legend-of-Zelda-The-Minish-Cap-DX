/* Reuse the differential harness' memory and software oracle. */
#define main gs_fuzz_main_unused
#include "gsppu_fuzz.c"
#undef main
#include <assert.h>

static unsigned long sImageBytes;
static void CountAndSubmit(const uint64_t* q, uint32_t count) {
    unsigned at=0;
    while (at<count) {
        uint64_t tag=q[at*2];
        unsigned loops=tag&0x7fffu, flag=(tag>>58)&3u, regs=(tag>>60)&15u;
        if (!regs) regs=16;
        unsigned payload=flag==0 ? loops*regs : flag==1 ? (loops*regs+1)/2 : loops;
        if (flag==2) sImageBytes+=payload*16;
        at+=1+payload;
    }
    assert(at==count);
    GsModel_Submit(q,count);
}
int main(void) {
    VirtuaPPUMode1GbaMemory mem={gIoMem,gVram,gBgPltt,gObjPltt,gOamMem};
    GsPpuInputs in={gIoMem,gVram,(const uint8_t*)gBgPltt,(const uint8_t*)gObjPltt,(const uint8_t*)gOamMem,0};
    virtuappu_mode1_bind_gba_memory(&mem);
    virtuappu_registers.frame_width=240;virtuappu_registers.frame_pitch=MODE1_GBA_WIDTH;
    GsModel_Reset();GsPpu_Init(&sLayout,CountAndSubmit);
    W16(0,0x1140); /* BG0 + OBJ, 1D */
    W16(8,0x1001); /* map base 0x8000, priority 1 */
    for (unsigned i=0;i<128;i++) gOamMem[i*4]=0x200;
    gOamMem[0]=24;gOamMem[1]=24;gOamMem[2]=1000;
    for (unsigned i=0;i<1024;i++) gVram[0x8000+i*2]=1;
    memset(gVram+32,0x11,32);memset(gVram+0x10000+1000*32,0x11,32);
    gBgPltt[1]=gObjPltt[1]=31;gBgPltt[2]=31<<5;gObjPltt[3]=31<<10;
    assert(GsPpu_Classify(&in)==0 && GsPpu_RenderFrame(&in)==0);
    gVram[32]=0x22;gVram[0x10000+1000*32]=0x33;
    sImageBytes=0;
    assert(GsPpu_RenderFrame(&in)==0);
    RenderSoftware();GsModel_ReadT(sLayout.t_addr,sHw);
    assert(Compare("sparse upload",0)==0);
#ifndef LEGACY_GS_UPLOAD_TEST
    assert(sImageBytes==4096); /* two 16-row 4bpp bands; no untouched gap */
#endif
    printf("gs_upload_test: image_bytes=%lu pixels_equal=yes\n",sImageBytes);
    return 0;
}
