# Health module API carried from the watch app for app_protocol. Only the
# shared value types exist on the RTL8762D so far.
file(GLOB APP_HEALTH_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.c")

if(APP_HEALTH_SOURCES)
    target_sources(app PRIVATE ${APP_HEALTH_SOURCES})
endif()
target_include_directories(app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
