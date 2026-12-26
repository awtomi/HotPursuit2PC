// hp2-texup's Real-ESRGAN decisions (esrgan_policy.h): GPU choice from a fake device list, tiny images, retry batches. No Vulkan.
#include "esrgan_policy.h"
#include "minitest.h"

using esrgan::Gpu;

namespace {
// The measured list of a single RTX 5070 Ti PC: the native driver, the same card through Direct3D 12, the CPU renderer.
std::vector<Gpu> SingleCardPc() {
  return {{L"NVIDIA GeForce RTX 5070 Ti", esrgan::kDiscrete},
          {L"Microsoft Direct3D12 (NVIDIA GeForce RTX 5070 Ti)", esrgan::kDiscrete},
          {L"Microsoft Basic Render Driver", esrgan::kCpu}};
}
}  // namespace

TEST(safe_picks_the_direct3d12_layer_of_the_native_card) {
  CHECK_EQ(esrgan::ChooseSafe(SingleCardPc()), 1);
  CHECK_EQ(esrgan::ChooseFast(SingleCardPc()), 0);
}

TEST(safe_follows_enumeration_order) {
  const std::vector<Gpu> d = {{L"Microsoft Basic Render Driver", esrgan::kCpu},
                              {L"Microsoft Direct3D12 (AMD Radeon RX 7800 XT)", esrgan::kDiscrete},
                              {L"AMD Radeon RX 7800 XT", esrgan::kDiscrete}};
  CHECK_EQ(esrgan::ChooseSafe(d), 1);
  CHECK_EQ(esrgan::ChooseFast(d), 2);
}

TEST(single_native_device_is_used_by_both_paths) {
  const std::vector<Gpu> d = {{L"Intel(R) Arc(TM) A770", esrgan::kDiscrete}};
  CHECK_EQ(esrgan::ChooseSafe(d), 0);
  CHECK_EQ(esrgan::ChooseFast(d), 0);
}

TEST(a_d3d12_layer_of_another_card_is_not_taken_over_the_native_discrete) {
  const std::vector<Gpu> d = {{L"NVIDIA GeForce RTX 4060", esrgan::kDiscrete},
                              {L"Microsoft Direct3D12 (Intel(R) UHD Graphics)", esrgan::kIntegrated}};
  CHECK_EQ(esrgan::ChooseSafe(d), 0);
}

TEST(cpu_and_software_devices_are_never_chosen) {
  const std::vector<Gpu> d = {{L"Microsoft Basic Render Driver", esrgan::kCpu}, {L"llvmpipe (LLVM 15)", esrgan::kCpu}, {L"Some Renderer", esrgan::kCpu}};
  CHECK_EQ(esrgan::ChooseSafe(d), -1);
  CHECK_EQ(esrgan::ChooseFast(d), -1);
  CHECK_EQ(esrgan::ChooseSafe({}), -1);
  const std::vector<Gpu> named = {{L"Microsoft Basic Render Driver", esrgan::kDiscrete}};  // (by name even if mis-typed)
  CHECK_EQ(esrgan::ChooseSafe(named), -1);
}

TEST(integrated_only_pc_uses_the_integrated_gpu) {
  const std::vector<Gpu> d = {{L"AMD Radeon(TM) Graphics", esrgan::kIntegrated}};
  CHECK_EQ(esrgan::ChooseSafe(d), 0);
  CHECK_EQ(esrgan::ChooseFast(d), 0);
}

TEST(images_under_16_px_never_go_to_the_tool) {
  CHECK(esrgan::TooSmallForTool(15, 256));
  CHECK(esrgan::TooSmallForTool(256, 8));
  CHECK(esrgan::TooSmallForTool(1, 1));
  CHECK(!esrgan::TooSmallForTool(16, 16));
  CHECK(!esrgan::TooSmallForTool(512, 32));
}

