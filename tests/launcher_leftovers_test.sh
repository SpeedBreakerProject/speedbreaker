#!/bin/bash
# The SteamOS launcher's removal of libraries an earlier release left in lib/
# (scripts/steamos/bundle/speedbreaker.sh: old_libraries, run alone), on
# made-up bundle folders. Registered by tests/CMakeLists.txt, or:
#   bash tests/launcher_leftovers_test.sh scripts/steamos/bundle/speedbreaker.sh
# Each case: a folder (files, the SHA256SUMS it has); then what the function
# printed and which files went. Only library files directly in lib/,
# lib/cxx/ and lib/glibc/ that SHA256SUMS doesn't list may go, and nothing
# unless SHA256SUMS is a whole release's list. Runs under bash 3.2 (macOS's
# /bin/bash) and later, with set -u.
set -u
LAUNCHER=${1:?usage: launcher_leftovers_test.sh <speedbreaker.sh>}
[ -f "$LAUNCHER" ] || { echo "no $LAUNCHER"; exit 1; }
# The function, as the launcher has it (from "old_libraries() {" to its "}").
FUNCS="$(awk '/^old_libraries\(\) \{$/ { on = 1 } on { print } on && /^\}$/ { on = 0 }' "$LAUNCHER")"
case "$FUNCS" in *"old_libraries() {"*) ;; *) echo "FAIL: old_libraries not found in $LAUNCHER"; exit 1 ;; esac

T="$(mktemp -d "${TMPDIR:-/tmp}/launcher_leftovers_test.XXXXXX")" || exit 1
trap 'chmod -R u+w "$T" 2>/dev/null; rm -rf "$T"' EXIT

failures=0
cases=0
# The sha256 of an empty file: every made-up file is empty, so each
# SHA256SUMS line is what sha256sum would write.
EMPTY=e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855
# What the two downloads hold (v0.2.8's, shortened: licenses/ is one file).
ARM64="README.md VERSION bundle-info.txt lib/SpeedBreaker lib/libSDL3.so.0 lib/libSPIRV-Tools-opt.so lib/libSPIRV-Tools.so
lib/libSPIRV.so.16 lib/libglslang-default-resource-limits.so.16 lib/libglslang.so.16 licenses/README.txt speedbreaker.sh"
X86_64="$ARM64 lib/cxx/libgcc_s.so.1 lib/cxx/libstdc++.so.6 lib/glibc/ld-linux-x86-64.so.2 lib/glibc/libc.so.6
lib/glibc/libm.so.6 lib/glibc/libnss_files.so.2"
OLD="lib/libSPIRV.so.14 lib/libglslang-default-resource-limits.so.14 lib/libglslang.so.14"  # v0.2.7's, on the Frame

# bundle <folder> <files...>: a folder with those (empty) files and a
# SHA256SUMS listing them, as make_bundle.sh writes it (sorted, "sum  name").
# Names are split at spaces and newlines; files() adds one with spaces.
bundle() {
    local d=$1 f; shift
    mkdir -p "$d"
    for f in $*; do files "$d" "$f"; done
    (cd "$d" && find . -type f ! -name SHA256SUMS | sed 's|^\./||' | LC_ALL=C sort | sed "s/^/$EMPTY  /") > "$d/SHA256SUMS"
}
files() {  # files <folder> <name...>: empty files, not listed
    local d=$1 f; shift
    for f in "$@"; do mkdir -p "$d/$(dirname "$f")"; : > "$d/$f"; done
}
snap() { (cd "$1" && find . | LC_ALL=C sort); }  # every name in the folder
# run <name> <folder>: the function on the folder, in a clean environment
# with set -u. Sets OUT (what it printed), RC, and GONE (names that were in
# the folder before and aren't after, one a line).
run() {
    local name=$1 d=$2 before
    before="$(snap "$d")"
    OUT="$(env -i PATH="$PATH" "$BASH" -c '
        set -u
        say() { echo "[launcher] $*"; }
        eval "$1"
        old_libraries "$2"
        echo "RC $?"
    ' bash "$FUNCS" "$d" 2>&1)"
    RC="$(echo "$OUT" | sed -n 's/^RC //p')"
    OUT="$(echo "$OUT" | grep -v '^RC ')"
    GONE="$(LC_ALL=C comm -23 <(echo "$before") <(snap "$d") | sed 's|^\./||')"
    cases=$((cases + 1))
    printf '%s\n  log: %s\n  gone: %s\n' "$name" "$(echo "${OUT:-(none)}" | sed '2,$s/^/       /')" "$(echo "${GONE:-(none)}" | tr '\n' ' ')"
}
check() {  # check <description> <shell test...>
    local what=$1; shift
    if ! "$@"; then failures=$((failures + 1)); echo "  FAIL: $what"; fi
}
lines() { [ -z "$1" ] && echo 0 || echo "$1" | wc -l | tr -d ' '; }
sorted() { echo "$*" | tr ' ' '\n' | grep -v '^$' | LC_ALL=C sort; }

