# RTL8762D Wristband

Wristband application for the RTL8762D, built with CMake against the `sdk`
project of this west workspace (`../sdk`). The SDK itself is used as-is: the
application pulls its headers, sources, prebuilt libraries and board
configuration from there.

## Layout

| Path | Content |
| --- | --- |
| `CMakeLists.txt` | project setup, linker script generation, link and packaging |
| `app/` | application layer: `app_core/` (event bus, registry, app task), `app_bluetooth/`, `app_protocol/`, and the module APIs `app_haptic/`, `app_health/`, `app_power/` |
| `port/` | board/product ports: `flashdb/`, `posix/` |
| `main.c` | application entry |
| `platform/` | SDK glue: system init, newlib stubs, DFU module |
| `cmake/arm-none-eabi.cmake` | cross toolchain (`arm-none-eabi-gcc`) |
| `app.ld` | GNU ld script (preprocessed to `build/app.ld.gen`) |
| `mem_config.h` | RAM split: app global / heap / share cache |
| `board.h` | product hardware profile and the OTA / BLE switches the SDK includes |
| `otp_config.h` | platform, OTA timeout, upperstack and log settings |
| `mp.ini` | MP header content used by `prepend_header` |
| `tools/` | helper scripts (`build.sh`) and `tools/firmware/` (flash map + prebuilt OTA header / patch / fsbl / upperstack images) |
| `build/` | generated output, created by CMake |

Every directory owns its `CMakeLists.txt`: `platform/` builds the SDK glue as
`wristband_platform`, `app/` builds `wristband_app`, and any sub-directory of
`app/` that provides a `CMakeLists.txt` is added automatically, so a new module
is just a new directory. `wristband_common` carries the shared compile flags,
the RTL8762D OSIF define and the SDK include paths.

`app_bluetooth/`, `app_protocol/` and everything under `port/` come from the
RTL87x3G watch project. They are carried in the tree as the starting point for
the port but are not compiled yet: enable them with
`-DWRISTBAND_WITH_BT=ON` / `-DWRISTBAND_WITH_PORT=ON` once the RTL8762D BLE
stack (and, for `port/`, the FlashDB / device drivers) exist.

## Build

Needs the Arm GNU Toolchain (validated with 13.2.rel1), CMake >= 3.20 and Ninja.
The TFLite Micro / CMSIS-NN static libraries must be built once (or whenever
the pinned third-party sources change) before the application itself:

```bash
cmake -S cmake/tflm_m4 -B build/tflm_m4 -G Ninja \
      -DCMAKE_TOOLCHAIN_FILE="$PWD/cmake/tflm_m4/arm-none-eabi.cmake" \
      -DTFLM_THIRD_PARTY_ROOT="$PWD/../third_party" \
      -DPINCH_TFLM_CMSIS_NN=ON
cmake --build build/tflm_m4 --target tflm_micro
```

```bash
./tools/build.sh            # configure (if needed), build, print the image path
./tools/build.sh rebuild    # remove build/ first
./tools/build.sh clean      # remove build/ only
```

The script is a thin wrapper around CMake; the equivalent manual steps are:

```bash
cmake -S . -B build -G Ninja \
      -DCMAKE_TOOLCHAIN_FILE=cmake/arm-none-eabi.cmake \
      -DARM_TOOLCHAIN_DIR="$HOME/.local/arm-gnu/bin"
cmake --build build
```

`ARM_TOOLCHAIN_DIR` can be omitted when `arm-none-eabi-gcc` is on `PATH`.

The board config follows the internal HoneyComb `board/evb_stack_img/honeygui`
project and the C18 400K flash layout: files sit in the project root,
`tools/firmware/flash_map.h` is generated from `tools/firmware/flash map.ini`
(8 MByte flash, 400 KByte app area, 16 KByte FTL, 400 KByte OTA tmp and 128 KByte
app data at `0x008FA000`), and `mem_config.h` gives the app 71 KByte of the
144 KByte data RAM.

`app.ld` is run through the C preprocessor (it includes `mem_config.h` and
`tools/firmware/flash_map.h`), producing `build/app.ld.gen`, which is passed to
`-T`. `APP_GLOBAL_SIZE` reserves 71 KByte for application globals and leaves
about 41 KByte for the OSIF heap used by task stacks. Override the config
directory with `-DWRISTBAND_BOARD_DIR=<dir>`.

## Version and release

`mp.ini` (`Version=major.minor.revision.build`) is the version source. CMake
generates `build/generated_include/version.h` from it, using the current git
commit as `VERSION_GCID`, and shadows `sdk/inc/platform/version.h` so the image
header, boot log and `wristband_MP_*` file name agree.

GitHub release tags use `wristband-v<major>.<minor>.<patch>` (for example
`Version=1.8.2.31` is released as `wristband-v1.8.2`). Pushing such a tag runs
`.github/workflows/release.yml`, which builds from the GitHub manifest
`wristband/rtl8762d-wristband-github.yml` and uploads the firmware zip to the
GitHub release.

## Output

| File | Content |
| --- | --- |
| `build/wristband.elf` | linked application |
| `build/wristband.map` | linker map |
| `build/bin/wristband.bin` | image with OTA header (`app_code`, sha256) |
| `build/bin/wristband.trace` | trace section extracted from the image |
| `build/bin/wristband_MP_*.bin` | MP tool image, MD5 in the file name |

每次重新链接生成镜像时会先清空 `build/bin/`，再写入本次构建的产物，因此不会累积旧的 bin。

The image is flashed like the SDK examples: `wristband_MP_*.bin` through the Realtek
MP tool, together with the matching upperstack / OTA header / patch images from
`sdk/bin/default_bin` and `sdk/bin/upperstack_img`.
