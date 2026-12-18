#!/usr/bin/env bash
#
# Flash build/bin/wristband.bin through a J-Link attached to this machine.
# Requires JLinkExe (J-Link 6.94 verified) with the RTL8762D device registered
# (see tools/jlink/install_devices.cmd) and read access to the probe (udev rule).
#
# Usage:
#   ./tools/jlink/flash_local.sh
#   FW=/path/wristband.bin ADDR=0x0082C000 ./tools/jlink/flash_local.sh
#   DRY=1 ./tools/jlink/flash_local.sh
#
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
FW="${FW:-$ROOT_DIR/build/bin/wristband.bin}"
ADDR="${ADDR:-0x0082C000}"
if [ -z "${JLINK_CMD:-}" ]; then
    JLINK_CMD="$(command -v JLinkExe 2>/dev/null || true)"
fi
if [ -z "${JLINK_CMD:-}" ]; then
    for p in "$HOME/.local/JLink_Linux_V692_x86_64/JLinkExe" \
             /opt/SEGGER/JLink/JLinkExe /usr/bin/JLinkExe; do
        [ -x "$p" ] && { JLINK_CMD="$p"; break; }
    done
fi
JLINK_CMD="${JLINK_CMD:-JLinkExe}"
DRY="${DRY:-0}"

[ -f "$FW" ] || { echo "[flash] firmware not found: $FW (run ./tools/build.sh first)" >&2; exit 1; }
command -v "$JLINK_CMD" >/dev/null 2>&1 || {
    echo "[flash] $JLINK_CMD not found in PATH (set JLINK_CMD=/path/to/JLinkExe)" >&2
    exit 1
}

SCRIPT="$(mktemp)"
trap 'rm -f "$SCRIPT"' EXIT

cat > "$SCRIPT" <<EOF
si SWD
speed 4000
device RTL8762D
connect
loadbin $FW,$ADDR
verifybin $FW,$ADDR
r
g
exit
EOF

echo "[flash] jlink = $(command -v "$JLINK_CMD")"
echo "[flash] fw    = $FW"
echo "[flash] addr  = $ADDR"

if [ "$DRY" = "1" ]; then
    echo "[flash][dry-run] $JLINK_CMD -nogui -CommanderScript $SCRIPT"
    cat "$SCRIPT"
    exit 0
fi

OUT="$(mktemp)"
trap 'rm -f "$SCRIPT" "$OUT"' EXIT

set +e
"$JLINK_CMD" -nogui -CommanderScript "$SCRIPT" < /dev/null > "$OUT" 2>&1
RC=$?
set -e

grep -iE 'Device "|Erasing flash|Programming flash|Flash download|Verify successful|O\.K\.|error' "$OUT" || true

if [ "$RC" -ne 0 ]; then
    echo "[flash] J-Link exited with $RC; full output: $OUT" >&2
    exit "$RC"
fi
grep -q "Verify successful" "$OUT" || { echo "[flash] verification did not report success" >&2; exit 1; }
echo "[flash] done"
