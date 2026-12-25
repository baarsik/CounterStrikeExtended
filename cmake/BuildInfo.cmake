include_guard(GLOBAL)

# Gives a target cse_build_info.h with the version, commit and build date.
# The commit can change without a new configure, so every build checks it.
function(cse_build_info target)
  if(CSE_BUILD_INVENTORY)
    return()
  endif()
  set(directory "${CMAKE_BINARY_DIR}/build-info")
  if(NOT TARGET cse_build_info)
    add_custom_target(cse_build_info
      COMMAND "${CMAKE_COMMAND}" "-DCSE_ROOT=${CSE_ROOT}" "-DOUTPUT=${directory}/cse_build_info.h"
        "-DVERSION=${CSE_VERSION}" -P "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/WriteBuildInfo.cmake"
      BYPRODUCTS "${directory}/cse_build_info.h"
      COMMENT "Check version, commit and build date" VERBATIM)
  endif()
  add_dependencies(${target} cse_build_info)
  target_include_directories(${target} PRIVATE "${directory}")
endfunction()
