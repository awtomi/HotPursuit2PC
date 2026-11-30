// Shader bytecode cache keys (shader_cache.h): any change in the source, entry, profile, flags or environment is a new key.
#include "minitest.h"
#include "shader_cache.h"

namespace {
const char kSrc[] = "float4 PS() : SV_Target { return 1; }";
}

TEST(the_same_inputs_give_the_same_key) {
  const std::string a = shadercache::KeyFor("device fl=B000", kSrc, sizeof kSrc - 1, "PS", "ps_5_0", 0x8000);
  CHECK_EQ(a, shadercache::KeyFor("device fl=B000", kSrc, sizeof kSrc - 1, "PS", "ps_5_0", 0x8000));
  CHECK_EQ(a.size(), std::size_t{32});
}

TEST(any_change_makes_a_new_key) {
  const std::string a = shadercache::KeyFor("device fl=B000", kSrc, sizeof kSrc - 1, "PS", "ps_5_0", 0x8000);
  CHECK(a != shadercache::KeyFor("device fl=B100", kSrc, sizeof kSrc - 1, "PS", "ps_5_0", 0x8000));  // feature level
  CHECK(a != shadercache::KeyFor("device fl=B000 driver=2", kSrc, sizeof kSrc - 1, "PS", "ps_5_0", 0x8000));  // driver
  CHECK(a != shadercache::KeyFor("device fl=B000", kSrc, sizeof kSrc - 2, "PS", "ps_5_0", 0x8000));  // source
  CHECK(a != shadercache::KeyFor("device fl=B000", kSrc, sizeof kSrc - 1, "VS", "ps_5_0", 0x8000));  // entry
  CHECK(a != shadercache::KeyFor("device fl=B000", kSrc, sizeof kSrc - 1, "PS", "ps_4_0", 0x8000));  // profile
  CHECK(a != shadercache::KeyFor("device fl=B000", kSrc, sizeof kSrc - 1, "PS", "ps_5_0", 0x4000));  // flags
}

MINITEST_MAIN()
