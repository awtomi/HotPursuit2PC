cmake_minimum_required(VERSION 3.25)

project(HotPursuit2PC
  VERSION 0.5.10
  DESCRIPTION "A native Windows port of NFS Hot Pursuit 2 (PS2, NTSC-U), built from the user's own disc"
  LANGUAGES C CXX RC)   # C: only for third-party libraries pulled in by engine/; RC: the embedded app icon

if(NOT WIN32)
  message(FATAL_ERROR "HotPursuit2PC targets Windows 10/11 x64 only (brief: target platform).")
endif()
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "HotPursuit2PC must be built for x64.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Static CRT: every shipped .exe must run on a clean Windows machine (ADR 0002).
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

option(HP2_WERROR "Treat compiler warnings as errors" OFF)
# Dev-only frame-rate / smoothness HUD (ADR 0042): compiled into the native exe for dev / release / profile builds, OFF in the "dist"
# preset that tools/package-release.ps1 builds, so a shipped exe has neither the code nor the strings.
option(HP2_DEV_HUD "Compile the dev-only FPS / smoothness HUD into the native runtime" ON)
if(HP2_DEV_HUD)
  add_compile_definitions(HP2_DEV_HUD)
endif()
# The shipped build (dist, no dev HUD) records at most a .pdb's file name in any program, never the build folder. Other builds
# keep the full path: HP2_SAMPLE finds the symbols through it when the exe runs from a copy.
if(MSVC AND NOT HP2_DEV_HUD)
  add_link_options(/PDBALTPATH:%_PDB%)
endif()

# Test-only autopilot (ADR 0049): drives the game through the pad for tools/route-test.ps1. ON only in the "autotest" preset; a
# release never has the code (checked by the test_autopilot_presence test and by tools/package-release.ps1).
option(HP2_AUTOPILOT "Compile the test-only autopilot into the native runtime (never for a release)" OFF)

# The reference build: the Play!-based launcher in engine/ (needs tools/fetch-play.ps1) and the converter's CLI and window.
# A development oracle for the translator; nothing of it is in the package or the installer, so it is off by default.
option(HP2_BUILD_REFERENCE "Also build the Play! reference launcher and the converter programs" OFF)

# Common compile settings for every first-party target.
add_library(hp2_build_flags INTERFACE)
target_compile_definitions(hp2_build_flags INTERFACE
  UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
if(MSVC)
  target_compile_options(hp2_build_flags INTERFACE /W4 /permissive- /utf-8 /Zc:__cplusplus
    $<$<BOOL:${HP2_WERROR}>:/WX>)
endif()

# One version everywhere: the header, the manifests and the version resources are made from project(VERSION).
configure_file(cmake/hp2_version.h.in "${CMAKE_BINARY_DIR}/generated/hp2_version.h" @ONLY)
configure_file(cmake/version_info.rc.in "${CMAKE_BINARY_DIR}/generated/version_info.rc" @ONLY)
include_directories("${CMAKE_BINARY_DIR}/generated")

include(CTest)   # defines BUILD_TESTING (ON by default) and enables testing

add_subdirectory(tests/harness)
add_subdirectory(assets-pipeline)
add_subdirectory(recomp)
add_subdirectory(engine/vdisc) # before native/: the game links it; needs no Play! source
add_subdirectory(native)     # the native runtime: no reference-core code
add_subdirectory(launcher)   # the player's front end of the native game (ADR 0016)
add_subdirectory(tools/disc_probe)  # hp2-disc-probe: read-only edition probe
if(HP2_BUILD_REFERENCE)
  add_subdirectory(engine)    # before converter/: the converter embeds the launcher when it exists
endif()
add_subdirectory(converter)   # hp2core always (the virtual disc links it); CLI and window only in the reference build
if(BUILD_TESTING)
  add_subdirectory(tests)
endif()
