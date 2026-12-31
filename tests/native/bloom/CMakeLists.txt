cmake_minimum_required(VERSION 3.25)
project(CseBloomTests LANGUAGES CXX)
find_package(Threads REQUIRED)
enable_testing()

add_library(bloom_reference STATIC bloom_reference.cpp)
target_include_directories(bloom_reference PUBLIC "${CMAKE_CURRENT_LIST_DIR}"
    "${CMAKE_CURRENT_LIST_DIR}/../soft_smoke" "${CMAKE_CURRENT_LIST_DIR}/../../../src/engine/render/native")
add_executable(bloom_formula_tests formula_tests.cpp)
add_executable(bloom_fairness_tests fairness_tests.cpp)

add_library(bloom_map STATIC "${CMAKE_CURRENT_LIST_DIR}/../../../src/engine/bloom_map.cpp" map_file.cpp
    stock_maps.cpp)
target_include_directories(bloom_map PUBLIC "${CMAKE_CURRENT_LIST_DIR}" "${CMAKE_CURRENT_LIST_DIR}/../soft_smoke"
    "${CMAKE_CURRENT_LIST_DIR}/../../../src/engine")
add_executable(bloom_lamp_tests lamp_tests.cpp)
add_executable(bloom_lamp_report lamp_report.cpp)
add_library(bloom_lamps STATIC "${CMAKE_CURRENT_LIST_DIR}/../../../src/engine/render/native/bloom_lamps.cpp")
target_include_directories(bloom_lamps PUBLIC "${CMAKE_CURRENT_LIST_DIR}/../../../src/engine/render/native")
add_executable(bloom_view_report view_report.cpp)
add_executable(bloom_load_tests load_tests.cpp hostile_maps.cpp)

foreach(target bloom_reference bloom_formula_tests bloom_fairness_tests bloom_map bloom_lamp_tests bloom_lamp_report
    bloom_lamps bloom_view_report bloom_load_tests)
    target_compile_features(${target} PRIVATE cxx_std_17)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /WX /EHsc /fp:precise)
        target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS)
    else()
        # Without fused operations, as in the engine.
        target_compile_options(${target} PRIVATE -Wall -Wextra -Werror -ffp-contract=off)
    endif()
endforeach()
foreach(target bloom_formula_tests bloom_fairness_tests)
    target_link_libraries(${target} PRIVATE bloom_reference Threads::Threads)
endforeach()
foreach(target bloom_lamp_tests bloom_lamp_report bloom_view_report)
    target_link_libraries(${target} PRIVATE bloom_map Threads::Threads)
endforeach()
target_link_libraries(bloom_view_report PRIVATE bloom_lamps bloom_reference)
target_link_libraries(bloom_load_tests PRIVATE bloom_map bloom_lamps bloom_reference Threads::Threads)

foreach(case unchanged energy size moving-lamps slow-views picture-edge half-covered smoke-and-fog
    lamps-behind-smoke thin-smoke large-lamps sizes limits)
    add_test(NAME bloom-${case} COMMAND bloom_formula_tests ${case})
endforeach()
foreach(case near-lamps dark doors bright-figures hidden-figures)
    add_test(NAME bloom-fairness-${case} COMMAND bloom_fairness_tests ${case})
endforeach()
foreach(case textures light surfaces sun entities sprites corners nearby hostile)
    add_test(NAME bloom-lamps-${case} COMMAND bloom_lamp_tests ${case})
endforeach()
foreach(case usual area order entering moving parts)
    add_test(NAME bloom-load-${case} COMMAND bloom_load_tests ${case})
endforeach()
# Prints a table with the lamps of each stock map.
add_test(NAME bloom-lamps-stock-maps COMMAND bloom_lamp_report)
set_tests_properties(bloom-lamps-stock-maps PROPERTIES SKIP_RETURN_CODE 77)
# Prints a table with the views of each stock map that cost the most.
add_test(NAME bloom-views-stock-maps COMMAND bloom_view_report)
set_tests_properties(bloom-views-stock-maps PROPERTIES SKIP_RETURN_CODE 77)
