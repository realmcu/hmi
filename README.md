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

The west manifest `demo/rtl8783g-wifi-demo-gerrit.yml` checks this branch out
to `applications/` at the workspace root.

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

## Flash and run

On the RTL8783GBF EVB the single FT232 is shared between download and log
capture:

- Download mode: press U2 and U3, flash with `scripts/flash-linux-app.sh`.
- Log capture: release U2 and U3 (P2_0 -> FT232 RXD, boot from flash), reset
  the board and capture the log with the ConsoleDebugAnalyzer.
