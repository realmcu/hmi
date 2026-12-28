# RTL8783G Wi-Fi Demo

RTL8783G demo that powers the z2plus Wi-Fi module over `uart3` (AT commands)
and receives the data the chip forwards from its TCP server (port 5001) over
SDIO (`sdhc0`, SDIO function 1). See `wifi_sdio.c`.

## 1. Download

```bash
mkdir ws && cd ws
west init -m https://github.com/realmcu/HMI-MANIFEST.git --mr master --mf demo/rtl8783g-wifi-demo-github.yml .
west update
```

## 2. Build

From the workspace root:

```bash
export ZEPHYR_SDK_INSTALL_DIR=<zephyr-sdk-path>
export ZEPHYR_TOOLCHAIN_VARIANT=zephyr

BOARD=rtl87x3g_watch/rtl8783gbf scripts/build.sh
```

`scripts/build.sh` is a thin wrapper for `west build`; add `-p` for a clean
rebuild. The App image is `applications/bin/app.bin`.

To use another AP, edit `CONFIG_WIFI_DEMO_SSID` and
`CONFIG_WIFI_DEMO_PASSWORD` in `applications/prj.conf` and rebuild.

## 3. Flash

On the RTL8783GBF EVB the single FT232 is shared between download and log.
For download mode hold U2 + U3, then flash:

```bash
cd ..

# 8783G App (0x7009E000)
scripts/flash-linux-app.sh applications/bin/app.bin /dev/ttyUSB0

# z2plus firmware package (userdata1, 0x704D1000)
ADDR=0x704D1000 scripts/flash-linux-app.sh applications/firmware/wifi_fw_img.bin /dev/ttyUSB0
```

Windows:

```bat
scripts\flash-win32-app.bat applications\bin\app.bin COMx
set ADDR=0x704D1000 && scripts\flash-win32-app.bat applications\firmware\wifi_fw_img.bin COMx
```

If the board Flash is blank, flash the runtime first:

```bash
CHIP=RTL8783G scripts/flash-runtime-linux.sh /dev/ttyUSB0
```

Release U2 + U3 and boot normally. The demo connects to the AP (default
`rtk-wifi-demo` / `12345678`) and serves TCP port 5001.

## 4. View log

Put the EVB in log capture mode (release U2 + U3, P2_0 -> FT232 RXD), reset
the board, and capture the log port at **2000000**:

```bash
PORT=/dev/ttyUSB0
stty -F "$PORT" 2000000 cs8 -cstopb -parenb -crtscts -hupcl raw -echo
timeout 20 cat "$PORT" > /tmp/z2demo.raw
python3 scripts/tool/log-tool/rtklog.py /tmp/z2demo.raw applications/bin/app.trace
```

`firmware/app.trace` matches the prebuilt image. On Windows, capture the port
to a file with any serial tool (2000000, 8N1) and run
`python scripts\tool\log-tool\rtklog.py capture.raw applications\bin\app.trace`.
