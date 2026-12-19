# Authoritative CMake build definition; edit this file directly.
cse_add_runtime(hltv_core SHARED "Core")
include("${CMAKE_CURRENT_LIST_DIR}/Sources.cmake")
if(MSVC)
  target_compile_options(hltv_core PRIVATE
    "$<$<COMPILE_LANGUAGE:C,CXX>:/W4>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/WX>"
    "$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:C,CXX>>:/Od>"
    "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:/O2>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/EHsc>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/GR>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/fp:precise>"
    "$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:C,CXX>>:/RTC1>"
    "$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:C,CXX>>:/Zi>"
    "$<$<AND:$<CONFIG:Release>,$<BOOL:${CSE_RELEASE_DIAGNOSTICS}>,$<COMPILE_LANGUAGE:C,CXX>>:/Zi>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/MP>")
  set_property(TARGET hltv_core PROPERTY CXX_STANDARD 17)
  target_compile_definitions(hltv_core PRIVATE
    "$<$<CONFIG:Debug>:_DEBUG>"
    "$<$<CONFIG:Release>:NDEBUG>"
    WIN32
    _WINDOWS
    _USRDLL
    NOMINMAX
    _CRT_SECURE_NO_WARNINGS
    _WINSOCK_DEPRECATED_NO_WARNINGS)
  target_include_directories(hltv_core PRIVATE
    "${CSE_SDK_DIR}/HLTV/Core/private"
    "${CSE_SDK_DIR}/HLTV/Core/private/public"
    "${CSE_SDK_DIR}/HLTV/Core/private/common"
    "${CSE_SDK_DIR}/HLTV/common"
    "${CSE_SDK_DIR}/launcher/public"
    "${CSE_SDK_DIR}")
  set_property(TARGET hltv_core APPEND_STRING PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
  target_link_options(hltv_core PRIVATE
    "$<$<CONFIG:Debug>:/DEBUG>"
    "$<$<CONFIG:Release>:/OPT:ICF>"
    "$<$<CONFIG:Release>:/OPT:REF>"
    "$<$<AND:$<CONFIG:Release>,$<BOOL:${CSE_RELEASE_DIAGNOSTICS}>>:/DEBUG>"
    /WX
    "/MACHINE:${CSE_MSVC_MACHINE}"
    /SUBSYSTEM:WINDOWS
    "/EXPORT:CreateInterface,@1"
    /INCREMENTAL:NO)
  target_link_libraries(hltv_core PRIVATE ws2_32.lib)
else()
  target_compile_features(hltv_core PRIVATE cxx_std_17)
  target_compile_options(hltv_core PRIVATE "SHELL:-include \"${CSE_SDK_DIR}/public/cse_posix_crt.h\"")
  if(APPLE)
    target_compile_definitions(hltv_core PRIVATE OSX POSIX)
    target_link_options(hltv_core PRIVATE "-Wl,-no_deduplicate")
  endif()
  target_compile_options(hltv_core PRIVATE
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
  target_compile_definitions(hltv_core PRIVATE
    "$<$<CONFIG:Debug>:_DEBUG>"
    "$<$<CONFIG:Release>:NDEBUG>"
    _USRDLL
    NOMINMAX
    _WINSOCK_DEPRECATED_NO_WARNINGS)
  target_include_directories(hltv_core PRIVATE
    "${CSE_SDK_DIR}/HLTV/Core/private"
    "${CSE_SDK_DIR}/HLTV/Core/private/public"
    "${CSE_SDK_DIR}/HLTV/Core/private/common"
    "${CSE_SDK_DIR}/HLTV/common"
    "${CSE_SDK_DIR}/launcher/public"
    "${CSE_SDK_DIR}")
endif()
cse_runtime_directory(hltv_core "")

# Split-packet compression uses the pinned native bzip2 provider.
foreach(config Debug Release)
  cse_source_dependency_include("${CSE_SDK_DIR}/HLTV/common/NetChannel.cpp" ${config}
    "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/include")
endforeach()
cse_link_import(hltv_core Debug "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/debug/lib/bz2d.lib")
cse_link_import(hltv_core Release "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/lib/bz2.lib")
