#!/bin/bash
# The SteamOS launcher's part of an update (scripts/steamos/bundle/
# speedbreaker.sh: update_at_start and what it calls, run alone), on
# made-up bundle folders. Registered by tests/CMakeLists.txt, or:
#   bash tests/launcher_swap_test.sh scripts/steamos/bundle/speedbreaker.sh
# An update, going back, and a version that doesn't start are each carried
# out once in one go, and then again and again with the power cut after the
# first change on disk, the second, the third ...: each time there must be a
# launcher to start, and the next run must end with exactly the same folder,
# the player's own files untouched. Then what can come between: a file that
# can't be moved half way through, a version the player unpacked over the
# folder by hand, two starts at once, a game that runs, commands that show no
# picture. Runs under bash 3.2 (macOS's /bin/bash) and later, with set -u.
set -u
LAUNCHER=${1:?usage: launcher_swap_test.sh <speedbreaker.sh>}
[ -f "$LAUNCHER" ] || { echo "no $LAUNCHER"; exit 1; }
FUNCS="$(awk '/^(swap_entry|finish_swap|check_trial|tidy_update|hold_update|update_at_start|old_libraries)\(\) \{$/ { on = 1 } on { print } on && /^\}$/ { on = 0 }' "$LAUNCHER")"
FUNCS="$FUNCS
$(/usr/bin/env grep '^let_update_go() {.*}$' "$LAUNCHER")"
for f in swap_entry finish_swap check_trial tidy_update hold_update let_update_go update_at_start old_libraries; do
    case "$FUNCS" in *"$f() {"*) ;; *) echo "FAIL: $f not found in $LAUNCHER"; exit 1 ;; esac
done

T="$(mktemp -d "${TMPDIR:-/tmp}/launcher_swap_test.XXXXXX")" || exit 1
trap 'chmod -R u+w "$T" 2>/dev/null; rm -rf "$T"' EXIT
# macOS has no flock: the same thing in Perl (flock [-n | -w <s>] <fd>).
if ! command -v flock > /dev/null 2>&1 && command -v perl > /dev/null 2>&1; then
    mkdir -p "$T/bin"
    cat > "$T/bin/flock" << 'EOF'
#!/usr/bin/env perl
my $wait = 0;
if ($ARGV[0] eq "-n") { shift } elsif ($ARGV[0] eq "-w") { shift; $wait = shift }
open(my $f, "<&=", $ARGV[0]) or exit 66;
for (my $i = 0; ; $i++) { exit 0 if flock($f, 2 | 4); exit 1 if $i >= $wait * 50; select(undef, undef, undef, 0.02) }
EOF
    chmod +x "$T/bin/flock"
    PATH="$T/bin:$PATH"
fi
failures=0
cases=0
fail() { failures=$((failures + 1)); echo "FAIL $*"; }

# put <file> <text>
put() { mkdir -p "$(dirname "$1")"; echo "$2" > "$1"; }

# An installed v1, with the player's things, and v2 waiting. v2 has a file v1
# doesn't (new.txt) and not one that v1 has (old.json), nor the library
# lib/b.so; its lib/ has a new one.
make() {
    local d=$1 f
    for f in speedbreaker.sh README.md VERSION SHA256SUMS old.json lib/SpeedBreaker lib/a.so lib/b.so licenses/x.txt; do put "$d/$f" "v1 $f"; done
    put "$d/VERSION" "SpeedBreaker v1 (abc1234, built 2027-01-01), SteamOS x86_64"
    put "$d/data/save/NAME" "the player's save"
    put "$d/cache/c" "the player's cache"
    put "$d/portable.txt" "the player's"
    put "$d/My game.iso" "the player's image"
    put "$d/last-run.log" "a log"
    for f in speedbreaker.sh README.md VERSION SHA256SUMS new.txt lib/SpeedBreaker lib/a.so lib/c.so licenses/x.txt; do put "$d/.update/incoming/$f" "v2 $f"; done
    put "$d/.update/incoming/VERSION" "SpeedBreaker: Carbon v2 (def5678, built 2027-01-02), SteamOS x86_64"
    put "$d/.update/ready" "v2"
    # As runtime/update/swap.cpp writes them (tests/update_swap_test.cpp has the same text).
    printf '%s\n' "speedbreaker-swap 1" "from v1" "to v2" keep "dir lib" "dir licenses" "file README.md" "file SHA256SUMS" "file VERSION" \
        "file new.txt" "gone old.json" "file speedbreaker.sh" end > "$d/.update/swap"
    printf '%s\n' "speedbreaker-swap 1" "from v2" "to v1" drop "dir lib" "dir licenses" "file README.md" "file SHA256SUMS" "file VERSION" \
        "file old.json" "gone new.txt" "file speedbreaker.sh" end > "$d/.update/back.new"
}

