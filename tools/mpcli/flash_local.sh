#!/usr/bin/env bash
#
# RTL8762D wristband: UART download + LOG loop on this Linux machine.
#
#   ./tools/mpcli/flash_local.sh            # enter ISP, download, boot log
#   ./tools/mpcli/flash_local.sh log        # reset and capture 10 s
#   ./tools/mpcli/flash_local.sh probe      # find the strap line that reaches ISP
#   DURATION=20 ./tools/mpcli/flash_local.sh log
#
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
UART_SERIAL="${UART_SERIAL:-5B69211066}"   # CH343 wired to chip UART0 (TX=P3_0)
CTRL_SERIAL="${CTRL_SERIAL:-5B69211063}"   # CH343 carrying RTS/DTR control lines
BAUD="${BAUD:-115200}"
DURATION="${DURATION:-10}"
STRAP="${STRAP:-rts}"
RESET_LINE="${RESET_LINE:-tx}"
RESET_HOLD="${RESET_HOLD:-0.1}"
ISP_DELAY="${ISP_DELAY:-0.5}"
APP_ADDR="${APP_ADDR:-0x0082C000}"
MODEL_ADDR="${MODEL_ADDR:-0x00C7C000}"
CMD="${1:-flash}"

detect_port() {
    local serial="$1" p
    for p in /dev/serial/by-id/*"$serial"*; do
        [ -e "$p" ] && { readlink -f "$p"; return 0; }
    done
    return 1
}

if [ -z "${UART_PORT:-}" ]; then
    UART_PORT="$(detect_port "$UART_SERIAL" || true)"
fi
if [ -z "${CTRL_PORT:-}" ]; then
    CTRL_PORT="$(detect_port "$CTRL_SERIAL" || true)"
fi
LOG_PORT="${LOG_PORT:-$UART_PORT}"
RESET_PORT="${RESET_PORT:-$CTRL_PORT}"

if [ -z "$UART_PORT" ] || [ -z "$CTRL_PORT" ]; then
    echo "[wb] wristband serial ports not found (UART_SERIAL=$UART_SERIAL CTRL_SERIAL=$CTRL_SERIAL)" >&2
    ls -l /dev/serial/by-id/ 2>/dev/null >&2 || true
    exit 1
fi

TRACE="$ROOT_DIR/build/bin/wristband.trace"
[ -f "$TRACE" ] || { echo "[wb] wristband trace not found: $TRACE (run ./tools/build.sh first)" >&2; exit 1; }

RUN_ARGS=(--log-port "$LOG_PORT" --ctrl-port "$CTRL_PORT" --uart-port "$UART_PORT"
          --reset-port "$RESET_PORT" --baud "$BAUD" --duration "$DURATION"
          --trace "$TRACE" --strap "$STRAP" --reset-hold "$RESET_HOLD"
          --isp-delay "$ISP_DELAY" --reset-line "$RESET_LINE")

echo "[wb] uart=$UART_PORT ctrl=$CTRL_PORT log=$LOG_PORT reset=$RESET_PORT"

case "$CMD" in
    log)
        python3 "$ROOT_DIR/tools/mpcli/wb_loop.py" log "${RUN_ARGS[@]}"
        ;;
    probe)
        python3 "$ROOT_DIR/tools/mpcli/wb_loop.py" probe "${RUN_ARGS[@]}"
        ;;
    flash)
        IMG="$ROOT_DIR/build/bin/wristband_MP.bin"
        MODEL_IMG="$ROOT_DIR/build/bin/pinch_model_MP.bin"
        [ -f "$IMG" ] || { echo "[wb] wristband_MP.bin not found: $IMG (run ./tools/build.sh)" >&2; exit 1; }
        [ -f "$MODEL_IMG" ] || { echo "[wb] pinch_model_MP.bin not found: $MODEL_IMG (run ./tools/build.sh)" >&2; exit 1; }
        python3 "$ROOT_DIR/tools/mpcli/wb_loop.py" flash "${RUN_ARGS[@]}" \
            --image "$IMG" --address "$APP_ADDR" \
            --model-image "$MODEL_IMG" --model-address "$MODEL_ADDR"
        ;;
    *)
        echo "usage: $0 [flash|log|probe]" >&2
        exit 2
        ;;
esac
