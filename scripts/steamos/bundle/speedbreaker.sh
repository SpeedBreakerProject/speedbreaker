#!/bin/bash
# SpeedBreaker on SteamOS without a distrobox (a Steam Deck, a Steam Machine,
# a Steam Frame): add this script to Steam as a non-Steam game (README.md next
# to it). It is the only program at the top of this folder: it runs the game,
# lib/SpeedBreaker, with the libraries in lib/ (the game on its own can't pick
# them: started directly it fails, e.g. "GLIBC_2.44 not found"), and logs to
# last-run.log here;
# the run before stays as previous-run.log, so a relaunch after a crash
# doesn't lose it. SpeedBreaker's own options pass through
# (`speedbreaker.sh --install <image>`), and NFSMW_* settings can go in Steam's
# launch options, e.g. `NFSMW_DEADZONE=0.12 %command%`.
#
# The x86-64 game is built in a rolling Arch distrobox
# (scripts/steamos/make_bundle.sh made this folder), newer than SteamOS, so:
#   lib/        SDL3, glslang, SPIRV-Tools: always these, never the system's.
#   lib/cxx/    libstdc++ and libgcc_s: used when newer than the system's.
#   lib/glibc/  the C library and its loader: used when the system's is older
#               than the one the game was built against. The game then starts
#               through that loader, and the system's own libraries (the
#               Vulkan loader, the GPU driver, X11, PipeWire) load against
#               this newer C library, which runs them as the system's would:
#               glibc keeps old symbol versions. A later SteamOS with a C
#               library as new runs the game on its own.
# The arm64 game (the Steam Frame's) is built on SteamOS itself, against its
# own C and C++ runtimes: its bundle has lib/ only, and runs on the system's.
# On a system older than that, the launcher says so on screen and doesn't
# start the game (runtime_check, below).
# The Vulkan loader and GPU drivers always come from the system. The loader
# is given the library path as an option, not LD_LIBRARY_PATH, so programs the
# game starts (a file dialog) never see these libraries.
# NFSMW_BUNDLED_GLIBC=1|0 and NFSMW_BUNDLED_CXX=1|0 force a choice (debugging).
HERE="$(cd "$(dirname "$(readlink -f "$0")")" && pwd)"
BIN="$HERE/lib/SpeedBreaker"

# Portable mode (README.md): a portable.txt here keeps the game's settings,
# saves, logs and caches in this folder (data/ and cache/); the game itself
# looks for the file, this script only reports it and keeps its own log out
# of the home folder then.
PORTABLE=0
[ -f "$HERE/portable.txt" ] && PORTABLE=1

# --version: what this folder's game says it is (an update asks the new
# version this before installing it: it shows that the game starts here at
# all). No log file, no message on screen, nothing in the folder changed.
VERSION_ONLY=0
if [ "${1:-}" = --version ]; then
    VERSION_ONLY=1
    unset DISPLAY WAYLAND_DISPLAY
fi

# The log: here, or in the data folder if this one isn't writable (or /tmp,
# the last place a log can go; in portable mode, straight there). On a
# terminal it's shown as well (`speedbreaker.sh --install ...`).
LOG_DIR="$HERE"
if [ "$VERSION_ONLY" = 0 ] && [ ! -w "$LOG_DIR" ]; then
    if [ "$PORTABLE" = 1 ]; then
        LOG_DIR="${TMPDIR:-/tmp}"
    else
        LOG_DIR="${XDG_DATA_HOME:-$HOME/.local/share}/speedbreaker"
        mkdir -p "$LOG_DIR" 2>/dev/null
        [ -w "$LOG_DIR" ] || LOG_DIR="${TMPDIR:-/tmp}"
    fi
fi
SWAPPED=${SB_SWAPPED:-}  # the launcher before this one put an update in place and became this one: its log goes on
unset SB_SWAPPED
if [ "$VERSION_ONLY" = 1 ]; then
    exec 3>&1 >&2  # what the launcher says goes to stderr, the game's line to stdout
elif [ -z "$SWAPPED" ] && [ -f "$LOG_DIR/last-run.log" ]; then
    mv -f "$LOG_DIR/last-run.log" "$LOG_DIR/previous-run.log"
fi
if [ "$VERSION_ONLY" = 1 ] || [ -n "$SWAPPED" ]; then
    :
elif [ -t 2 ]; then
    exec > >(tee "$LOG_DIR/last-run.log") 2>&1
else
    exec > "$LOG_DIR/last-run.log" 2>&1
fi

say() { echo "[launcher] $*"; }
say "$(cat "$HERE/VERSION" 2>/dev/null || echo "SpeedBreaker (no VERSION file)"), started $(date '+%F %T %z')"
[ "$PORTABLE" = 1 ] && say "portable mode: portable.txt in $HERE (data/ and cache/ beside it)"

