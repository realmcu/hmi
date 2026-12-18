# tools

Helper scripts for the RTL8762D wristband, covering the **build -> flash -> capture log** chain. Every script resolves its paths from its own location, so it does not matter which directory you run it from.

- `build.sh`, `build.cmd` -- CMake + Ninja build on Linux/WSL and native Windows
- `jlink/` -- J-Link (SWD) flashing: `flash_linux2win.sh`, `flash_local.sh`, `flash_local.cmd`,
  `install_devices.cmd`, `JLinkDevices.xml.fragment`, `reset.jlink`
- `log/` -- LOG capture/decode: `log.sh`, `log-local.sh`, `log.cmd`, and the
  `log-tool/` DebugAnalyzer bundle
- `mpcli/` -- UART download + LOG closed loop: Realtek `mpcli.exe` + `fw/`,
  `wb_loop.py` (line timing + log capture), `flash_local.sh` (Linux entry),
  `flash_linux2win.sh` (Linux -> Windows), `flash_local.cmd` (Windows entry)
- `firmware/` -- the flash map and the matching OTA header / patch / fsbl / upperstack images

---

## 1. Build

### Common commands

```bash
./tools/build.sh                 # configure (if needed), build, print the image path
./tools/build.sh rebuild         # remove build/ first
./tools/build.sh clean           # remove build/ only
JOBS=8 ./tools/build.sh          # limit parallelism
```

```bat
set JOBS=8 & tools\build.cmd     rem native Windows
tools\build.cmd rebuild
```

### Notes

- Toolchain is Arm GNU Toolchain 13.2.rel1: `~/.local/arm-gnu/bin` on this Linux box, `D:\Arm GNU Toolchain arm-none-eabi\13.2 Rel1\bin` on the Windows workstation. Both scripts honour `ARM_TOOLCHAIN_DIR`.
- The script always re-runs the CMake configure step, so edits to `CMakeLists.txt`, `app.ld`, `mem_config.h` or the flash map are picked up automatically.
- Output: `build/wristband.elf`, `build/wristband.map` and `build/bin/`:
  - `wristband.bin` -- image with the OTA header, this is what the flash scripts write
  - `wristband.trace` -- trace strings used by the log decoder, must come from the same build
  - `wristband_MP_*.bin` -- MP tool image (not used by the J-Link scripts)

`build/bin/` is cleared before each packaging step, so only the images from the
latest build are kept.

### Common issues

- **`arm-none-eabi-gcc not found`**: set `ARM_TOOLCHAIN_DIR`; the bash script also looks at `$HOME/.local/arm-gnu/bin`.
- **Stale object after moving files**: run `./tools/build.sh rebuild`.

---

## 2. Flash

This chip has two independent download paths; they are not interchangeable:

| Path | Medium | Switch state | Script |
| --- | --- | --- | --- |
| UART download (MPTool) | FT232 serial, chip ROM download protocol | required: blue key released + white switch down/right | EVB: external MPTool; wristband: `mpcli/flash_linux2win.sh` / `mpcli/flash_local.cmd` |
| J-Link download | SWD, J-Link + `RTL876x_SPI_FLASH.FLM` | not required; the app only runs with the white switch up/left | `jlink/flash_linux2win.sh` / `jlink/flash_local.sh` / `jlink/flash_local.cmd` |

`board.md` describes the UART/MPTool path (blue key selects FT232 LOG vs download, white switch selects boot vs ISP). J-Link bypasses both and talks SWD directly; keeping the white switch in the ISP position only means the freshly flashed app will not start.

### Linux -> Windows flashing (board connected to the Windows workstation)

Linux uploads the image and `flash_local.cmd` to `%TEMP%`, then runs the flash remotely. The Windows side finds `JLink.exe` by itself.

```bash
./tools/jlink/flash_linux2win.sh
WIN_HOST=other-pc ./tools/jlink/flash_linux2win.sh
FW=/path/wristband.bin ADDR=0x0082C000 ./tools/jlink/flash_linux2win.sh
DRY=1 ./tools/jlink/flash_linux2win.sh  # print the plan only
```

