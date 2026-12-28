# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)

# The public GitHub SDK expects the application to call rtk_post_build()
# before find_package(Zephyr); the internal SDK runs it automatically
# (rtk_post_build_auto) for every application with an mp.ini.
set(RTK_CMAKE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../zephyrproject/realtek-app/cmake")
if(EXISTS "${RTK_CMAKE_DIR}/post_build.cmake")
    include("${RTK_CMAKE_DIR}/post_build.cmake")
    if(NOT COMMAND rtk_post_build_auto)
        # The GitHub mirror of the public SDK lost the executable bit on its
        # helper scripts/tools; restore it before post-build runs them.
        set(RTK_GADGETS_DIR "${RTK_CMAKE_DIR}/../tools/Gadgets")
        foreach(tool prepend_header md5_generate.sh version_gen_config.sh
                     version_generation/GitGenerateVersion.sh)
            execute_process(COMMAND chmod +x "${RTK_GADGETS_DIR}/${tool}" ERROR_QUIET)
        endforeach()
        include("${RTK_CMAKE_DIR}/version_generate.cmake" OPTIONAL)
        if(COMMAND generate_version)
            generate_version()
        endif()
        if(COMMAND rtk_post_build)
            rtk_post_build()
        endif()
    endif()
endif()

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(wifi_demo)

target_sources(app PRIVATE
    main.c
    at_uart.c
    wifi_sdio.c
    wifi_update_firmware.c
)