# An update the game downloaded (Settings > Advanced > Check for Updates >
# Update Now) waits in .update/; the player's Restart Now wrote the plan,
# .update/swap, and started this script again. Here, with no game running,
# the new files take the old ones' places (runtime/update/swap.h explains the
# folder, and swap.cpp has the same steps in the same order). Each step is a
# rename and can be repeated: what is done is read from which files are
# where, so after a power cut the next start, from Steam or anywhere, finishes
# it. Only names in the plan are moved (they come from the two versions'
# SHA256SUMS): never the player's own things in this folder. This script
# comes last, in one step, so there is always one to start.
# tests/launcher_swap_test.sh runs these functions alone, cut off everywhere.

# swap_entry <folder> <dir|file|gone> <name>: one entry of the plan; fails if
# it can't be done (then the old one is still, or again, in its place).
swap_entry() {
    local now="$1/$3" next="$1/.update/incoming/$3" old="$1/.update/outgoing/$3"
    case "$2" in
        gone)
            [ -e "$now" ] || return 0
            [ ! -e "$old" ] && mv "$now" "$old" ;;
        dir)
            [ -e "$next" ] || return 0
            if [ -e "$now" ]; then
                [ ! -e "$old" ] && mv "$now" "$old" || return 1
            fi
            mv "$next" "$now" && return 0
            [ ! -e "$now" ] && [ -e "$old" ] && mv "$old" "$now"
            return 1 ;;
        file)
            [ -e "$next" ] || return 0
            if [ -e "$now" ] && [ ! -e "$old" ]; then
                ln "$now" "$old" 2>/dev/null || { cp -p "$now" "$old.part" && mv "$old.part" "$old"; } || return 1
            fi
            mv -f "$next" "$now" ;;
        *) return 1 ;;
    esac
}

# finish_swap <folder>: 0 when a decided swap was carried out, 1 when there
# was none, 2 when it can't be finished (the log says why; the game starts as
# it is).
finish_swap() {
    local dir=$1 u="$1/.update" line word name n=0 ended=0 from="" to="" keep="" plan="" nl=$'\n'
    [ -f "$u/swap" ] || return 1
    while IFS= read -r line; do
        n=$((n + 1))
        word=${line%% *}
        name=${line#* }
        case "$n:$word" in
            1:*) [ "$line" = "speedbreaker-swap 1" ] || break ;;
            2:from) from=$name ;;
            3:to) to=$name ;;
            4:keep | 4:drop) keep=$word ;;
            [1-4]:*) break ;;
            *:dir | *:file | *:gone)
                case "$name" in
                    "" | .* | *[!A-Za-z0-9._-]* | data | cache | game | save | saves | portable.txt) break ;;
                esac
                plan="$plan$word $name$nl" ;;
            *:end) ended=1; break ;;
            *) break ;;
        esac
    done < "$u/swap"
    if [ "$ended" != 1 ] || [ -z "$from" ] || [ -z "$to" ] || [ -z "$plan" ]; then
        say "update: .update/swap isn't a plan this version knows (line $n): left as it is"
        return 2
    fi
    say "update: $from -> $to"
    mkdir -p "$u/outgoing" || return 2
    while read -r word name; do
        [ -n "$word" ] || continue
        if ! swap_entry "$dir" "$word" "$name"; then
            say "update: $name can't be replaced: the game starts as it is"
            return 2
        fi
    done <<< "$plan"
    # Everything is in place. The version that left is kept for Go Back, or
    # goes (after going back).
    if [ "$keep" = keep ]; then
        if [ -n "$(ls -A "$u/outgoing")" ]; then
            rm -rf "$u/previous" && mv "$u/outgoing" "$u/previous" || return 2
        fi
        [ ! -f "$u/back.new" ] || mv -f "$u/back.new" "$u/back" || return 2
        echo 0 > "$u/trial"
    else
        rm -f "$u/trial"
    fi
    rm -rf "$u/outgoing" "$u/incoming"
    rm -f "$u/ready"
    sync -f "$u" 2> /dev/null || sync  # (this drive only, where sync can)
    rm -f "$u/swap" || return 2
    say "update: done, this is $to now"
    return 0
}

# check_trial <folder>: counts the starts of a version that hasn't shown its
# picture yet (the game removes .update/trial when it does). Started twice
# without: the version before comes back by itself (0: the swap back is
# decided, and the game tells the player). 1 otherwise.
check_trial() {
    local u="$1/.update" n
    [ -f "$u/trial" ] || return 1
    n="$(head -c 1 "$u/trial")"
    case "$n" in [0-9]) ;; *) n=0 ;; esac
    if [ "$n" -ge 2 ] && [ -f "$u/back" ]; then
        if [ -d "$u/previous" ]; then
            rm -f "$u/ready"
            rm -rf "$u/incoming"
            mv "$u/previous" "$u/incoming" || return 1
        fi
        if [ -d "$u/incoming" ]; then
            sed -n '2s/^from //p' "$u/back" > "$u/rolledback"
            say "update: $(cat "$u/rolledback") was started twice and never showed its picture: the version before comes back"
            rm -rf "$u/outgoing"
            rm -f "$u/back.new"
            mv -f "$u/back" "$u/swap" && return 0
        fi
    fi
    [ "$n" -lt 9 ] && n=$((n + 1))
    echo "$n" > "$u/trial"
    return 1
}

