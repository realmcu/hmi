# Haptic module API carried from the watch app for app_protocol. The
# implementation is not ported to the RTL8762D yet.
file(GLOB APP_HAPTIC_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.c")

if(APP_HAPTIC_SOURCES)
    target_sources(app PRIVATE ${APP_HAPTIC_SOURCES})
endif()
target_include_directories(app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
