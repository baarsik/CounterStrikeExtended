# Authoritative CMake build definition; edit this file directly.
include("${CMAKE_CURRENT_LIST_DIR}/../../ClangNonfatalWarnings.cmake")
target_sources(launcher PRIVATE
  "${CSE_SDK_DIR}/launcher/launcher.cpp"
  "${CSE_SDK_DIR}/launcher/common/commandline.cpp"
  "${CSE_SDK_DIR}/launcher/public/interface.cpp"
  "${CSE_SDK_DIR}/launcher/public/registry.cpp"
)
if(WIN32)
  target_sources(launcher PRIVATE
    "${CSE_SDK_DIR}/launcher/hl.rc"
  )
endif()
if(APPLE)
  target_sources(launcher PRIVATE "${CSE_SDK_DIR}/launcher/native/MacRuntimeSession.cpp")
  target_sources(launcher PRIVATE "${CSE_SDK_DIR}/launcher/native/VGui1HostImageOwner.cpp")
  set_property(SOURCE
    "${CSE_SDK_DIR}/launcher/native/MacRuntimeSession.cpp"
    "${CSE_SDK_DIR}/launcher/native/VGui1HostImageOwner.cpp"
    APPEND PROPERTY COMPILE_OPTIONS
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
if(APPLE AND CMAKE_SIZEOF_VOID_P EQUAL 8)
  target_sources(launcher PRIVATE "${CSE_SDK_DIR}/launcher/native/SocketImageOwner.cpp")
  cse_require_apple_main_image_publisher(launcher socket-v1)
  set_property(SOURCE "${CSE_SDK_DIR}/launcher/native/SocketImageOwner.cpp" APPEND PROPERTY COMPILE_OPTIONS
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
