cmake_minimum_required(VERSION 3.25)
get_filename_component(CSE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
project(CseWindowsApp LANGUAGES CXX RC)
if(NOT WIN32)
  message(FATAL_ERROR "This fixture tests the Windows app's launch checks and import")
endif()
set(CMAKE_CXX_STANDARD 17)
set(CSE_SDK_DIR "${CSE_ROOT}/src")
set(app "${CSE_SDK_DIR}/windows_app")
set(shared "${CSE_SDK_DIR}/game_app")
set(common_tests "${CSE_ROOT}/tests/native/game_app")
add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/W4;/WX;/utf-8;/permissive->")
add_compile_definitions(UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
link_libraries(advapi32 bcrypt comctl32 ole32 shell32 shlwapi user32)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(generated "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(localization "${CSE_ROOT}/src/deploy/localization")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${CSE_ROOT}/tools/build_localization.py"
  --source "${localization}" --cache "${generated}/cache" --output "${generated}/runtime"
  --fallback-header "${generated}/ServerBrowserEnglish.generated.inc"
  --language-header "${generated}/InterfaceLanguages.generated.inc" COMMAND_ERROR_IS_FATAL ANY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${localization}/manifest.json")
set(CSE_VERSION "test")
set(CSE_WINDOWS_FILE_VERSION "0,0,0,0")
configure_file("${app}/app.rc.in" "${generated}/app.rc" @ONLY)
include_directories("${app}" "${shared}" "${common_tests}" "${generated}")
enable_testing()

add_library(checks STATIC "${app}/app_environment.cpp" "${app}/command_line.cpp" "${app}/file_list.cpp"
  "${app}/game_data_receipt.cpp" "${app}/import_platform.cpp" "${app}/steam_process.cpp" "${app}/windows_text.cpp"
  "${shared}/game_data_import.cpp" "${shared}/launch_checks.cpp" "${shared}/steam_library.cpp"
  "${shared}/steam_status.cpp" "${shared}/translation.cpp"
  "${CSE_SDK_DIR}/common/interface_language_preference.cpp")
link_libraries(checks)
add_executable(steam_library_tests "${common_tests}/steam_library_tests.cpp")
add_test(NAME windows-app-steam-library COMMAND steam_library_tests "${CMAKE_CURRENT_BINARY_DIR}/fixtures/library")
add_executable(translation_tests "${common_tests}/translation_tests.cpp")
add_test(NAME windows-app-translations COMMAND translation_tests)
add_executable(launch_checks_tests "${common_tests}/launch_checks_tests.cpp")
add_test(NAME windows-app-launch-checks COMMAND launch_checks_tests "${CMAKE_CURRENT_BINARY_DIR}/fixtures/launch")
add_executable(text_tests text_tests.cpp)
add_test(NAME windows-app-text COMMAND text_tests "${CMAKE_CURRENT_BINARY_DIR}/fixtures/text")
add_executable(game_data_tests game_data_tests.cpp)
add_test(NAME windows-app-game-data COMMAND game_data_tests "${CMAKE_CURRENT_BINARY_DIR}/fixtures/data")
add_executable(setup_window_tests setup_window_tests.cpp "${app}/setup_window.cpp" "${generated}/app.rc")
target_link_options(setup_window_tests PRIVATE /MANIFEST:NO)
# All write pictures of the window to a pictures folder for review.
foreach(part states behavior)
  add_test(NAME windows-app-setup-${part} COMMAND setup_window_tests "${CMAKE_CURRENT_BINARY_DIR}/fixtures/${part}"
    ${part})
endforeach()
file(READ "${localization}/manifest.json" manifest)
string(JSON last LENGTH "${manifest}" languages)
math(EXPR last "${last} - 1")
foreach(index RANGE ${last})
  string(JSON language MEMBER "${manifest}" languages ${index})
  add_test(NAME windows-app-setup-${language} COMMAND setup_window_tests
    "${CMAKE_CURRENT_BINARY_DIR}/fixtures/languages/${language}" ${language})
endforeach()
add_executable(entry_program WIN32 "${app}/main.cpp" "${app}/setup_window.cpp" "${generated}/app.rc")
target_link_options(entry_program PRIVATE /MANIFEST:NO)
add_library(steam_stub SHARED steam_stub.cpp)
add_executable(game_stub WIN32 game_stub.cpp)
add_test(NAME windows-app-entry COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/entry_tests.py"
  "${CMAKE_CURRENT_BINARY_DIR}/fixtures/entry" "$<TARGET_FILE:entry_program>" "$<TARGET_FILE:game_stub>"
  "$<TARGET_FILE:steam_stub>")
