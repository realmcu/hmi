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

project(wristband LANGUAGES C CXX ASM)

# ---------------------------------------------------------------------------
# Firmware version
#
# mp.ini is the single source of truth for the release version.  The SDK
# keeps its own inc/platform/version.h, so generate a shadow copy first in the
# include path: the image header, boot log and MP/MD5 image name all then use
# the same version (including the application commit ID).
# ---------------------------------------------------------------------------
set(WRISTBAND_VERSION "" CACHE STRING "Firmware version (defaults to Version= in mp.ini)")
if(NOT WRISTBAND_VERSION)
    file(STRINGS "${WRISTBAND_BOARD_DIR}/mp.ini" _mp_version_line
         REGEX "^[ \t]*Version[ \t]*=[ \t]*[0-9]+\\.[0-9]+\\.[0-9]+\\.[0-9]+[ \t\r]*$")
    if(NOT _mp_version_line)
        message(FATAL_ERROR "mp.ini has no Version=major.minor.revision.build entry")
    endif()
    string(REGEX REPLACE "^[^=]*=[ \t]*([0-9.]+).*$" "\\1" WRISTBAND_VERSION "${_mp_version_line}")
endif()

string(REPLACE "." ";" _wristband_ver_parts "${WRISTBAND_VERSION}")
list(LENGTH _wristband_ver_parts _wristband_ver_len)
if(NOT _wristband_ver_len EQUAL 4)
    message(FATAL_ERROR "WRISTBAND_VERSION must be major.minor.revision.build, got '${WRISTBAND_VERSION}'")
endif()
list(GET _wristband_ver_parts 0 _wristband_ver_major)
list(GET _wristband_ver_parts 1 _wristband_ver_minor)
list(GET _wristband_ver_parts 2 _wristband_ver_revision)
list(GET _wristband_ver_parts 3 _wristband_ver_build)
foreach(_wristband_part IN ITEMS _wristband_ver_major _wristband_ver_minor
                               _wristband_ver_revision _wristband_ver_build)
    if(NOT ${_wristband_part} MATCHES "^[0-9]+$")
        message(FATAL_ERROR "WRISTBAND_VERSION component is not numeric: '${WRISTBAND_VERSION}'")
    endif()
endforeach()
if(_wristband_ver_major GREATER 255 OR _wristband_ver_minor GREATER 255
   OR _wristband_ver_revision GREATER 255)
    message(FATAL_ERROR "WRISTBAND_VERSION major/minor/revision must fit in 8 bits: '${WRISTBAND_VERSION}'")
endif()
math(EXPR _wristband_ver_build_wrapped "${_wristband_ver_build} % 32")
if(NOT _wristband_ver_build EQUAL _wristband_ver_build_wrapped)
    message(FATAL_ERROR
        "WRISTBAND_VERSION build component ${_wristband_ver_build} does not fit in the 5-bit image header field (0..31)")
endif()

find_package(Git QUIET)
set(WRISTBAND_GCID "" CACHE STRING "8-hex-digit VERSION_GCID (defaults to git HEAD)")
if(NOT WRISTBAND_GCID)
    if(GIT_FOUND)
        execute_process(
            COMMAND "${GIT_EXECUTABLE}" -C "${CMAKE_CURRENT_SOURCE_DIR}" rev-parse --short=8 HEAD
            OUTPUT_VARIABLE _wristband_git_gcid
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
            RESULT_VARIABLE _wristband_git_rc)
        if(_wristband_git_rc EQUAL 0 AND _wristband_git_gcid MATCHES "^[0-9a-fA-F]+$")
            string(LENGTH "${_wristband_git_gcid}" _wristband_git_gcid_len)
        else()
            set(_wristband_git_gcid_len 0)
        endif()
        if(_wristband_git_gcid_len EQUAL 8)
            set(WRISTBAND_GCID "${_wristband_git_gcid}")
        endif()
    endif()
