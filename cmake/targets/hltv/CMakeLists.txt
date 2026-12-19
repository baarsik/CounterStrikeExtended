# Authoritative CMake build definition; edit this file directly.
cse_add_runtime(hltv EXECUTABLE "hltv")
include("${CMAKE_CURRENT_LIST_DIR}/Sources.cmake")
if(MSVC)
  target_compile_options(hltv PRIVATE
    "$<$<COMPILE_LANGUAGE:C,CXX>:/W4>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/WX>"
    "$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:C,CXX>>:/Od>"
    "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:/O2>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/GR>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/fp:precise>"
    "$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:C,CXX>>:/RTC1>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/Gy>"
    "$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:C,CXX>>:/Zi>")
  set_property(TARGET hltv PROPERTY CXX_STANDARD 17)
  target_compile_definitions(hltv PRIVATE
    "$<$<CONFIG:Debug>:_DEBUG>"
    WIN32
    _WINDOWS
    HLTV_CONSOLE
    CLIENT_DLL
    NOMINMAX
    UTL_ENGINE_ASSERTS
    _CRT_SECURE_NO_WARNINGS
    _CRT_NONSTDC_NO_WARNINGS)
  target_include_directories(hltv PRIVATE
    "${CSE_SDK_DIR}/HLTV/Core/private"
    "${CSE_SDK_DIR}/HLTV/Core/private/common"
    "${CSE_SDK_DIR}/HLTV/Console"
    "${CSE_SDK_DIR}/HLTV/common"
    "${CSE_SDK_DIR}/engine"
    "${CSE_SDK_DIR}/vgui2/src/public"
    "${CSE_SDK_DIR}/public"
    "${CSE_SDK_DIR}/common"
    "${CSE_SDK_DIR}")
  set_property(TARGET hltv APPEND_STRING PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
  target_link_options(hltv PRIVATE
    /OPT:REF
    "$<$<CONFIG:Debug>:/DEBUG>"
    "$<$<AND:$<CONFIG:Release>,$<BOOL:${CSE_RELEASE_DIAGNOSTICS}>>:/DEBUG>"
    /WX
    /LARGEADDRESSAWARE
    "/MACHINE:${CSE_MSVC_MACHINE}"
    /SUBSYSTEM:WINDOWS
    "/EXPORT:CreateInterface,@1"
    /INCREMENTAL:NO)
  target_compile_options(hltv PRIVATE
    "$<$<AND:$<CONFIG:Release>,$<BOOL:${CSE_RELEASE_DIAGNOSTICS}>,$<COMPILE_LANGUAGE:C,CXX>>:/Zi>")
  set_property(SOURCE
    "${CSE_SDK_DIR}/HLTV/Console/System.cpp"
    "${CSE_SDK_DIR}/HLTV/Console/TextConsole.cpp"
    "${CSE_SDK_DIR}/HLTV/Console/TextConsoleWin32.cpp"
    "${CSE_SDK_DIR}/HLTV/common/common.cpp"
    "${CSE_SDK_DIR}/HLTV/common/random.cpp"
    "${CSE_SDK_DIR}/HLTV/Core/private/common/BaseSystemModule.cpp"
    "${CSE_SDK_DIR}/common/ObjectList.cpp"
    "${CSE_SDK_DIR}/common/TokenLine.cpp"
    "${CSE_SDK_DIR}/engine/interface.cpp"
    "${CSE_SDK_DIR}/engine/KeyValues.cpp"
    "${CSE_SDK_DIR}/engine/utlbuffer.cpp"
    "${CSE_SDK_DIR}/engine/utlsymbol.cpp"
    "${CSE_SDK_DIR}/engine/MemPool.cpp"
    "${CSE_SDK_DIR}/engine/controls.cpp"
    "${CSE_SDK_DIR}/vgui2/controls/controls.cpp"
    "${CSE_SDK_DIR}/vgui2/controls/Panel.cpp"
    "${CSE_SDK_DIR}/vgui2/controls/Tooltip.cpp"
    "${CSE_SDK_DIR}/vgui2/controls/TextEntry.cpp"
    "${CSE_SDK_DIR}/common/TextEntryClipboard.cpp"
    "${CSE_SDK_DIR}/vgui2/controls/Menu.cpp"
    "${CSE_SDK_DIR}/vgui2/controls/ScrollBar.cpp"
    "${CSE_SDK_DIR}/vgui2/controls/MenuItem.cpp"
    "${CSE_SDK_DIR}/vgui2/controls/TextImage.cpp"
    "${CSE_SDK_DIR}/vgui2/controls/ScrollBarSlider.cpp"
    "${CSE_SDK_DIR}/vgui2/controls/Label.cpp"
    "${CSE_SDK_DIR}/vgui2/controls/Button.cpp"
    "${CSE_SDK_DIR}/vgui2/controls/Image.cpp"
    APPEND PROPERTY COMPILE_OPTIONS /EHsc)
else()
  target_compile_features(hltv PRIVATE cxx_std_17)
  target_compile_options(hltv PRIVATE "SHELL:-include \"${CSE_SDK_DIR}/public/cse_posix_crt.h\"")
  if(APPLE)
    target_compile_definitions(hltv PRIVATE OSX POSIX)
    target_link_options(hltv PRIVATE "-Wl,-no_deduplicate")
  endif()
  target_compile_options(hltv PRIVATE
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
  target_compile_definitions(hltv PRIVATE "$<$<CONFIG:Debug>:_DEBUG>" HLTV_CONSOLE CLIENT_DLL NOMINMAX UTL_ENGINE_ASSERTS)
  target_include_directories(hltv PRIVATE
    "${CSE_SDK_DIR}/HLTV/Core/private"
    "${CSE_SDK_DIR}/HLTV/Core/private/common"
    "${CSE_SDK_DIR}/HLTV/Console"
    "${CSE_SDK_DIR}/HLTV/common"
    "${CSE_SDK_DIR}/engine"
    "${CSE_SDK_DIR}/vgui2/src/public"
    "${CSE_SDK_DIR}/public"
    "${CSE_SDK_DIR}/common"
    "${CSE_SDK_DIR}")
  set_property(SOURCE "${CSE_SDK_DIR}/common/TextEntryClipboard.cpp" APPEND PROPERTY COMPILE_OPTIONS
    "$<$<CONFIG:Debug>:-O0>"
    "$<$<CONFIG:Release>:-O2>"
    -Wall
    -Wextra
    -Werror=shorten-64-to-32
    -Werror=pointer-to-int-cast
    -ffp-model=precise
    -ffp-contract=off
    ${CSE_CLANG_NONFATAL_WARNINGS}
    -Wno-overriding-option
    -Werror
    -fexceptions
    -frtti
    -funwind-tables)
endif()
cse_runtime_directory(hltv "")
