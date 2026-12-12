// Which upscaler a texture should get (docs/research/upscale-models-integration.md section 3): pure, CPU only, deterministic.
// Std = Real-ESRGAN x4plus (the default, bit-identical to before), Nomos = 4xNomos8kSC (vegetation, asphalt, paint),
// Lanczos = the built-in filter (sky, smoke, soft-alpha sprites).
#pragma once
#include <cstdint>
#include <cstring>
#include <vector>

namespace texup {

enum class Model { Std, Nomos, Lanczos };

inline const char* ModelName(Model m) { return m == Model::Std ? "std" : m == Model::Nomos ? "nomos" : "lanczos"; }

// Everything the cascade looks at. Computed in one pass by ComputeClassStats; PickModelFromStats is a pure function of it, so
// unit tests feed numbers (no ROM-derived images).
struct ClassStats {
  std::uint32_t w = 0, h = 0;
  bool glyph = false;          // IsGlyph
  bool fewColour = false;      // IsFewColourFlat
  double equalNeighbours = 0;  // share of visible neighbour pairs exactly equal (Classify)
  double transparent = 0;      // share of fully transparent texels
  double partial = 0;          // share of see-through texels (alpha 1..191)
  int colours = 0;             // distinct 4-bit-per-channel colours among texels with alpha >= 16
  double satMean = 0;          // mean HSV saturation 0..1 of those texels
  double lumMean = 0;          // mean luminance 0..255
  double lumStd = 0;           // luminance standard deviation
  double greenShare = 0;       // share of texels with G > max(R, B) + 8
  double edgeDensity = 0;      // share of neighbour pairs with an RGB-sum step >= 60
  double gradX = 0;            // mean absolute horizontal luminance step
  double wrapX = 0, wrapY = 0; // wrap step / max(inner step, 1) along each axis (<= 1.5: tiles smoothly)
};

struct Choice {
  Model model = Model::Std;
  const char* rule = "default";  // which cascade rule matched (for --classify-models and tests)
  bool cpuArt = false;           // glyph / few-colour art: the CPU vector filters, no model involved (model stays Std)
};

// Thresholds, tuned on the 24 samples (.cache/scratch/upscale-compare, 24/24 against samples.csv; numeric rows in test_upscale_class.cpp).
inline constexpr double kSoftAlphaPartial = 0.25, kSoftLumMin = 20.0, kSoftLumStdMax = 45.0, kSoftEdgeMax = 0.10;
inline constexpr int kSmoothColoursMin = 100;
inline constexpr double kSmoothGradMax = 6.0, kSmoothEdgeMax = 0.06;
inline constexpr double kUiEqualMin = 0.35;
inline constexpr int kUiColoursMax = 64;
inline constexpr std::uint32_t kUiSmallW = 128, kUiSmallH = 64;
inline constexpr double kTilerWrapMax = 1.5, kTilerEdgeMin = 0.15, kTilerSatMax = 0.35;
inline constexpr double kVegGreenMin = 0.35, kVegPartialMin = 0.05, kVegTransLo = 0.15, kVegTransHi = 0.6, kVegGreenAlt = 0.25;
inline constexpr double kMaskLumMax = 20.0, kMaskAlphaMin = 0.5;  // dark see-through masks (tree shadows)
inline constexpr double kAsphaltLumMax = 60.0, kAsphaltSatMax = 0.30, kAsphaltEdgeMax = 0.05, kAsphaltTransMax = 0.05;
inline constexpr std::uint32_t kCarMinTexels = 128 * 128;
inline constexpr double kCarEqualMin = 0.75, kCarTransMax = 0.05;

// ADR 0037: which upscaler slot a texture belongs to. UI = glyph-listed (ADR 0027) or the classifier's cpu-art / ui rules (menus, HUD,
// fonts); World = everything else (soft-alpha, sky, vegetation, mask, asphalt, paint, tiler, default). The cascade is unchanged.
enum class Category { UI, World };
inline const char* CategoryName(Category c) { return c == Category::UI ? "ui" : "world"; }
inline bool ParseCategory(const char* s, Category& out) {
  if (s && std::strcmp(s, "ui") == 0) out = Category::UI;
  else if (s && std::strcmp(s, "world") == 0) out = Category::World;
  else return false;
  return true;
}
inline Category CategoryOf(const Choice& c, bool glyphListed) {
  if (glyphListed || c.cpuArt || (c.rule && (std::strcmp(c.rule, "cpu-art") == 0 || std::strcmp(c.rule, "ui") == 0))) return Category::UI;
  return Category::World;
}

ClassStats ComputeClassStats(const std::vector<std::uint32_t>& bgra, std::uint32_t w, std::uint32_t h);
// The cascade (rules 2..8; the override table, rule 1, is applied by the caller: upscale_overrides.h).
Choice PickModelFromStats(const ClassStats& s);
inline Choice PickModel(const std::vector<std::uint32_t>& bgra, std::uint32_t w, std::uint32_t h, ClassStats* stats = nullptr) {
  const ClassStats s = ComputeClassStats(bgra, w, h);
  if (stats) *stats = s;
  return PickModelFromStats(s);
}

}  // namespace texup
