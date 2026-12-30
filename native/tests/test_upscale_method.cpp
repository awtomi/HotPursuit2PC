// --method / --models-dir argument parsing, model resolution, grouping per model, model lookup order, --retry-model-change (CPU only, no GPU).
#include "minitest.h"
#include "upscale_method.h"

#include <set>
#include <string>
#include <vector>

using texup::Method;
using texup::Model;

TEST(car_skin_sizes_never_go_to_the_model) {
  CHECK(texup::IsCarSkin(512, 320) && texup::IsCarSkin(120, 80) && texup::IsCarSkin(128, 80));
  CHECK(!texup::IsCarSkin(512, 512) && !texup::IsCarSkin(128, 128) && !texup::IsCarSkin(320, 512));
}

TEST(detail_kept_tells_a_smoothed_result_from_a_faithful_one) {
  const std::uint32_t w = 32, h = 32, k = 4;
  std::vector<std::uint32_t> orig(w * h), same(w * h * k * k), smooth(w * h * k * k, 0xFF808080u);
  for (std::uint32_t y = 0; y < h; ++y)
    for (std::uint32_t x = 0; x < w; ++x) orig[y * w + x] = (x + y) % 2 ? 0xFFA0A0A0u : 0xFF606060u;  // grain
  for (std::uint32_t y = 0; y < h * k; ++y)
    for (std::uint32_t x = 0; x < w * k; ++x) same[y * w * k + x] = orig[(y / k) * w + x / k];
  CHECK(texup::DetailKept(orig, w, h, same, k) > 0.99);
  CHECK(!texup::LosesDetail(texup::DetailKept(orig, w, h, same, k)));
  CHECK(texup::DetailKept(orig, w, h, smooth, k) < 0.01);
  CHECK(texup::LosesDetail(texup::DetailKept(orig, w, h, smooth, k)));
  // nothing to judge by: a flat original, a transparent one, a result of the wrong size
  const std::vector<std::uint32_t> flat(w * h, 0xFF808080u), clear(w * h, 0x00808080u);
  CHECK(texup::DetailKept(flat, w, h, smooth, k) < 0);
  CHECK(texup::DetailKept(clear, w, h, smooth, k) < 0);
  CHECK(texup::DetailKept(orig, w, h, flat, k) < 0);
  CHECK(!texup::LosesDetail(-1.0));
  CHECK(texup::LosesDetail(0.49) && !texup::LosesDetail(0.5));
  // the record of a kept Lanczos result is not made again by --retry-model-change
  CHECK(!texup::ModelChanged("detail", "ok", Model::Std));
  CHECK(!texup::ModelChanged("skin", "ok", Model::Std));
}

TEST(parse_method_words) {
  Method m = Method::Balanced;
  CHECK(texup::ParseMethod(L"standard", m) && m == Method::Standard);
  CHECK(texup::ParseMethod(L"balanced", m) && m == Method::Balanced);
  CHECK(texup::ParseMethod(L"nomos", m) && m == Method::Nomos);
  CHECK(texup::ParseMethod(L"lanczos", m) && m == Method::Lanczos);
  m = Method::Nomos;
  CHECK(!texup::ParseMethod(L"Balanced", m) && m == Method::Nomos);  // unknown words leave the value alone
  CHECK(!texup::ParseMethod(L"", m));
}

TEST(consume_args) {
  texup::MethodOptions o;
  std::wstring err;
  const std::wstring v = L"nomos", dir = L"D:\\data\\upscale-models", empty;
  CHECK_EQ(texup::ConsumeMethodArg(L"--method", &v, o, err), 2);
  CHECK(o.method == Method::Nomos);
  CHECK_EQ(texup::ConsumeMethodArg(L"--models-dir", &dir, o, err), 2);
  CHECK(o.modelsDir == std::filesystem::path(dir));
  CHECK_EQ(texup::ConsumeMethodArg(L"--retry-model-change", nullptr, o, err), 1);
  CHECK(o.retryModelChange);
  CHECK_EQ(texup::ConsumeMethodArg(L"--scale", &v, o, err), 0);  // not ours: left to the caller
  CHECK_EQ(texup::ConsumeMethodArg(L"--force", nullptr, o, err), 0);

  // invalid values: -1 and a message; the option stays as it was
  const std::wstring bad = L"fast";
  CHECK_EQ(texup::ConsumeMethodArg(L"--method", &bad, o, err), -1);
  CHECK(!err.empty() && o.method == Method::Nomos);
  CHECK_EQ(texup::ConsumeMethodArg(L"--method", nullptr, o, err), -1);
  CHECK_EQ(texup::ConsumeMethodArg(L"--models-dir", nullptr, o, err), -1);
  CHECK_EQ(texup::ConsumeMethodArg(L"--models-dir", &empty, o, err), -1);

  // no flag at all: the defaults are Standard, no models dir, no model-change retry (bit-identical to the old behaviour)
  const texup::MethodOptions fresh;
  CHECK(fresh.method == Method::Standard && fresh.modelsDir.empty() && !fresh.retryModelChange);
}