# 1. Whole downloads, nothing left over: nothing printed, nothing goes.
bundle "$T/arm64" $ARM64
run "the arm64 download, whole" "$T/arm64"
check "silent, nothing gone" [ -z "$OUT$GONE" ] && check "exit 0" [ "$RC" = 0 ]
bundle "$T/x86_64" $X86_64
run "the x86-64 download, whole" "$T/x86_64"
check "silent, nothing gone" [ -z "$OUT$GONE" ]

# 2. v0.2.8's arm64 download unpacked over v0.2.7's: glslang's .so.14 files
# go (one line each), its .so.16 files and everything else stay.
bundle "$T/update" $ARM64
files "$T/update" $OLD
run "arm64, unpacked over the release before (.so.14 beside .so.16)" "$T/update"
check "the three .so.14 gone" [ "$GONE" = "$(sorted $OLD)" ]
check "one line each" [ "$(lines "$OUT")" = 3 ]
check "the line" [ "$(echo "$OUT" | head -1)" = "[launcher] removed lib/libSPIRV.so.14: a library this release doesn't have (not in its SHA256SUMS), left by unpacking it over an earlier one" ]
run "the same folder, started again" "$T/update"
check "silent the next time" [ -z "$OUT$GONE" ]

# 3. x86-64: libraries in lib/cxx/ and lib/glibc/ that the release doesn't
# list go too (one glibc stopped shipping, an older libstdc++), its own stay.
bundle "$T/x86old" $X86_64
files "$T/x86old" lib/glibc/libnss_compat.so.2 lib/cxx/libstdc++.so.5 lib/libSDL2-2.0.so.0
run "x86-64 with old files in lib/, lib/cxx/, lib/glibc/" "$T/x86old"
check "the three gone" [ "$GONE" = "$(sorted lib/cxx/libstdc++.so.5 lib/glibc/libnss_compat.so.2 lib/libSDL2-2.0.so.0)" ]
check "three lines" [ "$(lines "$OUT")" = 3 ]

# 4. No SHA256SUMS: one line, nothing goes.
bundle "$T/nosums" $ARM64
files "$T/nosums" $OLD
mv "$T/nosums/SHA256SUMS" "$T/nosums/SHA256SUMS.moved"
run "no SHA256SUMS" "$T/nosums"
check "nothing gone" [ -z "$GONE" ]
check "the line" [ "$OUT" = "[launcher] no SHA256SUMS in this folder: libraries of earlier releases not looked for" ]

# 5. SHA256SUMS edited or not this release's whole list: nothing goes.
bundle "$T/notes" $ARM64; files "$T/notes" $OLD
echo "my notes: back up the saves" >> "$T/notes/SHA256SUMS"
run "SHA256SUMS with a line of the player's" "$T/notes"
check "nothing gone, one line" [ -z "$GONE" ] && check "one line" [ "$(lines "$OUT")" = 1 ]
check "says why" [ "$OUT" = "[launcher] SHA256SUMS has a line that isn't a checksum and a file name: libraries of earlier releases not looked for" ]

bundle "$T/escaped" $ARM64; files "$T/escaped" $OLD
printf '\\%s  lib/odd\\nname.so\n' "$EMPTY" >> "$T/escaped/SHA256SUMS"  # sha256sum's form for a name with a newline
run "SHA256SUMS with an escaped name" "$T/escaped"
check "nothing gone" [ -z "$GONE" ]