endif()
if(NOT WRISTBAND_GCID)
    set(WRISTBAND_GCID "b2812c5a")
endif()
string(TOLOWER "${WRISTBAND_GCID}" WRISTBAND_GCID)

# Use the commit date instead of the wall clock so repeated builds of the same
# commit are byte-identical.
set(_wristband_build_time "unknown")
if(GIT_FOUND)
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" -C "${CMAKE_CURRENT_SOURCE_DIR}" show -s --format=%ci HEAD
        OUTPUT_VARIABLE _wristband_build_time
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
        RESULT_VARIABLE _wristband_time_rc)
    if(NOT _wristband_time_rc EQUAL 0 OR NOT _wristband_build_time)
        set(_wristband_build_time "unknown")
    endif()
endif()

set(WRISTBAND_GENERATED_INCLUDE_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated_include")
file(MAKE_DIRECTORY "${WRISTBAND_GENERATED_INCLUDE_DIR}")
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/version.h.in"
    "${WRISTBAND_GENERATED_INCLUDE_DIR}/version.h"
    @ONLY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
             "${WRISTBAND_BOARD_DIR}/mp.ini")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS ON)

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

set(WRISTBAND_CXX_COMPILE_OPTIONS
    ${WRISTBAND_MCU_FLAGS}
    -specs=nano.specs
    -std=gnu++17
    -O1
    -Wall
    -Wno-unused-parameter
    -ffunction-sections
    -fdata-sections
    -fno-exceptions
    -fno-rtti
    -fno-threadsafe-statics
    -fno-use-cxa-atexit
    -fno-unwind-tables
    -fno-asynchronous-unwind-tables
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
target_compile_options(wristband_common INTERFACE
    "$<$<COMPILE_LANGUAGE:C>:${WRISTBAND_COMPILE_OPTIONS}>"
    "$<$<COMPILE_LANGUAGE:CXX>:${WRISTBAND_CXX_COMPILE_OPTIONS}>"
)
target_compile_definitions(wristband_common INTERFACE REALTEK_OSIF_NO_NAME_ARGS)
target_link_libraries(wristband_common INTERFACE wristband_platform)

# ---------------------------------------------------------------------------
# TFLite Micro + CMSIS-NN (prebuilt libraries for Cortex-M4F hard-float).
# Build with cmake/tflm_m4 before configuring this project:
#   cmake -S cmake/tflm_m4 -B build/tflm_m4 -G Ninja \
#         -DCMAKE_TOOLCHAIN_FILE=$PWD/cmake/tflm_m4/arm-none-eabi.cmake \
#         -DTFLM_THIRD_PARTY_ROOT=$PWD/../third_party \
#         -DPINCH_TFLM_CMSIS_NN=ON
#   cmake --build build/tflm_m4 --target tflm_micro
# ---------------------------------------------------------------------------
set(WRISTBAND_THIRD_PARTY_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../third_party"
    CACHE PATH "Third-party sources and prebuilt libraries")
set(WRISTBAND_TFLM_BUILD_DIR "${CMAKE_BINARY_DIR}/tflm_m4"
    CACHE PATH "Prebuilt TFLite Micro build directory")
set(WRISTBAND_TFLM_LIB "${WRISTBAND_TFLM_BUILD_DIR}/tflite-micro/libtflm_micro.a")
set(WRISTBAND_CMSIS_NN_LIB "${WRISTBAND_TFLM_BUILD_DIR}/cmsis-nn/libcmsis-nn.a")

if(EXISTS "${WRISTBAND_TFLM_LIB}" AND EXISTS "${WRISTBAND_CMSIS_NN_LIB}")
    add_library(tflm_micro INTERFACE)
    target_include_directories(tflm_micro INTERFACE
        "${WRISTBAND_THIRD_PARTY_DIR}/tflite-micro"
        "${WRISTBAND_THIRD_PARTY_DIR}/flatbuffers/include"
        "${WRISTBAND_THIRD_PARTY_DIR}/cmsis-nn/Include"
        "${WRISTBAND_THIRD_PARTY_DIR}/cmsis/CMSIS/Core/Include"
    )
    target_compile_definitions(tflm_micro INTERFACE
        FLATBUFFERS_LOCALE_INDEPENDENT=0
        FLATBUFFERS_PREFER_PRINTF=1
        TFLITE_SINGLE_ROUNDING=1
        TFLM_REMOVE_VIRTUAL_DELETE
        TF_LITE_MCU_DEBUG_LOG
        TF_LITE_STRIP_ERROR_STRINGS
        KERNELS_OPTIMIZED_FOR_SIZE
        ARM_NN_ENABLE_AOT=0
        ARM_NN_ENABLE_F16=0
        ARM_NN_ENABLE_F32=0
        CMSIS_NN
        CMSIS_NN_USE_SINGLE_ROUNDING=1
    )
    target_link_libraries(tflm_micro INTERFACE
        "${WRISTBAND_TFLM_LIB}"
        "${WRISTBAND_CMSIS_NN_LIB}"
    )
    add_library(tflm::micro ALIAS tflm_micro)
else()
    message(FATAL_ERROR
        "Prebuilt TFLite Micro libraries not found under "
        "${WRISTBAND_TFLM_BUILD_DIR}; build cmake/tflm_m4 first")
endif()

add_subdirectory(app)
add_subdirectory(port)

if(EXISTS "${WRISTBAND_PROTOCOL_DIR}/honey_protocol.c")
    add_library(honey_protocol STATIC
        ${WRISTBAND_PROTOCOL_DIR}/honey_protocol.c
        ${WRISTBAND_PROTOCOL_DIR}/honey_protocol_task.c
        ${WRISTBAND_PROTOCOL_DIR}/honey_log_stream.c
    )
    target_include_directories(honey_protocol PUBLIC ${WRISTBAND_PROTOCOL_DIR})
    target_link_libraries(honey_protocol PUBLIC wristband_common)
else()
    message(STATUS "honey_protocol: not found in ${WRISTBAND_PROTOCOL_DIR}")
endif()

# gsensor-algorithm (west project): pedometer / gesture / sleep algorithms fed
# by app_health's worker. Same component the watch-360360 health module uses.
set(WRISTBAND_GSENSOR_ALGO_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../gsensor-algorithm"
    CACHE PATH "gsensor-algorithm project directory")
file(GLOB WRISTBAND_GSA_SOURCES CONFIGURE_DEPENDS
     "${WRISTBAND_GSENSOR_ALGO_DIR}/src/*.c")
if(WRISTBAND_GSA_SOURCES)
    add_library(gsensor_algorithm STATIC ${WRISTBAND_GSA_SOURCES})
    target_include_directories(gsensor_algorithm PUBLIC
        ${WRISTBAND_GSENSOR_ALGO_DIR}/include
        ${WRISTBAND_GSENSOR_ALGO_DIR}/src)
    target_compile_options(gsensor_algorithm PRIVATE ${WRISTBAND_COMPILE_OPTIONS})
    target_link_libraries(app PRIVATE gsensor_algorithm)
else()
    message(FATAL_ERROR "gsensor-algorithm: no sources found under ${WRISTBAND_GSENSOR_ALGO_DIR}/src")
endif()

# FlashDB (west project) with the FAL port in port/flashdb.
set(WRISTBAND_FLASHDB_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../FlashDB"
    CACHE PATH "FlashDB project directory")

set(WRISTBAND_POSIX_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../posix"
    CACHE PATH "POSIX device layer project directory")

if(EXISTS "${WRISTBAND_FLASHDB_DIR}/src/fdb.c")
    add_library(flashdb STATIC
        ${WRISTBAND_FLASHDB_DIR}/src/fdb.c
        ${WRISTBAND_FLASHDB_DIR}/src/fdb_kvdb.c
        ${WRISTBAND_FLASHDB_DIR}/src/fdb_tsdb.c
        ${WRISTBAND_FLASHDB_DIR}/src/fdb_utils.c
        ${WRISTBAND_FLASHDB_DIR}/src/bf/fdb_bf.c
        ${WRISTBAND_FLASHDB_DIR}/port/fal/src/fal.c
        ${WRISTBAND_FLASHDB_DIR}/port/fal/src/fal_flash.c
        ${WRISTBAND_FLASHDB_DIR}/port/fal/src/fal_partition.c
        ${CMAKE_CURRENT_SOURCE_DIR}/port/flashdb/fal_flash_rtk_port.c
        ${CMAKE_CURRENT_SOURCE_DIR}/port/flashdb/fal_log_rtk.c
        ${CMAKE_CURRENT_SOURCE_DIR}/port/flashdb/flashdb_registry.c
    )
    target_include_directories(flashdb PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/port/flashdb
        ${WRISTBAND_BOARD_DIR}/tools
        ${WRISTBAND_BOARD_DIR}/tools/firmware
        ${WRISTBAND_FLASHDB_DIR}/inc
        ${WRISTBAND_FLASHDB_DIR}/port/fal/inc
        ${WRISTBAND_POSIX_DIR}/include
        ${WRISTBAND_POSIX_DIR}/include/ioctls
        ${WRISTBAND_SDK_ROOT}/inc
        ${WRISTBAND_SDK_ROOT}/inc/platform
        ${WRISTBAND_SDK_ROOT}/inc/os
        ${WRISTBAND_SDK_ROOT}/inc/app
        ${WRISTBAND_SDK_ROOT}/src/dfu
    )
    target_compile_definitions(flashdb PRIVATE FAL_PRINTF=fal_rtk_printf)
    target_compile_options(flashdb PRIVATE ${WRISTBAND_COMPILE_OPTIONS})
else()
    message(STATUS "FlashDB: not found in ${WRISTBAND_FLASHDB_DIR}")
endif()

# POSIX device layer core (used by app_protocol to set the time).
if(EXISTS "${WRISTBAND_POSIX_DIR}/core/posix_device.c")
    add_library(posix_device STATIC
        ${WRISTBAND_POSIX_DIR}/core/posix_device.c
        ${WRISTBAND_POSIX_DIR}/core/posix_init.c
    )
    target_include_directories(posix_device PUBLIC
        ${WRISTBAND_POSIX_DIR}/include
        ${WRISTBAND_POSIX_DIR}/include/ioctls
    )
    target_compile_options(posix_device PRIVATE ${WRISTBAND_COMPILE_OPTIONS})
else()
    message(STATUS "posix: not found in ${WRISTBAND_POSIX_DIR}")
endif()

if(TARGET flashdb AND TARGET posix_device)
    target_link_libraries(flashdb PUBLIC posix_device)
endif()

# POSIX device ports of this product: /dev/rtc0 on the RTL8762D RTC
# peripheral (24-bit counter + prescaler, wrapped as a wall clock).
if(TARGET posix_device)
    add_library(posix_port_rtc STATIC
        ${CMAKE_CURRENT_SOURCE_DIR}/port/posix/posix_port_rtc.c
        ${CMAKE_CURRENT_SOURCE_DIR}/port/posix/posix_port.c
        ${CMAKE_CURRENT_SOURCE_DIR}/port/posix/posix_port_os.c
        ${CMAKE_CURRENT_SOURCE_DIR}/port/posix/posix_port_adc.c
        ${CMAKE_CURRENT_SOURCE_DIR}/port/posix/posix_port_spi.c
        ${CMAKE_CURRENT_SOURCE_DIR}/port/posix/posix_port_i2c.c
        ${CMAKE_CURRENT_SOURCE_DIR}/port/posix/posix_port_gpio.c
        ${CMAKE_CURRENT_SOURCE_DIR}/port/posix/posix_port_pwm.c
        ${CMAKE_CURRENT_SOURCE_DIR}/port/posix/posix_port_motor.c
        ${CMAKE_CURRENT_SOURCE_DIR}/port/posix/posix_port_uart.c
        ${WRISTBAND_SDK_ROOT}/src/mcu/peripheral/rtl876x_rtc.c
        ${WRISTBAND_SDK_ROOT}/src/mcu/peripheral/rtl876x_adc.c
        ${WRISTBAND_SDK_ROOT}/src/mcu/peripheral/rtl876x_spi.c
        ${WRISTBAND_SDK_ROOT}/src/mcu/peripheral/rtl876x_i2c.c
        ${WRISTBAND_SDK_ROOT}/src/mcu/peripheral/rtl876x_gpio.c
        ${WRISTBAND_SDK_ROOT}/src/mcu/peripheral/rtl876x_pinmux.c
        ${WRISTBAND_SDK_ROOT}/src/mcu/peripheral/rtl876x_rcc.c
        ${WRISTBAND_SDK_ROOT}/src/mcu/peripheral/rtl876x_tim.c
        ${WRISTBAND_SDK_ROOT}/src/mcu/peripheral/rtl876x_uart.c
    )
    target_include_directories(posix_port_rtc PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/port/posix
    )
    target_link_libraries(posix_port_rtc PUBLIC posix_device wristband_platform
                          ${WRISTBAND_SDK_ROOT}/bin/adc.a)
    target_compile_options(posix_port_rtc PRIVATE ${WRISTBAND_COMPILE_OPTIONS})
endif()

# Application entry stays in the project root. It is a library rather than an
# executable source so it is linked after wristband_platform, which keeps
# user_boot_fw_selection() as the first function of FLASH_TEXT.
add_library(wristband_main STATIC main.c)
target_include_directories(wristband_main PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/app/app_core)
target_link_libraries(wristband_main PUBLIC wristband_common)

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
    # libnosys' _sbrk provides the newlib heap; force it before TFLM libs pull
    # libc's reentrant malloc via nano-svfprintf.
    -Wl,--undefined=_sbrk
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
    OUTPUT_NAME "wristband"
    SUFFIX ".elf"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
)

