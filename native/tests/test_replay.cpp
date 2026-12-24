// Test-only recording and replay (ADR 0050): the file format and its checksum, the mismatch report, the virtual clock and
// the sound voices in game time.
#include <cstring>
#include <string>
#include <vector>

#include "autopilot/replay.h"
#include "autopilot/voice_clock.h"
#include "minitest.h"

using namespace replay;

namespace {
Recording Sample() {
  Recording r;
  r.set["build"] = "abc1234-dirty";
  r.set["fps"] = "60";
  r.set["aspect"] = "";
  Pad a, b;
  b.buttons = 0x4020;
  b.axes[2] = 0xFF;
  b.pressure[14] = 0x80;
  r.pads[1] = a;
  r.pads[500] = b;
  r.checks[30] = {{"loop", 0}, {"rng", 0x12345678}, {"ram", 0xFEDCBA9876543210ull}};
  r.marks.emplace(500, "L autopilot: begin race vblank 500");
  r.marks.emplace(500, "S dust");
  r.end = 600;
  return r;
}

void Put(std::vector<std::uint8_t>& ram, std::uint32_t at, std::uint32_t v) { std::memcpy(ram.data() + at, &v, 4); }
}  // namespace

TEST(a_recording_reads_back_as_written) {
  const std::string text = Serialize(Sample());
  Recording r;
  std::string error;
  CHECK(Parse(text, r, error));
  CHECK(r.set["build"] == "abc1234-dirty" && r.set["aspect"].empty());
  CHECK(r.end == 600 && r.pads.size() == 2 && r.checks.size() == 1 && r.marks.size() == 2);
  CHECK(r.pads[500] == Sample().pads[500] && r.pads[500].pressure[14] == 0x80);
  CHECK(r.checks[30] == Sample().checks[30]);
  CHECK(Serialize(r) == text);
}

TEST(a_changed_or_cut_recording_is_refused) {
  const std::string text = Serialize(Sample());
  Recording r;
  std::string error;
  std::string altered = text;
  altered.replace(altered.find(" 4020 "), 6, " 8020 ");  // one button of one row
  CHECK(!Parse(altered, r, error));
  CHECK(error.find("checksum") != std::string::npos);
  CHECK(!Parse(std::string_view(text).substr(0, text.size() / 2), r, error));
  CHECK(!Parse(std::string_view(text).substr(0, text.size() - 1), r, error));
  CHECK(!Parse("HP2REC 9\n", r, error));
}

TEST(state_differences_are_named) {
  std::vector<std::uint8_t> ram(4u << 20);
  Put(ram, kRngMain, 7);
  Put(ram, kWorld, 0x00200000);
  Put(ram, 0x00200000 + 44 + 4 * 3, 0x00280000);  // the fourth car
  Put(ram, 0x00280000 + 96, 0x3F800000);
  const autopilot::Ram view{ram.data(), ram.size()};
  const Values before = State(view, "");
  CHECK(Difference(before, State(view, "")).empty());
  Put(ram, 0x00280000 + 100, 1);
  Put(ram, kRngMain, 8);
  const std::string diff = Difference(before, State(view, ""));
  CHECK(diff.find("rng recorded 7, now 8") != std::string::npos);
  CHECK(diff.find("car3 ") != std::string::npos && diff.find("car2 ") == std::string::npos);
  CHECK(diff.find("player") == std::string::npos);
  CHECK(Difference(before, State(view, "Pause Menu")).find("screen") != std::string::npos);
  CHECK(Difference({{"ram", 1}}, before).find("missing") != std::string::npos);
  const std::uint64_t whole = HashRam(ram.data(), ram.size());
  ram[ram.size() - 3] ^= 1;
  CHECK(HashRam(ram.data(), ram.size()) != whole);
}

TEST(the_clock_is_made_of_guest_progress_only) {
  Clock c;
  CHECK(!c.Due(0));
  c.Consume(100);
  CHECK(c.Count() == 100);
  c.Idle(0);  // nothing to run: the next refresh
  CHECK(c.Due(0) && !c.Due(1) && c.time == kRefreshCycles);
  c.Consume(static_cast<std::uint32_t>(kRefreshCycles) + 5);
  CHECK(c.Due(1));
  c.Idle(1);  // already past it: nothing moves back
  CHECK(c.time == 2 * kRefreshCycles + 5);
}

TEST(a_voice_plays_as_long_as_its_sample_in_game_time) {
  Voices v;
  std::vector<std::uint8_t> sample(16 * 100);
  sample[99 * 16 + 1] = 1;  // the end flag on the last block: 2800 samples
  v.Write(0x5000, sample.data(), static_cast<std::uint32_t>(sample.size()));
  v.Setup(2, 0x5000, 4096);  // 48000 samples per second: 800.8 per refresh
  std::uint32_t at = 0, start = 0;
  CHECK(!v.Playing(2, &at, &start));
  v.KeyOn(2);
  v.Refresh();
  CHECK(v.Playing(2, &at, &start) && start == 0x5000 && at == 0x5000 + 28 * 16);
  v.Refresh();
  v.Refresh();
  CHECK(v.Playing(2, &at, &start));
  v.Refresh();  // 3203 samples: over
  CHECK(!v.Playing(2, &at, &start));
  sample[99 * 16 + 1] = 3;  // with the repeat flag it goes on until key off
  v.Write(0x5000, sample.data(), static_cast<std::uint32_t>(sample.size()));
  v.KeyOn(2);
  for (int i = 0; i < 100; ++i) v.Refresh();
  CHECK(v.Playing(2, &at, &start) && at >= 0x5000 && at < 0x5000 + 100 * 16);
  v.KeyOff(2);
  v.Refresh();
  CHECK(v.Playing(2, &at, &start));
  v.Refresh();
  CHECK(!v.Playing(2, &at, &start));
}

MINITEST_MAIN()
