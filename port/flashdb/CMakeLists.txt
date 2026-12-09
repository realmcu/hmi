# FlashDB FAL port: targets the RTL87x3G flash controller (fmc_api.h) and needs
# the FlashDB library, which this workspace does not mount yet.
file(GLOB_RECURSE PORT_FLASHDB_SOURCES CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_SOURCE_DIR}/*.c")

target_sources(wristband_app PRIVATE ${PORT_FLASHDB_SOURCES})
target_include_directories(wristband_app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
