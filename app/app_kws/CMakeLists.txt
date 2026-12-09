# Copyright (c) 2026 Realtek Semiconductor Corp.
# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.10)

# This directory is added from app/CMakeLists.txt, while the app target is
# created by the application-level CMakeLists; allow linking it from here.
cmake_policy(SET CMP0079 NEW)

set(KWS_DIR ${CMAKE_CURRENT_SOURCE_DIR})
set(AIMODEL_DIR ${KWS_DIR}/aimodel)

if(NOT EXISTS ${AIMODEL_DIR}/lib/libaimodel.a)
    message(FATAL_ERROR "Missing AIModel archive: ${AIMODEL_DIR}/lib/libaimodel.a")
endif()

target_sources(${APP_TARGET_NAME} PRIVATE ${KWS_DIR}/app_kws.c)

# Bring-up switch: feed the SDK's embedded "hi_realtek" PCM clip instead of
# the live MIC, so the model can be verified through the normal log without
# speaking. Turn OFF for production.
option(APP_KWS_USE_SAMPLE_PCM "Feed embedded hi_realtek PCM instead of MIC" OFF)
if(APP_KWS_USE_SAMPLE_PCM)
    target_sources(${APP_TARGET_NAME} PRIVATE ${KWS_DIR}/kws_sample_pcm.c)
    target_compile_definitions(${APP_TARGET_NAME} PRIVATE APP_KWS_USE_SAMPLE_PCM=1)
else()
    target_compile_definitions(${APP_TARGET_NAME} PRIVATE APP_KWS_USE_SAMPLE_PCM=0)
endif()

target_include_directories(${APP_TARGET_NAME} PUBLIC
    ${KWS_DIR}
    ${AIMODEL_DIR}/include
    )

# .aimodel.weights/.persistent are reached only through generated descriptor
# tables, so KEEP() is required or the linker drops them and inference reads
# whatever follows.
zephyr_linker_sources(RODATA ${KWS_DIR}/aimodel_sections.ld)

target_link_libraries(${APP_TARGET_NAME} PRIVATE
    ${KWS_DIR}/libkws_feature_cm55.a
    ${AIMODEL_DIR}/lib/libaimodel.a
    )
