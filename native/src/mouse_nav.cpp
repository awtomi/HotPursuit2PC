// Mouse control of the game's menus: the state machine (see mouse_nav.h). The window thread hands over mouse events, the GS
// thread the menu layout of each drawn frame, and the EE thread (PadPoll, once per vertical blank) turns the two into pad presses.
#include "mouse_nav.h"

#include <windows.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <vector>

#include "present.h"

namespace mousenav {
namespace {

std::atomic<bool> g_setting{true};  // "Mouse in game menus"
const bool g_envOff = [] { const char* e = std::getenv("HP2_MOUSE_NAV"); return e && *e && std::atoi(e) == 0; }();
const bool g_log = std::getenv("HP2_NAV_LOG") != nullptr;

// window thread -> EE thread
std::atomic<bool> g_cursorHidden{false};
std::atomic<int> g_px{-1}, g_py{-1};
std::atomic<unsigned> g_moveSeq{0};
std::atomic<int> g_clickL{0}, g_clickR{0}, g_wheel{0};
std::atomic<unsigned long long> g_lastEvent{0};  // GetTickCount64 of the last real mouse event

// GS thread -> EE thread
struct Snapshot {
  Layout layout;
  std::uint64_t frame = 0;
  bool menu = false;
  unsigned long long tick = 0;
};
std::mutex g_mutex;
Snapshot g_snap;
Orient g_orient = Orient::None;        // EE thread: the orientation of the layout being acted on
std::atomic<bool> g_holdReset{false};  // EE thread -> GS thread: a direction press was sent, the held selection is stale

// log lines (any thread), at most 200 per run
std::mutex g_logMutex;
std::vector<std::string> g_lines;
int g_logged = 0;

const char* OrientName(Orient o) { return o == Orient::Vertical ? "vertical" : o == Orient::Horizontal ? "horizontal" : "none"; }
const char* BitName(std::uint16_t b) {
  return b == kUp ? "Up" : b == kDown ? "Down" : b == kLeft ? "Left" : b == kRight ? "Right" : b == kCross ? "Cross" : b == kTriangle ? "Triangle" : "?";
}

// ---- synthetic mouse (HP2_NAV_FAKE="x,y@t;click@t;rclick@t;wheel+@t;wheel-@t", t in script seconds, x,y in the 512x448 GS frame) ----
struct FakeItem {
  enum Kind { Move, Click, RClick, WheelUp, WheelDown, Row } kind;
  float x = 0, y = 0;
  int row = 0;  // Row: the pointer goes to the middle of this row of the layout on screen (-1 the last one)
  double at = 0;
  bool done = false;
};
std::vector<FakeItem> g_fake;
bool g_fakeParsed = false;
float g_fakeX = 0, g_fakeY = 0;
bool g_fakeSet = false;

void ParseFake() {
  g_fakeParsed = true;
  const char* e = std::getenv("HP2_NAV_FAKE");
  if (!e || !*e) return;
  const std::string spec = e;
  for (std::size_t i = 0; i < spec.size();) {
    std::size_t end = spec.find(';', i);
    if (end == std::string::npos) end = spec.size();
    const std::string item = spec.substr(i, end - i);
    i = end + 1;
    const std::size_t at = item.find('@');
    if (at == std::string::npos) continue;
    FakeItem f;
    f.at = std::atof(item.c_str() + at + 1);
    const std::string what = item.substr(0, at);
    if (what == "click") f.kind = FakeItem::Click;
    else if (what == "rclick") f.kind = FakeItem::RClick;
    else if (what == "wheel+") f.kind = FakeItem::WheelUp;
    else if (what == "wheel-") f.kind = FakeItem::WheelDown;
    else if (what == "rowlast") { f.kind = FakeItem::Row; f.row = -1; }
    else if (what.compare(0, 3, "row") == 0 && what.size() > 3) { f.kind = FakeItem::Row; f.row = std::atoi(what.c_str() + 3); }
    else if (std::sscanf(what.c_str(), "%f,%f", &f.x, &f.y) == 2) f.kind = FakeItem::Move;
    else continue;
    g_fake.push_back(f);
  }
}

// ---- EE-thread state ------------------------------------------------------------------------------------------------
enum class Phase { Idle, Hold, Gap };
struct State {
  Phase phase = Phase::Idle;
  std::uint16_t bit = 0;
  int holdLeft = 0, gapLeft = 0;
  std::uint64_t releaseFrame = 0, releaseVb = 0;
  bool armed = false, hasKey = false;  // armed: the hovered row is a target; hasKey: after a stop, only a move to another row arms again
  float disarmKey = 0;
  unsigned seenMove = 0;
  std::uint64_t cancelUntil = 0;
  int steps = 0, stall = 0;
  float lastDist = 0;
  std::uint16_t lastBit = 0;
  bool haveLast = false;
  std::uint64_t navStart = 0;
  std::uint64_t pendL = 0;  // vblank of a left click waiting for its row to be selected (0 none)
  bool pendR = false;
  int wheelAcc = 0, pendWheel = 0;
  std::uint64_t wheelSince = 0;
  char screen[48] = {};
  int lastHover = -2;
} S;

float KeyOf(const Layout& l, int i) { return l.orient == Orient::Horizontal ? l.rows[i].Cx() : l.rows[i].Cy(); }
void ResetSteps() { S.steps = 0; S.stall = 0; S.haveLast = false; S.lastBit = 0; }
void Disarm(bool keepKey, float key, const char* why) {
  Logf("disarm: %s", why);
  S.armed = false;
  S.hasKey = keepKey;
  S.disarmKey = key;
  ResetSteps();
}
std::uint16_t Start(std::uint16_t bit) {
  // (the selection moves along the list's axis: what was held is stale; a wheel notch across it moves a value, not the selection)
  if ((g_orient == Orient::Vertical && (bit == kUp || bit == kDown)) || (g_orient == Orient::Horizontal && (bit == kLeft || bit == kRight))) g_holdReset = true;
  S.phase = Phase::Hold;
  S.bit = bit;
  S.holdLeft = 3;  // (this refresh is the first of four)
  return bit;
}
void ResetAll() {
  S.phase = Phase::Idle;
  S.armed = false;
  S.hasKey = false;
  S.pendL = 0;
  S.pendR = false;
  S.wheelAcc = S.pendWheel = 0;
  ResetSteps();
}

}  // namespace

void Logf(const char* fmt, ...) {
  if (!g_log) return;
  std::lock_guard<std::mutex> lock(g_logMutex);
  if (g_logged >= 2000) return;
  ++g_logged;
  char buf[400];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  g_lines.emplace_back(buf);
}
bool LogDetail() {
  static const bool on = [] { const char* e = std::getenv("HP2_NAV_LOG"); return e && std::atoi(e) >= 2; }();
  return on;
}

void SetEnabled(bool on) { g_setting = on; }
bool Enabled() { return g_setting.load() && !g_envOff; }
bool CaptureWanted() { return Enabled(); }

void OnMove(int x, int y) {
  g_px = x;
  g_py = y;
  g_lastEvent = GetTickCount64();
  ++g_moveSeq;
}
void OnButton(bool left) {
  g_lastEvent = GetTickCount64();
  (left ? g_clickL : g_clickR).fetch_add(1);
}
void OnWheel(int delta) {
  g_lastEvent = GetTickCount64();
  g_wheel.fetch_add(delta);
}
void SetCursorHidden(bool hidden) { g_cursorHidden = hidden; }

void Publish(const Layout& drawn, std::uint64_t frame, bool menu) {
  // The selected row's highlight pulses and for most frames is too dim to tell: the last selection is held while the rows are
  // the same ones, for up to 3 s since a frame that showed it.
  static Layout lastGood;
  static unsigned long long lastGoodTick = 0;
  static bool haveGood = false;
  Layout layout = drawn;
  const unsigned long long now = GetTickCount64();
  if (!menu || g_holdReset.exchange(false)) haveGood = false;
  if (!menu) {}
  else if (layout.selected >= 0 && !layout.excluded) { lastGood = layout; lastGoodTick = now; haveGood = true; }
  else if (haveGood && now - lastGoodTick <= 3000 && HoldSelection(lastGood, layout)) {
    static int lastHeld = -1;
    if (lastHeld != layout.selected) Logf("hold: selection %d kept through a dimmed highlight (%d rows drawn)", layout.selected, drawn.n);
    lastHeld = layout.selected;
  }
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_snap.layout = layout;
    g_snap.frame = frame;
    g_snap.menu = menu;
    g_snap.tick = GetTickCount64();
  }
  if (!g_log || (menu && layout.n == 0)) return;  // (log only the layouts that have rows, and when they change)
  static int lastSig = -1;
  const int sig = (menu ? 1 : 0) | (layout.n << 1) | ((layout.selected + 2) << 6) | (static_cast<int>(layout.orient) << 10) | (layout.excluded ? 1 << 13 : 0) |
                  (layout.lines << 14);
  if (sig == lastSig) return;
  lastSig = sig;
  Logf("layout: frame %llu menu %d orient %s rows %d lines %d glyphs %d selected %d excluded %d", static_cast<unsigned long long>(frame), menu ? 1 : 0, OrientName(layout.orient),
       layout.n, layout.lines, layout.glyphs, layout.selected, layout.excluded ? 1 : 0);
  for (int i = 0; i < layout.n; ++i) {
    const Row& r = layout.rows[i];
    Logf("  row %d x %.0f..%.0f y %.0f..%.0f glyphs %d orange %d runs %d rgb %.0f,%.0f,%.0f%s", i, r.x0, r.x1, r.y0, r.y1, r.glyphs, r.orange, r.runs, r.avgR, r.avgG, r.avgB,
         r.selected ? " SELECTED" : "");
  }
}

