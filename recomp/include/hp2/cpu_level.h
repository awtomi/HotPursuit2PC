// CPU level of the translated code (hp2code.dll): the package is compiled for the LLVM level the PC that builds it supports,
// and the game refuses a package built for a higher level than the PC running it. Pure logic plus a thin host detector
// (header only; shared by the converter, the recompiler's default options and the game).
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
#include <intrin.h>
#endif

namespace hp2::cpulevel {

// The CPUID / XGETBV facts the levels need (docs/LOW_END_TARGET_CHECKLIST.md section 6).
struct Features {
  bool sse3 = false, ssse3 = false, sse41 = false, sse42 = false, popcnt = false, cmpxchg16b = false;  // CPUID.01H:ECX bits 0, 9, 19, 20, 23, 13
  bool lahf = false;                                                                                      // CPUID.80000001H:ECX bit 0
  bool osxsave = false, avx = false;                                                                      // CPUID.01H:ECX bits 27, 28
  std::uint64_t xcr0 = 0;                                                                                 // XGETBV(0); bits 1-2 = SSE and AVX state
  bool fma = false, f16c = false, movbe = false;                                                          // CPUID.01H:ECX bits 12, 29, 22
  bool bmi1 = false, avx2 = false, bmi2 = false;                                                          // CPUID.07H.0:EBX bits 3, 5, 8
  bool lzcnt = false;                                                                                     // CPUID.80000001H:ECX bit 5
};

enum class Level { Baseline = 0, V2 = 1, V3 = 2 };

inline const char* LevelName(Level l) { return l == Level::V3 ? "x86-64-v3" : l == Level::V2 ? "x86-64-v2" : "x86-64"; }

inline bool HasV2(const Features& f) { return f.sse3 && f.ssse3 && f.sse41 && f.sse42 && f.popcnt && f.cmpxchg16b && f.lahf; }

inline Level LevelFromFeatures(const Features& f) {
  if (!HasV2(f)) return Level::Baseline;
  const bool avx = f.osxsave && f.avx && (f.xcr0 & 6) == 6;  // the OS saves the YMM state
  if (avx && f.avx2 && f.fma && f.f16c && f.movbe && f.bmi1 && f.bmi2 && f.lzcnt) return Level::V3;
  return Level::V2;
}

// The LLVM CPU name for the features: "x86-64-v3", "x86-64-v2" or "x86-64".
inline const char* level_from_features(const Features& f) { return LevelName(LevelFromFeatures(f)); }

// A package's cpu string; an empty or unknown one counts as the strictest level (the old fixed default).
inline Level ParseLevel(std::string_view s) {
  if (s == "x86-64") return Level::Baseline;
  if (s == "x86-64-v2") return Level::V2;
  return Level::V3;
}

inline bool HostCanRun(Level host, Level package) { return static_cast<int>(host) >= static_cast<int>(package); }

// What the game says when the package needs more than this CPU has.
inline std::string GateMessage(std::string_view packageCpu, Level host) {
  std::string m = "This game's code package (hp2code.dll) was built for the CPU level ";
  m += packageCpu.empty() ? std::string("(unknown)") : std::string(packageCpu);
  m += ", but this CPU only supports ";
  m += LevelName(host);
  m += ". Run Prepare in the launcher to rebuild hp2code.dll for this PC.";
  return m;
}

// The host's features (CPUID / XGETBV); all false on a build that cannot ask.
inline Features DetectFeatures() {
  Features f;
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
  const auto bit = [](int value, int b) { return ((static_cast<unsigned>(value) >> b) & 1u) != 0; };
  int r[4] = {};
  __cpuid(r, 0);
  const int maxLeaf = r[0];
  if (maxLeaf < 1) return f;
  __cpuid(r, 1);
  f.sse3 = bit(r[2], 0);
  f.cmpxchg16b = bit(r[2], 13);
  f.ssse3 = bit(r[2], 9);
  f.sse41 = bit(r[2], 19);
  f.sse42 = bit(r[2], 20);
  f.popcnt = bit(r[2], 23);
  f.fma = bit(r[2], 12);
  f.movbe = bit(r[2], 22);
  f.osxsave = bit(r[2], 27);
  f.avx = bit(r[2], 28);
  f.f16c = bit(r[2], 29);
  if (f.osxsave) f.xcr0 = _xgetbv(0);
  if (maxLeaf >= 7) {
    __cpuidex(r, 7, 0);
    f.bmi1 = bit(r[1], 3);
    f.avx2 = bit(r[1], 5);
    f.bmi2 = bit(r[1], 8);
  }
  __cpuid(r, static_cast<int>(0x80000000u));
  if (static_cast<unsigned>(r[0]) >= 0x80000001u) {
    __cpuid(r, static_cast<int>(0x80000001u));
    f.lahf = bit(r[2], 0);
    f.lzcnt = bit(r[2], 5);
  }
#endif
  return f;
}
inline Level HostLevel() { return LevelFromFeatures(DetectFeatures()); }

}  // namespace hp2::cpulevel
