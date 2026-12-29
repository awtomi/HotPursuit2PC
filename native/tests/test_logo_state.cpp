// logo_state.h: which logos of a pack count as "not the 4x ones yet". Made-up files and records only.
#include "logo_state.h"
#include "minitest.h"

#include <cstdio>
#include <filesystem>
#include <string>

namespace fs = std::filesystem;

namespace {

constexpr const char* kKeys[] = {"3361A69E988F55C9-512x184", "70EC7019CDD5018C-512x184", "9379EBEC8F4DC01A-512x448",
                                 "7BB821C724420A72-296x80", "3BF7AAE9E9266E00-296x80"};

struct Pack {
  fs::path orig, rep;
  hdquality::Map m;
  explicit Pack(const char* name) {
    const fs::path root = fs::current_path() / "logo_state_scratch" / name;
    std::error_code ec;
    fs::remove_all(root, ec);  // (our own scratch folder)
    orig = root / "disc";
    rep = root / "replace";
    fs::create_directories(orig, ec);
    fs::create_directories(rep, ec);
  }
  static void Put(const fs::path& p) {
    if (std::FILE* f = _wfopen(p.c_str(), L"wb")) std::fclose(f);
  }
  void Original(const char* key) { Put(orig / (std::string(key) + ".png")); }
  void Made(const char* key, const char* cls, const char* result = "esrgan") {
    Original(key);
    Put(rep / (std::string(key) + ".png"));
    m[key] = {key, 4, cls, result, "cpu", "texup"};
  }
  std::uint32_t Count() {
    hdquality::SaveFileIfChanged(rep / ".quality", m);
    return texup::CountOldLogos(orig, rep);
  }
};

}  // namespace

TEST(records_from_before_the_logo_method_count) {
  Pack p("old");
  p.Made(kKeys[0], "photo");
  p.Made(kKeys[1], "flat", "ok");
  p.Made(kKeys[2], "photo", "low");
  p.Made(kKeys[3], "fewcolour", "ok");
  p.Made(kKeys[4], "logo1");
  CHECK_EQ(p.Count(), 5u);
}

TEST(a_pack_with_todays_logos_counts_none) {
  Pack p("new");
  for (const char* k : kKeys) p.Made(k, "logo2");
  CHECK_EQ(p.Count(), 0u);
}

TEST(a_failed_upscaler_run_does_not_keep_the_offer) {
  Pack p("failed");
  p.Made(kKeys[0], "logo2", "missing");
  p.Made(kKeys[1], "logo2", "rejected");
  p.Made(kKeys[2], "logo2", "missing");
  p.Made(kKeys[3], "logo1");  // (the menu logos beside the failed loading ones)
  p.Made(kKeys[4], "logo1");
  CHECK_EQ(p.Count(), 0u);
}

TEST(a_disc_without_the_logos_and_files_without_a_record_count_none) {
  Pack p("none");
  p.Made("0000000000000000-64x64", "photo");
  CHECK_EQ(p.Count(), 0u);
  p.Original(kKeys[0]);  // the player's own file: no record, kept by hp2-texup
  Pack::Put(p.rep / (std::string(kKeys[0]) + ".png"));
  CHECK_EQ(p.Count(), 0u);
}

TEST(a_logo_a_stopped_run_moved_aside_still_counts) {
  Pack p("stopped");
  p.Made(kKeys[0], "logo2");
  p.Original(kKeys[2]);
  CHECK_EQ(p.Count(), 1u);
}

MINITEST_MAIN()
