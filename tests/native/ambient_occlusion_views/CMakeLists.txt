cmake_minimum_required(VERSION 3.25)
cmake_policy(SET CMP0091 NEW)
project(CseAmbientOcclusionViews LANGUAGES CXX)
find_package(Threads REQUIRED)
get_filename_component(CSE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
set(CSE_SRC "${CSE_ROOT}/src")
set(native "${CSE_SRC}/engine/render/native")
include(engine_view.cmake)

cse_add_occlusion_engine_view(occlusion_engine_view)

# Whole views without a graphics card: the recorder of the draws is real, the renderers are stand-ins.
function(cse_add_view_tests target source)
    add_executable(${target} ${source} recording.cpp "${native}/legacy_dispatch.cpp" "${native}/frame_stream.cpp"
        "${native}/legacy_state.cpp" "${native}/legacy_texture.cpp" "${native}/legacy_commands.cpp"
        "${native}/render_thread.cpp" "${native}/bloom_lamps.cpp")
    target_compile_features(${target} PRIVATE cxx_std_17)
    target_include_directories(${target} PRIVATE "${CSE_ROOT}/tests/native/soft_smoke")
    target_include_directories(${target} SYSTEM PRIVATE "${CSE_SRC}/engine" "${CSE_SRC}/public"
        "${CSE_SRC}/external/SDL3/include")
    target_compile_definitions(${target} PRIVATE CSE_ENABLE_GPU_RENDERER=1)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /WX /EHsc /fp:precise)
        target_compile_definitions(${target} PRIVATE WIN32 NOMINMAX _CRT_SECURE_NO_WARNINGS)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Werror -ffp-contract=off)
    endif()
    target_link_libraries(${target} PRIVATE occlusion_engine_view Threads::Threads)
    if(APPLE)
        # The render thread empties an autorelease pool.
        target_link_libraries(${target} PRIVATE objc)
    endif()
endfunction()
cse_add_view_tests(ambient_occlusion_views_tests order_tests.cpp)
cse_add_view_tests(bloom_views_tests bloom_tests.cpp)

enable_testing()
foreach(case off on entities sprites water-colors views fog marks failures support quality queued)
    add_test(NAME ambient-occlusion-views-${case} COMMAND ambient_occlusion_views_tests ${case})
endforeach()
foreach(case off map-without-lamps on lamps changing-lamps moving-door views next-pictures smoke late-start failures
    support queued)
    add_test(NAME bloom-views-${case} COMMAND bloom_views_tests ${case})
endforeach()
