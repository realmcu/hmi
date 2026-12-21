# VC930x heart-rate sensor driver and vendor algorithm archives, imported from
# the C18 reference project (module/vcxx/vc930x, driver v1.14 + RC06 kernel).
file(GLOB VENDOR_HR_SOURCES CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_SOURCE_DIR}/*.c")

if(VENDOR_HR_SOURCES)
    target_sources(app PRIVATE ${VENDOR_HR_SOURCES})
endif()
target_include_directories(app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(app PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/libvc930x_kernel_KeilAC6_CM4_fshort_hard.lib"
    "${CMAKE_CURRENT_SOURCE_DIR}/lib_hr_vcHrXD01_RC06_keilM4_NA_01_vc930x.lib")
