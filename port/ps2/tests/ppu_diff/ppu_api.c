#include <stdint.h>
#include <string.h>
#include <virtuappu.h>
#include <cpu/mode1.h>
#include "ppu_api.h"
#ifdef PPU_REF
#define RUN ref_run
#else
#define RUN new_run
#endif
static PpuState* sCur;
static void W16(int off, unsigned v) { sCur->io[off] = (uint8_t)v; sCur->io[off + 1] = (uint8_t)(v >> 8); }
static uint32_t H(uint32_t a, uint32_t b) { a ^= b * 2654435761u; a ^= a >> 15; a *= 2246822519u; a ^= a >> 13; return a; }
/* Deterministic HBlank-style IO writers, like the game's HDMA effects (wave scroll, fade ramps, window iris...). */
static void HdmaCb(int line) {
    uint32_t h = H(sCur->seed, (uint32_t)line);
    switch (sCur->hdma) {
        case 1: W16(0x14, (sCur->seed + line * 3) & 15); W16(0x18, (line >> 2) & 7); break;           /* BG1/BG2 hscroll wave */
        case 2: W16(0x54, (line >> 3) & 31); break;                                                  /* BLDY ramp */
        case 3: W16(0x40, ((line & 31) << 8) | (240 - (line & 63))); W16(0x44, 160 | ((line & 15) << 8)); break; /* WIN0H/V */
        case 4: { unsigned d = sCur->io[0] | (sCur->io[1] << 8); d ^= (h & 3) << 8; W16(0, d); } break; /* DISPCNT BG toggles */
        case 5: W16(0x50, h & 0x3FFF); W16(0x52, (h >> 14) & 0x1F1F); break;                         /* BLDCNT/BLDALPHA */
        case 6: { /* the callback rewrites OAM between scanlines: prefilter must stay off */
            int e = (int)((h >> 3) & 127);
            sCur->oam[e * 4] = (uint16_t)((sCur->oam[e * 4] & 0xFF00) | ((line + e) & 0xFF));
            sCur->oam[(e ^ 5) * 4] ^= 0x200; /* toggle hidden */
        } break;
        default: W16(0x10, h & 0x1FF); W16(0x12, (h >> 9) & 0x1FF); break;
    }
}
void RUN(PpuState* s, uint32_t* out) {
    VirtuaPPUMode1GbaMemory m = { s->io, s->vram, s->bgpal, s->objpal, s->oam };
    sCur = s;
    virtuappu_mode1_bind_gba_memory(&m);
    virtuappu_registers.frame_width = PPU_W;
    virtuappu_registers.frame_pitch = PPU_W;
    virtuappu_registers.mode = s->mode;
    virtuappu_mode1_pre_line_callback = s->hdma ? HdmaCb : NULL;
    virtuappu_mode1_bg2x_hdma_strobe = (s->strobe & 1) != 0;
    virtuappu_mode1_bg2y_hdma_strobe = (s->strobe & 2) != 0;
    virtuappu_render_frame();
    memcpy(out, virtuappu_frame_buffer, (size_t)PPU_W * PPU_H * 4);
}
