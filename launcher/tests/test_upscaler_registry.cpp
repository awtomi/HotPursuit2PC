// Upscaler registry (ADR 0037 B): targets, effective pair (target routing), migration of the old single key, cache identity isolation
// (existing caches are not rebuilt), changed-slot mask, hp2-texup arguments, install-state classification, registry invariants.
#include <string>

#include "hd_upscaler.h"
#include "minitest.h"
#include "tex_cache.h"
#include "upscale_models.h"
#include "upscaler_registry.h"

using namespace upscalers;

namespace {
const Upscaler& X4() { return *Find(kX4plus); }
const Upscaler& Nomos() { return *Find(kNomos); }
}  // namespace

TEST(targets_parse_round_trip_and_unknown_is_rejected) {
  for (int i = 0; i < kTargetCount; ++i) {
    Target t = Target::All;
    CHECK(TryParseTarget(TargetKey(static_cast<Target>(i)), t));
    CHECK_EQ(static_cast<int>(t), i);
  }
  Target t = Target::Custom;
  CHECK(!TryParseTarget("bogus", t));
  CHECK(!TryParseTarget("", t));
  CHECK(TargetFromIndex(-1) == Target::All && TargetFromIndex(99) == Target::All);
}

TEST(target_routing_gives_the_effective_pair_of_adr_0037) {
  const Pair all = EffectivePair(Target::All, kNomos, kX4plus, kAuto);
  CHECK(all.ui == kNomos && all.world == kNomos);
  const Pair ui = EffectivePair(Target::UiOnly, kNomos, kX4plus, kAuto);
  CHECK(ui.ui == kX4plus && ui.world == kBuiltin);  // World stays on the built-in filter
  const Pair world = EffectivePair(Target::WorldOnly, kNomos, kX4plus, kAuto);
  CHECK(world.ui == kBuiltin && world.world == kAuto);
  const Pair custom = EffectivePair(Target::Custom, kNomos, kBuiltin, kAuto);
  CHECK(custom.ui == kBuiltin && custom.world == kAuto);
  const Pair off = EffectivePair(Target::Off, kNomos, kX4plus, kAuto);
  CHECK(off.ui == kBuiltin && off.world == kBuiltin);
  const Pair bogus = EffectivePair(Target::Custom, "x", "y", "z");  // unknown ids are the default upscaler
  CHECK(bogus.ui == kX4plus && bogus.world == kX4plus);
}

TEST(progressive_disclosure_shows_only_the_relevant_dropdowns) {
  CHECK(!ShowsAll(Target::Off) && !ShowsUi(Target::Off) && !ShowsWorld(Target::Off));
  CHECK(ShowsAll(Target::All) && !ShowsUi(Target::All) && !ShowsWorld(Target::All));
  CHECK(!ShowsAll(Target::UiOnly) && ShowsUi(Target::UiOnly) && !ShowsWorld(Target::UiOnly));
  CHECK(!ShowsAll(Target::WorldOnly) && !ShowsUi(Target::WorldOnly) && ShowsWorld(Target::WorldOnly));
  CHECK(!ShowsAll(Target::Custom) && ShowsUi(Target::Custom) && ShowsWorld(Target::Custom));
}

TEST(a_slot_that_cannot_run_is_demoted_like_the_adr_0036_effective_method) {
  CHECK(DemoteSlot(kX4plus, false, false) == kBuiltin);     // no tool: built in
  CHECK(DemoteSlot(kNomos, true, false) == kX4plus);        // no model: the default upscaler
  CHECK(DemoteSlot(kAuto, true, false) == kX4plus);
  CHECK(DemoteSlot(kAuto, true, true) == kAuto);
  CHECK(DemoteSlot(kNomos, false, true) == kBuiltin);
  CHECK(DemoteSlot(kBuiltin, true, true) == kBuiltin);
  const Pair p = Demote({kNomos, kAuto}, true, false);
  CHECK(p.ui == kX4plus && p.world == kX4plus);
  CHECK(!UsesTool({kBuiltin, kBuiltin}) && UsesTool({kBuiltin, kX4plus}) && UsesTool({kX4plus, kBuiltin}));
}

