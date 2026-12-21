# Thin semantic layer over the FlashDB KV store (skeleton, matches watch).
file(GLOB APP_SETTING_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.c")

if(APP_SETTING_SOURCES)
    target_sources(app PRIVATE ${APP_SETTING_SOURCES})
endif()
target_include_directories(app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
