# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)

# The application lives next to zephyrproject, outside the Realtek SDK tree.
set(REALTEK_APP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../zephyrproject/realtek-app"
    CACHE PATH "Path to the Realtek application SDK")

#===========version generation===========
# The version is pinned in the tracked VERSION file: this repository has no
# release tag matching the SDK's expected 'v3.7-rtk-' prefix, so the SDK script
# always falls back to 0.0.0.0. Set -DDASHBOARD_GENERATE_VERSION=ON to
# regenerate the file from an annotated tag instead.
option(DASHBOARD_GENERATE_VERSION "Regenerate VERSION from git tags" OFF)
if(DASHBOARD_GENERATE_VERSION)
    include("${REALTEK_APP_DIR}/cmake/version_generate.cmake")
    generate_version()
endif()
#===========version generation===========
#===========post build===========
# post build should be called before find_package
include("${REALTEK_APP_DIR}/cmake/post_build.cmake")

# Keep the MP header version in sync with the tracked VERSION file. post_build
# hands mp.ini to prepend_header, so generate a copy with the Version field
# replaced instead of editing the tracked file.
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" _dash_version)
string(REGEX MATCH "VERSION_MAJOR = ([0-9]+)" _ "${_dash_version}")
set(_dash_major "${CMAKE_MATCH_1}")
string(REGEX MATCH "VERSION_MINOR = ([0-9]+)" _ "${_dash_version}")
set(_dash_minor "${CMAKE_MATCH_1}")
string(REGEX MATCH "PATCHLEVEL = ([0-9]+)" _ "${_dash_version}")
set(_dash_patch "${CMAKE_MATCH_1}")
string(REGEX MATCH "VERSION_TWEAK = ([0-9]+)" _ "${_dash_version}")
set(_dash_tweak "${CMAKE_MATCH_1}")

foreach(_dash_part major minor patch tweak)
    if(NOT _dash_${_dash_part} MATCHES "^[0-9]+$" OR _dash_${_dash_part} GREATER 255)
        message(FATAL_ERROR "VERSION: ${_dash_part} must be an integer in 0-255 (got '${_dash_${_dash_part}}')")
    endif()
endforeach()
message(STATUS "[VERSION] dashboard ${_dash_major}.${_dash_minor}.${_dash_patch}.${_dash_tweak} (from VERSION)")

file(READ "${CMAKE_CURRENT_SOURCE_DIR}/mp.ini" _dash_mp_ini)
string(REGEX REPLACE "\nVersion=[0-9]+\\.[0-9]+\\.[0-9]+\\.[0-9]+"
    "\nVersion=${_dash_major}.${_dash_minor}.${_dash_patch}.${_dash_tweak}"
    _dash_mp_ini "${_dash_mp_ini}")
file(WRITE "${CMAKE_BINARY_DIR}/mp.ini" "${_dash_mp_ini}")
set(MP_INI "${CMAKE_BINARY_DIR}/mp.ini")

rtk_post_build()
#===========post build===========

# FlashDB is pulled in as a West project and its module.yml declares kconfig-ext: True,
# so Zephyr emits osource "$(ZEPHYR_FLASHDB_KCONFIG)" automatically.
# Point that variable at the empty Kconfig kept in this application to keep the build happy.
set(ZEPHYR_FLASHDB_KCONFIG ${CMAKE_CURRENT_SOURCE_DIR}/port/flashdb/Kconfig)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(dashboard)

target_link_libraries(app PRIVATE realtek_display_driver_library)
if(TARGET realtek_device_driver_library)
    target_link_libraries(app PRIVATE realtek_device_driver_library)
