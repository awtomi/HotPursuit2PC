// TEST-ONLY autopilot (ADR 0049): the script that says what to do when. Pure: the screen's name, the race flag and the time
// in, the buttons to press and the events to act on out. One command per line, '#' starts a comment:
//
//   wait [<condition>] [timeout <s>]          nothing pressed
//   press <buttons> [until <condition>] [timeout <s>]
//                                             one press of 0.15 s; with "until", again every 4 s while the condition is false
//   hold <buttons> until <condition> [timeout <s>]
//   drive until <condition> [timeout <s>]     the driver (drive.h) has the pad
//   park until <condition> [timeout <s>]      brake to a standstill and stay
//   arrest [timeout <s>]                      stand for 30 s, drive for 30 s, and so on until race off: the police's arrest
//                                             (standing alone does not do it when no pursuit has started yet)
//   begin <step> | end <step> | shot <name> | route | log <text> | quit
//   altenter                                  Alt+Enter's message to the game's own window (no real key), and a log line with the window
//   dump <file> [<address hex> <bytes>]        guest memory (all of it without the range) into the run's data folder
//
//   <condition>:  time <s>  |  screen "<name>"  |  race on  |  race off  |  menu
//                 (race off: not driving, which a pause and an arrest's camera also are; menu: a screen of the game that is not
//                 the pause menu, so the event is over)
//   <buttons>:    cross circle square triangle start select up down left right l1 r1 l2 r2, joined by '+'
//
// A condition not met within its timeout (default 60 s; for "time", none) fails the step that is open and ends the script.
#pragma once

#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace autopilot {

enum class Verb { Wait, Press, Hold, Drive, Park, Arrest, Begin, End, Shot, Route, Dump, Log, AltEnter, Quit };
enum class Until { None, Time, Screen, RaceOn, RaceOff, Menu };

struct Command {
  Verb verb = Verb::Wait;
  Until until = Until::None;
  double seconds = 0;  // Until::Time
  double timeout = 60;
  std::uint16_t buttons = 0;
  std::uint32_t address = 0, bytes = 0;  // dump: the range (bytes 0: everything)
  std::string text;  // screen name, step name, file name or log text
  std::string name;  // the step / shot / file / log argument
  int line = 0;
};

inline std::uint16_t ButtonBit(std::string_view name) {
  static constexpr struct {
    const char* name;
    std::uint16_t bit;
  } kButtons[] = {{"select", 0x0001}, {"start", 0x0008}, {"up", 0x0010},       {"right", 0x0020},  {"down", 0x0040},  {"left", 0x0080}, {"l2", 0x0100},
                  {"r2", 0x0200},     {"l1", 0x0400},    {"r1", 0x0800},       {"triangle", 0x1000}, {"circle", 0x2000}, {"cross", 0x4000}, {"square", 0x8000}};
  for (const auto& b : kButtons)
    if (name == b.name) return b.bit;
  return 0;
}

// The words of a line; a quoted part is one word.
inline std::vector<std::string> Words(std::string_view line) {
  std::vector<std::string> words;
  for (std::size_t i = 0; i < line.size();) {
    if (line[i] == ' ' || line[i] == '\t' || line[i] == '\r') {
      ++i;
      continue;
    }
    if (line[i] == '#') break;
    if (line[i] == '"') {
      const std::size_t end = line.find('"', i + 1);
      words.emplace_back(line.substr(i + 1, end == std::string_view::npos ? std::string_view::npos : end - i - 1));
      i = end == std::string_view::npos ? line.size() : end + 1;
      continue;
    }
    const std::size_t end = line.find_first_of(" \t\r", i);
    words.emplace_back(line.substr(i, end == std::string_view::npos ? std::string_view::npos : end - i));
    i = end == std::string_view::npos ? line.size() : end;
  }
  return words;
}

