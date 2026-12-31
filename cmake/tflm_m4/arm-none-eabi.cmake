set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR arm)

set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

set(ARM_TOOLCHAIN_DIR "$ENV{ARM_TOOLCHAIN_DIR}" CACHE PATH "Arm GNU toolchain bin")
if(ARM_TOOLCHAIN_DIR)
    set(ENV{PATH} "${ARM_TOOLCHAIN_DIR}:$ENV{PATH}")
endif()

set(CMAKE_C_COMPILER arm-none-eabi-gcc CACHE FILEPATH "")
set(CMAKE_CXX_COMPILER arm-none-eabi-g++ CACHE FILEPATH "")
set(CMAKE_ASM_COMPILER arm-none-eabi-gcc CACHE FILEPATH "")

set(_m4 "-mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard")
set(CMAKE_C_FLAGS_INIT "${_m4} -ffunction-sections -fdata-sections")
set(CMAKE_CXX_FLAGS_INIT "${_m4} -ffunction-sections -fdata-sections -fno-exceptions -fno-rtti")
set(CMAKE_ASM_FLAGS_INIT "${_m4} -x assembler-with-cpp")
