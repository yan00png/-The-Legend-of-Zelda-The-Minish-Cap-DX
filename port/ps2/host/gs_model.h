/* A small software model of the PS2 Graphics Synthesizer, enough to execute the exact GIF packets gs_ppu.c emits:
 * GIF tags (PACKED A+D, REGLIST, IMAGE), host->local transfers (CT32/CT16/T8/T4), CLUT load (CSM1, CT32), textured and
 * flat SPRITE primitives with nearest sampling, alpha test, and CT32/CT16 frame-buffer writes (16-bit buffers keep the
 * top 5 bits). It is a test oracle for packet CONTENT, not a hardware emulator: VRAM is linear (no page/block swizzle).
 * Anything the real GS would do differently from what the code assumes is listed in README (GS assumptions). */
#ifndef GS_MODEL_H
#define GS_MODEL_H

#include <stdint.h>

void GsModel_Reset(void);
void GsModel_Submit(const uint64_t* qwords, uint32_t qwc);
/* PSMCT16 buffer (stride 256) at byte address t_addr -> 240x160 ABGR8888 (5-bit channels << 3, alpha 0xFF) */
void GsModel_ReadT(uint32_t t_addr, uint32_t* abgr);

/* Where the GS samples a texture inside a pixel: 0.5 = pixel centre (documented), 0.0 = pixel corner. The renderer is
 * designed to be exact for both; tests run both. */
extern double GsModel_SampleBias;
extern unsigned long GsModel_Quadwords, GsModel_Prims, GsModel_Pixels, GsModel_Anomalies;

#endif
