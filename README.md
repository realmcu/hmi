# RTL8783G Wi-Fi Demo

RTL8783G demo application that powers the z2plus Wi-Fi module and drives it
over `uart3` with AT commands: Wi-Fi scan (`ATWS`), connect (`ATPN`) and IP
info (`ATW?`).

The z2plus module runs the AT command firmware (atcmd version 2): it supports
`ATWS`, `ATPN`, `ATW?`, `ATST` and `ATPS`; there is no `ATWU` (UDP) command.

After connect the demo puts the chip into SDIO data mode (`ATST=4`,
`ATPS=0,5001`) and receives the data the chip forwards from its TCP server
over SDIO (`sdhc0`, SDIO function 1) - see `wifi_sdio.c`.  A peer can connect
to the chip's IP on port 5001 and send data; the LoC prints packet/byte
counters and a byte checksum in the `sdio rx:` log line.

The west manifests `demo/rtl8783g-wifi-demo-github.yml` (public GitHub,
`realmcu/HMI-MANIFEST`) and `demo/rtl8783g-wifi-demo-gerrit.yml` (internal
Gerrit) check this branch out to `applications/` at the workspace root and
the `script` branch of this repository out to `scripts/`.

## Quick start with prebuilt images

This branch ships prebuilt images under `firmware/` so the demo can be run on
a clean RTL8783GBF EVB without building anything:

| File | Flash address | Purpose |
|---|---|---|
| `firmware/rtl8783g-wifi-demo-app.bin` | 8783 `0x7009E000` | demo App (built from this branch) |
| `firmware/wifi_fw_img.bin` | 8783 `userdata1` `0x704D1000` | z2plus firmware package (32-byte header + image, offset `0xC000`) |
| `firmware/app.trace` | host PC | trace table for ConsoleDebugAnalyzer |

The flash scripts, the bundled `mpcli` and the RTL8783G runtime live in the
`script` branch of this repository:

```bash
git clone -b rtl8783g-wifi-demo https://github.com/realmcu/hmi.git applications
git clone -b script https://github.com/realmcu/hmi.git scripts
```

On a clean RTL8783GBF EVB (FT232 connected, download mode: hold U2 + U3):

1. Flash the RTL8783G runtime (skip only if the board already runs a matching
   runtime):

   Windows:
   ```bat
   set CHIP=RTL8783G
   scripts\flash-runtime-win32.bat COMx
   ```
   Linux:
   ```bash
   CHIP=RTL8783G scripts/flash-runtime-linux.sh /dev/ttyUSBx
   ```
2. Flash the App to `0x7009E000`:
   ```bat
   scripts\flash-win32-app.bat applications\firmware\rtl8783g-wifi-demo-app.bin COMx
   ```
   ```bash
   scripts/flash-linux-app.sh applications/firmware/rtl8783g-wifi-demo-app.bin /dev/ttyUSBx
   ```
3. Flash the z2plus firmware package to `userdata1` (`0x704D1000`):
   ```bat
   set ADDR=0x704D1000 && scripts\flash-win32-app.bat applications\firmware\wifi_fw_img.bin COMx
   ```
   ```bash
   ADDR=0x704D1000 scripts/flash-linux-app.sh applications/firmware/wifi_fw_img.bin /dev/ttyUSBx
   ```
4. Boot normally (release U2/U3). The demo powers the z2plus module, probes
   AT, and if the module does not answer it flashes the z2plus firmware from
   `userdata1` over `uart3` (1 Mbaud XMODEM, takes tens of seconds), then
   power-cycles it back into normal boot.

The prebuilt App uses the default Kconfig values below (`rtk-wifi-demo` /
`12345678`). Rebuild with the overrides in [Configuration](#configuration)
to use your own AP.

## Build

From the workspace root:

```bash
export ZEPHYR_SDK_INSTALL_DIR=<zephyr-sdk-path>
export ZEPHYR_TOOLCHAIN_VARIANT=zephyr

cd applications
west build -b rtl87x3g_watch/rtl8783gbf
```

The packaged image is written to `applications/bin/`.

## Configuration

The demo AP and TCP peer are Kconfig symbols:

| Symbol | Default | Meaning |
|---|---|---|
| `CONFIG_WIFI_DEMO_SSID` | `"rtk-wifi-demo"` | AP to connect to |
| `CONFIG_WIFI_DEMO_PASSWORD` | `"12345678"` | AP passphrase |
| `CONFIG_WIFI_DEMO_SERVER_IP` | `"10.42.0.1"` | TCP peer / chip server address |

Override them in `prj.conf` or with `west build -- -DCONFIG_WIFI_DEMO_SSID=...`.
The TCP peer listens on port 5001.

## Wi-Fi firmware update

If the z2plus module does not answer AT commands at boot (bricked), the demo
calls `wifi_update_firmware()` (see `wifi_update_firmware.c`): it drives
P5_6 (Z2 GPIO_0 strap) high, power-cycles the module through P6_4, and then
runs the ROM UART download protocol (ping, `ucfg` to 1 Mbaud, `floader`,
`pkt`/`fwd`, 1 K XMODEM blocks) over the same `uart3` link (P5_4/P5_5) used
for AT commands.

The firmware image lives in the 8783's `partition_userdata1` (0x704D1000):
a 32-byte header (`magic "WIFIFW01"`, length, flash offset, CRC32) followed
by the raw z2plus image. Pack it with `scripts/pack-wifi-firmware.py`:

```bash
python3 scripts/pack-wifi-firmware.py firmware_is.bin --offset 0xC000 -o wifi_fw_img.bin
ADDR=0x704D1000 scripts/flash-linux-app.sh wifi_fw_img.bin /dev/ttyUSB0
```

Set `CONFIG_WIFI_DEMO_FW_UPDATE_FORCE=y` to run the update unconditionally
at boot instead of only when the AT probe fails.

## Flash and run

On the RTL8783GBF EVB the single FT232 is shared between download and log
capture:

- Download mode: press U2 and U3, flash with `scripts/flash-linux-app.sh`.
- Log capture: release U2 and U3 (P2_0 -> FT232 RXD, boot from flash), reset
  the board and capture the log with the ConsoleDebugAnalyzer. Use
  `firmware/app.trace` together with the runtime traces in
  `scripts/tool/log-tool/` (`ConsoleDebugAnalyzer/config.json` must point at
  `firmware/app.trace`, or at `applications/bin/app.trace` when building from
  source).