# tidy_update <folder>: an update that was under way, or a version on trial,
# while the version here is neither of them: the player unpacked another
# download over this folder meanwhile (the README's way to update by hand).
# That one stays, and what was left for the others goes. (The game has the
# same: swap.cpp, Tidy.)
tidy_update() {
    local u="$1/.update" here from to
    here="$(sed -n '1s/^SpeedBreaker[^(]* \(v[0-9][0-9A-Za-z._-]*\) (.*/\1/p' "$1/VERSION" 2> /dev/null)"
    [ -n "$here" ] || return 0
    if [ -f "$u/swap" ]; then
        from="$(sed -n '2s/^from //p' "$u/swap")"
        to="$(sed -n '3s/^to //p' "$u/swap")"
        [ -n "$from" ] && [ -n "$to" ] && [ "$here" != "$from" ] && [ "$here" != "$to" ] || return 0
        say "update: $from -> $to was under way, but this is $here, put here by hand: dropped"
        rm -f "$u/ready" "$u/trial" "$u/back.new"
        rm -rf "$u/incoming" "$u/outgoing"
        rm -f "$u/swap"  # last: cut off before this, the next start does it again
    elif [ -f "$u/trial" ]; then
        from="$(sed -n '2s/^from //p' "$u/back" 2> /dev/null)"
        [ "$here" != "$from" ] || return 0
        say "update: ${from:-another version} was on trial, but this is $here, put here by hand"
        rm -f "$u/trial"
    fi
    return 0
}

# hold_update <folder>: .update is this start's alone (file descriptor 9)
# until let_update_go. The game keeps it locked while it runs, and another
# start while it swaps. 0: held, or this system has no flock. 1: a game runs
# here: a second copy beside it changes nothing, and isn't counted as a start
# without a picture. 3: another start has just put an update in place.
hold_update() {
    command -v flock > /dev/null 2>&1 || return 0
    { exec 9< "$1/.update"; } 2> /dev/null || return 0
    flock -n 9 2> /dev/null
    [ $? = 1 ] || return 0
    [ -f "$1/.update/swap" ] || return 1
    say "update: another start is putting it in place: waiting for that"
    flock -w 20 9 2> /dev/null || return 1
    [ -f "$1/.update/swap" ] || return 3
    return 0
}
let_update_go() { { exec 9<&-; } 2> /dev/null; }

# update_at_start <folder> [<the first argument>]: 0 when another version is
# in place now than when this start began.
update_at_start() {
    local swapped
    hold_update "$1"
    case $? in
        1) let_update_go; return 1 ;;
        3) let_update_go; return 0 ;;
    esac
    tidy_update "$1"
    finish_swap "$1"
    swapped=$?
    # A command (--where, --install ...) shows no picture: it doesn't count.
    case "${2:-}" in
        --after-update) ;;
        --*) [ "$swapped" = 1 ] && swapped=4 ;;
    esac
    if [ "$swapped" = 1 ] && check_trial "$1"; then
        finish_swap "$1"
        swapped=$?
    fi
    let_update_go
    return "$swapped"
}

if [ "$VERSION_ONLY" = 0 ] && [ -d "$HERE/.update" ] && update_at_start "$HERE" "${1:-}"; then
    # The launcher of the version that is here now starts it.
    SB_SWAPPED=1 exec "$HERE/speedbreaker.sh" "$@"
fi

# Up to v0.1.0 the game was here at the top, beside this script; since v0.1.1
# it is lib/SpeedBreaker. A newer release unpacked over an older folder (the
# README's way to update) leaves the old program behind: an old version that
# runs if started directly. With the new one in lib/, it goes (or, if it
# can't be removed, it's renamed aside), once, and the log says so.
OLD="$HERE/SpeedBreaker"
if [ "$VERSION_ONLY" = 0 ] && [ -f "$BIN" ] && [ -f "$OLD" ] && [ ! -L "$OLD" ]; then
    if rm -f "$OLD" 2>/dev/null && [ ! -e "$OLD" ]; then
        say "removed SpeedBreaker at the top of this folder: an earlier release's program, left by unpacking this one over it (the game is lib/SpeedBreaker now)"
    elif mv -f "$OLD" "$OLD.old" 2>/dev/null; then
        say "renamed SpeedBreaker at the top of this folder to SpeedBreaker.old: an earlier release's program (the game is lib/SpeedBreaker now)"
    else
        say "warning: can't remove SpeedBreaker at the top of this folder, an earlier release's program (the game is lib/SpeedBreaker now): delete it, and start the game with speedbreaker.sh"
    fi
