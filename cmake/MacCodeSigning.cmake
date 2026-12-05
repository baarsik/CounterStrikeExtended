include_guard(GLOBAL)

# Optional distribution signing. An empty identity keeps the linker's ad-hoc
# signatures and the browser host's ad-hoc seals. A real identity signs images
# inside their link step, so hashes pinned into launchers describe signed bytes.
set(CSE_MACOS_CODESIGN_IDENTITY "" CACHE STRING
  "macOS code-signing identity for pinned runtime images and the browser host; empty keeps ad-hoc signatures")
option(CSE_MACOS_CODESIGN_HARDENED_RUNTIME "Enable the hardened runtime when signing with CSE_MACOS_CODESIGN_IDENTITY" ON)
option(CSE_MACOS_CODESIGN_TIMESTAMP "Request a secure timestamp when signing with CSE_MACOS_CODESIGN_IDENTITY" ON)

if(APPLE)
  # Changing the signing inputs relinks signed targets, which re-signs them and
  # regenerates every cohort header that pins their hashes. CONFIGURE only
  # rewrites the stamp when its content changes.
  set(CSE_MACOS_CODESIGN_STAMP "${CMAKE_BINARY_DIR}/codesign/signing-inputs.txt")
  file(CONFIGURE OUTPUT "${CSE_MACOS_CODESIGN_STAMP}" CONTENT
    "identity=${CSE_MACOS_CODESIGN_IDENTITY}\nhardened_runtime=${CSE_MACOS_CODESIGN_HARDENED_RUNTIME}\ntimestamp=${CSE_MACOS_CODESIGN_TIMESTAMP}\n")
endif()

# Arguments for /usr/bin/codesign, excluding entitlements and the path.
function(cse_macos_codesign_arguments output)
  if(CSE_MACOS_CODESIGN_IDENTITY STREQUAL "")
    set(arguments --force --sign - --timestamp=none)
  else()
    set(arguments --force --sign "${CSE_MACOS_CODESIGN_IDENTITY}")
    if(CSE_MACOS_CODESIGN_HARDENED_RUNTIME)
      list(APPEND arguments --options runtime)
    endif()
    if(CSE_MACOS_CODESIGN_TIMESTAMP)
      list(APPEND arguments --timestamp)
    else()
      list(APPEND arguments --timestamp=none)
    endif()
  endif()
  set(${output} "${arguments}" PARENT_SCOPE)
endfunction()

# Relink a target whenever the signing inputs change.
function(cse_macos_codesign_depends target)
  if(APPLE)
    set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS "${CSE_MACOS_CODESIGN_STAMP}")
  endif()
endfunction()

# Sign an image whose whole-file hash a launcher pins. Call it last in the
# owning directory so no later build event changes the signed bytes. The
# command is part of the link step, so cohort headers that depend on the
# target always hash the signed file, and an up-to-date build never re-signs.
function(cse_macos_sign_pinned_image target)
  if(NOT APPLE)
    return()
  endif()
  cse_macos_codesign_depends(${target})
  if(CSE_MACOS_CODESIGN_IDENTITY STREQUAL "")
    return()
  endif()
  cse_macos_codesign_arguments(arguments)
  add_custom_command(TARGET ${target} POST_BUILD
    COMMAND /usr/bin/codesign ${arguments} "$<TARGET_FILE:${target}>"
    COMMENT "Sign ${target} before binding its cohort hash" VERBATIM)
endfunction()
