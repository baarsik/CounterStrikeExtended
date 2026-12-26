# Authoritative CMake build definition; edit this file directly.
include("${CMAKE_CURRENT_LIST_DIR}/../../GameApp.cmake")
target_sources(cse_macos_app_checks PRIVATE
  ${CSE_GAME_APP_SOURCES}
  "${CSE_SDK_DIR}/common/mac_settings_store.cpp"
  "${CSE_SDK_DIR}/macos_app/app_environment.cpp"
  "${CSE_SDK_DIR}/macos_app/game_data_receipt.mm"
  "${CSE_SDK_DIR}/macos_app/import_platform.mm"
  "${CSE_SDK_DIR}/macos_app/steam_process.cpp"
)
target_sources(cse_game_entry PRIVATE "${CSE_SDK_DIR}/macos_app/game_entry_main.cpp")
target_sources(cse_game_setup PRIVATE
  "${CSE_SDK_DIR}/macos_app/setup_main.mm"
  "${CSE_SDK_DIR}/macos_app/setup_window.mm"
)
