# Cross toolchain: Arm GNU Toolchain (arm-none-eabi-gcc).
#
# Point ARM_TOOLCHAIN_DIR at the directory that contains arm-none-eabi-gcc:
#   cmake -DCMAKE_TOOLCHAIN_FILE=cmake/arm-none-eabi.cmake \
#         -DARM_TOOLCHAIN_DIR=$HOME/.local/arm-gnu/bin
# Leave it unset when the tools are on PATH.

set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR arm)

# Never try to run target binaries during configure.
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

set(ARM_TOOLCHAIN_DIR "$ENV{ARM_TOOLCHAIN_DIR}"
    CACHE PATH "Directory that contains arm-none-eabi-gcc")

# CMake re-reads this file inside its try_compile() child projects, where
# cache variables such as ARM_TOOLCHAIN_DIR are not visible, so expose the
# toolchain through PATH instead.
if(ARM_TOOLCHAIN_DIR)
    if(CMAKE_HOST_WIN32)
        set(ENV{PATH} "${ARM_TOOLCHAIN_DIR};$ENV{PATH}")
    else()
        set(ENV{PATH} "${ARM_TOOLCHAIN_DIR}:$ENV{PATH}")
    endif()
endif()

if(NOT CMAKE_C_COMPILER)
    set(CMAKE_C_COMPILER arm-none-eabi-gcc CACHE FILEPATH "C compiler")
endif()
if(NOT CMAKE_CXX_COMPILER)
    set(CMAKE_CXX_COMPILER arm-none-eabi-g++ CACHE FILEPATH "C++ compiler")
endif()
set(CMAKE_ASM_COMPILER "${CMAKE_C_COMPILER}")

# objcopy/size live next to the compiler, which is now on PATH.
find_program(CMAKE_OBJCOPY NAMES arm-none-eabi-objcopy REQUIRED)
find_program(CMAKE_SIZE NAMES arm-none-eabi-size REQUIRED)

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
