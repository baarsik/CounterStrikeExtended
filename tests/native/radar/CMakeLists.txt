cmake_minimum_required(VERSION 3.25)
get_filename_component(CSE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
set(CMAKE_USER_MAKE_RULES_OVERRIDE "${CSE_ROOT}/cmake/MSVCDefaults.cmake")
project(CseNativeRadar LANGUAGES CXX)
find_package(Threads REQUIRED)
option(CSE_RADAR_SANITIZERS "Instrument native radar tests with address and undefined sanitizers" OFF)
set(RADAR_ROOT "${CSE_ROOT}/src/cstrike/cl_dll/nextclient")
add_executable(radar_tests
    main.cpp worker_tests.cpp GraphicsGenerationTests.cpp RadarMapReadinessTests.cpp RadarMapLayerFixtures.cpp MapGeometryTests.cpp MapReachabilityTests.cpp
    RadarPolicyTests.cpp RadarLayerSelectionTests.cpp RadarMapLayersTests.cpp MapLayerOverridesTests.cpp
    RadarPolylineTests.cpp RadarUtilTests.cpp RadarViewTests.cpp RadarDeathMessageTests.cpp
    "${RADAR_ROOT}/hud/radar/integration/LayerAnalysis.cpp"
    "${RADAR_ROOT}/hud/radar/integration/Performance.cpp"
    "${RADAR_ROOT}/hud/radar/map/MapGeometry.cpp"
    "${RADAR_ROOT}/hud/radar/map/MapReachability.cpp"
    "${RADAR_ROOT}/hud/radar/map/layers/MapLayerOverrides.cpp"
    "${RADAR_ROOT}/hud/radar/map/layers/RadarMapLayers.cpp"
    "${RADAR_ROOT}/hud/radar/map/layers/RadarLayerSelection.cpp"
    "${RADAR_ROOT}/hud/radar/map/layers/RadarLayerContext.cpp"
    "${RADAR_ROOT}/hud/radar/map/layers/RadarLayerAnalysisJob.cpp"
    "${RADAR_ROOT}/hud/radar/policy/RadarPolicy.cpp"
    "${RADAR_ROOT}/hud/radar/markers/RadarBroadcast.cpp"
    "${RADAR_ROOT}/hud/radar/layers/players/DeathMarks.cpp"
    "${RADAR_ROOT}/hud/radar/render/RadarFade.cpp"
    "${RADAR_ROOT}/hud/radar/render/RadarView.cpp")
target_include_directories(radar_tests PRIVATE "${RADAR_ROOT}" "${RADAR_ROOT}/include"
    "${CSE_ROOT}/src/common" "${CSE_ROOT}/src/engine" "${CSE_ROOT}/src/pm_shared"
    "${CSE_ROOT}/src/cstrike/dlls" "${CSE_ROOT}/src/dlls"
    "${CSE_ROOT}/src/cstrike/game_shared" "${CSE_ROOT}/src/game_shared"
    "${CSE_ROOT}/src/external" "${CSE_ROOT}/src/external/steamworks"
    "${CSE_ROOT}/src/public" "${CSE_ROOT}/src/cstrike/cl_dll")
target_compile_features(radar_tests PRIVATE cxx_std_20)
set_target_properties(radar_tests PROPERTIES CXX_EXTENSIONS NO)
target_link_libraries(radar_tests PRIVATE Threads::Threads)
if(MSVC)
    target_compile_definitions(radar_tests PRIVATE NOMINMAX)
    target_compile_options(radar_tests PRIVATE /W4 /fp:precise)
else()
    target_compile_options(radar_tests PRIVATE -Wall -Wextra -Wno-missing-field-initializers -ffp-contract=off)
    if(CSE_RADAR_SANITIZERS)
        target_compile_options(radar_tests PRIVATE -fsanitize=address,undefined -fno-sanitize-recover=all)
        target_link_options(radar_tests PRIVATE -fsanitize=address,undefined)
    endif()
endif()
enable_testing()
add_test(NAME radar-behavior COMMAND radar_tests)
set_tests_properties(radar-behavior PROPERTIES TIMEOUT 30)

# The line-of-sight code with invented players, walls and server fog. Its own hud.h comes first on the include path.
add_executable(radar_visibility_tests
    main.cpp visibility/fog_tests.cpp
    "${RADAR_ROOT}/NativeSdk.cpp"
    "${RADAR_ROOT}/hud/radar/integration/Performance.cpp"
    "${RADAR_ROOT}/hud/radar/policy/RadarPolicy.cpp"
    "${RADAR_ROOT}/hud/radar/policy/SmokeRegistry.cpp"
    "${RADAR_ROOT}/hud/radar/policy/Visibility.cpp"
    "${RADAR_ROOT}/hud/radar/render/RadarFade.cpp"
    "${CSE_ROOT}/src/public/cse_fog.cpp")
target_include_directories(radar_visibility_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/visibility"
    "${CSE_ROOT}/src/public" $<TARGET_PROPERTY:radar_tests,INCLUDE_DIRECTORIES>)
target_compile_definitions(radar_visibility_tests PRIVATE $<TARGET_PROPERTY:radar_tests,COMPILE_DEFINITIONS>)
target_compile_options(radar_visibility_tests PRIVATE $<TARGET_PROPERTY:radar_tests,COMPILE_OPTIONS>)
target_link_options(radar_visibility_tests PRIVATE $<TARGET_PROPERTY:radar_tests,LINK_OPTIONS>)
target_compile_features(radar_visibility_tests PRIVATE cxx_std_20)
set_target_properties(radar_visibility_tests PROPERTIES CXX_EXTENSIONS NO)
add_test(NAME radar-visibility COMMAND radar_visibility_tests)
set_tests_properties(radar-visibility PROPERTIES TIMEOUT 30)

option(CSE_RADAR_GL_TESTS "Build real SDL3/OpenGL radar rendering tests" OFF)
if(CSE_RADAR_GL_TESTS)
    add_subdirectory(render)
endif()

if(NOT MSVC)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME radar-scoreboard-retired-root COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/scoreboard_lifecycle.py" "${CSE_ROOT}" "${CMAKE_CXX_COMPILER}")
endif()
