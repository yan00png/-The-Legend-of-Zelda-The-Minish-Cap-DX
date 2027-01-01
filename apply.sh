#!/usr/bin/env bash
# usage: ./apply.sh /path/to/Project-Picori-checkout   (made against 999sian/tmc commit d377558, v0.9.6)
# Needs a clean checkout (the two patches are applied with git apply). PS2DEV toolchain: see README.
set -e
T="${1:?path to the Project Picori checkout}"
H="$(cd "$(dirname "$0")" && pwd)"
mkdir -p "$T/port" "$T/tools"
cp -r "$H/port/ps2" "$T/port/"
cp "$H/Makefile.ps2" "$H/Makefile.hostcheck" "$T/"
cp "$H/tools/gen_song_offsets.py" "$T/tools/"
# 1) milestone-1 patch (32-bit port + faster software PPU)  2) audio: idle-track skipping in the agbplay mixer (-DAGBPLAY_SKIP_IDLE_TRACKS only)
(cd "$T" && git apply "$H/picori-ps2.patch" && git apply "$H/picori-ps2-audio.patch")
echo "ok. Build:  cd $T && make -f Makefile.ps2 PS2DEV=/path/to/ps2dev"
