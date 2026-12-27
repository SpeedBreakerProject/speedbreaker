#!/bin/bash
# SpeedBreaker. GPL-3.0-or-later (see COPYING).
#
# CMAKE_CROSSCOMPILING_EMULATOR for the Android test build: runs a test
# binary on the phone over adb, in /data/local/tmp/sb-scope.
#   adb_run.sh <source root> <build root> <test binary> [args...]
# Arguments under the source root become paths under <dev>/src (pushed by
# build_tests.sh push), those under the build root paths under <dev>/build;
# a directory argument under the build root that the test left on the phone
# is pulled back afterwards, for the host-side checks that read it
# (report_zip_check, the FSR 1 GLSL checks). The test's exit code is ours.
set -u
ADB=${ADB:-adb}
DEV=${SB_ANDROID_DIR:-/data/local/tmp/sb-scope}
SRC=$1 BUILD=$2 BIN=$3
shift 3
map() {
  case "$1" in
    "$SRC"/*|"$SRC") echo "$DEV/src${1#"$SRC"}" ;;
    "$BUILD"/*|"$BUILD") echo "$DEV/build${1#"$BUILD"}" ;;
    *) echo "$1" ;;
  esac
}
# A host program (an imported target such as Python3::Interpreter, which
# CMake also runs through the emulator) runs here, on the Mac.
case "$BIN" in "$BUILD"/*) ;; *) exec "$BIN" "$@" ;; esac
name=$(basename "$BIN")
"$ADB" push -q "$BIN" "$DEV/bin/$name" > /dev/null || { echo "adb_run: push failed" >&2; exit 125; }
args=() pulls=()
for a in "$@"; do
  m=$(map "$a"); args+=("'$m'")
  case "$a" in "$BUILD"/*) pulls+=("$a") ;; esac
done
cwd=$(map "$PWD")
out=$("$ADB" shell "mkdir -p '$cwd' && cd '$cwd' && TMPDIR=$DEV/tmp LD_LIBRARY_PATH=$DEV/lib '$DEV/bin/$name' ${args[*]:-}; echo __sb_rc=\$?" 2>&1)
rc=$(printf '%s\n' "$out" | sed -n 's/^__sb_rc=\([0-9]*\).*/\1/p' | tail -1)
printf '%s\n' "$out" | grep -v '^__sb_rc='
for p in "${pulls[@]:-}"; do
  [ -n "$p" ] || continue
  d=$(map "$p")
  if "$ADB" shell "test -d '$d'" 2>/dev/null; then
    rm -rf "$p"; mkdir -p "$(dirname "$p")"
    "$ADB" pull -q "$d" "$(dirname "$p")/" > /dev/null 2>&1 || echo "adb_run: pull of $d failed" >&2
  fi
done
exit "${rc:-124}"
