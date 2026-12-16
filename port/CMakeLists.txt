# Product ports for the shared modules that sit outside the app layer:
#   flashdb/  FlashDB FAL port (RTK flash driver + RTC time source)
#   posix/    POSIX device layer port (device registration, linker glue)
#
# Both are written against the RTL87x3G watch stack (fmc_api.h, Zephyr
# drivers), so they are carried as reference and only built once the
# matching port for this product exists.
if(WRISTBAND_WITH_PORT)
    add_subdirectory(flashdb)
    add_subdirectory(posix)
else()
    message(STATUS "port: skipped (WRISTBAND_WITH_PORT=OFF)")
endif()