TEST(migration_of_the_old_single_method_key) {
  const Setting a = Migrate("standard");
  CHECK(a.target == Target::All && a.all == kX4plus);
  const Setting n = Migrate("nomos");
  CHECK(n.target == Target::All && n.all == kNomos);
  const Setting l = Migrate("lanczos");
  CHECK(l.target == Target::Off);
  const Setting b = Migrate("balanced");
  CHECK(b.target == Target::Custom && b.ui == kX4plus && b.world == kAuto);
  const Setting u = Migrate("something-else");
  CHECK(u.target == Target::All && u.all == kX4plus && u.ui == kX4plus && u.world == kX4plus);
  CHECK(Migrate("").target == Target::All);
  // the migrated setting reproduces the old effective methods exactly
  CHECK(CanonPair(EffectivePair(a.target, a.all, a.ui, a.world)) == hdup::CacheKey(hdup::Method::Standard));
  CHECK(CanonPair(EffectivePair(n.target, n.all, n.ui, n.world)) == hdup::CacheKey(hdup::Method::Nomos));
  CHECK(CanonPair(EffectivePair(l.target, l.all, l.ui, l.world)) == hdup::CacheKey(hdup::Method::Lanczos));
  CHECK(CanonPair(EffectivePair(b.target, b.all, b.ui, b.world)) == hdup::CacheKey(hdup::Method::Balanced));
}

TEST(legacy_key_written_for_one_release_is_the_nearest_equivalent) {
  Setting s;
  s.target = Target::Off;
  CHECK(std::string(LegacyKey(s)) == "lanczos");
  s.target = Target::All;
  CHECK(std::string(LegacyKey(s)) == "standard");
  s.all = kNomos;
  CHECK(std::string(LegacyKey(s)) == "nomos");
  s.all = kAuto;
  CHECK(std::string(LegacyKey(s)) == "balanced");
  s.target = Target::Custom;
  s.world = kAuto;
  CHECK(std::string(LegacyKey(s)) == "balanced");
  s.world = kNomos;
  CHECK(std::string(LegacyKey(s)) == "standard");
  s.target = Target::UiOnly;
  s.world = kAuto;
  CHECK(std::string(LegacyKey(s)) == "standard");  // (the World slot is not used)
  s.target = Target::WorldOnly;
  CHECK(std::string(LegacyKey(s)) == "balanced");
}

TEST(cache_identity_of_the_standard_pair_is_empty_and_legacy_methods_keep_their_words) {
  CHECK(CanonPair({kX4plus, kX4plus}).empty());
  CHECK(IniLines(Target::All, {kX4plus, kX4plus}).empty());  // an old folder stays bit-identical
  CHECK(ProfileHash("") == 0);
  CHECK(ProfileArg({kX4plus, kX4plus}).empty());
  // the four ADR 0036 words are the old cache keys: folders made by them are not regenerated
  CHECK(CanonPair({kBuiltin, kBuiltin}) == hdup::CacheKey(hdup::Method::Lanczos));
  CHECK(CanonPair({kNomos, kNomos}) == hdup::CacheKey(hdup::Method::Nomos));
  CHECK(CanonPair({kX4plus, kAuto}) == hdup::CacheKey(hdup::Method::Balanced));
  const Recorded oldNomos = RecordedTokens("nomos", "", "");
  CHECK_EQ(ChangedMask({kNomos, kNomos}, oldNomos), 0u);
  const Recorded oldStd = RecordedTokens("", "", "");
  CHECK_EQ(ChangedMask({kX4plus, kX4plus}, oldStd), 0u);
  const Recorded oldBalanced = RecordedTokens("balanced", "", "");
  CHECK_EQ(ChangedMask({kX4plus, kAuto}, oldBalanced), 0u);
  const Recorded oldLanczos = RecordedTokens("lanczos", "", "");
  CHECK_EQ(ChangedMask({kBuiltin, kBuiltin}, oldLanczos), 0u);
}

