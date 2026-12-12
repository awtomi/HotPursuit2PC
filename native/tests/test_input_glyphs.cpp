// Input glyphs: which glyph an action or menu role gets for the pad and the keyboard (including rebinding), and the
// detector's re-probe interval.
#include "minitest.h"

#include <windows.h>

#include "../src/input_glyphs.h"

using namespace glyphs;

TEST(pad_sources_map_to_their_glyph_kinds) {
  CHECK(FromSource(ctl::kA).kind == Kind::FaceA);
  CHECK(FromSource(ctl::kB).kind == Kind::FaceB);
  CHECK(FromSource(ctl::kX).kind == Kind::FaceX);
  CHECK(FromSource(ctl::kY).kind == Kind::FaceY);
  CHECK(FromSource(ctl::kLB).kind == Kind::LB);
  CHECK(FromSource(ctl::kRT).kind == Kind::RT);
  CHECK(FromSource(ctl::kStart).kind == Kind::Start);
  CHECK(FromSource(ctl::kBack).kind == Kind::Back);
  CHECK(FromSource(ctl::kLStickLeft).kind == Kind::StickL);
  CHECK(FromSource(ctl::kRStickUp).kind == Kind::StickR);
  CHECK(FromSource(ctl::kDLeft).kind == Kind::DPad);
  CHECK(FromSource(ctl::kDLeft).dirs == kLeft);
}

TEST(classic_actions_show_the_default_bindings) {
  ctl::Config cfg;  // Classic pad, default keys
  const auto pad = ForAction(Device::Pad, cfg, ctl::kAccelerate);
  CHECK(pad.size() == 1);
  CHECK(pad[0] == FromSource(cfg.Pad()[ctl::kAccelerate][0]));
  const auto keys = ForAction(Device::Keyboard, cfg, ctl::kAccelerate);
  CHECK(keys.size() == 1);
  CHECK(keys[0].kind == Kind::Key);
  CHECK(keys[0] == FromKey(cfg.Keys()[ctl::kAccelerate][0]));
}

TEST(rebinding_changes_the_glyph) {
  ctl::Config cfg;
  cfg.padLayout = ctl::kPadCustom;
  cfg.keyLayout = ctl::kKeyCustom;
  cfg.customPad.pad[ctl::kHorn][0] = ctl::kY;
  cfg.customKeys.keys[ctl::kHorn][0] = 'H';
  CHECK(ForAction(Device::Pad, cfg, ctl::kHorn)[0].kind == Kind::FaceY);
  CHECK(ForAction(Device::Keyboard, cfg, ctl::kHorn)[0] == (Glyph{Kind::Key, L"H", 0}));
  // the first binding is empty: the second one shows; a specific slot is honoured; nothing bound gives nothing
  cfg.customPad.pad[ctl::kHorn][0] = ctl::kNone;
  cfg.customPad.pad[ctl::kHorn][1] = ctl::kRB;
  CHECK(ForAction(Device::Pad, cfg, ctl::kHorn)[0].kind == Kind::RB);
  CHECK(ForAction(Device::Pad, cfg, ctl::kHorn, 0).empty());
  cfg.customPad.pad[ctl::kHorn][1] = ctl::kNone;
  CHECK(ForAction(Device::Pad, cfg, ctl::kHorn).empty());
  CHECK(ForAction(Device::Pad, cfg, -1).empty());
}

TEST(menu_roles_pad_and_keyboard) {
  CHECK(ForRole(Device::Pad, Role::Accept)[0].kind == Kind::FaceA);
  CHECK(ForRole(Device::Pad, Role::Back)[0].kind == Kind::FaceB);
  CHECK(ForRole(Device::Pad, Role::Pages)[0].kind == Kind::LB && ForRole(Device::Pad, Role::Pages)[1].kind == Kind::RB);
  CHECK(ForRole(Device::Pad, Role::Apply)[0].kind == Kind::FaceX);
  CHECK(ForRole(Device::Pad, Role::Play)[0].kind == Kind::Start);
  CHECK(ForRole(Device::Pad, Role::Select)[0].dirs == (kUp | kDown));
  CHECK(ForRole(Device::Pad, Role::Change)[0].dirs == (kLeft | kRight));
  CHECK(ForRole(Device::Keyboard, Role::Accept)[0] == FromKey(VK_RETURN));
  CHECK(ForRole(Device::Keyboard, Role::Back)[0].label == L"Esc");
  CHECK(ForRole(Device::Keyboard, Role::Pages).size() == 2);
  CHECK(ForRole(Device::Pad, Role::Tabs)[0].kind == Kind::LB && ForRole(Device::Pad, Role::Tabs)[1].kind == Kind::RB);
  CHECK(ForRole(Device::Keyboard, Role::Tabs).size() == 2);
  CHECK(ForRole(Device::Keyboard, Role::Tabs)[0].label == L"Q" && ForRole(Device::Keyboard, Role::Tabs)[1].label == L"E");
  CHECK(ForRole(Device::Keyboard, Role::Apply)[0].label == L"F5");
  CHECK(ForRole(Device::Keyboard, Role::Play).empty());
}

static bool g_padNow = false;
static int g_probes = 0;
static bool Probe() { ++g_probes; return g_padNow; }

TEST(detector_switches_within_its_interval) {
  Detector d(1000);
  CHECK(d.Get(0, Probe) == Device::Keyboard);
  g_padNow = true;
  CHECK(d.Get(500, Probe) == Device::Keyboard);  // not probed again yet
  CHECK(g_probes == 1);
  CHECK(d.Get(1000, Probe) == Device::Pad);      // plugged in
  g_padNow = false;
  CHECK(d.Get(1999, Probe) == Device::Pad);
  CHECK(d.Get(2000, Probe) == Device::Keyboard);  // pulled out
  CHECK(g_probes == 3);
}

MINITEST_MAIN()
