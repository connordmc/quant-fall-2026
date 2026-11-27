#!/usr/bin/env bash
# Local race on one machine: exchange + two A-S/CST contestants (both this CPU contestant).
# Contestant B stands in for the FPGA until the board is ready; give it a handicap with B_DELAY_NS to
# check that the judging and the self-reported timing pick up the difference.
#
#   ./scripts/race_local.sh                                     # 30 s INTC, scoreboard at http://localhost:8080
#   B_DELAY_NS=20000 DUR=60 ./scripts/race_local.sh
#
#   MSG      LOBSTER message file (default INTC, the stock the model was calibrated on)
#   PARAMS   model parameters (stream_in.hex from model/scripts/export_fpga_vectors.py)
#   DUR SPEED START    replay window: seconds, x real time, HH:MM:SS
#   SNIPE_MS stale-quote race interval in ms (0 = off)      UI_PORT  scoreboard port (empty = off)
#   OUT      output folder: summary.json, stats.jsonl, timing.csv, logs
set -euo pipefail
cd "$(dirname "$0")/.."
ROOT=$(cd .. && pwd)
MSG=${MSG:-$ROOT/data/lobster/INTC_2012-06-21_34200000_57600000_message_10.csv}
PARAMS=${PARAMS:-$ROOT/output/fpga_vectors/stream_in.hex}
DUR=${DUR:-30}; SPEED=${SPEED:-10}; START=${START:-10:00:00}; SNIPE_MS=${SNIPE_MS:-50}; UI_PORT=${UI_PORT-8080}
A_NAME=${A_NAME:-cpu-stoikov}; B_NAME=${B_NAME:-fpga-standin}
A_DELAY_NS=${A_DELAY_NS:-0}; B_DELAY_NS=${B_DELAY_NS:-0}
OUT=${OUT:-$ROOT/output/race_local}
mkdir -p "$OUT"
make -s -C ../matching-engine
make -s
[ -f "$PARAMS" ] || { echo "missing $PARAMS: run model/scripts/export_fpga_vectors.py first"; exit 1; }

(cd ../matching-engine && ./build/exchange run --messages "$MSG" --start "$START" --duration "$DUR" --speed "$SPEED" --wait 2 \
    --stats "$OUT/stats.jsonl" --summary "$OUT/summary.json" --timing-log "$OUT/timing.csv" \
    ${SNIPE_MS:+--snipe-every-ms "$SNIPE_MS"} ${UI_PORT:+--http "$UI_PORT"}) > "$OUT/exchange.log" 2>&1 &
EX=$!
trap 'kill $EX 2>/dev/null || true' EXIT
[ -n "$UI_PORT" ] && echo "scoreboard: http://localhost:$UI_PORT"
./build/stoikov_trader --name "$A_NAME" --params "$PARAMS" --delay-ns "$A_DELAY_NS" --duration $((DUR + 90)) > "$OUT/$A_NAME.log" 2>&1 &
TA=$!
./build/stoikov_trader --name "$B_NAME" --params "$PARAMS" --delay-ns "$B_DELAY_NS" --duration $((DUR + 90)) > "$OUT/$B_NAME.log" 2>&1 &
TB=$!
wait $EX
kill $TA $TB 2>/dev/null || true
wait $TA $TB 2>/dev/null || true
cat "$OUT/$A_NAME.log" "$OUT/$B_NAME.log"
echo "outputs in $OUT"
