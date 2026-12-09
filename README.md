# RTL8762D Wristband

Wristband application for the RTL8762D, built with CMake against the `sdk`
project of this west workspace (`../sdk`). The SDK itself is used as-is: the
application pulls its headers, sources, prebuilt libraries and board
configuration from there.

## Layout

| Path | Content |
| --- | --- |
| `main.c` | application entry |
| `CMakeLists.txt` | build, link and image packaging |
| `cmake/arm-none-eabi.cmake` | cross toolchain (`arm-none-eabi-gcc`) |
| `app.ld` | GNU ld script (preprocessed to `build/app.ld.gen`) |
| `mem_config.h` | RAM split: app global / heap / share cache |
| `board.h` | product feature matrix and DLPS peripheral switches |
| `otp_config.h` | OTA, reboot record, upperstack and log settings |
| `mp.ini` | MP header content used by `prepend_header` |
| `firmware/` | `flash_map.h` + `flash map.ini` and the prebuilt OTA header / patch / fsbl / upperstack images |
| `build/` | generated output, created by CMake |

## Build

Needs the Arm GNU Toolchain (validated with 13.2.rel1), CMake >= 3.20 and Ninja.

```bash
cmake -S . -B build -G Ninja \
      -DCMAKE_TOOLCHAIN_FILE=cmake/arm-none-eabi.cmake \
      -DARM_TOOLCHAIN_DIR="$HOME/.local/arm-gnu/bin"
cmake --build build
```

`ARM_TOOLCHAIN_DIR` can be omitted when `arm-none-eabi-gcc` is on `PATH`.

The board config follows the internal HoneyComb `board/evb_stack_img/honeygui`
project: files sit in the project root, `firmware/flash_map.h` is generated
from `firmware/flash map.ini` (16 Mbit flash, 1 MByte app area, 128 KByte app
data at `0x0092C000`), and `mem_config.h` gives the app 80 KByte of the 144
KByte data RAM.

`app.ld` is run through the C preprocessor (it includes `mem_config.h` and
`firmware/flash_map.h`), producing `build/app.ld.gen`, which is passed to
`-T`. Override the config directory with `-DWRISTBAND_BOARD_DIR=<dir>`.

## Output

| File | Content |
| --- | --- |
| `build/app.elf` | linked application |
| `build/wristband.map` | linker map |
| `build/bin/app.bin` | image with OTA header (`app_code`, sha256) |
| `build/bin/app.trace` | trace section extracted from the image |
| `build/bin/app_MP_*.bin` | MP tool image, MD5 in the file name |

The image is flashed like the SDK examples: `app_MP_*.bin` through the Realtek
MP tool, together with the matching upperstack / OTA header / patch images from
`sdk/bin/default_bin` and `sdk/bin/upperstack_img`.
