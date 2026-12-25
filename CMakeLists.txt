# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(wifi_demo)

target_sources(app PRIVATE
    main.c
    at_uart.c
    wifi_sdio.c
    wifi_update_firmware.c
)
