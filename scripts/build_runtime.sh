#!/usr/bin/env bash
# Recompiles SLUS_207.70 with bozo-recomp and builds rotk-headless and the window build rotk -> build/bozo/
# (ROTK_WINDOW=OFF: rotk-headless only)
# Usage: scripts/build_runtime.sh [Release|RelWithDebInfo|Debug]
source "$(dirname "$0")/common.sh"
BUILD_TYPE="${1:-Release}"
[ -f "$ELF" ] || { echo "missing $ELF, run scripts/extract_iso.sh <iso> first"; exit 1; }
# The movies' decoder, once (scripts/build_ffmpeg.sh; ROTK_SYSTEM_FFMPEG=1 keeps the system's through pkg-config).
if [ -z "${ROTK_SYSTEM_FFMPEG:-}" ] && [ ! -f "$ROOT/build/ffmpeg/lib/libavcodec.a" ]; then
    "$ROOT/scripts/build_ffmpeg.sh"
fi
cmake -S "$ROOT" -B "$GAME_BUILD" -G Ninja -DCMAKE_BUILD_TYPE="$BUILD_TYPE" -DROTK_WINDOW="${ROTK_WINDOW:-ON}" \
    ${ROTK_SYSTEM_FFMPEG:+-DROTK_FFMPEG_ROOT=}
targets=(rotk-headless); [ "${ROTK_WINDOW:-ON}" = ON ] && targets+=(rotk)
nice -n 6 cmake --build "$GAME_BUILD" --target "${targets[@]}" -j "$JOBS"
