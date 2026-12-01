// hp2-texup's Real-ESRGAN decisions (esrgan_policy.h): GPU choice from a fake device list, tiny images, retry batches. No Vulkan.
#include "esrgan_policy.h"
#include "minitest.h"

using esrgan::Gpu;

namespace {
// The measured list of a single RTX 5070 Ti PC: the native driver, the same card through Direct3D 12, the CPU renderer.
std::vector<Gpu> Tomi() {
  return {{L"NVIDIA GeForce RTX 5070 Ti", esrgan::kDiscrete},
          {L"Microsoft Direct3D12 (NVIDIA GeForce RTX 5070 Ti)", esrgan::kDiscrete},
          {L"Microsoft Basic Render Driver", esrgan::kCpu}};
}
}  // namespace

TEST(safe_picks_the_direct3d12_layer_of_the_native_card) {
  CHECK_EQ(esrgan::ChooseSafe(Tomi()), 1);
  CHECK_EQ(esrgan::ChooseFast(Tomi()), 0);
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

MINITEST_MAIN()