TEST(cache_key_isolates_the_target_category_and_upscaler) {
  const Pair uiOnly{kX4plus, kBuiltin}, worldOnly{kBuiltin, kX4plus}, nomosWorld{kX4plus, kNomos};
  const std::string a = CanonPair(uiOnly), b = CanonPair(worldOnly), c = CanonPair(nomosWorld);
  CHECK(!a.empty() && !b.empty() && !c.empty());
  CHECK(a != b && a != c && b != c);  // the same upscaler on the other category is another cache identity
  CHECK(ProfileHash(a) != ProfileHash(b) && ProfileHash(a) != 0 && ProfileHash(b) != 0);
  CHECK(a.find(std::string(kX4plus) + "@" + X4().version) != std::string::npos);  // carries the id and the version
  // a new version of one upscaler changes the identity only through its token
  CHECK(SlotToken(kNomos).find(Nomos().version) != std::string::npos);
  CHECK(SlotToken(kNomos).find(hp2models::kKnownModels[0].bin.sha256) != std::string::npos);  // + the model's .bin hash
  CHECK(SlotToken(kBuiltin) == "builtin");
  // changed slots: only the UI slot, only the World slot, both
  const Recorded rec = RecordedTokens("", SlotToken(kX4plus), SlotToken(kBuiltin));
  CHECK_EQ(ChangedMask(uiOnly, rec), 0u);
  CHECK_EQ(ChangedMask({kBuiltin, kBuiltin}, rec), 1u);   // only the UI slot differs
  CHECK_EQ(ChangedMask({kX4plus, kX4plus}, rec), 2u);     // only the World slot differs
  CHECK_EQ(ChangedMask({kNomos, kNomos}, rec), 3u);       // both
  // hp2-texup's profile hash is the same function as the cache header's
  CHECK(ProfileHash(a) == texcache::ProfileHash(a));
  CHECK(ProfileHash(c) == texcache::ProfileHash(c));
  CHECK(texcache::ProfileHash("") == 0);
}

TEST(generated_ini_lines_record_target_tokens_and_profile) {
  const std::string lines = IniLines(Target::UiOnly, {kX4plus, kBuiltin});
  CHECK(lines.find("upscale_target=ui\n") != std::string::npos);
  CHECK(lines.find("upscaler.ui=" + SlotToken(kX4plus) + "\n") != std::string::npos);
  CHECK(lines.find("upscaler.world=builtin\n") != std::string::npos);
  CHECK(lines.find("profile=" + HexU64(ProfileHash(CanonPair({kX4plus, kBuiltin}))) + "\n") != std::string::npos);
  const std::string legacy = IniLines(Target::Custom, {kX4plus, kAuto});  // balanced keeps the old words for an older launcher
  CHECK(legacy.find("upscaler=balanced\nmodels=" + ModelsField() + "\n") != std::string::npos);
  CHECK(IniLines(Target::Off, {kBuiltin, kBuiltin}).find("upscaler=lanczos\n") == 0);
  // the profile argument of --prebuild: <hex>:<ui index>:<world index>
  const std::string arg = ProfileArg({kX4plus, kNomos});
  CHECK(arg == HexU64(ProfileHash(CanonPair({kX4plus, kNomos}))) + ":" + std::to_string(IndexOf(kX4plus)) + ":" + std::to_string(IndexOf(kNomos)));
}

TEST(texup_arguments_of_a_pair) {
  const std::wstring dir = L"\"D:\\m\"";
  CHECK(PairArgs({kX4plus, kX4plus}, dir).empty());      // Standard: the exact arguments of before
  CHECK(PairArgs({kBuiltin, kBuiltin}, dir).empty());    // (--filter lanczos)
  CHECK(PairArgs({kX4plus, kBuiltin}, dir) == L" --ui-upscaler realesrgan-x4plus --world-upscaler builtin --models-dir \"D:\\m\"");
  CHECK(PairArgs({kBuiltin, kAuto}, dir) == L" --ui-upscaler builtin --world-upscaler auto --models-dir \"D:\\m\"");
}

TEST(tool_share_orders_the_time_estimate) {
  CHECK(ToolShare({kBuiltin, kBuiltin}) == 0.0);
  CHECK(ToolShare({kX4plus, kX4plus}) == 1.0);
  CHECK(ToolShare({kBuiltin, kX4plus}) > ToolShare({kX4plus, kBuiltin}));  // the World is most of the pixels
  CHECK(ToolShare({kX4plus, kAuto}) < ToolShare({kX4plus, kX4plus}));
}

