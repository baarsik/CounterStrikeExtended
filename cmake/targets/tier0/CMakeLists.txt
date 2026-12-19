# Authoritative CMake build definition; edit this file directly.
cse_add_runtime(tier0 SHARED "tier0")
include("${CMAKE_CURRENT_LIST_DIR}/Sources.cmake")
if(MSVC)
  target_compile_options(tier0 PRIVATE
    "$<$<COMPILE_LANGUAGE:C,CXX>:/W4>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/WX>"
    "$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:C,CXX>>:/Od>"
    "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:/O2>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/EHa>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/GR>"
    "$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:C,CXX>>:/Zi>"
    "$<$<AND:$<CONFIG:Release>,$<BOOL:${CSE_RELEASE_DIAGNOSTICS}>,$<COMPILE_LANGUAGE:C,CXX>>:/Zi>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/D_MBCS>")
  set_property(TARGET tier0 PROPERTY CXX_STANDARD 14)
  target_compile_definitions(tier0 PRIVATE WIN32 _WINDOWS TIER0_DLL NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
  target_include_directories(tier0 PRIVATE "${CSE_SDK_DIR}/public" "${CSE_SDK_DIR}")
  set_property(TARGET tier0 APPEND_STRING PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
  target_link_options(tier0 PRIVATE
    "$<$<AND:$<CONFIG:Release>,$<BOOL:${CSE_RELEASE_DIAGNOSTICS}>>:/DEBUG:FULL>"
    "$<$<AND:$<CONFIG:Release>,$<BOOL:${CSE_RELEASE_DIAGNOSTICS}>>:/OPT:REF>"
    "$<$<AND:$<CONFIG:Release>,$<BOOL:${CSE_RELEASE_DIAGNOSTICS}>>:/OPT:ICF>"
    /WX
    /INCREMENTAL:NO)
  target_sources(tier0 PRIVATE "${CSE_SDK_DIR}/tier0/tier0.def")
  target_link_libraries(tier0 PRIVATE user32.lib)
else()
  target_compile_features(tier0 PRIVATE cxx_std_17)
  target_compile_options(tier0 PRIVATE "SHELL:-include \"${CSE_SDK_DIR}/public/cse_posix_crt.h\"")
  if(APPLE)
    target_compile_definitions(tier0 PRIVATE OSX POSIX)
  else()
    target_compile_definitions(tier0 PRIVATE POSIX)
  endif()
  if(APPLE)
    target_link_options(tier0 PRIVATE "-Wl,-no_deduplicate")
  endif()
  target_compile_options(tier0 PRIVATE
    "$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:C,CXX>>:-O0>"
    "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:-O2>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:-Wall>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:-Wextra>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:-Werror=shorten-64-to-32>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:-Werror=pointer-to-int-cast>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:-ffp-model=precise>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:-ffp-contract=off>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:${CSE_CLANG_NONFATAL_WARNINGS}>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:-Wno-overriding-option>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:-Werror>"
    "$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:C,CXX>>:-g>"
    "$<$<AND:$<CONFIG:Release>,$<BOOL:${CSE_RELEASE_DIAGNOSTICS}>>:-g>"
    "$<$<COMPILE_LANGUAGE:CXX>:-fexceptions>"
    "$<$<COMPILE_LANGUAGE:CXX>:-frtti>"
    "$<$<COMPILE_LANGUAGE:CXX>:-funwind-tables>")
  target_compile_definitions(tier0 PRIVATE TIER0_DLL NOMINMAX WIN32_LEAN_AND_MEAN)
  target_include_directories(tier0 PRIVATE "${CSE_SDK_DIR}/public" "${CSE_SDK_DIR}")
endif()
cse_runtime_directory(tier0 "")
