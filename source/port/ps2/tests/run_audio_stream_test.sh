#!/bin/sh
set -eu
OUT=${OUT:-build/audio-test}
mkdir -p "$OUT"
cc -std=gnu11 -O2 -Wall -Wextra -Werror -Iport/ps2/tests/audio_mock -Iport/ps2 -Iport \
    port/ps2/tests/audio_stream_test.c port/ps2/ps2_audio.c -o "$OUT/audio_stream_test"
for scenario in normal fallback format-fail create-fail start-fail prime-fail partial zero stream-fail; do
    "$OUT/audio_stream_test" "$scenario"
done
