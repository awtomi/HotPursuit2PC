// The logic of the launcher's dropdown control (no drawing, no Windows): which item is chosen, which is highlighted, which rows
// are scrolled into view, and what every key, controller button, wheel turn and mouse click does. The launcher draws the closed row
// and the open list from this state (main.cpp) and the tests (launcher/tests/test_dropdown.cpp) drive it directly.
//
//   closed: Enter / Accept / a click on the row opens the list (the highlight starts on the chosen item).
//           Up / Down are not used here (the page moves its focus); Step() is the Left / Right fast path.
//   open:   Up / Down move the highlight one item, PageUp / PageDown a page, Home / End to the ends (clamped: no wrap),
//           Accept / Enter chooses the highlighted item, Escape / Back closes and keeps the old choice,
//           the wheel scrolls the list without moving the highlight, hovering a row highlights it,
//           a click on an item chooses it, a click anywhere else closes the list (the choice stays what it was).
//   A disabled item can be highlighted (the list shows why it is off) but not chosen: choosing it answers Blocked and the list stays open.
#pragma once
#include <algorithm>
#include <vector>

namespace ui {

enum class DropInput { Up, Down, PageUp, PageDown, Home, End, Accept, Cancel, WheelUp, WheelDown };
enum class DropEventKind { None, Opened, Moved, Committed, Cancelled, Blocked };

struct DropEvent {
  DropEventKind kind = DropEventKind::None;
  int index = -1;  // Moved: the highlighted item; Committed / Blocked: the item
};

// Where the open list goes: below the row when it fits, else above it, else the side with more room (shortened to fit).
struct DropLayout {
  float y = 0, height = 0;
  bool above = false;
  int rows = 0;  // visible rows
};
inline DropLayout LayoutList(float rowTop, float rowBottom, float rowHeight, int count, int maxRows, float minY, float maxY, float pad = 4.0f) {
  DropLayout l;
  const int want = std::max(1, std::min(count, maxRows));
  const float below = maxY - rowBottom, above = rowTop - minY;
  const auto fit = [&](float room) { return std::max(1, std::min(want, static_cast<int>((room - 2 * pad) / rowHeight))); };
  const float need = static_cast<float>(want) * rowHeight + 2 * pad;
  if (need <= below || below >= above) {
    l.rows = fit(below);
    l.height = static_cast<float>(l.rows) * rowHeight + 2 * pad;
    l.y = rowBottom;
    l.above = false;
  } else {
    l.rows = fit(above);
    l.height = static_cast<float>(l.rows) * rowHeight + 2 * pad;
    l.y = rowTop - l.height;
    l.above = true;
  }
  return l;
}

// Where the open list goes sideways: its right edge on the value box's right edge (`boxRight`), as wide as the longest item wants
// (`want`), never left of `minX` (the end of the setting-name column) nor right of `maxRight`. A list wider than the room keeps
// at least `floorW` and then reaches left past `minX` only as far as it must.
struct DropX {
  float x = 0, width = 0;
};
inline DropX PlaceList(float boxRight, float want, float minX, float maxRight, float floorW = 240.0f) {
  DropX p;
  p.width = std::min(std::min(want, 640.0f), std::max(maxRight - minX, floorW));
  const float right = std::min(boxRight, maxRight);
  p.x = std::max(minX, right - p.width);
  if (p.x + p.width > maxRight) p.x = maxRight - p.width;
  return p;
}

class Dropdown {
 public:
  explicit Dropdown(int itemCount = 1, int visibleRows = 8) { Setup(itemCount, visibleRows); }

  // A new list (closes it). The chosen item is kept when it still exists.
  void Setup(int itemCount, int visibleRows) {
    n_ = std::max(1, itemCount);
    visible_ = std::max(1, visibleRows);
    disabled_.assign(static_cast<std::size_t>(n_), false);
    open_ = false;
    selected_ = std::clamp(selected_, 0, n_ - 1);
    highlight_ = selected_;
    scroll_ = 0;
    ClampScroll();
  }
  void SetVisibleRows(int rows) {
    visible_ = std::max(1, rows);
    EnsureVisible();
  }
  void SetSelected(int i) {
    selected_ = std::clamp(i, 0, n_ - 1);
    if (!open_) highlight_ = selected_;
  }
  void SetDisabled(int i, bool off) {
    if (i >= 0 && i < n_) disabled_[static_cast<std::size_t>(i)] = off;
  }

