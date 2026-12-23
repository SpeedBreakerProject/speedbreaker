#!/bin/bash
# The SteamOS launcher's runtime check (scripts/steamos/bundle/speedbreaker.sh:
# bundle_needs, runtime_dialog and runtime_check), run alone on made-up
# bundles, between the launcher's own lines that choose the bundled or the
# system's C and C++ runtimes before it and pick the loader and library path
# the game is started with after it. Registered by tests/CMakeLists.txt, or:
#   bash tests/launcher_glibc_test.sh scripts/steamos/bundle/speedbreaker.sh
# Each case: the bundle (arm64: lib/ only; x86-64: lib/glibc and lib/cxx
# too), its bundle-info.txt, the versions the launcher would find on the
# system (and in the bundle), what the user forced (NFSMW_BUNDLED_GLIBC /
# NFSMW_BUNDLED_CXX), and which dialog programs exist (fake ones that record
# their arguments and environment); then whether the game would be started
# (and with which loader and library path), the log, and the dialog.
set -u
LAUNCHER=${1:?usage: launcher_glibc_test.sh <speedbreaker.sh>}
[ -f "$LAUNCHER" ] || { echo "no $LAUNCHER"; exit 1; }
# The functions, as the launcher has them: older (one line), then
# bundle_needs, runtime_dialog and runtime_check (each from "name() {" to its "}").
FUNCS="$(grep -E '^older\(\) \{.*\}' "$LAUNCHER"
    awk '/^(bundle_needs|runtime_dialog|runtime_check)\(\) \{$/ { on = 1 } on { print } on && /^\}$/ { on = 0 }' "$LAUNCHER")"
case "$FUNCS" in *"older() {"*"bundle_needs() {"*"runtime_dialog() {"*"runtime_check() {"*) ;;
    *) echo "FAIL: older, bundle_needs, runtime_dialog and runtime_check not found in $LAUNCHER"; exit 1 ;; esac
grep -qx 'runtime_check || exit 1' "$LAUNCHER" || { echo "FAIL: $LAUNCHER never calls runtime_check"; exit 1; }
# The launcher's own lines around them, as they are: the choice of the C
# library (from the check that the bundled loader runs to "|| use_glibc=0"),
# of the C++ library (from its case to "|| use_cxx=0"), and the loader and
# library path (from LIBS= to its fi).
block() { awk -v a="$1" -v b="$2" '$0 == a { on = 1 } on { print } on && $0 == b { exit }' "$LAUNCHER"; }
CHOOSE_GLIBC="$(block 'if [ -e "$BUNDLED_LOADER" ] && [ -z "$bundled_glibc" ]; then' '[ -e "$BUNDLED_LOADER" ] || use_glibc=0')"
CHOOSE_CXX="$(block 'case "${NFSMW_BUNDLED_CXX:-}" in' '[ -e "$HERE/lib/cxx/libstdc++.so.6" ] || use_cxx=0')"
EXEC_WITH="$(block 'LIBS="$HERE/lib"' 'fi')"
case "$CHOOSE_GLIBC" in *'use_glibc=1'*'|| use_glibc=0') ;; *) echo "FAIL: the C library's choice not found in $LAUNCHER"; exit 1 ;; esac
case "$CHOOSE_CXX" in *'use_cxx=1'*'|| use_cxx=0') ;; *) echo "FAIL: the C++ library's choice not found in $LAUNCHER"; exit 1 ;; esac
case "$EXEC_WITH" in *'LOADER="$BUNDLED_LOADER"'*fi) ;; *) echo "FAIL: the loader and library path not found in $LAUNCHER"; exit 1 ;; esac

T="$(mktemp -d "${TMPDIR:-/tmp}/launcher_glibc_test.XXXXXX")" || exit 1
trap 'rm -rf "$T"' EXIT
failures=0
cases=0

# The PATH the launcher's lines get: only the tools they use (so no real
# zenity or kdialog is ever found), and the fake dialog programs of a case.
mkdir -p "$T/sys"
for tool in sed head tr sort env sleep; do
    p="$(command -v "$tool")" || { echo "FAIL: no $tool"; exit 1; }
    ln -s "$p" "$T/sys/$tool"
