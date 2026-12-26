# Authoritative CMake build definition; edit this file directly.
include("${CMAKE_CURRENT_LIST_DIR}/../../GameApp.cmake")
target_sources(cse_windows_app_checks PRIVATE
  ${CSE_GAME_APP_SOURCES}
  "${CSE_SDK_DIR}/windows_app/app_environment.cpp"
  "${CSE_SDK_DIR}/windows_app/command_line.cpp"
  "${CSE_SDK_DIR}/windows_app/file_list.cpp"
  "${CSE_SDK_DIR}/windows_app/game_data_receipt.cpp"
  "${CSE_SDK_DIR}/windows_app/import_platform.cpp"
  "${CSE_SDK_DIR}/windows_app/steam_process.cpp"
  "${CSE_SDK_DIR}/windows_app/windows_text.cpp"
)
target_sources(cse_windows_app PRIVATE
  "${CSE_SDK_DIR}/windows_app/main.cpp"
  "${CSE_SDK_DIR}/windows_app/setup_window.cpp"
)
