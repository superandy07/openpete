#!/usr/bin/env bash
# soak_random_input.sh - seeded random-input soak over a game's levels.
#
# One headless session per (level, seed). scripts/soak_random_input.py gen
# writes the session's movie and .bk2.args (--skip-to-level LEVEL); the
# session replays it with OPENPETE_STATE_WATCH over the game-state, level
# and attract-demo words, the player position and the pad state the game
# decoded (soak_random_input.py watch), and soak_random_input.py classify
# sorts the run: clean, setup (exit 64 or 66: the launch or the sandbox
# refused it before the game ran), hang (watchdog exit 2, or the wall-clock limit),
# crash (crash banner or signal exit), dispatch (a "stub miss" line: a call
# the recompiled image does not cover), stuck (player position and level
# unchanged over the last SOAK_STUCK_VBLS VBLs), vacuous (the game saw no
# pad edge or no player position).
#
#   tests/harness/soak_random_input.sh --game=G [--levels=a,b|all] [--seeds=0-3]
#       [--vbls=N] [--out=DIR] [--inject=idle|pause] [--menu-exit=1|0]
#       [--build-dir=DIR]
#
# --menu-exit=1 (the default) sets OPENPETE_SOAK_MENU_EXIT to the value
# soak_random_input.py menu-exit prints: a menu or game-over screen that
# outlasts the engine's bound gets its close press merged into the movie's
# input, so an exit press the open-loop movie timed wrong does not hold the
# screen for the rest of the run. 0 is the open-loop run. Every session
# also writes OPENPETE_GUEST_COVER to its row's cover.cov; result.json
# carries its key and address counts, and $OUT/cover-report.txt is the
# union over the rows (scripts/guest_cover.py report).
#
# --vbls is the movie length and the session's --frame-limit (VBLs; the
# per-game default is the level's arrival plus about 2 minutes of play). Each session also runs under timeout(1) at SOAK_WALL
# seconds (default 900): a session the watchdog misses still ends.
# At most SOAK_JOBS (default 2) game processes run at once; each game PID
# is appended to $OUT/pids while it runs.
#
# Per row, $OUT/rows/<game>-<level>-s<seed>/ holds result.json; a non-clean
# row keeps movie.bk2, movie.bk2.args, log-tail.txt (the last 200 lines and
# every watchdog, crash and dispatch line) and the hang-trace.bin /
# hang-ram.bin the watchdog wrote. A clean row keeps result.json and
# log.txt.gz (the movie regenerates from the seed); SOAK_KEEP_ALL=1 keeps
# every row's movie and log.txt.
# $OUT/summary.tsv has one line per row. Every row directory is removed
# before its session runs. Exit 0 when every row is clean, 1 when any row
# is not, 64 on a usage error or a missing binary or disc.
set -uo pipefail
cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh
export OPENPETE_VIBRATION=0

GAME=""; LEVELS="all"; SEEDS="0-3"; VBLS=""; OUT=""; INJECT=""; MENU_EXIT=1
BUILD="build/linux-release"
for a in "$@"; do
    case "$a" in
        --game=*)      GAME="${a#--game=}";;
        --levels=*)    LEVELS="${a#--levels=}";;
        --seeds=*)     SEEDS="${a#--seeds=}";;
        --vbls=*)      VBLS="${a#--vbls=}";;
        --out=*)       OUT="${a#--out=}";;
        --inject=*)    INJECT="${a#--inject=}";;
        --menu-exit=*) MENU_EXIT="${a#--menu-exit=}";;
        --build-dir=*) BUILD="${a#--build-dir=}";;
        *) echo "soak_random_input: unknown argument $a" >&2; exit 64;;
    esac
done
[[ -n "$GAME" ]] || { echo "soak_random_input: --game=G required" >&2; exit 64; }
OUT="${OUT:-$BUILD/soak/$GAME}"
# Default length: the VBL the warp's level arrives at under --skip-to-level
# (about 350 on Spyro 1, 700 on Spyro 2, 1300 on Spyro 3) plus 7200 VBLs of
# play, about 2 minutes at 59.826 VBL/s.
declare -A DEFAULT_VBLS=([spyro-1]=7600 [spyro-2]=7900 [spyro-3]=8500)
VBLS="${VBLS:-${DEFAULT_VBLS[$GAME]:-8500}}"
JOBS="${SOAK_JOBS:-2}"
WALL="${SOAK_WALL:-900}"
STUCK="${SOAK_STUCK_VBLS:-1800}"
TOOL="scripts/soak_random_input.py"

PG_BUILD_DIR="$BUILD" pg_resolve "$GAME" >/dev/null || exit 64
if [[ ! -x "$PG_BIN" || ! -f "$PG_DISC" ]]; then
    echo "soak_random_input: SKIP ($PG_BIN or $PG_DISC missing)"; exit 64
fi
WATCH="$(python3 "$TOOL" watch --game "$GAME")" || exit 64
MENU_ENV=()
if [[ "$MENU_EXIT" == 1 ]]; then
    MENU_VALUE="$(python3 "$TOOL" menu-exit --game "$GAME")" || exit 64
    MENU_ENV=("OPENPETE_SOAK_MENU_EXIT=$MENU_VALUE")