fi
if [ ! -f "$BIN" ]; then
    say "no lib/SpeedBreaker in $HERE: unpack the whole download again"
    exit 1
fi

# The same way, libraries an earlier release had and this one doesn't stay
# in lib/ (the Steam Frame's glslang went from .so.14 to .so.16: the old
# files stayed beside the new ones). Unused while the game names what it
# needs by version, but the loader looks in lib/ first, so a library a later
# release takes from the system instead would still be found here. SHA256SUMS
# lists every file of this release: a library (a file named *.so or *.so.*,
# not a link) directly in lib/, lib/cxx/ or lib/glibc/ that it doesn't list
# goes, and the log names it. Nothing else in this folder (portable mode's
# data/ and cache/, anything of the player's), nothing below those three
# folders, and nothing at all unless SHA256SUMS is this release's whole list:
# every line a checksum and a name, lib/SpeedBreaker among them, and every
# lib/ file it names here (otherwise one line, and the folder is left as it
# is). tests/launcher_leftovers_test.sh runs this function alone.
old_libraries() {
    [ "${VERSION_ONLY:-0}" = 0 ] || return 0
    # (Half way through an update lib/ can be the new version's while
    # SHA256SUMS is still the old one's.)
    [ ! -f "$1/.update/swap" ] || { say "an update isn't finished: libraries of earlier releases not looked for"; return 0; }
    local dir=$1 nl=$'\n' cr=$'\r' line listed rest name f rel
    listed=$nl  # the names SHA256SUMS lists, one a line
    if [ ! -f "$dir/SHA256SUMS" ]; then
        say "no SHA256SUMS in this folder: libraries of earlier releases not looked for"
        return 0
    fi
    while IFS= read -r line || [ -n "$line" ]; do
        line=${line%"$cr"}
        [ -n "$line" ] || continue
        case "${line:0:64}" in *[!0123456789abcdefABCDEF]*) line="" ;; esac
        case "${line:64:2}" in "  " | " *") ;; *) line="" ;; esac
        if [ "${#line}" -le 66 ]; then
            say "SHA256SUMS has a line that isn't a checksum and a file name: libraries of earlier releases not looked for"
            return 0
        fi
        listed="$listed${line:66}$nl"
    done < "$dir/SHA256SUMS"
    case "$listed" in
        *"${nl}lib/SpeedBreaker$nl"*) ;;
        *) say "SHA256SUMS doesn't list lib/SpeedBreaker: libraries of earlier releases not looked for"; return 0 ;;
    esac
    rest=${listed#"$nl"}
    while [ -n "$rest" ]; do
        name=${rest%%"$nl"*}
        rest=${rest#*"$nl"}
        case "$name" in
            lib/*) if [ ! -f "$dir/$name" ]; then
                       say "SHA256SUMS lists $name, which isn't here: libraries of earlier releases not looked for (unpack the whole download again)"
                       return 0
                   fi ;;
        esac
    done
    for f in "$dir"/lib/* "$dir"/lib/cxx/* "$dir"/lib/glibc/*; do
        [ -f "$f" ] && [ ! -L "$f" ] || continue
        rel=${f#"$dir"/}
        case "${rel##*/}" in *.so | *.so.*) ;; *) continue ;; esac
        case "$listed" in *"$nl$rel$nl"*) continue ;; esac
        if rm -f "$f" 2>/dev/null && [ ! -e "$f" ]; then
            say "removed $rel: a library this release doesn't have (not in its SHA256SUMS), left by unpacking it over an earlier one"
        else
            say "warning: can't remove $rel, a library this release doesn't have (not in its SHA256SUMS)"
        fi
    done
    return 0
}
old_libraries "$HERE"
say "system: $(. /etc/os-release 2>/dev/null; echo "${NAME:-unknown} ${VERSION_ID:-}${BUILD_ID:+ build $BUILD_ID}${VARIANT_ID:+ ($VARIANT_ID)}"), kernel $(uname -r)," \
    "CPU$(grep -m1 '^model name' /proc/cpuinfo | cut -d: -f2-), $(nproc) threads, $(awk '/^MemTotal/ { printf "%.1f GB", $2 / 1048576 }' /proc/meminfo)"

# The game is compiled for x86-64-v3 (AVX2, FMA, BMI2, MOVBE: Intel Haswell,
# AMD Zen and later; every Steam Deck). On an older CPU it would die at its
# first such instruction with SIGILL, which says nothing to a player.
# (The arm64 build, the Steam Frame's, needs nothing beyond ARMv8.)
flags=" $(grep -m1 '^flags' /proc/cpuinfo | cut -d: -f2-) "
missing=""
if [ "$(uname -m)" = x86_64 ]; then
    for f in avx2 fma bmi2 movbe; do
        case "$flags" in *" $f "*) ;; *) missing="$missing $f" ;; esac
    done
