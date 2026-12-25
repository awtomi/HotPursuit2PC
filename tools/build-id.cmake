cmake_minimum_required(VERSION 3.25)
# cmake -DREPO=<source folder> -DOUT=<header> -P tools/build-id.cmake
# The commit the test-only build (ADR 0050) is made from, "-dirty" when tracked files are changed. Run at every build, so an
# incremental build never keeps an older name; the header is rewritten only when the name changes.
set(id "unknown")
find_program(GIT git)
if(GIT)
  execute_process(COMMAND "${GIT}" -C "${REPO}" rev-parse --short=7 HEAD
                  OUTPUT_VARIABLE head RESULT_VARIABLE head_result OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  execute_process(COMMAND "${GIT}" --no-optional-locks -C "${REPO}" status --porcelain --untracked-files=no
                  OUTPUT_VARIABLE changes RESULT_VARIABLE status_result OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  if(head_result EQUAL 0 AND status_result EQUAL 0)
    set(id "${head}")
    if(NOT changes STREQUAL "")
      string(APPEND id "-dirty")
    endif()
  endif()
endif()
file(CONFIGURE OUTPUT "${OUT}" CONTENT "#define HP2_BUILD_COMMIT \"@id@\"\n" @ONLY)
