# launcher: the player's front end of the native game (ADR 0016). First-run setup from the user's own disc (copy,
# check, prepare with hp2recomp), then Play, settings (the same hp2native.ini as the in-game menu), memory card
# backups, screenshots, disc & setup, about. Windows system libraries only (GDI+, DWM, shell, bcrypt, DXGI).

# The supported disc's files, from the converter's manifest (path, size, SHA-256), as a C++ table.
set(HP2_DISC_MANIFEST "${PROJECT_SOURCE_DIR}/converter/data/slus20362_rom_manifest.tsv")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${HP2_DISC_MANIFEST}")
file(STRINGS "${HP2_DISC_MANIFEST}" hp2_manifest_lines)
set(hp2_manifest_body "// Generated from converter/data/slus20362_rom_manifest.tsv by launcher/CMakeLists.txt.\n")
foreach(line IN LISTS hp2_manifest_lines)
  string(REPLACE "\t" ";" fields "${line}")
  list(LENGTH fields n)
  if(n LESS 3)
    continue()
  endif()
  list(GET fields 0 file)
  list(GET fields 1 size)
  list(GET fields 2 sha)
  string(APPEND hp2_manifest_body "    {L\"${file}\", ${size}ull, \"${sha}\"},\n")
endforeach()
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/disc_manifest.inc" CONTENT "${hp2_manifest_body}" @ONLY)

set(HP2_APP_ICON "${PROJECT_SOURCE_DIR}/installer/art/hp2.ico")  # embedded as a resource; never shipped as a loose file
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${HP2_APP_ICON}")
configure_file(res/hp2-launcher.rc.in "${CMAKE_CURRENT_BINARY_DIR}/hp2-launcher.rc" @ONLY)
set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/hp2-launcher.rc" PROPERTIES OBJECT_DEPENDS "${HP2_APP_ICON}")
configure_file(src/app.manifest "${CMAKE_CURRENT_BINARY_DIR}/app.manifest" @ONLY)
add_executable(hp2-frontend WIN32 "${CMAKE_CURRENT_BINARY_DIR}/hp2-launcher.rc" "${CMAKE_BINARY_DIR}/generated/version_info.rc" src/main.cpp src/branding.cpp src/branding.h src/ico_writer.cpp src/ico_writer.h src/shortcuts.cpp src/shortcuts.h src/lanczos.h src/diagnostics.cpp src/diagnostics.h src/tasks.cpp src/texpack_import.cpp src/tasks.h src/iso_disc.cpp src/iso_disc.h src/theme.cpp src/theme.h src/dropdown.h "${CMAKE_CURRENT_BINARY_DIR}/app.manifest"
               src/cache_clean.cpp src/cache_clean.h src/recycle.cpp src/recycle.h src/storage.h src/esrgan_import.cpp src/esrgan_import.h src/upscale_models.cpp src/upscale_models.h src/upscaler_install.cpp src/upscaler_install.h src/upscaler_registry.h src/pth_runtime.cpp src/pth_runtime.h src/shots.cpp src/shots.h src/updater.cpp src/updater.h src/versions.cpp src/versions.h
               "${PROJECT_SOURCE_DIR}/native/src/hp2_style.cpp" "${PROJECT_SOURCE_DIR}/native/src/controls.cpp" "${PROJECT_SOURCE_DIR}/native/src/input_glyphs.cpp"
               "${PROJECT_SOURCE_DIR}/native/src/i18n.cpp" "${PROJECT_SOURCE_DIR}/native/src/hwinfo.cpp"
               "${PROJECT_SOURCE_DIR}/native/src/overlay.cpp"  # the settings table and hp2native.ini, shared with the game
               "${PROJECT_SOURCE_DIR}/native/src/userdata.cpp" "${PROJECT_SOURCE_DIR}/native/src/units.cpp" "${PROJECT_SOURCE_DIR}/native/src/tex_cache.cpp" "${PROJECT_SOURCE_DIR}/native/src/texture_pack.cpp"
               "${PROJECT_SOURCE_DIR}/native/src/bc7.cpp" "${PROJECT_SOURCE_DIR}/native/src/upscale.cpp")  # the prepared texture cache's status (ADR 0024)
set_target_properties(hp2-frontend PROPERTIES OUTPUT_NAME HotPursuit2Launcher)
target_include_directories(hp2-frontend PRIVATE "${PROJECT_SOURCE_DIR}/native/src" "${CMAKE_CURRENT_BINARY_DIR}/generated")
# Nightly builds: launcher/nightly.txt holds N of the tag v<version>-nightly.N (tools/nightly.ps1). No file: a release build.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/nightly.txt")
  file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/nightly.txt" hp2_nightly LIMIT_COUNT 1)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/nightly.txt")
  target_compile_definitions(hp2-frontend PRIVATE HP2_NIGHTLY=${hp2_nightly})
