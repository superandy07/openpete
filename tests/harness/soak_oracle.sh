#!/usr/bin/env bash
# tests/harness/soak_oracle.sh - one random-input soak session compared
# record by record against DuckStation on the clock row.
#
# A session is (game, level, seed): the level's save fixture, which the
# title's load enters, and a soak movie with the title-load prefix
# (scripts/soak_random_input.py gen --prefix load). Spyro 2 and 3.
#
#   bless  1. The fixture: scripts/make_s2_progress_card.py or
#             scripts/make_s3_level_card.py, record level byte the level.
#          2. The recording: openpete free-running headless with --card1 a
#             scratch copy of the fixture, the soak movie,
#             OPENPETE_SOAK_MENU_EXIT as tests/harness/soak_random_input.sh
#             sets it, OPENPETE_GUEST_COVER and --bk2-record rec.bk2, ended
#             by OPENPETE_SOAK_STOP --span VBLs after the game's live
#             predicate first holds on the level (a session whose level word
#             differs there is refused, exit 2). The stop line gives the
#             loop anchor's entries since boot.
#          3. The recipe: games/<game>/oracle-soak.conf.in filled to
#             recipe.conf: FRAMES the anchor entries less 50, and the root
#             counter 2 recorder when the recording entered the game's
#             counter read (the template names it).
#          4. The capture: scripts/capture_psx_oracle_ds.sh on recipe.conf;
#             the card the reference booted must equal the fixture.
#   check  check_psx_oracle.sh on the stored recipe, clock row
#          (OPENPETE_ORACLE_CLOCK=1 OPENPETE_ORACLE_GTE_STRICT=1), with
#          OPENPETE_GUEST_COVER and OPENPETE_SOAK_LEVEL_ROWS, then
#          scripts/soak_oracle_row.py prints the verdict row: the level
#          byte, the records resident in the level (level word equal and
#          the game's load stage resident; the pass criterion counts 1000),
#          the live records among them, the first hard divergence, the card
#          comparison, the capture's lead passes, the clock row's counters,
#          the off-centre stick rows and the functions entered outside the
#          attract-demo union. The row script states the pass criterion.
#          The attract union is a cover file of openpete's free run of the
#          attract demo over the 20k golden's VBL span, made once per game
#          at <root>/attract.cov.
#
# Usage: tests/harness/soak_oracle.sh bless|check --game G --level NAME
#            [--seed N] [--span VBLS]
#        tests/harness/soak_oracle.sh bless|check --game G --all
#   --level: a name or number of the --skip-to-level table.
#   --seed (default 0), --span (default 2500).
#   --all: every session of games/<game>/soak-sessions.txt (rows `level seed
#   span`, `#` comments), one run each; the exit is the worst of the rows'
#   (1, then 2, 3, 64, 0).
# Env: OPENPETE_BIN (default build/linux-release/openpete),
#   OPENPETE_DS_DIR (DuckStation checkout, default third_party/duckstation),
#   OPENPETE_SOAK_ORACLE_DIR (default tests/golden/<game>/soak): the session
#   is <dir>/<level>-s<seed>/, generated, never committed.
# Exit: 0 PASS (bless: blessed); 2 divergence or a refused session (bless:
#   the recording left for another level, or the reference booted another
#   card); 3 VACUOUS; 64 SKIP (binary, disc, DuckStation or a blessed
#   session missing); 1 a step failed.
set -uo pipefail
export OPENPETE_VIBRATION=0
cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/sandbox.sh
source scripts/lib/sandbox.sh

MODE="${1:-}"; shift || true
GAME=""; LEVEL_ARG=""; SEED=0; SPAN=2500; ALL=0
while [[ $# -gt 0 ]]; do
    case "$1" in
        --game) GAME="$2"; shift 2 ;;
        --level) LEVEL_ARG="$2"; shift 2 ;;
        --seed) SEED="$2"; shift 2 ;;
        --span) SPAN="$2"; shift 2 ;;
        --all) ALL=1; shift ;;
        -h|--help) sed -n '2,/^set -uo/s/^# \{0,1\}//p' "$0" | sed '$d'; exit 0 ;;
        *) echo "[soak-oracle] unknown argument: $1" >&2; exit 64 ;;
    esac
