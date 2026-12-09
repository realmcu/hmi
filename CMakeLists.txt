cmake_minimum_required(VERSION 3.20)

# ---------------------------------------------------------------------------
# Locations
# ---------------------------------------------------------------------------
set(WRISTBAND_SDK_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../sdk"
    CACHE PATH "RTL8762D SDK root (contains inc/, src/, bin/, tool/)")
get_filename_component(WRISTBAND_SDK_ROOT "${WRISTBAND_SDK_ROOT}" ABSOLUTE)

# Board configuration owned by this application lives in the project root,
# the same layout the HoneyComb honeygui project uses:
#   app.ld, board.h, mem_config.h, otp_config.h, mp.ini
#   firmware/flash_map.h, firmware/flash map.ini, firmware/*.bin
set(WRISTBAND_BOARD_DIR
    "${CMAKE_CURRENT_SOURCE_DIR}"
    CACHE PATH "Board configuration directory")

if(NOT EXISTS "${WRISTBAND_SDK_ROOT}/inc/platform/trace.h")
    message(FATAL_ERROR "SDK not found at ${WRISTBAND_SDK_ROOT}")
endif()

project(wristband LANGUAGES C ASM)

# compile_commands.json for clangd / IDEs
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# ---------------------------------------------------------------------------
# Toolchain options (must match the SDK prebuilt libraries)
# ---------------------------------------------------------------------------
set(MCU_FLAGS -mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard)

set(APP_SOURCES
    ${WRISTBAND_SDK_ROOT}/src/mcu/rtl876x/system_rtl876x.c
    ${WRISTBAND_SDK_ROOT}/src/mcu/rtl876x/stdlib_wrapper.c
    # OTA support is enabled in board.h (SUPPORT_NORMAL_OTA), so the DFU
    # module that system_rtl876x.c calls into is part of the image.
    ${WRISTBAND_SDK_ROOT}/src/dfu/dfu_application.c
    ${WRISTBAND_SDK_ROOT}/src/dfu/dfu_main.c
    ${WRISTBAND_SDK_ROOT}/src/dfu/dfu_task.c
    ${WRISTBAND_SDK_ROOT}/src/platform/dfu_flash.c
    ${WRISTBAND_SDK_ROOT}/src/ble/profile/server/dfu_service.c
    # Keep main.c last: the SDK images start at flash address APP_ADDR with
    # system_rtl876x's user_boot_fw_selection(), and the ROM boot code expects
    # the same layout.
    main.c
)

add_executable(app ${APP_SOURCES})

target_include_directories(app PRIVATE
    ${WRISTBAND_SDK_ROOT}/inc
    ${WRISTBAND_SDK_ROOT}/bin/upperstack_img/upperstack_0_0
    ${WRISTBAND_SDK_ROOT}/inc/app
    ${WRISTBAND_SDK_ROOT}/inc/bluetooth
    ${WRISTBAND_SDK_ROOT}/inc/bluetooth/gap
    ${WRISTBAND_SDK_ROOT}/inc/bluetooth/gap/gap_lib
    ${WRISTBAND_SDK_ROOT}/inc/bluetooth/profile
    ${WRISTBAND_SDK_ROOT}/inc/bluetooth/profile/server
    ${WRISTBAND_SDK_ROOT}/inc/bluetooth/profile/client
    ${WRISTBAND_SDK_ROOT}/inc/os
    ${WRISTBAND_SDK_ROOT}/inc/os/osif
    ${WRISTBAND_SDK_ROOT}/inc/peripheral
    ${WRISTBAND_SDK_ROOT}/inc/platform
    ${WRISTBAND_SDK_ROOT}/src/dfu
    ${WRISTBAND_SDK_ROOT}/src/mcu/peripheral
    ${WRISTBAND_BOARD_DIR}
    ${WRISTBAND_BOARD_DIR}/firmware
)

# Upperstack/OTA images are flashed separately (see bin/default_bin).
target_compile_definitions(app PRIVATE SUPPORT_ALONE_UPPERSTACK_IMG)

target_compile_options(app PRIVATE
    ${MCU_FLAGS}
    -specs=nano.specs
    -std=c99
    -O1
    -Wall
    -ffunction-sections
    -fdata-sections
)

# ---------------------------------------------------------------------------
# Linker script: app.ld needs the C preprocessor (it #includes mem_config.h)
# ---------------------------------------------------------------------------
set(LD_GEN "${CMAKE_CURRENT_BINARY_DIR}/app.ld.gen")

