#!/usr/bin/env bash
#
# Capture the RTL8762D log.
#
#   ./tools/log/log.sh                     # auto host, 10 s, then reset for boot log
#   ./tools/log/log.sh main-win-pc         # force the Windows workstation
#   ./tools/log/log.sh local               # board on this machine (raw capture)
#   PORT=COM10 BAUD=115200 DURATION=20 ./tools/log/log.sh
#
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
WIN_HOST="${WIN_HOST:-main-win-pc}"
# SECONDS is a bash builtin counter, so the duration needs its own name.
DURATION="${DURATION:-10}"
PORT="${PORT:-COM10}"
BAUD="${BAUD:-115200}"
HOST="${1:-${HOST:-auto}}"

has_local_serial() {
    compgen -G "/dev/ttyUSB*" >/dev/null || compgen -G "/dev/ttyACM*" >/dev/null
}

if [ "$HOST" = "auto" ]; then
    if has_local_serial; then HOST=local; else HOST="$WIN_HOST"; fi
fi

echo "[log] host = $HOST   port = $PORT   baud = $BAUD   seconds = $DURATION"

if [ "$HOST" = "local" ]; then
    DEV="${TTY:-$(ls /dev/ttyUSB* /dev/ttyACM* 2>/dev/null | head -n 1)}"
    [ -n "$DEV" ] || { echo "[log] no local serial device found (set TTY=...)" >&2; exit 1; }
    OUT="$ROOT_DIR/build/log_$(date +%Y%m%d_%H%M%S).bin"
    mkdir -p "$ROOT_DIR/build"
    echo "[log] raw capture from $DEV -> $OUT"
    echo "[log] the stream is binary-framed; decode it with tools/log/log.cmd on Windows"
    stty -F "$DEV" "$BAUD" raw -echo -echoe -echok 2>/dev/null || true
    timeout "$DURATION" cat "$DEV" > "$OUT" || true
    ls -l "$OUT"
    exit 0
fi

command -v ssh >/dev/null 2>&1 || { echo "[log] ssh not found" >&2; exit 1; }
command -v scp >/dev/null 2>&1 || { echo "[log] scp not found" >&2; exit 1; }

WIN_TEMP="$(ssh -o BatchMode=yes "$WIN_HOST" 'echo %TEMP%' | tr -d '\r' | head -n 1)"
[[ "$WIN_TEMP" =~ ^[A-Za-z]:\\ ]] || { echo "[log] cannot resolve %TEMP% on $WIN_HOST" >&2; exit 1; }

STAMP="$(date +%Y%m%d_%H%M%S)"
REMOTE_CMD="${WIN_TEMP}\\wristband_log_${STAMP}.cmd"
SCP_CMD="${WIN_TEMP//\\//}/wristband_log_${STAMP}.cmd"
REMOTE_TRACE="${WIN_TEMP}\\wristband_app_${STAMP}.trace"
SCP_TRACE="${WIN_TEMP//\\//}/wristband_app_${STAMP}.trace"

TRACE="$ROOT_DIR/build/bin/wristband.trace"
[ -f "$TRACE" ] || { echo "[log] wristband trace not found: $TRACE (run ./tools/build.sh first)" >&2; exit 1; }

# Provision DebugAnalyzer once, so the repo copy is what runs on Windows.
WIN_PROFILE="$(ssh -o BatchMode=yes "$WIN_HOST" 'echo %USERPROFILE%' | tr -d '\r' | head -n 1)"
WIN_TOOL_DIR="${WIN_PROFILE}\\.wristband-log\\tool"
if ! ssh -o BatchMode=yes "$WIN_HOST" "if exist \"$WIN_TOOL_DIR\\DebugAnalyzer.exe\" (exit 0) else (exit 1)"; then
    echo "[log] provisioning DebugAnalyzer to $WIN_TOOL_DIR"
    ssh -o BatchMode=yes "$WIN_HOST" "if not exist \"$WIN_TOOL_DIR\" mkdir \"$WIN_TOOL_DIR\""
    scp -O -q -r "$ROOT_DIR/tools/log/log-tool/"* "$WIN_HOST:${WIN_TOOL_DIR//\\//}/"
fi

scp -O -q "$ROOT_DIR/tools/log/log.cmd" "${WIN_HOST}:${SCP_CMD}"
scp -O -q "$TRACE" "${WIN_HOST}:${SCP_TRACE}"

# -t keeps an interactive terminal so Ctrl+C stops the capture early.
ssh -t "$WIN_HOST" "set \"PORT=$PORT\" && set \"BAUD=$BAUD\" && set \"DURATION=$DURATION\" && set \"TRACE=$REMOTE_TRACE\" && call \"$REMOTE_CMD\""
rc=$?
ssh -o BatchMode=yes "$WIN_HOST" "del /q \"$REMOTE_CMD\" \"$REMOTE_TRACE\" >nul 2>nul" || true
exit "$rc"
