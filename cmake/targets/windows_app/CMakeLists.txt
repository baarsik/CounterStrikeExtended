# Authoritative CMake build definition; edit this file directly.
# The program that starts the installed game. It is not a runtime target, so it
# stays out of the runtime directory; tools/package_windows.py puts it above it.
add_library(cse_windows_app_checks STATIC)
add_executable(cse_windows_app WIN32)
include("${CMAKE_CURRENT_LIST_DIR}/Sources.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../../Localization.cmake")
cse_localization_assets(cse_windows_app_checks)

# A version like 202612.2 does not fit the 16-bit fields of a Windows file version.
set(CSE_WINDOWS_FILE_VERSION "0,0,0,0")
if(CSE_VERSION MATCHES "^([0-9][0-9][0-9][0-9])([0-9][0-9])\\.([0-9]+)$")
  math(EXPR month "${CMAKE_MATCH_2}")
  set(CSE_WINDOWS_FILE_VERSION "${CMAKE_MATCH_1},${month},${CMAKE_MATCH_3},0")
endif()
configure_file("${CSE_SDK_DIR}/windows_app/app.rc.in" "${CMAKE_CURRENT_BINARY_DIR}/app.rc" @ONLY)
target_sources(cse_windows_app PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/app.rc")
target_include_directories(cse_windows_app PRIVATE "${CSE_SDK_DIR}/windows_app")

foreach(target cse_windows_app_checks cse_windows_app)
  target_compile_features(${target} PRIVATE cxx_std_17)
  # The program must run, and report damage, even when the runtime libraries are missing.
  set_target_properties(${target} PROPERTIES
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/windows_app/$<CONFIG>")
  target_compile_definitions(${target} PRIVATE
    "$<$<CONFIG:Debug>:_DEBUG>"
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    _CRT_SECURE_NO_WARNINGS)
  target_compile_options(${target} PRIVATE
    "$<$<COMPILE_LANGUAGE:CXX>:/W4>"
    "$<$<COMPILE_LANGUAGE:CXX>:/WX>"
    "$<$<COMPILE_LANGUAGE:CXX>:/EHsc>"
    "$<$<COMPILE_LANGUAGE:CXX>:/permissive->"
    "$<$<COMPILE_LANGUAGE:CXX>:/utf-8>"
    "$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:CXX>>:/Od>"
    "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:CXX>>:/O2>")
endforeach()
set_target_properties(cse_windows_app PROPERTIES OUTPUT_NAME "Counter-Strike Extended")
target_link_options(cse_windows_app PRIVATE /MANIFEST:NO /DYNAMICBASE /NXCOMPAT)
target_link_libraries(cse_windows_app_checks PUBLIC
  advapi32.lib bcrypt.lib ole32.lib shell32.lib shlwapi.lib)
target_link_libraries(cse_windows_app PRIVATE cse_windows_app_checks comctl32.lib user32.lib)
