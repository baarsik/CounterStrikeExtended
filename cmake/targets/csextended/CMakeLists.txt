cse_add_amxx_module(csextended)
include("${CMAKE_CURRENT_LIST_DIR}/Sources.cmake")
cse_link_webp(csextended)
include("${CSE_ROOT}/cmake/ExpatDependency.cmake")
cse_link_form_xml(csextended)
include("${CSE_ROOT}/cmake/YyjsonDependency.cmake")
cse_link_feature_file(csextended)
target_link_libraries(csextended PRIVATE ${CMAKE_DL_LIBS})

# attach.cpp takes the place of these two functions and calls them.
set_source_files_properties("${CSE_AMXX_SDK}/amxmodx/public/sdk/amxxmodule.cpp" TARGET_DIRECTORY csextended PROPERTIES
  COMPILE_DEFINITIONS "Meta_Attach=CseSdkMetaAttach;AMXX_Attach=CseSdkAmxxAttach")

# Its headers replace those of the AMXX SDK here.
set(rehlds_sdk "${CSE_ROOT}/src/external/rehlds-sdk")
set_source_files_properties("${CSE_ROOT}/src/amxx/csextended/rehlds/rehlds.cpp" TARGET_DIRECTORY csextended PROPERTIES
  INCLUDE_DIRECTORIES "${rehlds_sdk}/engine;${rehlds_sdk}/common;${rehlds_sdk}/dlls;${rehlds_sdk}/public")

# The Build release workflow passes the commit date.
set(CSE_AMXX_MODULE_DATE "" CACHE STRING "Date reported by the csextended AMXX module; empty uses the compile date")
target_compile_definitions(csextended PRIVATE "CSE_AMXX_MODULE_VERSION=\"${CSE_VERSION}\"")
if(CSE_AMXX_MODULE_DATE)
  target_compile_definitions(csextended PRIVATE "CSE_AMXX_MODULE_DATE=\"${CSE_AMXX_MODULE_DATE}\"")
endif()

set(deploy "${CSE_ROOT}/src/amxx/csextended/deploy")
set(configs "${CSE_AMXX_PACKAGE}/configs")
set(scripting "${CSE_AMXX_PACKAGE}/scripting")
set(data "${CSE_AMXX_PACKAGE}/data/csextended/forms")
set(modules "${CSE_AMXX_PACKAGE}/modules")
set(doc_images "${CMAKE_BINARY_DIR}/package/images")

add_custom_target(csextended_package_assets
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${configs}" "${scripting}/include" "${data}" "${doc_images}"
  COMMAND "${CMAKE_COMMAND}" -E rm -rf "${CSE_AMXX_PACKAGE}/data/cse_forms"
  COMMAND "${CMAKE_COMMAND}" -E rm -f
    "${modules}/cse_forms_amxx.dll" "${modules}/cse_extstats_amxx.dll"
    "${modules}/cse_forms_amxx_i386.so" "${modules}/cse_extstats_amxx_i386.so"
    "${configs}/cse_extstats.cfg" "${configs}/cse_forms.cfg"
    "${data}/showcase.form" "${scripting}/include/cse_extstats.inc" "${scripting}/include/cse_forms.inc"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${deploy}/csextended.cfg" "${configs}/"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${deploy}/csextended.inc" "${scripting}/include/"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${deploy}/examples/stats.sma" "${scripting}/example.sma"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${deploy}/examples/forms.sma" "${scripting}/cse_forms_example.sma"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different
    "${deploy}/examples/hud_competitive.sma" "${scripting}/cse_hud_competitive.sma"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${deploy}/examples/hud_zombie.sma" "${scripting}/cse_hud_zombie.sma"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different
    "${deploy}/examples/hud_deathmatch.sma" "${scripting}/cse_hud_deathmatch.sma"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different
    "${deploy}/forms/showcase.xaml" "${deploy}/forms/showcase-mark.webp"
    "${deploy}/forms/showcase-session.rgba" "${data}/"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different
    "${CSE_ROOT}/docs/extended-stats.md" "${CSE_ROOT}/docs/server-forms.md" "${CSE_ROOT}/docs/server-hud.md"
    "${CSE_ROOT}/docs/client-features.md" "${CMAKE_BINARY_DIR}/package/"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different
    "${CSE_ROOT}/docs/images/server-forms-showcase.png" "${doc_images}/"
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_BINARY_DIR}/package/licenses"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different
    "${rehlds_sdk}/LICENSE" "${CMAKE_BINARY_DIR}/package/licenses/REHLDS-SDK-LICENSE.txt"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different
    "${rehlds_sdk}/README.md" "${CMAKE_BINARY_DIR}/package/licenses/REHLDS-SDK-README.txt"
  VERBATIM COMMENT "Stage csextended module package assets")
add_dependencies(csextended csextended_package_assets)