TEST(resolve_model_per_method) {
  texup::Choice nomos{Model::Nomos, "vegetation", false}, lan{Model::Lanczos, "sky", false}, art{Model::Std, "cpu-art", true};
  // standard: always x4plus, whatever the classifier or the table would say
  CHECK(texup::ResolveModel(Method::Standard, &nomos, Model::Lanczos, true) == Model::Std);
  CHECK(texup::ResolveModel(Method::Standard, nullptr, std::nullopt, true) == Model::Std);
  // nomos: Nomos for all (the table and the classifier are not consulted)
  CHECK(texup::ResolveModel(Method::Nomos, &lan, Model::Std, true) == Model::Nomos);
  // lanczos: CPU only
  CHECK(texup::ResolveModel(Method::Lanczos, &nomos, std::nullopt, true) == Model::Lanczos);
  // balanced: the classifier, an override wins, cpu-art stays Std
  CHECK(texup::ResolveModel(Method::Balanced, &nomos, std::nullopt, true) == Model::Nomos);
  CHECK(texup::ResolveModel(Method::Balanced, &lan, std::nullopt, true) == Model::Lanczos);
  CHECK(texup::ResolveModel(Method::Balanced, &art, std::nullopt, true) == Model::Std);
  CHECK(texup::ResolveModel(Method::Balanced, &nomos, Model::Std, true) == Model::Std);
  CHECK(texup::ResolveModel(Method::Balanced, &lan, Model::Nomos, true) == Model::Nomos);
  // Nomos not installed: x4plus instead (a missing download never loses a texture); Lanczos is unaffected
  CHECK(texup::ResolveModel(Method::Balanced, &nomos, std::nullopt, false) == Model::Std);
  CHECK(texup::ResolveModel(Method::Nomos, nullptr, std::nullopt, false) == Model::Std);
  CHECK(texup::ResolveModel(Method::Balanced, &lan, std::nullopt, false) == Model::Lanczos);
}

TEST(group_by_model) {
  CHECK(texup::GroupByModel({}).empty());
  // standard: one group with everything in its original order
  const auto all = texup::GroupByModel({Model::Std, Model::Std, Model::Std});
  CHECK_EQ(all.size(), 1u);
  CHECK(all[0].model == Model::Std);
  CHECK((all[0].ids == std::vector<std::size_t>{0, 1, 2}));
  // mixed: Std first, then Nomos, each in the original order
  const auto mixed = texup::GroupByModel({Model::Nomos, Model::Std, Model::Nomos, Model::Std, Model::Std});
  CHECK_EQ(mixed.size(), 2u);
  CHECK(mixed[0].model == Model::Std && (mixed[0].ids == std::vector<std::size_t>{1, 3, 4}));
  CHECK(mixed[1].model == Model::Nomos && (mixed[1].ids == std::vector<std::size_t>{0, 2}));
  // only Nomos: a single Nomos group; empty groups are never produced
  const auto only = texup::GroupByModel({Model::Nomos, Model::Nomos});
  CHECK_EQ(only.size(), 1u);
  CHECK(only[0].model == Model::Nomos);
  // Lanczos never reaches the tool
  CHECK(texup::GroupByModel({Model::Lanczos, Model::Lanczos}).empty());
  const auto withLan = texup::GroupByModel({Model::Lanczos, Model::Nomos});
  CHECK_EQ(withLan.size(), 1u);
  CHECK((withLan[0].ids == std::vector<std::size_t>{1}));
}

TEST(model_names_and_result_words) {
  CHECK(texup::ModelNameFor(Model::Std, L"realesrgan-x4plus") == L"realesrgan-x4plus");
  CHECK(texup::ModelNameFor(Model::Std, L"custom") == L"custom");  // --model names the Std model
  CHECK(texup::ModelNameFor(Model::Nomos, L"custom") == L"4xNomos8kSC-x4");
  CHECK(std::string(texup::ResultWord(Model::Std)) == "esrgan");  // the record of a standard run does not change
  CHECK(std::string(texup::ResultWord(Model::Nomos)) == "esrgan-nomos");
}

