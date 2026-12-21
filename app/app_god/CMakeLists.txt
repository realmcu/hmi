# God-mode ("god view") system-config writer used by the L2 god-mode command.
file(GLOB APP_GOD_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.c")

if(APP_GOD_SOURCES)
    target_sources(app PRIVATE ${APP_GOD_SOURCES})
endif()
target_include_directories(app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