fi
if [ -n "$missing" ]; then
    say "this CPU lacks$missing: the game needs an x86-64-v3 CPU (Intel Haswell / AMD Zen or later)"
    exit 1
fi
# The loader's library path splits at ':' and ';' and expands $ORIGIN, $LIB
# and $PLATFORM, so in a folder named "Need for Speed: Most Wanted" the game
# wouldn't find its libraries ("libglslang.so.16: cannot open shared object
# file"). Say so instead.
case "$HERE" in
    *[:\;\$]*) say "the folder's path has a ':', ';' or '\$' ($HERE): move it or rename that folder"; exit 1 ;;
esac

# Newer wins, separately for the C and the C++ runtime.
case "$(uname -m)" in
    aarch64) LOADER_NAME=ld-linux-aarch64.so.1 HOST_LOADER=/lib/ld-linux-aarch64.so.1 ;;
    *) LOADER_NAME=ld-linux-x86-64.so.2 HOST_LOADER=/lib64/ld-linux-x86-64.so.2 ;;
esac
BUNDLED_LOADER="$HERE/lib/glibc/$LOADER_NAME"
loader_version() { "$1" --version 2>/dev/null | sed -n '1s/.* version \([0-9][0-9.]*[0-9]\).*/\1/p'; }
cxx_version() { grep -ao 'GLIBCXX_3\.4\.[0-9]*' "$1" 2>/dev/null | sort -uV | tail -1; }
older() { [ "$1" != "$2" ] && [ "$(printf '%s\n%s\n' "$1" "$2" | sort -V | head -1)" = "$1" ]; }  # $1 < $2

host_glibc=""
[ -x "$HOST_LOADER" ] && host_glibc="$(loader_version "$HOST_LOADER")"
bundled_glibc="$(loader_version "$BUNDLED_LOADER")"
# Unpacked on a card formatted for Windows (files without the execute
# permission) or a drive mounted noexec, nothing here can run: the loader
# fails first, and the system's then refuses the game's newer glibc needs.
# (Only where there is a bundled loader: the arm64 bundle has none.)
if [ -e "$BUNDLED_LOADER" ] && [ -z "$bundled_glibc" ]; then
    say "can't run lib/glibc/$LOADER_NAME: is this folder on a card formatted for Windows (FAT32, exFAT, NTFS), or a drive mounted noexec? (README.md, 1. Unpack)"
fi
case "${NFSMW_BUNDLED_GLIBC:-}" in
    1) use_glibc=1 ;;
    0) use_glibc=0 ;;
    *) if [ -n "$bundled_glibc" ] && { [ -z "$host_glibc" ] || older "$host_glibc" "$bundled_glibc"; }; then use_glibc=1; else use_glibc=0; fi ;;
esac
# No bundled C library (the arm64 bundle): the system's, whatever was asked.
[ -e "$BUNDLED_LOADER" ] || use_glibc=0

host_cxx=""
for f in /usr/lib/libstdc++.so.6 /usr/lib64/libstdc++.so.6 /usr/lib/x86_64-linux-gnu/libstdc++.so.6 /lib/x86_64-linux-gnu/libstdc++.so.6 \
    /usr/lib/aarch64-linux-gnu/libstdc++.so.6; do
    if [ -e "$f" ]; then host_cxx="$(cxx_version "$f")"; break; fi
done
bundled_cxx="$(cxx_version "$HERE/lib/cxx/libstdc++.so.6")"
case "${NFSMW_BUNDLED_CXX:-}" in
    1) use_cxx=1 ;;
    0) use_cxx=0 ;;
    *) if [ -n "$bundled_cxx" ] && { [ -z "$host_cxx" ] || older "$host_cxx" "$bundled_cxx"; }; then use_cxx=1; else use_cxx=0; fi ;;
esac
[ -e "$HERE/lib/cxx/libstdc++.so.6" ] || use_cxx=0

LIBS="$HERE/lib"
[ "$use_cxx" = 1 ] && LIBS="$LIBS:$HERE/lib/cxx"
LOADER="$HOST_LOADER"
if [ "$use_glibc" = 1 ]; then
    LIBS="$LIBS:$HERE/lib/glibc"
    LOADER="$BUNDLED_LOADER"
fi
say "C library: $([ "$use_glibc" = 1 ] && echo bundled || echo "the system's") (system ${host_glibc:-none}, bundled ${bundled_glibc:-none});" \
    "C++ library: $([ "$use_cxx" = 1 ] && echo bundled || echo "the system's") (system ${host_cxx:-none}, bundled ${bundled_cxx:-none})"

