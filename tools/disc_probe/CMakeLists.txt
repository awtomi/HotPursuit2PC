# hp2-disc-probe: read-only edition probe (names, sizes, hashes, patch-word checks) + hash-only registry.
# The registry (converter/data/edition_profiles.tsv) is compiled in as a raw string.
set(HP2_PROFILES_TSV ${PROJECT_SOURCE_DIR}/converter/data/edition_profiles.tsv)
set(HP2_PROFILES_INC ${CMAKE_CURRENT_BINARY_DIR}/generated/edition_profiles.inc)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${HP2_PROFILES_TSV})
file(READ ${HP2_PROFILES_TSV} hp2_profiles_text)
file(CONFIGURE OUTPUT ${HP2_PROFILES_INC} CONTENT "R\"HP2TSV(${hp2_profiles_text})HP2TSV\"\n" @ONLY NEWLINE_STYLE UNIX)

add_library(hp2probe STATIC probe.cpp sources.cpp ${PROJECT_SOURCE_DIR}/launcher/src/iso_disc.cpp)
target_include_directories(hp2probe PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/recomp/include PRIVATE ${PROJECT_SOURCE_DIR}/launcher/src)
target_link_libraries(hp2probe PUBLIC hp2_build_flags hp2assets)

add_executable(hp2-disc-probe main.cpp)
target_include_directories(hp2-disc-probe PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
target_link_libraries(hp2-disc-probe PRIVATE hp2probe)

if(BUILD_TESTING)
  hp2_add_test(test_disc_probe SOURCES tests/test_disc_probe.cpp LIBS hp2probe)
  target_include_directories(test_disc_probe PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
  target_compile_definitions(test_disc_probe PRIVATE HP2_PROBE_SCRATCH="${CMAKE_CURRENT_BINARY_DIR}")
endif()
