# Haptic module: /dev/motor0 policy for the C18 screenless band.
file(GLOB APP_HAPTIC_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.c")

if(APP_HAPTIC_SOURCES)
    target_sources(app PRIVATE ${APP_HAPTIC_SOURCES})
endif()
target_include_directories(app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
