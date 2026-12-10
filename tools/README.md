# tools

Helper scripts for the RTL8762D wristband, covering the **build -> flash -> capture log** chain. Every script resolves its paths from its own location, so it does not matter which directory you run it from.

- `build.sh` -- CMake + Ninja build on Linux/WSL
- `build.cmd` -- the same build on native Windows
- `flash-linux2win.sh` -- from Linux, drive the Windows workstation over SSH to flash the board with J-Link
- `flash-local.sh` -- flash with a J-Link attached to this machine
- `flash.cmd` -- flash from a native Windows cmd (called by `flash-linux2win.sh`)
- `log.sh` -- capture the log; native serial is saved raw, a Windows board is captured and decoded
- `log-local.sh` -- capture **and decode** locally with the Linux ConsoleDebugAnalyzer
- `log.cmd` -- Windows side capture + decode with DebugAnalyzer
- `jlink/install_devices.cmd` -- register RTL8762D and the SPI-flash loader in a J-Link installation
- `log-tool/` -- the DebugAnalyzer bundle used to decode the binary log stream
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
- Output: `build/app.elf`, `build/wristband.map` and `build/bin/`:
  - `app.bin` -- image with the OTA header, this is what the flash scripts write
  - `app.trace` -- trace strings used by the log decoder, must come from the same build
  - `app_MP_*.bin` -- MP tool image (not used by the J-Link scripts)

### Common issues

- **`arm-none-eabi-gcc not found`**: set `ARM_TOOLCHAIN_DIR`; the bash script also looks at `$HOME/.local/arm-gnu/bin`.
- **Stale object after moving files**: run `./tools/build.sh rebuild`.

---

## 2. Flash

This chip has two independent download paths; they are not interchangeable:

| Path | Medium | Switch state | Script |
| --- | --- | --- | --- |
| UART download (MPTool) | FT232 serial, chip ROM download protocol | required: blue key released + white switch down/right | not in this repo, use Realtek MPTool |
| J-Link download | SWD, J-Link + `RTL876x_SPI_FLASH.FLM` | not required; the app only runs with the white switch up/left | `flash-linux2win.sh` / `flash-local.sh` / `flash.cmd` |

`board.md` describes the UART/MPTool path (blue key selects FT232 LOG vs download, white switch selects boot vs ISP). J-Link bypasses both and talks SWD directly; keeping the white switch in the ISP position only means the freshly flashed app will not start.

### Linux -> Windows flashing (board connected to the Windows workstation)

Linux uploads the image and `flash.cmd` to `%TEMP%`, then runs the flash remotely. The Windows side finds `JLink.exe` by itself.

```bash
./tools/flash-linux2win.sh
WIN_HOST=other-pc ./tools/flash-linux2win.sh
FW=/path/app.bin ADDR=0x0082C000 ./tools/flash-linux2win.sh
DRY=1 ./tools/flash-linux2win.sh        # print the plan only
```

### Local flashing (board connected to this machine)

```bash
./tools/flash-local.sh
JLINK_CMD=$HOME/tools/JLink_V694/JLinkExe ./tools/flash-local.sh
DRY=1 ./tools/flash-local.sh            # print the commander script only
```

### Native Windows

```bat
tools\flash.cmd
tools\flash.cmd C:\path\app.bin 0x0082C000
set NORESET=1 & tools\flash.cmd
```

### Default configuration

| Variable | Default | Meaning |
| --- | --- | --- |
| `FW` | `build/bin/app.bin` | image to write |
| `ADDR` | `0x0082C000` | app slot in the OTA bank |
| `WIN_HOST` | `main-win-pc` | SSH alias of the Windows workstation |
| `JLINK_EXE` / `JLINK_CMD` | auto-detected | J-Link commander |

### How it works and notes

- `loadbin` then `verifybin`, followed by a reset, so the board reboots straight into the new image.
- Only `app.bin` is written, not `app_MP_*.bin`: the J-Link path writes the image with its 1 KB OTA header at `0x0082C000`, the MP header belongs to the MPTool path.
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

The log stream is binary framed. It must be decoded by DebugAnalyzer with the `app.trace` of the **same build**; raw text tools only show garbage. Default port is `COM10 @ 115200` on this EVB (enumerated as `JLink CDC UART Port`); when the LOG comes out of the FT232 instead, pass `PORT=COM3` (or whatever the FT232 enumerates as).

### Windows: board connected to the Windows workstation

```bash
./tools/log.sh                  # ssh to WIN_HOST, capture 10 s, reset for the boot log
PORT=COM3 BAUD=115200 DURATION=20 ./tools/log.sh
```

```bat
tools\log.cmd
set DURATION=15 & tools\log.cmd
set NORESET=1 & tools\log.cmd   rem board already running, do not reset
```

The decoded file lands in `%USERPROFILE%\.wristband-log\<run>\*.log`, and the script prints the interesting lines (`[BOOT]`, `In SoC Mode`, `[OS]`, `[DFU]`, ...) at the end. `Ctrl+C` stops the capture early.

On first use the script pushes the bundled `log-tool/` to `%USERPROFILE%\.wristband-log\tool` and reuses it afterwards.

### Linux: board attached natively

```bash
./tools/log-local.sh                                   # /dev/ttyACM0 @ 115200, 10 s, reset first
PORT=/dev/ttyUSB0 ./tools/log-local.sh                 # FT232 instead of the J-Link CDC UART
DURATION=20 ./tools/log-local.sh
NORESET=1 ./tools/log-local.sh                         # board already running
JLINK_CMD=$HOME/.local/JLink_Linux_V692_x86_64/JLinkExe ./tools/log-local.sh
```

`log-local.sh` starts the Linux `ConsoleDebugAnalyzer` (`tools/log-tool/console`), resets the board through the local J-Link, captures for `DURATION` seconds and prints the decoded log. It generates `build/log/console-debug-analyzer.json` with the current `build/bin/app.trace`, so build and decode always match. The decoder is told `-partNum RTL87X2D`; it does not know the string `RTL8762D`.

`./tools/log.sh local` still exists and only saves the raw stream (`build/log_*.bin`) for Windows.

### Notes

- `NORESET=1` is for watching a running board; the boot banner only appears after a reset.
- The `Error: Log is broken, level 3.CheckSum Error!` line is emitted by the decoder when a single frame fails its checksum (usually the first frame after reset); later lines decode normally and can be ignored.
- `[BOOT] !!!SDK Ver: !!ERROR!!` is a missing trace string in `app.trace`, not a firmware failure.
