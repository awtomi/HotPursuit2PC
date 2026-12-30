// The per-texture quality record (hd_quality.h) and hp2-texup's machine-readable progress lines (hd_progress.h). File work happens
// under the project's own scratch folder (.cache\scratch\hd-quality-tests), never on the system drive.
#include "hd_progress.h"
#include "hd_quality.h"
#include "minitest.h"
#include <process.h>

#include <fstream>
#include <iterator>

namespace fs = std::filesystem;
using namespace hdquality;

namespace {
// One folder per test process (pid), so parallel ctest runs never share files; removed when the process ends.
struct ScratchRoot {
  fs::path dir = fs::path(HP2_SOURCE_DIR) / ".cache" / "scratch" / "hd-quality-tests" / std::to_string(_getpid());
  ~ScratchRoot() {
    std::error_code ec;
    fs::remove_all(dir, ec);
  }
};
const ScratchRoot g_scratchRoot;

fs::path Scratch(const char* name) {
  const fs::path p = g_scratchRoot.dir / name;
  std::error_code ec;
  fs::remove_all(p, ec);
  fs::create_directories(p, ec);
  return p;
}
void Put(const fs::path& file, const std::string& text) {
  std::error_code ec;
  fs::create_directories(file.parent_path(), ec);
  std::ofstream(file, std::ios::binary) << text;
}
std::string Get(const fs::path& file) {
  std::ifstream f(file, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}
Entry E(const char* key, std::uint32_t scale, const char* cls, const char* result, const char* device = "native-0") {
  Entry e;
  e.key = key;
  e.scale = scale;
  e.cls = cls;
  e.result = result;
  e.device = device;
  e.encoder = kEncoderVersion;
  return e;
}
}  // namespace

TEST(quality_roundtrip_and_sanitizing) {
  Map m;
  m["00000000000000AA-64x64"] = E("00000000000000AA-64x64", 4, "photo", "esrgan");
  Entry odd = E("00000000000000BB-8x8", 2, "cpu-tiny", "low", "my device\twith\ttabs\n");
  m[odd.key] = odd;
  const std::string text = Format(m);
  CHECK(text.rfind("# hp2-quality v1\n", 0) == 0);
  const Map back = Parse(text);
  CHECK_EQ(back.size(), static_cast<std::size_t>(2));
  CHECK_EQ(back.at("00000000000000AA-64x64").scale, 4u);
  CHECK_EQ(back.at("00000000000000AA-64x64").result, std::string("esrgan"));
  CHECK_EQ(back.at("00000000000000BB-8x8").device, std::string("my_device_with_tabs_"));
  CHECK_EQ(Format(back), Format(Parse(Format(back))));
  // damaged lines are ignored, CRLF is tolerated
  const Map bad = Parse("# hp2-quality v1\r\nonly\ttwo\r\nK-1x1\t4\tphoto\tesrgan\tcpu\tv\r\nK-2x2\tx\tphoto\tesrgan\tcpu\tv\nK-3x3\t4\ta\tb\tc\td\textra\n");
  CHECK_EQ(bad.size(), static_cast<std::size_t>(1));
  CHECK(bad.count("K-1x1") == 1);
}

TEST(should_retry_matrix) {
  const Entry good = E("A-64x64", 4, "photo", "esrgan");
  CHECK(!ShouldRetry(&good, 4, 64, 64));
  CHECK(ShouldRetry(&good, 8, 64, 64));  // lower scale
  CHECK(!ShouldRetry(&good, 2, 64, 64));
  CHECK(ShouldRetry(nullptr, 4, 64, 64));  // no record (the caller asks only under --retry-low-quality)
  for (const char* r : {"lanczos-fallback", "rejected", "missing"}) {
    const Entry e = E("A-64x64", 4, "photo", r);
    CHECK(ShouldRetry(&e, 4, 64, 64));
  }
  const Entry ok = E("A-64x64", 4, "glyph", "ok", "cpu");
  CHECK(!ShouldRetry(&ok, 4, 64, 64));  // glyph / few-colour / flat are not low
  Entry few = E("A-64x64", 4, "fewcolour", "ok", "cpu");
  CHECK(!ShouldRetry(&few, 4, 64, 64));  // made by this version
  few.encoder = "texup-0.5.5";
  CHECK(ShouldRetry(&few, 4, 64, 64));   // may be banded: once more
  Entry oldGlyph = ok;
  oldGlyph.encoder = "texup-0.5.5";
  CHECK(!ShouldRetry(&oldGlyph, 4, 64, 64));  // other classes are not touched
  const Entry low = E("A-64x64", 4, "photo", "low", "cpu");
  CHECK(ShouldRetry(&low, 4, 64, 64));
  const Entry tiny = E("A-8x64", 4, "cpu-tiny", "low", "cpu");
  CHECK(!ShouldRetry(&tiny, 4, 8, 64));   // a side under 16 px: the tool cannot take it
  CHECK(!ShouldRetry(&tiny, 4, 64, 8));
  CHECK(ShouldRetry(&tiny, 8, 8, 64));    // still a lower scale
  const Entry tinyBig = E("A-32x32", 4, "cpu-tiny", "low", "cpu");
  CHECK(ShouldRetry(&tinyBig, 4, 32, 32));
}

TEST(move_to_delete_never_overwrites_and_keeps_original_on_failure) {
  const fs::path root = Scratch("move");
  const fs::path replace = root / "replace";
  Put(replace / "A-4x4.png", "first");
  fs::path moved;
  CHECK(MoveToDelete(replace / "A-4x4.png", replace, 2, &moved));
  CHECK(!fs::exists(replace / "A-4x4.png"));
  CHECK_EQ(moved, root / "_to_delete" / "2x" / "A-4x4.png");
  CHECK_EQ(Get(moved), std::string("first"));
  // the same name again: a numbered name, the first stays
  Put(replace / "A-4x4.png", "second");
  CHECK(MoveToDelete(replace / "A-4x4.png", replace, 2, &moved));
  CHECK_EQ(moved, root / "_to_delete" / "2x" / "A-4x4-1.png");
  CHECK_EQ(Get(root / "_to_delete" / "2x" / "A-4x4.png"), std::string("first"));
  CHECK_EQ(Get(moved), std::string("second"));
  // the launcher's folder of generated files, replace\disc: beside replace, not inside it (the game reads replace's sub-folders)
  Put(replace / "disc" / "C-4x4.png", "generated");
  CHECK(MoveToDelete(replace / "disc" / "C-4x4.png", replace / "disc", 4, &moved));
  CHECK_EQ(moved, root / "_to_delete" / "4x" / "C-4x4.png");
  CHECK(!fs::exists(replace / "_to_delete"));
  // a missing source fails and nothing appears or disappears
  CHECK(!MoveToDelete(replace / "nothing.png", replace, 2));
  // a failed move keeps the original: the destination folder cannot be made (a file is in its place)
  const fs::path root2 = Scratch("move-blocked");
  const fs::path replace2 = root2 / "replace";
  Put(replace2 / "B-4x4.png", "keep me");
  Put(root2 / "_to_delete", "i am a file");
  CHECK(!MoveToDelete(replace2 / "B-4x4.png", replace2, 4));
  CHECK_EQ(Get(replace2 / "B-4x4.png"), std::string("keep me"));
}

TEST(save_only_when_changed) {
  const fs::path dir = Scratch("save");
  const fs::path file = dir / ".quality";
  Map m;
  m["A-4x4"] = E("A-4x4", 4, "photo", "esrgan");
  CHECK(SaveFileIfChanged(file, m));
  CHECK_EQ(Get(file), Format(m));
  const auto t0 = fs::last_write_time(file);
  Sleep(30);
  CHECK(SaveFileIfChanged(file, m));  // same content: not rewritten
  CHECK(fs::last_write_time(file) == t0);
  m["A-4x4"].result = "rejected";
  CHECK(SaveFileIfChanged(file, m));
  CHECK(fs::last_write_time(file) != t0);
  const Map loaded = LoadFile(file);
  CHECK_EQ(loaded.at("A-4x4").result, std::string("rejected"));
  CHECK(!fs::exists(dir / ".quality.tmp"));
  CHECK(LoadFile(dir / "absent").empty());
}

TEST(count_low_quality_on_a_temp_tree) {
  const fs::path root = Scratch("count");
  const fs::path orig = root / "originals", rep = root / "replace";
  for (const char* n : {"01-64x64", "02-64x64", "03-64x64", "04-64x64", "05-8x8", "06-64x64", "07-64x64"}) Put(orig / (std::string(n) + ".png"), "x");
  for (const char* n : {"01-64x64", "02-64x64", "03-64x64", "04-64x64", "05-8x8", "06-64x64"}) Put(rep / (std::string(n) + ".png"), "x");  // 07: no result
  Map m;
  m["01-64x64"] = E("01-64x64", 4, "photo", "esrgan");
  m["02-64x64"] = E("02-64x64", 4, "photo", "rejected");
  m["03-64x64"] = E("03-64x64", 2, "photo", "esrgan");
  m["04-64x64"] = E("04-64x64", 4, "photo", "missing");
  m["05-8x8"] = E("05-8x8", 4, "cpu-tiny", "low", "cpu");
  // 06: no record
  CHECK(SaveFileIfChanged(rep / ".quality", m));
  const Summary s = CountLowQuality(orig, rep, 4);
  CHECK_EQ(s.total, 6u);
  CHECK_EQ(s.unrecorded, 1u);
  CHECK_EQ(s.retryable, 3u);   // rejected, lower scale, missing (the tiny one is final)
  CHECK_EQ(s.rejected, 1u);
  CHECK_EQ(s.fallback, 1u);
  CHECK_EQ(s.lowerScale, 1u);
}

TEST(builtin_only_counts_what_the_upscaler_would_improve) {
  const fs::path root = Scratch("builtin");
  const fs::path orig = root / "originals", rep = root / "replace";
  Map m;
  const auto add = [&](const char* key, const char* cls, const char* result) {
    Put(orig / (std::string(key) + ".png"), "x");
    Put(rep / (std::string(key) + ".png"), "x");
    m[key] = E(key, 4, cls, result, "cpu");
  };
  add("01-64x64", "photo", "low");     // made without the upscaler
  add("02-64x64", "flat", "low");      // the same
  add("03-8x64", "photo", "low");      // too small for the tool: stays Lanczos whatever is installed
  add("04-8x8", "cpu-tiny", "low");    // the same, after a run with the tool
  add("05-64x64", "photo", "ok");      // Lanczos by the player's per-slot choice
  add("06-64x64", "photo", "rejected");  // a failed model result: not "made without the upscaler"
  add("07-64x64", "photo", "esrgan");
  CHECK(SaveFileIfChanged(rep / ".quality", m));
  CHECK_EQ(CountLowQuality(orig, rep, 4).builtinOnly, 2u);
}

TEST(progress_lines_roundtrip) {
  using namespace hdprogress;
  const Plan p{12, 3456, 7, 987654321012ull, 4};
  const std::string line = FormatPlan(p);
  CHECK_EQ(line, std::string("hp2-texup: plan fast_tex=12 fast_px=3456 tool_tex=7 tool_px=987654321012 scale=4"));
  Plan q;
  CHECK(ParsePlan(line + "\r\n", q));
  CHECK(q == p);
  const Work w{5, 600, 2, 70000, true};
  CHECK_EQ(FormatWork(w), std::string("hp2-texup: work fast_done=5 fast_px_done=600 tool_done=2 tool_px_done=70000 safe_mode=1"));
  Work v;
  CHECK(ParseWork(FormatWork(w), v));
  CHECK(v == w);
  // not ours / damaged
  CHECK(!ParsePlan("progress 3 4", q));
  CHECK(!ParsePlan("hp2-texup: plan fast_tex=1 fast_px=2 tool_tex=3 tool_px=4", q));
  CHECK(!ParsePlan("hp2-texup: plan fast_tex=1 fast_px=2 tool_tex=3 tool_px=4 scale=4 extra", q));
  CHECK(!ParsePlan("hp2-texup: plan fast_tex=a fast_px=2 tool_tex=3 tool_px=4 scale=4", q));
  CHECK(!ParseWork("hp2-texup: work fast_done=1 fast_px_done=2 tool_done=3 tool_px_done=4 safe_mode=2", v));
  CHECK(!ParseWork(FormatPlan(p), v));
}

TEST(progress_throttle) {
  using namespace hdprogress;
  Throttle t;
  Work w{1, 1, 0, 0, false};
  CHECK(t.ShouldPrint(1000, w, false));
  w.fastDone = 2;
  CHECK(!t.ShouldPrint(1100, w, false));  // inside 250 ms
  CHECK(t.ShouldPrint(1100, w, true));    // completion always (changed)
  CHECK(!t.ShouldPrint(5000, w, true));   // unchanged: nothing to say
  w.toolDone = 1;
  CHECK(t.ShouldPrint(1400, w, false));   // 300 ms later, changed
}

MINITEST_MAIN()