bundle "$T/nobin" $ARM64; files "$T/nobin" $OLD
grep -v ' lib/SpeedBreaker$' "$T/nobin/SHA256SUMS" > "$T/nobin/s" && mv "$T/nobin/s" "$T/nobin/SHA256SUMS"
run "SHA256SUMS without lib/SpeedBreaker (not a release's list)" "$T/nobin"
check "nothing gone" [ -z "$GONE" ]
check "says why" [ "$OUT" = "[launcher] SHA256SUMS doesn't list lib/SpeedBreaker: libraries of earlier releases not looked for" ]

bundle "$T/half" $ARM64; files "$T/half" $OLD
mv "$T/half/lib/libglslang.so.16" "$T/half/libglslang.so.16.moved"
run "a lib/ file SHA256SUMS lists is missing (half unpacked)" "$T/half"
check "nothing gone" [ -z "$GONE" ]
check "says which" [ "$OUT" = "[launcher] SHA256SUMS lists lib/libglslang.so.16, which isn't here: libraries of earlier releases not looked for (unpack the whole download again)" ]

bundle "$T/empty" $ARM64; files "$T/empty" $OLD
: > "$T/empty/SHA256SUMS"
run "SHA256SUMS empty" "$T/empty"
check "nothing gone" [ -z "$GONE" ]

# Forms sha256sum and editors write: CRLF line ends, the binary-mode '*',
# no newline after the last line. Read as the plain list.
bundle "$T/crlf" $ARM64; files "$T/crlf" $OLD
sed 's/$/\r/' "$T/crlf/SHA256SUMS" > "$T/crlf/s" && mv "$T/crlf/s" "$T/crlf/SHA256SUMS"
run "SHA256SUMS with CRLF line ends" "$T/crlf"
check "only the .so.14 gone" [ "$GONE" = "$(sorted $OLD)" ]
bundle "$T/star" $ARM64; files "$T/star" $OLD
sed 's/^\([0-9a-f]*\)  /\1 */' "$T/star/SHA256SUMS" > "$T/star/s" && mv "$T/star/s" "$T/star/SHA256SUMS"
run "SHA256SUMS in binary mode ('sum *name')" "$T/star"
check "only the .so.14 gone" [ "$GONE" = "$(sorted $OLD)" ]
bundle "$T/nonl" $ARM64; files "$T/nonl" $OLD
grep -v ' lib/libglslang.so.16$' "$T/nonl/SHA256SUMS" > "$T/nonl/s"
printf '%s  lib/libglslang.so.16' "$EMPTY" >> "$T/nonl/s" && mv "$T/nonl/s" "$T/nonl/SHA256SUMS"
run "SHA256SUMS without a newline after its last line (a library)" "$T/nonl"
check "only the .so.14 gone (the last line's library kept)" [ "$GONE" = "$(sorted $OLD)" ]

# A line taken out by hand: that library is taken for an earlier release's
# and goes (unpacking the download again brings it back). The rule, pinned.
bundle "$T/cut" $ARM64
grep -v ' lib/libSDL3.so.0$' "$T/cut/SHA256SUMS" > "$T/cut/s" && mv "$T/cut/s" "$T/cut/SHA256SUMS"
run "a library's line taken out of SHA256SUMS" "$T/cut"
check "that library gone" [ "$GONE" = "lib/libSDL3.so.0" ]

# 6. What the player has in this folder, and anything not a library file
# directly in lib/, lib/cxx/ or lib/glibc/: kept. One real leftover beside
# them goes, so the function did run.
bundle "$T/player" $ARM64
files "$T/player" portable.txt notes.txt libmine.so.1 data/settings.toml data/game/default.xex data/game/lib/libx.so.1 \
    cache/pipelines.bin lib.old/libglslang.so.14 lib2/libx.so.1 lib/notes.txt lib/SpeedBreaker.old lib/extra/libz.so.1 \
    lib/glibc/extra/libc.so.5 lib/.hidden.so lib/libglslang.so.14
mkdir -p "$T/player/lib/libdir.so.3"
ln -s "$T/player/libmine.so.1" "$T/player/lib/liblink.so.1"
ln -s "$T/player/nowhere.so" "$T/player/lib/libdangling.so.2"
run "the player's files beside lib/ and odd things in it" "$T/player"
check "only lib/libglslang.so.14 gone" [ "$GONE" = "lib/libglslang.so.14" ]
check "the links and the folder still there" [ -L "$T/player/lib/liblink.so.1" ] && check "dangling link kept" [ -L "$T/player/lib/libdangling.so.2" ] \
    && check "folder kept" [ -d "$T/player/lib/libdir.so.3" ]

