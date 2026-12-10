# Headers of the watch app modules that app_protocol talks to (haptic, god,
# power, ota, media, health types). The implementations are stubs for now:
# app_protocol only needs their APIs to compile and link.
target_include_directories(wristband_app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

file(GLOB APP_COMPAT_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.c")
target_sources(wristband_app PRIVATE ${APP_COMPAT_SOURCES})
