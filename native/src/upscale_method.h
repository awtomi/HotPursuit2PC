// hp2-texup --method standard|balanced|nomos|lanczos and --models-dir <dir> (docs/research/upscale-models-integration.md): pure helpers, CPU only,
// unit-tested without a GPU. standard (the default, no flag) keeps today's behaviour: every tool texture goes through realesrgan-x4plus.
#pragma once
#include "upscale_class.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace texup {

enum class Method { Standard, Balanced, Nomos, Lanczos };

inline bool ParseMethod(const std::wstring& s, Method& out) {
  if (s == L"standard") out = Method::Standard;
  else if (s == L"balanced") out = Method::Balanced;
  else if (s == L"nomos") out = Method::Nomos;
  else if (s == L"lanczos") out = Method::Lanczos;
  else return false;
  return true;
}

// ADR 0037 upscaler slots: the registry ids (launcher/src/upscaler_registry.h) hp2-texup understands. "auto" = the ADR 0036 classifier.
inline constexpr const char* kSlotBuiltin = "builtin";
inline constexpr const char* kSlotX4plus = "realesrgan-x4plus";
inline constexpr const char* kSlotNomos = "nomos8ksc";
inline constexpr const char* kSlotAuto = "auto";
inline bool IsSlotId(const std::string& s) { return s == kSlotBuiltin || s == kSlotX4plus || s == kSlotNomos || s == kSlotAuto; }

struct MethodOptions {
  Method method = Method::Standard;
  std::filesystem::path modelsDir;  // empty: only <tool folder>\models
  bool retryModelChange = false;    // --retry-model-change: results made by another model than the one now wanted are made again
  std::string uiUpscaler, worldUpscaler;  // --ui-upscaler / --world-upscaler: slot ids; both empty = the --method path (unchanged)
  std::optional<Category> onlyCategory;   // --only-category ui|world: textures of the other category are left alone
  bool PairMode() const { return !uiUpscaler.empty() || !worldUpscaler.empty(); }
};

// The (ui, world) slots of a --method word: the alias of ADR 0037 (standard = both x4plus).
struct SlotPair {
  std::string ui = kSlotX4plus, world = kSlotX4plus;
  bool operator==(const SlotPair& o) const { return ui == o.ui && world == o.world; }
};
inline SlotPair PairOfMethod(Method m) {
  switch (m) {
    case Method::Balanced: return {kSlotX4plus, kSlotAuto};
    case Method::Nomos: return {kSlotNomos, kSlotNomos};
    case Method::Lanczos: return {kSlotBuiltin, kSlotBuiltin};
    default: return {};
  }
}
// The slots of a run: the explicit ones (a missing side is x4plus), else the --method alias.
inline SlotPair SlotsOf(const MethodOptions& o) {
  if (!o.PairMode()) return PairOfMethod(o.method);
  SlotPair p;
  if (!o.uiUpscaler.empty()) p.ui = o.uiUpscaler;
  if (!o.worldUpscaler.empty()) p.world = o.worldUpscaler;
  return p;
}

// Consumes one option of the method family. Returns 0 when `a` is not one of them, 1 when it took only `a`, 2 when it also took `next`
// (the value), -1 when it is one of them but its value is missing or invalid (`err` says why).
inline int ConsumeMethodArg(const std::wstring& a, const std::wstring* next, MethodOptions& o, std::wstring& err) {
  if (a == L"--retry-model-change") {
    o.retryModelChange = true;
    return 1;
  }
  if (a == L"--method") {
    if (!next || !ParseMethod(*next, o.method)) {
      err = L"--method must be standard, balanced, nomos or lanczos";
      return -1;
    }
    return 2;
  }
  if (a == L"--ui-upscaler" || a == L"--world-upscaler") {
    std::string id;
    if (next)
      for (const wchar_t c : *next) id.push_back(c < 128 ? static_cast<char>(c) : '?');
    if (!next || !IsSlotId(id)) {
      err = a + L" must be builtin, realesrgan-x4plus, nomos8ksc or auto";
      return -1;
    }
    (a == L"--ui-upscaler" ? o.uiUpscaler : o.worldUpscaler) = id;
    return 2;
  }
  if (a == L"--only-category") {
    Category c = Category::UI;
    const std::string n = next && *next == L"ui" ? "ui" : next && *next == L"world" ? "world" : "";
    if (!ParseCategory(n.c_str(), c)) {
      err = L"--only-category must be ui or world";
      return -1;
    }
    o.onlyCategory = c;
    return 2;
  }
  if (a == L"--models-dir") {
    if (!next || next->empty()) {
      err = L"--models-dir needs a folder";
      return -1;
    }
    o.modelsDir = *next;
    return 2;
  }
  return 0;
}

