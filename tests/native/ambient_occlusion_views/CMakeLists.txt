cmake_minimum_required(VERSION 3.25)
cmake_policy(SET CMP0091 NEW)
project(CseAmbientOcclusionViews LANGUAGES CXX)
find_package(Threads REQUIRED)
get_filename_component(CSE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
set(CSE_SRC "${CSE_ROOT}/src")
set(native "${CSE_SRC}/engine/render/native")
include(engine_view.cmake)

cse_add_occlusion_engine_view(occlusion_engine_view)

add_executable(ambient_occlusion_views_tests order_tests.cpp recording.cpp "${native}/legacy_dispatch.cpp"
    "${native}/frame_stream.cpp" "${native}/legacy_state.cpp" "${native}/legacy_texture.cpp"
    "${native}/legacy_commands.cpp" "${native}/render_thread.cpp")
target_compile_features(ambient_occlusion_views_tests PRIVATE cxx_std_17)
target_include_directories(ambient_occlusion_views_tests PRIVATE "${CSE_ROOT}/tests/native/soft_smoke")
target_include_directories(ambient_occlusion_views_tests SYSTEM PRIVATE "${CSE_SRC}/engine" "${CSE_SRC}/public"
    "${CSE_SRC}/external/SDL3/include")
target_compile_definitions(ambient_occlusion_views_tests PRIVATE CSE_ENABLE_GPU_RENDERER=1)
if(MSVC)
    target_compile_options(ambient_occlusion_views_tests PRIVATE /W4 /WX /EHsc /fp:precise)
    target_compile_definitions(ambient_occlusion_views_tests PRIVATE WIN32 NOMINMAX _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(ambient_occlusion_views_tests PRIVATE -Wall -Wextra -Werror -ffp-contract=off)
endif()
target_link_libraries(ambient_occlusion_views_tests PRIVATE occlusion_engine_view Threads::Threads)
if(APPLE)
    # The render thread empties an autorelease pool.
    target_link_libraries(ambient_occlusion_views_tests PRIVATE objc)
endif()

enable_testing()
foreach(case off on entities sprites water-colors views fog marks failures support quality queued)
    add_test(NAME ambient-occlusion-views-${case} COMMAND ambient_occlusion_views_tests ${case})
endforeach()
