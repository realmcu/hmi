#!/usr/bin/env bash
#
# flash-runtime-linux.sh -- flash the bundled runtime firmware with mpcli on native Linux.
#
# Differences from flash-linux-app.sh:
#   - flash-linux-app.sh flashes a single App image (-p -A 0x7009E000 -F <app image>).
#   - This script flashes the whole runtime (boot patch / upperstack / OTA header /
#     stack & sys patch / DSP sys+app+cfg / SYSTEM & APP Config, 11 images in total),
#     using mpcli's --flash-runtime to generate flash_image.json in one command, then -a flash all.
#
# The runtime does **not include the APP** (0x7009E000 is not in the address table); full flashing order:
#   1. scripts/flash-runtime-linux.sh      # flash the runtime first
#   2. scripts/flash-linux-app.sh path/to/fw.bin   # then flash the App image
#
# Usage:
#   scripts/flash-runtime-linux.sh                      # default /dev/ttyUSB0
#   scripts/flash-runtime-linux.sh /dev/ttyUSB1         # specify the download port
#   PORT=/dev/ttyUSB1 BAUD=3000000 scripts/flash-runtime-linux.sh
#   CHIP=RTL8783G scripts/flash-runtime-linux.sh        # switch chip
#   BT_MAC=AA:BB:CC:DD:EE:FF scripts/flash-runtime-linux.sh  # override the derived BT address
#   BT_MAC= scripts/flash-runtime-linux.sh              # keep the chip's BT address (-x disabled)
#   DRY=1 scripts/flash-runtime-linux.sh                # only print the command to run
#
# Note: accessing /dev/ttyUSB* requires the current user to be in the dialout group:
#   sudo usermod -aG dialout "$USER"   # re-login is required after adding the group
#
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

# ---- Can be overridden by positional arguments or environment variables ----
PORT="${1:-${PORT:-/dev/ttyUSB0}}"
MPCLI="${MPCLI:-$SCRIPT_DIR/tool/mpcli/mpcli}"
# CHIP is the directory name under tool/mpcli/fw/runtime_system_bin/: RTL8773G / RTL8783G / RTL87X3EP
CHIP="${CHIP:-RTL8773G}"
BAUD="${BAUD:-2000000}"

# When BT_MAC is unset, use 02, two freshly randomized octets, and the last
# three octets of a physical NIC (or the existing host hash suffix).
# BT_MAC=xxx overrides it and an explicit empty BT_MAC= disables -x.
_bt_nic_mac() {
  for _p in /sys/class/net/*; do
    _if=${_p##*/}
    case "$_if" in
      lo|docker*|veth*|virbr*|br-*|tun*|tap*|wg*|zt*|tailscale*|vmnet*|vboxnet*) continue ;;
    esac
    _m=$(cat "$_p/address" 2>/dev/null) || continue
    [ -n "$_m" ] && [ "$_m" != "00:00:00:00:00:00" ] || continue
    if (( (16#${_m%%:*} & 2) != 0 )); then continue; fi
    printf '%s\n' "$_m"
    return 0
  done
  return 1
}
if [ -z "${BT_MAC+set}" ]; then
  if _bt_mac="$(_bt_nic_mac)"; then
    _bt_suffix="${_bt_mac: -8}"
  else
    _bt_seed="$(hostname 2>/dev/null)-$(cat /etc/machine-id 2>/dev/null || true)"
    _bt_hash="$(printf '%s' "$_bt_seed" | sha256sum | cut -c1-12)"
    _bt_suffix="${_bt_hash:4:2}:${_bt_hash:6:2}:${_bt_hash:8:2}"
  fi
  printf -v BT_MAC '02:%02x:%02x:%s' "$((RANDOM % 256))" "$((RANDOM % 256))" "$_bt_suffix"
  unset _bt_mac _bt_seed _bt_hash _bt_suffix
fi

# ---- Checks ----
[ -x "$MPCLI" ] || { echo "[flash-runtime] mpcli 不存在或不可执行: $MPCLI" >&2; exit 1; }
[ -d "$(dirname "$MPCLI")/fw/runtime_system_bin/$CHIP" ] || {
  echo "[flash-runtime] 芯片目录不存在: fw/runtime_system_bin/$CHIP" >&2
  echo "[flash-runtime] 可选: $(ls "$(dirname "$MPCLI")/fw/runtime_system_bin" | tr '\n' ' ')" >&2
  exit 1
}
[ -e "$PORT" ] || { [ "${DRY:-0}" = "1" ] || { echo "[flash-runtime] 串口不存在: $PORT（检查 USB 连接，或 ls /dev/ttyUSB*）" >&2; exit 1; }; }
[ -w "$PORT" ] || { [ "${DRY:-0}" = "1" ] || { echo "[flash-runtime] 串口不可写: $PORT（把用户加入 dialout 组：sudo usermod -aG dialout \$USER，重新登录后生效）" >&2; exit 1; }; }

echo "[flash-runtime] mpcli = $MPCLI"
echo "[flash-runtime] port  = $PORT   chip = $CHIP   baud = $BAUD   bt_mac = ${BT_MAC:-<keep>}"

# mpcli(frozen) locates fw/ and config/ via the sys.executable directory, independent of CWD;
# cd-ing to the mpcli directory here just keeps behavior consistent with flash-linux-app.sh.
cd "$(dirname "$MPCLI")"

# -u -d must be given explicitly: mpcli's --flash-runtime only injects -M 5 -r -b 3000000,
# but SYSTEM_Config lands in the protected 0x70002000 (OEM_CFG region), and without -u it cannot be written.
# -T is derived automatically from CHIP (RTL8773G -> RTL87X3G), no need to pass it.
set -- --flash-runtime "$CHIP" -c "$PORT" -u -d -b "$BAUD"
if [ -n "$BT_MAC" ]; then
  set -- "$@" -x "$BT_MAC"
fi

if [ "${DRY:-0}" = "1" ]; then
  printf '[flash-runtime][dry-run] %q ' "$MPCLI"; printf '%q ' "$@"; echo
  exit 0
fi

exec "$MPCLI" "$@"
