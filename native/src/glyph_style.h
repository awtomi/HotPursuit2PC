// Face-button glyph style and the Controls view's tab maths (ADR 0039 addendum). Pure: no drawing, no Windows headers, unit-tested in
// launcher/tests/test_controls_ui.cpp. The style is a LABEL-ONLY preference ([controls] glyphs = xbox | playstation in hp2native.ini): the
// mapping of the buttons never changes (XInput A is Cross, B Circle, X Square, Y Triangle on a PlayStation pad translated to XInput).
#pragma once
#include <algorithm>
#include <cmath>
#include <string>

namespace glyphstyle {

enum class Style { Xbox = 0, PlayStation = 1 };
constexpr int kStyleCount = 2;

inline Style FromInt(int v) { return v == 1 ? Style::PlayStation : Style::Xbox; }
inline int ToInt(Style s) { return s == Style::PlayStation ? 1 : 0; }

// The ini value: "xbox" / "playstation" (any case, spaces around); "ps", "ps4", "ps5" and "1" count as PlayStation; anything else -> Xbox.
inline Style Parse(const std::wstring& v) {
  std::wstring t;
  for (const wchar_t c : v)
    if (c != L' ' && c != L'\t') t.push_back(static_cast<wchar_t>(c >= L'A' && c <= L'Z' ? c - L'A' + L'a' : c));
  return t == L"playstation" || t == L"ps" || t == L"ps4" || t == L"ps5" || t == L"1" ? Style::PlayStation : Style::Xbox;
}
inline const wchar_t* IniValue(Style s) { return s == Style::PlayStation ? L"playstation" : L"xbox"; }

// The four face buttons by XInput name: 0 A, 1 B, 2 X, 3 Y. Xbox: the letters; PlayStation: Cross, Circle, Square, Triangle.
inline const wchar_t* FaceSymbol(Style s, int face) {
  static const wchar_t* const xbox[4] = {L"A", L"B", L"X", L"Y"};
  static const wchar_t* const ps[4] = {L"✕", L"○", L"□", L"△"};
  const int i = std::clamp(face, 0, 3);
  return s == Style::PlayStation ? ps[i] : xbox[i];
}
inline const wchar_t* FaceName(Style s, int face) {
  static const wchar_t* const ps[4] = {L"Cross", L"Circle", L"Square", L"Triangle"};
  return s == Style::PlayStation ? ps[std::clamp(face, 0, 3)] : FaceSymbol(s, face);
}
// The two menu buttons: Xbox keeps the launcher's names Start / Back; PlayStation Options / Create (the Share button of the DualShock 4 is the same
// physical button as Back and "Create" on the DualSense).
inline const wchar_t* StartName(Style s) { return s == Style::PlayStation ? L"Options" : L"Start"; }
inline const wchar_t* BackName(Style s) { return s == Style::PlayStation ? L"Create" : L"Back"; }

// ---- the tabs: Classic, Modern, Keyboard, Custom (oobe::ControlsPreset order) ----
constexpr int kTabCount = 4;
inline int TabStep(int cur, int delta) { return std::clamp(cur + delta, 0, kTabCount - 1); }  // LB / RB / arrows: clamped, no wrap
// The panel of tab `tab` while the strip is at the (fractional) position `pos`: its left edge, in units of the panel's width `w`.
inline float PanelOffset(int tab, float pos, float w) { return (static_cast<float>(tab) - pos) * w; }
inline bool PanelVisible(int tab, float pos) { return std::fabs(static_cast<float>(tab) - pos) < 1.0f; }

}  // namespace glyphstyle
