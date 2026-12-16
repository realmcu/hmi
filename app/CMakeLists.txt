# Application layer: the entry point plus the app modules below it.
#
# app/*.c and every sub-directory that provides a CMakeLists.txt contributes
# sources directly to the final executable; adding a module is just adding a
# directory.
file(GLOB APP_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.c")

target_sources(app PRIVATE ${APP_SOURCES})
target_include_directories(app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(app PRIVATE wristband_common)

file(GLOB APP_MODULE_DIRS CONFIGURE_DEPENDS LIST_DIRECTORIES true
     "${CMAKE_CURRENT_SOURCE_DIR}/*")

foreach(module_dir ${APP_MODULE_DIRS})
    if(IS_DIRECTORY "${module_dir}" AND EXISTS "${module_dir}/CMakeLists.txt")
        add_subdirectory("${module_dir}")
    endif()
endforeach()
