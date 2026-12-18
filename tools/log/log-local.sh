#!/usr/bin/env bash
#
# Capture and decode the RTL8762D log on this Linux machine.
#
#   ./tools/log/log-local.sh                       # /dev/ttyACM0 @ 115200, 10 s, reset first
#   PORT=/dev/ttyUSB0 ./tools/log/log-local.sh     # FT232 instead of the J-Link CDC UART
#   DURATION=20 ./tools/log/log-local.sh
#   NORESET=1 ./tools/log/log-local.sh             # board already running
#
# The decoder is the Linux ConsoleDebugAnalyzer (tools/log/log-tool/console) with
# build/bin/wristband.trace, so the firmware must come from the same build.
#
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PORT="${PORT:-/dev/ttyACM0}"
BAUD="${BAUD:-115200}"
DURATION="${DURATION:-10}"
PART="${PART:-RTL87X2D}"
NORESET="${NORESET:-0}"

TOOL_DIR="$ROOT_DIR/tools/log/log-tool/console"
TOOL="$TOOL_DIR/ConsoleDebugAnalyzer.out"
TRACE="$ROOT_DIR/build/bin/wristband.trace"
OUT_DIR="$ROOT_DIR/build/log"
CFG="$OUT_DIR/console-debug-analyzer.json"

[ -x "$TOOL" ] || { echo "[log] decoder not found: $TOOL" >&2; exit 1; }
[ -c "$PORT" ] || { echo "[log] port not found: $PORT" >&2; exit 1; }
[ -f "$TRACE" ] || { echo "[log] app trace not found: $TRACE (run ./tools/build.sh first)" >&2; exit 1; }

mkdir -p "$OUT_DIR"
cat > "$CFG" <<JSON
{
  "outputDir": "$OUT_DIR",
  "maxBinSize": 20,
  "fmtStrFiles": {
    "romTraceFile": "",
    "platformTraceFile": "$TRACE",
    "upperstackTraceFile": "",
    "appTraceFile": "$TRACE",
    "patchTraceFile": "",
    "dspAppTraceFile": "",
    "dspAudioTraceFile": "",
    "dspVoiceTraceFile": ""
  }
}
JSON

find_jlink() {
    if [ -n "${JLINK_CMD:-}" ]; then echo "$JLINK_CMD"; return; fi
    if command -v JLinkExe >/dev/null 2>&1; then command -v JLinkExe; return; fi
    for p in "$HOME/.local/JLink_Linux_V692_x86_64/JLinkExe" \
             /opt/SEGGER/JLink/JLinkExe /usr/bin/JLinkExe; do
        [ -x "$p" ] && { echo "$p"; return; }
    done
}

echo "[log] port = $PORT @ $BAUD, ${DURATION}s, decoder = $TOOL"
echo "[log] trace = $TRACE"

unset DISPLAY
( cd "$TOOL_DIR" && exec "$TOOL" -p "$PORT" -b "$BAUD" -partNum "$PART" -f "$CFG" ) \
    > "$OUT_DIR/console.out" 2>&1 &
TOOL_PID=$!
sleep 2

if [ "$NORESET" = "0" ]; then
    JL="$(find_jlink)"
    if [ -n "$JL" ]; then
        SCRIPT="$OUT_DIR/reset.jlink"
        printf 'si SWD\nspeed 4000\ndevice RTL8762D\nconnect\nr\ng\nexit\n' > "$SCRIPT"
        "$JL" -NoGui 1 -CommanderScript "$SCRIPT" >/dev/null 2>&1 \
            && echo "[log] board reset" || echo "[log] board reset failed"
    else
        echo "[log] JLinkExe not found, capture without reset"
    fi
fi

sleep "$DURATION"
kill -INT "$TOOL_PID" 2>/dev/null || true
wait "$TOOL_PID" 2>/dev/null || true

LOG="$(ls -t "$OUT_DIR"/*.log 2>/dev/null | head -n 1 || true)"
if [ -z "$LOG" ]; then
    echo "[log] no decoded log produced, see $OUT_DIR/console.out" >&2
    exit 1
fi

echo
echo "[log] decoded: $LOG"
cat "$LOG"
