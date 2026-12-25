cmake_minimum_required(VERSION 3.24)
project(MissionControl VERSION 0.12.0 LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")  # static CRT: no redist dependency

if(NOT MSVC)
  message(FATAL_ERROR "MissionControl targets MSVC only")
endif()
add_compile_options(/W4 /permissive- /utf-8 /EHsc)
add_compile_definitions(UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX MC_VERSION="${PROJECT_VERSION}")

# Pure, platform-independent logic. Unit-tested.
add_library(mc_core STATIC
  src/input/wintab_detector.cpp
  src/input/touchpad_gesture.cpp
  src/session/session_core.cpp
  src/desktop/desktop_state.cpp
  src/animation/animation.cpp
  src/animation/gesture.cpp
  src/config/json.cpp
  src/ui/layout.cpp
  src/ui/control_center_layout.cpp
  src/ui/traffic_lights.cpp
  src/ui/tile_menu_layout.cpp
  src/ui/search_layout.cpp
  src/ui/switcher_layout.cpp
  src/search/search_core.cpp
  src/window/layout_engine.cpp
  src/window/window_filter.cpp
  src/window/window_classifier.cpp
  src/window/titlebar_profile.cpp
  src/window/compat_engine.cpp
  src/window/app_registry.cpp
  src/config/animation_config.cpp
  src/effects/effects_catalog.cpp
  src/effects/effects_collision.cpp
  src/effects/effects_rules.cpp
  src/effects/effects_simulation.cpp
  src/effects/effects_simulation_themes.cpp
  src/effects/effects_themes.cpp
  src/effects/event_calendar.cpp
  src/effects/decor_model.cpp)
target_include_directories(mc_core PUBLIC src)

# Native application.
add_executable(MissionControl WIN32
  src/app/main.cpp
  src/app/app.cpp
  src/app/overlay_window.cpp
  src/window/window_manager.cpp
  src/desktop/virtual_desktop_provider.cpp
  src/desktop/window_mover.cpp
  src/preview/thumbnail.cpp
  src/rendering/scene_renderer.cpp
  src/rendering/traffic_lights_draw.cpp
  src/rendering/effect_preview_draw.cpp
  src/rendering/compositor_thread.cpp
  src/rendering/frame_pacer.cpp
  src/diagnostics/log.cpp
  src/diagnostics/present_stats.cpp
  src/input/keyboard_hook.cpp
  src/input/touchpad.cpp
  src/session/session.cpp
  src/window/app_identity.cpp
  src/app/glass_panel.cpp
  src/app/app_switcher.cpp
  src/app/autostart.cpp
  src/app/tray.cpp
  src/app/tray_flyout.cpp
  src/app/search_panel.cpp
  src/search/search_engine.cpp
  src/app/hot_corners.cpp
  src/app/focus_dimmer.cpp
  src/app/window_pin.cpp
  src/app/update_checker.cpp
  src/app/edge_poc.cpp
  src/app/control_center_window.cpp
  src/app/decorate_window.cpp
  src/app/window_tiler.cpp
  src/app/tiling_menu.cpp
  src/effects/effects_assets.cpp
  src/effects/effects_sprite_art.cpp
  src/effects/effects_sprite_art_a.cpp
  src/effects/effects_sprite_art_b.cpp
  src/effects/effects_window_tracker.cpp
  src/effects/effects_renderer.cpp
  src/effects/effects_renderer_themes.cpp
  src/effects/weather_client.cpp
  src/effects/effects_manager.cpp
  resources/version.rc
  resources/app.manifest)
target_link_libraries(MissionControl PRIVATE mc_core dwmapi dcomp avrt d3d11 d2d1 dwrite windowscodecs dxgi dxguid dbghelp ole32 shell32 shcore user32 comctl32 comdlg32 version wtsapi32 winhttp runtimeobject coremessaging shlwapi oleacc hid propsys)
target_compile_definitions(MissionControl PRIVATE MC_VERSION_MAJOR=${PROJECT_VERSION_MAJOR} MC_VERSION_MINOR=${PROJECT_VERSION_MINOR} MC_VERSION_PATCH=${PROJECT_VERSION_PATCH})
set_target_properties(MissionControl PROPERTIES OUTPUT_NAME VeloraLumina)

# Benchmark helper: creates N plain top-level windows of class MCBenchWindow.
add_executable(mc_testwin WIN32 benchmarks/testwin.cpp resources/app.manifest)
target_link_libraries(mc_testwin PRIVATE user32 gdi32)

# Animation engine demo (Phase 2).
add_executable(mc_animdemo WIN32 demo/animdemo.cpp resources/app.manifest)
target_link_libraries(mc_animdemo PRIVATE mc_core d2d1 dwrite dwmapi user32 shell32)

enable_testing()
add_executable(unit_tests tests/unit_tests.cpp)
target_link_libraries(unit_tests PRIVATE mc_core)
target_compile_definitions(unit_tests PRIVATE MC_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
add_test(NAME unit_tests COMMAND unit_tests)

# Needs an interactive desktop (real DWM). Run with: ctest -L integration
add_executable(integration_tests tests/integration_tests.cpp src/window/window_manager.cpp src/preview/thumbnail.cpp
  src/rendering/compositor_thread.cpp src/rendering/scene_renderer.cpp src/rendering/traffic_lights_draw.cpp src/rendering/frame_pacer.cpp src/app/autostart.cpp src/desktop/virtual_desktop_provider.cpp src/input/keyboard_hook.cpp src/diagnostics/log.cpp src/diagnostics/present_stats.cpp
  src/effects/effects_assets.cpp src/effects/effects_sprite_art.cpp src/effects/effects_sprite_art_a.cpp src/effects/effects_sprite_art_b.cpp src/effects/effects_window_tracker.cpp src/effects/effects_renderer.cpp src/effects/effects_renderer_themes.cpp src/effects/weather_client.cpp src/effects/effects_manager.cpp src/app/edge_poc.cpp src/app/tiling_menu.cpp src/app/window_tiler.cpp src/app/hot_corners.cpp src/session/session.cpp src/window/app_identity.cpp src/desktop/window_mover.cpp src/search/search_engine.cpp)
target_link_libraries(integration_tests PRIVATE mc_core dwmapi dcomp avrt d3d11 d2d1 dwrite windowscodecs dxgi dxguid ole32 shell32 shcore shlwapi user32 advapi32 wtsapi32 winhttp propsys)
add_test(NAME integration_tests COMMAND integration_tests $<TARGET_FILE:mc_testwin>)
set_tests_properties(integration_tests PROPERTIES LABELS integration)

# Changes the user's session (creates/switches/removes one desktop). Not registered with ctest: run by hand.
add_executable(desktop_tests tests/desktop_tests.cpp src/desktop/virtual_desktop_provider.cpp src/diagnostics/log.cpp)
target_link_libraries(desktop_tests PRIVATE mc_core dwmapi ole32 user32 advapi32)

# Probe for ADR-010 (moving windows between desktops). Read-only unless run with --move. Not part of the app.
add_executable(desktop_move_probe experiments/desktop-move/desktop_move_probe.cpp src/desktop/virtual_desktop_provider.cpp src/diagnostics/log.cpp)
target_link_libraries(desktop_move_probe PRIVATE mc_core dwmapi ole32 shell32 user32 advapi32)

# Probe for ADR-011 (thumbnails as composition visuals). Not part of the app.
add_executable(visual_thumbnail_probe experiments/visual-thumbnail/visual_thumbnail_probe.cpp)
target_link_libraries(visual_thumbnail_probe PRIVATE dwmapi dcomp d3d11 dxgi dxguid user32 gdi32)

# Renders every effects sprite into one PNG for reviewing the procedural art. Not part of the app.
add_executable(sprite_sheet experiments/sprite-sheet/sprite_sheet.cpp src/effects/effects_assets.cpp src/effects/effects_sprite_art.cpp
  src/effects/effects_sprite_art_a.cpp src/effects/effects_sprite_art_b.cpp src/diagnostics/log.cpp)
target_link_libraries(sprite_sheet PRIVATE mc_core d3d11 d2d1 dwrite windowscodecs dxgi ole32 shell32 user32)
