# Authoritative CMake build definition; edit this file directly.
target_sources(cse_macos_app_checks PRIVATE
  "${CSE_SDK_DIR}/macos_app/app_environment.cpp"
  "${CSE_SDK_DIR}/macos_app/game_data_import.mm"
  "${CSE_SDK_DIR}/macos_app/game_data_receipt.mm"
  "${CSE_SDK_DIR}/macos_app/launch_checks.cpp"
  "${CSE_SDK_DIR}/macos_app/steam_library.cpp"
  "${CSE_SDK_DIR}/macos_app/steam_status.cpp"
)
target_sources(cse_game_entry PRIVATE "${CSE_SDK_DIR}/macos_app/game_entry_main.cpp")
target_sources(cse_game_setup PRIVATE
  "${CSE_SDK_DIR}/macos_app/setup_main.mm"
  "${CSE_SDK_DIR}/macos_app/setup_window.mm"
)
