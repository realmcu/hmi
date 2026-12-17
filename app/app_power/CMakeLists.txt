# Power module: battery gauge (ADC P2_5) and charger state (ADC P2_1) of the
# C18 wristband.
file(GLOB APP_POWER_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.c")

if(APP_POWER_SOURCES)
    target_sources(app PRIVATE ${APP_POWER_SOURCES})
endif()
target_include_directories(app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
