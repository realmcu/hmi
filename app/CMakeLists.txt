# Application layer: event bus, module registry and the project's own modules.
#
# Every *.c in this directory belongs to wristband_app, and every sub-directory
# that provides a CMakeLists.txt is added automatically, so adding a module is
# just adding a directory.
file(GLOB APP_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.c")

add_library(wristband_app STATIC ${APP_SOURCES})

target_include_directories(wristband_app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(wristband_app PUBLIC wristband_common)

file(GLOB APP_MODULE_DIRS CONFIGURE_DEPENDS LIST_DIRECTORIES true
     "${CMAKE_CURRENT_SOURCE_DIR}/*")

foreach(module_dir ${APP_MODULE_DIRS})
    if(IS_DIRECTORY "${module_dir}" AND EXISTS "${module_dir}/CMakeLists.txt")
        add_subdirectory("${module_dir}")
    endif()
endforeach()