bool TakeLog(char* out, std::size_t size) {
  std::lock_guard<std::mutex> lock(g_logMutex);
  if (g_lines.empty()) return false;
  std::snprintf(out, size, "%s", g_lines.front().c_str());
  g_lines.erase(g_lines.begin());
  return true;
}

std::uint16_t Tick(std::uint64_t vb, const char* screen, std::uint16_t real, bool overlayOpen, long long scriptVblanks) {
  if (!Enabled()) return 0;
  if (!g_fakeParsed) ParseFake();
  // the synthetic mouse (tests): the same events as a real one
  if (scriptVblanks >= 0)
    for (FakeItem& f : g_fake) {
      if (f.done || static_cast<double>(scriptVblanks) < f.at * 59.94) continue;
      f.done = true;
      switch (f.kind) {
        case FakeItem::Move: g_fakeX = f.x; g_fakeY = f.y; g_fakeSet = true; ++g_moveSeq; Logf("fake: move %.0f,%.0f", f.x, f.y); break;
        case FakeItem::Click: ++g_clickL; Logf("fake: click"); break;
        case FakeItem::RClick: ++g_clickR; Logf("fake: right click"); break;
        case FakeItem::WheelUp: g_wheel += 120; Logf("fake: wheel up"); break;
        case FakeItem::WheelDown: g_wheel += -120; Logf("fake: wheel down"); break;
        case FakeItem::Row: {  // the pointer onto a row of the menu that is up (tests: no need to know where the rows are)
          Layout cur;
          {
            std::lock_guard<std::mutex> lock(g_mutex);
            cur = g_snap.layout;
          }
          if (cur.n <= 0) { Logf("fake: row %d: no rows on screen", f.row); break; }
          const int i = f.row < 0 ? cur.n - 1 : std::min(f.row, cur.n - 1);
          g_fakeX = cur.orient == Orient::Horizontal ? cur.rows[i].Cx() : cur.rows[i].x0 + 8.f;
          g_fakeY = cur.rows[i].Cy();
          g_fakeSet = true;
          ++g_moveSeq;
          Logf("fake: pointer onto row %d of %d at %.0f,%.0f", i, cur.n, g_fakeX, g_fakeY);
          break;
        }
      }
      g_lastEvent = GetTickCount64();
    }
  const bool fake = g_fakeSet;
  const char* name = screen ? screen : "";
  if (std::strncmp(S.screen, name, sizeof S.screen - 1) != 0) {  // another screen: nothing of the old one's targets stays
    std::strncpy(S.screen, name, sizeof S.screen - 1);
    ResetAll();
    Logf("screen \"%s\"", S.screen);
  }
  const unsigned mv = g_moveSeq.load();
  const bool moved = mv != S.seenMove;
  S.seenMove = mv;
  const int clickL = g_clickL.exchange(0), clickR = g_clickR.exchange(0), wheel = g_wheel.exchange(0);
  if (real) {  // the keyboard, the controller and the scripts always win
    S.cancelUntil = vb + 30;
    ResetAll();
    return 0;
  }
  if (overlayOpen || vb < S.cancelUntil) {
    if (S.phase != Phase::Idle) ResetAll();
    return 0;
  }
  Snapshot snap;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    snap = g_snap;
  }
  const Layout& l = snap.layout;
  g_orient = l.orient;
  const bool active = snap.menu && GetTickCount64() - snap.tick < 500 && l.n > 0 && !l.excluded && !ScreenExcluded(name) && (fake || !g_cursorHidden.load());
  if (g_log) {  // why it is (not) acting, when that changes
    static int lastWhy = -1;
    const int why = !snap.menu ? 1 : GetTickCount64() - snap.tick >= 500 ? 2 : l.n <= 0 ? 3 : l.excluded ? 4 : ScreenExcluded(name) ? 5 : (!fake && g_cursorHidden.load()) ? 6 : 0;
    if (why != lastWhy) {
      static const char* const kWhy[] = {"active", "no menu screen", "layout stale", "no list rows", "layout excluded (selected row too big, or too many rows)",
                                         "screen excluded (cars, tracks)", "pointer hidden"};
      Logf("%s: \"%s\" (vblank %llu)", kWhy[why], name, static_cast<unsigned long long>(vb));
      lastWhy = why;
    }
  }
  if (!active) {  // (events that arrive now are for nothing)
    if (S.phase != Phase::Idle) S.phase = Phase::Idle;
    S.pendL = 0;
    S.pendR = false;
    S.pendWheel = S.wheelAcc = 0;
    return 0;
  }
  // the pointer in the GS frame
  float gx = 0, gy = 0;
  bool have = false;
  if (fake) {
    gx = g_fakeX; gy = g_fakeY; have = true;
  } else if (g_px.load() >= 0) {
    float rect[4];
    if (present::PictureRect(rect)) have = WindowToGs(rect, static_cast<float>(g_px.load()), static_cast<float>(g_py.load()), gx, gy);
  }
  const int hov = have ? HoverRow(l, gx, gy) : -1;
  const int sel = l.selected;
  const bool freshMouse = fake || GetTickCount64() - g_lastEvent.load() < 3000;
  if (hov != S.lastHover) {
    S.lastHover = hov;
    if (g_log && moved) Logf("hover row %d (pointer %.0f,%.0f) selected %d", hov, gx, gy, sel);
  }
  if (clickL || clickR || wheel) Logf("events: left %d right %d wheel %d hover %d selected %d", clickL, clickR, wheel, hov, sel);
  if (moved && have && !S.armed && (!S.hasKey || hov < 0 || std::fabs(KeyOf(l, hov) - S.disarmKey) > 3.f)) {  // a move to a new row arms the hover
    S.armed = true;
    S.hasKey = false;
    ResetSteps();
  }
  if (clickL) { S.pendL = vb; S.armed = true; S.hasKey = false; }
  if (clickR) S.pendR = true;
  if (wheel) {
    S.wheelAcc += wheel;
    const int notches = S.wheelAcc / 120;
    S.wheelAcc -= notches * 120;
    if (notches) {
      if (!S.pendWheel) S.wheelSince = vb;
      S.pendWheel += notches;
    }
  }

  // one press at a time: hold four refreshes, release at least six and until the screen was drawn twice since
  if (S.phase == Phase::Hold) {
    const std::uint16_t out = S.bit;
    if (--S.holdLeft <= 0) {
      S.phase = Phase::Gap;
      S.gapLeft = 6;
      S.releaseFrame = snap.frame;
      S.releaseVb = vb;
    }
    return out;
  }
  if (S.phase == Phase::Gap) {
    if (S.gapLeft > 0) { --S.gapLeft; return 0; }
    if (snap.frame < S.releaseFrame + 2 && vb - S.releaseVb < 20) return 0;
    S.phase = Phase::Idle;
  }

  if (S.pendR) {  // right click = Back
    S.pendR = false;
    S.pendL = 0;
    S.pendWheel = 0;
    S.armed = false;
    S.hasKey = false;
    ResetSteps();
    Logf("press Triangle (right click) vblank %llu", static_cast<unsigned long long>(vb));
    return Start(kTriangle);
  }
  if (S.pendL) {  // left click = Accept, only on the selected row under the pointer
    if (hov >= 0 && hov == sel) {
      S.pendL = 0;
      S.armed = false;
      S.hasKey = false;
      ResetSteps();
      Logf("press Cross (click on row %d) vblank %llu", hov, static_cast<unsigned long long>(vb));
      return Start(kCross);
    }
    if (hov < 0 || vb - S.pendL > 60) {
      Logf("click dropped (hover %d selected %d)", hov, sel);
      S.pendL = 0;
    }
  }
  if (S.pendWheel) {  // wheel = Left / Right on the selected row (up: Right)
    if (hov >= 0 && hov == sel) {
      const std::uint16_t bit = S.pendWheel > 0 ? kRight : kLeft;
      S.pendWheel += S.pendWheel > 0 ? -1 : 1;
      Logf("press %s (wheel on row %d) vblank %llu", BitName(bit), hov, static_cast<unsigned long long>(vb));
      return Start(bit);
    }
    if (hov < 0 || vb - S.wheelSince > 60) {
      Logf("wheel dropped (hover %d selected %d)", hov, sel);
      S.pendWheel = 0;
    }
  }

  // hover: step the selection to the pointer's row
  if (!S.armed || !freshMouse || hov < 0 || sel < 0 || l.orient == Orient::None) return 0;
  if (hov == sel) {
    if (S.steps) Logf("reached row %d after %d steps", sel, S.steps);
    ResetSteps();
    return 0;
  }
  if (S.steps == 0) S.navStart = vb;
  if (vb - S.navStart > 90) { Disarm(true, KeyOf(l, hov), "timeout"); return 0; }
  if (S.steps > l.n + 2) { Disarm(true, KeyOf(l, hov), "too many steps"); return 0; }
  const std::uint16_t bit = StepBit(l, sel, hov);
  const float dist = AxisDistance(l, sel, hov);
  if (S.haveLast) {
    if (bit != S.lastBit) { Disarm(true, KeyOf(l, hov), "direction flipped (passed the row)"); return 0; }
    if (dist > S.lastDist + 0.5f) { Disarm(true, KeyOf(l, hov), "moved away"); return 0; }
    if (dist >= S.lastDist - 0.5f) {
      if (++S.stall >= 2) { Disarm(true, KeyOf(l, hov), "selection did not move twice"); return 0; }
    } else {
      S.stall = 0;
    }
  }
  S.haveLast = true;
  S.lastDist = dist;
  S.lastBit = bit;
  ++S.steps;
  Logf("press %s step %d: selected %d -> hover %d (dist %.0f) vblank %llu", BitName(bit), S.steps, sel, hov, dist, static_cast<unsigned long long>(vb));
  return Start(bit);
}

}  // namespace mousenav