// ncnn model name (the file basename of <name>.param / <name>.bin). Std is named by --model (default realesrgan-x4plus).
inline std::wstring NomosModelName() { return L"4xNomos8kSC-x4"; }
inline std::wstring ModelNameFor(Model m, const std::wstring& stdName) { return m == Model::Nomos ? NomosModelName() : stdName; }
// The quality record's result word of a model result: Std stays "esrgan" (bit-identical records), Nomos is "esrgan-nomos".
inline const char* ResultWord(Model m) { return m == Model::Nomos ? "esrgan-nomos" : "esrgan"; }

// The folder to pass as the tool's -m for `name`: <modelsDir>\name.param first (when a models dir is given), then <toolModels>\name.param.
// Empty when neither has the .param and .bin.
inline std::filesystem::path FindModelDir(const std::wstring& name, const std::filesystem::path& modelsDir, const std::filesystem::path& toolModels,
                                          const std::function<bool(const std::filesystem::path&)>& exists) {
  for (const std::filesystem::path& d : {modelsDir, toolModels}) {
    if (d.empty()) continue;
    if (exists(d / (name + L".param")) && exists(d / (name + L".bin"))) return d;
  }
  return {};
}

// The model one texture goes to. `c`: the classifier's choice (balanced only); `forced`: an override-table entry (balanced only);
// nomosInstalled false demotes Nomos to Std (the default model, always present) so a missing download never loses a texture.
inline Model ResolveModel(Method m, const Choice* c, std::optional<Model> forced, bool nomosInstalled) {
  Model r = Model::Std;
  switch (m) {
    case Method::Standard: return Model::Std;
    case Method::Lanczos: return Model::Lanczos;
    case Method::Nomos: r = Model::Nomos; break;
    case Method::Balanced:
      if (forced) r = *forced;
      else if (c && !c->cpuArt) r = c->model;
      break;
  }
  return r == Model::Nomos && !nomosInstalled ? Model::Std : r;
}

// ADR 0037: the model of one slot id. builtin = the CPU filter, nomos8ksc = Nomos (x4plus when not installed), auto = the classifier
// (ResolveModel Balanced), anything else = x4plus.
inline Model SlotModel(const std::string& id, const Choice* c, std::optional<Model> forced, bool nomosInstalled) {
  if (id == kSlotBuiltin) return Model::Lanczos;
  if (id == kSlotNomos) return nomosInstalled ? Model::Nomos : Model::Std;
  if (id == kSlotAuto) return ResolveModel(Method::Balanced, c, forced, nomosInstalled);
  return Model::Std;
}
// The model a texture of `cat` gets from the pair. `c` may be null only when the answer cannot depend on it (both slots equal and
// not auto); NeedsClassifier says when.
inline bool NeedsClassifier(const SlotPair& s) { return s.ui != s.world || s.ui == kSlotAuto; }
inline Model ResolveModelFor(Category cat, const SlotPair& s, const Choice* c, std::optional<Model> forced, bool nomosInstalled) {
  return SlotModel(cat == Category::UI ? s.ui : s.world, c, forced, nomosInstalled);
}
inline bool PairUsesNomos(const SlotPair& s) { return s.ui == kSlotNomos || s.world == kSlotNomos || s.ui == kSlotAuto || s.world == kSlotAuto; }

// Tool runs are made per model (one process loads one model): the indices of `models` grouped by model, groups in the fixed order
// Std, Nomos (Lanczos never reaches the tool), each group in its original order. Empty groups are left out.
struct ModelGroup {
  Model model = Model::Std;
  std::vector<std::size_t> ids;
};
inline std::vector<ModelGroup> GroupByModel(const std::vector<Model>& models) {
  std::vector<ModelGroup> out;
  for (const Model m : {Model::Std, Model::Nomos}) {
    ModelGroup g;
    g.model = m;
    for (std::size_t i = 0; i < models.size(); ++i)
      if (models[i] == m) g.ids.push_back(i);
    if (!g.ids.empty()) out.push_back(std::move(g));
  }
  return out;
}