TEST(retry_batches_hold_at_most_16) {
  CHECK(esrgan::Batches(0).empty());
  const auto one = esrgan::Batches(16);
  CHECK_EQ(one.size(), 1u);
  CHECK_EQ(one[0].second, 16u);
  const auto b = esrgan::Batches(37);
  CHECK_EQ(b.size(), 3u);
  CHECK_EQ(b[0].first, 0u);
  CHECK_EQ(b[1].first, 16u);
  CHECK_EQ(b[2].first, 32u);
  CHECK_EQ(b[2].second, 37u);
}

TEST(auto_prefers_the_native_discrete_gpu_over_d3d12_igpu_and_cpu) {
  CHECK_EQ(esrgan::ChooseAuto(SingleCardPc()), 0);
  const std::vector<Gpu> mixed = {{L"Microsoft Basic Render Driver", esrgan::kCpu},
                                  {L"Microsoft Direct3D12 (NVIDIA GeForce RTX 5070 Ti)", esrgan::kDiscrete, 16000},
                                  {L"Intel(R) UHD Graphics", esrgan::kIntegrated, 2000},
                                  {L"NVIDIA GeForce RTX 5070 Ti", esrgan::kDiscrete, 16000}};
  CHECK_EQ(esrgan::ChooseAuto(mixed), 3);
  CHECK_EQ(esrgan::ChooseAuto(mixed, true), 1);  // a failed probe before: the Safe device
  const std::vector<Gpu> two = {{L"AMD Radeon RX 6600", esrgan::kDiscrete, 8000}, {L"NVIDIA GeForce RTX 4090", esrgan::kDiscrete, 24000}};
  CHECK_EQ(esrgan::ChooseAuto(two), 1);  // the fastest (most memory) native discrete
}

TEST(auto_without_a_native_discrete_gpu_keeps_the_safe_choice) {
  const std::vector<Gpu> igpu = {{L"AMD Radeon(TM) Graphics", esrgan::kIntegrated}, {L"Microsoft Basic Render Driver", esrgan::kCpu}};
  CHECK_EQ(esrgan::ChooseAuto(igpu), 0);
  const std::vector<Gpu> onlyCpu = {{L"llvmpipe (LLVM 15)", esrgan::kCpu}};
  CHECK_EQ(esrgan::ChooseAuto(onlyCpu), -1);
  const std::vector<Gpu> layerOnly = {{L"Microsoft Direct3D12 (NVIDIA GeForce RTX 4060)", esrgan::kDiscrete}, {L"Intel(R) UHD Graphics", esrgan::kIntegrated}};
  CHECK_EQ(esrgan::ChooseAuto(layerOnly), esrgan::ChooseSafe(layerOnly));
  CHECK_EQ(esrgan::ChooseSafe(SingleCardPc()), 1);  // explicit Safe unchanged
  CHECK_EQ(esrgan::ChooseFast(SingleCardPc()), 0);  // explicit fast unchanged
}

TEST(probe_failure_rules) {
  CHECK(esrgan::NativeProbeFailed(true, false, 0, 100));    // the tool failed
  CHECK(esrgan::NativeProbeFailed(false, true, 0, 100));    // stalled
  CHECK(esrgan::NativeProbeFailed(false, false, 25, 100));  // a quarter black
  CHECK(!esrgan::NativeProbeFailed(false, false, 3, 100));  // isolated rejects
  CHECK(!esrgan::NativeProbeFailed(false, false, 0, 100));
  CHECK(!esrgan::NativeProbeFailed(false, false, 0, 0));
}