done
# fake <set> <name> <body>: a dialog program in $T/dialogs-<set>/ that writes
# its name, arguments and environment to $DIALOG_RECORD, then runs <body>.
fake() {
    mkdir -p "$T/dialogs-$1"
    printf '#!%s\n{ echo "prog ${0##*/}"; for a in "$@"; do echo "arg $a"; done\n  echo "env LD_LIBRARY_PATH=${LD_LIBRARY_PATH-<unset>} GDK_BACKEND=${GDK_BACKEND-<unset>} QT_QPA_PLATFORM=${QT_QPA_PLATFORM-<unset>}"; echo "pid $$"; } >> "$DIALOG_RECORD"\n%s\n' \
        "$BASH" "$3" > "$T/dialogs-$1/$2"
    chmod 755 "$T/dialogs-$1/$2"
}
fake zenity zenity 'exit 0'
fake kdialog kdialog 'exit 0'
fake both zenity 'exit 0'; fake both kdialog 'exit 0'
mkdir -p "$T/dialogs-none"
fake hang zenity 'exec sleep 30'
fake fails zenity 'echo "zenity: cannot open display" >&2; exit 1'

# bundle <dir> <arm64|x86_64> [bundle-info.txt's text, printf format; - for none]
bundle() {
    mkdir -p "$1/lib"
    : > "$1/lib/SpeedBreaker"
    if [ "$2" = x86_64 ]; then
        mkdir -p "$1/lib/glibc" "$1/lib/cxx"
        : > "$1/lib/glibc/ld-linux-x86-64.so.2"
        : > "$1/lib/cxx/libstdc++.so.6"
    fi
    [ "${3:--}" = - ] || printf "$3" > "$1/bundle-info.txt"
}
# What make_bundle.sh wrote for v0.2.8 (the Frame's, built on SteamOS 0.5.11)
# and v0.2.7 (x86-64, in the Steam Machine player's folder, read 2026-12-06).
ARM_INFO='SpeedBreaker v0.2.8 (b376242), Release build for SteamOS arm64, bundled 2026-12-04 12:00:00 UTC\nNeeds: GLIBC_2.43 and GLIBCXX_3.4.34 (the system'"'"'s: glibc 2.43, GLIBCXX_3.4.34)\nFrom the system: libvulkan.so.1 (and what SDL loads at run time)\n'
X86_INFO='SpeedBreaker v0.2.7 (dbb49ae), Release build for SteamOS x86_64, bundled 2026-11-24 19:16:16 UTC\nNeeds: GLIBC_2.44 and GLIBCXX_3.4.36 (bundled: glibc 2.44, GLIBCXX_3.4.36)\nFrom the system: libvulkan.so.1 (and what SDL loads at run time)\n'
A=$T/arm64; bundle $A arm64 "$ARM_INFO"
X=$T/x86_64; bundle $X x86_64 "$X86_INFO"

# The systems (what the launcher reads from the loader's --version and the
# system's libstdc++, as their launchers logged them): the Steam Frame on
# SteamOS 0.5.11 (glibc 2.43, GLIBCXX_3.4.34: what the v0.2.8 arm64 game was
# built on) and on SteamOS 0.4.5 (glibc 2.39, GLIBCXX_3.4.34), the Steam
# Machine on SteamOS 3.9.5 (glibc 2.43, GLIBCXX_3.4.35) and on 3.8 (2.41,
# GLIBCXX_3.4.34), newer ones made up. The x86-64 bundle's own: glibc 2.44,
# GLIBCXX_3.4.36.
FRAME_OLD="LOADER_NAME=ld-linux-aarch64.so.1 HOST_LOADER=/lib/ld-linux-aarch64.so.1 host_glibc=2.39 host_cxx=GLIBCXX_3.4.34"
FRAME="LOADER_NAME=ld-linux-aarch64.so.1 HOST_LOADER=/lib/ld-linux-aarch64.so.1 host_glibc=2.43 host_cxx=GLIBCXX_3.4.34"
FRAME_NEW="LOADER_NAME=ld-linux-aarch64.so.1 HOST_LOADER=/lib/ld-linux-aarch64.so.1 host_glibc=2.44 host_cxx=GLIBCXX_3.4.35"
X86_BUNDLED="LOADER_NAME=ld-linux-x86-64.so.2 HOST_LOADER=/lib64/ld-linux-x86-64.so.2 bundled_glibc=2.44 bundled_cxx=GLIBCXX_3.4.36"
SM="$X86_BUNDLED host_glibc=2.43 host_cxx=GLIBCXX_3.4.35"
X86_OLD="$X86_BUNDLED host_glibc=2.41 host_cxx=GLIBCXX_3.4.34"
X86_SAME="$X86_BUNDLED host_glibc=2.44 host_cxx=GLIBCXX_3.4.36"
X86_NEW="$X86_BUNDLED host_glibc=2.45 host_cxx=GLIBCXX_3.4.37"