TEST(find_model_dir_lookup_order) {
  namespace fs = std::filesystem;
  const fs::path data = L"D:\\d\\upscale-models", toolDir = L"D:\\t\\models";
  std::set<fs::path> files;
  const auto exists = [&](const fs::path& p) { return files.count(p) > 0; };
  const std::wstring n = L"4xNomos8kSC-x4";
  CHECK(texup::FindModelDir(n, data, toolDir, exists).empty());
  files.insert(toolDir / (n + L".param"));  // .param without .bin is not a model
  CHECK(texup::FindModelDir(n, data, toolDir, exists).empty());
  files.insert(toolDir / (n + L".bin"));
  CHECK(texup::FindModelDir(n, data, toolDir, exists) == toolDir);
  files.insert(data / (n + L".param"));
  files.insert(data / (n + L".bin"));
  CHECK(texup::FindModelDir(n, data, toolDir, exists) == data);      // --models-dir first
  CHECK(texup::FindModelDir(n, {}, toolDir, exists) == toolDir);     // no --models-dir: the tool folder only
}

TEST(model_changed_for_retry) {
  // only tool-path photo results and Lanczos choices are judged
  CHECK(!texup::ModelChanged("photo", "esrgan", Model::Std));
  CHECK(texup::ModelChanged("photo", "esrgan", Model::Nomos));
  CHECK(!texup::ModelChanged("photo", "esrgan-nomos", Model::Nomos));
  CHECK(texup::ModelChanged("photo", "esrgan-nomos", Model::Std));
  CHECK(texup::ModelChanged("photo", "esrgan", Model::Lanczos));
  CHECK(!texup::ModelChanged("photo", "ok", Model::Lanczos));
  CHECK(texup::ModelChanged("photo", "ok", Model::Std));
  CHECK(!texup::ModelChanged("glyph", "ok", Model::Nomos));
  CHECK(!texup::ModelChanged("photo", "rejected", Model::Nomos));
  CHECK(!texup::ModelChanged("photo", "lanczos-fallback", Model::Nomos));
}

TEST(pair_args_parse_and_report_errors) {  // ADR 0037
  texup::MethodOptions o;
  std::wstring err;
  CHECK(!o.PairMode());
  const std::wstring x4 = L"realesrgan-x4plus", nomos = L"nomos8ksc", bi = L"builtin", au = L"auto", bad = L"nomos", ui = L"ui", world = L"world", up = L"UI";
  CHECK_EQ(texup::ConsumeMethodArg(L"--ui-upscaler", &bi, o, err), 2);
  CHECK(o.uiUpscaler == "builtin" && o.PairMode());
  CHECK_EQ(texup::ConsumeMethodArg(L"--world-upscaler", &au, o, err), 2);
  CHECK(o.worldUpscaler == "auto");
  CHECK_EQ(texup::ConsumeMethodArg(L"--ui-upscaler", &nomos, o, err), 2);
  CHECK(o.uiUpscaler == "nomos8ksc");
  CHECK_EQ(texup::ConsumeMethodArg(L"--world-upscaler", &x4, o, err), 2);
  CHECK(o.worldUpscaler == "realesrgan-x4plus");
  CHECK_EQ(texup::ConsumeMethodArg(L"--ui-upscaler", &bad, o, err), -1);  // a --method word is not a slot id
  CHECK(!err.empty() && o.uiUpscaler == "nomos8ksc");
  CHECK_EQ(texup::ConsumeMethodArg(L"--world-upscaler", nullptr, o, err), -1);
  CHECK_EQ(texup::ConsumeMethodArg(L"--only-category", &ui, o, err), 2);
  CHECK(o.onlyCategory && *o.onlyCategory == texup::Category::UI);
  CHECK_EQ(texup::ConsumeMethodArg(L"--only-category", &world, o, err), 2);
  CHECK(*o.onlyCategory == texup::Category::World);
  CHECK_EQ(texup::ConsumeMethodArg(L"--only-category", &up, o, err), -1);
  CHECK_EQ(texup::ConsumeMethodArg(L"--only-category", nullptr, o, err), -1);
  CHECK(*o.onlyCategory == texup::Category::World);  // unchanged after an error
}

