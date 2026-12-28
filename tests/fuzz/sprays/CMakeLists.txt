cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../Fuzz.cmake")
project(CseFuzzSprays LANGUAGES CXX)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(source "${CSE_ROOT}/src")
set(fixture "${CSE_ROOT}/tests/native/custom_decal")
set(generated "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(pipeline "${fixture}/cache_pipeline_tests.cpp")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${pipeline}" "${fixture}/extract_custom_decal.py"
    "${source}/engine/decals.cpp" "${source}/engine/common.cpp" "${source}/engine/wad.cpp")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${fixture}/extract_custom_decal.py" --sdk "${source}"
    --output "${generated}" COMMAND_ERROR_IS_FATAL ANY)

# The engine services of the existing tests, without their main function. Their guard bytes go as well: the address
# checks see an access outside a block only when nothing lies around it.
file(READ "${pipeline}" services)
string(FIND "${services}" "int main(int argc, char** argv)" end)
string(FIND "${services}" "GuardBytes = 16;" guards)
if(end EQUAL -1 OR guards EQUAL -1)
    message(FATAL_ERROR "${pipeline} has changed: its main function or its guard bytes are not where they were")
endif()
string(SUBSTRING "${services}" 0 ${end} services)
string(REPLACE "GuardBytes = 16;" "GuardBytes = 0;" services "${services}")
file(WRITE "${generated}/spray_services.inc" "${services}")

cse_add_fuzzer(sprays_fuzzer 300000 sprays_fuzzer.cpp "${source}/engine/com_custom.cpp")
cse_add_fuzzer(sprays_server_fuzzer 300000 sprays_fuzzer.cpp "${source}/engine/com_custom.cpp")
target_compile_definitions(sprays_server_fuzzer PRIVATE CSE_DEDICATED_ENGINE)
foreach(target sprays_fuzzer sprays_server_fuzzer)
    target_include_directories(${target} PRIVATE "${generated}" "${fixture}" "${source}/engine" "${source}/common"
        "${source}/public" "${source}/cl_dll" "${source}/pm_shared" "${source}/utils/vgui/include"
        "${source}/external/SDL3/include")
    if(NOT MSVC)
        target_compile_options(${target} PRIVATE -include "${source}/public/cse_posix_crt.h" -Wno-writable-strings)
    endif()
endforeach()