# What the game needs, from bundle-info.txt's "Needs:" line (make_bundle.sh
# writes it: "Needs: GLIBC_2.43 and GLIBCXX_3.4.34 (...)"), against the C and
# C++ runtimes chosen above. When either is older, the loader would refuse
# the game ("GLIBC_2.43 not found", in this log only) and from Steam the game
# would just close: instead, one line here, a message on screen, and no start.
# That is the arm64 bundle on a SteamOS older than the one it was built on;
# the x86-64 bundle carries its runtimes and uses them whenever the system's
# are older, so it stops only if NFSMW_BUNDLED_GLIBC=0 or NFSMW_BUNDLED_CXX=0
# forces an older system's. No bundle-info.txt, no "Needs:" line in it, or a
# version that can't be read: no check (a missing file never stops a game
# that runs). tests/launcher_glibc_test.sh runs these functions alone.

# bundle_needs <bundle-info.txt>: sets need_glibc and need_cxx (e.g. 2.43 and
# 3.4.34) from its "Needs:" line; fails if it has neither.
bundle_needs() {
    local line
    line="$(sed -n 's/^Needs: //p' "$1" 2>/dev/null | head -1 | tr -d '\r')"
    line="${line%% (*}"  # the runtimes it was bundled with, in (), aren't the need
    need_glibc="$(printf '%s\n' "$line" | sed -n 's/.*GLIBC_\([0-9][0-9.]*[0-9]\).*/\1/p')"
    need_cxx="$(printf '%s\n' "$line" | sed -n 's/.*GLIBCXX_\([0-9][0-9.]*[0-9]\).*/\1/p')"
    [ -n "$need_glibc$need_cxx" ]
}

