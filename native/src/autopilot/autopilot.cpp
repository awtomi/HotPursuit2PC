// TEST-ONLY autopilot (ADR 0049): the script, the driver and the game joined. See autopilot.h.
#include "autopilot.h"

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <memory>

#include "drive.h"
#include "road.h"
#include "script.h"
#include "session.h"

namespace autopilot {
namespace {

// tools/check-no-autopilot.cmake looks for this in the executable: it must be in a test build and in no other.
constexpr char kMarker[] = "HP2-AUTOPILOT-TEST-ONLY";

struct State {
  Script script;
  Driver driver;
  Line line;
  std::FILE* inputs = nullptr;  // one row per change of what is pressed: enough to replay a run later
  std::uint16_t lastButtons = 0;
  std::uint8_t lastStick = 0x7F;
  std::uint64_t driven = 0;
  int stucks = 0, spins = 0, offRoads = 0, laps = 0;
  bool finished = false;
};
std::unique_ptr<State> g_state;
bool g_looked = false;

void Say(const Host& host, const char* format, ...) {
  char text[600];
  va_list args;
  va_start(args, format);
  std::vsnprintf(text, sizeof text, format, args);
  va_end(args);
  const std::string line = std::string("autopilot: ") + text;
  host.log(line);
  // the step lines the route test reads are part of a recording (session.h)
  for (const char* key : {"begin ", "end ", "done ", "FAIL "})
    if (std::string_view(text).starts_with(key)) replay::Mark("L " + line);
}

void Start(const Host& host) {
  const char* file = std::getenv("HP2_AUTOPILOT");
  if (!file || !*file) return;
  auto state = std::make_unique<State>();
  std::string text;
  if (std::FILE* f = nullptr; fopen_s(&f, file, "rb") == 0 && f) {
    char buffer[4096];
    for (std::size_t n; (n = std::fread(buffer, 1, sizeof buffer, f)) > 0;) text.append(buffer, n);
    std::fclose(f);
  }
  std::vector<Command> commands;
  std::string error;
  if (text.empty() || !ParseScript(text, commands, error)) {
    Say(host, "FAIL step start: script %s: %s", file, text.empty() ? "cannot be read" : error.c_str());
    state->finished = true;
  } else {
    Say(host, "on (%s), script %s, %zu commands", kMarker, file, commands.size());
    state->script = Script(std::move(commands));
    if (_wfopen_s(&state->inputs, (host.data / L"autopilot-input.csv").c_str(), L"w") == 0 && state->inputs)
      std::fprintf(state->inputs, "vblank,screen,race,buttons,stick_x,who,x,y,kmh,along_m,off_m,limit_kmh,mode\n");
  }
  g_state = std::move(state);
}

bool ReadCar(const Ram& ram, CarState& car) {
  car.x = ram.Read<float>(kPosition);
  car.y = ram.Read<float>(kPosition + 4);
  car.z = ram.Read<float>(kPosition + 8);
  car.vx = ram.Read<float>(kVelocity);
  car.vy = ram.Read<float>(kVelocity + 4);
  const float fx = -ram.Read<float>(kSide + 4), fy = ram.Read<float>(kSide), len = std::hypot(fx, fy);
  if (!(len > 0.3f) || !std::isfinite(car.x) || !std::isfinite(car.y)) return false;
  car.fx = fx / len;
  car.fy = fy / len;
  return true;
}

void BuildRoute(const Host& host, State& s, const Ram& ram) {
  std::string report;
  s.driver.Reset();
  s.stucks = s.spins = s.offRoads = s.laps = 0;
  if (BuildLine(ram, s.line, report)) {
    Say(host, "route: %s", report.c_str());
  } else {
    s.line = Line{};
    Say(host, "FAIL step %s: route: %s", s.script.Step().empty() ? "route" : s.script.Step().c_str(), report.c_str());
    s.finished = true;
  }
}

void Event(const Host& host, State& s, const Frame& frame, const Ram& ram, const Command& c) {
  const auto vblank = static_cast<unsigned long long>(frame.vblank);
  switch (c.verb) {
    case Verb::Begin: Say(host, "begin %s vblank %llu", c.name.c_str(), vblank); break;
    case Verb::End:
      Say(host, "end %s vblank %llu stuck %d spun %d offroad %d start-crossings %d", c.name.c_str(), vblank, s.driver.Stucks(), s.driver.Spins(), s.driver.OffRoads(), s.driver.Laps());
      break;
    case Verb::Shot:
      host.shot((host.data / ("shot_" + c.name + ".bmp")).string());
      replay::Mark("S " + c.name);
      break;
    case Verb::Route: BuildRoute(host, s, ram); break;
    case Verb::Log: Say(host, "%s (vblank %llu)", c.name.c_str(), vblank); break;
    case Verb::Dump: {
      std::filesystem::path path(c.name);
      if (path.is_relative()) replay::Mark("D " + replay::Hex(c.address) + " " + std::to_string(c.bytes) + " " + c.name);
      if (path.is_relative()) path = host.data / path;
      if (std::FILE* f = nullptr; _wfopen_s(&f, path.c_str(), L"wb") == 0 && f) {
        const std::size_t from = c.bytes ? (c.address & 0x1FFFFFFFu) : 0, count = c.bytes ? c.bytes : ram.size;
        if (from + count <= ram.size) std::fwrite(ram.data + from, 1, count, f);
        std::fclose(f);
      }
      break;
    }
    case Verb::Quit: Say(host, "done (vblank %llu)", vblank); break;
    default: break;
  }
}

}  // namespace

bool Finished() { return g_state && g_state->finished; }

void Apply(const Host& host, const Frame& frame, std::uint16_t& pressed, std::uint8_t* leftStickX) {
  if (!g_looked) {
    g_looked = true;
    Start(host);
  }
  if (!g_state || g_state->finished) return;
  State& s = *g_state;
  const Ram ram{frame.ram, frame.ramSize};
  const double t = static_cast<double>(frame.vblank) * 1001.0 / 60000.0;
  const ScriptOut want = s.script.Tick(t, frame.screen, frame.racing, [&](const Command& c) { Event(host, s, frame, ram, c); });
  if (s.script.Failed()) Say(host, "FAIL step %s: %s", s.script.Step().empty() ? "start" : s.script.Step().c_str(), s.script.Failure().c_str());
  if (s.script.Done()) s.finished = true;

  std::uint16_t buttons = want.buttons;
  std::uint8_t stick = 0x7F;
  bool steering = false;
  CarState car;
  Controls c;
  if (want.who != Who::Script && frame.racing && !s.finished && ReadCar(ram, car)) {
    if (s.line.p.empty()) BuildRoute(host, s, ram);
    if (!s.line.p.empty()) {
      steering = true;
      if (want.who == Who::Driver) {
        c = s.driver.Step(s.line, car);
        stick = StickByte(c.left);
        if (c.throttle) buttons |= 0x4000;
        if (c.brake) buttons |= 0x8000;
        if (s.driver.Stucks() != s.stucks)
          Say(host, "stuck at %.0f m (%d): reversing (vblank %llu)", s.driver.Along(), s.driver.Stucks(), static_cast<unsigned long long>(frame.vblank));
        if (s.driver.Spins() != s.spins) Say(host, "facing the wrong way at %.0f m: turning round", s.driver.Along());
        if (s.driver.Laps() != s.laps) Say(host, "passed the start of the line, %d (vblank %llu)", s.driver.Laps(), static_cast<unsigned long long>(frame.vblank));
        s.stucks = s.driver.Stucks();
        s.spins = s.driver.Spins();
        s.laps = s.driver.Laps();
        if (++s.driven % 600 == 1)
          Say(host, "at %.0f of %.0f m, %.0f km/h (limit %.0f), %.0f m off the line", s.driver.Along(), s.line.Length(), std::hypot(car.vx, car.vy) * 3.6f,
              s.driver.Limit() * 3.6f, s.driver.Off());
      } else {  // park: brake to a standstill (brake held at rest would reverse)
        const float forward = car.vx * car.fx + car.vy * car.fy;
        if (forward > 1.5f) buttons |= 0x8000;
        if (forward < -1.5f) buttons |= 0x4000;
        s.driver.Rest();
      }
    }
  } else {
    s.driver.Rest();
  }
  pressed = static_cast<std::uint16_t>(pressed | buttons);
  if (steering) *leftStickX = stick;
  if (s.inputs && (buttons != s.lastButtons || stick != s.lastStick)) {
    // (the columns after "who" are not input: where the car was, to find out why a run went wrong)
    std::fprintf(s.inputs, "%llu,%s,%d,%04X,%02X,%d,%.1f,%.1f,%.0f,%.0f,%.1f,%.0f,%d\n", static_cast<unsigned long long>(frame.vblank), frame.screen, frame.racing ? 1 : 0,
                 buttons, stick, static_cast<int>(want.who), car.x, car.y, std::hypot(car.vx, car.vy) * 3.6f, s.driver.Along(), s.driver.Off(), s.driver.Limit() * 3.6f,
                 static_cast<int>(c.mode));
    s.lastButtons = buttons;
    s.lastStick = stick;
  }
  if (s.finished && s.inputs) {
    std::fclose(s.inputs);
    s.inputs = nullptr;
  }
}

}  // namespace autopilot
