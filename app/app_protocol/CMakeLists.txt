# Watch L2 command protocol (watch_l2_*) on top of honey_protocol; the BLE
# transport is app_ble_ctrl, the KV store is FlashDB.
file(GLOB APP_L2_SOURCES CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_SOURCE_DIR}/*.c")

target_sources(wristband_app PRIVATE ${APP_L2_SOURCES})
target_include_directories(wristband_app PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)
target_link_libraries(wristband_app PUBLIC honey_protocol flashdb posix_device
                      posix_port_rtc)