// false with `error` set on the first line that cannot be read.
inline bool ParseScript(std::string_view text, std::vector<Command>& out, std::string& error) {
  out.clear();
  int number = 0;
  for (std::size_t from = 0; from < text.size();) {
    std::size_t end = text.find('\n', from);
    if (end == std::string_view::npos) end = text.size();
    const std::vector<std::string> w = Words(text.substr(from, end - from));
    from = end + 1;
    ++number;
    if (w.empty()) continue;
    const auto bad = [&](const char* why) {
      error = "line " + std::to_string(number) + ": " + why;
      return false;
    };
    Command c;
    c.line = number;
    std::size_t i = 1;
    const std::string& v = w[0];
    if (v == "wait") c.verb = Verb::Wait;
    else if (v == "press") c.verb = Verb::Press;
    else if (v == "hold") c.verb = Verb::Hold;
    else if (v == "drive") c.verb = Verb::Drive;
    else if (v == "park") c.verb = Verb::Park;
    else if (v == "arrest") c.verb = Verb::Arrest, c.until = Until::RaceOff;
    else if (v == "begin") c.verb = Verb::Begin;
    else if (v == "end") c.verb = Verb::End;
    else if (v == "shot") c.verb = Verb::Shot;
    else if (v == "route") c.verb = Verb::Route;
    else if (v == "dump") c.verb = Verb::Dump;
    else if (v == "log") c.verb = Verb::Log;
    else if (v == "altenter") c.verb = Verb::AltEnter;
    else if (v == "quit") c.verb = Verb::Quit;
    else return bad("unknown command");
    if (c.verb == Verb::Press || c.verb == Verb::Hold) {
      if (i >= w.size()) return bad("no button");
      for (std::size_t a = 0; a <= w[i].size();) {
        std::size_t b = w[i].find('+', a);
        if (b == std::string::npos) b = w[i].size();
        const std::uint16_t bit = ButtonBit(std::string_view(w[i]).substr(a, b - a));
        if (!bit) return bad("unknown button");
        c.buttons = static_cast<std::uint16_t>(c.buttons | bit);
        a = b + 1;
      }
      ++i;
    }
    if (c.verb == Verb::Begin || c.verb == Verb::End || c.verb == Verb::Shot || c.verb == Verb::Dump || c.verb == Verb::Log) {
      if (i >= w.size()) return bad("no argument");
      c.name = w[i++];
      while (c.verb == Verb::Log && i < w.size()) c.name += " " + w[i++];
      if (c.verb == Verb::Dump && i + 1 < w.size()) {
        c.address = static_cast<std::uint32_t>(std::strtoul(w[i].c_str(), nullptr, 16));
        c.bytes = static_cast<std::uint32_t>(std::strtoul(w[i + 1].c_str(), nullptr, 10));
        if (!c.bytes) return bad("empty range");
        i += 2;
      }
    }
    while (i < w.size()) {
      if (w[i] == "until") {
        ++i;
        continue;
      }
      if (w[i] != "menu" && i + 1 >= w.size()) return bad("unfinished condition");
      if (w[i] == "timeout") {
        c.timeout = std::atof(w[i + 1].c_str());
      } else if (w[i] == "time") {
        c.until = Until::Time;
        c.seconds = std::atof(w[i + 1].c_str());
      } else if (w[i] == "screen") {
        c.until = Until::Screen;
        c.text = w[i + 1];
      } else if (w[i] == "menu") {
        c.until = Until::Menu;
        ++i;
        continue;
      } else if (w[i] == "race" && w[i + 1] == "on") {
        c.until = Until::RaceOn;
      } else if (w[i] == "race" && w[i + 1] == "off") {
        c.until = Until::RaceOff;
      } else {
        return bad("unknown condition");
      }
      i += 2;
    }
    if ((c.verb == Verb::Hold || c.verb == Verb::Drive || c.verb == Verb::Park || c.verb == Verb::Wait) && c.until == Until::None) return bad("no condition");
    out.push_back(std::move(c));
  }
  return true;
}

enum class Who { Script, Driver, Park };

struct ScriptOut {
  Who who = Who::Script;
  std::uint16_t buttons = 0;
};

class Script {
 public:
  explicit Script(std::vector<Command> commands = {}) : c_(std::move(commands)) {}
  bool Done() const { return done_; }
  bool Failed() const { return !failure_.empty(); }
  const std::string& Failure() const { return failure_; }
  const std::string& Step() const { return step_; }  // the open step, or ""

  // One refresh. `t`: seconds of game time. Commands that take no time (begin, shot, ...) are reported through `event`, in order.
  template <class Event>
  ScriptOut Tick(double t, std::string_view screen, bool racing, Event&& event) {
    ScriptOut out;
    while (!done_) {
      if (at_ >= c_.size()) {
        done_ = true;
        break;
      }
      const Command& c = c_[at_];
      if (started_ < 0) started_ = t;
      const double age = t - started_;
      switch (c.verb) {
        case Verb::Begin:
          step_ = c.name;
          event(c);
          Next();
          continue;
        case Verb::End:
          event(c);
          step_.clear();
          Next();
          continue;
        case Verb::Quit:
          event(c);
          done_ = true;
          return out;
        case Verb::Shot:
        case Verb::Route:
        case Verb::Dump:
        case Verb::Log:
        case Verb::AltEnter:
          event(c);
          Next();
          continue;
        default:
          break;
      }
      const bool met = c.until == Until::Time     ? age >= c.seconds
                       : c.until == Until::Screen ? screen == c.text
                       : c.until == Until::RaceOn ? racing
                       : c.until == Until::RaceOff ? !racing
                       : c.until == Until::Menu    ? !racing && !screen.empty() && !screen.starts_with("Pause")
                                                   : false;
      const bool single = c.verb == Verb::Press && c.until == Until::None;
      if ((met && !(c.verb == Verb::Press && age < 0.5 && pressed_)) || (single && age >= 0.5)) {
        Next();
        continue;
      }
      if (c.until != Until::Time && !single && age >= c.timeout) {
        failure_ = "line " + std::to_string(c.line) + ": nothing came of it within " + std::to_string(static_cast<int>(c.timeout)) + " s (screen \"" +
                   std::string(screen) + "\", race " + (racing ? "on" : "off") + ")";
        done_ = true;
        break;
      }
      if (c.verb == Verb::Drive) out.who = Who::Driver;
      if (c.verb == Verb::Park) out.who = Who::Park;
      if (c.verb == Verb::Arrest) out.who = age - 60.0 * static_cast<int>(age / 60.0) < 30.0 ? Who::Park : Who::Driver;
      if (c.verb == Verb::Hold) out.buttons = c.buttons;
      if (c.verb == Verb::Press) {
        const double phase = single ? age : age - 4.0 * static_cast<int>(age / 4.0);
        if (phase < 0.15) {
          out.buttons = c.buttons;
          pressed_ = true;
        }
      }
      break;
    }
    return out;
  }

 private:
  void Next() {
    ++at_;
    started_ = -1;
    pressed_ = false;
  }
  std::vector<Command> c_;
  std::size_t at_ = 0;
  double started_ = -1;
  bool done_ = false, pressed_ = false;
  std::string failure_, step_;
};

}  // namespace autopilot