# run <name> <bundle> <dialogs: zenity kdialog both none hang fails> [VAR=value ...]: the launcher's lines in a clean
# environment (DISPLAY=:0 unless given; the bundle's lib/ in an LD_LIBRARY_PATH from outside, which the dialog must
# not get). Sets OUT (the log), RESULT ("exec <loader> --library-path <path>", or "exit 1" when it stops before
# exec) and DIALOG (what the fake dialog program recorded, one line each).
run() {
    local name=$1 dir=$2 dialogs=$3; shift 3
    : > "$T/dialog.rec"
    OUT="$(env -i PATH="$T/dialogs-$dialogs:$T/sys" HERE="$dir" DIALOG_RECORD="$T/dialog.rec" DISPLAY=:0 \
        LD_LIBRARY_PATH="$dir/lib:/usr/lib/steam-runtime" "$@" "$BASH" -c '
        say() { echo "[launcher] $*"; }
        BUNDLED_LOADER="$HERE/lib/glibc/$LOADER_NAME"
        eval "$1"
        eval "$2"
        eval "$3"
        if runtime_check; then eval "$4"; echo "RESULT exec $LOADER --library-path $LIBS"; else echo "RESULT exit 1"; fi
    ' bash "$FUNCS" "$CHOOSE_GLIBC" "$CHOOSE_CXX" "$EXEC_WITH" 2>&1)"
    RESULT="$(echo "$OUT" | sed -n 's/^RESULT //p')"
    OUT="$(echo "$OUT" | grep -v '^RESULT ')"
    DIALOG="$(grep -v '^pid ' "$T/dialog.rec")"
    cases=$((cases + 1))
    printf '%s\n  result: %s\n  log: %s\n' "$name" "$RESULT" "$(echo "${OUT:-(none)}" | sed '2,$s/^/       /')"
    [ -z "$DIALOG" ] || printf '  dialog: %s\n' "$(echo "$DIALOG" | sed '2,$s/^/          /')"
}
check() {  # check <description> <shell test...>
    local what=$1; shift
    if ! "$@"; then failures=$((failures + 1)); echo "  FAIL: $what"; fi
}
has() { case "$1" in *"$2"*) return 0 ;; *) return 1 ;; esac; }
TITLE="SpeedBreaker"
TEXT="SpeedBreaker needs a newer SteamOS. Update SteamOS, then start the game again."
ZENITY="prog zenity
arg --error
arg --title=$TITLE
arg --text=$TEXT
env LD_LIBRARY_PATH=<unset> GDK_BACKEND=x11 QT_QPA_PLATFORM=xcb"
KDIALOG="prog kdialog
arg --title
arg $TITLE
arg --error
arg $TEXT
env LD_LIBRARY_PATH=<unset> GDK_BACKEND=x11 QT_QPA_PLATFORM=xcb"
started() { [ "$RESULT" = "exec $1 --library-path $2" ]; }
arm_started() { started /lib/ld-linux-aarch64.so.1 "$A/lib"; }
stopped() { [ "$RESULT" = "exit 1" ]; }
no_dialog() { [ -z "$DIALOG" ]; }

