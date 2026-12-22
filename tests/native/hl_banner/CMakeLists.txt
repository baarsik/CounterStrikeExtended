cmake_minimum_required(VERSION 3.25)
project(CseHlBanner LANGUAGES CXX)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
get_filename_component(CSE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
set(CSE_BANNER_SOURCE "${CSE_ROOT}/src/cl_dll/vgui_CustomObjects.cpp" CACHE FILEPATH "Current or reference source")
set(vgui "${CSE_ROOT}/src/utils/vgui/lib-src/vgui")

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS extract.py "${CSE_BANNER_SOURCE}")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_LIST_DIR}/extract.py"
    "${CSE_BANNER_SOURCE}" "${CMAKE_CURRENT_BINARY_DIR}/banner.inc" COMMAND_ERROR_IS_FATAL ANY)

# Nothing is drawn, so the drawing services are the aborting ones of the cursor fixture.
add_executable(hl_banner_tests banner_tests.cpp "${CSE_ROOT}/tests/native/vgui1_default_cursor/unrelated.cpp"
    "${vgui}/Bitmap.cpp" "${vgui}/Image.cpp" "${vgui}/Color.cpp")
target_compile_features(hl_banner_tests PRIVATE cxx_std_17)
target_include_directories(hl_banner_tests PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" "${vgui}/include" "${vgui}")
if(MSVC)
    target_compile_definitions(hl_banner_tests PRIVATE VGUI_EXPORTS _CRT_SECURE_NO_WARNINGS)
    target_compile_options(hl_banner_tests PRIVATE /W3 /EHsc)
else()
    target_compile_options(hl_banner_tests PRIVATE -Wall -Wextra -Werror
        -Wno-delete-non-abstract-non-virtual-dtor) # VGUI1 classes have no virtual destructors
endif()

enable_testing()
add_test(NAME banner COMMAND hl_banner_tests)
