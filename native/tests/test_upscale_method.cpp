// --method / --models-dir argument parsing, model resolution, grouping per model, model lookup order, --retry-model-change (CPU only, no GPU).
#include "minitest.h"
#include "upscale_method.h"

#include <set>
#include <string>
#include <vector>

using texup::Method;
using texup::Model;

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

MINITEST_MAIN()
