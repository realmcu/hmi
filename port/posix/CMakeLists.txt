# POSIX device layer port: shared core plus the product's own device drivers.
# The core relies on the auto-init linker sections (.posix$initS/E), which
# app.ld does not provide yet.
file(GLOB_RECURSE PORT_POSIX_SOURCES CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_SOURCE_DIR}/*.c")

target_sources(wristband_app PRIVATE ${PORT_POSIX_SOURCES})
target_include_directories(wristband_app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
