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

// The same recording as the builds before format 2 wrote it: their magic, and a checksum that stops before the end line.
std::string OldFormat(const Recording& r, std::uint64_t end) {
  const std::string now = Serialize(r);
  const std::string body = kOldMagic + now.substr(std::strlen(kMagic), now.rfind("\nend ") + 1 - std::strlen(kMagic));
  return body + "end " + std::to_string(end) + " " + Hex(Fnv(body.data(), body.size())) + "\n";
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
  CHECK(!Parse("", r, error) && error.find("empty") != std::string::npos);
  CHECK(!Parse(std::string(kMagic) + "\n", r, error));
  CHECK(!Parse(std::string(kOldMagic) + "\n", r, error));
  for (std::size_t n = 0; n < text.size(); ++n) CHECK(!Parse(std::string_view(text).substr(0, n), r, error));  // cut anywhere
}

TEST(the_end_number_is_inside_the_checksum) {
  std::string text = Serialize(Sample()), error;
  Recording r;
  CHECK(Parse(text, r, error) && r.format == 2);
  text.replace(text.find("\nend 600 "), 9, "\nend 601 ");
  CHECK(!Parse(text, r, error) && error.find("checksum") != std::string::npos);
  std::string renamed = Serialize(Sample());
  renamed.replace(0, 8, kOldMagic);  // cannot pass a new file off as an old one to drop the protection
  CHECK(!Parse(renamed, r, error));
}

TEST(an_old_recording_loads_and_its_end_cannot_fake_a_pass) {
  std::string error;
  Recording r;
  CHECK(Parse(OldFormat(Sample(), 600), r, error));
  CHECK(r.format == 1 && r.end == 600 && r.checks == Sample().checks);
  std::string lowered = OldFormat(Sample(), 600);
  lowered.replace(lowered.find("\nend 600 "), 9, "\nend 29 ");  // below the last check (30): refused
  CHECK(!Parse(lowered, r, error) && error.find("before the last check") != std::string::npos);
  std::string raised = OldFormat(Sample(), 600);
  raised.replace(raised.find("\nend 600 "), 9, "\nend 900 ");  // loads, but the run does not get there
  CHECK(Parse(raised, r, error));
  Tally t{r.checks.size(), r.end};
  Compare(t, 30, r.checks[30], r.checks[30]);
  t.last = 600;
  CHECK(Decide(t, Require::All, "").exit == kExitEndedEarly);
}

TEST(a_check_without_state_values_is_refused) {
  Recording s = Sample(), r;
  std::string error;
  s.checks[60] = {};
  CHECK(!Parse(Serialize(s), r, error));
  s.checks[60] = {{"ram", 1}};
  CHECK(!Parse(Serialize(s), r, error) && error.find("without state") != std::string::npos);
}

TEST(a_recording_with_no_checks_compares_nothing) {
  Recording s = Sample(), r;
  std::string error;
  s.checks.clear();
  CHECK(Parse(Serialize(s), r, error));
  Tally t{r.checks.size(), r.end};
  t.last = r.end;
  const Verdict v = Decide(t, Require::All, "");
  CHECK(v.exit == kExitNothingCompared && v.line.find("nothing was compared") != std::string::npos);
  CHECK(!v.line.starts_with("OK"));
  CHECK(Decide(t, Require::State, "").exit == kExitNothingCompared);
}

