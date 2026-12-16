# Power module API carried from the watch app. The implementation is not
# ported to the RTL8762D yet.
file(GLOB APP_POWER_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.c")

if(APP_POWER_SOURCES)
    target_sources(app PRIVATE ${APP_POWER_SOURCES})
endif()
target_include_directories(app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
