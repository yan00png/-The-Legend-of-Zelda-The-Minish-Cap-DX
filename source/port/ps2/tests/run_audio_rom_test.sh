#!/bin/sh
# Run from the source root; ROM bytes remain external.
set -eu
ROM=${1:?Usage: port/ps2/tests/run_audio_rom_test.sh /path/to/tmc.gba [24000|48000]}
RATE=${2:-24000}
OUT=${OUT:-build/audio-test}
mkdir -p "$OUT"
${CXX:-c++} -std=gnu++20 -O2 -DAGBPLAY_SKIP_IDLE_TRACKS -DAGBPLAY_EXTERNAL_MIXDOWN -DAGBPLAY_UNITY_GAIN_BYPASS \
    -Ilibs/agbplay_core -Iport -Iport/ps2 port/ps2/tests/audio_rom_test.cpp \
    port/ps2/ps2_m4a.cpp libs/agbplay_core/*.cpp -o "$OUT/audio_rom_test"
"$OUT/audio_rom_test" "$ROM" "$RATE" "$OUT/songs-$RATE.csv"
