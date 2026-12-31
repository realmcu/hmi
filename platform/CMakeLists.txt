# SDK glue: platform bring-up, newlib stubs and the DFU module that board.h
# enables through SUPPORT_NORMAL_OTA.
add_library(wristband_platform STATIC
    ${WRISTBAND_SDK_ROOT}/src/mcu/rtl876x/system_rtl876x.c
    ${WRISTBAND_SDK_ROOT}/src/mcu/rtl876x/stdlib_wrapper.c
    ${WRISTBAND_SDK_ROOT}/src/dfu/dfu_application.c
    ${WRISTBAND_SDK_ROOT}/src/dfu/dfu_main.c
    ${WRISTBAND_SDK_ROOT}/src/dfu/dfu_task.c
    ${WRISTBAND_SDK_ROOT}/src/platform/dfu_flash.c
    ${WRISTBAND_SDK_ROOT}/src/ble/profile/server/dfu_service.c
    ${WRISTBAND_SDK_ROOT}/src/ble/profile/server/ota_service.c
)

target_include_directories(wristband_platform PUBLIC
    ${WRISTBAND_GENERATED_INCLUDE_DIR}
    ${WRISTBAND_SDK_ROOT}/inc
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
    ${WRISTBAND_SDK_ROOT}/bin/upperstack_img/upperstack_0_0
    ${WRISTBAND_BOARD_DIR}
    ${WRISTBAND_BOARD_DIR}/tools
    ${WRISTBAND_BOARD_DIR}/tools/firmware
)

# Upperstack/OTA images are flashed separately (see bin/default_bin).
target_compile_definitions(wristband_platform PUBLIC SUPPORT_ALONE_UPPERSTACK_IMG)

target_compile_options(wristband_platform PRIVATE ${WRISTBAND_COMPILE_OPTIONS})
