include_guard(GLOBAL)

# Links the JSON reader that src/public/cse_feature_file.cpp needs.
function(cse_link_feature_file target)
  get_target_property(runtime ${target} MSVC_RUNTIME_LIBRARY)
  if(NOT runtime)
    set(runtime "")
  endif()
  if(NOT TARGET yyjson)
    set(materials "${CSE_ROOT}/src/external/yyjson-source")
    set(archive "${materials}/yyjson-0.13.0.tar.gz")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${archive}")
    file(SHA256 "${archive}" archive_hash)
    if(NOT archive_hash STREQUAL "34e0f62a2bc11ab20d601e8ca1cc2b2079503aa45119a19133d89d19b94a0fae")
      message(FATAL_ERROR "yyjson source archive hash mismatch")
    endif()
    set(binary "${CMAKE_BINARY_DIR}/dependencies/yyjson")
    file(ARCHIVE_EXTRACT INPUT "${archive}" DESTINATION "${binary}/source"
      PATTERNS "yyjson-0.13.0/CMakeLists.txt" "yyjson-0.13.0/src/*")
    set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
    set(BUILD_SHARED_LIBS OFF)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    # Comments and trailing commas are among the non-standard features, so those stay. The reader's flags leave out the
    # rest, such as Infinity and hexadecimal numbers.
    foreach(option WRITER INCR_READER FILE UTILS)
      set(YYJSON_DISABLE_${option} ON)
    endforeach()
    set(YYJSON_READER_DEPTH_LIMIT 8)
    set(YYJSON_INSTALL OFF)
    add_subdirectory("${binary}/source/yyjson-0.13.0" "${binary}/upstream" EXCLUDE_FROM_ALL SYSTEM)
    # Upstream marks its functions for export, even from a static library.
    target_compile_definitions(yyjson PUBLIC "yyjson_api=")
    set_target_properties(yyjson PROPERTIES C_VISIBILITY_PRESET hidden
      ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib/$<CONFIG>/yyjson")
    if(runtime)
      set_property(TARGET yyjson PROPERTY MSVC_RUNTIME_LIBRARY "${runtime}")
    endif()
    set_property(GLOBAL PROPERTY CSE_YYJSON_RUNTIME "${runtime}")
    if(CSE_STAGE_DISTRIBUTION_MATERIALS)
      set(staged_materials "${materials}/LICENSE" "${materials}/UPSTREAM.md")
      if(NOT CSE_STAGE_NOTICES_ONLY)
        list(APPEND staged_materials "${archive}")
      endif()
      add_custom_target(cse_stage_yyjson_materials
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${CSE_OUTPUT_DIRECTORY}/licenses/yyjson"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
          ${staged_materials} "${CSE_OUTPUT_DIRECTORY}/licenses/yyjson"
        VERBATIM COMMENT "Stage yyjson distribution materials")
    endif()
  endif()
  get_property(yyjson_runtime GLOBAL PROPERTY CSE_YYJSON_RUNTIME)
  if(MSVC AND NOT yyjson_runtime STREQUAL runtime)
    message(FATAL_ERROR "${target} needs yyjson with another C runtime than the first target that links it")
  endif()
  target_link_libraries(${target} PRIVATE yyjson)
  if(TARGET cse_stage_yyjson_materials)
    add_dependencies(${target} cse_stage_yyjson_materials)
  endif()
endfunction()
