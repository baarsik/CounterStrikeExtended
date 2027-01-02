cmake_minimum_required(VERSION 3.25)
cmake_policy(SET CMP0091 NEW)
project(CseFeatureTests LANGUAGES CXX)
get_filename_component(CSE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
set(CSE_SRC "${CSE_ROOT}/src")
option(CSE_FEATURES_SANITIZERS "Enable address and undefined-behavior sanitizers" OFF)

enable_testing()
function(features_test name)
    add_executable(${name} "${name}_tests.cpp" ${ARGN})
    target_compile_features(${name} PRIVATE cxx_std_17)
    target_include_directories(${name} PRIVATE "${CSE_SRC}/public")
    if(MSVC)
        target_compile_options(${name} PRIVATE /W4 /WX /UNDEBUG)
    else()
        target_compile_options(${name} PRIVATE -Wall -Wextra -Werror -UNDEBUG)
        if(CSE_FEATURES_SANITIZERS)
            target_compile_options(${name} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
            target_link_options(${name} PRIVATE -fsanitize=address,undefined)
        endif()
    endif()
    add_test(NAME ${name} COMMAND ${name})
endfunction()

features_test(policy "${CSE_SRC}/public/cse_features.cpp" "${CSE_SRC}/public/cse_feature_table.cpp")

# The engine sides, with the production info strings, the reader of cse_features.json and invented features.
include("${CSE_ROOT}/cmake/YyjsonDependency.cmake")
function(engine_features_test name table)
    features_test(${name} info_strings.cpp ${table} "${CSE_SRC}/engine/info.cpp"
        "${CSE_SRC}/public/cse_features.cpp" "${CSE_SRC}/public/cse_fog.cpp" "${CSE_SRC}/public/cse_feature_file.cpp"
        "${CSE_SRC}/public/cse_messages.cpp" ${ARGN})
    cse_link_feature_file(${name})
    target_include_directories(${name} SYSTEM PRIVATE "${CSE_SRC}/engine" "${CSE_SRC}/common" "${CSE_SRC}/pm_shared"
        "${CSE_SRC}/cl_dll" "${CSE_SRC}/utils/vgui/include" "${CSE_SRC}/external/SDL3/include")
    if(MSVC)
        target_compile_definitions(${name} PRIVATE WIN32 NOMINMAX _CRT_SECURE_NO_WARNINGS)
    else()
        target_compile_definitions(${name} PRIVATE POSIX $<$<PLATFORM_ID:Darwin>:OSX>)
        target_compile_options(${name} PRIVATE -include "${CSE_SRC}/public/cse_posix_crt.h")
    endif()
endfunction()

include("${CMAKE_CURRENT_LIST_DIR}/server_functions.cmake")
engine_features_test(server test_feature_table.cpp server_stand_in.cpp "${CSE_SRC}/engine/cse_server_policy.cpp")
target_include_directories(server SYSTEM PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/engine")
engine_features_test(client client_feature_table.cpp "${CSE_SRC}/engine/cse_client_features.cpp"
    "${CSE_SRC}/engine/cse_client_messages.cpp" "${CSE_SRC}/public/interface.cpp")
target_link_libraries(client PRIVATE ${CMAKE_DL_LIBS})
# The real features, with a stand-in for the renderer that draws them.
engine_features_test(drawing "${CSE_SRC}/public/cse_feature_table.cpp" "${CSE_SRC}/engine/cse_client_features.cpp"
    "${CSE_SRC}/engine/cse_feature_drawing.cpp" "${CSE_SRC}/public/interface.cpp")
target_compile_definitions(drawing PRIVATE CSE_ENABLE_GPU_RENDERER=1)
target_link_libraries(drawing PRIVATE ${CMAKE_DL_LIBS})
engine_features_test(fog_feature "${CSE_SRC}/public/cse_feature_table.cpp" "${CSE_SRC}/engine/cse_client_features.cpp"
    "${CSE_SRC}/public/interface.cpp")
target_link_libraries(fog_feature PRIVATE ${CMAKE_DL_LIBS})
engine_features_test(occlusion_feature "${CSE_SRC}/public/cse_feature_table.cpp"
    "${CSE_SRC}/engine/cse_client_features.cpp" "${CSE_SRC}/public/interface.cpp")
target_link_libraries(occlusion_feature PRIVATE ${CMAKE_DL_LIBS})
engine_features_test(bloom_feature "${CSE_SRC}/public/cse_feature_table.cpp"
    "${CSE_SRC}/engine/cse_client_features.cpp" "${CSE_SRC}/public/interface.cpp")
target_link_libraries(bloom_feature PRIVATE ${CMAKE_DL_LIBS})

# The AMXX module's side, with a stand-in for the AMXX SDK.
include("${CSE_ROOT}/cmake/ExpatDependency.cmake")
set(module_source "${CSE_SRC}/amxx/csextended")
function(module_test name table)
    engine_features_test(${name} ${table} module_stand_in.cpp "${module_source}/module.cpp"
        "${module_source}/features/features.cpp"
        "${module_source}/features/map_fog.cpp" "${module_source}/features/owner_file.cpp"
        "${module_source}/messages/messages.cpp"
        "${module_source}/forms/forms.cpp" "${module_source}/forms/session.cpp"
        "${CSE_SRC}/public/cse_server_forms.cpp" "${CSE_SRC}/public/cse_server_forms_xaml.cpp" ${ARGN})
    cse_link_form_xml(${name})
    target_include_directories(${name} PRIVATE amxx "${module_source}")
    target_compile_definitions(${name} PRIVATE "CSE_TEST_NAME=\"${name}\"")
endfunction()
module_test(module test_feature_table.cpp)
module_test(module_messages test_feature_table.cpp)

# The module and the client together. joined_client.cpp has the table of features.
extract_functions("${CMAKE_CURRENT_BINARY_DIR}/commands/command_functions.inc"
    "common.cpp|const char* COM_Parse( const char* data )"
    "cmd.cpp|void Cmd_TokenizeString( const char* text )")
module_test(joined joined_client.cpp "${CSE_SRC}/engine/cse_client_features.cpp"
    "${CSE_SRC}/engine/cse_client_messages.cpp" "${CSE_SRC}/public/interface.cpp")
target_include_directories(joined SYSTEM PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/commands")
target_link_libraries(joined PRIVATE ${CMAKE_DL_LIBS})
