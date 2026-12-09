# Event bus, module registry and the app task: the base every module uses.
file(GLOB APP_CORE_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.c")

target_sources(wristband_app PRIVATE ${APP_CORE_SOURCES})
target_include_directories(wristband_app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
