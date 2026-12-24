# cmake -DEXE=<nfshp2.exe> -DEXPECT=<0|1> -P tools/check-autopilot.cmake
# The test-only autopilot (ADR 0049) leaves its marker and its variable's name in an executable that has it. With EXPECT=0
# (every release) neither may be there; with EXPECT=1 (the autotest build) both must be, which shows that the check can see them.
if(NOT EXISTS "${EXE}")
  message(FATAL_ERROR "check-autopilot: no such file: ${EXE}")
endif()
foreach(needle "HP2-AUTOPILOT-TEST-ONLY" "HP2_AUTOPILOT" "HP2_REPLAY")
  file(STRINGS "${EXE}" found REGEX "${needle}" LIMIT_COUNT 1)
  if(EXPECT AND NOT found)
    message(FATAL_ERROR "check-autopilot: '${needle}' is missing from ${EXE}, which should have the autopilot")
  elseif(NOT EXPECT AND found)
    message(FATAL_ERROR "check-autopilot: the test-only autopilot ('${needle}') is in ${EXE}; this build must not ship")
  endif()
endforeach()
message(STATUS "check-autopilot: OK (expected: ${EXPECT})")