# 1. bundle_needs alone: the "Needs:" line (the need, never the runtimes in
#    parentheses), or nothing to check.
needs() {  # needs <name> <bundle-info.txt text, printf format; - for no file> [chmod mode]: sets GOT to "glibc cxx rc"
    local f="$T/needs-$cases.txt"
    [ "$2" = - ] || printf "$2" > "$f"
    [ -n "${3:-}" ] && chmod "$3" "$f"
    GOT="$(env -i PATH="$T/sys" "$BASH" -c 'eval "$1"; bundle_needs "$2"; rc=$?; echo "${need_glibc:--} ${need_cxx:--} $rc"' bash "$FUNCS" "$f")"
    cases=$((cases + 1))
    printf '%s\n  got: %s\n' "$1" "$GOT"
}
needs "v0.2.8 arm64's line" "$ARM_INFO"
check "2.43 and 3.4.34" [ "$GOT" = "2.43 3.4.34 0" ]
needs "v0.2.7 x86-64's line" "$X86_INFO"
check "2.44 and 3.4.36" [ "$GOT" = "2.44 3.4.36 0" ]
needs "a need below what it was bundled with" 'Needs: GLIBC_2.44 and GLIBCXX_3.4.35 (bundled: glibc 2.44, GLIBCXX_3.4.36)\n'
check "3.4.35, not the bundled 3.4.36" [ "$GOT" = "2.44 3.4.35 0" ]
needs "Windows line ends" 'SpeedBreaker v0.2.8\r\nNeeds: GLIBC_2.43 and GLIBCXX_3.4.34 (the system'"'"'s: glibc 2.43, GLIBCXX_3.4.34)\r\n'
check "read" [ "$GOT" = "2.43 3.4.34 0" ]
needs "no GLIBCXX need (make_bundle.sh's line for a game without C++)" 'Needs: GLIBC_2.38 and  (the system'"'"'s: glibc 2.39, GLIBCXX_3.4.33)\n'
check "glibc only" [ "$GOT" = "2.38 - 0" ]
needs "two Needs: lines" 'Needs: GLIBC_2.43 and GLIBCXX_3.4.34 (x)\nNeeds: GLIBC_2.50 and GLIBCXX_3.4.40 (y)\n'
check "the first" [ "$GOT" = "2.43 3.4.34 0" ]
needs "no Needs: line" 'SpeedBreaker v0.2.8 (b376242)\nFrom the system: libvulkan.so.1\n'
check "nothing to check" [ "$GOT" = "- - 1" ]
needs "a Needs: line without versions" 'Needs: the newest of everything\n'
check "nothing to check" [ "$GOT" = "- - 1" ]
needs "an empty file" ''
check "nothing to check" [ "$GOT" = "- - 1" ]
needs "no bundle-info.txt" -
check "nothing to check" [ "$GOT" = "- - 1" ]
needs "bundle-info.txt unreadable" "$ARM_INFO" 000
if [ -r "$T/needs-$((cases - 1)).txt" ]; then echo "  (still readable: run as root; not counted)"; cases=$((cases - 1))
else check "nothing to check" [ "$GOT" = "- - 1" ]; fi

