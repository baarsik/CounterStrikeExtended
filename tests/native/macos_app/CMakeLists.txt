cmake_minimum_required(VERSION 3.25)
get_filename_component(CSE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
include("${CSE_ROOT}/cmake/PlatformDefaults.cmake")
project(CseMacApp LANGUAGES C CXX OBJCXX)
if(NOT APPLE)
  message(FATAL_ERROR "This fixture tests the macOS app's launch checks and import")
endif()
option(CSE_MACOS_APP_SANITIZERS "Instrument the app sources and tests with ASan/UBSan" OFF)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_OBJCXX_STANDARD 17)
set(app "${CSE_ROOT}/src/macos_app")
set(shared "${CSE_ROOT}/src/game_app")
set(common_tests "${CSE_ROOT}/tests/native/game_app")
add_compile_options(-Wall -Wextra -Werror "$<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>")
if(CSE_MACOS_APP_SANITIZERS)
  add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
endif()
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(generated "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(localization "${CSE_ROOT}/src/deploy/localization")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${CSE_ROOT}/tools/build_localization.py"
  --source "${localization}" --cache "${generated}/cache" --output "${generated}/runtime"
  --fallback-header "${generated}/ServerBrowserEnglish.generated.inc"
  --language-header "${generated}/InterfaceLanguages.generated.inc" COMMAND_ERROR_IS_FATAL ANY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${localization}/manifest.json")
include_directories("${app}" "${shared}" "${common_tests}" "${generated}")
enable_testing()
add_executable(steam_library_tests "${common_tests}/steam_library_tests.cpp" "${shared}/steam_library.cpp")
add_test(NAME macos-app-steam-library COMMAND steam_library_tests "${CMAKE_CURRENT_BINARY_DIR}/fixtures/library")
add_executable(translation_tests "${common_tests}/translation_tests.cpp" "${shared}/translation.cpp")
add_test(NAME macos-app-translations COMMAND translation_tests)
add_executable(game_data_tests game_data_tests.mm "${shared}/game_data_import.cpp" "${app}/game_data_receipt.mm"
  "${app}/import_platform.mm" "${shared}/steam_library.cpp" "${shared}/translation.cpp")
target_link_libraries(game_data_tests PRIVATE "-framework Foundation")
add_test(NAME macos-app-game-data COMMAND game_data_tests "${CMAKE_CURRENT_BINARY_DIR}/fixtures/data")
add_test(NAME macos-app-no-space COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/no_space.sh"
  "$<TARGET_FILE:game_data_tests>" "${CMAKE_CURRENT_BINARY_DIR}/fixtures/space")
add_executable(launch_checks_tests "${common_tests}/launch_checks_tests.cpp" "${shared}/launch_checks.cpp"
  "${shared}/steam_status.cpp" "${shared}/game_data_import.cpp" "${shared}/steam_library.cpp"
  "${shared}/translation.cpp" "${app}/game_data_receipt.mm" "${app}/import_platform.mm")
target_link_libraries(launch_checks_tests PRIVATE "-framework Foundation")
add_test(NAME macos-app-launch-checks COMMAND launch_checks_tests "${CMAKE_CURRENT_BINARY_DIR}/fixtures/launch")
add_executable(setup_window_tests setup_window_tests.mm "${app}/setup_window.mm" "${shared}/game_data_import.cpp"
  "${app}/game_data_receipt.mm" "${app}/import_platform.mm" "${shared}/steam_library.cpp" "${shared}/translation.cpp")
target_link_libraries(setup_window_tests PRIVATE "-framework AppKit")
# Writes a picture of every state to fixtures/window/pictures for review.
add_test(NAME macos-app-setup-window COMMAND setup_window_tests "${CMAKE_CURRENT_BINARY_DIR}/fixtures/window"
  "${CSE_ROOT}/src/deploy/macos/Game.icns")
add_executable(entry_program "${app}/game_entry_main.cpp" "${app}/app_environment.cpp" "${app}/steam_process.cpp"
  "${app}/game_data_receipt.mm" "${app}/import_platform.mm" "${shared}/launch_checks.cpp" "${shared}/steam_status.cpp")
target_link_libraries(entry_program PRIVATE "-framework ApplicationServices" "-framework Foundation"
  "-framework Security")
add_library(steam_stub SHARED steam_stub.c)
add_executable(program_stub program_stub.c)
add_test(NAME macos-app-entry COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/entry_tests.py"
  "${CMAKE_CURRENT_BINARY_DIR}/fixtures/entry" "$<TARGET_FILE:entry_program>" "$<TARGET_FILE:program_stub>"
  "$<TARGET_FILE:steam_stub>")
