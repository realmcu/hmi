# Application layer: the entry point plus the app modules below it.
#
# app/*.c is compiled into wristband_app and every sub-directory that provides
# a CMakeLists.txt is added automatically; each module appends its own sources
# to the same library, so adding a module is just adding a directory.
file(GLOB APP_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.c")

# The module sources are appended by the sub-directories; this placeholder only
# keeps the library valid when this directory itself has no .c file.
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/placeholder.c"
     "/* generated: module sources are added below */\n")

add_library(wristband_app STATIC ${APP_SOURCES}
            "${CMAKE_CURRENT_BINARY_DIR}/placeholder.c")

target_include_directories(wristband_app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(wristband_app PUBLIC wristband_common)

file(GLOB APP_MODULE_DIRS CONFIGURE_DEPENDS LIST_DIRECTORIES true
     "${CMAKE_CURRENT_SOURCE_DIR}/*")

foreach(module_dir ${APP_MODULE_DIRS})
    if(IS_DIRECTORY "${module_dir}" AND EXISTS "${module_dir}/CMakeLists.txt")
        add_subdirectory("${module_dir}")
    endif()
endforeach()
