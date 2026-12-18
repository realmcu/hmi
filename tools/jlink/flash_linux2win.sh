#!/usr/bin/env bash
#
# Flash build/bin/wristband.bin through J-Link on a Windows workstation reached over
# SSH (same role as the watch project's flash-linux2win-app.sh).
#
# Usage:
#   ./tools/jlink/flash_linux2win.sh
#   FW=/path/wristband.bin ADDR=0x0082C000 ./tools/jlink/flash_linux2win.sh
#   WIN_HOST=other-pc ./tools/jlink/flash_linux2win.sh
#   DRY=1 ./tools/jlink/flash_linux2win.sh
#
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
FW="${FW:-$ROOT_DIR/build/bin/wristband.bin}"
ADDR="${ADDR:-0x0082C000}"
WIN_HOST="${WIN_HOST:-main-win-pc}"
DRY="${DRY:-0}"

[ -f "$FW" ] || { echo "[flash] firmware not found: $FW (run ./tools/build.sh first)" >&2; exit 1; }

command -v ssh >/dev/null 2>&1 || { echo "[flash] ssh not found" >&2; exit 1; }
command -v scp >/dev/null 2>&1 || { echo "[flash] scp not found" >&2; exit 1; }

WIN_TEMP="$(ssh -o BatchMode=yes "$WIN_HOST" 'echo %TEMP%' | tr -d '\r' | head -n 1)"
[[ "$WIN_TEMP" =~ ^[A-Za-z]:\\ ]] || { echo "[flash] cannot resolve %TEMP% on $WIN_HOST" >&2; exit 1; }

STAMP="$(date +%Y%m%d_%H%M%S)"
REMOTE_BIN="${WIN_TEMP}\\wristband_${STAMP}.bin"
REMOTE_CMD="${WIN_TEMP}\\wristband_flash_${STAMP}.cmd"
SCP_BIN="${WIN_TEMP//\\//}/wristband_${STAMP}.bin"
SCP_CMD="${WIN_TEMP//\\//}/wristband_flash_${STAMP}.cmd"

echo "[flash] host = $WIN_HOST"
echo "[flash] fw   = $FW"
echo "[flash] addr = $ADDR"

if [ "$DRY" = "1" ]; then
    echo "[flash][dry-run] scp $FW -> ${WIN_HOST}:${SCP_BIN}"
    echo "[flash][dry-run] scp tools/jlink/flash_local.cmd -> ${WIN_HOST}:${SCP_CMD}"
    echo "[flash][dry-run] call $REMOTE_CMD (FW=$REMOTE_BIN ADDR=$ADDR)"
    exit 0
fi

scp -O -q "$FW" "${WIN_HOST}:${SCP_BIN}"
scp -O -q "$ROOT_DIR/tools/jlink/flash_local.cmd" "${WIN_HOST}:${SCP_CMD}"

set +e
ssh "$WIN_HOST" "set \"FW=$REMOTE_BIN\" && set \"ADDR=$ADDR\" && call \"$REMOTE_CMD\""
RC=$?
set -e

ssh -o BatchMode=yes "$WIN_HOST" "del /q \"$REMOTE_BIN\" \"$REMOTE_CMD\" >nul 2>nul" || true
exit "$RC"
