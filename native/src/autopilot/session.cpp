// TEST-ONLY recording and replay (ADR 0050). See session.h.
#include "session.h"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <set>

#include "hp2_build_id.h"  // HP2_BUILD_COMMIT, made at every build (tools/build-id.cmake)

namespace replay {
namespace {

struct Session {
  bool recording = false, lockstep = true, ramHash = false, keep = false, started = false, finished = false;
  std::filesystem::path file;
  Recording r;
  Pad pad;  // the pad in force
  std::uint64_t every = 30, last = 0;
  Require require = Require::All;
  std::string refused;  // why the replay was not accepted, "" while it is
  Tally tally;
  std::set<std::uint64_t> dumps;  // HP2_REPLAY_DUMP: refreshes whose RAM goes into the data folder
  std::set<std::string> differed;  // the values that have differed
};
std::unique_ptr<Session> g_session;

void Say(const autopilot::Host& host, const char* format, ...) {
  char text[900];
  va_list args;
  va_start(args, format);
  std::vsnprintf(text, sizeof text, format, args);
  va_end(args);
  host.log(std::string("replay: ") + text);
}

std::string Env(const char* name) {
  const char* e = std::getenv(name);
  return e ? e : "";
}

bool ReadFile(const std::filesystem::path& path, std::string& out) {
  std::FILE* f = nullptr;
  if (_wfopen_s(&f, path.c_str(), L"rb") != 0 || !f) return false;
  char buffer[65536];
  for (std::size_t n; (n = std::fread(buffer, 1, sizeof buffer, f)) > 0;) out.append(buffer, n);
  std::fclose(f);
  return true;
}

// False: not opened, or not all of it written (a full disk may only show at the close).
bool WriteBytes(const std::filesystem::path& path, const void* data, std::size_t size) {
  std::FILE* f = nullptr;
  if (_wfopen_s(&f, path.c_str(), L"wb") != 0 || !f) return false;
  const bool wrote = std::fwrite(data, 1, size, f) == size;
  return std::fclose(f) == 0 && wrote;
}

// A mark of the recording, acted out: the autopilot is off while replaying, its step lines and pictures come from here.
void Act(const autopilot::Host& host, const PadFrame& frame, const std::string& mark) {
  if (mark.size() < 3) return;
  const std::string rest = mark.substr(2);
  if (mark[0] == 'L') {
    host.log(rest);
  } else if (mark[0] == 'S') {
    host.shot((host.data / ("shot_" + rest + ".bmp")).string());
  } else if (mark[0] == 'D') {
    unsigned address = 0, bytes = 0;
    int at = 0;
    if (sscanf_s(rest.c_str(), "%x %u %n", &address, &bytes, &at) != 2 || !at) return;
    const std::string name = rest.substr(static_cast<std::size_t>(at));
    if (name.find_first_of("/\\:") != std::string::npos) return;  // (a recording writes into the run's data folder only)
    const std::size_t from = bytes ? (address & 0x1FFFFFFFu) : 0, count = bytes ? bytes : frame.ramSize;
    if (from + count <= frame.ramSize) WriteBytes(host.data / name, frame.ram + from, count);
  }
}

}  // namespace

bool Start(const autopilot::Host& host) {
  const std::string record = Env("HP2_RECORD"), play = Env("HP2_REPLAY");
  if (record.empty() && play.empty()) return false;
  auto s = std::make_unique<Session>();
  s->recording = play.empty();
  s->file = s->recording ? record : play;
  s->lockstep = Env("HP2_LOCKSTEP") != "0";
  s->ramHash = Env("HP2_RAMHASH") == "1";
  s->keep = Env("HP2_REPLAY_KEEP") == "1";
  if (const std::string e = Env("HP2_CHECK_EVERY"); !e.empty()) s->every = std::max(1ull, std::strtoull(e.c_str(), nullptr, 10));
  const std::string d = Env("HP2_REPLAY_DUMP");
  for (std::size_t i = 0; i < d.size();) {
    s->dumps.insert(std::strtoull(d.c_str() + i, nullptr, 10));
    const std::size_t comma = d.find(',', i);
    i = comma == std::string::npos ? d.size() : comma + 1;
  }
  if (!s->recording) {
    std::string text, error;
    if (!ParseRequire(Env("HP2_REPLAY_REQUIRE"), s->require)) error = "HP2_REPLAY_REQUIRE is neither 'all' nor 'state'";
    else if (!ReadFile(s->file, text)) error = "the file cannot be read";
    if (error.empty() && Parse(text, s->r, error)) {
      s->every = std::max(1ull, std::strtoull(s->r.set["check"].c_str(), nullptr, 10));
      s->ramHash = s->r.set["ramhash"] == "1";
      s->tally.total = s->r.checks.size();
      s->tally.end = s->r.end;
      if ((s->r.set["lockstep"] == "1") != s->lockstep) error = "recorded with another clock (HP2_LOCKSTEP)";
      if (s->r.format == 1) Say(host, "old format: end not protected");
      if (error.empty()) error = RamRefusal(s->r, s->require);
    }
    if (!error.empty()) s->refused = s->file.string() + ": " + error;
    // (a refused file, or one with nothing to compare, stops at the first pad poll; Finish gives the verdict)
    if (!error.empty() || s->r.checks.empty()) s->finished = true;
  } else if (std::error_code ec; std::filesystem::exists(s->file, ec)) {
    // never over an older recording: one cut short would leave it there for a replay to pass against
    s->refused = s->file.string() + ": the file already exists, record to a new one";
    s->finished = true;
  }
  if (!s->finished)
    Say(host, "%s %s, %s clock", s->recording ? "recording to" : "replaying", s->file.string().c_str(), s->lockstep ? "virtual" : "PC");
  const bool lockstep = s->lockstep;
  g_session = std::move(s);
  return lockstep;
}

std::string Poll(const autopilot::Host& host, const PadFrame& frame, Pad& pad) {
  if (!g_session) return "";
  Session& s = *g_session;
  if (s.finished) return s.recording ? "recording: not possible (see the log)" : "replay: not possible (see the log)";
  const std::uint64_t at = frame.vblank;
  if (!s.started) {
    s.started = true;
    char speed[32];
    std::snprintf(speed, sizeof speed, "%.2f", frame.speed);
    if (s.recording) {
      s.r.set["build"] = HP2_BUILD_COMMIT;
      s.r.set["fps"] = frame.sixty ? "60" : "30";
      s.r.set["speed"] = speed;
      s.r.set["lockstep"] = s.lockstep ? "1" : "0";
      s.r.set["check"] = std::to_string(s.every);
      s.r.set["ramhash"] = s.ramHash ? "1" : "0";
      s.r.set["res"] = Env("HP2_RES");
      s.r.set["aspect"] = Env("HP2_ASPECT");
      s.r.set["units"] = Env("HP2_UNITS");
    } else {
      Say(host, "recorded by build %s at %s FPS, %zu pad changes, %zu checks, ends at vblank %llu; this build %s", s.r.set["build"].c_str(),
          s.r.set["fps"].c_str(), s.r.pads.size(), s.r.checks.size(), static_cast<unsigned long long>(s.r.end), HP2_BUILD_COMMIT);
      if (s.r.set["fps"] != (frame.sixty ? "60" : "30")) {
        s.finished = true;
        s.refused = "recorded at " + s.r.set["fps"] + " FPS, this run is at another frame rate";
        return "replay: wrong frame rate";
      }
    }
  }
  s.last = at;
  const autopilot::Ram ram{frame.ram, frame.ramSize};
  const auto state = [&] {
    Values v = State(ram, frame.screen);
    if (s.ramHash) v.emplace_back("ram", HashRam(frame.ram, frame.ramSize));
    return v;
  };
  if (s.dumps.count(at)) WriteBytes(host.data / ("ram_" + std::to_string(at) + ".bin"), frame.ram, frame.ramSize);
  if (s.recording) {
    if (s.r.pads.empty() || !(pad == s.pad)) s.r.pads[at] = s.pad = pad;
    if (at % s.every == 0) s.r.checks[at] = state();
    s.r.end = at;
    return "";
  }
  if (const auto it = s.r.pads.find(at); it != s.r.pads.end()) s.pad = it->second;
  pad = s.pad;
  for (auto [m, end] = s.r.marks.equal_range(at); m != end; ++m) Act(host, frame, m->second);
  if (const auto it = s.r.checks.find(at); it != s.r.checks.end()) {
    const Values now = state();
    const Differences d = Compare(s.tally, at, it->second, now);
    if (!d.state.empty() || !d.ram.empty()) {
      // the first mismatch of the state and of the RAM; with HP2_REPLAY_KEEP=1 also the first of every further value
      bool news = false;
      for (const auto& [name, v] : it->second)
        if (!Difference({{name, v}}, now).empty()) news = s.differed.insert(name).second || news;
      if (news)
        Say(host, "MISMATCH at vblank %llu, loop %u (check %llu): %s%s%s", static_cast<unsigned long long>(at),
            ram.Read<std::uint32_t>(kLoopCounter), static_cast<unsigned long long>(s.tally.compared), d.state.c_str(),
            d.state.empty() || d.ram.empty() ? "" : "; ", d.ram.c_str());
      // a RAM difference alone does not stop the run: whether the game state stays equal to the end is worth knowing
      if (!d.state.empty() && !s.keep) return "replay: the state differs from the recorded one";
    }
  }
  if (at >= s.r.end) return "replay: the recording has ended";
  return "";
}

void Mark(const std::string& text) {
  if (g_session && g_session->recording && !g_session->finished && g_session->started) g_session->r.marks.emplace(g_session->last + 1, text);
}

int Finish(const autopilot::Host& host) {
  if (!g_session) return kExitOk;
  Session& s = *g_session;
  int exit = kExitOk;
  if (s.recording) {
    std::string why = s.refused;
    if (why.empty() && !s.started) why = "the pad was never polled, nothing was recorded";
    if (why.empty()) {
      for (auto m = s.r.marks.upper_bound(s.r.end); m != s.r.marks.end(); m = s.r.marks.erase(m)) s.r.marks.emplace(s.r.end, m->second);
      const std::string text = Serialize(s.r);
      if (WriteBytes(s.file, text.data(), text.size()))
        Say(host, "recorded %zu pad changes, %zu checks, %llu vblanks, %zu bytes", s.r.pads.size(), s.r.checks.size(),
            static_cast<unsigned long long>(s.r.end), text.size());
      else
        why = s.file.string() + ": cannot be written";
    }
    if (!why.empty()) {
      Say(host, "recording FAILED: %s", why.c_str());
      exit = kExitRecordFailed;
    }
  } else {  // also when the pad was never polled: a replay always ends with a verdict
    s.tally.last = s.last;
    const Verdict v = Decide(s.tally, s.require, s.refused);
    Say(host, "%s", v.line.c_str());
    exit = v.exit;
  }
  s.finished = true;
  return exit;
}

}  // namespace replay