# 7. Spaces and pattern characters in the folder's and the files' names: each
# name is matched as it is.
D="$T/My Games/Speed Breaker [copy] *"
bundle "$D" $ARM64
files "$D" "lib/lib space.so.1" "lib/[ab].so" lib/xy.so
(cd "$D" && find . -type f ! -name SHA256SUMS | sed 's|^\./||' | LC_ALL=C sort | sed "s/^/$EMPTY  /") > "$D/SHA256SUMS"
files "$D" "lib/old lib.so.2" lib/a.so "lib/x*.so" $OLD
run "spaces, [ ] and * in the names" "$D"
check "the unlisted ones gone, the listed kept" [ "$GONE" = "$(printf '%s\n' "lib/a.so" "lib/libSPIRV.so.14" "lib/libglslang-default-resource-limits.so.14" \
    "lib/libglslang.so.14" "lib/old lib.so.2" "lib/x*.so" | LC_ALL=C sort)" ]
check "the listed one with a space kept" [ -f "$D/lib/lib space.so.1" ] && check "[ab].so kept" [ -f "$D/lib/[ab].so" ] \
    && check "xy.so kept" [ -f "$D/lib/xy.so" ]

# 8. A folder it can't change: a warning, the file stays, the game starts.
bundle "$T/ro" $ARM64; files "$T/ro" lib/libglslang.so.14
chmod a-w "$T/ro/lib"
if [ -w "$T/ro/lib" ]; then
    echo "(read-only folder case skipped: running as a user who can write anyway)"
else
    run "lib/ read-only" "$T/ro"
    check "nothing gone" [ -z "$GONE" ] && check "exit 0" [ "$RC" = 0 ]
    check "the warning" [ "$OUT" = "[launcher] warning: can't remove lib/libglslang.so.14, a library this release doesn't have (not in its SHA256SUMS)" ]
fi
chmod u+w "$T/ro/lib"

# 9. The launcher runs it on its own folder, after the v0.1.0 program's
# removal and before the C library is chosen (a glibc it removes isn't used).
cases=$((cases + 1))
call="$(grep -n -x 'old_libraries "$HERE"' "$LAUNCHER" | cut -d: -f1)"
bin="$(grep -n -x 'if \[ ! -f "$BIN" \]; then' "$LAUNCHER" | cut -d: -f1)"
glibc="$(grep -n '^BUNDLED_LOADER=' "$LAUNCHER" | cut -d: -f1)"
printf 'where the launcher calls it\n  lines: call %s, lib/SpeedBreaker check %s, C library %s\n' "${call:--}" "${bin:--}" "${glibc:--}"
check "called once" [ "$(lines "$call")" = 1 ]
in_order() { [ -n "$1" ] && [ -n "$2" ] && [ -n "$3" ] && [ "$1" -lt "$2" ] && [ "$2" -lt "$3" ]; }
check "after the check, before the C library" in_order "$bin" "$call" "$glibc"

# 10. recomplauncher.json beside the launcher: RecompLauncher starts what it
# names, so it names the launcher (not lib/SpeedBreaker, which can't start on
# its own), and make_bundle.sh packs it.
cases=$((cases + 1))
echo "RecompLauncher's file"
RL="$(dirname "$LAUNCHER")/recomplauncher.json"
MAKE="$(dirname "$LAUNCHER")/../make_bundle.sh"
check "it's there" [ -f "$RL" ]
one="$(tr -d ' \n\r' < "$RL")"
check "format 1, starts $(basename "$LAUNCHER")" [ "$one" = "{\"\$schema\":\"https://recomplauncher.com/schema/recomplauncher.json\",\"format\":1,\"name\":\"SpeedBreaker\",\"start\":{\"program\":[\"$(basename "$LAUNCHER")\"]}}" ]
check "packed" [ "$(grep -c -x 'cp "$SCRIPTS/bundle/recomplauncher.json" "$STAGE/"' "$MAKE")" = 1 ]

echo
if [ $failures = 0 ]; then echo "all passed ($cases cases, bash $BASH_VERSION)"; else echo "$failures failure(s) in $cases cases (bash $BASH_VERSION)"; fi
[ $failures = 0 ]
