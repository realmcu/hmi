# Vendor GATT services (ctrl / stream / nordic UART).
file(GLOB APP_BLE_SERVICE_SOURCES CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_SOURCE_DIR}/*.c")
# app_ble_ctrl_service.c is already ported and compiled from the parent.
list(FILTER APP_BLE_SERVICE_SOURCES EXCLUDE REGEX "app_ble_ctrl_service\\.c$")

target_sources(wristband_app PRIVATE ${APP_BLE_SERVICE_SOURCES})
target_include_directories(wristband_app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
