cse_add_amxx_module(csextended)
include("${CMAKE_CURRENT_LIST_DIR}/Sources.cmake")
cse_link_webp(csextended)
include("${CSE_ROOT}/cmake/ExpatDependency.cmake")
cse_link_form_xml(csextended)

# The Build AMXX module workflow passes the release version and commit date.
set(CSE_AMXX_MODULE_VERSION "devbuild" CACHE STRING "Version reported by the csextended AMXX module")
set(CSE_AMXX_MODULE_DATE "" CACHE STRING "Date reported by the csextended AMXX module; empty uses the compile date")
target_compile_definitions(csextended PRIVATE "CSE_AMXX_MODULE_VERSION=\"${CSE_AMXX_MODULE_VERSION}\"")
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
    "${CMAKE_BINARY_DIR}/package/"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different
    "${CSE_ROOT}/docs/images/server-forms-showcase.png" "${doc_images}/"
  VERBATIM COMMENT "Stage csextended module package assets")
add_dependencies(csextended csextended_package_assets)
