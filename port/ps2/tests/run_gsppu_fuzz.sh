#!/bin/sh
# Builds and runs the GS-PPU differential fuzzer on the host (needs gcc-multilib). Run from the Picori root.
#   port/ps2/tests/run_gsppu_fuzz.sh [iterations] [seed]
set -e
OUT=${OUT:-build/gstest}
mkdir -p $OUT
CF="${CFLAGS_EXTRA--m32} -O1 -g -DTMC_PS2_HOSTTEST -DPC_PORT -DNON_MATCHING -DUSE_HDMA -DUSA -DENGLISH -DREVISION=0 -DMODE1_GBA_WIDTH=240 \
 -DTMC_PC_VERSION=\"ps2\" -DTMC_PORT_VERSION=\"ps2\" -DPORT_IGNORE_STATIC_ASSERTS -fno-strict-aliasing -fwrapv -fno-strict-overflow \
 -funsigned-char -std=gnu11 -w -include port/ps2/tmc_ps2_target.h -Iinclude -Ilibs -Iport -I. -Ibuild/USA -Iport/ppu/include -Iport/ps2"
${CC:-gcc} $CF -o $OUT/gsppu_fuzz port/ps2/tests/gsppu_fuzz.c port/ps2/gs_ppu.c port/ps2/host/gs_model.c \
    port/ppu/src/mode1.c port/ppu/src/virtuappu.c -lm
for bias in 0.5 0.0; do
  echo "== GS_BIAS=$bias"; GS_BIAS=$bias ${RUNNER:-} $OUT/gsppu_fuzz "${1:-2000}" "${2:-1}"
done
