# Authoritative CMake build definition; edit this file directly.
cse_add_runtime(hltv_proxy SHARED "proxy")
include("${CMAKE_CURRENT_LIST_DIR}/Sources.cmake")
if(MSVC)
  target_compile_options(hltv_proxy PRIVATE
    "$<$<COMPILE_LANGUAGE:C,CXX>:/W4>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/WX>"
    "$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:C,CXX>>:/Od>"
    "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:/O2>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/EHsc>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/GR>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/fp:precise>"
    "$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:C,CXX>>:/RTC1>"
    "$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:C,CXX>>:/Zi>")
  set_property(TARGET hltv_proxy PROPERTY CXX_STANDARD 17)
  target_compile_definitions(hltv_proxy PRIVATE
    "$<$<CONFIG:Debug>:_DEBUG>"
    WIN32
    _WINDOWS
    _USRDLL
    NOMINMAX
    _CRT_SECURE_NO_WARNINGS
    _CRT_NONSTDC_NO_WARNINGS
    _WINSOCK_DEPRECATED_NO_WARNINGS)
  target_include_directories(hltv_proxy PRIVATE
    "${CSE_SDK_DIR}/HLTV/Core/private"
    "${CSE_SDK_DIR}/HLTV/Core/private/public"
    "${CSE_SDK_DIR}/HLTV/Core/private/common"
    "${CSE_SDK_DIR}/HLTV/Director"
    "${CSE_SDK_DIR}/HLTV/common"
    "${CSE_SDK_DIR}"
    "${CSE_SDK_DIR}/game_shared"
    "${CSE_SDK_DIR}/public")
  set_property(TARGET hltv_proxy APPEND_STRING PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
  target_link_options(hltv_proxy PRIVATE
    "$<$<CONFIG:Debug>:/DEBUG>"
    "$<$<CONFIG:Release>:/OPT:ICF>"
    "$<$<CONFIG:Release>:/OPT:REF>"
    "$<$<AND:$<CONFIG:Release>,$<BOOL:${CSE_RELEASE_DIAGNOSTICS}>>:/DEBUG>"
    /WX
    "/MACHINE:${CSE_MSVC_MACHINE}"
    /SUBSYSTEM:WINDOWS
    "/EXPORT:CreateInterface,@1"
    /INCREMENTAL:NO)
  target_link_libraries(hltv_proxy PRIVATE ws2_32.lib)
  cse_link_steam(hltv_proxy Debug)
  target_compile_options(hltv_proxy PRIVATE
    "$<$<AND:$<CONFIG:Release>,$<BOOL:${CSE_RELEASE_DIAGNOSTICS}>,$<COMPILE_LANGUAGE:C,CXX>>:/Zi>")
  cse_link_steam(hltv_proxy Release)
else()
  target_compile_features(hltv_proxy PRIVATE cxx_std_17)
  target_compile_options(hltv_proxy PRIVATE "SHELL:-include \"${CSE_SDK_DIR}/public/cse_posix_crt.h\"")
  if(APPLE)
    target_compile_definitions(hltv_proxy PRIVATE OSX POSIX)
    target_link_options(hltv_proxy PRIVATE "-Wl,-no_deduplicate")
  endif()
  target_compile_options(hltv_proxy PRIVATE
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
  target_compile_definitions(hltv_proxy PRIVATE
    "$<$<CONFIG:Debug>:_DEBUG>"
    _USRDLL
    NOMINMAX
    _WINSOCK_DEPRECATED_NO_WARNINGS)
  target_include_directories(hltv_proxy PRIVATE
    "${CSE_SDK_DIR}/HLTV/Core/private"
    "${CSE_SDK_DIR}/HLTV/Core/private/public"
    "${CSE_SDK_DIR}/HLTV/Core/private/common"
    "${CSE_SDK_DIR}/HLTV/Director"
    "${CSE_SDK_DIR}/HLTV/common"
    "${CSE_SDK_DIR}"
    "${CSE_SDK_DIR}/game_shared"
    "${CSE_SDK_DIR}/public")
  cse_link_steam(hltv_proxy Debug)
  cse_link_steam(hltv_proxy Release)
endif()
cse_runtime_directory(hltv_proxy "")

# Split-packet compression uses the pinned native bzip2 provider.
foreach(config Debug Release)
  cse_source_dependency_include("${CSE_SDK_DIR}/HLTV/common/NetChannel.cpp" ${config}
    "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/include")
endforeach()
cse_link_import(hltv_proxy Debug "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/debug/lib/bz2d.lib")
cse_link_import(hltv_proxy Release "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/lib/bz2.lib")

# Shared image codec uses the same CRT as this module.
cse_link_webp(hltv_proxy)
if(MSVC)
  set_property(SOURCE "${CSE_SDK_DIR}/common/image_codec.cpp" APPEND PROPERTY COMPILE_OPTIONS /EHsc)
else()
  set_property(SOURCE "${CSE_SDK_DIR}/common/image_codec.cpp" APPEND PROPERTY COMPILE_OPTIONS -fexceptions)
endif()