# 2. The arm64 bundle (lib/ only: always the system's runtimes).
run "Steam Frame on SteamOS 0.5.11 (exactly what it needs)" $A zenity $FRAME
check "started on the system's loader, lib/ only" arm_started; check "no line" [ -z "$OUT" ]; check "no dialog" no_dialog
run "Steam Frame on a newer SteamOS" $A zenity $FRAME_NEW
check "started" arm_started; check "no line" [ -z "$OUT" ]; check "no dialog" no_dialog
run "Steam Frame on SteamOS 0.4.5 (glibc 2.39)" $A zenity $FRAME_OLD
check "not started" stopped
check "the line, then the dialog's" [ "$OUT" = "[launcher] the C library is older than the game needs: it needs glibc 2.43 and GLIBCXX_3.4.34 (bundle-info.txt), and here it would run on the system's glibc 2.39 and the system's GLIBCXX_3.4.34: not started
[launcher] the message: zenity, closed (exit 0)" ]
check "zenity: one OK button, X11, without the bundle's or any LD_LIBRARY_PATH" [ "$DIALOG" = "$ZENITY" ]
run "Steam Frame: both older (made up: glibc 2.39, GLIBCXX_3.4.33)" $A zenity $FRAME_OLD host_cxx=GLIBCXX_3.4.33
check "not started" stopped; check "both named" has "$OUT" "[launcher] the C and C++ libraries are older than the game needs: it needs glibc 2.43 and GLIBCXX_3.4.34 (bundle-info.txt), and here it would run on the system's glibc 2.39 and the system's GLIBCXX_3.4.33: not started"
check "dialog" [ "$DIALOG" = "$ZENITY" ]
run "Steam Frame: glibc new enough, libstdc++ older" $A zenity $FRAME host_cxx=GLIBCXX_3.4.33
check "not started" stopped; check "the C++ library named" has "$OUT" "[launcher] the C++ library is older than the game needs: it needs glibc 2.43 and GLIBCXX_3.4.34 (bundle-info.txt), and here it would run on the system's glibc 2.43 and the system's GLIBCXX_3.4.33: not started"
check "dialog" [ "$DIALOG" = "$ZENITY" ]
run "Steam Frame: libstdc++ new enough, glibc older" $A zenity $FRAME host_glibc=2.42
check "not started" stopped; check "the C library named" has "$OUT" "[launcher] the C library is older than the game needs"
V=$T/versions; bundle $V arm64 'Needs: GLIBC_2.10 and GLIBCXX_3.4.9 (made up)\n'
run "versions compared as versions: 2.9 < 2.10, 3.4.10 > 3.4.9" $V zenity $FRAME host_glibc=2.9 host_cxx=GLIBCXX_3.4.10
check "not started" stopped; check "glibc only" has "$OUT" "the C library is older than the game needs: it needs glibc 2.10 and GLIBCXX_3.4.9 (bundle-info.txt), and here it would run on the system's glibc 2.9 and the system's GLIBCXX_3.4.10"
run "versions compared as versions: 2.10 > 2.9" $V zenity $FRAME host_glibc=2.10 host_cxx=GLIBCXX_3.4.10
check "started" started /lib/ld-linux-aarch64.so.1 "$V/lib"; check "no line" [ -z "$OUT" ]
run "Steam Frame on 0.4.5, NFSMW_BUNDLED_GLIBC=1 (no bundled C library: the system's)" $A zenity $FRAME_OLD NFSMW_BUNDLED_GLIBC=1
check "not started" stopped; check "the switch named" has "$OUT" "the system's glibc 2.39 and the system's GLIBCXX_3.4.34 (NFSMW_BUNDLED_GLIBC=1): not started"
run "Steam Frame on 0.5.11, NFSMW_BUNDLED_CXX=1 (no lib/cxx: the system's)" $A zenity $FRAME NFSMW_BUNDLED_CXX=1
check "started" arm_started; check "no line" [ -z "$OUT" ]
run "Steam Frame, system glibc unknown (its loader didn't answer)" $A zenity $FRAME host_glibc=
check "started (only what is known is compared)" arm_started; check "no line" [ -z "$OUT" ]

# 3. Nothing to compare: the game is started as before (on an older SteamOS
#    the loader then refuses it, as before this check).
N=$T/noinfo; bundle $N arm64 -
run "older SteamOS, no bundle-info.txt" $N zenity $FRAME_OLD
check "started" started /lib/ld-linux-aarch64.so.1 "$N/lib"; check "says so" [ "$OUT" = "[launcher] no \"Needs:\" line to read in bundle-info.txt: the C and C++ runtimes not checked" ]
check "no dialog" no_dialog
N=$T/noneeds; bundle $N arm64 'SpeedBreaker v0.2.8 (b376242), Release build for SteamOS arm64\nFrom the system: libvulkan.so.1\n'
run "older SteamOS, bundle-info.txt without a Needs: line" $N zenity $FRAME_OLD
check "started" started /lib/ld-linux-aarch64.so.1 "$N/lib"; check "says so" has "$OUT" "not checked"; check "no dialog" no_dialog
N=$T/garbled; bundle $N arm64 'Needs: GLIBC_two and GLIBCXX_\n'
run "older SteamOS, a Needs: line without versions" $N zenity $FRAME_OLD
check "started" started /lib/ld-linux-aarch64.so.1 "$N/lib"; check "no dialog" no_dialog
N=$T/unreadable; bundle $N arm64 "$ARM_INFO"; chmod 000 $N/bundle-info.txt
if [ ! -r $N/bundle-info.txt ]; then
    run "older SteamOS, bundle-info.txt unreadable" $N zenity $FRAME_OLD
    check "started" started /lib/ld-linux-aarch64.so.1 "$N/lib"; check "no dialog" no_dialog
fi
N=$T/crlf; bundle $N arm64 'SpeedBreaker v0.2.8\r\nNeeds: GLIBC_2.43 and GLIBCXX_3.4.34 (x)\r\n'
run "older SteamOS, bundle-info.txt with Windows line ends" $N zenity $FRAME_OLD
check "read: not started" stopped

# 4. The x86-64 bundle (lib/glibc and lib/cxx: each used when the system's is
#    older): started exactly as before on systems older and newer than its build.
XB="$X/lib/glibc/ld-linux-x86-64.so.2"
run "x86-64 on an older SteamOS (3.8: glibc 2.41, GLIBCXX_3.4.34)" $X zenity $X86_OLD
check "started on the bundled loader and runtimes" started "$XB" "$X/lib:$X/lib/cxx:$X/lib/glibc"; check "no line" [ -z "$OUT" ]; check "no dialog" no_dialog
run "x86-64 on the Steam Machine (SteamOS 3.9.5: glibc 2.43, GLIBCXX_3.4.35)" $X zenity $SM
check "started on the bundled loader and runtimes" started "$XB" "$X/lib:$X/lib/cxx:$X/lib/glibc"; check "no line" [ -z "$OUT" ]; check "no dialog" no_dialog
run "x86-64 on a SteamOS as new as its build" $X zenity $X86_SAME
check "started on the system's" started /lib64/ld-linux-x86-64.so.2 "$X/lib"; check "no line" [ -z "$OUT" ]
run "x86-64 on a newer SteamOS" $X zenity $X86_NEW
check "started on the system's" started /lib64/ld-linux-x86-64.so.2 "$X/lib"; check "no line" [ -z "$OUT" ]; check "no dialog" no_dialog
run "x86-64, Steam Machine, NFSMW_BUNDLED_GLIBC=1 NFSMW_BUNDLED_CXX=1" $X zenity $SM NFSMW_BUNDLED_GLIBC=1 NFSMW_BUNDLED_CXX=1
check "started on the bundled" started "$XB" "$X/lib:$X/lib/cxx:$X/lib/glibc"; check "no line" [ -z "$OUT" ]
run "x86-64, newer SteamOS, NFSMW_BUNDLED_GLIBC=1 NFSMW_BUNDLED_CXX=1" $X zenity $X86_NEW NFSMW_BUNDLED_GLIBC=1 NFSMW_BUNDLED_CXX=1
check "started on the bundled" started "$XB" "$X/lib:$X/lib/cxx:$X/lib/glibc"; check "no line" [ -z "$OUT" ]
run "x86-64, newer SteamOS, NFSMW_BUNDLED_GLIBC=0 NFSMW_BUNDLED_CXX=0" $X zenity $X86_NEW NFSMW_BUNDLED_GLIBC=0 NFSMW_BUNDLED_CXX=0
check "started on the system's" started /lib64/ld-linux-x86-64.so.2 "$X/lib"; check "no line" [ -z "$OUT" ]
run "x86-64, Steam Machine, NFSMW_BUNDLED_GLIBC=0 (the system's 2.43 forced)" $X zenity $SM NFSMW_BUNDLED_GLIBC=0
check "not started" stopped
check "the line" has "$OUT" "[launcher] the C library is older than the game needs: it needs glibc 2.44 and GLIBCXX_3.4.36 (bundle-info.txt), and here it would run on the system's glibc 2.43 and the bundled GLIBCXX_3.4.36 (NFSMW_BUNDLED_GLIBC=0): not started"
check "dialog" [ "$DIALOG" = "$ZENITY" ]
run "x86-64, Steam Machine, NFSMW_BUNDLED_CXX=0 (the system's GLIBCXX_3.4.35 forced)" $X zenity $SM NFSMW_BUNDLED_CXX=0
check "not started" stopped
check "the line" has "$OUT" "[launcher] the C++ library is older than the game needs: it needs glibc 2.44 and GLIBCXX_3.4.36 (bundle-info.txt), and here it would run on the bundled glibc 2.44 and the system's GLIBCXX_3.4.35 (NFSMW_BUNDLED_CXX=0): not started"
run "x86-64, older SteamOS, both forced to the system's" $X zenity $X86_OLD NFSMW_BUNDLED_GLIBC=0 NFSMW_BUNDLED_CXX=0
check "not started" stopped; check "both named" has "$OUT" "the C and C++ libraries are older than the game needs"
check "both switches named" has "$OUT" "(NFSMW_BUNDLED_GLIBC=0, NFSMW_BUNDLED_CXX=0): not started"
run "x86-64 on a card where lib/glibc can't run (its loader didn't answer)" $X zenity $SM bundled_glibc=
check "not started" stopped
check "the card line, then the versions" [ "$OUT" = "[launcher] can't run lib/glibc/ld-linux-x86-64.so.2: is this folder on a card formatted for Windows (FAT32, exFAT, NTFS), or a drive mounted noexec? (README.md, 1. Unpack)
[launcher] the C library is older than the game needs: it needs glibc 2.44 and GLIBCXX_3.4.36 (bundle-info.txt), and here it would run on the system's glibc 2.43 and the bundled GLIBCXX_3.4.36: not started" ]
check "no 'update SteamOS' dialog (moving the folder is the fix)" no_dialog

# 5. The dialog: zenity, else kdialog, found at run time; none, or no
#    display: the log line alone; never waits for ever.
run "kdialog only" $A kdialog $FRAME_OLD
check "not started" stopped; check "kdialog: one OK button, X11, no LD_LIBRARY_PATH" [ "$DIALOG" = "$KDIALOG" ]
check "says so" has "$OUT" "[launcher] the message: kdialog, closed (exit 0)"
run "zenity and kdialog" $A both $FRAME_OLD
check "zenity" [ "$DIALOG" = "$ZENITY" ]
run "neither" $A none $FRAME_OLD
check "not started" stopped; check "says so" has "$OUT" "[launcher] no zenity or kdialog here: the message isn't shown"
run "no display (started from a terminal over ssh)" $A zenity $FRAME_OLD DISPLAY=
check "not started" stopped; check "says so" has "$OUT" "[launcher] no display: the message isn't shown"; check "no dialog" no_dialog
run "Wayland only (no X display)" $A zenity $FRAME_OLD DISPLAY= WAYLAND_DISPLAY=wayland-0
check "not started" stopped; check "zenity, its own choice of backend" has "$DIALOG" "env LD_LIBRARY_PATH=<unset> GDK_BACKEND=<unset> QT_QPA_PLATFORM=<unset>"
run "the dialog program fails (exit 1)" $A fails $FRAME_OLD
check "not started" stopped; check "its exit and message logged" has "$OUT" "zenity: cannot open display
[launcher] the message: zenity, closed (exit 1)"
# Nobody answers: runtime_dialog with a 1 s limit (the launcher gives 30 s)
# and a zenity that never closes.
: > "$T/dialog.rec"
t0=$(date +%s)
OUT="$(env -i PATH="$T/dialogs-hang:$T/sys" DIALOG_RECORD="$T/dialog.rec" DISPLAY=:0 "$BASH" -c '
    say() { echo "[launcher] $*"; }
    eval "$1"
    runtime_dialog 1 "SpeedBreaker" "text"; echo "returned $?"
' bash "$FUNCS" 2>&1)"
t1=$(date +%s)
cases=$((cases + 1))
pid="$(sed -n 's/^pid //p' "$T/dialog.rec")"
printf 'nobody answers (limit 1 s)\n  log: %s\n  %s s\n' "$OUT" "$((t1 - t0))"
check "closed after the limit, and only that line" [ "$OUT" = "[launcher] the message: zenity, unanswered, closed after 1 s (exit 143)
returned 0" ]
check "within 5 s" [ $((t1 - t0)) -le 5 ]
check "the dialog program is gone" eval "[ -n \"$pid\" ] && ! kill -0 \"$pid\" 2>/dev/null"

echo
if [ $failures = 0 ]; then echo "all passed ($cases cases)"; else echo "$failures failure(s) in $cases cases"; fi
[ $failures = 0 ]