add_custom_command(
    OUTPUT "${LD_GEN}"
    COMMAND ${CMAKE_C_COMPILER} -E -P -x c
            -I ${WRISTBAND_BOARD_DIR}
            -I ${WRISTBAND_BOARD_DIR}/firmware
            ${WRISTBAND_BOARD_DIR}/app.ld
            -o ${LD_GEN}
    DEPENDS "${WRISTBAND_BOARD_DIR}/app.ld"
            "${WRISTBAND_BOARD_DIR}/mem_config.h"
            "${WRISTBAND_BOARD_DIR}/firmware/flash_map.h"
    COMMENT "Preprocessing app.ld"
    VERBATIM
)

# app.ld refers to the startup object by the relative path
# build/startup_rtl876x_gcc.o, so it has to live exactly there.
set(STARTUP_OBJ "${CMAKE_CURRENT_BINARY_DIR}/build/startup_rtl876x_gcc.o")
set(STARTUP_SRC
    "${WRISTBAND_SDK_ROOT}/src/mcu/rtl876x/arm/startup_rtl876x_gcc.s")

add_custom_command(
    OUTPUT "${STARTUP_OBJ}"
    COMMAND ${CMAKE_COMMAND} -E make_directory
            "${CMAKE_CURRENT_BINARY_DIR}/build"
    COMMAND ${CMAKE_C_COMPILER} -x assembler-with-cpp ${MCU_FLAGS}
            -O1 -Wall -ffunction-sections -fdata-sections
            -c "${STARTUP_SRC}" -o "${STARTUP_OBJ}"
    DEPENDS "${STARTUP_SRC}"
    COMMENT "Assembling startup_rtl876x_gcc.s"
    VERBATIM
)

add_custom_target(startup_object DEPENDS "${STARTUP_OBJ}")
add_dependencies(app startup_object)

set_property(TARGET app APPEND PROPERTY LINK_DEPENDS "${LD_GEN}")
add_custom_target(linker_script DEPENDS "${LD_GEN}")
add_dependencies(app linker_script)

# ---------------------------------------------------------------------------
# Link
# ---------------------------------------------------------------------------
set(SDK_BIN "${WRISTBAND_SDK_ROOT}/bin")

target_link_libraries(app PRIVATE
    "${STARTUP_OBJ}"
    "${SDK_BIN}/rom_symbol_gcc.axf"
    "${SDK_BIN}/upperstack_img/upperstack_0_0/gap_utils.a"
    "${SDK_BIN}/rtl8762d_sdk.a"
    -lc
    -lm
    -lnosys
)

target_link_options(app PRIVATE
    ${MCU_FLAGS}
    # The ROM boot code jumps to Reset_Handler -> SystemInit -> main(); newlib's
    # _start/crti/crtn are never used and their orphan .init/.fini sections
    # would land in the heap region of app.ld.
    -nostartfiles
    -T${LD_GEN}
    -Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/${CMAKE_PROJECT_NAME}.map,--cref
    -Wl,--gc-sections
    -Wl,--no-warn-rwx-segments
    -specs=nano.specs
)

set_target_properties(app PROPERTIES
    OUTPUT_NAME "app"
    SUFFIX ".elf"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
)

# ---------------------------------------------------------------------------
# Packaging: elf -> app.bin -> OTA header -> MP image with md5 in the name
# ---------------------------------------------------------------------------
set(BIN_DIR "${CMAKE_CURRENT_BINARY_DIR}/bin")

if(CMAKE_HOST_WIN32)
    set(TOOL_SUFFIX ".exe")
else()
    set(TOOL_SUFFIX "")
endif()

set(PREPEND_HEADER
    "${WRISTBAND_SDK_ROOT}/tool/prepend_header/prepend_header${TOOL_SUFFIX}")
set(MD5_TOOL "${WRISTBAND_SDK_ROOT}/tool/md5/md5${TOOL_SUFFIX}")

add_custom_command(TARGET app POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${BIN_DIR}"
    COMMAND ${CMAKE_OBJCOPY} -O binary -S $<TARGET_FILE:app>
            "${BIN_DIR}/app.bin" --remove-section=App.trace
    COMMAND ${CMAKE_OBJCOPY} -O binary -S $<TARGET_FILE:app>
            "${BIN_DIR}/app.trace" --only-section=App.trace
    COMMAND "${PREPEND_HEADER}" -t app_code -b 9 -p "${BIN_DIR}/app.bin"
            -m 1 -c sha256 -a "${WRISTBAND_SDK_ROOT}/tool/key.json"
            -i "${WRISTBAND_BOARD_DIR}/mp.ini"
    COMMAND "${MD5_TOOL}" "${BIN_DIR}/app_MP.bin"
    COMMENT "Packaging app.bin into MP image"
    VERBATIM
)
