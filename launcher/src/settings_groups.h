// The launcher Settings page's collapsible groups: which are open by default, how the open mask is stored in launcher.ini
// ([launcher] group.<id>), and the pure y-layout of headers and rows (no GDI+, so the tests link it alone).
#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "layout.h"

namespace hp2groups {

// The old Settings page groups (Picture .. Launcher: since "Settings organization by task" the settings pages have no groups and only the pure
// layout below is still tested with them); the groups of other pages that reuse the mechanism: Versions + Storage (Setup), Advanced (Textures).
enum Group { kPicture = 0, kFilters, kLayout169, kGeneral, kAudio, kLauncher, kVersions, kAdvanced, kStorage, kCount };
constexpr int kSettingsGroups = kLauncher + 1;  // the groups that have headers on the Settings page

inline const wchar_t* Id(int g) {  // the ini key suffix: group.<id>
  static const wchar_t* const ids[kCount] = {L"picture", L"filters", L"layout", L"general", L"audio", L"launcher", L"versions", L"advanced", L"storage"};
  return g >= 0 && g < kCount ? ids[g] : L"";
}
inline const wchar_t* Title(int g) {
  static const wchar_t* const t[kCount] = {L"Picture", L"Filters", L"16:9 Layout", L"General", L"Audio", L"Launcher", L"Versions", L"Advanced", L"Storage"};
  return g >= 0 && g < kCount ? t[g] : L"";
}
inline bool Collapsible(int g) { return g > kPicture && g < kCount; }
inline bool DefaultOpen(int g) { return g == kPicture; }
inline unsigned DefaultMask() { return 1u << kPicture; }

inline bool IsOpen(unsigned mask, int g) { return g == kPicture || (g > 0 && g < kCount && (mask >> g & 1u) != 0); }
inline unsigned Toggle(unsigned mask, int g) { return Collapsible(g) ? mask ^ (1u << g) : mask; }
inline unsigned AllOpen() { return (1u << kCount) - 1u; }

// An ini value -> open or not; anything but a clear on / off keeps `def`.
inline bool ParseOpen(const std::wstring& v, bool def) { return v == L"open" || v == L"1" ? true : v == L"closed" || v == L"0" ? false : def; }
inline const wchar_t* OpenText(bool open) { return open ? L"open" : L"closed"; }

// ---- y-layout: rows listed in page order, each with its group; groups go to the left (Picture, Filters) or right column ----
struct Params {
  float top = 150;          // first y of both columns
  float rowH = hp2layout::kRowH;
  float headH = hp2layout::kHeadGap;  // a group's header, including the space under it (the heading band itself is a little shorter)
  float groupGap = hp2layout::kGapM;  // above every header but the first of a column
  bool stack = false;       // one column
  unsigned mask = 0;        // open groups
  float subtitleH[kCount] = {};  // extra height under an open group's header (a note)
  float leadingRight = 0;   // height already used at the top of the right column (the Reset button), including its gap
};

struct RowPos {
  int group = 0, col = 0;
  float y = 0, h = 0;
  bool visible = false;
};
struct Plan {
  std::vector<RowPos> rows;
  float headY[kCount] = {};
  int headCol[kCount] = {};
  float colEnd[2] = {0, 0};  // the y after the last thing of each column
};

inline int ColumnOf(int group, bool stack) { return stack ? 0 : group >= kLayout169 ? 1 : 0; }

// `rowGroup[i]` is row i's group; groups must come in order (each group's rows together). A row of a closed group is not visible
// (it takes no height); a group's header is always placed.
inline Plan Compute(const int* rowGroup, int n, const Params& p) {
  Plan plan;
  plan.rows.resize(static_cast<std::size_t>(n > 0 ? n : 0));
  float y[2] = {p.top, p.top + (p.stack ? 0.0f : p.leadingRight)};
  bool started[2] = {false, false};
  int last = -1;
  for (int i = 0; i < n; ++i) {
    const int g = rowGroup[i];
    const int c = ColumnOf(g, p.stack);
    if (g != last) {
      if (started[c]) y[c] += p.groupGap;
      started[c] = true;
      plan.headY[g] = y[c];
      plan.headCol[g] = c;
      y[c] += p.headH;
      if (IsOpen(p.mask, g)) y[c] += p.subtitleH[g];
      last = g;
    }
    RowPos& r = plan.rows[static_cast<std::size_t>(i)];
    r.group = g;
    r.col = c;
    r.h = p.rowH;
    r.visible = IsOpen(p.mask, g);
    r.y = y[c];
    if (r.visible) y[c] += p.rowH;
  }
  plan.colEnd[0] = y[0];
  plan.colEnd[1] = y[1];
  return plan;
}

}  // namespace hp2groups
