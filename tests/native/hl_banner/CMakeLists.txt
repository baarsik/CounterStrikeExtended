cmake_minimum_required(VERSION 3.25)
project(CseHlBanner LANGUAGES CXX)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
get_filename_component(CSE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
set(CSE_BANNER_SOURCE "${CSE_ROOT}/src/cl_dll/vgui_CustomObjects.cpp" CACHE FILEPATH "Current or reference source")
set(CSE_VOICE_SOURCE "${CSE_ROOT}/src/cl_dll/voice_status.cpp" CACHE FILEPATH "Current or reference source")
set(vgui "${CSE_ROOT}/src/utils/vgui/lib-src/vgui")

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS extract.py "${CSE_BANNER_SOURCE}" "${CSE_VOICE_SOURCE}")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_LIST_DIR}/extract.py"
    "${CSE_BANNER_SOURCE}" "${CSE_VOICE_SOURCE}" "${CMAKE_CURRENT_BINARY_DIR}" COMMAND_ERROR_IS_FATAL ANY)

# Nothing is drawn, so the drawing services are the aborting ones of the cursor fixture.
foreach(test banner voice_icon)
    add_executable(hl_${test}_tests ${test}_tests.cpp "${CSE_ROOT}/tests/native/vgui1_default_cursor/unrelated.cpp"
        "${vgui}/Bitmap.cpp" "${vgui}/Image.cpp" "${vgui}/Color.cpp")
    target_compile_features(hl_${test}_tests PRIVATE cxx_std_17)
    target_include_directories(hl_${test}_tests PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" "${vgui}/include" "${vgui}"
        "${CSE_ROOT}/src/cl_dll")
    if(MSVC)
        target_compile_definitions(hl_${test}_tests PRIVATE VGUI_EXPORTS _CRT_SECURE_NO_WARNINGS)
        target_compile_options(hl_${test}_tests PRIVATE /W3 /EHsc)
    else()
        target_compile_options(hl_${test}_tests PRIVATE -Wall -Wextra -Werror
            -Wno-delete-non-abstract-non-virtual-dtor) # VGUI1 classes have no virtual destructors
    endif()
endforeach()

enable_testing()
add_test(NAME banner COMMAND hl_banner_tests)
add_test(NAME voice-icons COMMAND hl_voice_icon_tests)
