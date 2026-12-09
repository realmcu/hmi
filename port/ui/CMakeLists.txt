# HoneyGUI port: display / input / filesystem glue for the UI engine.
file(GLOB_RECURSE PORT_UI_SOURCES CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_SOURCE_DIR}/*.c")

target_sources(wristband_app PRIVATE ${PORT_UI_SOURCES})
target_include_directories(wristband_app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
