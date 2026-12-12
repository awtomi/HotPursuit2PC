#include "input_glyphs.h"

#include "apply_shortcut.h"

#include <windows.h>
#include <xinput.h>

#include <atomic>

namespace glyphs {

Glyph FromSource(int s) {
  using namespace ctl;
  switch (s) {
    case kA: return {Kind::FaceA, L"", 0};
    case kB: return {Kind::FaceB, L"", 0};
    case kX: return {Kind::FaceX, L"", 0};
    case kY: return {Kind::FaceY, L"", 0};
    case kLB: return {Kind::LB, L"", 0};
    case kRB: return {Kind::RB, L"", 0};
    case kLT: return {Kind::LT, L"", 0};
    case kRT: return {Kind::RT, L"", 0};
    case kLS: return {Kind::StickL, L"", 0};
    case kRS: return {Kind::StickR, L"", 0};
    case kBack: return {Kind::Back, L"", 0};
    case kStart: return {Kind::Start, L"", 0};
    case kDUp: return {Kind::DPad, L"", kUp};
    case kDDown: return {Kind::DPad, L"", kDown};
    case kDLeft: return {Kind::DPad, L"", kLeft};
    case kDRight: return {Kind::DPad, L"", kRight};
    case kLStickLeft: return {Kind::StickL, L"←", 0};
    case kLStickRight: return {Kind::StickL, L"→", 0};
    case kLStickUp: return {Kind::StickL, L"↑", 0};
    case kLStickDown: return {Kind::StickL, L"↓", 0};
    case kRStickLeft: return {Kind::StickR, L"←", 0};
    case kRStickRight: return {Kind::StickR, L"→", 0};
    case kRStickUp: return {Kind::StickR, L"↑", 0};
    case kRStickDown: return {Kind::StickR, L"↓", 0};
    default: return {Kind::Key, L"-", 0};
  }
}

Glyph FromKey(std::uint16_t vk) { return {Kind::Key, ctl::KeyName(vk), 0}; }

std::vector<Glyph> ForAction(Device device, const ctl::Config& cfg, int action, int slot) {
  std::vector<Glyph> out;
  if (action < 0 || action >= ctl::kActionCount) return out;
  for (int k = 0; k < ctl::kBindings; ++k) {
    if (slot >= 0 && k != slot) continue;
    if (device == Device::Pad) {
      const int s = cfg.Pad()[action][k];
      if (s != ctl::kNone) { out.push_back(FromSource(s)); break; }
    } else {
      const std::uint16_t vk = cfg.Keys()[action][k];
      if (vk) { out.push_back(FromKey(vk)); break; }
    }
  }
  return out;
}

std::vector<Glyph> ForRole(Device device, Role role) {
  if (device == Device::Pad) {
    switch (role) {
      case Role::Select: return {{Kind::DPad, L"", kUp | kDown}};
      case Role::Change: return {{Kind::DPad, L"", kLeft | kRight}};
      case Role::Accept: return {{Kind::FaceA, L"", 0}};
      case Role::Back: return {{Kind::FaceB, L"", 0}};
      case Role::Pages: case Role::Tabs: return {{Kind::LB, L"", 0}, {Kind::RB, L"", 0}};
      case Role::Apply: return {{Kind::FaceX, L"", 0}};  // X (Square under the PlayStation glyph style): apply_shortcut.h
      case Role::Play: return {{Kind::Start, L"", 0}};
    }
    return {};
  }
  switch (role) {
    case Role::Select: return {FromKey(VK_UP), FromKey(VK_DOWN)};
    case Role::Change: return {FromKey(VK_LEFT), FromKey(VK_RIGHT)};
    case Role::Accept: return {FromKey(VK_RETURN)};
    case Role::Back: return {{Kind::Key, L"Esc", 0}};
    case Role::Pages: return {{Kind::Key, L"PgUp", 0}, {Kind::Key, L"PgDn", 0}};
    case Role::Tabs: return {{Kind::Key, L"Q", 0}, {Kind::Key, L"E", 0}};
    case Role::Apply: return {{Kind::Key, applyshortcut::KeyName(), 0}};
    case Role::Play: return {};  // no keyboard key
  }
  return {};
}

Device Detector::Get(std::uint64_t now, ProbeFn probe) {
  if (!have_ || now - last_ >= interval_) {
    pad_ = probe && probe();
    last_ = now;
    have_ = true;
  }
  return pad_ ? Device::Pad : Device::Keyboard;
}

int ProbePadSlot() {
  using GetStateFn = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);
  static GetStateFn get = [] {
    HMODULE m = LoadLibraryW(L"xinput1_4.dll");
    if (!m) m = LoadLibraryW(L"xinput9_1_0.dll");
    return m ? reinterpret_cast<GetStateFn>(GetProcAddress(m, "XInputGetState")) : nullptr;
  }();
  if (!get) return -1;
  for (DWORD i = 0; i < 4; ++i) {
    XINPUT_STATE st{};
    if (get(i, &st) == ERROR_SUCCESS) return static_cast<int>(i);
  }
  return -1;
}

bool ProbePad() { return ProbePadSlot() >= 0; }

Device Current() {
  static std::atomic<std::uint64_t> last{0};
  static std::atomic<bool> pad{false}, have{false};
  const std::uint64_t now = GetTickCount64();
  if (!have || now - last >= 1000) {  // (two threads racing here only probe twice)
    pad = ProbePad();
    last = now;
    have = true;
  }
  return pad ? Device::Pad : Device::Keyboard;
}

}  // namespace glyphs
