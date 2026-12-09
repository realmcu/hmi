# Watch L2 command protocol (watch_l2_*) on top of honey_protocol.
#
# Needs the BLE transport (app_bluetooth) and FlashDB, so it follows the same
# switch. Enable with -DWRISTBAND_WITH_BT=ON once those are ported.
if(WRISTBAND_WITH_BT)
    file(GLOB APP_L2_SOURCES CONFIGURE_DEPENDS
         "${CMAKE_CURRENT_SOURCE_DIR}/*.c")

    target_sources(wristband_app PRIVATE ${APP_L2_SOURCES})
    target_include_directories(wristband_app PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
    )
    target_link_libraries(wristband_app PUBLIC honey_protocol)
    target_compile_definitions(wristband_app PRIVATE WRISTBAND_WITH_BT)
else()
    message(STATUS "app_protocol: skipped (WRISTBAND_WITH_BT=OFF)")
endif()
