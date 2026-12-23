# Authoritative CMake build definition; edit this file directly.
# Programs of the macOS app bundle. They are not runtime targets, so they stay
# out of the runtime directory; tools/package_macos.py puts them in the bundle.
add_library(cse_macos_app_checks STATIC)
add_executable(cse_game_entry)
add_executable(cse_game_setup)
include("${CMAKE_CURRENT_LIST_DIR}/Sources.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../../Localization.cmake")
cse_localization_assets(cse_macos_app_checks)
set_target_properties(cse_game_entry PROPERTIES OUTPUT_NAME CSEGameEntry)
set_target_properties(cse_game_setup PROPERTIES OUTPUT_NAME CSEGameSetup)
foreach(target cse_macos_app_checks cse_game_entry cse_game_setup)
  target_compile_features(${target} PRIVATE cxx_std_17)
  set_target_properties(${target} PROPERTIES OBJCXX_STANDARD 17 OBJCXX_STANDARD_REQUIRED YES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/macos_app/$<CONFIG>")
  target_compile_definitions(${target} PRIVATE "$<$<CONFIG:Debug>:_DEBUG>")
  target_compile_options(${target} PRIVATE
    "$<$<CONFIG:Debug>:-O0>"
    "$<$<CONFIG:Debug>:-g>"
    "$<$<CONFIG:Release>:-O2>"
    -Wall
    -Wextra
    -Werror
    "$<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>")
endforeach()
target_link_libraries(cse_macos_app_checks PRIVATE
  "-framework ApplicationServices"
  "-framework Foundation"
  "-framework Security")
target_link_libraries(cse_game_entry PRIVATE cse_macos_app_checks)
target_link_libraries(cse_game_setup PRIVATE cse_macos_app_checks "-framework AppKit")
add_custom_target(cse_macos_app DEPENDS cse_game_entry cse_game_setup)
