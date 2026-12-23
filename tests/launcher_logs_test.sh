#!/bin/bash
# The SteamOS launcher's log options (scripts/steamos/bundle/speedbreaker.sh:
# game_logs, run alone). Registered by tests/CMakeLists.txt, or:
#   bash tests/launcher_logs_test.sh scripts/steamos/bundle/speedbreaker.sh
# Each case: what the user set (Steam's launch options); then what reaches the
# game. The stick log (NFSMW_INPUT_LOG) is on unless the user set it; the
# renderer's [latency] line (NFSMW_LOG_LATENCY) is off unless the user set it,
# and nothing else in the launcher turns it on.
set -u
LAUNCHER=${1:?usage: launcher_logs_test.sh <speedbreaker.sh>}
[ -f "$LAUNCHER" ] || { echo "no $LAUNCHER"; exit 1; }
# The function, as the launcher has it (from "game_logs() {" to its "}").
FUNCS="$(awk '/^game_logs\(\) \{$/ { on = 1 } on { print } on && /^\}$/ { on = 0 }' "$LAUNCHER")"
case "$FUNCS" in *"game_logs() {"*) ;; *) echo "FAIL: game_logs not found in $LAUNCHER"; exit 1 ;; esac
grep -qx 'game_logs' "$LAUNCHER" || { echo "FAIL: $LAUNCHER never calls game_logs"; exit 1; }

failures=0
cases=0

# run <name> [VAR=value ...]: the function in a clean environment (no NFSMW_*
# variables but those given). Sets OUT (what it printed) and ENVS (the two
# variables as the game would get them).
run() {
    local name=$1; shift
    OUT="$(env -i PATH="$PATH" "$@" "$BASH" -c '
        say() { echo "[launcher] $*"; }
        eval "$1"
        game_logs
        echo "ENV NFSMW_INPUT_LOG=${NFSMW_INPUT_LOG-<unset>} NFSMW_LOG_LATENCY=${NFSMW_LOG_LATENCY-<unset>}"
    ' bash "$FUNCS" 2>&1)"
    ENVS="$(echo "$OUT" | sed -n 's/^ENV //p')"
    OUT="$(echo "$OUT" | grep -v '^ENV ')"
    cases=$((cases + 1))
    printf '%s\n  log: %s\n  env: %s\n' "$name" "${OUT:-(none)}" "$ENVS"
}
check() {  # check <description> <shell test...>
    local what=$1; shift
    if ! "$@"; then failures=$((failures + 1)); echo "  FAIL: $what"; fi
}

# 1. Nothing set: the stick log on, no [latency] line, nothing printed.
run "nothing set"
check "stick log on, no latency" [ "$ENVS" = "NFSMW_INPUT_LOG=1 NFSMW_LOG_LATENCY=<unset>" ]
check "no line" [ -z "$OUT" ]

# 2. The user's own values (Steam's launch options) are kept.
run "NFSMW_LOG_LATENCY=1 set" NFSMW_LOG_LATENCY=1
check "latency kept" [ "$ENVS" = "NFSMW_INPUT_LOG=1 NFSMW_LOG_LATENCY=1" ]
run "NFSMW_INPUT_LOG=1 set" NFSMW_INPUT_LOG=1
check "kept, no latency" [ "$ENVS" = "NFSMW_INPUT_LOG=1 NFSMW_LOG_LATENCY=<unset>" ]
run "NFSMW_INPUT_LOG=1 and NFSMW_LOG_LATENCY=1 set" NFSMW_INPUT_LOG=1 NFSMW_LOG_LATENCY=1
check "both kept" [ "$ENVS" = "NFSMW_INPUT_LOG=1 NFSMW_LOG_LATENCY=1" ]

# 3. No other line of the launcher sets NFSMW_LOG_LATENCY (comments aside).
cases=$((cases + 1))
others="$(grep -v '^[[:space:]]*#' "$LAUNCHER" | grep -n 'NFSMW_LOG_LATENCY')"
printf 'the rest of the launcher\n  lines naming NFSMW_LOG_LATENCY: %s\n' "${others:-(none)}"
check "nothing else sets it" [ -z "$others" ]

echo
if [ $failures = 0 ]; then echo "all passed ($cases cases)"; else echo "$failures failure(s) in $cases cases"; fi
[ $failures = 0 ]
