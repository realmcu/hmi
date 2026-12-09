# Copyright (c) 2026 Realtek Semiconductor Corp.
# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.10)

file(GLOB SOURCES "*.c")
file(GLOB HEADERS "*.h")

if(SOURCES)
    target_sources(${APP_TARGET_NAME} PRIVATE ${SOURCES})
endif()
if(HEADERS)
    target_include_directories(${APP_TARGET_NAME} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
endif()

# VAD/VADBUF HAL driver headers live outside the default include set.
target_include_directories(${APP_TARGET_NAME} PRIVATE
    ${ZEPHYR_BASE}/../modules/hal/realtek/rtl87x3g/platform/hal_lib/inc/audio)