### Local flashing (board connected to this machine)

```bash
./tools/jlink/flash_local.sh
JLINK_CMD=$HOME/tools/JLink_V694/JLinkExe ./tools/jlink/flash_local.sh
DRY=1 ./tools/jlink/flash_local.sh      # print the commander script only
```

### Native Windows

```bat
tools\jlink\flash_local.cmd
tools\jlink\flash_local.cmd C:\path\wristband.bin 0x0082C000
set NORESET=1 & tools\jlink\flash_local.cmd
```

### Default configuration

| Variable | Default | Meaning |
| --- | --- | --- |
| `FW` | `build/bin/wristband.bin` | image to write |
| `ADDR` | `0x0082C000` | app slot in the OTA bank |
| `WIN_HOST` | `main-win-pc` | SSH alias of the Windows workstation |
| `JLINK_EXE` / `JLINK_CMD` | auto-detected | J-Link commander |

### How it works and notes

- `loadbin` then `verifybin`, followed by a reset, so the board reboots straight into the new image.
- Only `wristband.bin` is written, not `wristband_MP_*.bin`: the J-Link path writes the image with its 1 KB OTA header at `0x0082C000`, the MP header belongs to the MPTool path.
- J-Link 6.94 only reads `JLinkDevices.xml` next to `JLinkARM.dll`. Register the device once per installation:

  ```bat
  tools\jlink\install_devices.cmd
  ```

  It appends the `RTL8762D` entry (from `jlink/JLinkDevices.xml.fragment`) to the existing file, backs the original up to `JLinkDevices.xml.bak`, and copies `sdk\tool\flash\RTL876x_SPI_FLASH.FLM` into `Devices\Realtek\RTL8762D\`. Writing into the install directory needs administrator rights.

### Common issues

- **`Unknown command line option RTL8762D` / `No valid device has been selected`**: the device entry is missing or in the wrong `JLinkDevices.xml`; run `install_devices.cmd` against the installation you are actually using (user install vs Program Files).
- **Board does not start after flashing**: white switch still in the download position; set it to up/left and press reset.
- **`Connecting to J-Link...` hangs**: the probe handle is stuck after killing J-Link processes; unplug and replug the USB cable.
- **`subsystem request failed` from scp**: Windows sshd has no SFTP subsystem; the script already uses `scp -O`.

---

## 3. Viewing LOG

The log stream is binary framed. It must be decoded by DebugAnalyzer with the `wristband.trace` of the **same build**; raw text tools only show garbage. Default port is `COM10 @ 115200` on this EVB (enumerated as `JLink CDC UART Port`); when the LOG comes out of the FT232 instead, pass `PORT=COM3` (or whatever the FT232 enumerates as).

The real wristband on `main-win-pc` is a different setup (no J-Link, UART download
over `COM8`, control lines on `COM9`); see section 4 below and `board.md`.

### Windows: board connected to the Windows workstation

```bash
./tools/log/log.sh                  # ssh to WIN_HOST, capture 10 s, reset for the boot log
PORT=COM3 BAUD=115200 DURATION=20 ./tools/log/log.sh
```

```bat
tools\log\log.cmd
set DURATION=15 & tools\log\log.cmd
set NORESET=1 & tools\log\log.cmd   rem board already running, do not reset
```

The decoded file lands in `%USERPROFILE%\.wristband-log\<run>\*.log`, and the script prints the interesting lines (`[BOOT]`, `In SoC Mode`, `[OS]`, `[DFU]`, ...) at the end. `Ctrl+C` stops the capture early.

On first use the script pushes the bundled `log-tool/` to `%USERPROFILE%\.wristband-log\tool` and reuses it afterwards.

### Linux: board attached natively

```bash
./tools/log/log-local.sh                                   # /dev/ttyACM0 @ 115200, 10 s, reset first
PORT=/dev/ttyUSB0 ./tools/log/log-local.sh                 # FT232 instead of the J-Link CDC UART
DURATION=20 ./tools/log/log-local.sh
NORESET=1 ./tools/log/log-local.sh                         # board already running
JLINK_CMD=$HOME/.local/JLink_Linux_V692_x86_64/JLinkExe ./tools/log/log-local.sh
```

`log-local.sh` starts the Linux `ConsoleDebugAnalyzer` (`tools/log/log-tool/console`), resets the board through the local J-Link, captures for `DURATION` seconds and prints the decoded log. It generates `build/log/console-debug-analyzer.json` with the current `build/bin/wristband.trace`, so build and decode always match. The decoder is told `-partNum RTL87X2D`; it does not know the string `RTL8762D`.

`./tools/log/log.sh local` still exists and only saves the raw stream (`build/log_*.bin`) for Windows.

### Notes

- `NORESET=1` is for watching a running board; the boot banner only appears after a reset.
- The `Error: Log is broken, level 3.CheckSum Error!` line is emitted by the decoder when a single frame fails its checksum (usually the first frame after reset); later lines decode normally and can be ignored.
- `[BOOT] !!!SDK Ver: !!ERROR!!` is a missing trace string in `wristband.trace`, not a firmware failure.

---

## 4. Real wristband: UART download + LOG loop

The real wristband is not the EVB: it has no J-Link reset and no download switch.
It has two CH343 ports, identified by USB serial number:

| Port | Serial | Role |
| --- | --- | --- |
| `/dev/ttyACM1` (COM8) | `5B69211066` | UART download port + LOG (chip UART0, TX=P3_0) |
| `/dev/ttyACM0` (COM9) | `5B69211063` | control lines: RTS -> chip LOG/P0_3 (strap), TXD -> chip RESET (break = reset) |

pyserial `rts=True` / `break_condition=True` are LOW pins. The strap line and
the reset line are selectable with `STRAP=` / `RESET_LINE=` (e.g. a Windows
fixture used DTR as strap and RTS as reset).

This repo's firmware retargets the LOG output to `P3_0` (`LOG_PIN` in
`otp_config.h`, applied in `main.c`), so the log comes out on `COM8` RX at
115200. The factory image logged on `COM9` RX at 2 Mbaud instead.

```bash
./tools/mpcli/flash_local.sh log           # reset via control TX, capture UART port, decode
DURATION=20 ./tools/mpcli/flash_local.sh log
./tools/mpcli/flash_local.sh flash         # ISP entry -> mpcli on UART port -> boot log
./tools/mpcli/flash_local.sh probe         # try each strap line and report which reaches ISP
```

Driving a Windows workstation over SSH, or running on Windows:

```bash
./tools/mpcli/flash_linux2win.sh flash     # Linux -> Windows over SSH (COM8/COM9, STRAP=rts, RESET_LINE=tx)
```

```bat
tools\mpcli\flash_local.cmd                # native Windows (same defaults as above)
tools\mpcli\flash_local.cmd log
tools\mpcli\flash_local.cmd probe
```

Defaults on all three entry points: `STRAP=rts`, `RESET_LINE=tx`,
`BAUD=115200`, `RESET_HOLD=0.1`, `ISP_DELAY=0.5`; Linux ports are auto-detected
by serial number, Windows uses `LOG_PORT=COM8 CTRL_PORT=COM9`. Every value can
be overridden from the environment.

The `flash` sequence on the control port: pull LOG/P0_3 low (RTS asserted or
DTR asserted) -> reset pulse 100 ms (TX break or RTS) -> wait 500 ms ->
`mpcli` on the UART port -> release strap -> reset pulse -> boot log.
`RESET_HOLD` and `ISP_DELAY` tune the two delays.

`tools/mpcli/` vendors Realtek `mpcli` v1.0.5.2 (wiki: `[Windows] MPCLI Tool` /
`[Linux] MPCLI Tool`); `mpcli.exe` and `mpcli` share the same `fw/`;
`wb_loop.py` owns the line timing and log capture on both platforms.

Note: the decoder holds the UART/log port while the chip is reset through the
control port, because one process cannot hold a port for decoding and toggle
its control lines at the same time.