# runtime_dialog <seconds> <title> <text>: the text in a window with one
# button, from zenity or kdialog (whichever this system has; SteamOS has
# both), closed by that button or after <seconds>, so Steam is never left
# waiting on it. It runs on the system's own libraries (the bundle's are only
# ever given to the game's loader; an LD_LIBRARY_PATH from elsewhere is
# dropped) and, where there is an X display, on X11, as the game does
# (gamescope matches X11 windows to the Steam entry that started them). No
# display, or neither program: the log line alone.
runtime_dialog() {
    local secs=$1 title=$2 text=$3 prog x11="" pid n=0 how=closed rc
    if [ -z "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ]; then
        say "no display: the message isn't shown"
        return 1
    fi
    if prog="$(command -v zenity)"; then
        set -- "$prog" --error --title="$title" --text="$text"
    elif prog="$(command -v kdialog)"; then
        set -- "$prog" --title "$title" --error "$text"
    else
        say "no zenity or kdialog here: the message isn't shown"
        return 1
    fi
    [ -n "${DISPLAY:-}" ] && x11="GDK_BACKEND=x11 QT_QPA_PLATFORM=xcb"
    env -u LD_LIBRARY_PATH $x11 "$@" &
    pid=$!
    {  # (bash's own "Terminated" notice for one it closes kept out of the log)
        while kill -0 "$pid"; do
            if [ "$n" -ge $((secs * 5)) ]; then
                how="unanswered, closed after $secs s"
                kill "$pid"
                sleep 1
                kill -0 "$pid" && kill -9 "$pid"
                break
            fi
            sleep 0.2
            n=$((n + 1))
        done
        wait "$pid"
    } 2>/dev/null
    rc=$?
    say "the message: ${prog##*/}, $how (exit $rc)"
}

# runtime_check: the above for the runtimes chosen (use_glibc, use_cxx and
# the versions found); fails, after the log line and the message, if the
# game needs more than they give.
runtime_check() {
    local glibc cxx from_glibc from_cxx what="" need="" have="" forced
    if ! bundle_needs "$HERE/bundle-info.txt"; then
        say "no \"Needs:\" line to read in bundle-info.txt: the C and C++ runtimes not checked"
        return 0
    fi
    if [ "$use_glibc" = 1 ]; then glibc=$bundled_glibc from_glibc="the bundled"; else glibc=$host_glibc from_glibc="the system's"; fi
    if [ "$use_cxx" = 1 ]; then cxx=$bundled_cxx from_cxx="the bundled"; else cxx=$host_cxx from_cxx="the system's"; fi
    cxx=${cxx#GLIBCXX_}
    if [ -n "$need_glibc" ]; then
        need="glibc $need_glibc" have="$from_glibc glibc ${glibc:-?}"
        [ -n "$glibc" ] && older "$glibc" "$need_glibc" && what="the C library is"
    fi
    if [ -n "$need_cxx" ]; then
        need="$need${need:+ and }GLIBCXX_$need_cxx" have="$have${have:+ and }$from_cxx GLIBCXX_${cxx:-?}"
        if [ -n "$cxx" ] && older "$cxx" "$need_cxx"; then
            if [ -n "$what" ]; then what="the C and C++ libraries are"; else what="the C++ library is"; fi
        fi
    fi
    [ -n "$what" ] || return 0
    forced="${NFSMW_BUNDLED_GLIBC:+, NFSMW_BUNDLED_GLIBC=$NFSMW_BUNDLED_GLIBC}${NFSMW_BUNDLED_CXX:+, NFSMW_BUNDLED_CXX=$NFSMW_BUNDLED_CXX}"
    say "$what older than the game needs: it needs $need (bundle-info.txt), and here it would run on $have${forced:+ (${forced#, })}: not started"
    # The bundle's own C library is here but can't run from this folder (the
    # line above about a card formatted for Windows): moving the folder is
    # the fix, not a newer system, so no message that says otherwise.
    case "$what" in
        "the C "*) [ "$use_glibc" = 0 ] && [ -e "$BUNDLED_LOADER" ] && [ -z "$bundled_glibc" ] && return 1 ;;
    esac
    runtime_dialog 30 "SpeedBreaker" "SpeedBreaker needs a newer SteamOS. Update SteamOS, then start the game again."
    return 1
}
runtime_check || exit 1

# Laptops with two GPUs: an Intel or AMD one in the processor, beside an
# NVIDIA graphics card. The game itself draws with the discrete GPU (its
# log's "[video] Vulkan devices:" line lists them all; NFSMW_GPU=<index or
# part of a name> picks another). With NVIDIA's own driver, this also turns
# on NVIDIA's PRIME render offload for the game, as NVIDIA documents for
# Vulkan programs: __NV_PRIME_RENDER_OFFLOAD=1 enables NVIDIA's Vulkan layer,
# which lists the NVIDIA GPU first. The idea and its first version: GitHub
# PR #6 by lydacious (tested on an i9-13900H laptop with an RTX 3050: the game
# had run on the Intel GPU, and ran at 60 fps on the NVIDIA one).
# Only when a GPU is driven by NVIDIA's kernel driver, another GPU is in use
# beside it, and NVIDIA's Vulkan driver is where the Vulkan loader looks for
# drivers; never over a value already set (__NV_PRIME_RENDER_OFFLOAD=0 in
# Steam's launch options turns it off). Left out on purpose:
#   VK_DRIVER_FILES=<NVIDIA's driver only>: the other GPU would vanish, so a
#     broken NVIDIA driver (updated, not yet rebooted) would leave the game no
#     GPU instead of the integrated one, and NFSMW_GPU couldn't pick it; the
#     game prefers the NVIDIA GPU without it.
#   __GLX_VENDOR_LIBRARY_NAME=nvidia: OpenGL only, which the game doesn't
#     use; it would only move programs the game starts (a file dialog, the
#     web browser) onto the NVIDIA GPU.
# One log line names the PCI GPUs (none on the Steam Frame, whose GPU isn't
# on PCI: no line) and what was done. tests/launcher_prime_test.sh runs these
# two functions on made-up /sys, /proc and Vulkan folders (<root>).

# nvidia_icd [root]: NVIDIA's Vulkan driver manifest, where the Vulkan loader
# looks (its folders, in its order), or nothing.
nvidia_icd() {
    local root="${1:-}" IFS=: dir name
    for dir in ${XDG_CONFIG_HOME:-$HOME/.config} ${XDG_CONFIG_DIRS:-/etc/xdg} /etc \
        ${XDG_DATA_HOME:-$HOME/.local/share} ${XDG_DATA_DIRS:-/usr/local/share:/usr/share} /usr/local/share /usr/share; do
        [ -n "$dir" ] || continue
        for name in nvidia_icd.json "nvidia_icd.$(uname -m).json"; do
            if [ -f "$root$dir/vulkan/icd.d/$name" ]; then
                echo "$dir/vulkan/icd.d/$name"
                return 0
            fi
        done
    done
    return 1
}

# prime_offload [root]: the above.
prime_offload() {
    local root="${1:-}" d class vendor device driver kind version gpus="" nvidia=0 others=0 icd
    for d in "$root"/sys/bus/pci/devices/*; do
        class="$(cat "$d/class" 2>/dev/null)" || continue
        case "$class" in 0x03*) ;; *) continue ;; esac  # display controllers: VGA, 3D, other
        vendor="$(cat "$d/vendor" 2>/dev/null)"
        device="$(cat "$d/device" 2>/dev/null)"
        driver="$(readlink "$d/driver" 2>/dev/null)"
        driver="${driver##*/}"
        case "$vendor" in
            0x10de) kind=NVIDIA ;; 0x8086) kind=Intel ;; 0x1002) kind=AMD ;; *) kind=PCI ;;
        esac
        gpus="$gpus${gpus:+, }$kind ${vendor#0x}:${device#0x} (${driver:-no driver})"
        if [ "$vendor" = 0x10de ]; then
            [ "$driver" = nvidia ] && nvidia=$((nvidia + 1))
        else
            case "$driver" in ""|vfio-pci|pci-stub) ;; *) others=$((others + 1)) ;; esac  # not passed to a VM
        fi
    done
    [ -n "$gpus" ] || return 0
    if [ "$nvidia" = 0 ] || [ "$others" = 0 ] || [ ! -d "$root/proc/driver/nvidia" ]; then
        say "graphics: $gpus"
        return 0
    fi
    version="$(sed -n '1s/.*  \([0-9][0-9.]*[0-9]\)  .*/\1/p' "$root/proc/driver/nvidia/version" 2>/dev/null)"
    gpus="$gpus; NVIDIA driver${version:+ $version} beside another GPU"
    if ! icd="$(nvidia_icd "$root")"; then
        say "graphics: $gpus, but no NVIDIA Vulkan driver (nvidia_icd.json) where the Vulkan loader looks: no PRIME render offload"
    elif [ -n "${__NV_PRIME_RENDER_OFFLOAD+set}" ]; then
        say "graphics: $gpus; NVIDIA's Vulkan driver $icd; __NV_PRIME_RENDER_OFFLOAD=$__NV_PRIME_RENDER_OFFLOAD was already set: left as it is"
    else
        export __NV_PRIME_RENDER_OFFLOAD=1
        say "graphics: $gpus; NVIDIA's Vulkan driver $icd; __NV_PRIME_RENDER_OFFLOAD=1 (PRIME render offload: NVIDIA's layer lists its GPU first)"
    fi
}
prime_offload

