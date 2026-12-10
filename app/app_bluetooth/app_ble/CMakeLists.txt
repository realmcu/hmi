# GAP callbacks, profile init and the vendor services.
file(GLOB APP_BLE_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.c")
# The ported bring-up files are compiled from the parent directory.
list(FILTER APP_BLE_SOURCES EXCLUDE REGEX "app_ble_(gap_cb|gap_init|gap_msg|profile_init)\\.c$")

target_sources(wristband_app PRIVATE ${APP_BLE_SOURCES})
target_include_directories(wristband_app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

add_subdirectory(private_service)
