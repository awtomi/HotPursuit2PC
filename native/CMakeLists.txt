# native: the native runtime (ADR 0012). It links none of the reference core:
# only this project's own code (the ELF reader and helpers of recomp/ and
# assets-pipeline/). The translated game code comes from hp2code.dll, built
# for this runtime's own state layout by `hp2recomp package`.
# Presentation (ADR 0013): Direct3D 11 through the Windows system DLLs (d3dcompiler_47.dll is loaded at run time).
# Audio: XAudio2 (xaudio2_9.dll / xaudio2_8.dll, loaded at run time).
set(HP2_APP_ICON "${PROJECT_SOURCE_DIR}/installer/art/hp2.ico")  # embedded as a resource; never shipped as a loose file
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${HP2_APP_ICON}")
configure_file(res/hp2-native.rc.in "${CMAKE_CURRENT_BINARY_DIR}/hp2-native.rc" @ONLY)
set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/hp2-native.rc" PROPERTIES OBJECT_DEPENDS "${HP2_APP_ICON}")
configure_file(res/hp2-native.manifest "${CMAKE_CURRENT_BINARY_DIR}/hp2-native.manifest" @ONLY)
add_executable(hp2-native "${CMAKE_CURRENT_BINARY_DIR}/hp2-native.rc" "${CMAKE_BINARY_DIR}/generated/version_info.rc" "${CMAKE_CURRENT_BINARY_DIR}/hp2-native.manifest" src/main.cpp src/gs.cpp src/gs_gpu.cpp src/d3d11_present.cpp src/overlay.cpp src/startup_card.cpp src/hp2_style.cpp src/controls.cpp src/input_glyphs.cpp src/i18n.cpp src/audio.cpp src/memcard.cpp src/userdata.cpp src/units.cpp
                          src/mouse_nav.cpp src/texture_pack.cpp src/tex_cache.cpp src/tex_cache_build.cpp src/bc7.cpp src/hwinfo.cpp src/shader_cache.cpp src/upscale.cpp src/glyph_shape.cpp)
if(HP2_DEV_HUD)
  set(HP2_DEV_HUD_SOURCES src/dev_hud.cpp)
  target_sources(hp2-native PRIVATE ${HP2_DEV_HUD_SOURCES})
endif()
if(HP2_AUTOPILOT)
  target_sources(hp2-native PRIVATE src/autopilot/autopilot.cpp src/autopilot/road.cpp src/autopilot/session.cpp)
  target_compile_definitions(hp2-native PRIVATE HP2_AUTOPILOT)
  # the commit that replay prints and records (test-only build): looked up at every build, not at configure time
  add_custom_target(hp2-build-id
    COMMAND ${CMAKE_COMMAND} -DREPO=${PROJECT_SOURCE_DIR} -DOUT=${CMAKE_CURRENT_BINARY_DIR}/build-id/hp2_build_id.h -P ${PROJECT_SOURCE_DIR}/tools/build-id.cmake
    BYPRODUCTS ${CMAKE_CURRENT_BINARY_DIR}/build-id/hp2_build_id.h VERBATIM)
  add_dependencies(hp2-native hp2-build-id)
  target_include_directories(hp2-native PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/build-id)
