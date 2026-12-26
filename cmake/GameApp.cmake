# Launch checks and game data import shared by the macOS and Windows apps.
set(CSE_GAME_APP_SOURCES
  "${CMAKE_CURRENT_LIST_DIR}/../src/game_app/game_data_import.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/../src/game_app/launch_checks.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/../src/game_app/steam_library.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/../src/game_app/steam_status.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/../src/game_app/translation.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/../src/common/interface_language_preference.cpp")
