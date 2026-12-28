// HD upscaling method (hd_upscaler.h): parsing, the effective method, the generation cache key (Standard unchanged), the generated.ini
// lines, the hp2-texup arguments and the estimate factors. Pure: no files, no GUI.
#include "hd_upscaler.h"
#include "minitest.h"

using namespace hdup;

TEST(parse_and_key_round_trip_and_unknown_is_standard) {
  for (int i = 0; i < kCount; ++i) CHECK(Parse(Key(FromIndex(i))) == FromIndex(i));
  CHECK(Parse("") == Method::Standard);
  CHECK(Parse("turbo") == Method::Standard);
  CHECK(FromIndex(-1) == Method::Standard);
  CHECK(FromIndex(99) == Method::Standard);
  CHECK(std::string(Key(Method::Standard)) == "standard");
}

TEST(nomos_methods_need_the_model_and_the_tool_else_they_are_standard) {
  CHECK(Effective(Method::Nomos, false, true) == Method::Standard);
  CHECK(Effective(Method::Balanced, true, false) == Method::Standard);
  CHECK(Effective(Method::Nomos, true, true) == Method::Nomos);
  CHECK(Effective(Method::Balanced, true, true) == Method::Balanced);
  CHECK(Effective(Method::Lanczos, false, false) == Method::Lanczos);
  CHECK(Effective(Method::Standard, false, false) == Method::Standard);
}

TEST(standard_keeps_its_key_and_ini_unchanged_and_the_others_differ) {
  CHECK(CacheKey(Method::Standard).empty());
  CHECK(IniLines(Method::Standard).empty());
  CHECK(Canon("", "") == CacheKey(Method::Standard));
  CHECK(Canon("standard", "") == CacheKey(Method::Standard));
  CHECK(CacheKey(Method::Lanczos) != CacheKey(Method::Standard));
  CHECK(CacheKey(Method::Balanced) != CacheKey(Method::Nomos));
  CHECK(CacheKey(Method::Nomos) != CacheKey(Method::Lanczos));
  CHECK(IniLines(Method::Lanczos) == "upscaler=lanczos\n");
  // Nomos and Balanced carry the model identity (id and the sha of its .bin from the allowlist)
  CHECK(CacheKey(Method::Nomos).rfind("nomos;4xNomos8kSC-x4:", 0) == 0);
  CHECK(IniLines(Method::Nomos).find("models=4xNomos8kSC-x4:") != std::string::npos);
}

TEST(a_changed_method_or_model_is_detected_and_the_same_one_is_not) {
  CHECK(!Changed(Method::Standard, "", ""));              // an old folder (no keys) made by Standard
  CHECK(Changed(Method::Lanczos, "", ""));                // Standard -> Fast regenerates
  CHECK(Changed(Method::Standard, "lanczos", ""));        // Fast -> Standard regenerates
  CHECK(!Changed(Method::Lanczos, "lanczos", ""));
  const std::string models = ModelsField(Method::Nomos);
  CHECK(!Changed(Method::Nomos, "nomos", models));
  CHECK(Changed(Method::Nomos, "nomos", "4xNomos8kSC-x4:otherhash"));  // another model file: redo
  CHECK(Changed(Method::Nomos, "balanced", models));
}

TEST(texup_arguments_are_the_old_ones_for_standard) {
  const std::wstring tool = L"\"C:\\t\\realesrgan\"", dir = L"\"D:\\data\\upscale-models\"";
  CHECK(Filter(Method::Standard, true, tool, false) == L"--filter auto --tool \"C:\\t\\realesrgan\" --tool-gpu auto");
  CHECK(Filter(Method::Standard, true, tool, true) == L"--filter auto --tool \"C:\\t\\realesrgan\" --tool-gpu fast");
  CHECK(Filter(Method::Standard, false, tool, false) == L"--filter lanczos");
  CHECK(MethodArgs(Method::Standard, dir).empty());
  CHECK(Filter(Method::Lanczos, true, tool, false) == L"--filter lanczos");
  CHECK(MethodArgs(Method::Lanczos, dir) == L" --method lanczos");
  CHECK(MethodArgs(Method::Balanced, dir) == L" --method balanced --models-dir \"D:\\data\\upscale-models\"");
  CHECK(MethodArgs(Method::Nomos, dir) == L" --method nomos --models-dir \"D:\\data\\upscale-models\"");
}

TEST(estimate_factors_follow_the_tool_share) {
  CHECK(Seconds(Method::Standard, 100.0, 50.0, 8) == 100.0);
  CHECK(Seconds(Method::Nomos, 100.0, 50.0, 8) == 100.0);
  CHECK(Seconds(Method::Balanced, 100.0, 50.0, 8) < 100.0);
  const double fast = Seconds(Method::Lanczos, 100.0, 48.0, 8);  // CPU only: 48 Mpx / (3 Mpx/s * 8 threads) = 2 s
  CHECK(fast > 1.9 && fast < 2.1);
  CHECK(Seconds(Method::Lanczos, 100.0, 48.0, 0) > 0.0);  // (no threads known: one)
}

TEST(redo_offer_only_when_the_upscaler_can_improve_the_pack) {
  const RetryState yes{true, false, false, false, true, true, 5};
  CHECK(OfferRetry(yes));
  RetryState s = yes;
  s.builtinMade = 0;  // none low, or only the ones that stay Lanczos by design
  CHECK(!OfferRetry(s));
  s = yes, s.builtinMade = 1;  // partly low
  CHECK(OfferRetry(s));
  s = yes, s.haveTool = false;  // upscaler absent
  CHECK(!OfferRetry(s));
  s = yes, s.usesTool = false;  // the player chose the built-in filter
  CHECK(!OfferRetry(s));
  s = yes, s.scaleChanged = true;  // Generate Again at Nx makes everything
  CHECK(!OfferRetry(s));
  s = yes, s.generated = false;
  CHECK(!OfferRetry(s));
  s = yes, s.realTime = true;
  CHECK(!OfferRetry(s));
  s = yes, s.original = true;
  CHECK(!OfferRetry(s));
}

MINITEST_MAIN()