endif()
set_target_properties(hp2-native PROPERTIES OUTPUT_NAME nfshp2)
if(BUILD_TESTING)
  hp2_add_test(test_autopilot SOURCES tests/test_autopilot.cpp src/autopilot/road.cpp)  # steering, script, road matching on made-up memory
  target_include_directories(test_autopilot PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_replay SOURCES tests/test_replay.cpp)  # recording format, checksum, mismatch report, clock, voices (header only, ADR 0050)
  target_include_directories(test_replay PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  # the executable has the autopilot exactly when the option says so (ADR 0049)
  add_test(NAME test_autopilot_presence COMMAND ${CMAKE_COMMAND} -DEXE=$<TARGET_FILE:hp2-native> -DEXPECT=$<BOOL:${HP2_AUTOPILOT}> -P ${PROJECT_SOURCE_DIR}/tools/check-autopilot.cmake)
endif()
if(BUILD_TESTING)
  hp2_add_test(test_instance_lock SOURCES tests/test_instance_lock.cpp src/i18n.cpp LIBS user32)  # one game per data folder: mutex name, second holder
  target_include_directories(test_instance_lock PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_userdata SOURCES tests/test_userdata.cpp src/userdata.cpp)  # data root order, migration copy, zip, rotation, atomic writes
  target_include_directories(test_userdata PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_crash_log SOURCES tests/test_crash_log.cpp)  # previous log kept, size limit, crash line (header only)
  target_include_directories(test_crash_log PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_memcard SOURCES tests/test_memcard.cpp src/memcard.cpp src/userdata.cpp)  # card server: save twice, folder handles, safe writes and backup
  target_include_directories(test_memcard PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_units SOURCES tests/test_units.cpp src/units.cpp)  # speed units: region table, parsing, auto detection, patch words
  target_include_directories(test_units PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${PROJECT_SOURCE_DIR}/recomp/include)
  hp2_add_test(test_disc_message SOURCES tests/test_disc_message.cpp src/i18n.cpp LIBS user32)  # disc problem window: not in test runs, translated
  target_include_directories(test_disc_message PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_patch_guard SOURCES tests/test_patch_guard.cpp)  # runtime patch guards: original/patched/mismatch, alignment, patch table
  target_include_directories(test_patch_guard PRIVATE ${PROJECT_SOURCE_DIR}/recomp/include)
  hp2_add_test(test_camera_orbit SOURCES tests/test_camera_orbit.cpp)  # orbit camera: stick shaping, clamps, recentring, pose turn, matrix rows
  target_include_directories(test_camera_orbit PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_player_input SOURCES tests/test_player_input.cpp)  # pad slot choice and vibration (fake pads)
  target_include_directories(test_player_input PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_controls SOURCES tests/test_controls.cpp src/controls.cpp LIBS user32)  # which Modern-layout bindings a race drops
  hp2_add_test(test_streamer_speech SOURCES tests/test_streamer_speech.cpp)  # narrator clip length fallback, 1B clip list
  target_include_directories(test_streamer_speech PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_input_glyphs SOURCES tests/test_input_glyphs.cpp src/input_glyphs.cpp src/controls.cpp LIBS user32)  # legend glyph mapping, device detector
endif()
target_link_libraries(hp2-native PRIVATE hp2recomp hp2vdisc user32 gdi32 d3d11 ole32 windowscodecs gdiplus)  # hp2vdisc: our own ISO 9660 view of the ROM folder
# Symbols in every configuration (a separate .pdb; the code is unchanged): the HP2_SAMPLE profiler names functions with them.
if(MSVC)
  target_compile_options(hp2-native PRIVATE /Zi)
  target_link_options(hp2-native PRIVATE /DEBUG /OPT:REF /OPT:ICF)
endif()

# Texture packs (ADR 0018): hp2-texup makes a pack from the textures the game dumped, on the player's PC (classic filters).
# The prepared texture cache (ADR 0024): `hp2-texup --prebuild` (and the game's --prebuild-textures) makes it from the pack.
set(HP2_TEXPACK_SOURCES src/userdata.cpp src/texture_pack.cpp src/tex_cache.cpp src/tex_cache_build.cpp src/bc7.cpp src/hwinfo.cpp src/upscale.cpp src/upscale_class.cpp)
add_executable(hp2-texup src/texup_main.cpp src/logo_geom.cpp src/glyph_shape.cpp ${HP2_TEXPACK_SOURCES})
target_link_libraries(hp2-texup PRIVATE hp2_build_flags hp2assets ole32 windowscodecs gdi32)  # gdi32: the logos' redrawn small print (logo_art.h)
if(BUILD_TESTING)
  hp2_add_test(test_texture_pack SOURCES tests/test_texture_pack.cpp ${HP2_TEXPACK_SOURCES} LIBS ole32 windowscodecs)
  target_include_directories(test_texture_pack PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_tex_cache SOURCES tests/test_tex_cache.cpp ${HP2_TEXPACK_SOURCES} LIBS ole32 windowscodecs)  # BC7, cache round trip, staleness, restore
  target_include_directories(test_tex_cache PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_flat_upscale SOURCES tests/test_flat_upscale.cpp src/upscale.cpp)  # few-colour flat art gate and narrow-edge upscaler
  target_include_directories(test_flat_upscale PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_sharp_art SOURCES tests/test_sharp_art.cpp src/upscale.cpp)  # sharp HUD art (report 107): tables, widths, borders
  target_include_directories(test_sharp_art PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_glyph_shape SOURCES tests/test_glyph_shape.cpp src/glyph_shape.cpp src/upscale.cpp LIBS gdi32)  # even letters (ADR 0054): made-up atlas, table and strings
  target_include_directories(test_glyph_shape PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_logo_art SOURCES tests/test_logo_art.cpp src/upscale.cpp LIBS gdi32)  # the five logos: names, TM and copyright redraw, record rule (made-up pixels)
  target_include_directories(test_logo_art PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_logo_geom SOURCES tests/test_logo_geom.cpp src/logo_geom.cpp)  # the logos' straight letters (made-up pixels)
  target_include_directories(test_logo_geom PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_logo_state SOURCES tests/test_logo_state.cpp src/upscale.cpp LIBS gdi32)  # which logos of a pack the launcher offers to remake
  target_include_directories(test_logo_state PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  # developer tool, never shipped: runs logo_geom on pictures from the developer's own disc and compares with a reference folder
  add_executable(hp2-logo-geom-compare tests/logo_geom_compare.cpp src/logo_geom.cpp ${HP2_TEXPACK_SOURCES})
  target_include_directories(hp2-logo-geom-compare PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  target_link_libraries(hp2-logo-geom-compare PRIVATE hp2_build_flags hp2assets ole32 windowscodecs)
  hp2_add_test(test_upscale_class SOURCES tests/test_upscale_class.cpp src/upscale_class.cpp src/upscale.cpp)  # model classifier cascade, stats, override table parser
  target_include_directories(test_upscale_class PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_upscale_method SOURCES tests/test_upscale_method.cpp)  # --method / --models-dir parsing, model resolution, grouping per model
  target_include_directories(test_upscale_method PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_esrgan_policy SOURCES tests/test_esrgan_policy.cpp)
  target_include_directories(test_esrgan_policy PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_hd_quality SOURCES tests/test_hd_quality.cpp)  # .quality record, retry decision, _to_delete moves, plan/work progress lines (headers only)
  target_include_directories(test_hd_quality PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_side_bars SOURCES tests/test_side_bars.cpp)
  target_include_directories(test_side_bars PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_movie_fit SOURCES tests/test_movie_fit.cpp)
  target_include_directories(test_movie_fit PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_hw_budget SOURCES tests/test_hw_budget.cpp)
  target_include_directories(test_hw_budget PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_hud_mask SOURCES tests/test_hud_mask.cpp)  # sharpening: HUD / text mask and the filter CPU copy (ADR 0053)
  target_include_directories(test_hud_mask PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_hd_gen_usage SOURCES tests/test_hd_gen_usage.cpp)  # Hardware Usage presets of the HD generation (fake hardware), batches, thread pool
  target_include_directories(test_hd_gen_usage PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_hd_gen_pipeline SOURCES tests/test_hd_gen_pipeline.cpp)  # double-buffered batch pipeline with a fake GPU stage = sequential results
  target_include_directories(test_hd_gen_pipeline PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_texup_health SOURCES tests/test_texup_health.cpp)  # device-lost detection, bounded output monitor, retry ladder, output file check
  target_include_directories(test_texup_health PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_hd_gen_parallel SOURCES tests/test_hd_gen_parallel.cpp ${HP2_TEXPACK_SOURCES} LIBS ole32 windowscodecs)  # parallel stages = sequential bytes
  target_include_directories(test_hd_gen_parallel PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_shader_cache SOURCES tests/test_shader_cache.cpp src/shader_cache.cpp src/userdata.cpp LIBS d3d11)
  target_include_directories(test_shader_cache PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_pad_ports SOURCES tests/test_pad_ports.cpp)  # Select Car: Square reaches the first port only
  target_include_directories(test_pad_ports PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_gs_scale SOURCES tests/test_gs_scale.cpp)
  target_include_directories(test_gs_scale PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_auto_scale SOURCES tests/test_auto_scale.cpp)  # automatic internal resolution (header only)
  target_include_directories(test_auto_scale PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_gs_hdbias SOURCES tests/test_gs_hdbias.cpp)  # asphalt LOD bias stays out of the integer HD scale (UI stripes regression)
  target_include_directories(test_gs_hdbias PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_gs_colormath SOURCES tests/test_gs_colormath.cpp)
  target_include_directories(test_gs_colormath PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_smoothness SOURCES tests/test_smoothness.cpp)  # dev HUD: rolling frame-time stats, 0-100 score, grades, debug-run env detection (header only)
  target_include_directories(test_smoothness PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_pacing SOURCES tests/test_pacing.cpp)  # exact tick deadlines, resync, present plan, fallback guard, percentiles (header only)
  target_include_directories(test_pacing PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_gs_blend SOURCES tests/test_gs_blend.cpp)  # ALPHA register -> D3D11 blend mapping (header only)
  target_include_directories(test_gs_blend PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_prim_fast SOURCES tests/test_prim_fast.cpp)  # rules of the per-primitive shortcuts (header only, report 97)
  target_include_directories(test_prim_fast PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_perf_guard SOURCES tests/test_perf_guard.cpp)  # idle-loop detector, dynamic resolution guard, HD wrap shift (perf round 3)
  target_include_directories(test_perf_guard PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_mouse_nav SOURCES tests/test_mouse_nav.cpp)  # row grouping, orange test, orientation, window <-> GS mapping (header only)
  target_include_directories(test_mouse_nav PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_escape_key SOURCES tests/test_escape_key.cpp)  # contextual Esc: pad bit per screen, one press per key (header only)
  target_include_directories(test_escape_key PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_menu_repeat SOURCES tests/test_menu_repeat.cpp)  # F1 menu: auto-repeat timing, dirty flag, swallow mask, smoothing (header only)
  target_include_directories(test_menu_repeat PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_nav_repeat SOURCES tests/test_nav_repeat.cpp)  # shared repeat / debounce state machine + tab model (header only)
  target_include_directories(test_nav_repeat PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_audio_gain SOURCES tests/test_audio_gain.cpp)  # volume sliders: gain curve, per-buffer ramp, env parser (header only)
  target_include_directories(test_audio_gain PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_audio_recovery SOURCES tests/test_audio_recovery.cpp)  # retry, stall, silent clock, default change, loss switch (header only)
  target_include_directories(test_audio_recovery PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_deadzone SOURCES tests/test_deadzone.cpp)  # stick dead zone rescale (header only)
  target_include_directories(test_deadzone PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_rumble SOURCES tests/test_rumble.cpp)  # vibration: actuator align, 8->16 bit scaling, strength, zero when disabled (header only)
  target_include_directories(test_rumble PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_quarantine_file SOURCES tests/test_quarantine_file.cpp)  # quarantine.txt writer/parser (header only)
  target_include_directories(test_quarantine_file PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_rtc_clock SOURCES tests/test_rtc_clock.cpp)  # sceCdReadClock reply: BCD, Japan time, midnight, leap day (header only)
  target_include_directories(test_rtc_clock PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_startup_card SOURCES tests/test_startup_card.cpp LIBS user32)  # controls card: timing / animation state, trigger, placement, [overlay] settings
  target_include_directories(test_startup_card PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_monitor_pick SOURCES tests/test_monitor_pick.cpp)  # monitor choice by identity (id, device + size, primary), labels, [display] ini text (header only)
  target_include_directories(test_monitor_pick PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_dpi SOURCES tests/test_dpi.cpp)  # DPI scaling helper, WM_DPICHANGED policy (header only)
  target_include_directories(test_dpi PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_row_help SOURCES tests/test_row_help.cpp src/i18n.cpp LIBS user32)  # F1 row descriptions: all ids, 6 languages, <= 110 chars
  target_include_directories(test_row_help PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_apply_shortcut SOURCES tests/test_apply_shortcut.cpp src/input_glyphs.cpp src/controls.cpp LIBS user32)  # F1 Apply shortcut: X / Square, F5, glyph names
  target_include_directories(test_apply_shortcut PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_framerate_ui SOURCES tests/test_framerate_ui.cpp LIBS user32)  # [graphics] framerate 0/1/2 round-trip, F1 tab underline slide / reduce_motion snap
  target_include_directories(test_framerate_ui PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_race_log SOURCES tests/test_race_log.cpp)  # race start / end lines, track and car names (header only)
  target_include_directories(test_race_log PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_present_hooks SOURCES tests/test_present_hooks.cpp)  # overlay Present hooks keep the graphics lock across Present
  target_include_directories(test_present_hooks PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_stall_record SOURCES tests/test_stall_record.cpp)  # slow-frame record: ring of named waits, overlap, line; phases of a save (header only)
  target_include_directories(test_stall_record PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_texture_trim SOURCES tests/test_texture_trim.cpp)  # cached textures are forgotten in slices (header only)
  target_include_directories(test_texture_trim PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_cpu_level SOURCES tests/test_cpu_level.cpp)  # hp2code.dll CPU level from CPUID bits, package string, gate message (header only)
  target_include_directories(test_cpu_level PRIVATE ${PROJECT_SOURCE_DIR}/recomp/include)
  hp2_add_test(test_game_paths SOURCES tests/test_game_paths.cpp)  # standalone game: disc order, hp2code.dll order, <exe stem>.log (header only)
  target_include_directories(test_game_paths PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_first_run SOURCES tests/test_first_run.cpp)  # first-run defaults: recommended preset only when no settings exist (header only)
  target_include_directories(test_first_run PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
endif()

# GS tests that run the real GS code (gs.cpp and what it links: the renderer, presenter and overlay; no window is made without a present)
if(BUILD_TESTING)
  set(HP2_GS_TEST_SOURCES src/gs.cpp src/gs_gpu.cpp src/d3d11_present.cpp src/overlay.cpp src/startup_card.cpp src/hp2_style.cpp src/controls.cpp src/input_glyphs.cpp src/i18n.cpp
                          src/mouse_nav.cpp ${HP2_TEXPACK_SOURCES} src/shader_cache.cpp src/glyph_shape.cpp src/audio.cpp ${HP2_DEV_HUD_SOURCES})
  hp2_add_test(test_gs_texcache SOURCES tests/test_gs_texcache.cpp ${HP2_GS_TEST_SOURCES} LIBS user32 gdi32 d3d11 ole32 windowscodecs gdiplus)
  target_include_directories(test_gs_texcache PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
endif()
if(BUILD_TESTING)
  hp2_add_test(test_gs_upload SOURCES tests/test_gs_upload.cpp ${HP2_GS_TEST_SOURCES} LIBS user32 gdi32 d3d11 ole32 windowscodecs gdiplus)
  target_include_directories(test_gs_upload PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_gs_rgbaq SOURCES tests/test_gs_rgbaq.cpp ${HP2_GS_TEST_SOURCES} LIBS user32 gdi32 d3d11 ole32 windowscodecs gdiplus)
  target_include_directories(test_gs_rgbaq PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_gs_widealpha SOURCES tests/test_gs_widealpha.cpp ${HP2_GS_TEST_SOURCES} LIBS user32 gdi32 d3d11 ole32 windowscodecs gdiplus)
  target_include_directories(test_gs_widealpha PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_gs_scalehold SOURCES tests/test_gs_scalehold.cpp ${HP2_GS_TEST_SOURCES} LIBS user32 gdi32 d3d11 ole32 windowscodecs gdiplus)  # no old picture after a change of scale
  target_include_directories(test_gs_scalehold PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_lowres_default SOURCES tests/test_lowres_default.cpp ${HP2_GS_TEST_SOURCES} LIBS user32 gdi32 d3d11 ole32 windowscodecs gdiplus)  # low-resolution dust on unless the ini says 0 (ADR 0046)
  target_include_directories(test_lowres_default PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  set_tests_properties(test_lowres_default PROPERTIES ENVIRONMENT "HP2_DATA_DIR=${PROJECT_SOURCE_DIR}/.cache/scratch/lowres-default-tests")  # (read before main)
  hp2_add_test(test_channel_copy SOURCES tests/test_channel_copy.cpp)  # channel copies through 16-bit views (header only)
  target_include_directories(test_channel_copy PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_gs_channelcopy SOURCES tests/test_gs_channelcopy.cpp ${HP2_GS_TEST_SOURCES} LIBS user32 gdi32 d3d11 ole32 windowscodecs gdiplus)  # the arrest camera: GPU = software GS
  target_include_directories(test_gs_channelcopy PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_gs_idletarget SOURCES tests/test_gs_idletarget.cpp ${HP2_GS_TEST_SOURCES} LIBS user32 gdi32 d3d11 ole32 windowscodecs gdiplus)  # write-back of idle small targets
  target_include_directories(test_gs_idletarget PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  hp2_add_test(test_gs_uploadtarget SOURCES tests/test_gs_uploadtarget.cpp ${HP2_GS_TEST_SOURCES} LIBS user32 gdi32 d3d11 ole32 windowscodecs gdiplus)  # an unchanged upload over a GPU target
  target_include_directories(test_gs_uploadtarget PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
endif()