# What is in a folder: every path, and every file's text.
state() { (cd "$1" && find . -type d | sort && find . -type f | sort | while IFS= read -r f; do echo "$f: $(cat "$f")"; done); }

# The same without .update.
outside() { (cd "$1" && find . -path ./.update -prune -o -type f -print | sort | while IFS= read -r f; do echo "$f: $(cat "$f")"; done); }

# run <folder> <cut> <function>...: the functions in turn (a later one only
# if the one before returned 0; "name:word" gives it a second argument),
# stopped after <cut> changes on disk (0: never). Each command that changes
# something counts. Exit 99: cut off. What it says: $T/$OUT.
OUT=out
run() {
    local d=$1 cut=$2; shift 2
    (
        changes=0
        count() { changes=$((changes + 1)); [ "$changes" = "$cut" ] && exit 99; return 0; }
        mv() { command mv "$@" || return; count; }
        rm() { command rm "$@" || return; count; }
        ln() { command ln "$@" || return; count; }
        cp() { command cp "$@" || return; count; }
        mkdir() { command mkdir "$@" || return; count; }
        sync() { :; }
        say() { echo "$*"; }
        eval "$FUNCS"
        for f in "$@"; do
            case "$f" in *:*) "${f%%:*}" "$d" "${f#*:}" ;; *) "$f" "$d" ;; esac
            rc=$?; [ "$rc" = 0 ] || exit "$rc"
        done
        exit 0
    ) > "$T/$OUT" 2>&1
}

# every_cut <name> <folder as it starts> <function>...: in one go (the folder
# is left at $T/<name>-whole), then with every cut.
every_cut() {
    local name=$1 from=$2 whole="$T/$1-whole" d="$T/cut" n=0 rc want got; shift 2
    command cp -Rp "$from" "$whole"
    run "$whole" 0 "$@"; rc=$?
    [ "$rc" = 0 ] || { fail "$name: exit $rc: $(cat "$T/out")"; return; }
    want="$(state "$whole")"
    while [ "$n" -lt 60 ]; do
        n=$((n + 1))
        command rm -rf "$d"
        command cp -Rp "$from" "$d"
        run "$d" "$n" "$@"; rc=$?
        [ "$rc" = 99 ] || break  # fewer changes than that
        cases=$((cases + 1))
        [ -f "$d/speedbreaker.sh" ] || fail "$name, cut after $n: nothing to start"
        # The next start, as the launcher does it.
        run "$d" 0 finish_swap; rc=$?
        if [ "$rc" = 1 ]; then run "$d" 0 check_trial finish_swap; rc=$?; fi
        got="$(state "$d")"
        # (A cut before the plan's end leaves a start to count, or not.)
        if [ "$(echo "$got" | sed '/trial: /d')" != "$(echo "$want" | sed '/trial: /d')" ]; then
            fail "$name, cut after $n: another end (exit $rc: $(cat "$T/out"))"
            diff <(echo "$want") <(echo "$got") | head -12
        fi
    done
    [ "$rc" = 0 ] || fail "$name: the run with every step ended with $rc"
    [ "$n" -gt 5 ] || fail "$name: only $n changes counted"
    echo "$name: $((n - 1)) cuts"
}

# --- An update ---
make "$T/one"
every_cut update "$T/one" finish_swap
w="$T/update-whole"
for f in speedbreaker.sh README.md new.txt lib/SpeedBreaker lib/c.so licenses/x.txt; do
    [ "$(cat "$w/$f" 2>/dev/null)" = "v2 $f" ] || fail "update: $f isn't v2's"
