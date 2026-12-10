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
#   tools/firmware/flash_map.h, tools/firmware/flash map.ini, tools/firmware/*.bin
set(WRISTBAND_BOARD_DIR
    "${CMAKE_CURRENT_SOURCE_DIR}"
    CACHE PATH "Board configuration directory")

# honey_protocol lives in the west `protocol` project, next to this one.
set(WRISTBAND_PROTOCOL_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../protocol"
    CACHE PATH "honey_protocol project directory")

if(NOT EXISTS "${WRISTBAND_SDK_ROOT}/inc/platform/trace.h")
    message(FATAL_ERROR "SDK not found at ${WRISTBAND_SDK_ROOT}")
endif()

project(wristband LANGUAGES C ASM)

# compile_commands.json for clangd / IDEs
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# app_bluetooth / app_protocol are carried in the tree but only build once the
# RTL8762D BLE stack port exists.
option(WRISTBAND_WITH_BT "Build the app_bluetooth and app_protocol modules" OFF)

# port/ carries the board/product ports (flashdb, posix, ui) for the shared
# modules; they are reference material until the RTL8762D port exists.
option(WRISTBAND_WITH_PORT "Build the port/ modules" OFF)

# Debug aid: echo CMD writes back on the EVENT notification (BLE only).
option(WRISTBAND_BLE_LOOPBACK "Echo CMD writes back on EVENT" OFF)

# ---------------------------------------------------------------------------
# Compile settings shared by every target in this tree
# ---------------------------------------------------------------------------
set(WRISTBAND_MCU_FLAGS -mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard)
set(WRISTBAND_COMPILE_OPTIONS
    ${WRISTBAND_MCU_FLAGS}
    -specs=nano.specs
    -std=c99
    -O1
    -Wall
    -ffunction-sections
    -fdata-sections
)

# ---------------------------------------------------------------------------
# Targets: one CMakeLists.txt per directory
#   platform/  SDK glue: system init, newlib stubs, DFU module
#   app/       application layer and the project's own business modules
# ---------------------------------------------------------------------------
# CMake wants at least one source for an executable. This placeholder has no
# code, so the first section of FLASH_TEXT still comes from the SDK's
# system_rtl876x.c (user_boot_fw_selection), which is the layout the official
# images use.
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/placeholder.c"
     "/* generated: real sources live in the libraries below */\n")
add_executable(app "${CMAKE_CURRENT_BINARY_DIR}/placeholder.c")

add_subdirectory(platform)

# Anything linking this interface compiles with the project flags and the
# RTL8762D OSIF quirk (os_sem_create/os_msg_queue_create take no debug name).
add_library(wristband_common INTERFACE)
target_compile_options(wristband_common INTERFACE ${WRISTBAND_COMPILE_OPTIONS})
target_compile_definitions(wristband_common INTERFACE REALTEK_OSIF_NO_NAME_ARGS)
target_link_libraries(wristband_common INTERFACE wristband_platform)

add_subdirectory(app)
add_subdirectory(port)

if(EXISTS "${WRISTBAND_PROTOCOL_DIR}/honey_protocol.c")
    add_library(honey_protocol STATIC
        ${WRISTBAND_PROTOCOL_DIR}/honey_protocol.c
        ${WRISTBAND_PROTOCOL_DIR}/honey_protocol_task.c
    )
    target_include_directories(honey_protocol PUBLIC ${WRISTBAND_PROTOCOL_DIR})
    target_link_libraries(honey_protocol PUBLIC wristband_common)
else()
    message(STATUS "honey_protocol: not found in ${WRISTBAND_PROTOCOL_DIR}")
endif()

# Application entry stays in the project root. It is a library rather than an
# executable source so it is linked after wristband_platform, which keeps
# user_boot_fw_selection() as the first function of FLASH_TEXT.
add_library(wristband_main STATIC main.c)
target_link_libraries(wristband_main PUBLIC wristband_common wristband_app)

# ---------------------------------------------------------------------------
# Linker script: app.ld needs the C preprocessor (it #includes mem_config.h)
# ---------------------------------------------------------------------------
set(LD_GEN "${CMAKE_CURRENT_BINARY_DIR}/app.ld.gen")

add_custom_command(
    OUTPUT "${LD_GEN}"
    COMMAND ${CMAKE_C_COMPILER} -E -P -x c
            -I ${WRISTBAND_BOARD_DIR}
            -I ${WRISTBAND_BOARD_DIR}/tools
            -I ${WRISTBAND_BOARD_DIR}/tools/firmware
            ${WRISTBAND_BOARD_DIR}/app.ld
            -o ${LD_GEN}
    DEPENDS "${WRISTBAND_BOARD_DIR}/app.ld"
            "${WRISTBAND_BOARD_DIR}/mem_config.h"
            "${WRISTBAND_BOARD_DIR}/tools/firmware/flash_map.h"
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
    COMMAND ${CMAKE_C_COMPILER} -x assembler-with-cpp ${WRISTBAND_MCU_FLAGS}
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
    wristband_platform
    wristband_app
    wristband_main
    # Pulled after the libraries so the first section of FLASH_TEXT still comes
    # from system_rtl876x.c (user_boot_fw_selection), as in the official images.
    "${STARTUP_OBJ}"
    "${SDK_BIN}/rom_symbol_gcc.axf"
    "${SDK_BIN}/upperstack_img/upperstack_0_0/gap_utils.a"
    "${SDK_BIN}/rtl8762d_sdk.a"
    -lc
    -lm
    -lnosys
)

target_link_options(app PRIVATE
    ${WRISTBAND_MCU_FLAGS}
    # Keep SystemInit referenced before wristband_platform is scanned.
    -Wl,--undefined=SystemInit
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
