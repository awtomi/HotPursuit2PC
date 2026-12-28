// Upscaler manager (ADR 0037 section B): the closed registry of upscalers the launcher knows, the upscale target modes, the effective
// (UI, World) pair, the migration from the old single `hd_upscaler` key, the generation cache identity of a pair and the install-state
// classification. Pure (no UI, no I/O, no i18n): everything is unit-tested without disk or network.
// No download URL or archive hash is invented: an entry with an empty url / zipSha256 can only be imported (see Downloadable).
#pragma once
#include <cstdint>
#include <cstdio>
#include <span>
#include <string>
#include <string_view>

#include "upscale_models.h"

namespace upscalers {

// ---- ids (also the hp2-texup --ui-upscaler / --world-upscaler words, native/src/upscale_method.h) ----
inline constexpr const char* kBuiltin = "builtin";
inline constexpr const char* kX4plus = "realesrgan-x4plus";
inline constexpr const char* kNomos = "nomos8ksc";
inline constexpr const char* kAuto = "auto";  // virtual: the ADR 0036 classifier routes per texture (needs both tools)

struct Upscaler {
  const char* id;
  const char* display;
  const char* version;      // part of the cache identity: a new version regenerates what it made
  const char* specialty;    // "ui" | "world" | "general" | "soft"
  const char* license;
  const char* runtime;      // id of the upscaler whose tool runs it ("" = itself / none)
  const char* url;          // https download of the zip; "" = import only
  const char* zipSha256;    // lower-case hex of that zip; "" = not pinned
  std::span<const hp2models::FileSpec> files;  // pinned files of a model-only entry (empty: a tool, judged by hp2esrgan::ValidateInstall)
  bool builtin;
  const char* releasesUrl = "";  // official GitHub Releases page (https://github.com/<owner>/<repo>/releases); "" = none (no button)
};

// The pinned Nomos pair (the same table entry the model import allowlists).
inline constexpr hp2models::FileSpec kNomosFiles[] = {hp2models::kKnownModels[0].param, hp2models::kKnownModels[0].bin};

// x4plus: the official release v0.2.5.0 of xinntao/Real-ESRGAN (the tool with its models; the ncnn-vulkan repository's own zips have no models).
// The SHA-256 and size (45474481 bytes) were taken on 2026-12-28 from a copy of that file already on the development PC.
// Nomos8kSC: the pinned files are a local ncnn conversion, so there is no official GitHub release of that exact pair: no releases page.
inline constexpr Upscaler kRegistry[] = {
    {kBuiltin, "Built-in filter", "1", "soft", "built in", "", "", "", {}, true},
    {kX4plus, "Real-ESRGAN x4plus", "0.2.5.0", "general", "BSD-3-Clause", "",
     "https://github.com/xinntao/Real-ESRGAN/releases/download/v0.2.5.0/realesrgan-ncnn-vulkan-20220424-windows.zip",
     "abc02804e17982a3be33675e4d471e91ea374e65b70167abc09e31acb412802d", {}, false, "https://github.com/xinntao/Real-ESRGAN/releases"},
    {kNomos, "Nomos8kSC 4x", "1", "world", "CC BY 4.0 (Helaman)", kX4plus, "", "", kNomosFiles, false},
    {kAuto, "Automatic (by texture)", "1", "general", "", kX4plus, "", "", {}, false},
};
inline constexpr int kCount = static_cast<int>(sizeof kRegistry / sizeof kRegistry[0]);

inline int IndexOf(std::string_view id) {
  for (int i = 0; i < kCount; ++i)
    if (id == kRegistry[i].id) return i;
  return -1;
}
inline const Upscaler* Find(std::string_view id, std::span<const Upscaler> table = kRegistry) {
  for (const Upscaler& u : table)
    if (id == u.id) return &u;
  return nullptr;
}
inline bool IsKnownId(std::string_view id) { return IndexOf(id) >= 0; }
// Download is offered only when both the https url and the zip hash are pinned.
inline bool Downloadable(const Upscaler& u) {
  return !u.builtin && u.url && u.zipSha256 && std::string_view(u.url).rfind("https://", 0) == 0 && std::string_view(u.zipSha256).size() == 64;
}

// ---- targets ----
enum class Target { Off, All, UiOnly, WorldOnly, Custom };
inline constexpr int kTargetCount = 5;
inline const char* TargetKey(Target t) {
  switch (t) {
    case Target::Off: return "off";
    case Target::UiOnly: return "ui";
    case Target::WorldOnly: return "world";
    case Target::Custom: return "custom";
    default: return "all";
  }
}
inline bool TryParseTarget(std::string_view s, Target& out) {
  for (int i = 0; i < kTargetCount; ++i)
    if (s == TargetKey(static_cast<Target>(i))) {
      out = static_cast<Target>(i);
      return true;
    }
  return false;
}
inline Target TargetFromIndex(int i) { return i >= 0 && i < kTargetCount ? static_cast<Target>(i) : Target::All; }
// Progressive disclosure: which dropdowns a target shows.
inline bool ShowsAll(Target t) { return t == Target::All; }
inline bool ShowsUi(Target t) { return t == Target::UiOnly || t == Target::Custom; }
inline bool ShowsWorld(Target t) { return t == Target::WorldOnly || t == Target::Custom; }

struct Pair {
  std::string ui = kX4plus, world = kX4plus;
  bool operator==(const Pair& o) const { return ui == o.ui && world == o.world; }
};
// The effective pair of a configuration (ADR 0037 B2): all -> (all, all), ui -> (ui, builtin), world -> (builtin, world), custom ->
// (ui, world), off -> (builtin, builtin). Unknown ids fall back to x4plus.
inline std::string Known(std::string_view id) { return IsKnownId(id) ? std::string(id) : std::string(kX4plus); }
inline Pair EffectivePair(Target t, std::string_view all, std::string_view ui, std::string_view world) {
  switch (t) {
    case Target::Off: return {kBuiltin, kBuiltin};
    case Target::UiOnly: return {Known(ui), kBuiltin};
    case Target::WorldOnly: return {kBuiltin, Known(world)};
    case Target::Custom: return {Known(ui), Known(world)};
    default: return {Known(all), Known(all)};
  }
}

// What an upscaler needs to run now: the Real-ESRGAN tool (every AI upscaler) and, for nomos8ksc / auto, the Nomos model.
// A slot that cannot run is demoted exactly like hdup::Effective did: no tool -> builtin; Nomos / auto without the model -> x4plus.
inline std::string DemoteSlot(std::string_view id, bool haveTool, bool nomosUsable) {
  if (id == kBuiltin) return kBuiltin;
  if (!haveTool) return kBuiltin;
  if ((id == kNomos || id == kAuto) && !nomosUsable) return kX4plus;
  return Known(id);
}
inline Pair Demote(const Pair& p, bool haveTool, bool nomosUsable) { return {DemoteSlot(p.ui, haveTool, nomosUsable), DemoteSlot(p.world, haveTool, nomosUsable)}; }
// Does the pair run any model on the tool? (false: hp2-texup gets --filter lanczos)
inline bool UsesTool(const Pair& p) { return p.ui != kBuiltin || p.world != kBuiltin; }

// ---- migration from [textures] hd_upscaler (read only when upscale_target is absent; the old key is never deleted) ----
struct Setting {
  Target target = Target::All;
  std::string all = kX4plus, ui = kX4plus, world = kX4plus;
};
inline Setting Migrate(std::string_view oldMethod) {
  Setting c;
  if (oldMethod == "nomos") c.all = kNomos;
  else if (oldMethod == "lanczos") c.target = Target::Off;
  else if (oldMethod == "balanced") {
    c.target = Target::Custom;
    c.ui = kX4plus;
    c.world = kAuto;
  }
  return c;  // "standard", "", unknown words: all / x4plus
}
// The hd_upscaler word SaveConfig keeps writing for one release (nearest equivalent; custom / ui / world -> balanced when world = auto).
inline const char* LegacyKey(const Setting& c) {
  switch (c.target) {
    case Target::Off: return "lanczos";
    case Target::All: return c.all == kNomos ? "nomos" : c.all == kAuto ? "balanced" : "standard";
    default: return c.target != Target::UiOnly && c.world == kAuto ? "balanced" : "standard";
  }
}

// ---- cache identity ----
// Per-slot token: "builtin", "realesrgan-x4plus@0.2.5.0", "nomos8ksc@1:<sha256 of the model .bin>", "auto@1:<...>".
inline std::string SlotToken(std::string_view id) {
  const Upscaler* u = Find(id);
  if (!u || u->builtin) return std::string(kBuiltin);
  std::string t = std::string(u->id) + "@" + u->version;
  if (id == kNomos || id == kAuto) {
    const hp2models::Known& k = hp2models::kKnownModels[0];
    t += std::string(":") + (k.bin.sha256 ? k.bin.sha256 : "");
  }
  return t;
}
inline std::string ModelsField() {
  const hp2models::Known& k = hp2models::kKnownModels[0];
  return std::string(k.id) + ":" + (k.bin.sha256 ? k.bin.sha256 : "");
}
// The identity of a pair; "" for (x4plus, x4plus) (an old folder is Standard, ADR 0036). The four ADR 0036 methods keep their old words
// so existing folders are not regenerated: lanczos, nomos;<model>, balanced;<model>.
inline std::string CanonPair(const Pair& p) {
  if (p.ui == kX4plus && p.world == kX4plus) return std::string();
  if (p.ui == kBuiltin && p.world == kBuiltin) return "lanczos";
  if (p.ui == kNomos && p.world == kNomos) return "nomos;" + ModelsField();
  if (p.ui == kX4plus && p.world == kAuto) return "balanced;" + ModelsField();
  return "pair;ui=" + SlotToken(p.ui) + ";world=" + SlotToken(p.world);
}
inline std::uint64_t Fnv1a64(std::string_view s) {
  std::uint64_t h = 1469598103934665603ull;
  for (const unsigned char c : s) h = (h ^ c) * 1099511628211ull;
  return h;
}
// The same value as texcache::ProfileHash (native/src/tex_cache.h): 0 for Standard.
inline std::uint64_t ProfileHash(std::string_view canon) {
  if (canon.empty()) return 0;
  const std::uint64_t h = Fnv1a64(canon);
  return h ? h : 1;
}
inline std::string HexU64(std::uint64_t v) {
  char b[24];
  std::snprintf(b, sizeof b, "%016llx", static_cast<unsigned long long>(v));
  return b;
}
// hp2-texup --prebuild --profile argument "<hex>:<ui index>:<world index>"; "" for Standard.
inline std::string ProfileArg(const Pair& p) {
  const std::string canon = CanonPair(p);
  if (canon.empty()) return std::string();
  return HexU64(ProfileHash(canon)) + ":" + std::to_string(IndexOf(p.ui)) + ":" + std::to_string(IndexOf(p.world));
}
// The extra generated.ini lines of a finished run ("" for Standard: the file stays as it always was). The legacy words (`upscaler=`,
// `models=`) stay for the four ADR 0036 methods so an older launcher still reads them.
inline std::string IniLines(Target t, const Pair& eff) {
  const std::string canon = CanonPair(eff);
  if (canon.empty()) return std::string();
  std::string s;
  if (canon == "lanczos") s += "upscaler=lanczos\n";
  else if (canon.rfind("nomos;", 0) == 0) s += "upscaler=nomos\nmodels=" + ModelsField() + "\n";
  else if (canon.rfind("balanced;", 0) == 0) s += "upscaler=balanced\nmodels=" + ModelsField() + "\n";
  s += std::string("upscale_target=") + TargetKey(t) + "\n";
  s += "upscaler.ui=" + SlotToken(eff.ui) + "\n";
  s += "upscaler.world=" + SlotToken(eff.world) + "\n";
  s += "profile=" + HexU64(ProfileHash(canon)) + "\n";
  return s;
}
// What a generated.ini recorded, as slot tokens: the new `upscaler.ui` / `upscaler.world` lines when present, else the legacy words (an
// old file without any key is Standard).
struct Recorded {
  std::string ui, world;
};
inline Recorded RecordedTokens(std::string_view upscaler, std::string_view uiLine, std::string_view worldLine) {
  Pair p;
  if (upscaler == "lanczos") p = {kBuiltin, kBuiltin};
  else if (upscaler == "nomos") p = {kNomos, kNomos};
  else if (upscaler == "balanced") p = {kX4plus, kAuto};
  Recorded r{SlotToken(p.ui), SlotToken(p.world)};
  if (!uiLine.empty()) r.ui = std::string(uiLine);
  if (!worldLine.empty()) r.world = std::string(worldLine);
  return r;
}
// Bit 0: the UI slot changed, bit 1: the World slot changed (what hp2-texup has to redo; 0 = nothing).
inline unsigned ChangedMask(const Pair& effective, const Recorded& rec) {
  return (SlotToken(effective.ui) != rec.ui ? 1u : 0u) | (SlotToken(effective.world) != rec.world ? 2u : 0u);
}
// The hp2-texup arguments of a pair, after the filter ones. Standard adds nothing (the exact arguments of before).
// `modelsDirQuoted` is the folder that holds the Nomos pair.
inline std::wstring PairArgs(const Pair& p, const std::wstring& modelsDirQuoted) {
  auto w = [](const std::string& s) { return std::wstring(s.begin(), s.end()); };
  if (p.ui == kX4plus && p.world == kX4plus) return std::wstring();
  if (!UsesTool(p)) return std::wstring();  // (--filter lanczos: nothing to route)
  return L" --ui-upscaler " + w(p.ui) + L" --world-upscaler " + w(p.world) + L" --models-dir " + modelsDirQuoted;
}

// ---- time estimate: the share of the pixels the tool works on (UI textures are small: about 15 % of the output pixels) ----
inline double SlotShare(std::string_view id) { return id == kBuiltin ? 0.0 : id == kAuto ? 0.85 : 1.0; }
inline double ToolShare(const Pair& p) { return 0.15 * SlotShare(p.ui) + 0.85 * SlotShare(p.world); }

// ---- install state ----
enum class InstallState { Builtin, NotInstalled, Installed, Outdated, Damaged, Legacy, MissingRuntime };
struct StateInput {
  bool anyFile = false;     // something of the install is in <data>\tools\<id>
  bool filesOk = false;     // every pinned file present with the pinned size (a tool: ValidateInstall)
  bool iniPresent = false;  // install.ini
  std::string iniVersion;
  bool legacyOk = false;    // found in a legacy location (<launcher>\tools\realesrgan, the chosen folder, <data>\upscale-models)
  bool runtimeOk = true;    // the runtime upscaler is usable (only judged when the entry has a runtime)
};
inline bool Usable(InstallState s) { return s == InstallState::Builtin || s == InstallState::Installed || s == InstallState::Outdated || s == InstallState::Legacy; }
// The English chip text of a state (the launcher translates it). MissingRuntime: the upscaler's own files exist but the runtime (Real-ESRGAN) does not.
inline const wchar_t* StateChipText(InstallState s) {
  switch (s) {
    case InstallState::Builtin: return L"Built-in";
    case InstallState::Installed: case InstallState::Legacy: return L"Installed";
    case InstallState::Outdated: return L"New version";
    case InstallState::Damaged: return L"Damaged";
    case InstallState::MissingRuntime: return L"Needs Real-ESRGAN";
    default: return L"Not installed";
  }
}
inline InstallState ClassifyState(const Upscaler& u, const StateInput& in) {
  if (u.builtin) return InstallState::Builtin;
  InstallState s;
  if (in.iniPresent && in.filesOk) s = in.iniVersion == u.version ? InstallState::Installed : InstallState::Outdated;
  else if (in.legacyOk) s = InstallState::Legacy;
  else if (in.iniPresent || (in.anyFile && !in.filesOk)) s = InstallState::Damaged;
  else s = InstallState::NotInstalled;
  if (Usable(s) && u.runtime && *u.runtime && !in.runtimeOk) return InstallState::MissingRuntime;
  return s;
}

}  // namespace upscalers