done
[ ! -e "$w/old.json" ] && [ ! -e "$w/lib/b.so" ] || fail "update: files v2 doesn't have are still there"
[ "$(cat "$w/data/save/NAME" "$w/cache/c" "$w/portable.txt" "$w/My game.iso" "$w/last-run.log")" = "the player's save
the player's cache
the player's
the player's image
a log" ] || fail "update: the player's files changed"
for f in speedbreaker.sh old.json lib/b.so; do [ "$(cat "$w/.update/previous/$f" 2>/dev/null)" = "v1 $f" ] || fail "update: $f isn't kept"; done
[ "$(ls -A "$w/.update" | tr '\n' ' ')" = "back previous trial " ] || fail "update: left over: $(ls -A "$w/.update" | tr '\n' ' ')"

# --- The new version never shows its picture: two starts, then back ---
command cp -Rp "$w" "$T/two"
for n in 1 2; do
    run "$T/two" 0 check_trial; [ $? = 1 ] || fail "start $n: went back already"
    [ "$(cat "$T/two/.update/trial")" = "$n" ] || fail "start $n isn't counted"
done
every_cut rollback "$T/two" check_trial finish_swap
b="$T/rollback-whole"
[ "$(cat "$b/.update/rolledback" 2>/dev/null)" = v2 ] || fail "rollback: the game isn't told"
[ "$(ls -A "$b/.update")" = rolledback ] || fail "rollback: left over: $(ls -A "$b/.update" | tr '\n' ' ')"
command rm -f "$b/.update/rolledback"
make "$T/was"; command rm -rf "$T/was/.update"; command rm -rf "$b/.update"
[ "$(state "$b")" = "$(state "$T/was")" ] || { fail "rollback: not the folder from before"; diff <(state "$T/was") <(state "$b") | head; }

# --- The whole of it, as the launcher calls it ---
make "$T/all"
run "$T/all" 0 update_at_start; [ $? = 0 ] || fail "all: the update isn't put in place"
[ "$(state "$T/all" | sed '/trial: /d')" = "$(state "$w" | sed '/trial: /d')" ] || fail "all: another end"
for n in 1 2; do run "$T/all" 0 update_at_start; [ $? = 1 ] || fail "all: start $n went back already"; done
# Commands show no picture: they don't count, and never bring the old one back.
for c in --where --install --find-images --verify; do
    run "$T/all" 0 "update_at_start:$c"; [ $? != 0 ] || fail "all: $c went back"
done
[ "$(cat "$T/all/.update/trial")" = 2 ] || fail "all: a command was counted"
command cp -Rp "$T/all" "$T/hand"
run "$T/all" 0 update_at_start:--after-update; [ $? = 0 ] || fail "all: the third start doesn't go back"
[ "$(cat "$T/all/lib/SpeedBreaker")" = "v1 lib/SpeedBreaker" ] || fail "all: not the version before"

# --- Another version unpacked over the folder by hand ---
by_hand() { for f in speedbreaker.sh README.md SHA256SUMS lib/SpeedBreaker lib/a.so; do put "$1/$f" "v3 $f"; done; put "$1/VERSION" "SpeedBreaker v3 (aaa1111, built 2027-01-03), SteamOS x86_64"; }
by_hand "$T/hand"
for n in 1 2 3 4; do run "$T/hand" 0 update_at_start; [ $? = 1 ] || fail "by hand, on trial: start $n changed the version"; done
[ "$(cat "$T/hand/lib/SpeedBreaker")" = "v3 lib/SpeedBreaker" ] && [ ! -e "$T/hand/.update/trial" ] || fail "by hand, on trial: the player's version is gone"
make "$T/hand2"
run "$T/hand2" 4 finish_swap; [ $? = 99 ] || fail "by hand, half way: not cut"
by_hand "$T/hand2"
before="$(outside "$T/hand2")"
run "$T/hand2" 0 update_at_start; [ $? = 1 ] || fail "by hand, half way: changed the version"
[ "$(outside "$T/hand2")" = "$before" ] || fail "by hand, half way: the folder changed"
[ -z "$(ls -A "$T/hand2/.update")" ] || fail "by hand, half way: left over: $(ls -A "$T/hand2/.update" | tr '\n' ' ')"
cases=$((cases + 10))

# --- Two starts at once, and one beside a running game ---
if command -v flock > /dev/null 2>&1; then
    for n in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15; do
        d="$T/race"; command rm -rf "$d"; make "$d"
        (OUT=out1; run "$d" 0 update_at_start; echo $? > "$T/rc1") &
        (OUT=out2; run "$d" 0 update_at_start; echo $? > "$T/rc2") &
        wait
        [ "$(state "$d" | sed '/trial: /d')" = "$(state "$w" | sed '/trial: /d')" ] || { fail "two starts ($n): another end (exit $(cat "$T/rc1") and $(cat "$T/rc2"))"; cat "$T/out1" "$T/out2"; }
        cases=$((cases + 1))
    done
    make "$T/twice"; run "$T/twice" 0 finish_swap
    before="$(state "$T/twice")"
    ( { exec 9< "$T/twice/.update"; } && flock -n 9 && sleep 2 ) &
    sleep 0.5
    run "$T/twice" 0 update_at_start; [ $? = 1 ] || fail "twice: the running copy isn't seen"
    [ "$(state "$T/twice")" = "$before" ] || fail "twice: a start beside a running game was counted"
    wait
    run "$T/twice" 0 update_at_start; [ $? = 1 ] && [ "$(cat "$T/twice/.update/trial")" = 1 ] || fail "twice: still held after its end"
else
    echo "no flock and no perl here: two starts at once not tried"
fi

# --- Plans that aren't followed, and a swap that can't be done ---
refused() {  # refused <what> <sed script for the plan>
    local d="$T/refused" before
    command rm -rf "$d"; make "$d"
    sed "$2" "$d/.update/swap" > "$d/plan"; command mv "$d/plan" "$d/.update/swap"
    before="$(state "$d")"
    run "$d" 0 finish_swap; [ $? = 2 ] || fail "refused: $1: not refused"
    [ "$(state "$d")" = "$before" ] || fail "refused: $1: something changed"
    cases=$((cases + 1))
}
refused "another format" '1s/1$/2/'
refused "cut short" '$d'
for own in data cache game save saves portable.txt; do refused "the player's $own" "s/^dir lib\$/dir $own/"; done
refused "a path" 's/^dir lib$/dir lib\/cxx/'
refused "a way out" 's/^dir lib$/dir ../'
refused "a hidden name" 's/^dir lib$/dir .update/'
refused "an unknown step" 's/^dir lib$/link lib/'
refused "no version" '3d'

d="$T/stuck"; make "$d"
chmod 555 "$d/.update/incoming"  # lib/ can't leave it
if [ "$(id -u)" != 0 ]; then
    run "$d" 0 finish_swap; [ $? = 2 ] || fail "stuck: not reported"
    [ "$(cat "$d/lib/SpeedBreaker" 2>/dev/null)" = "v1 lib/SpeedBreaker" ] && [ "$(cat "$d/speedbreaker.sh")" = "v1 speedbreaker.sh" ] || fail "stuck: the old version can't start"
    chmod 755 "$d/.update/incoming"
    run "$d" 0 finish_swap; [ $? = 0 ] || fail "stuck: the next start doesn't finish it"
    [ "$(state "$d")" = "$(state "$T/update-whole")" ] || fail "stuck: another end"
fi
# ... and one that stops half way: lib/ is the new one's by then, licenses/
# can't leave. The libraries the old SHA256SUMS doesn't know stay, and so does
# what still waits; the next start finishes it.
d="$T/half"; make "$d"
if [ "$(id -u)" != 0 ]; then
    hash=0123456789012345678901234567890123456789012345678901234567890123
    printf "$hash  %s\n" speedbreaker.sh lib/SpeedBreaker lib/a.so > "$d/SHA256SUMS"
    command cp -Rp "$d" "$T/half-want"; run "$T/half-want" 0 finish_swap
    chmod 555 "$d/licenses"
    run "$d" 0 update_at_start; [ $? = 2 ] || fail "half way: not reported"
    [ "$(cat "$d/lib/SpeedBreaker")" = "v2 lib/SpeedBreaker" ] && [ -f "$d/.update/swap" ] && [ "$(cat "$d/licenses/x.txt")" = "v1 licenses/x.txt" ] || fail "half way: not where it should be"
    run "$d" 0 old_libraries; [ -f "$d/lib/c.so" ] || fail "half way: the new version's library was removed: $(cat "$T/out")"
    chmod 755 "$d/licenses"
    run "$d" 0 update_at_start; [ $? = 0 ] || fail "half way: the next start doesn't finish it"
    [ "$(state "$d")" = "$(state "$T/half-want")" ] || fail "half way: another end"
fi
run "$T/was" 0 finish_swap; [ $? = 1 ] || fail "no update: something happened"

echo "$cases cuts and plans, $failures failures"
[ "$failures" = 0 ]