// --retry-model-change: does a recorded model result differ from what is wanted now? Only results of the tool path ("esrgan",
// "esrgan-nomos") and of a Lanczos choice ("ok" on class photo) are judged; anything else (glyph, few-colour, fallbacks) is left alone.
inline bool ModelChanged(const std::string& recordedClass, const std::string& recordedResult, Model wanted) {
  if (recordedClass != "photo") return false;
  if (recordedResult != "esrgan" && recordedResult != "esrgan-nomos" && recordedResult != "ok") return false;
  const char* want = wanted == Model::Lanczos ? "ok" : ResultWord(wanted);
  return recordedResult != want;
}

// ---- What the model must not be used for (Tomi's report of 2026-12-30: blurred grass, broken badges on the BMW M5) ----------

// The sizes of the disc's car paint textures: the 512x320 body skin and its small second part (120x80, police 128x80). The model
// turns their badges, a few texels wide, into invented shapes: they are always enlarged with Lanczos.
inline bool IsCarSkin(std::uint32_t w, std::uint32_t h) {
  return (w == 512 && h == 320) || (w == 128 && h == 80) || (w == 120 && h == 80);
}

// A model result that keeps less than this share of the original's fine detail is replaced by the Lanczos enlargement. Measured on
// the owner's pack: results judged good keep 0.63 (5th percentile) to 0.86 (median); the ones judged blurred by eye (ground, rock,
// trees, fences, also two that came out black) keep 0.31 at the median, under 0.48 for 95 of 100. Lanczos keeps 0.74.
inline constexpr double kMinDetailKept = 0.5;
inline constexpr double kMinDetail = 1.0;  // (luma levels: below this the original has no detail to judge by)

// Root mean square of luma minus its 3x3 mean, over the neighbourhoods that are opaque everywhere; -1 with fewer than 64 of them.
inline double FineDetail(const std::vector<double>& luma, const std::vector<char>& opaque, std::uint32_t w, std::uint32_t h) {
  double sum = 0;
  std::size_t n = 0;
  for (std::size_t y = 1; y + 1 < h; ++y)
    for (std::size_t x = 1; x + 1 < w; ++x) {
      double mean = 0;
      bool all = true;
      for (std::size_t j = y - 1; j <= y + 1; ++j)
        for (std::size_t i = x - 1; i <= x + 1; ++i) all = all && opaque[j * w + i], mean += luma[j * w + i];
      if (!all) continue;
      const double e = luma[y * w + x] - mean / 9;
      sum += e * e;
      ++n;
    }
  return n < 64 ? -1.0 : std::sqrt(sum / static_cast<double>(n));
}

// `big` (w*k x h*k) averaged back to the original's size: its fine detail over the original's. -1: cannot be judged.
inline double DetailKept(const std::vector<std::uint32_t>& orig, std::uint32_t w, std::uint32_t h, const std::vector<std::uint32_t>& big, std::uint32_t k) {
  const std::size_t n = static_cast<std::size_t>(w) * h;
  if (!k || orig.size() != n || big.size() != n * k * k) return -1.0;
  const auto lumaOf = [](std::uint32_t p) { return 0.114 * (p & 0xFF) + 0.587 * ((p >> 8) & 0xFF) + 0.299 * ((p >> 16) & 0xFF); };
  std::vector<double> a(n), b(n);
  std::vector<char> opaque(n);
  for (std::size_t y = 0; y < h; ++y)
    for (std::size_t x = 0; x < w; ++x) {
      const std::size_t at = y * w + x;
      a[at] = lumaOf(orig[at]);
      opaque[at] = (orig[at] >> 24) >= 200;
      double s = 0;
      for (std::size_t j = 0; j < k; ++j)
        for (std::size_t i = 0; i < k; ++i) s += lumaOf(big[(y * k + j) * w * k + x * k + i]);
      b[at] = s / (static_cast<double>(k) * k);
    }
  const double before = FineDetail(a, opaque, w, h);
  if (before < kMinDetail) return -1.0;
  return FineDetail(b, opaque, w, h) / before;
}

inline bool LosesDetail(double kept) { return kept >= 0 && kept < kMinDetailKept; }

}  // namespace texup
