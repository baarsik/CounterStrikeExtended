# Authoritative CMake build definition; edit this file directly.
cse_add_runtime(demoplayer SHARED "DemoPlayer")
include("${CMAKE_CURRENT_LIST_DIR}/Sources.cmake")
if(MSVC)
  target_compile_options(demoplayer PRIVATE
    "$<$<COMPILE_LANGUAGE:C,CXX>:/W4>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/WX>"
    "$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:C,CXX>>:/Od>"
    "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:/O2>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/EHsc>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/fp:precise>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/GS>"
    "$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:C,CXX>>:/Zi>"
    "$<$<AND:$<CONFIG:Release>,$<BOOL:${CSE_RELEASE_DIAGNOSTICS}>,$<COMPILE_LANGUAGE:C,CXX>>:/Zi>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/D_MBCS>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/MP>")
  set_property(TARGET demoplayer PROPERTY CXX_STANDARD 14)
  target_compile_definitions(demoplayer PRIVATE
    "$<$<CONFIG:Debug>:_DEBUG>"
    "$<$<CONFIG:Release>:NDEBUG>"
    WIN32
    _WINDOWS
    _USRDLL
    _USE_MATH_DEFINES)
  target_include_directories(demoplayer PRIVATE
    "${CSE_SDK_DIR}/HLTV/DemoPlayer/private"
    "${CSE_SDK_DIR}/HLTV/DemoPlayer/private/common"
    "${CSE_SDK_DIR}/HLTV/DemoPlayer/private/HLTV/common"
    "${CSE_SDK_DIR}/HLTV/DemoPlayer"
    "${CSE_SDK_DIR}/HLTV/DemoPlayer/private/public"
    "${CSE_SDK_DIR}/HLTV/DemoPlayer/private/public/steam"
    "${CSE_SDK_DIR}"
    "${CSE_SDK_DIR}/common")
  set_property(TARGET demoplayer APPEND_STRING PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
  target_link_options(demoplayer PRIVATE
    "$<$<CONFIG:Debug>:/DEBUG>"
    "$<$<CONFIG:Release>:/OPT:ICF>"
    "$<$<CONFIG:Release>:/OPT:REF>"
    "$<$<AND:$<CONFIG:Release>,$<BOOL:${CSE_RELEASE_DIAGNOSTICS}>>:/DEBUG>"
    /WX
    /LARGEADDRESSAWARE
    /DYNAMICBASE
    /NXCOMPAT
    "/MACHINE:${CSE_MSVC_MACHINE}"
    /SUBSYSTEM:WINDOWS
    /INCREMENTAL:NO)
  target_link_libraries(demoplayer PRIVATE kernel32.lib)
else()
  target_compile_features(demoplayer PRIVATE cxx_std_17)
  target_compile_options(demoplayer PRIVATE "SHELL:-include \"${CSE_SDK_DIR}/public/cse_posix_crt.h\"")
  if(APPLE)
    target_compile_definitions(demoplayer PRIVATE OSX POSIX)
    target_link_options(demoplayer PRIVATE "-Wl,-no_deduplicate")
  endif()
  target_compile_options(demoplayer PRIVATE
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
  target_compile_definitions(demoplayer PRIVATE
    "$<$<CONFIG:Debug>:_DEBUG>"
    "$<$<CONFIG:Release>:NDEBUG>"
    _USRDLL
    _USE_MATH_DEFINES)
  target_include_directories(demoplayer PRIVATE
    "${CSE_SDK_DIR}/HLTV/DemoPlayer/private"
    "${CSE_SDK_DIR}/HLTV/DemoPlayer/private/common"
    "${CSE_SDK_DIR}/HLTV/DemoPlayer/private/HLTV/common"
    "${CSE_SDK_DIR}/HLTV/DemoPlayer"
    "${CSE_SDK_DIR}/HLTV/DemoPlayer/private/public"
    "${CSE_SDK_DIR}/HLTV/DemoPlayer/private/public/steam"
    "${CSE_SDK_DIR}"
    "${CSE_SDK_DIR}/common")
endif()
cse_runtime_directory(demoplayer "")
