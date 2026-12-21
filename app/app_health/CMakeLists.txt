# Health module: shared value types plus the C18 LSM6DSO six-axis sampler and
# tap detector.
file(GLOB APP_HEALTH_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.c")

if(APP_HEALTH_SOURCES)
    target_sources(app PRIVATE ${APP_HEALTH_SOURCES})
endif()
target_include_directories(app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/vendor_hr/CMakeLists.txt")
    add_subdirectory(vendor_hr)
endif()