TEST(registry_invariants_no_invented_download) {
  CHECK_EQ(kCount, 4);
  for (const Upscaler& u : kRegistry) {
    CHECK(IsKnownId(u.id));
    if (std::string_view(u.url).size()) CHECK(std::string_view(u.zipSha256).size() == 64);  // never a url without its zip hash
    CHECK(!u.builtin || !Downloadable(u));
  }
  // only the tool is pinned (the official Real-ESRGAN release); the others are import-only
  for (const Upscaler& u : kRegistry) CHECK_EQ(Downloadable(u), std::string_view(u.id) == kX4plus);
  CHECK(std::string(Find(kX4plus)->url) == "https://github.com/xinntao/Real-ESRGAN/releases/download/v0.2.5.0/realesrgan-ncnn-vulkan-20220424-windows.zip");
  CHECK(std::string(Find(kX4plus)->zipSha256) == "abc02804e17982a3be33675e4d471e91ea374e65b70167abc09e31acb412802d");
  CHECK(Find(kBuiltin)->builtin && !Find(kX4plus)->builtin);
  CHECK(Find("nope") == nullptr && IndexOf("nope") == -1);
  // the nomos entry is exactly the allowlisted pair, its runtime the default upscaler
  const hp2models::Known& k = hp2models::kKnownModels[0];
  CHECK_EQ(Nomos().files.size(), 2u);
  CHECK(std::string(Nomos().files[0].name) == k.param.name && Nomos().files[0].size == k.param.size && std::string(Nomos().files[0].sha256) == k.param.sha256);
  CHECK(std::string(Nomos().files[1].name) == k.bin.name && Nomos().files[1].size == k.bin.size && std::string(Nomos().files[1].sha256) == k.bin.sha256);
  CHECK(std::string(Nomos().runtime) == kX4plus);
  CHECK(std::string(Nomos().specialty) == "world");
  // a downloadable entry needs https and a 64-digit hash
  const std::string h64(64, 'b');
  const Upscaler http{"t", "T", "1", "ui", "x", "", "http://example/x.zip", h64.c_str(), {}, false};
  CHECK(!Downloadable(http));
  const Upscaler https{"t", "T", "1", "ui", "x", "", "https://example/x.zip", h64.c_str(), {}, false};
  CHECK(Downloadable(https));
  const Upscaler nohash{"t", "T", "1", "ui", "x", "", "https://example/x.zip", "", {}, false};
  CHECK(!Downloadable(nohash));
}

TEST(install_state_classification_table) {
  StateInput in;
  CHECK(ClassifyState(*Find(kBuiltin), in) == InstallState::Builtin);
  CHECK(ClassifyState(X4(), in) == InstallState::NotInstalled);  // nothing anywhere
  in.anyFile = true;  // files without install.ini and not complete: damaged
  CHECK(ClassifyState(X4(), in) == InstallState::Damaged);
  in = {};
  in.filesOk = true;  // complete files but install.ini missing = a swap that did not finish = not installed
  CHECK(ClassifyState(X4(), in) == InstallState::NotInstalled);
  in.iniPresent = true;
  in.iniVersion = X4().version;
  CHECK(ClassifyState(X4(), in) == InstallState::Installed);
  in.iniVersion = "0.1";  // an older version than the registry
  CHECK(ClassifyState(X4(), in) == InstallState::Outdated);
  in.filesOk = false;  // install.ini but a pinned file is missing / has the wrong size
  CHECK(ClassifyState(X4(), in) == InstallState::Damaged);
  in.legacyOk = true;  // the legacy location still works: it wins over a damaged new one
  CHECK(ClassifyState(X4(), in) == InstallState::Legacy);
  in = {};
  in.legacyOk = true;
  CHECK(ClassifyState(X4(), in) == InstallState::Legacy);
  // the Nomos model needs the tool
  in = {};
  in.filesOk = in.iniPresent = true;
  in.iniVersion = Nomos().version;
  in.runtimeOk = false;
  CHECK(ClassifyState(Nomos(), in) == InstallState::MissingRuntime);
  in.runtimeOk = true;
  CHECK(ClassifyState(Nomos(), in) == InstallState::Installed);
  in = {};
  in.runtimeOk = false;  // not installed at all stays "not installed"
  CHECK(ClassifyState(Nomos(), in) == InstallState::NotInstalled);
  CHECK(Usable(InstallState::Installed) && Usable(InstallState::Legacy) && Usable(InstallState::Outdated) && Usable(InstallState::Builtin));
  CHECK(!Usable(InstallState::NotInstalled) && !Usable(InstallState::Damaged) && !Usable(InstallState::MissingRuntime));
}

TEST(state_chip_missing_runtime_is_not_not_installed) {
  using std::wstring_view;
  CHECK(wstring_view(StateChipText(InstallState::MissingRuntime)) == L"Needs Real-ESRGAN");
  CHECK(wstring_view(StateChipText(InstallState::NotInstalled)) == L"Not installed");
  CHECK(wstring_view(StateChipText(InstallState::Installed)) == L"Installed");
  CHECK(wstring_view(StateChipText(InstallState::Damaged)) == L"Damaged");
}

MINITEST_MAIN()
