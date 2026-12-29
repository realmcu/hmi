# Apple-CNN (apple_cnn_lite) double-pinch inference module.
file(GLOB APP_PINCH_C_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.c")

if(APP_PINCH_C_SOURCES)
    target_sources(app PRIVATE ${APP_PINCH_C_SOURCES})
endif()
target_sources(app PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/pinch_predictor.cc")
target_include_directories(app PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(app PRIVATE PINCH_ARENA_BYTES=41984)

set(PINCH_MODEL_SRC "${CMAKE_CURRENT_SOURCE_DIR}/model/pinch_model.tflite")
set(PINCH_MODEL_OBJ "${CMAKE_CURRENT_BINARY_DIR}/pinch_model_data.o")
add_custom_command(
    OUTPUT "${PINCH_MODEL_OBJ}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${PINCH_MODEL_SRC}" "${CMAKE_CURRENT_BINARY_DIR}/pinch_model.tflite"
    COMMAND ${CMAKE_COMMAND} -E chdir "${CMAKE_CURRENT_BINARY_DIR}"
            ${CMAKE_OBJCOPY} -I binary -O elf32-littlearm -B arm
            --rename-section .data=.pinch_model,alloc,load,readonly,data,contents
            --set-section-alignment .pinch_model=16
            pinch_model.tflite pinch_model_data.o
    DEPENDS "${PINCH_MODEL_SRC}"
    VERBATIM)
add_custom_target(pinch_model_object DEPENDS "${PINCH_MODEL_OBJ}")
add_dependencies(app pinch_model_object)
target_link_libraries(app PRIVATE "${PINCH_MODEL_OBJ}")

if(TARGET tflm::micro)
    target_link_libraries(app PRIVATE tflm::micro)
else()
    message(FATAL_ERROR "tflm::micro target missing (disable WRISTBAND_WITH_PINCH or provide TFLM)")
endif()
