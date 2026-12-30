# Copies the rows of the table of directions in shaders/shared/ambient_occlusion.h to occlusion_directions.inc in a
# folder, for occlusion_reference.cpp.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
get_filename_component(occlusion_directions_root "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)

function(cse_extract_occlusion_directions directory)
    set(extract "${occlusion_directions_root}/tests/fuzz/maps/extract_functions.py")
    set(shader "${occlusion_directions_root}/src/engine/render/native/shaders/shared/ambient_occlusion.h")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${extract}" "${shader}")
    file(MAKE_DIRECTORY "${directory}")
    execute_process(COMMAND "${Python3_EXECUTABLE}" "${extract}" "${directory}/occlusion_directions.inc" "${shader}"
        "line:^    float2\\([-0-9.]+f, [-0-9.]+f\\)," COMMAND_ERROR_IS_FATAL ANY)
endfunction()
