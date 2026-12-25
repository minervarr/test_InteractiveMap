# SPDX-License-Identifier: AGPL-3.0-or-later
# test-interactive-map: every test and probe of InteractiveMap. The program lives in a SIBLING repository
# (src-interactive-map); the documentation in another (doc-interactive-map). Its engines (src-vulkan-canvas-engine,
# src-vulkan-font-engine) are siblings of src-interactive-map. Nothing is nested.
#
#   cmake -S test-interactive-map -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
#   cmake --build build && ctest --test-dir build --output-on-failure
#
# The GPU probes skip themselves (exit 77) when headless Vulkan is unavailable.
cmake_minimum_required(VERSION 3.22)
project(interactivemap_tests LANGUAGES C CXX)

set(INTERACTIVEMAP_SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../src-interactive-map" CACHE PATH
    "Path of the program repository (src-interactive-map)")
set(INTERACTIVEMAP_DOC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../doc-interactive-map" CACHE PATH
    "Path of the documentation repository (doc-interactive-map); informational only, no test reads it")
get_filename_component(INTERACTIVEMAP_SRC_DIR "${INTERACTIVEMAP_SRC_DIR}" ABSOLUTE BASE_DIR "${CMAKE_BINARY_DIR}")
if(NOT EXISTS "${INTERACTIVEMAP_SRC_DIR}/CMakeLists.txt" OR NOT EXISTS "${INTERACTIVEMAP_SRC_DIR}/src/app.cc")
  message(FATAL_ERROR
    "test-interactive-map: the program (src-interactive-map) was not found at '${INTERACTIVEMAP_SRC_DIR}'.\n"
    "Place src-interactive-map next to test-interactive-map, or pass -DINTERACTIVEMAP_SRC_DIR=/path/to/src-interactive-map.")
endif()

# The whole program (interactive_map, interactive_core, shaders, assets). Its sibling engines are found from
# src-interactive-map (../src-vulkan-canvas-engine, ../src-vulkan-font-engine); -DVK_CANVAS_DIR= etc. override.
add_subdirectory("${INTERACTIVEMAP_SRC_DIR}" interactivemap_src)

set(_T "${CMAKE_CURRENT_SOURCE_DIR}")

# M1 probe: headless fill/border checks, no window (see PLAN.md §10).
add_executable(m1_fill_probe ${_T}/tests/m1_fill.cc)
target_link_libraries(m1_fill_probe PRIVATE vk_canvas_engine vk_canvas_text)
target_compile_definitions(m1_fill_probe PRIVATE
    M1_ASSET_ROOT="${CMAKE_BINARY_DIR}/assets/")
add_dependencies(m1_fill_probe compile_font_shaders compile_shaders compile_compute_shaders)
set_target_properties(m1_fill_probe PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

# M2 probe: the real map at the reference SVG's calibration.
add_executable(m2_map_probe ${_T}/tests/m2_map.cc)
target_link_libraries(m2_map_probe PRIVATE interactive_core)
target_compile_definitions(m2_map_probe PRIVATE
    M2_ASSET_ROOT="${CMAKE_BINARY_DIR}/assets/")
add_dependencies(m2_map_probe compile_font_shaders compile_shaders compile_compute_shaders)
set_target_properties(m2_map_probe PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

# M3 probe: hit-testing, camera, selection colours.
add_executable(m3_interaction_probe ${_T}/tests/m3_interaction.cc)
target_link_libraries(m3_interaction_probe PRIVATE interactive_core)
target_compile_definitions(m3_interaction_probe PRIVATE
    M3_ASSET_ROOT="${CMAKE_BINARY_DIR}/assets/")
add_dependencies(m3_interaction_probe compile_font_shaders compile_shaders compile_compute_shaders)
set_target_properties(m3_interaction_probe PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

add_executable(text_probe ${_T}/tests/text_probe.cc)
target_link_libraries(text_probe PRIVATE vk_canvas_engine vk_canvas_text)
target_compile_definitions(text_probe PRIVATE
    TEXT_PROBE_ASSET_ROOT="${CMAKE_BINARY_DIR}/assets/")
add_dependencies(text_probe compile_font_shaders compile_shaders compile_compute_shaders)
set_target_properties(text_probe PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})

# M4/M5 probe: joined data, panel, text, tooltip.
add_executable(m4_panel_probe ${_T}/tests/m4_panel.cc)
target_link_libraries(m4_panel_probe PRIVATE interactive_core)
target_compile_definitions(m4_panel_probe PRIVATE
    M4_ASSET_ROOT="${CMAKE_BINARY_DIR}/assets/")
add_dependencies(m4_panel_probe compile_font_shaders compile_shaders compile_compute_shaders)
set_target_properties(m4_panel_probe PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

# CPU test: projection, camera, hit-testing, formatting, data loading. No GPU.
enable_testing()
add_executable(core_cpu_test ${_T}/tests/core_cpu_test.cc)
target_link_libraries(core_cpu_test PRIVATE interactive_core)
target_compile_definitions(core_cpu_test PRIVATE
    CORE_TEST_GEOJSON="${INTERACTIVEMAP_SRC_DIR}/data/raw/ne_110m_admin_0_countries.geojson")
set_target_properties(core_cpu_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
add_test(NAME core_cpu_test COMMAND core_cpu_test)

# GPU probes: headless Vulkan; they exit 77 (skipped) when it is unavailable.
foreach(probe m1_fill_probe m2_map_probe m3_interaction_probe m4_panel_probe text_probe)
    add_test(NAME ${probe} COMMAND ${probe} WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
    set_tests_properties(${probe} PROPERTIES SKIP_RETURN_CODE 77 LABELS gpu)
endforeach()

if(NOT MSVC)
    foreach(t core_cpu_test m1_fill_probe m2_map_probe m3_interaction_probe text_probe m4_panel_probe)
        target_compile_options(${t} PRIVATE -Wall -Wextra)
    endforeach()
endif()