  int Count() const { return n_; }
  int Visible() const { return std::min(visible_, n_); }
  int Selected() const { return selected_; }
  int Highlighted() const { return highlight_; }
  int Scroll() const { return scroll_; }
  bool IsOpen() const { return open_; }
  bool Disabled(int i) const { return i >= 0 && i < n_ && disabled_[static_cast<std::size_t>(i)]; }
  // The item shown in visible row `row` (0 = the first row of the list), or -1.
  int ItemAt(int row) const {
    const int i = scroll_ + row;
    return row >= 0 && row < Visible() && i < n_ ? i : -1;
  }

  DropEvent Open() {
    if (open_) return {};
    open_ = true;
    highlight_ = selected_;
    EnsureVisible();
    return {DropEventKind::Opened, selected_};
  }
  DropEvent Close() {
    if (!open_) return {};
    open_ = false;
    highlight_ = selected_;
    return {DropEventKind::Cancelled, selected_};
  }

  DropEvent Input(DropInput in) {
    if (!open_) return in == DropInput::Accept ? Open() : DropEvent{};
    switch (in) {
      case DropInput::Up: return Move(highlight_ - 1);
      case DropInput::Down: return Move(highlight_ + 1);
      case DropInput::PageUp: return Move(highlight_ - Visible());
      case DropInput::PageDown: return Move(highlight_ + Visible());
      case DropInput::Home: return Move(0);
      case DropInput::End: return Move(n_ - 1);
      case DropInput::Accept: return Choose(highlight_);
      case DropInput::Cancel: return Close();
      case DropInput::WheelUp: scroll_ = std::max(0, scroll_ - 1); return {};
      case DropInput::WheelDown: scroll_ = std::min(MaxScroll(), scroll_ + 1); return {};
    }
    return {};
  }

  // The Left / Right fast path on the closed row: the next / previous enabled item (wrapping), or nothing when there is none.
  DropEvent Step(int delta) {
    if (open_ || delta == 0) return {};
    const int dir = delta > 0 ? 1 : -1;
    int i = selected_;
    for (int tries = 0; tries < n_; ++tries) {
      i = (i + dir + n_) % n_;
      if (!Disabled(i)) {
        if (i == selected_) return {};
        selected_ = highlight_ = i;
        return {DropEventKind::Committed, i};
      }
    }
    return {};
  }

  // Mouse: `row` is the visible row under the pointer, -1 for none (outside the list).
  DropEvent Hover(int row) {
    const int i = open_ ? ItemAt(row) : -1;
    if (i < 0 || i == highlight_) return {};
    highlight_ = i;
    return {DropEventKind::Moved, i};
  }
  DropEvent ClickRow(int row) { return open_ ? Choose(ItemAt(row)) : DropEvent{}; }
  DropEvent ClickOutside() { return Close(); }
  // A click on the closed row's own band: opens it; on the open list's header it closes it again.
  DropEvent ClickHeader() { return open_ ? Close() : Open(); }

 private:
  int MaxScroll() const { return std::max(0, n_ - visible_); }
  void ClampScroll() { scroll_ = std::clamp(scroll_, 0, MaxScroll()); }
  void EnsureVisible() {
    if (highlight_ < scroll_) scroll_ = highlight_;
    else if (highlight_ >= scroll_ + visible_) scroll_ = highlight_ - visible_ + 1;
    ClampScroll();
  }
  DropEvent Move(int i) {
    i = std::clamp(i, 0, n_ - 1);
    if (i == highlight_) return {};
    highlight_ = i;
    EnsureVisible();
    return {DropEventKind::Moved, i};
  }
  DropEvent Choose(int i) {
    if (i < 0 || i >= n_) return {};
    if (Disabled(i)) return {DropEventKind::Blocked, i};
    selected_ = highlight_ = i;
    open_ = false;
    return {DropEventKind::Committed, i};
  }

  int n_ = 1, visible_ = 8;
  int selected_ = 0, highlight_ = 0, scroll_ = 0;
  bool open_ = false;
  std::vector<bool> disabled_;
};

}  // namespace ui
