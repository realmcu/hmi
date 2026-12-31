cmake_minimum_required(VERSION 3.23)
project(tflm_m4 LANGUAGES C CXX ASM)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# The four upstream trees are west projects in the workspace:
#   ../../../third_party/{tflite-micro,cmsis-nn,flatbuffers,cmsis}
set(TFLM_THIRD_PARTY_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../third_party"
    CACHE PATH "Root containing tflite-micro, cmsis-nn, flatbuffers and cmsis")
get_filename_component(TFLM_THIRD_PARTY_ROOT "${TFLM_THIRD_PARTY_ROOT}" ABSOLUTE)
foreach(_tflm_dep IN ITEMS tflite-micro cmsis-nn flatbuffers cmsis)
    if(NOT EXISTS "${TFLM_THIRD_PARTY_ROOT}/${_tflm_dep}")
        message(FATAL_ERROR
            "TFLM dependency '${_tflm_dep}' not found under ${TFLM_THIRD_PARTY_ROOT}")
    endif()
endforeach()

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE MinSizeRel CACHE STRING "" FORCE)
endif()

set(TFLM_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(TFLM_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(TFLM_BUILD_INTEGRATION_TESTS OFF CACHE BOOL "" FORCE)
set(TFLM_ENABLE_SIGNAL OFF CACHE BOOL "" FORCE)
set(TFLM_INSTALL OFF CACHE BOOL "" FORCE)
set(TFLM_WARNINGS_AS_ERRORS OFF CACHE BOOL "" FORCE)
set(TFLM_STRIP_ERROR_STRINGS ON CACHE BOOL "" FORCE)
set(TFLM_OPTIMIZE_KERNELS_FOR SIZE CACHE STRING "" FORCE)
set(TFLM_FLATBUFFERS_DIR "${TFLM_THIRD_PARTY_ROOT}/flatbuffers" CACHE PATH "" FORCE)

option(PINCH_TFLM_CMSIS_NN "Use CMSIS-NN Cortex-M4 kernels" ON)
if(PINCH_TFLM_CMSIS_NN)
    set(CMSIS_PATH "${TFLM_THIRD_PARTY_ROOT}/cmsis")
    set(ARM_NN_ENABLE_F32 OFF CACHE BOOL "" FORCE)
    set(ARM_NN_ENABLE_F16 OFF CACHE BOOL "" FORCE)
    set(CMSIS_OPTIMIZATION_LEVEL "-Ofast" CACHE STRING "" FORCE)
    add_subdirectory(
        "${TFLM_THIRD_PARTY_ROOT}/cmsis-nn"
        "${CMAKE_BINARY_DIR}/cmsis-nn"
    )
    target_compile_definitions(cmsis-nn PRIVATE CMSIS_NN_USE_SINGLE_ROUNDING=1)
    set(TFLM_OPTIMIZED_KERNELS cmsis_nn CACHE STRING "" FORCE)
endif()

add_subdirectory(
    "${TFLM_THIRD_PARTY_ROOT}/tflite-micro"
    "${CMAKE_BINARY_DIR}/tflite-micro"
)
