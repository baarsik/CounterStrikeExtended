# Authoritative CMake build definition; edit this file directly.
cse_add_runtime(launcher EXECUTABLE "hl")
include("${CMAKE_CURRENT_LIST_DIR}/Sources.cmake")
if(MSVC)
  target_compile_options(launcher PRIVATE
    "$<$<COMPILE_LANGUAGE:C,CXX>:/W4>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/WX>"
    "$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:C,CXX>>:/Od>"
    "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:/O2>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/EHsc>"
    "$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:C,CXX>>:/RTC1>"
    "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:/Gy>"
    "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:/Oi>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/sdl>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/permissive->"
    "$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:C,CXX>>:/Zi>"
    "$<$<AND:$<CONFIG:Release>,$<BOOL:${CSE_RELEASE_DIAGNOSTICS}>,$<COMPILE_LANGUAGE:C,CXX>>:/Zi>"
    "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:/GL>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/D_MBCS>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/MP>")
  set_property(TARGET launcher PROPERTY CXX_STANDARD 14)
  target_compile_definitions(launcher PRIVATE
    "$<$<CONFIG:Debug>:_DEBUG>"
    WIN32
    _WINDOWS
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    _CRT_SECURE_NO_WARNINGS)
  target_include_directories(launcher PRIVATE "${CSE_SDK_DIR}/launcher")
  set_property(TARGET launcher APPEND_STRING PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
  target_link_options(launcher PRIVATE
    "$<$<CONFIG:Debug>:/DEBUG>"
    "$<$<CONFIG:Release>:/OPT:ICF>"
    "$<$<CONFIG:Release>:/OPT:REF>"
    "$<$<AND:$<CONFIG:Release>,$<BOOL:${CSE_RELEASE_DIAGNOSTICS}>>:/DEBUG>"
    /WX
    "$<$<CONFIG:Release>:/LARGEADDRESSAWARE>"
    /DYNAMICBASE
    /NXCOMPAT
    "$<$<CONFIG:Release>:/RELEASE>"
    "$<$<CONFIG:Release>:/LTCG>"
    "/MACHINE:${CSE_MSVC_MACHINE}"
    /SUBSYSTEM:WINDOWS
    /INCREMENTAL:NO)
  target_sources(launcher PRIVATE "${CSE_SDK_DIR}/launcher/hl.def")
  target_link_libraries(launcher PRIVATE user32.lib advapi32.lib ws2_32.lib)
else()
  target_compile_features(launcher PRIVATE cxx_std_17)
  target_compile_options(launcher PRIVATE "SHELL:-include \"${CSE_SDK_DIR}/public/cse_posix_crt.h\"")
  if(APPLE)
    target_compile_definitions(launcher PRIVATE OSX POSIX)
  endif()
  target_compile_options(launcher PRIVATE "$<$<CONFIG:Release>:-flto>")
  target_link_options(launcher PRIVATE "$<$<CONFIG:Release>:-flto>")
  if(APPLE)
    target_link_options(launcher PRIVATE "-Wl,-no_deduplicate")
  endif()
  target_compile_options(launcher PRIVATE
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
  target_compile_definitions(launcher PRIVATE "$<$<CONFIG:Debug>:_DEBUG>" WIN32_LEAN_AND_MEAN NOMINMAX)
  target_include_directories(launcher PRIVATE "${CSE_SDK_DIR}/launcher")
endif()
cse_runtime_directory(launcher "")
