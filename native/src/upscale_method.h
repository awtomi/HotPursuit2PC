// hp2-texup --method standard|balanced|nomos|lanczos and --models-dir <dir> (docs/research/upscale-models-integration.md): pure helpers, CPU only,
// unit-tested without a GPU. standard (the default, no flag) keeps today's behaviour: every tool texture goes through realesrgan-x4plus.
#pragma once
#include "upscale_class.h"

#include <cstddef>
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

struct MethodOptions {
  Method method = Method::Standard;
  std::filesystem::path modelsDir;  // empty: only <tool folder>\models
  bool retryModelChange = false;    // --retry-model-change: results made by another model than the one now wanted are made again
};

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

}  // namespace texup
