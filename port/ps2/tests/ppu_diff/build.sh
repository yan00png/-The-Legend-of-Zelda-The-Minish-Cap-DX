#!/usr/bin/env bash
# Differential test of the optimized software PPU (port/ppu/src) against the ORIGINAL one (ref/).
# Builds ppu_diff; the reference's exported virtuappu_* symbols are renamed ref_virtuappu_* so both link together.
#   ./build.sh && build/ppu_diff fuzz 20000 1          random states: every register, windows, blends, mosaic, affine, HDMA
#   build/ppu_diff selfcheck 400 1                      sanity: the reference is deterministic
#   build/ppu_diff dumps DIR 1500                       real captured state (io.bin vram.bin bgpal.bin objpal.bin oam.bin) + timing
# Env: CC (default gcc), CFLAGS_EXTRA (e.g. -m32), PICORI (tree root), OUT (build dir).
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
P="${PICORI:-$(cd "$HERE/../../../.." && pwd)}"
CC="${CC:-gcc}"
FL="${CFLAGS_EXTRA:-} -O2 -g -std=gnu11 -w -fno-strict-aliasing -fwrapv -fno-strict-overflow -funsigned-char -DPC_PORT -DNON_MATCHING -DUSE_HDMA -DUSA -DENGLISH -DREVISION=0 -DMODE1_GBA_WIDTH=240 -DTMC_PS2_HOSTTEST -include $P/port/ps2/tmc_ps2_target.h -I$P/include -I$P/port -I$P/port/ppu/include -I$HERE"
OUT="${OUT:-$HERE/build}"; mkdir -p "$OUT"; cd "$OUT"
$CC $FL -c "$HERE/ref/mode1.c" -o ref_mode1.o
$CC $FL -c "$HERE/ref/virtuappu.c" -o ref_virtuappu.o
nm -g --defined-only ref_mode1.o ref_virtuappu.o | awk '$3 ~ /^virtuappu_/ {print $3" ref_"$3}' | sort -u > map.txt
awk '{print "#define "$1" "$2}' map.txt > ref_rename.h
objcopy --redefine-syms=map.txt ref_mode1.o ref_mode1_r.o
objcopy --redefine-syms=map.txt ref_virtuappu.o ref_virtuappu_r.o
$CC $FL -include ref_rename.h -DPPU_REF -c "$HERE/ppu_api.c" -o ppu_api_ref.o
$CC $FL -c "$P/port/ppu/src/mode1.c" -o new_mode1.o
$CC $FL -c "$P/port/ppu/src/virtuappu.c" -o new_virtuappu.o
$CC $FL -c "$HERE/ppu_api.c" -o ppu_api_new.o
$CC $FL -c "$HERE/fuzz.c" -o fuzz.o
$CC ${CFLAGS_EXTRA:-} -o ppu_diff fuzz.o ppu_api_ref.o ppu_api_new.o ref_mode1_r.o ref_virtuappu_r.o new_mode1.o new_virtuappu.o -lm
echo "built $OUT/ppu_diff"
