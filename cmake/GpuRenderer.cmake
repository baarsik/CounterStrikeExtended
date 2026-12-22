include_guard(GLOBAL)
# The SDL_GPU renderer: Metal on macOS, Direct3D 12 and Vulkan on Windows x64. This file is shared by every
# target, so the choice does not depend on the order in which target directories are added.
# Dedicated servers, HLTV, component packages and Linux never build it.
set(cse_gpu_renderer_supported FALSE)
if(APPLE OR (WIN32 AND CSE_TARGET_ARCH STREQUAL x64))
  set(cse_gpu_renderer_supported TRUE)
endif()

# CSE_ENABLE_METAL is the former name. It is used once and forgotten, so when it is present it is this run's choice,
# unless the new name was given on the same command line or in the same preset.
if(DEFINED CSE_ENABLE_METAL)
  # Older build directories cached OFF outside macOS as a default that nobody chose.
  get_property(cse_metal_input_type CACHE CSE_ENABLE_METAL PROPERTY TYPE)
  if(APPLE OR CSE_ENABLE_METAL OR NOT cse_metal_input_type STREQUAL BOOL)
    message(DEPRECATION "CSE_ENABLE_METAL is deprecated; use CSE_ENABLE_GPU_RENDERER")
    # CMake gives an entry from -D or a preset this help text, typed or not, until option() below replaces it.
    get_property(cse_gpu_help CACHE CSE_ENABLE_GPU_RENDERER PROPERTY HELPSTRING)
    if(NOT cse_gpu_help STREQUAL "No help, variable specified on the command line.")
      set(CSE_ENABLE_GPU_RENDERER "${CSE_ENABLE_METAL}" CACHE BOOL "Build the SDL_GPU renderer" FORCE)
    endif()
  endif()
  unset(CSE_ENABLE_METAL CACHE)
  unset(CSE_ENABLE_METAL)
endif()
option(CSE_ENABLE_GPU_RENDERER "Build the SDL_GPU renderer (Metal, or Direct3D 12 and Vulkan)"
  ${cse_gpu_renderer_supported})
if(CSE_ENABLE_GPU_RENDERER AND NOT cse_gpu_renderer_supported)
  message(FATAL_ERROR "CSE_ENABLE_GPU_RENDERER requires a macOS or Windows x64 build")
endif()

# Sources test these with defined(), so an absent backend must stay undefined rather than become 0.
function(cse_gpu_renderer_definitions target)
  if(NOT CSE_ENABLE_GPU_RENDERER)
    return()
  endif()
  target_compile_definitions(${target} PRIVATE CSE_ENABLE_GPU_RENDERER=1)
  if(APPLE)
    target_compile_definitions(${target} PRIVATE CSE_GPU_METAL=1)
  else()
    target_compile_definitions(${target} PRIVATE CSE_GPU_D3D12=1 CSE_GPU_VULKAN=1)
  endif()
endfunction()