# The Steam Frame's Adreno GPU and Mesa's Turnip driver: every render pass is
# drawn straight to memory (TU_DEBUG=sysmem) instead of through the GPU's tile
# memory. For this game the tiled path costs more than it saves: before the
# main scene and the sun's shadow map are drawn tile by tile, Turnip runs
# every draw once more to sort them into tiles, and its choice between the
# two paths doesn't count that pass. On a Steam Frame (2026-11-22, the same
# picture both ways): about 1 ms less GPU time a frame at 1x, 3 ms at 2x
# (31 -> 35 fps in the city). Only on arm64: TU_DEBUG is read by Turnip
# alone, and the x86-64 machines have AMD, Intel or NVIDIA GPUs. Never over
# a value already set (TU_DEBUG= in Steam's launch options leaves Turnip its
# own choice); NFSMW_TURNIP_SYSMEM=0 turns it off.
# tests/launcher_turnip_test.sh runs this function alone.
turnip_sysmem() {
    [ "$(uname -m)" = aarch64 ] || return 0
    if [ "${NFSMW_TURNIP_SYSMEM:-1}" = 0 ]; then
        say "graphics: NFSMW_TURNIP_SYSMEM=0: Turnip chooses between its tile memory and memory itself"
    elif [ -n "${TU_DEBUG+set}" ]; then
        say "graphics: TU_DEBUG=$TU_DEBUG was already set: left as it is"
    else
        export TU_DEBUG=sysmem
        say "graphics: TU_DEBUG=sysmem (Turnip draws straight to memory, not through its tile memory; NFSMW_TURNIP_SYSMEM=0 turns this off)"
    fi
}
turnip_sysmem

# Game Mode (gamescope, from Steam's environment): the game runs fullscreen
# at the resolution Steam sets for it (Properties > General > Game
# Resolution). SDL uses X11 (gamescope's Xwayland), which is how gamescope
# matches the game's window to the Steam shortcut that launched it; the same
# in Desktop Mode, as the distrobox launcher (scripts/steamos/speedbreaker.sh) does.
GAME_MODE=0
if [ -n "$GAMESCOPE_WAYLAND_DISPLAY" ] || [ "$XDG_CURRENT_DESKTOP" = gamescope ]; then GAME_MODE=1; fi
export NFSMW_GAME_MODE="${NFSMW_GAME_MODE:-$GAME_MODE}"
export SDL_VIDEODRIVER="${SDL_VIDEODRIVER:-x11}"

# What the log gets for bug reports beyond the game's own lines: the left
# stick and the triggers once a second, raw and as the game gets them
# (NFSMW_INPUT_LOG: a drifting stick or a worn trigger shows there). The
# renderer's [latency] line (NFSMW_LOG_LATENCY: submissions by call site,
# submit to completion, time with no GPU work queued) is not turned on: once
# a second it filled about a fifth of a player's log and a quarter of a crash
# report's last lines, and the [perf] line already has the GPU's busy time
# and the submissions a frame. NFSMW_LOG_LATENCY=1 in Steam's launch options
# adds it; a value set there is kept. tests/launcher_logs_test.sh runs this
# function alone.
game_logs() {
    export NFSMW_INPUT_LOG="${NFSMW_INPUT_LOG:-1}"
}
game_logs
say "Game Mode $NFSMW_GAME_MODE, video $SDL_VIDEODRIVER, display ${DISPLAY:-none}${GAMESCOPE_WAYLAND_DISPLAY:+, gamescope $GAMESCOPE_WAYLAND_DISPLAY}"

[ "$VERSION_ONLY" = 1 ] && exec >&3 3>&-
# exec: Steam's Exit Game stops the game itself (no lifeline needed).
exec "$LOADER" --library-path "$LIBS" --argv0 "$BIN" "$BIN" "$@"