TEST(verdict_persistence_roundtrip_and_no_write_when_unchanged) {
  Gpu g{L"NVIDIA GeForce RTX 5070 Ti", esrgan::kDiscrete, 16000, 123456};
  const std::wstring key = esrgan::VerdictKey(L"PC=1", g);
  CHECK(key.find(L'=') == std::wstring::npos);
  Gpu newer = g;
  newer.driver = 123457;
  CHECK(esrgan::VerdictKey(L"PC=1", newer) != key);  // another driver: probed again
  esrgan::Verdicts v;
  CHECK(!esrgan::VerdictIsBad(v, key));
  CHECK(esrgan::SetVerdict(v, key, L"bad:the tool failed"));
  CHECK(!esrgan::SetVerdict(v, key, L"bad:the tool failed"));  // unchanged: the caller does not write
  const std::wstring text = esrgan::FormatVerdicts(v);
  const esrgan::Verdicts back = esrgan::ParseVerdicts(text);
  CHECK(esrgan::VerdictIsBad(back, key));
  CHECK(!esrgan::VerdictIsBad(back, esrgan::VerdictKey(L"PC=1", newer)));
  CHECK(esrgan::FormatVerdicts(back) == text);  // byte-identical: unchanged content is not rewritten
  esrgan::Verdicts w = back;
  CHECK(esrgan::SetVerdict(w, key, L"good"));
  CHECK(!esrgan::VerdictIsBad(w, key));
  CHECK(esrgan::ParseVerdicts(L"junk line\r\n=x\r\n").empty());
}

TEST(verdict_store_sanitizes_dedups_and_looks_up_with_the_same_key_form) {
  // non-ASCII GPU name: the key is sanitized once, so store, file roundtrip and lookup agree
  Gpu g{L"NVIDIA GeForce RTX 5070 Ti \u00e9\u4e2d", esrgan::kDiscrete, 16000, 7};
  const std::wstring key = esrgan::VerdictKey(L"PC", g);
  CHECK(key.find(L'\u00e9') == std::wstring::npos);
  esrgan::Verdicts v;
  CHECK(esrgan::SetVerdict(v, key, L"bad:x"));
  CHECK(esrgan::SetVerdict(v, L"PC|a=b\nc|1", L"good"));  // '=' and LF in a raw key: sanitized, never splits the line
  const esrgan::Verdicts back = esrgan::ParseVerdicts(esrgan::FormatVerdicts(v));
  CHECK(esrgan::VerdictIsBad(back, key));
  CHECK(esrgan::VerdictIsBad(back, L"PC|NVIDIA GeForce RTX 5070 Ti \u00e9\u4e2d|7"));  // a raw (unsanitized) key still finds it
  CHECK_EQ(back.size(), static_cast<std::size_t>(2));
  // empty key refused; comments and blank lines dropped; duplicate keys: the last wins
  CHECK(!esrgan::SetVerdict(v, L"", L"bad"));
  const esrgan::Verdicts d = esrgan::ParseVerdicts(L"; c\n# c\n\nk=bad:one\nk=good\r\nj=a\rb\n");
  CHECK_EQ(d.size(), static_cast<std::size_t>(2));
  CHECK(!esrgan::VerdictIsBad(d, L"k"));
  // a value with an embedded CR/LF stays on one line
  esrgan::Verdicts w;
  CHECK(esrgan::SetVerdict(w, L"k", L"bad:line1\nline2\r"));
  CHECK(esrgan::FormatVerdicts(w) == L"k=bad:line1_line2_\n");
}

TEST(no_safe_device_never_indexes_and_a_lone_native_card_does_not_probe) {
  // nothing usable: no Safe device (-1) and no native auto device, so hp2-texup never builds a probe key or indexes devices[-1]
  const std::vector<Gpu> none = {{L"Microsoft Basic Render Driver", esrgan::kCpu}};
  CHECK_EQ(esrgan::ChooseSafe(none), -1);
  CHECK_EQ(esrgan::ChooseAuto(none), -1);
  CHECK_EQ(esrgan::ChooseSafe({}), -1);
  // a lone native discrete card is its own Safe device (nativeAuto == safeGpu): no probe, no fallback
  const std::vector<Gpu> lone = {{L"NVIDIA GeForce RTX 5070 Ti", esrgan::kDiscrete}};
  CHECK_EQ(esrgan::ChooseSafe(lone), esrgan::ChooseAuto(lone));
  CHECK(esrgan::NativeProbeFailed(true, false, 0, 10));
}

MINITEST_MAIN()