# ---------------------------------------------------------------------------
# Packaging: elf -> wristband.bin -> OTA header -> MP image with md5 in the name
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
    # Start from a clean bin directory so each build only keeps its own images.
    COMMAND ${CMAKE_COMMAND} -E remove_directory "${BIN_DIR}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${BIN_DIR}"
    COMMAND ${CMAKE_OBJCOPY} -O binary -S $<TARGET_FILE:app>
            "${BIN_DIR}/wristband.bin" --remove-section=App.trace
            --remove-section=.rodata.pinch_model
    COMMAND ${CMAKE_OBJCOPY} -O binary -S $<TARGET_FILE:app>
            "${BIN_DIR}/wristband.trace" --only-section=App.trace
    COMMAND ${CMAKE_OBJCOPY} -O binary -S $<TARGET_FILE:app>
            "${BIN_DIR}/pinch_model.bin" --only-section=.rodata.pinch_model
    COMMAND "${PREPEND_HEADER}" -t app_code -b 9 -p "${BIN_DIR}/wristband.bin"
            -m 1 -c sha256 -a "${WRISTBAND_SDK_ROOT}/tool/key.json"
            -i "${WRISTBAND_BOARD_DIR}/mp.ini"
    COMMAND "${MD5_TOOL}" "${BIN_DIR}/wristband_MP.bin"
    COMMAND "${PREPEND_HEADER}" -t userdata2 -b 9 -p "${BIN_DIR}/pinch_model.bin"
            -m 1 -c sha256 -a "${WRISTBAND_SDK_ROOT}/tool/key.json"
            -i "${WRISTBAND_BOARD_DIR}/mp_userdata2.ini"
    COMMENT "Packaging wristband and USER_DATA2 model images"
    VERBATIM
)
