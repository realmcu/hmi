# Wall-clock boundary events (15-minute ticks and day rollover) derived from
# the POSIX RTC 1 Hz update callback.
file(GLOB APP_PERIOD_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.c")

if(APP_PERIOD_SOURCES)
    target_sources(app PRIVATE ${APP_PERIOD_SOURCES})
endif()
target_include_directories(app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