TEST(the_verdict_keeps_state_and_ram_apart) {
  const Values recorded = {{"rng", 1}, {"car0", 2}, {"ram", 3}};
  const Values ramDiffers = {{"rng", 1}, {"car0", 2}, {"ram", 4}};
  const Values stateDiffers = {{"rng", 9}, {"car0", 2}, {"ram", 3}};
  Tally t{2, 60};
  Differences d = Compare(t, 30, recorded, recorded);
  CHECK(d.state.empty() && d.ram.empty());
  d = Compare(t, 60, recorded, ramDiffers);
  CHECK(d.state.empty() && !d.ram.empty());
  t.last = 60;
  Verdict v = Decide(t, Require::All, "");  // strict by default
  CHECK(v.exit == kExitMismatch && v.line.find("game state equal, RAM differs from refresh 60") != std::string::npos);
  v = Decide(t, Require::State, "");
  CHECK(v.exit == kExitOk && v.line.starts_with("OK: ") && v.line.find("RAM differs from refresh 60") != std::string::npos);

  Tally u{1, 30};
  d = Compare(u, 30, recorded, stateDiffers);
  CHECK(!d.state.empty() && d.ram.empty());
  u.last = 30;
  CHECK(Decide(u, Require::All, "").exit == kExitMismatch);
  v = Decide(u, Require::State, "");
  CHECK(v.exit == kExitMismatch && v.line.find("game state differs from refresh 30") != std::string::npos);

  Tally w{1, 30};
  Compare(w, 30, {{"rng", 1}}, recorded);
  w.last = 30;
  v = Decide(w, Require::All, "");  // no RAM compared: never a pass when everything is required
  CHECK(v.exit == kExitRefused && v.line.find("no RAM hash") != std::string::npos && !v.line.starts_with("OK"));
  v = Decide(w, Require::State, "");
  CHECK(v.exit == kExitOk && v.line.find("RAM not compared") != std::string::npos);
}

TEST(a_recording_without_a_ram_hash_in_every_check_cannot_meet_the_strict_requirement) {
  Recording r = Sample();  // its one check holds the hash
  CHECK(RamRefusal(r, Require::All).empty());
  r.checks[60] = {{"rng", 1}};
  CHECK(RamRefusal(r, Require::All).find("no RAM hash") != std::string::npos);
  CHECK(RamRefusal(r, Require::State).empty());
  Tally t{2, 60};  // a hash in only one of the two
  Compare(t, 30, {{"rng", 1}, {"ram", 2}}, {{"rng", 1}, {"ram", 2}});
  Compare(t, 60, {{"rng", 1}}, {{"rng", 1}});
  t.last = 60;
  CHECK(Decide(t, Require::All, "").exit == kExitRefused);
}

TEST(each_failure_has_its_own_exit_code) {
  Tally t{3, 90};
  CHECK(Decide(t, Require::All, "").exit == kExitNothingCompared);  // stopped before the first check
  Compare(t, 30, {{"rng", 1}}, {{"rng", 1}});
  t.last = 45;  // the time limit
  Verdict v = Decide(t, Require::All, "");
  CHECK(v.exit == kExitEndedEarly && v.line.find("1 of 3 checks") != std::string::npos);
  t.compared = 3;  // every check, but not up to the end
  CHECK(Decide(t, Require::All, "").exit == kExitEndedEarly);
  t.compared = 2;  // the end reached with a check missed
  t.last = 90;
  CHECK(Decide(t, Require::All, "").exit == kExitEndedEarly);
  t.compared = t.ramChecks = 3;
  CHECK(Decide(t, Require::All, "").exit == kExitOk);
  CHECK(Decide(t, Require::All, "bad file").exit == kExitRefused);
  const int codes[] = {kExitMismatch, kExitRefused, kExitEndedEarly, kExitNothingCompared, kExitRecordFailed};
  for (int i = 0; i < 5; ++i) {
    CHECK(codes[i] > 8);  // the game's other exit codes end there
    for (int j = i + 1; j < 5; ++j) CHECK(codes[i] != codes[j]);
  }
}

TEST(the_requirement_word) {
  Require r = Require::State;
  CHECK(ParseRequire("", r) && r == Require::All);
  CHECK(ParseRequire("state", r) && r == Require::State);
  CHECK(ParseRequire("all", r) && r == Require::All);
  CHECK(!ParseRequire("State ", r) && !ParseRequire("ram", r));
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
