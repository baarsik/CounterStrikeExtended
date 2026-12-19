# Authoritative CMake build definition; edit this file directly.
cse_add_runtime(particleman SHARED "particleman")
include("${CMAKE_CURRENT_LIST_DIR}/Sources.cmake")
if(MSVC)
  target_compile_options(particleman PRIVATE
    "$<$<COMPILE_LANGUAGE:C,CXX>:/W4>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/WX>"
    "$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:C,CXX>>:/Od>"
    "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:/O2>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/EHsc>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/GR>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/fp:precise>"
    "$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:C,CXX>>:/Zi>"
    "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:/Gy>"
    "$<$<AND:$<CONFIG:Release>,$<BOOL:${CSE_RELEASE_DIAGNOSTICS}>,$<COMPILE_LANGUAGE:C,CXX>>:/Zi>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/MP4>")
  set_property(TARGET particleman PROPERTY CXX_STANDARD 17)
  target_compile_definitions(particleman PRIVATE
    "$<$<CONFIG:Debug>:_DEBUG>"
    "$<$<CONFIG:Release>:NDEBUG>"
    WIN32
    _WINDOWS
    CLIENT_DLL
    _CRT_SECURE_NO_WARNINGS
    _CRT_NONSTDC_NO_WARNINGS)
  target_include_directories(particleman PRIVATE
    "${CSE_SDK_DIR}/particleman"
    "${CSE_SDK_DIR}/cl_dll"
    "${CSE_SDK_DIR}/engine"
    "${CSE_SDK_DIR}/common"
    "${CSE_SDK_DIR}/public"
    "${CSE_SDK_DIR}/pm_shared"
    "${CSE_SDK_DIR}/external"
    "${CSE_SDK_DIR}/dlls"
    "${CSE_SDK_DIR}/external/SDL3/include")
  set_property(TARGET particleman APPEND_STRING PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
  target_link_options(particleman PRIVATE
    "$<$<CONFIG:Release>:/OPT:ICF>"
    /OPT:REF
    "$<$<CONFIG:Debug>:/DEBUG>"
    "$<$<AND:$<CONFIG:Release>,$<BOOL:${CSE_RELEASE_DIAGNOSTICS}>>:/DEBUG>"
    /WX
    /SUBSYSTEM:WINDOWS
    /INCREMENTAL:NO)
  cse_game_module_exports(particleman "${CSE_ROOT}/cmake/exports/win32/particleman.def" "${CSE_ROOT}/cmake/exports/particleman.def")
  set_property(SOURCE "${CSE_SDK_DIR}/public/interface.cpp" APPEND PROPERTY COMPILE_OPTIONS
    "/FI${CSE_SDK_DIR}/particleman/compat/extdll.h"
    "/FI${CSE_SDK_DIR}/particleman/compat/util.h"
    "/FI${CSE_SDK_DIR}/particleman/compat/cbase.h")
  set_property(SOURCE "${CSE_SDK_DIR}/public/interface.cpp" APPEND PROPERTY COMPILE_DEFINITIONS
    BASEMONSTER_H
    "$<$<CONFIG:Debug>:_DEBUG>"
    "$<$<CONFIG:Release>:NDEBUG>"
    WIN32
    _WINDOWS
    CLIENT_DLL
    _CRT_SECURE_NO_WARNINGS
    _CRT_NONSTDC_NO_WARNINGS)
  set_property(SOURCE "${CSE_SDK_DIR}/public/interface.cpp" APPEND PROPERTY INCLUDE_DIRECTORIES
    "${CSE_SDK_DIR}/particleman/compat"
    "${CSE_SDK_DIR}/dlls"
    "${CSE_SDK_DIR}/common"
    "${CSE_SDK_DIR}/particleman"
    "${CSE_SDK_DIR}/cl_dll"
    "${CSE_SDK_DIR}/engine"
    "${CSE_SDK_DIR}/common"
    "${CSE_SDK_DIR}/public"
    "${CSE_SDK_DIR}/pm_shared"
    "${CSE_SDK_DIR}/external"
    "${CSE_SDK_DIR}/dlls"
    "${CSE_SDK_DIR}/external/SDL3/include")
else()
  target_compile_features(particleman PRIVATE cxx_std_17)
  target_compile_options(particleman PRIVATE "SHELL:-include \"${CSE_SDK_DIR}/public/cse_posix_crt.h\"")
  if(APPLE)
    target_compile_definitions(particleman PRIVATE OSX POSIX)
    target_link_options(particleman PRIVATE "-Wl,-no_deduplicate")
  endif()
  target_compile_options(particleman PRIVATE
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
  target_compile_definitions(particleman PRIVATE "$<$<CONFIG:Debug>:_DEBUG>" "$<$<CONFIG:Release>:NDEBUG>" CLIENT_DLL)
  target_include_directories(particleman PRIVATE
    "${CSE_SDK_DIR}/particleman"
    "${CSE_SDK_DIR}/cl_dll"
    "${CSE_SDK_DIR}/engine"
    "${CSE_SDK_DIR}/common"
    "${CSE_SDK_DIR}/public"
    "${CSE_SDK_DIR}/pm_shared"
    "${CSE_SDK_DIR}/external"
    "${CSE_SDK_DIR}/dlls"
    "${CSE_SDK_DIR}/external/SDL3/include")
  set_property(SOURCE "${CSE_SDK_DIR}/public/interface.cpp" APPEND PROPERTY COMPILE_OPTIONS
    -include
    "${CSE_SDK_DIR}/particleman/compat/extdll.h"
    -include
    "${CSE_SDK_DIR}/particleman/compat/util.h"
    -include
    "${CSE_SDK_DIR}/particleman/compat/cbase.h")
  set_property(SOURCE "${CSE_SDK_DIR}/public/interface.cpp" APPEND PROPERTY COMPILE_DEFINITIONS
    BASEMONSTER_H
    "$<$<CONFIG:Debug>:_DEBUG>"
    "$<$<CONFIG:Release>:NDEBUG>"
    CLIENT_DLL)
  set_property(SOURCE "${CSE_SDK_DIR}/public/interface.cpp" APPEND PROPERTY INCLUDE_DIRECTORIES
    "${CSE_SDK_DIR}/particleman/compat"
    "${CSE_SDK_DIR}/dlls"
    "${CSE_SDK_DIR}/common"
    "${CSE_SDK_DIR}/particleman"
    "${CSE_SDK_DIR}/cl_dll"
    "${CSE_SDK_DIR}/engine"
    "${CSE_SDK_DIR}/common"
    "${CSE_SDK_DIR}/public"
    "${CSE_SDK_DIR}/pm_shared"
    "${CSE_SDK_DIR}/external"
    "${CSE_SDK_DIR}/dlls"
    "${CSE_SDK_DIR}/external/SDL3/include")
endif()
cse_runtime_directory(particleman "valve/cl_dlls")
