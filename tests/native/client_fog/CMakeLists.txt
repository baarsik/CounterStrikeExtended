cmake_minimum_required(VERSION 3.25)
cmake_policy(SET CMP0091 NEW)
project(CseClientFogTests LANGUAGES CXX)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
get_filename_component(CSE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
set(CSE_SRC "${CSE_ROOT}/src")
set(features "${CSE_ROOT}/tests/native/cse_features")

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS extract.py ../client_messages/extract.py
    "${CSE_SRC}/engine/r_triangle.cpp" "${CSE_SRC}/cstrike/cl_dll/tri.cpp" "${CSE_SRC}/cstrike/cl_dll/view.cpp"
    "${CSE_SRC}/cstrike/cl_dll/hud_msg.cpp")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_LIST_DIR}/extract.py"
    "${CSE_SRC}/engine" "${CMAKE_CURRENT_BINARY_DIR}" COMMAND_ERROR_IS_FATAL ANY)

# The engine's side is the production code, with the invented features of the feature tests.
add_executable(client_fog_tests fog_tests.cpp engine_fog.cpp "${features}/info_strings.cpp"
    "${features}/test_feature_table.cpp" "${CSE_SRC}/engine/cse_client_features.cpp" "${CSE_SRC}/engine/info.cpp"
    "${CSE_SRC}/public/cse_features.cpp" "${CSE_SRC}/public/cse_fog.cpp" "${CSE_SRC}/public/interface.cpp")
target_compile_features(client_fog_tests PRIVATE cxx_std_17)
target_include_directories(client_fog_tests PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" "${CSE_SRC}/public")
target_include_directories(client_fog_tests SYSTEM PRIVATE "${CSE_SRC}/engine" "${CSE_SRC}/common"
    "${CSE_SRC}/pm_shared" "${CSE_SRC}/cl_dll" "${CSE_SRC}/utils/vgui/include" "${CSE_SRC}/external/SDL3/include")
if(MSVC)
    target_compile_definitions(client_fog_tests PRIVATE WIN32 NOMINMAX _CRT_SECURE_NO_WARNINGS)
    target_compile_options(client_fog_tests PRIVATE /W3 /EHsc /UNDEBUG)
else()
    target_compile_definitions(client_fog_tests PRIVATE POSIX $<$<PLATFORM_ID:Darwin>:OSX>)
    target_compile_options(client_fog_tests PRIVATE -Wall -Wextra -UNDEBUG
        -include "${CSE_SRC}/public/cse_posix_crt.h")
endif()

enable_testing()
add_test(NAME client-fog COMMAND client_fog_tests)