done
[[ "$MODE" == bless || "$MODE" == check ]] || { echo "[soak-oracle] usage: bless|check --game G --level NAME" >&2; exit 64; }
case "$GAME" in
    spyro-2) DISC=games/spyro-2/spyro-2/build/SCUS-94425.cue; LEVEL_WORD=0x80066F90
             ATTRACT_VBLS=52283 ;;
    spyro-3) DISC=games/spyro-3/spyro-3/build/SCUS-94467.cue; LEVEL_WORD=0x8006C5BC
             ATTRACT_VBLS=48712 ;;
    *) echo "[soak-oracle] --game spyro-2|spyro-3" >&2; exit 64 ;;
esac
if [[ $ALL -eq 1 ]]; then
    LIST="games/$GAME/soak-sessions.txt"
    [[ -f "$LIST" ]] || { echo "[soak-oracle] no session list $LIST" >&2; exit 64; }
    worst=0; n=0
    while read -r lv sd sp _; do
        [[ -z "$lv" || "$lv" == \#* ]] && continue
        n=$((n + 1))
        "$0" "$MODE" --game "$GAME" --level "$lv" --seed "$sd" --span "$sp"
        rc=$?
        echo "[soak-oracle] $GAME $lv s$sd: $MODE rc=$rc"
        for c in 1 2 3 64; do
            [[ $rc -eq $c || $worst -eq $c ]] && { worst=$c; break; }
        done
    done < "$LIST"
    [[ $n -gt 0 ]] || { echo "[soak-oracle] $LIST names no session" >&2; exit 64; }
    exit "$worst"
fi
[[ -n "$LEVEL_ARG" ]] || { echo "[soak-oracle] --level or --all required" >&2; exit 64; }
BIN="${OPENPETE_BIN:-build/linux-release/openpete}"
DS_DIR="${OPENPETE_DS_DIR:-third_party/duckstation}"
ROOT="${OPENPETE_SOAK_ORACLE_DIR:-tests/golden/$GAME/soak}"
[[ -x "$BIN" ]] || { echo "[soak-oracle] SKIP: binary missing: $BIN" >&2; exit 64; }
[[ -f "$DISC" ]] || { echo "[soak-oracle] SKIP: disc missing: $DISC" >&2; exit 64; }

read -r LEVEL_NAME LEVEL < <(python3 - "$BIN" "$GAME" "$LEVEL_ARG" <<'EOF'
import sys
sys.path.insert(0, "scripts/lib")
import level_table
try:
    print(*level_table.resolve(level_table.levels(sys.argv[1], sys.argv[2]), sys.argv[3]))
except (KeyError, RuntimeError) as e:
    sys.exit(str(e))
EOF
) || { echo "[soak-oracle] unknown level $LEVEL_ARG" >&2; exit 64; }
D="$ROOT/$LEVEL_NAME-s$SEED"
TAG="$GAME $LEVEL_NAME($LEVEL) s$SEED"

# The attract-demo union: openpete's free run of the attract demo over the
# 20k golden's VBL span with OPENPETE_GUEST_COVER, made once per game.
ensure_attract() {
    local cov="$ROOT/attract.cov"
    [[ -s "$cov" ]] && return 0
    mkdir -p "$ROOT"
    rm -f "${cov:?}.tmp"
    echo "[soak-oracle] $GAME: attract-demo cover ($ATTRACT_VBLS VBLs) -> $cov"
    OPENPETE_SANDBOX="$(op_sandbox_run_root)" OPENPETE_GUEST_COVER="$cov.tmp" \
        timeout -k 10 900 "$BIN" --game "$GAME" --headless --no-config --disc "$DISC" --disc-cache 0 \
        --no-card --mute 1 --input-lock --vibration 0 --frame-limit "$ATTRACT_VBLS" \
        > "$ROOT/attract.log" 2>&1
    [[ -s "$cov.tmp" ]] || { echo "[soak-oracle] attract run wrote no cover; see $ROOT/attract.log" >&2; return 1; }
    mv "$cov.tmp" "$cov"
}

bless() {
    local t0=$SECONDS
    rm -rf "${D:?}"
    mkdir -p "$D"
    # 1. The fixture.
    local tool=scripts/make_s2_progress_card.py
    [[ "$GAME" == spyro-3 ]] && tool=scripts/make_s3_level_card.py
    python3 "$tool" --bin "$BIN" --level "$LEVEL" --out "$D/fixture.mcr" > "$D/fixture.txt" 2>&1 || {
        echo "[soak-oracle] $TAG: fixture failed; see $D/fixture.txt" >&2; return 1; }
    # 2. The recording.
    local start vbls
    start="$(python3 -c 'import sys; sys.path.insert(0, "scripts"); import soak_random_input as s; print(s.LOAD_START[sys.argv[1]])' "$GAME")"
    vbls=$((start + SPAN + 1200))
    python3 scripts/soak_random_input.py gen --game "$GAME" --level "$LEVEL_NAME" --seed "$SEED" \
        --vbls "$vbls" --prefix load --out "$D/soak.bk2" > "$D/gen.txt" || {
        echo "[soak-oracle] $TAG: movie generation failed" >&2; return 1; }
    cp "$D/fixture.mcr" "$D/rec-card1.mcr"
    local menu rc
    menu="$(python3 scripts/soak_random_input.py menu-exit --game "$GAME")"
    OPENPETE_SANDBOX="$(op_sandbox_run_root)" OPENPETE_SOAK_MENU_EXIT="$menu" \
        OPENPETE_SOAK_STOP="${LEVEL_WORD#0x}:$LEVEL:$SPAN" OPENPETE_GUEST_COVER="$D/rec.cov" \
        timeout -k 10 900 "$BIN" --game "$GAME" --headless --no-config --disc "$DISC" --disc-cache 0 \
        --mute 1 --input-lock --vibration 0 --card1 "$D/rec-card1.mcr" --no-card2 \
        --bk2 "$D/soak.bk2" --bk2-record "$D/rec.bk2" --frame-limit "$vbls" > "$D/rec.log" 2>&1
    rc=$?
    local live stop
    live="$(grep -o 'soak-stop: live .*' "$D/rec.log" | head -1)"
    stop="$(grep -o 'soak-stop: stop .*' "$D/rec.log" | head -1)"
    if grep -q 'soak-stop: REFUSED' "$D/rec.log"; then
        echo "[soak-oracle] $TAG: recording $(grep -o 'soak-stop: REFUSED.*' "$D/rec.log")" >&2
        return 2
    fi
    [[ $rc -eq 0 && -n "$stop" && -s "$D/rec.bk2" ]] || {
        echo "[soak-oracle] $TAG: recording (rc=$rc) did not reach its stop; see $D/rec.log" >&2; return 1; }
    # The recorder's sidecar holds the recording's launch flags (its scratch
    # card, its frame limit); the replay takes the recipe's.
    printf '# soak_oracle.sh: the recipe supplies the replay flags\n--no-card2\n' > "$D/rec.bk2.args"
    local anchors frames rcnt2="" reader saved=no
    anchors="$(sed -n 's/.* anchor_ticks=\([0-9]*\).*/\1/p' <<<"$stop")"
    frames=$((anchors - 50))
    # The game's root counter 2 read: the lhu at the reader's second word.
    reader=0x8001C2D8; [[ "$GAME" == spyro-3 ]] && reader=0x8004F6A0
    if python3 - "$D/rec.cov" "$reader" <<'PYEOF'
import sys
sys.path.insert(0, "scripts")
import guest_cover
sys.exit(0 if any(a == int(sys.argv[2], 16) for _, a, _ in guest_cover.read_run(sys.argv[1])[1]) else 1)
PYEOF
    then
        rcnt2="--rcnt2-pc $(printf '0x%08X' $((reader + 4)))"
    fi
    cmp -s "$D/rec-card1.mcr" "$D/fixture.mcr" || saved=yes
    echo "[soak-oracle] $TAG: recorded: $live; $stop; card written: $saved; root counter 2 read: ${rcnt2:-none}"
    # 3. The recipe.
    sed -e "s|@LEVEL@|$LEVEL|" -e "s|@FRAMES@|$frames|" -e "s|@RCNT2@|$rcnt2|" \
        "games/$GAME/oracle-soak.conf.in" > "$D/recipe.conf"
    # 4. The capture.
    local t1=$SECONDS
    OPENPETE_DS_DIR="$DS_DIR" scripts/capture_psx_oracle_ds.sh --game "$GAME" --recipe "$D/recipe.conf" \
        > "$D/capture.log" 2>&1
    rc=$?
    grep -E '^\[capture-ds\] (bk2|FAIL|recorded [0-9]+ root)' "$D/capture.log" | sed "s/^\[capture-ds\]/[soak-oracle] $TAG: reference:/"
    [[ $rc -eq 0 && -s "$D/trace.bin" ]] || {
        echo "[soak-oracle] $TAG: capture failed (rc=$rc); see $D/capture.log" >&2; return 1; }
    cmp -s "$D/trace.bin.card1.mcd" "$D/fixture.mcr" || {
        echo "[soak-oracle] $TAG: the card the reference booted differs from the fixture" >&2; return 2; }
    printf 'GAME=%s\nLEVEL_NAME=%s\nLEVEL=%s\nSEED=%s\nSPAN=%s\nFRAMES=%s\n' \
        "$GAME" "$LEVEL_NAME" "$LEVEL" "$SEED" "$SPAN" "$frames" > "$D/session.env"
    echo "[soak-oracle] $TAG: blessed $D ($frames records; recording $((t1 - t0)) s, capture $((SECONDS - t1)) s)"
}

check() {
    local t0=$SECONDS
    [[ -f "$D/session.env" && -f "$D/recipe.conf" && -s "$D/trace.bin" ]] || {
        echo "[soak-oracle] SKIP: $TAG is not blessed ($D)" >&2; return 64; }
    # shellcheck disable=SC1091
    source "$D/session.env"
    ensure_attract || return 1
    local C="$D/check"
    rm -rf "${C:?}"
    mkdir -p "$C"
    env -u OPENPETE_SOAK_MENU_EXIT -u OPENPETE_SOAK_STOP OPENPETE_ORACLE_CLOCK=1 OPENPETE_ORACLE_GTE_STRICT=1 \
        OPENPETE_ORACLE_LOG="$C/verify.log" OPENPETE_GUEST_COVER="$C/check.cov" \
        OPENPETE_SOAK_LEVEL_ROWS="${LEVEL_WORD#0x}:$C/level.rows" OPENPETE_BIN="$BIN" \
        tests/harness/check_psx_oracle.sh --game "$GAME" --recipe "$D/recipe.conf" > "$C/check.out" 2>&1
    local rc=$?
    [[ $rc -eq 64 ]] && { tail -3 "$C/check.out" >&2; echo "[soak-oracle] SKIP: the verify run skipped" >&2; return 64; }
    python3 scripts/soak_oracle_row.py --game "$GAME" --dir "$D" --level-name "$LEVEL_NAME" --level "$LEVEL" \
        --seed "$SEED" --frames "$FRAMES" --attract "$ROOT/attract.cov" | tee "$C/row.txt"
    rc=${PIPESTATUS[0]}
    echo "[soak-oracle] $TAG: check $((SECONDS - t0)) s (check_psx_oracle.sh $C/check.out)"
    return "$rc"
}

"$MODE"
