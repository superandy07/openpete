#!/usr/bin/env bash
# check_skip_progress.sh - menus that assume a player's progress, reached
# through --skip-to-level.
#
# A --skip-to-level run enters its target with no other level entered. Menus
# whose loops assume the progress any player holds on reaching the target
# (Spyro 2's guidebook cursor search, Spyro 3's Atlas page walk) spin or read
# out of range when that progress is absent. Each row of
# games/<slug>/corpus/skip-progress.manifest replays a movie from
# games/<slug>/bk2/ (its .bk2.args sidecar names the --skip-to-level target)
# that opens such a menu and presses into the loop.
#
# A row passes when its run exits 0, prints no hang watchdog line
# ("watchdog: hang detected") and no unmapped guest access ("reached no
# device"), and its log shows the movie's last scripted press delivered
# ("bk2: ... bk2_frame=<last> press=[...]"). A run that never reaches that
# press is VACUOUS, which fails the row.
#
# Manifest fields, pipe-separated: name | bk2 | frames | last
#   bk2     the movie under games/<slug>/bk2/
#   frames  --frame-limit of the run, in VBLs
#   last    the bk2 frame of the movie's last press
#
#   tests/harness/check_skip_progress.sh [--game SLUG] [--build-dir=DIR] [--filter=NAME]
#
# Outputs under <build-dir>/skip-progress/<slug>/, deleted before each run.
# Exit 0 PASS, 1 FAIL, VACUOUS or a missing corpus manifest, 64 SKIP (binary
# or disc missing). At most SKIP_PROGRESS_JOBS (default 2) game processes
# run at once.
set -uo pipefail
cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh

BUILD="build/linux-release"; FILTER=""
for a in "$@"; do
    case "$a" in
        --build-dir=*) BUILD="${a#--build-dir=}";;
        --filter=*)    FILTER="${a#--filter=}";;
    esac
done
GAME="$(pg_parse_game "$@")" || exit 64
PG_BUILD_DIR="$BUILD" pg_resolve "$GAME" || exit 64
MANIFEST="$(pg_corpus_manifest "$GAME" skip-progress.manifest)"
pg_manifest "$MANIFEST" pipe
OUT="${SKIP_PROGRESS_OUT:-$BUILD/skip-progress/$GAME}"
JOBS="${SKIP_PROGRESS_JOBS:-2}"
BK2_DIR="games/$GAME/bk2"

if [[ ! -x "$PG_BIN" || ! -f "$PG_DISC" ]]; then
    echo "check_skip_progress: SKIP ($PG_BIN or $PG_DISC missing)"; exit 64
fi

mkdir -p "$OUT"
rm -f "${OUT:?}"/*.log "${OUT:?}"/*.rc

NAMES=(); MOVIES=(); FRAMES=(); LAST=()
while IFS='|' read -r name movie frames last; do
    name="${name//[[:space:]]/}"
    [[ -z "$name" || "$name" == \#* ]] && continue
    [[ -n "$FILTER" && "$name" != "$FILTER" ]] && continue
    NAMES+=("$name"); MOVIES+=("${movie//[[:space:]]/}")
    FRAMES+=("${frames//[[:space:]]/}"); LAST+=("${last//[[:space:]]/}")
done < "$MANIFEST"
if (( ${#NAMES[@]} == 0 )); then
    echo "check_skip_progress: FAIL (no rows in $MANIFEST${FILTER:+ matching $FILTER})"; exit 1
fi

# run I: one headless replay of row I; log and exit code under $OUT.
run() {
    local i="$1" tag="${NAMES[$1]}" rc
    PG_CAPTURE_TIMEOUT=600 pg_capture "$OUT/$tag.log" "" -- \
        --renderer vk --aspect 4:3 --lod original --no-card --mute 1 \
        --bk2 "$BK2_DIR/${MOVIES[$i]}" --frame-limit "${FRAMES[$i]}"
    rc=$?
    echo "$rc" >"$OUT/$tag.rc"
}

# classify I: prints "PASS ...", "FAIL ..." or "VACUOUS ...".
classify() {
    local i="$1" tag="${NAMES[$1]}" log="$OUT/${NAMES[$1]}.log" rc line
    [[ -f "$log" && -f "$OUT/$tag.rc" ]] || { echo "FAIL no output"; return; }
    rc="$(cat "$OUT/$tag.rc")"
    line="$(grep -m1 'watchdog: hang detected' "$log")"
    [[ -z "$line" ]] || { echo "FAIL exit $rc: ${line#*\] }"; return; }
    line="$(grep -m1 'reached no device' "$log")"
    [[ -z "$line" ]] || { echo "FAIL exit $rc: ${line#*\] }"; return; }
    [[ "$rc" == 0 ]] || { echo "FAIL exit $rc"; return; }
    line="$(grep -m1 "bk2: .* bk2_frame=${LAST[$i]} press=\[[^]]" "$log")"
    [[ -n "$line" ]] || { echo "VACUOUS no press at bk2_frame=${LAST[$i]}"; return; }
    echo "PASS last press delivered: ${line#*bk2: }"
}

running=0
for i in "${!NAMES[@]}"; do
    run "$i" &
    running=$((running + 1))
    if (( running >= JOBS )); then wait -n; running=$((running - 1)); fi
done
wait

fails=0
for i in "${!NAMES[@]}"; do
    v="$(classify "$i")"
    printf '  %-48s %s\n' "${NAMES[$i]}" "$v"
    [[ "$v" == PASS* ]] || fails=$((fails + 1))
done
if (( fails )); then
    echo "check_skip_progress: FAIL ($fails of ${#NAMES[@]} rows, $GAME)"; exit 1
fi
echo "check_skip_progress: PASS (${#NAMES[@]} rows, $GAME)"
