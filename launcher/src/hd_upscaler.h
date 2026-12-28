// HD upscaling method (docs/research/upscale-models-integration.md section 4): [textures] hd_upscaler = standard|balanced|nomos|lanczos
// in launcher.ini, the generation cache key (generated.ini), the hp2-texup arguments and the time estimate factors. Pure (no UI, no I/O).
// `standard` is bit-identical to what the launcher always did: it emits no new argument and no new generated.ini line.
#pragma once
#include <cstdint>
#include <string>
#include <string_view>

#include "upscale_models.h"

namespace hdup {

enum class Method { Standard, Balanced, Nomos, Lanczos };
inline constexpr int kCount = 4;
inline constexpr const char* kNomosId = "4xNomos8kSC-x4";

inline const char* Key(Method m) {
  switch (m) {
    case Method::Balanced: return "balanced";
    case Method::Nomos: return "nomos";
    case Method::Lanczos: return "lanczos";
    default: return "standard";
  }
}
// A missing or unknown word is Standard.
inline Method Parse(std::string_view s) {
  if (s == "balanced") return Method::Balanced;
  if (s == "nomos") return Method::Nomos;
  if (s == "lanczos") return Method::Lanczos;
  return Method::Standard;
}
inline Method FromIndex(int i) { return i >= 0 && i < kCount ? static_cast<Method>(i) : Method::Standard; }
inline bool NeedsNomos(Method m) { return m == Method::Balanced || m == Method::Nomos; }

// The allowlisted Nomos entry (nullptr when the table has none).
inline const hp2models::Known* NomosModel() {
  for (const hp2models::Known& k : hp2models::kKnownModels)
    if (std::string_view(k.id) == kNomosId) return &k;
  return nullptr;
}

// The method a run really uses: Balanced / Nomos need the installed Nomos model and the Real-ESRGAN tool, else they are Standard
// (the same run as before the setting existed). Lanczos needs neither.
inline Method Effective(Method chosen, bool nomosInstalled, bool haveTool) {
  if (NeedsNomos(chosen) && !(nomosInstalled && haveTool)) return Method::Standard;
  return chosen;
}

// Cache identity of a run, "" for Standard (unchanged key). Otherwise "<method>" or "<method>;<model>:<sha256 of its .bin>".
inline std::string Canon(std::string_view method, std::string_view models) {
  if (method.empty() || method == "standard") return std::string();
  std::string s(method);
  if (!models.empty()) s += ";" + std::string(models);
  return s;
}
inline std::string ModelsField(Method m) {
  if (!NeedsNomos(m)) return std::string();
  const hp2models::Known* k = NomosModel();
  return k ? std::string(k->id) + ":" + (k->bin.sha256 ? k->bin.sha256 : "") : std::string();
}
inline std::string CacheKey(Method effective) { return Canon(Key(effective), ModelsField(effective)); }
// The extra generated.ini lines of a finished run ("" for Standard: the file stays as it always was).
inline std::string IniLines(Method effective) {
  if (effective == Method::Standard) return std::string();
  std::string s = std::string("upscaler=") + Key(effective) + "\n";
  if (const std::string m = ModelsField(effective); !m.empty()) s += "models=" + m + "\n";
  return s;
}
// True when the folder was made with another method than `effective` (`recordedUpscaler` / `recordedModels` are the generated.ini values,
// empty when absent: an old folder is Standard).
inline bool Changed(Method effective, std::string_view recordedUpscaler, std::string_view recordedModels) {
  return Canon(recordedUpscaler, recordedModels) != CacheKey(effective);
}

// What hp2-texup gets for the method, appended after the usage arguments. `modelsDir` is <data>\upscale-models. Standard: the exact
// arguments of before (the caller's own "--filter auto --tool ..." / "--filter lanczos"). Not emitted by texup yet: --method and
// --models-dir are the flags the spec names, passed only when the setting is not Standard.
inline std::wstring Filter(Method effective, bool haveTool, const std::wstring& toolDirQuoted, bool fastGpu) {
  if (effective == Method::Lanczos || !haveTool) return L"--filter lanczos";
  return L"--filter auto --tool " + toolDirQuoted + L" --tool-gpu " + (fastGpu ? L"fast" : L"auto");
}
inline std::wstring MethodArgs(Method effective, const std::wstring& modelsDirQuoted) {
  switch (effective) {
    case Method::Balanced: return L" --method balanced --models-dir " + modelsDirQuoted;
    case Method::Nomos: return L" --method nomos --models-dir " + modelsDirQuoted;
    case Method::Lanczos: return L" --method lanczos";
    default: return std::wstring();
  }
}
inline const wchar_t* kRetryModelChange = L" --retry-model-change";

// ---- textures made before the upscaler was there ----
// The HD Textures page offers, outside Advanced, to redo them: only for a From Your Disc / Both pack at the chosen scale (another
// scale makes everything again anyway), when the next run would use the tool and `builtinMade` (hd_quality.h: Summary::builtinOnly)
// says some textures were made without it. It only offers: the run starts on the player's press.
struct RetryState {
  bool generated = false, realTime = false, original = false, scaleChanged = false, haveTool = false, usesTool = false;
  std::uint32_t builtinMade = 0;
};
inline bool OfferRetry(const RetryState& s) {
  return s.generated && !s.realTime && !s.original && !s.scaleChanged && s.haveTool && s.usesTool && s.builtinMade > 0;
}

// ---- time estimate (spec: x4plus and Nomos8kSC are both RRDBNet, so the tool throughput is the existing one; Balanced sends about
// 85 % of the pixels to the tool by the 60/25/15 prior; Fast is the CPU filter alone) ----
inline double ToolShare(Method m) {
  switch (m) {
    case Method::Balanced: return 0.85;
    case Method::Lanczos: return 0.0;
    default: return 1.0;
  }
}
inline constexpr double kCpuMpxPerSecPerThread = 3.0;
// `toolSeconds`: the existing estimate for the whole pending work through the tool; `outMpx`: its output megapixels.
inline double Seconds(Method m, double toolSeconds, double outMpx, unsigned threads) {
  if (m == Method::Lanczos) return outMpx / (kCpuMpxPerSecPerThread * static_cast<double>(threads ? threads : 1));
  return toolSeconds * ToolShare(m);
}

}  // namespace hdup
