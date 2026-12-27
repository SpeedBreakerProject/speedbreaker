#!/bin/bash
# SpeedBreaker. GPL-3.0-or-later (see COPYING).
#
# The unit tests for android arm64 (API 29), built on a Mac with the NDK and
# run on a phone over adb:
#   scripts/android/build_tests.sh build   configure + build into build/android-tests
#   scripts/android/build_tests.sh push    the sources the tests read, to the phone
#   scripts/android/build_tests.sh test    ctest, each test through adb_run.sh
#   scripts/android/build_tests.sh clean   remove /data/local/tmp/sb-scope from the phone
# NDK= (or ANDROID_NDK_HOME), ADB= (default: adb on the PATH),
# SB_ANDROID_DEPS= (a prefix with SDL3 and glslang built for Android:
# scripts/android/build_deps.sh; default build/android-deps/prefix).
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
NDK=${NDK:-${ANDROID_NDK_HOME:-}}
ADB=${ADB:-adb}
export ADB  # adb_run.sh, which ctest runs, reads it too
DEPS=${SB_ANDROID_DEPS:-$ROOT/build/android-deps/prefix}
BUILD=${BUILD:-$ROOT/build/android-tests}
DEV=${SB_ANDROID_DIR:-/data/local/tmp/sb-scope}  # adb_run.sh reads the same variable
case "${1:-build}" in
build)
  [ -n "$NDK" ] && [ -f "$NDK/build/cmake/android.toolchain.cmake" ] ||
    { echo "build_tests.sh: no NDK: give NDK=<the NDK's folder> (or ANDROID_NDK_HOME)" >&2; exit 1; }
  cmake -S "$ROOT/scripts/android" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" -DANDROID_ABI=arm64-v8a \
    -DANDROID_PLATFORM=android-29 -DCMAKE_FIND_ROOT_PATH="$DEPS" -DSDL3_DIR="$DEPS/lib/cmake/SDL3" -Dglslang_DIR="$DEPS/lib/cmake/glslang" \
    "-DCMAKE_CROSSCOMPILING_EMULATOR=$ROOT/scripts/android/adb_run.sh;$ROOT;$BUILD"
  ninja -C "$BUILD" -k 0 -j"${JOBS:-4}"
  ;;
push)
  "$ADB" shell "mkdir -p $DEV/src $DEV/bin $DEV/build $DEV/tmp $DEV/lib"
  "$ADB" push -q "$DEPS/lib/libSDL3.so" "$DEV/lib/" > /dev/null  # key_names_test
  for d in runtime config tests scripts/steamos/bundle; do
    "$ADB" shell "mkdir -p $DEV/src/$(dirname $d)"
    "$ADB" push -q "$ROOT/$d" "$DEV/src/$(dirname $d)/" > /dev/null
  done
  "$ADB" shell "du -sh $DEV"
  ;;
test)
  cd "$BUILD" && ctest --output-on-failure --timeout 600 "${@:2}"
  ;;
clean)
  "$ADB" shell "rm -rf $DEV" && "$ADB" shell "ls -d $DEV 2>/dev/null || echo removed"
  ;;
esac