TEST(method_is_an_alias_of_a_slot_pair) {
  using texup::SlotPair;
  CHECK(texup::PairOfMethod(Method::Standard) == SlotPair({"realesrgan-x4plus", "realesrgan-x4plus"}));
  CHECK(texup::PairOfMethod(Method::Balanced) == SlotPair({"realesrgan-x4plus", "auto"}));
  CHECK(texup::PairOfMethod(Method::Nomos) == SlotPair({"nomos8ksc", "nomos8ksc"}));
  CHECK(texup::PairOfMethod(Method::Lanczos) == SlotPair({"builtin", "builtin"}));
  texup::MethodOptions o;
  CHECK(texup::SlotsOf(o) == SlotPair());  // no arguments: standard
  o.method = Method::Nomos;
  CHECK(texup::SlotsOf(o) == SlotPair({"nomos8ksc", "nomos8ksc"}));
  o.uiUpscaler = "builtin";  // explicit slots win; the missing side is the default upscaler
  CHECK(texup::SlotsOf(o) == SlotPair({"builtin", "realesrgan-x4plus"}));
  o.worldUpscaler = "auto";
  CHECK(texup::SlotsOf(o) == SlotPair({"builtin", "auto"}));
  // the slots reproduce the --method resolution for a classifier choice (the alias is exact where the model is decided)
  texup::Choice c;
  c.model = Model::Nomos;
  c.rule = "vegetation";
  const texup::SlotPair bal = texup::PairOfMethod(Method::Balanced);
  CHECK(texup::ResolveModelFor(texup::Category::World, bal, &c, std::nullopt, true) == texup::ResolveModel(Method::Balanced, &c, std::nullopt, true));
  CHECK(texup::ResolveModelFor(texup::Category::World, bal, &c, std::nullopt, false) == Model::Std);
}

TEST(per_category_model_resolution_and_the_classifier_need) {
  using texup::Category;
  using texup::SlotPair;
  texup::Choice veg;
  veg.model = Model::Nomos;
  veg.rule = "vegetation";
  // ui-only AI: the World goes to the built-in filter
  const SlotPair uiOnly({"realesrgan-x4plus", "builtin"});
  CHECK(texup::ResolveModelFor(Category::UI, uiOnly, &veg, std::nullopt, true) == Model::Std);
  CHECK(texup::ResolveModelFor(Category::World, uiOnly, &veg, std::nullopt, true) == Model::Lanczos);
  // world-only AI
  const SlotPair worldOnly({"builtin", "nomos8ksc"});
  CHECK(texup::ResolveModelFor(Category::UI, worldOnly, nullptr, std::nullopt, true) == Model::Lanczos);
  CHECK(texup::ResolveModelFor(Category::World, worldOnly, nullptr, std::nullopt, true) == Model::Nomos);
  CHECK(texup::ResolveModelFor(Category::World, worldOnly, nullptr, std::nullopt, false) == Model::Std);  // Nomos missing: demotes to Std
  // custom: independent upscalers; auto uses the classifier and honours an override
  const SlotPair custom({"realesrgan-x4plus", "auto"});
  CHECK(texup::ResolveModelFor(Category::World, custom, &veg, std::nullopt, true) == Model::Nomos);
  CHECK(texup::ResolveModelFor(Category::UI, custom, &veg, std::nullopt, true) == Model::Std);  // (the UI slot is not "auto")
  CHECK(texup::ResolveModelFor(Category::World, custom, &veg, Model::Lanczos, true) == Model::Lanczos);
  // off
  const SlotPair off({"builtin", "builtin"});
  CHECK(texup::ResolveModelFor(Category::UI, off, nullptr, std::nullopt, true) == Model::Lanczos);
  CHECK(texup::ResolveModelFor(Category::World, off, nullptr, std::nullopt, true) == Model::Lanczos);
  // the classifier is needed only when the answer depends on the texture
  CHECK(!texup::NeedsClassifier(SlotPair()));
  CHECK(!texup::NeedsClassifier(off));
  CHECK(texup::NeedsClassifier(uiOnly) && texup::NeedsClassifier(worldOnly) && texup::NeedsClassifier(custom));
  CHECK(texup::NeedsClassifier(SlotPair({"auto", "auto"})));
  // nomos is needed for the lookup when a slot asks for it, directly or through auto
  CHECK(texup::PairUsesNomos(worldOnly) && texup::PairUsesNomos(custom) && !texup::PairUsesNomos(uiOnly) && !texup::PairUsesNomos(off));
  CHECK(texup::IsSlotId("builtin") && texup::IsSlotId("auto") && !texup::IsSlotId("balanced") && !texup::IsSlotId(""));
}

MINITEST_MAIN()