endif()
target_link_libraries(hp2-frontend PRIVATE hp2_build_flags hp2assets user32 gdi32 gdiplus dwmapi advapi32 shell32 ole32 bcrypt dxgi windowscodecs winhttp version)

if(BUILD_TESTING)
  # The direct ISO 9660 reader, on a synthetic image built by the test.
  hp2_add_test(test_iso_disc SOURCES tests/test_iso_disc.cpp src/iso_disc.cpp)
  target_include_directories(test_iso_disc PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  # The import's disc check: the same files, sizes and hashes the game asks for (invented entries).
  hp2_add_test(test_disc_files SOURCES tests/test_disc_files.cpp)
  target_include_directories(test_disc_files PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  # The dropdown control's logic (keys, pad, wheel, mouse, disabled items, placement of the open list).
  hp2_add_test(test_dropdown SOURCES tests/test_dropdown.cpp)
  target_include_directories(test_dropdown PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  # The animation timing: frame-rate independent smoothing, the hover gate, the UI timer's interval.
  hp2_add_test(test_anim SOURCES tests/test_anim.cpp)
  target_include_directories(test_anim PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  # The three themes, Performance Mode, the system light / dark choice and accent.
  hp2_add_test(test_theme SOURCES tests/test_theme.cpp src/theme.cpp LIBS dwmapi advapi32)
  target_include_directories(test_theme PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src "${PROJECT_SOURCE_DIR}/native/src")
  # The two profiles (Enhanced, PlayStation 2 Native Edition): the values each forces, what switching keeps.
  hp2_add_test(test_profile SOURCES tests/test_profile.cpp LIBS user32)
  target_include_directories(test_profile PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src "${PROJECT_SOURCE_DIR}/native/src")
  # Cache cleanup (only the regenerable folders), the updater's pure parts (canned JSON, no network), older installed versions.
  hp2_add_test(test_cache_clean SOURCES tests/test_cache_clean.cpp src/cache_clean.cpp src/recycle.cpp LIBS shell32)
  target_include_directories(test_cache_clean PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_storage SOURCES tests/test_storage.cpp src/recycle.cpp LIBS shell32)
  target_include_directories(test_storage PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  # The local branding artwork: the alpha-aware Lanczos3 x4 resampler (pure) and the extraction job on a synthetic container (no disc data).
  hp2_add_test(test_lanczos SOURCES tests/test_lanczos.cpp)
  target_include_directories(test_lanczos PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src "${PROJECT_SOURCE_DIR}/native/src")
  hp2_add_test(test_ico SOURCES tests/test_ico.cpp src/ico_writer.cpp)
  target_include_directories(test_ico PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_branding SOURCES tests/test_branding.cpp src/branding.cpp src/ico_writer.cpp LIBS hp2assets ole32 windowscodecs)
  target_include_directories(test_branding PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src "${PROJECT_SOURCE_DIR}/native/src")
  hp2_add_test(test_shots SOURCES tests/test_shots.cpp src/shots.cpp src/recycle.cpp LIBS shell32)
  target_include_directories(test_shots PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  # The Real-ESRGAN zip import: own zip reader, zip-slip / bomb guards, validation, recoverable swap (cabinet: a deflate stream for the test).
  hp2_add_test(test_esrgan_import SOURCES tests/test_esrgan_import.cpp src/esrgan_import.cpp src/recycle.cpp LIBS shell32 ole32 bcrypt cabinet)
  target_include_directories(test_esrgan_import PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  # The texture pack import (developer tool): entry names, sizes, PNG check, disk space, swap, cancel, game running (made-up files).
  hp2_add_test(test_texpack_import SOURCES tests/test_texpack_import.cpp src/texpack_import.cpp src/esrgan_import.cpp src/recycle.cpp "${PROJECT_SOURCE_DIR}/native/src/userdata.cpp" LIBS shell32 ole32 bcrypt cabinet)
  target_include_directories(test_texpack_import PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src "${PROJECT_SOURCE_DIR}/native/src")
  # Upscale model allowlist + import (folder / zip source, hash and size verification, atomic install, licence guard).
  hp2_add_test(test_upscale_models SOURCES tests/test_upscale_models.cpp src/upscale_models.cpp src/esrgan_import.cpp src/recycle.cpp LIBS shell32 ole32 bcrypt cabinet)
  target_include_directories(test_upscale_models PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  # Direct .pth import: allowlist, plausibility, quoting, exit codes via a fake converter, staging -> install with provenance.
  hp2_add_test(test_pth_import SOURCES tests/test_pth_import.cpp src/upscale_models.cpp src/esrgan_import.cpp src/recycle.cpp LIBS shell32 ole32 bcrypt cabinet)
  target_include_directories(test_pth_import PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  # Portable .pth runtime: pinned / unpinned manifest, SHA-256 verification (in memory + file), deletion path guard, dialog logic, fake download flow. No network.
  hp2_add_test(test_pth_runtime SOURCES tests/test_pth_runtime.cpp src/pth_runtime.cpp src/upscale_models.cpp src/esrgan_import.cpp src/recycle.cpp LIBS shell32 ole32 bcrypt cabinet)
  target_include_directories(test_pth_runtime PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  # HD upscaling method: setting parse, effective method, generation cache key (Standard unchanged), texup arguments, estimate factors.
  hp2_add_test(test_hd_upscaler SOURCES tests/test_hd_upscaler.cpp)
  target_include_directories(test_hd_upscaler PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  # Upscaler manager (ADR 0037): registry, targets, migration, cache identity, install state; the install flow against a fake file source.
  hp2_add_test(test_upscaler_registry SOURCES tests/test_upscaler_registry.cpp)
  target_include_directories(test_upscaler_registry PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src "${PROJECT_SOURCE_DIR}/native/src")
  hp2_add_test(test_upscaler_install SOURCES tests/test_upscaler_install.cpp src/upscaler_install.cpp src/upscale_models.cpp src/esrgan_import.cpp src/recycle.cpp LIBS shell32 ole32 bcrypt cabinet)
  target_include_directories(test_upscaler_install PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  # Upscaler sources: official GitHub page check, registry url sanity, Import from Downloads matching / validation, legacy migration.
  hp2_add_test(test_upscaler_sources SOURCES tests/test_upscaler_sources.cpp src/upscaler_install.cpp src/upscale_models.cpp src/esrgan_import.cpp src/recycle.cpp LIBS shell32 ole32 bcrypt cabinet)
  target_include_directories(test_upscaler_sources PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_updater SOURCES tests/test_updater.cpp src/updater.cpp LIBS winhttp bcrypt)
  target_include_directories(test_updater PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  # The copy of the card and the settings before one build gives way to another.
  hp2_add_test(test_switch_backup SOURCES tests/test_switch_backup.cpp "${PROJECT_SOURCE_DIR}/native/src/userdata.cpp" LIBS advapi32 shell32)
  target_include_directories(test_switch_backup PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src "${PROJECT_SOURCE_DIR}/native/src")
  hp2_add_test(test_versions SOURCES tests/test_versions.cpp src/versions.cpp src/cache_clean.cpp src/recycle.cpp src/updater.cpp LIBS winhttp bcrypt shell32)
  target_include_directories(test_versions PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  # The HD generation's ETA tracker (hp2-texup's plan / work lines in, a monotonic countdown out).
  hp2_add_test(test_hd_eta SOURCES tests/test_hd_eta.cpp)
  target_include_directories(test_hd_eta PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src "${PROJECT_SOURCE_DIR}/native/src")
  # Desktop shortcut name and duplicate rules (pure).
  hp2_add_test(test_shortcut_plan SOURCES tests/test_shortcut_plan.cpp)
  target_include_directories(test_shortcut_plan PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  # Shortcut icons: the pure plan and the IShellLink code on .lnk files in a scratch folder.
  hp2_add_test(test_shortcuts SOURCES tests/test_shortcuts.cpp src/shortcuts.cpp LIBS ole32 shell32 user32)
  target_include_directories(test_shortcuts PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  # Space checks of the large writes and when HD textures are made by themselves.
  hp2_add_test(test_hd_improve SOURCES tests/test_hd_improve.cpp)
  target_include_directories(test_hd_improve PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_disk_need SOURCES tests/test_disk_need.cpp)
  target_include_directories(test_disk_need PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  # The launcher's job messages all have translations.
  hp2_add_test(test_i18n_coverage SOURCES tests/test_i18n_coverage.cpp "${PROJECT_SOURCE_DIR}/native/src/i18n.cpp" LIBS user32)
  target_include_directories(test_i18n_coverage PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src "${PROJECT_SOURCE_DIR}/native/src")
  # "Go straight to the game": what stops the countdown, and when the launcher closes after the game.
  hp2_add_test(test_launch_flow SOURCES tests/test_launch_flow.cpp LIBS user32)
  target_include_directories(test_launch_flow PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  # The release guard: no final version is packaged as a nightly, nor the other way round.
  find_program(HP2_PWSH pwsh)
  if(HP2_PWSH)
    add_test(NAME test_release_version COMMAND "${HP2_PWSH}" -NoProfile -File "${PROJECT_SOURCE_DIR}/tools/check-release-version.ps1" -SelfTest)
  endif()
  # No restore of a memory card backup while the game runs.
  hp2_add_test(test_restore_guard SOURCES tests/test_restore_guard.cpp "${PROJECT_SOURCE_DIR}/native/src/i18n.cpp" LIBS user32)
  target_include_directories(test_restore_guard PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src "${PROJECT_SOURCE_DIR}/native/src")
  # Drag and drop: folder / disc image / unsupported / multiple.
  hp2_add_test(test_dropclass SOURCES tests/test_dropclass.cpp)
  target_include_directories(test_dropclass PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  # About page diagnostics block: composition and path / name redaction (pure).
  hp2_add_test(test_diagnostics SOURCES tests/test_diagnostics.cpp src/diagnostics.cpp)
  target_include_directories(test_diagnostics PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  # Label fit: shrink to 78 %, then ellipsize, with an injected measure over all six languages' long strings.
  hp2_add_test(test_label_fit SOURCES tests/test_label_fit.cpp "${PROJECT_SOURCE_DIR}/native/src/i18n.cpp" LIBS user32)
  target_include_directories(test_label_fit PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src "${PROJECT_SOURCE_DIR}/native/src")
  # Spacing tokens and the pure stack / grid helpers of the launcher's layout.
  hp2_add_test(test_layout SOURCES tests/test_layout.cpp)
  target_include_directories(test_layout PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  # Settings page groups: default open state, ini parsing, collapsed / expanded y-layout.
  hp2_add_test(test_settings_groups SOURCES tests/test_settings_groups.cpp)
  target_include_directories(test_settings_groups PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  # The feedback modal's pure logic: opt-in combinations, sanitising, URL escaping and cap, log tail.
  hp2_add_test(test_feedback SOURCES tests/test_feedback.cpp LIBS user32)
  target_include_directories(test_feedback PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src "${PROJECT_SOURCE_DIR}/native/src")
  # launcher.ini -> hp2-texup's arguments (Hardware Usage chain); links the launcher's task code without its GUI.
  hp2_add_test(test_usage_chain SOURCES tests/test_usage_chain.cpp src/branding.cpp src/ico_writer.cpp src/tasks.cpp src/texpack_import.cpp src/iso_disc.cpp src/recycle.cpp src/shots.cpp src/esrgan_import.cpp src/upscale_models.cpp src/upscaler_install.cpp src/pth_runtime.cpp
               "${PROJECT_SOURCE_DIR}/native/src/i18n.cpp" "${PROJECT_SOURCE_DIR}/native/src/hwinfo.cpp" "${PROJECT_SOURCE_DIR}/native/src/overlay.cpp"
               "${PROJECT_SOURCE_DIR}/native/src/hp2_style.cpp" "${PROJECT_SOURCE_DIR}/native/src/controls.cpp" "${PROJECT_SOURCE_DIR}/native/src/input_glyphs.cpp"
               "${PROJECT_SOURCE_DIR}/native/src/userdata.cpp" "${PROJECT_SOURCE_DIR}/native/src/units.cpp" "${PROJECT_SOURCE_DIR}/native/src/tex_cache.cpp"
               "${PROJECT_SOURCE_DIR}/native/src/texture_pack.cpp" "${PROJECT_SOURCE_DIR}/native/src/bc7.cpp" "${PROJECT_SOURCE_DIR}/native/src/upscale.cpp"
               LIBS hp2assets user32 gdi32 gdiplus dwmapi advapi32 shell32 ole32 bcrypt dxgi windowscodecs winhttp)
  target_include_directories(test_usage_chain PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src "${PROJECT_SOURCE_DIR}/native/src" "${CMAKE_CURRENT_BINARY_DIR}/generated")
  target_compile_definitions(test_usage_chain PRIVATE HP2_TEST_DATA_DIR="${CMAKE_CURRENT_BINARY_DIR}/usage-chain")
  # OOBE part 1: quick-profile cards from hw::Recommend, ini state + migration, resume step, installer language seed (no GUI).
  hp2_add_test(test_oobe_profile SOURCES tests/test_oobe_profile.cpp src/branding.cpp src/ico_writer.cpp src/tasks.cpp src/texpack_import.cpp src/iso_disc.cpp src/recycle.cpp src/shots.cpp src/esrgan_import.cpp src/upscale_models.cpp src/upscaler_install.cpp src/pth_runtime.cpp
               "${PROJECT_SOURCE_DIR}/native/src/i18n.cpp" "${PROJECT_SOURCE_DIR}/native/src/hwinfo.cpp" "${PROJECT_SOURCE_DIR}/native/src/overlay.cpp"
               "${PROJECT_SOURCE_DIR}/native/src/hp2_style.cpp" "${PROJECT_SOURCE_DIR}/native/src/controls.cpp" "${PROJECT_SOURCE_DIR}/native/src/input_glyphs.cpp"
               "${PROJECT_SOURCE_DIR}/native/src/userdata.cpp" "${PROJECT_SOURCE_DIR}/native/src/units.cpp" "${PROJECT_SOURCE_DIR}/native/src/tex_cache.cpp"
               "${PROJECT_SOURCE_DIR}/native/src/texture_pack.cpp" "${PROJECT_SOURCE_DIR}/native/src/bc7.cpp" "${PROJECT_SOURCE_DIR}/native/src/upscale.cpp"
               LIBS hp2assets user32 gdi32 gdiplus dwmapi advapi32 shell32 ole32 bcrypt dxgi windowscodecs winhttp)
  target_include_directories(test_oobe_profile PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src "${PROJECT_SOURCE_DIR}/native/src" "${CMAKE_CURRENT_BINARY_DIR}/generated")
  target_compile_definitions(test_oobe_profile PRIVATE HP2_TEST_DATA_DIR="${CMAKE_CURRENT_BINARY_DIR}/oobe-profile")
  # The Controls view's pure logic: face-button glyph style (xbox / playstation, label-only), its [controls] glyphs ini key, tab stepping and slide offsets.
  # The page transitions' pure logic (styles, timing, the game style's stagger and clipping).
  hp2_add_test(test_page_transition SOURCES tests/test_page_transition.cpp)
  target_include_directories(test_page_transition PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_controls_ui SOURCES tests/test_controls_ui.cpp "${PROJECT_SOURCE_DIR}/native/src/controls.cpp" LIBS user32)
  target_include_directories(test_controls_ui PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src "${PROJECT_SOURCE_DIR}/native/src")
  target_compile_definitions(test_controls_ui PRIVATE HP2_TEST_DATA_DIR="${CMAKE_CURRENT_BINARY_DIR}/controls-ui")
  # Both executables carry the embedded app icon (RT_GROUP_ICON); the taskbar and shortcuts read it from the exe.
  add_executable(test_icon_resource "${PROJECT_SOURCE_DIR}/tests/test_icon_resource.cpp")
  target_link_libraries(test_icon_resource PRIVATE hp2_build_flags)
  add_test(NAME icon_resource COMMAND test_icon_resource "$<TARGET_FILE:hp2-frontend>" "$<TARGET_FILE:hp2-native>")
  # The manifests, the version resources, the header the code prints from and project(VERSION) say the same.
  target_include_directories(test_icon_resource PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  target_link_libraries(test_icon_resource PRIVATE version)
  add_test(NAME product_version COMMAND test_icon_resource --version "${PROJECT_VERSION}" "$<TARGET_FILE:hp2-frontend>" "$<TARGET_FILE:hp2-native>")
  # Both are Per-Monitor-V2 DPI aware through their embedded manifests (a DPI-unaware game is scaled by DWM on mixed-DPI setups).
  add_test(NAME dpi_manifest COMMAND test_icon_resource --dpi-manifest "$<TARGET_FILE:hp2-frontend>" "$<TARGET_FILE:hp2-native>")
  # Draws every screen off-screen in a folder of its own (no game, no ini of the user's).
  add_test(NAME launcher_selftest COMMAND hp2-frontend --selftest)
  set_tests_properties(launcher_selftest PROPERTIES ENVIRONMENT "HP2_LAUNCHER_DIR=${CMAKE_CURRENT_BINARY_DIR}/selftest")
  # No text may be cut ("..." or overflow) in any language, theme, Performance Mode and Interface Scale 75..150 % (one test per language).
  foreach(lang RANGE 0 5)
    add_test(NAME launcher_clip_audit_${lang} COMMAND hp2-frontend --selftest --clip-audit ${lang})
    set_tests_properties(launcher_clip_audit_${lang} PROPERTIES ENVIRONMENT "HP2_LAUNCHER_DIR=${CMAKE_CURRENT_BINARY_DIR}/selftest-clip${lang}")
  endforeach()
endif()
