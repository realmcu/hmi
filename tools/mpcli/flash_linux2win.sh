#!/usr/bin/env bash
#
# RTL8762D wristband: UART download over COM8 + boot log on COM9.
#
#   ./tools/mpcli/flash_linux2win.sh log        # reset and capture 10 s
#   ./tools/mpcli/flash_linux2win.sh flash      # enter ISP, download, boot log
#   ./tools/mpcli/flash_linux2win.sh probe      # find the strap line that reaches ISP
#   DURATION=20 ./tools/mpcli/flash_linux2win.sh log
#
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
WIN_HOST="${WIN_HOST:-main-win-pc}"
LOG_PORT="${LOG_PORT:-COM8}"
UART_PORT="${UART_PORT:-COM8}"
CTRL_PORT="${CTRL_PORT:-COM9}"
RESET_PORT="${RESET_PORT:-COM9}"
BAUD="${BAUD:-115200}"
DURATION="${DURATION:-10}"
STRAP="${STRAP:-rts}"
RESET_LINE="${RESET_LINE:-tx}"
RESET_HOLD="${RESET_HOLD:-0.1}"
ISP_DELAY="${ISP_DELAY:-0.5}"
APP_ADDR="${APP_ADDR:-0x0082C000}"
CMD="${1:-log}"

command -v ssh >/dev/null || { echo "[wb] ssh not found" >&2; exit 1; }
command -v scp >/dev/null || { echo "[wb] scp not found" >&2; exit 1; }

WIN_TEMP="$(ssh -o BatchMode=yes "$WIN_HOST" 'echo %TEMP%' | tr -d '\r' | head -n 1)"
[[ "$WIN_TEMP" =~ ^[A-Za-z]:\\ ]] || { echo "[wb] cannot resolve %TEMP% on $WIN_HOST" >&2; exit 1; }
WIN_TEMP_UNIX="${WIN_TEMP//\\//}"
WIN_PROFILE="$(ssh -o BatchMode=yes "$WIN_HOST" 'echo %USERPROFILE%' | tr -d '\r' | head -n 1)"
WIN_PROFILE_UNIX="${WIN_PROFILE//\\//}"
WIN_TOOL_DIR="${WIN_PROFILE}\\.wristband-log\\tool"
WIN_MPCLI_DIR="${WIN_PROFILE}\\.wristband-log\\mpcli"

provision() {
    if ! ssh -o BatchMode=yes "$WIN_HOST" "if exist \"$WIN_TOOL_DIR\\DebugAnalyzer.exe\" (exit 0) else (exit 1)"; then
        echo "[wb] provisioning DebugAnalyzer"
        ssh -o BatchMode=yes "$WIN_HOST" "if not exist \"$WIN_TOOL_DIR\" mkdir \"$WIN_TOOL_DIR\""
        scp -O -q -r "$ROOT_DIR/tools/log/log-tool/"* "$WIN_HOST:${WIN_TOOL_DIR//\\//}/"
    fi
    if ! ssh -o BatchMode=yes "$WIN_HOST" "if exist \"$WIN_MPCLI_DIR\\mpcli.exe\" (exit 0) else (exit 1)"; then
        echo "[wb] provisioning mpcli"
        ssh -o BatchMode=yes "$WIN_HOST" "if not exist \"$WIN_MPCLI_DIR\" mkdir \"$WIN_MPCLI_DIR\""
        scp -O -q -r "$ROOT_DIR/tools/mpcli/"* "$WIN_HOST:${WIN_MPCLI_DIR//\\//}/"
    fi
}

TRACE="$ROOT_DIR/build/bin/wristband.trace"
[ -f "$TRACE" ] || { echo "[wb] wristband trace not found: $TRACE (run ./tools/build.sh first)" >&2; exit 1; }

provision
scp -O -q "$ROOT_DIR/tools/mpcli/wb_loop.py" "$WIN_HOST:${WIN_TEMP_UNIX}/wb_loop.py"
scp -O -q "$TRACE" "$WIN_HOST:${WIN_TEMP_UNIX}/wb_app.trace"

RUN_ARGS="--log-port $LOG_PORT --ctrl-port $CTRL_PORT --uart-port $UART_PORT --reset-port $RESET_PORT --baud $BAUD --duration $DURATION --trace \"$WIN_TEMP\\wb_app.trace\" --strap $STRAP --reset-line $RESET_LINE --reset-hold $RESET_HOLD --isp-delay $ISP_DELAY"

case "$CMD" in
    log)
        ssh -t "$WIN_HOST" "python %TEMP%\\wb_loop.py log $RUN_ARGS"
        ;;
    probe)
        ssh -t "$WIN_HOST" "python %TEMP%\\wb_loop.py probe $RUN_ARGS"
        ;;
    flash)
        [ -f "$ROOT_DIR/build/bin/wristband_MP.bin" ] || { echo "[wb] wristband_MP.bin not found (run ./tools/build.sh)" >&2; exit 1; }
        scp -O -q "$ROOT_DIR/build/bin/wristband_MP.bin" "$WIN_HOST:${WIN_TEMP_UNIX}/wb_app_MP.bin"
        ssh -t "$WIN_HOST" "python %TEMP%\\wb_loop.py flash $RUN_ARGS --image \"$WIN_TEMP\\wb_app_MP.bin\" --address $APP_ADDR"
        ;;
    *)
        echo "usage: $0 [log|flash|probe]" >&2
        exit 2
        ;;
esac
