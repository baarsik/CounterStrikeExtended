cmake_minimum_required(VERSION 3.25)
get_filename_component(CSE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
include("${CSE_ROOT}/cmake/PlatformDefaults.cmake")
set(CMAKE_USER_MAKE_RULES_OVERRIDE "${CSE_ROOT}/cmake/MSVCDefaults.cmake")
project(CseSoftSmokeHandover LANGUAGES CXX)
include("${CSE_ROOT}/cmake/TargetPlatform.cmake")
find_package(Python3 REQUIRED COMPONENTS Interpreter)
find_package(Threads REQUIRED)

set(sources "${CSE_ROOT}/src")
set(native "${sources}/engine/render/native")
set(particles "${CSE_ROOT}/tests/native/particle_memory")

# The particle library with the settings of its target.
set(manifest_sources "${CMAKE_CURRENT_BINARY_DIR}/manifest_sources.cmake")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${particles}/manifest_sources.py"
  "${CSE_ROOT}" "${CSE_TARGET_OS}" "${CMAKE_BUILD_TYPE}" "${manifest_sources}" "${CSE_TARGET_ARCH}"
  COMMAND_ERROR_IS_FATAL ANY)
include("${manifest_sources}")
include("${CSE_ROOT}/tests/native/CMakeInventoryDependencies.cmake")
cse_fixture_inventory_dependencies("${CSE_ROOT}" "${particles}/manifest_sources.py")

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS extract.py ../client_messages/extract.py
  "${sources}/engine/r_triangle.cpp" "${sources}/cstrike/cl_dll/tri.cpp" "${sources}/cstrike/cl_dll/z_weather.cpp")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_LIST_DIR}/extract.py"
  "${sources}/engine" "${CMAKE_CURRENT_BINARY_DIR}" COMMAND_ERROR_IS_FATAL ANY)

function(handover_policy target)
  set_target_properties(${target} PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED YES CXX_EXTENSIONS NO
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
  target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W3 /EHsc /fp:precise)
    target_compile_definitions(${target} PRIVATE WIN32 NOMINMAX)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -ffp-contract=off)
    target_compile_definitions(${target} PRIVATE POSIX $<$<PLATFORM_ID:Darwin>:OSX>)
  endif()
endfunction()

# The particle library's sources bring their own settings. Naming the same folders again as system folders would change
# the order in which MSVC searches them.
add_library(handover_particles OBJECT ${CSE_PARTICLE_SOURCES})
handover_policy(handover_particles)

# The rest of the client library's side: the smoke puff and a stand-in for the engine functions they call.
add_library(handover_client OBJECT client_side.cpp)
target_include_directories(handover_client SYSTEM PRIVATE ${CSE_PARTICLE_INCLUDE_DIRECTORIES})
target_include_directories(handover_client PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
set_property(SOURCE client_side.cpp APPEND PROPERTY COMPILE_DEFINITIONS CLIENT_DLL)
handover_policy(handover_client)

# The engine's side: the service, the view code around it, the recorded drawing state and the render thread. The
# renderer and the session are stand-ins, so nothing here needs a graphics card.
add_library(handover_engine OBJECT engine_side.cpp "${sources}/engine/effect_view.cpp"
  "${sources}/engine/soft_smoke.cpp" "${sources}/engine/soft_smoke_shape.cpp" "${sources}/engine/r_trans.cpp"
  "${native}/frame_stream.cpp" "${native}/legacy_commands.cpp" "${native}/legacy_state.cpp"
  "${native}/legacy_texture.cpp" "${native}/render_thread.cpp")
target_include_directories(handover_engine PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_include_directories(handover_engine SYSTEM PRIVATE "${sources}/engine" "${sources}/common" "${sources}/pm_shared"
  "${sources}/cl_dll" "${sources}/public" "${sources}/utils/vgui/include" "${sources}/external/SDL3/include")
target_compile_definitions(handover_engine PRIVATE CSE_ENABLE_GPU_RENDERER=1 HL25_HW_ENGINE)
if(NOT MSVC)
  target_compile_options(handover_engine PRIVATE -include "${sources}/public/cse_posix_crt.h")
endif()
handover_policy(handover_engine)

add_executable(soft_smoke_handover_tests handover_tests.cpp $<TARGET_OBJECTS:handover_particles>
  $<TARGET_OBJECTS:handover_client> $<TARGET_OBJECTS:handover_engine>)
target_include_directories(soft_smoke_handover_tests PRIVATE "${sources}/engine" "${sources}/public"
  "${sources}/external/SDL3/include")
# Without it, soft_smoke.h answers for a build that has no such renderer.
target_compile_definitions(soft_smoke_handover_tests PRIVATE CSE_ENABLE_GPU_RENDERER=1)
target_link_libraries(soft_smoke_handover_tests PRIVATE Threads::Threads "${CMAKE_DL_LIBS}")
if(APPLE)
  # The render thread empties an autorelease pool.
  target_link_libraries(soft_smoke_handover_tests PRIVATE objc)
endif()
handover_policy(soft_smoke_handover_tests)

enable_testing()
foreach(case layout rounding stock missing-service unavailable support quality fog fog-order order weather
    weather-clouds weather-random weather-pictures weather-views full dead pause views camera sprites
    colored-sprites smoke-sprites map-change ownership nothing-to-draw leftovers culling resize failure restart)
  add_test(NAME soft-smoke-handover-${case} COMMAND soft_smoke_handover_tests ${case})
endforeach()