fi

if [[ "$LEVELS" == all ]]; then
    # The level table: the listing an unknown --skip-to-level name prints.
    mapfile -t LEVEL_LIST < <("$PG_BIN" --headless --no-config --disc "$PG_DISC" \
        "${PG_RUN_ARGS[@]}" --skip-to-level soak_list --frame-limit 1 2>&1 |
        sed -nE 's/^ +([a-z0-9_]+) +\([0-9]+\)$/\1/p')
else
    IFS=',' read -ra LEVEL_LIST <<<"$LEVELS"
fi
(( ${#LEVEL_LIST[@]} > 0 )) || { echo "soak_random_input: no levels" >&2; exit 64; }
if [[ "$SEEDS" == *-* ]]; then SEED_LIST=($(seq "${SEEDS%-*}" "${SEEDS#*-}"))
else IFS=',' read -ra SEED_LIST <<<"$SEEDS"; fi

mkdir -p "$OUT/rows"
rm -f "${OUT:?}/summary.tsv" "${OUT:?}/pids"

# run LEVEL SEED: one session; its row directory holds the verdict.
run() {
    local level="$1" seed="$2" d="$OUT/rows/$GAME-$1-s$2"
    rm -rf "${d:?}"
    mkdir -p "$d"
    local -a gen=(--game "$GAME" --level "$level" --seed "$seed" --vbls "$VBLS" --out "$d/movie.bk2")
    [[ -n "$INJECT" ]] && gen+=(--inject "$INJECT")
    python3 "$TOOL" gen "${gen[@]}" >"$d/gen.txt" || { echo '{"class":"error","reason":"gen failed"}' >"$d/result.json"; return; }
    local root
    root="$(op_sandbox_run_root)" || return
    op_sandbox_xdg "$root" || return
    local t0=$SECONDS
    env OPENPETE_VIBRATION=0 "OPENPETE_SANDBOX=$root" "OPENPETE_CARD_DIR=$root/cards" \
        "${OP_SANDBOX_XDG_ENV[@]}" "OPENPETE_STATE_WATCH=$WATCH" "${MENU_ENV[@]}" \
        "OPENPETE_GUEST_COVER=$d/cover.cov" \
        "OPENPETE_HANG_TRACE=$d/hang-trace.bin" "OPENPETE_HANG_RAM=$d/hang-ram.bin" \
        timeout -k 10 "$WALL" "$PG_BIN" --headless --no-config --disc "$PG_DISC" \
        --disc-cache 0 "${PG_RUN_ARGS[@]}" --no-card --mute 1 --input-lock --vibration 0 \
        --bk2 "$d/movie.bk2" --frame-limit "$VBLS" >"$d/log.txt" 2>&1 &
    local pid=$!
    echo "$pid $GAME $level $seed" >>"$OUT/pids"
    wait "$pid"
    local rc=$?
    rm -rf "${root:?}"
    python3 "$TOOL" classify --game "$GAME" --log "$d/log.txt" --rc "$rc" \
        --stuck-vbls "$STUCK" --vbls "$VBLS" --cover "$d/cover.cov" >"$d/result.json"
    local cls
    cls="$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["class"])' "$d/result.json")"
    printf '%s\t%s\t%s\t%s\t%ds\t%s\n' "$GAME" "$level" "$seed" "$cls" "$((SECONDS - t0))" \
        "$(cat "$d/result.json")" >>"$OUT/summary.tsv"
    if [[ "$cls" == clean && -z "${SOAK_KEEP_ALL:-}" ]]; then
        gzip -f "$d/log.txt"
        rm -f "${d:?}/movie.bk2" "${d:?}/movie.bk2.args" "${d:?}/gen.txt"
    else
        { tail -n 200 "$d/log.txt"; echo "--- event lines"
          grep -E 'hang detected|watchdog|=== openpete crash|stub miss|reached no device' "$d/log.txt" | head -50; } >"$d/log-tail.txt"
        [[ -z "${SOAK_KEEP_ALL:-}" ]] && rm -f "${d:?}/log.txt"
    fi
}

running=0
for level in "${LEVEL_LIST[@]}"; do
    for seed in "${SEED_LIST[@]}"; do
        run "$level" "$seed" &
        running=$((running + 1))
        if (( running >= JOBS )); then wait -n; running=$((running - 1)); fi
    done
done
wait

[[ -f "$OUT/summary.tsv" ]] || { echo "soak_random_input: FAIL (no rows ran)"; exit 1; }
rm -f "${OUT:?}/cover-report.txt"
python3 scripts/guest_cover.py report --game "$GAME" --runs-dir "$OUT/rows" \
    >"$OUT/cover-report.txt" 2>&1 || echo "soak_random_input: cover report failed (see $OUT/cover-report.txt)"
total=$(wc -l <"$OUT/summary.tsv")
bad=$(awk -F'\t' '$4 != "clean"' "$OUT/summary.tsv" | wc -l)
echo "soak_random_input: $GAME rows=$total non-clean=$bad summary=$OUT/summary.tsv"
awk -F'\t' '$4 != "clean" {print "  " $2 " s" $3 " " $4}' "$OUT/summary.tsv"
(( bad == 0 ))
