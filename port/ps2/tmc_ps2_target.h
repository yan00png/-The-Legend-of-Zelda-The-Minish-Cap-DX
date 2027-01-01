/* Force-included (-include) into every translation unit of the PS2 build.
 * Keeps the diff against Project Picori tiny: we reuse its "console" configuration
 * (TMC_N64: no SDL, 32-bit pointers, ROM-resident data, GBA-size PPU buffers) and
 * undo only what is specific to the big-endian N64. */
#ifndef TMC_PS2_TARGET_H
#define TMC_PS2_TARGET_H
#define TMC_PS2 1
#ifndef TMC_N64
#define TMC_N64 1        /* inherit the repo's no-SDL / 32-bit console configuration */
#endif
#define TMC_NATIVE_LE 1  /* EE is little-endian like the GBA: skip N64 byte-swap fixups */
#define TMC_ROM_IN_RAM 1 /* whole ROM is malloc'd; gMapData stays a pointer into gRomData */
/* Window of plausible host pointers (src/collision.c, Port_IsValidHostPtr). EE RAM is [0, 32 MB) and the
 * GBA address space starts at 0x02000000, so a pointer >= 0x02000000 is a leaked raw GBA address.
 * The x86-32 validation harness (TMC_PS2_HOSTTEST) lives anywhere below the kernel split instead. */
#ifdef TMC_PS2_HOSTTEST
#define PORT_HOSTPTR_LO 0x00010000u
#define PORT_HOSTPTR_HI 0xC0000000u
#else
#define PORT_HOSTPTR_LO 0x00010000u
#define PORT_HOSTPTR_HI 0x02000000u
#endif
#endif
