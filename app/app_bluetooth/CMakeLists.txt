# BLE stack glue and profiles of the watch project (BLE only: the classic
# Bluetooth and audio profiles were dropped for the RTL8762D).
#
# Files already ported to the RTL8762D are always built: the BT task entry and
# the GAP bring-up. The watch glue (ctrl/NUS services) still needs
# -DWRISTBAND_WITH_BT=ON once the BLE stack port exists.
target_sources(wristband_app PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/app_bt_task.c
    ${CMAKE_CURRENT_SOURCE_DIR}/app_ble_ctrl.c
    ${CMAKE_CURRENT_SOURCE_DIR}/app_ota.c
    ${CMAKE_CURRENT_SOURCE_DIR}/app_ble/app_ble_gap_cb.c
    ${CMAKE_CURRENT_SOURCE_DIR}/app_ble/app_ble_gap_init.c
    ${CMAKE_CURRENT_SOURCE_DIR}/app_ble/app_ble_gap_msg.c
    ${CMAKE_CURRENT_SOURCE_DIR}/app_ble/app_ble_profile_init.c
    ${CMAKE_CURRENT_SOURCE_DIR}/app_ble/private_service/app_ble_ctrl_service.c)
target_include_directories(wristband_app PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/app_ble
    ${CMAKE_CURRENT_SOURCE_DIR}/app_ble/private_service
    ${WRISTBAND_PROTOCOL_DIR})

if(WRISTBAND_BLE_LOOPBACK)
    target_compile_definitions(wristband_app PRIVATE WRISTBAND_BLE_LOOPBACK)
endif()

if(WRISTBAND_WITH_BT)
    add_subdirectory(app_ble)
else()
    message(STATUS "app_bluetooth: watch sources skipped (WRISTBAND_WITH_BT=OFF)")
endif()
