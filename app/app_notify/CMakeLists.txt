# Phone-notification cache and dispatcher (skeleton, matches watch).
file(GLOB APP_NOTIFY_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.c")

if(APP_NOTIFY_SOURCES)
    target_sources(app PRIVATE ${APP_NOTIFY_SOURCES})
endif()
target_include_directories(app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
