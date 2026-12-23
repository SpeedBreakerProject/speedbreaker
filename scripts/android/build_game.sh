#!/bin/bash
# SpeedBreaker. GPL-3.0-or-later (see COPYING).
#
# The game as libmain.so for android arm64 (API 29), built on a Mac with the
# NDK (scripts/android/build_apk.sh packages it):
#   scripts/android/build_game.sh          configure (first time) + build into build/android-game
# NDK= (or ANDROID_NDK_HOME; r30 is the one tested), SB_ANDROID_DEPS= (a
# prefix with SDL3 and glslang built for Android, and FFmpeg-XMA in
# ffmpeg-xma/: scripts/android/build_deps.sh makes it; default
# build/android-deps/prefix), BUILD=, JOBS=. SB_RELEASE_TAG=v<version>: a release's game
# build (runtime/CMakeLists.txt checks the tag; build_apk.sh MODE=release
# wants it), given when BUILD is configured: a BUILD configured without it
# is refused.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
NDK=${NDK:-${ANDROID_NDK_HOME:-}}
DEPS=${SB_ANDROID_DEPS:-$ROOT/build/android-deps/prefix}
BUILD=${BUILD:-$ROOT/build/android-game}
if [ ! -f "$BUILD/build.ninja" ]; then
  [ -n "$NDK" ] && [ -f "$NDK/build/cmake/android.toolchain.cmake" ] ||
    { echo "build_game.sh: no NDK: give NDK=<the NDK's folder> (or ANDROID_NDK_HOME)" >&2; exit 1; }
  [ -f "$DEPS/lib/cmake/SDL3/SDL3Config.cmake" ] && [ -d "$DEPS/ffmpeg-xma/lib" ] ||
    { echo "build_game.sh: no Android libraries in $DEPS: scripts/android/build_deps.sh, or SB_ANDROID_DEPS=<its prefix>" >&2; exit 1; }
  cmake -S "$ROOT" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" -DANDROID_ABI=arm64-v8a \
    -DANDROID_PLATFORM=android-29 -DCMAKE_FIND_ROOT_PATH="$DEPS" -DSDL3_DIR="$DEPS/lib/cmake/SDL3" \
    -Dglslang_DIR="$DEPS/lib/cmake/glslang" -DFFMPEG_XMA="$DEPS/ffmpeg-xma" ${SB_RELEASE_TAG:+"-DSB_RELEASE_TAG=$SB_RELEASE_TAG"}
elif [ -n "${SB_RELEASE_TAG:-}" ] && ! grep -qx "SB_RELEASE_TAG:STRING=$SB_RELEASE_TAG" "$BUILD/CMakeCache.txt"; then
  echo "build_game.sh: $BUILD wasn't configured with SB_RELEASE_TAG=$SB_RELEASE_TAG: give a new BUILD=" >&2
  exit 1
fi
ninja -C "$BUILD" -j"${JOBS:-4}" "$@"
