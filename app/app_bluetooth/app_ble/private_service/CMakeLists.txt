# Vendor GATT services (ctrl / stream / nordic UART).
file(GLOB APP_BLE_SERVICE_SOURCES CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_SOURCE_DIR}/*.c")

target_sources(wristband_app PRIVATE ${APP_BLE_SERVICE_SOURCES})
target_include_directories(wristband_app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
