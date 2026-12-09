# BLE stack glue and profiles of the watch project (BLE only: the classic
# Bluetooth and audio profiles were dropped for the RTL8762D).
#
# Not buildable yet: the sources are written against the RTL87x3G BLE stack
# glue (profile_server_ext.h, app_ota_*, zephyr/kernel.h). Enable with
# -DWRISTBAND_WITH_BT=ON once that port exists.
# Bring-up code that is already ported to the RTL8762D SDK: GAP init plus a
# connectable advertisement (see app_ble/app_ble_adv.c). Always built.
target_sources(wristband_app PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/app_ble/app_ble_adv.c)
target_include_directories(wristband_app PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/app_ble)

if(WRISTBAND_WITH_BT)
    file(GLOB_RECURSE APP_BT_SOURCES CONFIGURE_DEPENDS
         "${CMAKE_CURRENT_SOURCE_DIR}/*.c")
    list(FILTER APP_BT_SOURCES EXCLUDE REGEX "app_ble_adv\\.c$")

    target_sources(wristband_app PRIVATE ${APP_BT_SOURCES})
    target_include_directories(wristband_app PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/app_core
        ${CMAKE_CURRENT_SOURCE_DIR}/app_ble
        ${CMAKE_CURRENT_SOURCE_DIR}/app_ble/private_service
    )
    target_compile_definitions(wristband_app PRIVATE WRISTBAND_WITH_BT)
else()
    message(STATUS "app_bluetooth: skipped (WRISTBAND_WITH_BT=OFF)")
endif()
