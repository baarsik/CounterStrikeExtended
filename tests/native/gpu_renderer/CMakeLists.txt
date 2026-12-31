cmake_minimum_required(VERSION 3.25)
get_filename_component(CSE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
include("${CSE_ROOT}/cmake/PlatformDefaults.cmake")
set(CMAKE_USER_MAKE_RULES_OVERRIDE "${CSE_ROOT}/cmake/MSVCDefaults.cmake")
project(CseGpuRenderer LANGUAGES CXX)
if(APPLE)
  set(CMAKE_USER_MAKE_RULES_OVERRIDE_OBJCXX "${CSE_ROOT}/cmake/MSVCDefaults.cmake")
  enable_language(OBJCXX)
endif()
include("${CSE_ROOT}/cmake/TargetPlatform.cmake")
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Debug or Release" FORCE)
endif()

set(CSE_GPU_SDL_LIBRARY "" CACHE FILEPATH "Pinned source-built SDL3 dylib, or its import library on Windows")
set(CSE_GPU_SDL_RUNTIME "" CACHE FILEPATH "Matching SDL3.dll (Windows)")
set(CSE_GPU_TEST_VULKAN_LIBRARY "" CACHE FILEPATH "Vulkan loader or driver for the vulkan-* cases")
option(CSE_GPU_SANITIZERS "Instrument CPU preparation" OFF)
if(NOT EXISTS "${CSE_GPU_SDL_LIBRARY}" OR (WIN32 AND NOT EXISTS "${CSE_GPU_SDL_RUNTIME}"))
  message(FATAL_ERROR "CSE_GPU_SDL_LIBRARY, and CSE_GPU_SDL_RUNTIME on Windows, must name the pinned SDL3 build")
endif()
if(CSE_GPU_TEST_VULKAN_LIBRARY AND NOT EXISTS "${CSE_GPU_TEST_VULKAN_LIBRARY}")
  message(FATAL_ERROR "CSE_GPU_TEST_VULKAN_LIBRARY does not exist: ${CSE_GPU_TEST_VULKAN_LIBRARY}")
endif()

if(APPLE)
  set(test_drivers metal)
else()
  set(test_drivers direct3d12 warp)
endif()
if(CSE_GPU_TEST_VULKAN_LIBRARY)
  list(APPEND test_drivers vulkan)
endif()
set(CSE_GPU_TEST_DRIVERS "${test_drivers}" CACHE STRING
  "SDL_GPU drivers to run the device cases on; warp is direct3d12 on the Windows software adapter")

add_library(fixture_sdl SHARED IMPORTED)
if(WIN32)
  set_target_properties(fixture_sdl PROPERTIES IMPORTED_IMPLIB "${CSE_GPU_SDL_LIBRARY}"
    IMPORTED_LOCATION "${CSE_GPU_SDL_RUNTIME}")
else()
  set_target_properties(fixture_sdl PROPERTIES IMPORTED_LOCATION "${CSE_GPU_SDL_LIBRARY}")
endif()
target_include_directories(fixture_sdl INTERFACE "${CSE_ROOT}/src/external/SDL3/include")

# The engine's language, floating-point and exception policy, with its Release choice of leaving NDEBUG undefined.
function(cse_fixture_policy target)
  set_target_properties(${target} PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED YES CXX_EXTENSIONS NO)
  if(MSVC)
    set_property(TARGET ${target} PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
    target_compile_definitions(${target} PRIVATE WIN32 WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
    target_compile_options(${target} PRIVATE /W4 /WX /permissive- /EHsc /fp:precise
      "$<$<CONFIG:Release>:/O2>" "$<$<CONFIG:Debug>:/Od>" "$<$<CONFIG:Debug>:/Zi>")
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Werror -ffp-contract=off
      "$<$<CONFIG:Release>:-O2>" "$<$<CONFIG:Debug>:-O0>" "$<$<CONFIG:Debug>:-g>")
    if(CSE_GPU_SANITIZERS)
      target_compile_options(${target} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
      target_link_options(${target} PRIVATE -fsanitize=address,undefined)
    endif()
  endif()
endfunction()

function(cse_add_fixture target)
  cmake_parse_arguments(fixture "" "" "SOURCES;LIBRARIES" ${ARGN})
  add_executable(${target} ${fixture_SOURCES})
  target_link_libraries(${target} PRIVATE ${fixture_LIBRARIES})
  cse_fixture_policy(${target})
  if(WIN32)
    target_sources(${target} PRIVATE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/software_adapter_win32.cpp")
    add_custom_command(TARGET ${target} POST_BUILD COMMAND "${CMAKE_COMMAND}" -E copy_if_different
      "${CSE_GPU_SDL_RUNTIME}" "$<TARGET_FILE_DIR:${target}>" VERBATIM)
  endif()
endfunction()

# The exit code of a parity case whose OpenGL driver cannot serve as the oracle.
set(gl_parity_skip_code 77)

# Registers <driver>-<name> for every selected driver. The fixture fails if SDL gives it another one.
# GL_PARITY lets the case report that it was skipped.
function(cse_add_driver_test name)
  cmake_parse_arguments(case "GL_PARITY" "" "COMMAND;DRIVERS" ${ARGN})
  if(NOT case_DRIVERS)
    set(case_DRIVERS ${CSE_GPU_TEST_DRIVERS})
  endif()
  foreach(driver IN LISTS case_DRIVERS)
    if(NOT driver IN_LIST CSE_GPU_TEST_DRIVERS)
      continue()
    endif()
    set(prefix "${driver}")
    set(environment "CSE_GPU_TEST_DRIVER=${driver}")
    if(driver STREQUAL "direct3d12")
      set(prefix d3d12)
    elseif(driver STREQUAL "warp")
      set(prefix d3d12-warp)
      set(environment CSE_GPU_TEST_DRIVER=direct3d12 CSE_GPU_TEST_SOFTWARE_ADAPTER=1)
    elseif(driver STREQUAL "vulkan")
      list(APPEND environment "SDL_VULKAN_LIBRARY=${CSE_GPU_TEST_VULKAN_LIBRARY}")
    endif()
    add_test(NAME ${prefix}-${name} COMMAND ${case_COMMAND})
    # Direct3D 12 in software takes seven minutes for ambient occlusion in fog, and longer beside other tests.
    set_tests_properties(${prefix}-${name} PROPERTIES ENVIRONMENT "${environment}" LABELS "${prefix}" TIMEOUT 1500)
    if(case_GL_PARITY)
      set_tests_properties(${prefix}-${name} PROPERTIES SKIP_RETURN_CODE ${gl_parity_skip_code})
    endif()
  endforeach()
endfunction()

enable_testing()
set(native "${CSE_ROOT}/src/engine/render/native")
if(WIN32)
  set(gl_library opengl32)
else()
  set(gl_library "-framework OpenGL")
endif()

add_library(scene_preparation STATIC "${native}/scene_draw.cpp" "${native}/legacy_state.cpp"
  "${native}/legacy_texture.cpp" "${native}/legacy_commands.cpp")
target_include_directories(scene_preparation PUBLIC "${native}")
cse_fixture_policy(scene_preparation)

add_library(gpu_session STATIC
  "${native}/gpu_device.cpp"
  "${native}/gpu_shader_catalog.cpp"
  "${native}/gpu_blit.cpp"
  "${native}/gpu_session.cpp"
  "${native}/presentation_surface_sdl.cpp"
  "${native}/radar_renderer_gpu.cpp"
  "${native}/radar_renderer_gpu_front.cpp"
  "${native}/radar_renderer_gpu_resources.cpp"
  "${native}/radar_renderer_gpu_blur.cpp"
  "${native}/radar_renderer_gpu_nightvision.cpp"
  "${native}/render_thread.cpp"
  "${CSE_ROOT}/tests/native/headless/disabled.cpp")
target_include_directories(gpu_session PUBLIC "${native}")
# The night vision passes read the shared policy, which includes the public night vision interface.
target_include_directories(gpu_session PRIVATE "${CSE_ROOT}/src/public")
target_link_libraries(gpu_session PUBLIC scene_preparation fixture_sdl)
cse_fixture_policy(gpu_session)
if(APPLE)
  target_sources(gpu_session PRIVATE "${native}/metal_drawable.mm" "${native}/presentation_surface_metal.mm"
    "${native}/memory_pressure_apple.cpp")
  set_property(SOURCE "${native}/metal_drawable.mm" "${native}/presentation_surface_metal.mm"
    APPEND PROPERTY COMPILE_OPTIONS -fobjc-arc)
  set_target_properties(gpu_session PROPERTIES OBJCXX_STANDARD 17 OBJCXX_STANDARD_REQUIRED YES)
  target_link_libraries(gpu_session PRIVATE "-framework AppKit" "-framework QuartzCore")
  target_compile_definitions(gpu_session PUBLIC CSE_GPU_METAL=1)
  include("${CSE_ROOT}/cmake/targets/hw_engine/MetalShaders.cmake")
  cse_add_metal_shaders(gpu_session)
else()
  target_sources(gpu_session PRIVATE "${native}/memory_pressure_win32.cpp")
  target_compile_definitions(gpu_session PUBLIC CSE_GPU_D3D12=1)
endif()
# The SPIR-V path is portable, so macOS runs it here although the macOS engine does not ship it.
target_compile_definitions(gpu_session PUBLIC CSE_GPU_VULKAN=1)
include("${CSE_ROOT}/cmake/targets/hw_engine/HlslShaders.cmake")
# The catalog case also compares the formats that this platform cannot run.
cse_add_hlsl_shaders(gpu_session DXBC SPIRV)

cse_add_fixture(scene_draw_tests SOURCES draw_tests.cpp LIBRARIES scene_preparation)
add_test(NAME renderer-draw-preparation COMMAND scene_draw_tests)
cse_add_fixture(gpu_nonfinite_tests SOURCES nonfinite_tests.cpp LIBRARIES scene_preparation)
add_test(NAME renderer-nonfinite-geometry COMMAND gpu_nonfinite_tests)
cse_add_fixture(gpu_policy_tests SOURCES policy_tests.cpp LIBRARIES gpu_session)
add_test(NAME renderer-policy COMMAND gpu_policy_tests)
cse_add_fixture(gpu_catalog_tests SOURCES catalog_tests.cpp LIBRARIES gpu_session)
add_test(NAME renderer-shader-catalog COMMAND gpu_catalog_tests)
cse_add_driver_test(shader-catalog COMMAND gpu_catalog_tests device)

cse_add_fixture(renderer_selection_tests SOURCES ../renderer_selection/selection_tests.cpp)
target_include_directories(renderer_selection_tests PRIVATE "${native}/..")
set_target_properties(renderer_selection_tests PROPERTIES CXX_STANDARD 14)
add_test(NAME renderer-selection COMMAND renderer_selection_tests)

cse_add_fixture(renderer_backend_tests SOURCES ../renderer_selection/backend_tests.cpp
  "${native}/../backend.cpp" "${native}/legacy_dispatch.cpp" "${native}/frame_stream.cpp" LIBRARIES gpu_session)
target_include_directories(renderer_backend_tests PRIVATE "${native}/..")
target_compile_definitions(renderer_backend_tests PRIVATE CSE_ENABLE_GPU_RENDERER=1
  "CSE_GPU_DEBUG_DEVICE=$<IF:$<CONFIG:Debug>,1,0>" "CSE_EXPECT_GPU_DEBUG_DEVICE=$<IF:$<CONFIG:Debug>,1,0>")
cse_add_driver_test(renderer-backend-lifecycle COMMAND renderer_backend_tests)
cse_add_driver_test(renderer-backend-inline-lifecycle COMMAND renderer_backend_tests inline)
foreach(case startup pacing present-limit smooth-color large-precache ram-budget device-mode)
  cse_add_driver_test(renderer-backend-${case} COMMAND renderer_backend_tests ${case})
  cse_add_driver_test(renderer-backend-inline-${case} COMMAND renderer_backend_tests ${case} inline)
endforeach()

# The engine's own window and renderer startup. It selects its renderers itself, so it runs once.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(window_startup "${CMAKE_CURRENT_BINARY_DIR}/window_startup/window_startup.inc")
set(selection_tests "${CSE_ROOT}/tests/native/renderer_selection")
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/window_startup")
add_custom_command(OUTPUT "${window_startup}"
  COMMAND "${Python3_EXECUTABLE}" "${selection_tests}/extract_window.py" "${CSE_ROOT}" "${window_startup}"
  DEPENDS "${selection_tests}/extract_window.py" "${CSE_ROOT}/src/engine/sys_sdlwind.cpp" VERBATIM)
cse_add_fixture(renderer_window_tests SOURCES ../renderer_selection/window_tests.cpp "${window_startup}"
  "${native}/../backend.cpp" "${native}/legacy_dispatch.cpp" "${native}/frame_stream.cpp"
  LIBRARIES gpu_session "${gl_library}")
target_include_directories(renderer_window_tests PRIVATE "${native}/.." "${CSE_ROOT}/src/common"
  "${CMAKE_CURRENT_BINARY_DIR}/window_startup")
target_compile_definitions(renderer_window_tests PRIVATE CSE_ENABLE_GPU_RENDERER=1 CSE_GPU_D3D12=1
  CSE_GPU_DEBUG_DEVICE=0)
if(APPLE)
  # The case follows the Windows rules on every system, and a build with Metal never falls back.
  target_compile_options(renderer_window_tests PRIVATE -UCSE_GPU_METAL)
endif()
add_test(NAME renderer-window-startup COMMAND renderer_window_tests)
set_tests_properties(renderer-window-startup PROPERTIES TIMEOUT 300)
add_test(NAME renderer-window-switches COMMAND renderer_window_tests switches)

# Exercise the actual public table even without a live GPU backend.
cse_add_fixture(radar_api_tests SOURCES api_tests.cpp "${CSE_ROOT}/src/engine/radar_renderer_api.cpp"
  "${CSE_ROOT}/src/engine/interface.cpp")
if(APPLE)
  target_compile_definitions(radar_api_tests PRIVATE POSIX OSX)
elseif(MSVC)
  # APIProxy.h names netsrc_s before its definition, which the engine's less strict conformance mode accepts.
  target_compile_options(radar_api_tests PRIVATE /wd4471)
endif()
target_include_directories(radar_api_tests PRIVATE "${CSE_ROOT}/src/engine" "${CSE_ROOT}/src/public"
  "${CSE_ROOT}/src/common" "${CSE_ROOT}/src/cl_dll" "${CSE_ROOT}/src/pm_shared" "${CSE_ROOT}/src/external/SDL3/include")
add_test(NAME radar-public-release COMMAND radar_api_tests)

cse_add_fixture(gpu_session_tests SOURCES session_tests.cpp sdl_probe.cpp LIBRARIES gpu_session)
cse_add_driver_test(session-device COMMAND gpu_session_tests)
cse_add_fixture(gpu_presentation_tests SOURCES presentation_tests.cpp sdl_probe.cpp LIBRARIES gpu_session)
cse_add_driver_test(session-presentation COMMAND gpu_presentation_tests)
cse_add_fixture(gpu_driver_tests SOURCES driver_tests.cpp sdl_probe.cpp LIBRARIES gpu_session)
foreach(case nearest-anisotropy narrow-uploads polygon-offset masked-coverage water-ripple radar-unclipped
    scene-descriptor-heaps glass-descriptor-heaps scaled-blit unpresented-submissions)
  cse_add_driver_test(driver-${case} COMMAND gpu_driver_tests ${case})
endforeach()
if(CSE_GPU_SANITIZERS)
  # ASan keeps freed memory for a while, 256 MiB by default, which this case would measure as growth.
  foreach(driver IN ITEMS metal vulkan)
    if(TEST ${driver}-driver-unpresented-submissions)
      set_property(TEST ${driver}-driver-unpresented-submissions APPEND PROPERTY
        ENVIRONMENT "ASAN_OPTIONS=quarantine_size_mb=1:thread_local_quarantine_size_kb=64")
    endif()
  endforeach()
endif()
# Builds a Metal library as metal_<name>.h for one fixture; the renderer's own come from cse_add_metal_shaders.
function(cse_add_fixture_metal target source symbol)
  get_filename_component(name "${source}" NAME_WE)
  get_filename_component(shader_root "${source}" DIRECTORY)
  file(GLOB headers CONFIGURE_DEPENDS "${shader_root}/../shared/*.h")
  set(directory "${CMAKE_CURRENT_BINARY_DIR}/fixture-shaders/${target}/$<CONFIG>")
  add_custom_command(OUTPUT "${directory}/metal_${name}.h"
    COMMAND "${Python3_EXECUTABLE}" "${CSE_ROOT}/tools/compile_metal_shaders.py" --source "${source}"
      --output "${directory}/metal_${name}.h" --symbol "${symbol}" --compiler "${CSE_METAL_COMPILER}"
      --linker "${CSE_METAL_LINKER}" --configuration "$<CONFIG>" --deployment-target 14.0
    DEPENDS "${source}" ${headers} "${CSE_ROOT}/tools/compile_metal_shaders.py" VERBATIM)
  target_sources(${target} PRIVATE "${directory}/metal_${name}.h")
  target_include_directories(${target} PRIVATE "${directory}")
endfunction()
cse_add_fixture(gpu_depth_tests SOURCES depth_tests.cpp sdl_probe.cpp LIBRARIES gpu_session)
foreach(case single multisample usage attached)
  cse_add_driver_test(depth-${case} COMMAND gpu_depth_tests ${case})
endforeach()
if(APPLE)
  cse_add_fixture_metal(gpu_depth_tests "${CMAKE_CURRENT_SOURCE_DIR}/shaders/metal/depth_read.metal" kMetalDepthRead)
endif()
add_test(NAME renderer-depth-shaders COMMAND "${Python3_EXECUTABLE}"
  "${CMAKE_CURRENT_SOURCE_DIR}/compile_shaders.py" --check)

# Soft smoke with the reference of ../soft_smoke, whose suite covers the processor's side.
set(smoke_reference "${CSE_ROOT}/tests/native/soft_smoke")
add_library(soft_smoke STATIC "${CSE_ROOT}/src/engine/soft_smoke_shape.cpp" "${native}/soft_smoke_renderer.cpp")
target_link_libraries(soft_smoke PUBLIC gpu_session)
target_include_directories(soft_smoke PUBLIC "${CSE_ROOT}/src/engine")
cse_fixture_policy(soft_smoke)
find_package(Threads REQUIRED)
# Smoke in fog reads the grid that the renderer of the fog fills, so both take part.
set(fog_reference "${CSE_ROOT}/tests/native/volumetric_fog")
cse_add_fixture(gpu_smoke_tests SOURCES smoke_tests.cpp sdl_probe.cpp "${smoke_reference}/reference.cpp"
  "${smoke_reference}/sprite.cpp" "${smoke_reference}/todays_smoke.cpp" "${smoke_reference}/views.cpp"
  "${fog_reference}/fog_reference.cpp" "${fog_reference}/test_map.cpp"
  LIBRARIES soft_smoke volumetric_fog Threads::Threads)
target_include_directories(gpu_smoke_tests PRIVATE "${smoke_reference}" "${fog_reference}")
if(APPLE)
  cse_add_fixture_metal(gpu_smoke_tests "${CMAKE_CURRENT_SOURCE_DIR}/shaders/metal/depth_read.metal" kMetalDepthRead)
endif()
foreach(case single multisample passes random-views players floors sample-counts sizes many-puffs depth-ranges scene-continues
    no-puffs lifetime fog fog-edges fog-cover fog-light fog-changes)
  cse_add_driver_test(smoke-${case} COMMAND gpu_smoke_tests ${case})
endforeach()

# Ambient occlusion with the reference of ../ambient_occlusion. In fog it reads the grid that the renderer of the fog
# fills.
set(occlusion_reference "${CSE_ROOT}/tests/native/ambient_occlusion")
include("${occlusion_reference}/occlusion_directions.cmake")
cse_extract_occlusion_directions("${CMAKE_CURRENT_BINARY_DIR}/occlusion_directions")
add_library(ambient_occlusion STATIC "${native}/ambient_occlusion_renderer.cpp")
target_link_libraries(ambient_occlusion PUBLIC gpu_session)
cse_fixture_policy(ambient_occlusion)
cse_add_fixture(gpu_occlusion_tests SOURCES occlusion_tests.cpp sdl_probe.cpp
  "${occlusion_reference}/occlusion_reference.cpp" "${occlusion_reference}/scene.cpp"
  "${fog_reference}/fog_reference.cpp" "${fog_reference}/test_map.cpp"
  LIBRARIES ambient_occlusion volumetric_fog Threads::Threads)
target_include_directories(gpu_occlusion_tests PRIVATE "${occlusion_reference}" "${smoke_reference}"
  "${fog_reference}" "${CMAKE_CURRENT_BINARY_DIR}/occlusion_directions")
if(APPLE)
  cse_add_fixture_metal(gpu_occlusion_tests "${CMAKE_CURRENT_SOURCE_DIR}/shaders/metal/depth_read.metal"
    kMetalDepthRead)
endif()
foreach(case single multisample sample-counts sizes depth-ranges gradient scene-continues darkest passes fog
    fog-light fog-changes memory lifetime)
  cse_add_driver_test(occlusion-${case} COMMAND gpu_occlusion_tests ${case})
endforeach()

# Bloom with the reference of ../bloom.
set(bloom_reference "${CSE_ROOT}/tests/native/bloom")
add_library(bloom STATIC "${native}/bloom_lamps.cpp" "${native}/bloom_renderer.cpp")
target_link_libraries(bloom PUBLIC gpu_session)
cse_fixture_policy(bloom)
cse_add_fixture(gpu_bloom_tests SOURCES bloom_tests.cpp sdl_probe.cpp "${bloom_reference}/bloom_reference.cpp"
  "${smoke_reference}/sprite.cpp" "${fog_reference}/fog_reference.cpp" LIBRARIES bloom soft_smoke)
target_include_directories(gpu_bloom_tests PRIVATE "${bloom_reference}" "${smoke_reference}" "${fog_reference}"
  "${CSE_ROOT}/src/engine" "${CSE_ROOT}/src/public")
if(APPLE)
  cse_add_fixture_metal(gpu_bloom_tests "${CMAKE_CURRENT_SOURCE_DIR}/shaders/metal/depth_read.metal" kMetalDepthRead)
endif()
foreach(case single multisample sample-counts every-lamp sizes depth-ranges covered lamps-behind-smoke thin-smoke
    smoke-alpha large-lamps entering new-view fog unchanged scene-continues passes memory lifetime)
  cse_add_driver_test(bloom-${case} COMMAND gpu_bloom_tests ${case})
endforeach()

# Ambient occlusion and bloom in the engine's own order of drawing, with the views of ../ambient_occlusion_views and the
# real backend.
include("${CSE_ROOT}/tests/native/ambient_occlusion_views/engine_view.cmake")
cse_add_occlusion_engine_view(occlusion_engine_view)
cse_add_fixture(gpu_occlusion_view_tests SOURCES occlusion_view_tests.cpp "${native}/../backend.cpp"
  "${native}/legacy_dispatch.cpp" "${native}/frame_stream.cpp" "${CSE_ROOT}/src/engine/night_vision_gpu.cpp"
  LIBRARIES occlusion_engine_view ambient_occlusion bloom volumetric_fog)
target_include_directories(gpu_occlusion_view_tests PRIVATE "${native}/.." "${CSE_ROOT}/src/engine"
  "${CSE_ROOT}/src/public")
target_compile_definitions(gpu_occlusion_view_tests PRIVATE CSE_ENABLE_GPU_RENDERER=1
  "CSE_GPU_DEBUG_DEVICE=$<IF:$<CONFIG:Debug>,1,0>")
foreach(case strength-zero later-things passes night-vision)
  cse_add_driver_test(occlusion-view-${case} COMMAND gpu_occlusion_view_tests ${case})
endforeach()
cse_add_driver_test(bloom-view-lamps COMMAND gpu_occlusion_view_tests lamps)

# Draws in volumetric fog and the passes that fill its grid, with the reference of ../volumetric_fog.
cse_add_fixture(gpu_fog_shader_tests SOURCES fog_shader_tests.cpp sdl_probe.cpp "${fog_reference}/fog_reference.cpp"
  LIBRARIES gpu_session)
target_include_directories(gpu_fog_shader_tests PRIVATE "${fog_reference}" "${smoke_reference}"
  "${CSE_ROOT}/src/engine" "${CSE_ROOT}/src/public")
# Metal shaders are not optimized in this configuration, see WithoutSeam.
target_compile_definitions(gpu_fog_shader_tests PRIVATE $<$<CONFIG:Debug>:CSE_DEBUG_SHADERS=1>)
foreach(case untouched constant other-fog additive free rest places sky mixed noise fill lifetime)
  cse_add_driver_test(fog-shader-${case} COMMAND gpu_fog_shader_tests ${case})
endforeach()

# Draws with noise and smooth light, with the reference of ../smooth_light.
set(light_reference "${CSE_ROOT}/tests/native/smooth_light")
cse_add_fixture(gpu_smooth_light_tests SOURCES smooth_light_tests.cpp sdl_probe.cpp "${light_reference}/reference.cpp"
  "${CSE_ROOT}/src/engine/smooth_light_page.cpp" LIBRARIES gpu_session)
target_include_directories(gpu_smooth_light_tests PRIVATE "${light_reference}" "${CSE_ROOT}/src/engine")
target_compile_definitions(gpu_smooth_light_tests PRIVATE $<$<CONFIG:Debug>:CSE_DEBUG_SHADERS=1>)
foreach(case untouched shaders greys gradient sample-counts reading fallback values updates decal failures lifetime)
  cse_add_driver_test(smooth-light-${case} COMMAND gpu_smooth_light_tests ${case})
endforeach()

# The renderer that fills the grid, over a map whose light the engine's own code calculates.
add_library(volumetric_fog STATIC "${CSE_ROOT}/src/engine/volumetric_fog_bake.cpp" "${CSE_ROOT}/src/public/cse_fog.cpp"
  "${native}/volumetric_fog_renderer.cpp")
target_link_libraries(volumetric_fog PUBLIC gpu_session Threads::Threads)
target_include_directories(volumetric_fog PUBLIC "${CSE_ROOT}/src/engine" "${CSE_ROOT}/src/public")
cse_fixture_policy(volumetric_fog)
cse_add_fixture(gpu_fog_tests SOURCES fog_tests.cpp sdl_probe.cpp "${fog_reference}/fog_reference.cpp"
  "${fog_reference}/test_map.cpp" LIBRARIES volumetric_fog)
target_include_directories(gpu_fog_tests PRIVATE "${fog_reference}" "${smoke_reference}")
foreach(case grid pictures values march last-slice behind-walls open-air motion viewports changes no-sun no-sky
    closed-end large-map failures lifetime memory)
  cse_add_driver_test(fog-${case} COMMAND gpu_fog_tests ${case})
endforeach()

cse_add_fixture(gpu_mesh_tests SOURCES mesh_tests.cpp LIBRARIES gpu_session)
cse_add_driver_test(mesh-pages COMMAND gpu_mesh_tests)
cse_add_driver_test(mesh-pages-expanded-stream COMMAND gpu_mesh_tests larger-cache)
cse_add_fixture(gpu_radar_tests SOURCES radar_tests.cpp LIBRARIES gpu_session)
cse_add_driver_test(radar-effects COMMAND gpu_radar_tests)
cse_add_fixture(gpu_blur_tests SOURCES blur_tests.cpp LIBRARIES gpu_session)
cse_add_driver_test(blur-oracle COMMAND gpu_blur_tests)
cse_add_fixture(gpu_glass_tests SOURCES glass_tests.cpp LIBRARIES gpu_session)
cse_add_driver_test(glass-composite COMMAND gpu_glass_tests)
cse_add_fixture(gpu_lifetime_tests SOURCES lifetime_tests.cpp LIBRARIES gpu_session)
foreach(case names session memory-pressure radar queued-reuse radar-records)
  cse_add_driver_test(lifetime-${case} COMMAND gpu_lifetime_tests ${case})
endforeach()
cse_add_fixture(gpu_effect_thread_tests SOURCES effect_thread_tests.cpp LIBRARIES gpu_session)
target_include_directories(gpu_effect_thread_tests PRIVATE "${CSE_ROOT}/src/engine" "${CSE_ROOT}/src/public")
foreach(case sequence texture-versions map-images smoked windows failures teardown)
  cse_add_driver_test(effect-thread-${case} COMMAND gpu_effect_thread_tests ${case})
endforeach()
if(WIN32)
  cse_add_fixture(gpu_d3d12_failure_tests SOURCES d3d12_failure_tests.cpp LIBRARIES gpu_session)
  cse_add_driver_test(failure-shutdown COMMAND gpu_d3d12_failure_tests DRIVERS direct3d12 warp)
  cse_add_fixture(gpu_d3d12_swapchain_tests SOURCES d3d12_swapchain_tests.cpp LIBRARIES gpu_session)
  cse_add_driver_test(swapchain-minimized COMMAND gpu_d3d12_swapchain_tests DRIVERS direct3d12 warp)
endif()

# OpenGL is the parity oracle for these.
cse_add_fixture(radar_parity_tests SOURCES radar_parity_tests.cpp LIBRARIES gpu_session ${gl_library})
target_compile_definitions(radar_parity_tests PRIVATE
  CSE_RADAR_SHADER_DIRECTORY="${CSE_ROOT}/src/cstrike/cl_dll/nextclient/shaders")
cse_add_driver_test(radar-gl-parity COMMAND radar_parity_tests)
cse_add_fixture(legacy_parity_tests SOURCES legacy_parity_tests.cpp LIBRARIES gpu_session ${gl_library})
cse_add_driver_test(legacy-gl-parity GL_PARITY COMMAND legacy_parity_tests)
# The OpenGL night vision renderer and its state guard are compiled in.
cse_add_fixture(gpu_night_vision_tests SOURCES night_vision_tests.cpp "${CSE_ROOT}/src/engine/night_vision_gl.cpp"
  "${CSE_ROOT}/src/engine/gl_effect_state.cpp" LIBRARIES gpu_session ${gl_library})
target_include_directories(gpu_night_vision_tests PRIVATE "${CSE_ROOT}/src/engine" "${CSE_ROOT}/src/public")
foreach(case uniform-green uniform-white monochrome adaptation fade fade-hold fade-release glare-green glare-white
    halo grain sub-rectangle resize samples fast-adaptation)
  cse_add_driver_test(night-vision-${case} COMMAND gpu_night_vision_tests ${case})
endforeach()
cse_add_driver_test(night-vision-gl-parity GL_PARITY COMMAND gpu_night_vision_tests gl-parity)
foreach(target legacy_parity_tests gpu_night_vision_tests)
  target_compile_definitions(${target} PRIVATE CSE_GL_PARITY_SKIP_CODE=${gl_parity_skip_code})
endforeach()

if(APPLE)
  cse_add_fixture(memory_pressure_tests SOURCES memory_pressure_apple_tests.cpp LIBRARIES gpu_session)
  cse_add_fixture(metal_presentation_tests SOURCES presentation_metal_tests.cpp sdl_probe.cpp LIBRARIES gpu_session)
  cse_add_driver_test(session-layer-presentation COMMAND metal_presentation_tests DRIVERS metal)
  cse_add_fixture(metal_present_limit_tests SOURCES present_limit_metal_tests.cpp sdl_probe.cpp LIBRARIES gpu_session)
  cse_add_driver_test(session-present-limit COMMAND metal_present_limit_tests DRIVERS metal)
  cse_add_fixture(metal_swapchain_tests SOURCES swapchain_tests.mm
    LIBRARIES fixture_sdl "-framework AppKit" "-framework QuartzCore")
  target_compile_options(metal_swapchain_tests PRIVATE -fobjc-arc)
  cse_add_driver_test(swapchain-missing-drawable COMMAND metal_swapchain_tests DRIVERS metal)
  foreach(target radar_parity_tests legacy_parity_tests gpu_night_vision_tests)
    target_compile_options(${target} PRIVATE -Wno-deprecated-declarations)
  endforeach()
else()
  cse_add_fixture(memory_pressure_tests SOURCES memory_pressure_win32_tests.cpp LIBRARIES gpu_session)
endif()
add_test(NAME renderer-memory-pressure-monitor COMMAND memory_pressure_tests)
