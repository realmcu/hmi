#!/usr/bin/env bash
#
# flash.sh -- drive the Windows mpcli.exe from WSL2 to flash the RTL87X3G App image.
#
# How it works: WSL directly invokes the Windows mpcli.exe (a native process that can access the COM port),
#       and uses wslpath -w to convert the WSL firmware path into Windows form for -F.
#
# Default configuration matches "West Flash" in applications/.vscode/tasks.json:
#   - Tool: v4.0.0.7 Windows mpcli.exe (scripts/tool/mpcli/mpcli.exe, bundled with the repo)
#   - Firmware: required positional argument (relative or absolute path; FW= also accepted)
#   - Flash: -p -A 0x7009E000 -b 2000000 -M 5 -r -u -d -T RTL87X3G
#
# Usage:
#   scripts/flash-wsl-app.sh path/to/fw.bin               # default COM13
#   scripts/flash-wsl-app.sh path/to/fw.bin COM8          # specify the download port
#   scripts/flash-wsl-app.sh COM8 path/to/fw.bin          # any order; COMx is the port
#   PORT=COM8 BAUD=2000000 scripts/flash-wsl-app.sh path/to/fw.bin
#   DRY=1 scripts/flash-wsl-app.sh path/to/fw.bin         # only print the command to run
#
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

# ---- Can be overridden by positional arguments or environment variables ----
# Positional arguments are classified by content: COMx is the serial port,
# anything else is the firmware path (relative to the current directory or absolute).
PORT="${PORT:-COM13}"
MPCLI_EXE="${MPCLI_EXE:-$SCRIPT_DIR/tool/mpcli/mpcli.exe}"
ADDR="${ADDR:-0x7009E000}"
BAUD="${BAUD:-2000000}"

FW_ARG=""
for arg in "$@"; do
  case "$arg" in
    [Cc][Oo][Mm][0-9]*) PORT="$arg" ;;
    *)
      [ -z "$FW_ARG" ] || { echo "[flash] 只能指定一个固件路径: $FW_ARG / $arg" >&2; exit 1; }
      FW_ARG="$arg"
      ;;
  esac
done
if [ -n "$FW_ARG" ]; then
  FW="$FW_ARG"
fi
[ -n "${FW:-}" ] || {
  echo "[flash] 缺少固件路径。用法: $(basename "${BASH_SOURCE[0]}") <firmware.bin> [COM13]" >&2
  echo "[flash] 例如: scripts/flash-wsl-app.sh path/to/fw.bin（也可用 FW= 指定）" >&2
  exit 1
}

# ---- Checks ----
[ -f "$MPCLI_EXE" ] || { echo "[flash] mpcli.exe 不存在: $MPCLI_EXE" >&2; exit 1; }
[ -f "$FW" ]        || { echo "[flash] 固件不存在: $FW（检查路径；可先运行 scripts/build.sh）" >&2; exit 1; }

# Resolve relative firmware paths before converting to Windows form.
FW="$(cd "$(dirname "$FW")" && pwd)/$(basename "$FW")"
FW_WIN="$(wslpath -w "$FW")"

echo "[flash] exe  = $MPCLI_EXE"
echo "[flash] port = $PORT   addr = $ADDR   baud = $BAUD"
echo "[flash] fw   = $FW"
echo "[flash] fw(win) = $FW_WIN"

# mpcli.exe(frozen) locates fw/ and config/ via the sys.executable directory, independent of CWD;
# cd-ing to the exe directory here just keeps the cwd consistent with tasks.json.
cd "$(dirname "$MPCLI_EXE")"

set -- -c "$PORT" -T RTL87X3G -M 5 -p -A "$ADDR" -F "$FW_WIN" -b "$BAUD" -r -u -d

if [ "${DRY:-0}" = "1" ]; then
  printf '[flash][dry-run] %q ' "$MPCLI_EXE"; printf '%q ' "$@"; echo
  exit 0
fi

exec "$MPCLI_EXE" "$@"
