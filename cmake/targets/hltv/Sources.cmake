# Authoritative CMake build definition; edit this file directly.
include("${CMAKE_CURRENT_LIST_DIR}/../../ClangNonfatalWarnings.cmake")
target_sources(hltv PRIVATE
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
)
if(WIN32)
  target_sources(hltv PRIVATE
    "${CSE_SDK_DIR}/HLTV/Console/hltv.rc"
  )
endif()
if(APPLE)
  set_property(SOURCE "${CSE_SDK_DIR}/HLTV/Console/TextConsoleWin32.cpp" PROPERTY HEADER_FILE_ONLY TRUE)
  target_sources(hltv PRIVATE "${CSE_SDK_DIR}/HLTV/Console/TextConsolePosix.cpp")
  target_sources(hltv PRIVATE "${CSE_SDK_DIR}/HLTV/Console/PosixSystem.cpp")
endif()
if(NOT WIN32)
  target_sources(hltv PRIVATE "${CSE_SDK_DIR}/common/legacy_wide_format.cpp")
  if(MSVC)
    set_property(SOURCE "${CSE_SDK_DIR}/common/legacy_wide_format.cpp" APPEND PROPERTY COMPILE_OPTIONS /EHs-c- /fp:precise)
  else()
    set_property(SOURCE "${CSE_SDK_DIR}/common/legacy_wide_format.cpp" APPEND PROPERTY COMPILE_OPTIONS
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
      -fno-exceptions
      -frtti
      -funwind-tables)
  endif()
endif()
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
  set_property(SOURCE "${CSE_SDK_DIR}/HLTV/Core/private/common/BaseSystemModule.cpp" PROPERTY HEADER_FILE_ONLY TRUE)
  target_sources(hltv PRIVATE "${CSE_SDK_DIR}/common/native/BaseSystemModule.cpp")
  if(MSVC)
    set_property(SOURCE "${CSE_SDK_DIR}/common/native/BaseSystemModule.cpp" APPEND PROPERTY COMPILE_OPTIONS /EHsc)
  else()
    set_property(SOURCE "${CSE_SDK_DIR}/common/native/BaseSystemModule.cpp" APPEND PROPERTY COMPILE_OPTIONS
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
endif()