endif()
target_link_libraries(app PRIVATE guiLib)
target_include_directories(guiLib PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

# Prebuilt HAL archives copied into dashboard/lib; linked when present.
# libhal_utils_nandboot.a is used without the memset rename from the HAL module,
# so it is only valid for flash boot, not NAND boot.
set(DASHBOARD_PREBUILT_LIB_DIR ${CMAKE_CURRENT_SOURCE_DIR}/lib)
foreach(_dash_lib libhal_utils.a libhal_utils_nandboot.a)
    if(EXISTS ${DASHBOARD_PREBUILT_LIB_DIR}/${_dash_lib})
        target_link_libraries(app PRIVATE ${DASHBOARD_PREBUILT_LIB_DIR}/${_dash_lib})
    endif()
endforeach()

zephyr_compile_options(
    -Wno-unused-variable
    -Wno-maybe-uninitialized
    -Wno-double-promotion
    -Wno-stringop-truncation
    -Wno-unused-function
    -Wno-missing-braces
    -Wno-use-after-free
    -Wno-parentheses
    -Wno-address
    -Wno-format-overflow
    -Wno-overflow
    -Wno-char-subscripts
    -Wno-enum-compare
)

set(APP_TARGET_NAME app)

if(1) #set to 1 to enable or variable to for depnedency

    file(GLOB SOURCES "*.c" "*.cpp")
    file(GLOB HEADERS "*.h" "*.hpp")


    # Determine if we should create a library
    if((NOT HEADERS) AND (NOT SOURCES))
        message(STATUS "No source or header files found in ${CMAKE_CURRENT_SOURCE_DIR}.")
		target_include_directories(${APP_TARGET_NAME} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
    endif()

    if(HEADERS AND (NOT SOURCES))
        target_include_directories(${APP_TARGET_NAME} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
    endif()

    if(SOURCES AND (NOT HEADERS))
        target_sources(${APP_TARGET_NAME} PRIVATE ${SOURCES})
    endif()

    if(SOURCES AND HEADERS)
        target_sources(${APP_TARGET_NAME} PRIVATE ${SOURCES})
        target_include_directories(${APP_TARGET_NAME} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
    endif()

    # Process subdirectories regardless
    file(GLOB SUBDIRS RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/*)

    # ui_design/ is wired up explicitly at the end of this file: it is a separate git
    # repository exported by HoneyGUI Designer and must stay free of build files.
    list(REMOVE_ITEM SUBDIRS ui_design)

    foreach(subdir ${SUBDIRS})
        if(IS_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/${subdir})
            if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/${subdir}/CMakeLists.txt)
                add_subdirectory(${subdir})
            else()
                message(STATUS "Skipping directory ${subdir} as it does not contain a CMakeLists.txt file.")
            endif()
        endif()
    endforeach()
endif()

# ---------------------------------------------------------------------------
# HoneyGUI Visual Designer UI (ui_design/)
#
# Handled here instead of a ui_design/CMakeLists.txt, because ui_design/ is its
# own git repository exported by the designer: keeping the build wiring in the
# application avoids leaving an untracked file inside that repository.
#
# The designer emits the UI as C code under ui_design/src/:
#   src/dashboardEntry.c          - GUI_INIT_APP_EXPORT entry, mounts romfs + creates the root view
#   src/ui/DashboardMain_ui.c     - view / widget tree
#   src/callbacks/                - widget callbacks
#   src/user/                     - application logic (data refresh, shell commands, ...)
#
# Assets (images/fonts) are read at runtime from the romfs in flash. The address
# comes from romfsBaseAddr in ui_design/project.json and must match
# USER_DATA1_ADDR in flash_map.h. The content (ui_design/build/app_romfs.bin) is
# flashed to that address and is not part of the compile step.
# ---------------------------------------------------------------------------
set(UI_DESIGN_DIR ${CMAKE_CURRENT_SOURCE_DIR}/ui_design)
file(GLOB_RECURSE UI_SOURCES "${UI_DESIGN_DIR}/src/*.c" "${UI_DESIGN_DIR}/src/*.cpp")

if(NOT UI_SOURCES)
    message(WARNING "ui_design: no generated sources under ${UI_DESIGN_DIR}/src, UI will not be built")
else()
    target_sources(${APP_TARGET_NAME} PRIVATE ${UI_SOURCES})

    # Generated code includes its siblings through paths such as ../callbacks/ and
    # ../user/, so every level is exported as an include directory to keep the
    # build layout identical to the designer project.
    target_include_directories(${APP_TARGET_NAME} PUBLIC
        ${UI_DESIGN_DIR}/src
        ${UI_DESIGN_DIR}/src/callbacks
        ${UI_DESIGN_DIR}/src/ui
        ${UI_DESIGN_DIR}/src/user
    )
    list(LENGTH UI_SOURCES UI_SOURCE_COUNT)
    message(STATUS "ui_design: ${UI_SOURCE_COUNT} generated source(s) added to ${APP_TARGET_NAME}")
endif()
