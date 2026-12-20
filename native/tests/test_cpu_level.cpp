// CPU level of hp2code.dll: features -> level, package string parsing, the gate decision and its message (header only).
#include "hp2/cpu_level.h"

#include <cstring>
#include "minitest.h"

using namespace hp2::cpulevel;

static Features V2() {
  Features f;
  f.sse3 = f.ssse3 = f.sse41 = f.sse42 = f.popcnt = f.cmpxchg16b = f.lahf = true;
  return f;
}
static Features V3() {
  Features f = V2();
  f.osxsave = f.avx = f.avx2 = f.fma = f.f16c = f.movbe = f.bmi1 = f.bmi2 = f.lzcnt = true;
  f.xcr0 = 7;
  return f;
}

TEST(nothing_is_baseline) { CHECK(std::strcmp(level_from_features(Features{}), "x86-64") == 0); }

TEST(sandy_bridge_class_is_v2) {  // B820 / i5-3380M: SSE4.2, POPCNT, AVX at most, no AVX2/BMI/FMA
  CHECK(std::strcmp(level_from_features(V2()), "x86-64-v2") == 0);
  Features ivy = V2();
  ivy.osxsave = ivy.avx = ivy.f16c = true;
  ivy.xcr0 = 7;
  CHECK(std::strcmp(level_from_features(ivy), "x86-64-v2") == 0);
}

TEST(haswell_class_is_v3) { CHECK(std::strcmp(level_from_features(V3()), "x86-64-v3") == 0); }

TEST(every_v3_bit_is_required) {
  for (int bit = 0; bit < 8; ++bit) {
    Features f = V3();
    switch (bit) {
      case 0: f.avx2 = false; break;
      case 1: f.fma = false; break;
      case 2: f.f16c = false; break;
      case 3: f.movbe = false; break;
      case 4: f.bmi1 = false; break;
      case 5: f.bmi2 = false; break;
      case 6: f.lzcnt = false; break;
      default: f.avx = false; break;
    }
    CHECK(LevelFromFeatures(f) == Level::V2);
  }
}

TEST(avx_needs_os_support) {  // AVX bit alone is not enough: OSXSAVE and XCR0 bits 1-2
  Features f = V3();
  f.osxsave = false;
  CHECK(LevelFromFeatures(f) == Level::V2);
  f = V3();
  f.xcr0 = 3;
  CHECK(LevelFromFeatures(f) == Level::V2);
  f.xcr0 = 6;
  CHECK(LevelFromFeatures(f) == Level::V3);
}

TEST(every_v2_bit_is_required) {
  for (int bit = 0; bit < 7; ++bit) {
    Features f = V2();
    switch (bit) {
      case 0: f.sse3 = false; break;
      case 1: f.ssse3 = false; break;
      case 2: f.sse41 = false; break;
      case 3: f.sse42 = false; break;
      case 4: f.popcnt = false; break;
      case 5: f.cmpxchg16b = false; break;
      default: f.lahf = false; break;
    }
    CHECK(LevelFromFeatures(f) == Level::Baseline);
    Features g = V3();
    g.sse42 = bit == 3 ? false : g.sse42;  // a v3 machine missing a v2 bit is not v3 either
    if (bit == 3) CHECK(LevelFromFeatures(g) == Level::Baseline);
  }
}

TEST(package_string_parsing) {
  CHECK(ParseLevel("x86-64") == Level::Baseline);
  CHECK(ParseLevel("x86-64-v2") == Level::V2);
  CHECK(ParseLevel("x86-64-v3") == Level::V3);
  CHECK(ParseLevel("") == Level::V3);          // unknown: the strictest
  CHECK(ParseLevel("skylake") == Level::V3);
}

TEST(gate_decision) {
  CHECK(HostCanRun(Level::V3, Level::V3));
  CHECK(HostCanRun(Level::V3, Level::V2));
  CHECK(HostCanRun(Level::V2, Level::V2));
  CHECK(!HostCanRun(Level::V2, Level::V3));
  CHECK(!HostCanRun(Level::Baseline, Level::V2));
}

TEST(gate_message_names_both_levels_and_the_fix) {
  const std::string m = GateMessage("x86-64-v3", Level::V2);
  CHECK(m.find("x86-64-v3") != std::string::npos);
  CHECK(m.find("x86-64-v2") != std::string::npos);
  CHECK(m.find("Prepare") != std::string::npos);
  CHECK(m.find("hp2code.dll") != std::string::npos);
}

MINITEST_MAIN()
