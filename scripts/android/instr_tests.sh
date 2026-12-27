#!/usr/bin/env bash
# SpeedBreaker. GPL-3.0-or-later (see COPYING).
#
# tests/run_instr_tests.sh for an Android phone: the same instruction tests
# (Xenia's + tests/instr), the recompiled XenonTests cross-built for android
# arm64 with the NDK, run on the phone over adb from /data/local/tmp/sb-scope
# (and on this Mac, for comparison). Any line the binary prints is a failed
# register check. NDK= (or ANDROID_NDK_HOME) for build, ADB= (default: adb
# on the PATH).
#   scripts/android/instr_tests.sh [build|run]
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
NDK=${NDK:-${ANDROID_NDK_HOME:-}}
ADB=${ADB:-adb}
LLVM=${LLVM:-/opt/homebrew/opt/llvm/bin}
LLD=${LLD:-/opt/homebrew/bin/ld.lld}
XR="$ROOT/tools/XenonRecomp"
WORK="$ROOT/tools/instr-tests"
DEV=/data/local/tmp/sb-scope
JOBS=${JOBS:-4}
case "${1:-build}" in
build)
  [ -n "$NDK" ] && [ -f "$NDK/build/cmake/android.toolchain.cmake" ] ||
    { echo "instr_tests.sh: no NDK: give NDK=<the NDK's folder> (or ANDROID_NDK_HOME)" >&2; exit 1; }
  # The recompiler itself, for this Mac.
  cmake -Wno-deprecated -S "$XR" -B "$XR/build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_C_COMPILER="$LLVM/clang" -DCMAKE_CXX_COMPILER="$LLVM/clang++" "-DCMAKE_CXX_FLAGS=-include cstdlib" > /dev/null
  ninja -C "$XR/build" -j"$JOBS" XenonRecomp XenonAnalyse > "$WORK.build.log" 2>&1 || { cat "$WORK.build.log"; exit 1; }
  rm -rf "$WORK" && mkdir -p "$WORK/bin"
  cp "$ROOT"/tools/xenia-tests/*.s "$WORK"/ 2>/dev/null || true
  cp "$ROOT"/tests/instr/*.s "$WORK"/
  for s in "$WORK"/*.s; do
    n=$(basename "$s" .s)
    perl -pe 'next if /^\s*#/; s/\b(r|v|f|cr)(\d+)\b/%$1$2/g unless /:\s*$/' "$s" > "$WORK/bin/$n.llvm.s"
    if ! "$LLVM"/llvm-mc -triple=powerpc-unknown-unknown -mcpu=pwr7 -mattr=+altivec \
         -filetype=obj -o "$WORK/bin/$n.obj" "$WORK/bin/$n.llvm.s" 2> "$WORK/bin/$n.asm.log"; then
      echo "ASSEMBLE FAILED: $n ($(head -1 "$WORK/bin/$n.asm.log"))"; rm -f "$s"; continue
    fi
    "$LLD" -o "$WORK/bin/$n.o" -e 0 --image-base=0 -Ttext=0x10000 "$WORK/bin/$n.obj"
    "$LLVM"/llvm-objdump -d "$WORK/bin/$n.o" > "$WORK/bin/$n.dis"  # the test mode's symbols
  done
  rm -f "$XR"/XenonTests/*.cpp
  "$XR"/build/XenonRecomp/XenonRecomp "$WORK/bin" "$XR/XenonTests" | grep -v "^Recompiling" || true
  echo "tests: $(grep -c '^void test_' "$XR/XenonTests/main.cpp") checks in $(ls "$WORK"/*.s | wc -l | tr -d ' ') files"
  # For this Mac (the comparison) and for the phone.
  cmake -Wno-deprecated -S "$XR" -B "$XR/build-tests" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_C_COMPILER="$LLVM/clang" -DCMAKE_CXX_COMPILER="$LLVM/clang++" "-DCMAKE_CXX_FLAGS=-include cstdlib" > /dev/null
  ninja -C "$XR/build-tests" -j"$JOBS" XenonTests > "$WORK/host-build.log" 2>&1 || { grep -E "error|FAILED" "$WORK/host-build.log" | head -20; exit 1; }
  cmake -Wno-deprecated -S "$XR" -B "$XR/build-android" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 \
    "-DCMAKE_CXX_FLAGS=-include cstdlib" > "$WORK/android-configure.log" 2>&1
  ninja -C "$XR/build-android" -j"$JOBS" XenonTests > "$WORK/android-build.log" 2>&1 || { grep -E "error|FAILED" "$WORK/android-build.log" | head -20; exit 1; }
  file "$XR/build-android/XenonTests/XenonTests"
  ;;
run)
  echo "---- this Mac ----"
  "$XR/build-tests/XenonTests/XenonTests" > "$WORK/results-mac.txt" || echo "exit $?"
  echo "$(wc -l < "$WORK/results-mac.txt" | tr -d ' ') failed checks"
  echo "---- the phone ----"
  "$ADB" shell "mkdir -p $DEV/bin"
  "$ADB" push -q "$XR/build-android/XenonTests/XenonTests" "$DEV/bin/XenonTests" > /dev/null
  "$ADB" shell "$DEV/bin/XenonTests; echo __rc=\$?" > "$WORK/results-android.raw" 2>&1 || true
  grep -v '^__rc=' "$WORK/results-android.raw" > "$WORK/results-android.txt" || true
  grep '^__rc=' "$WORK/results-android.raw" || echo "no exit code"
  echo "$(wc -l < "$WORK/results-android.txt" | tr -d ' ') failed checks"
  diff "$WORK/results-mac.txt" "$WORK/results-android.txt" && echo "same as this Mac"
  ;;
esac
