// The launcher's dropdown logic (dropdown.h): opening, moving, paging, scrolling, choosing, cancelling, disabled items, the
// Left / Right fast path, the mouse, and where the open list goes (below, above, shortened).
#include "minitest.h"
#include "dropdown.h"

using namespace ui;

TEST(closed_row_opens_with_accept_and_ignores_the_rest) {
  Dropdown d(12, 5);
  d.SetSelected(7);
  CHECK(!d.IsOpen());
  CHECK(d.Input(DropInput::Up).kind == DropEventKind::None);
  CHECK(d.Input(DropInput::Down).kind == DropEventKind::None);
  CHECK(d.Input(DropInput::Cancel).kind == DropEventKind::None);
  CHECK(d.Input(DropInput::WheelDown).kind == DropEventKind::None);
  CHECK_EQ(d.Selected(), 7);
  const DropEvent e = d.Input(DropInput::Accept);
  CHECK(e.kind == DropEventKind::Opened);
  CHECK(d.IsOpen());
  CHECK_EQ(d.Highlighted(), 7);  // the highlight starts on the chosen item
  CHECK(d.Highlighted() >= d.Scroll() && d.Highlighted() < d.Scroll() + d.Visible());  // and it is on screen
}

TEST(open_list_moves_clamped_and_scrolls_with_the_highlight) {
  Dropdown d(12, 5);
  d.Open();
  CHECK(d.Input(DropInput::Up).kind == DropEventKind::None);  // already first: no wrap
  for (int i = 1; i <= 4; ++i) CHECK_EQ(d.Input(DropInput::Down).index, i);
  CHECK_EQ(d.Scroll(), 0);
  CHECK_EQ(d.Input(DropInput::Down).index, 5);
  CHECK_EQ(d.Scroll(), 1);  // the 6th item pulls the window down by one
  for (int i = 6; i <= 11; ++i) d.Input(DropInput::Down);
  CHECK_EQ(d.Highlighted(), 11);
  CHECK_EQ(d.Scroll(), 7);
  CHECK(d.Input(DropInput::Down).kind == DropEventKind::None);  // last: no wrap
  CHECK_EQ(d.Input(DropInput::Up).index, 10);
  CHECK_EQ(d.Scroll(), 7);  // moving up inside the window does not scroll
  for (int i = 0; i < 4; ++i) d.Input(DropInput::Up);
  CHECK_EQ(d.Highlighted(), 6);
  CHECK_EQ(d.Scroll(), 6);  // above the window: it follows
}

TEST(paging_and_home_end) {
  Dropdown d(20, 6);
  d.Open();
  CHECK_EQ(d.Input(DropInput::PageDown).index, 6);
  CHECK_EQ(d.Input(DropInput::PageDown).index, 12);
  CHECK_EQ(d.Input(DropInput::PageDown).index, 18);
  CHECK_EQ(d.Input(DropInput::PageDown).index, 19);  // clamps to the last
  CHECK(d.Input(DropInput::PageDown).kind == DropEventKind::None);
  CHECK_EQ(d.Scroll(), 14);  // the last page
  CHECK_EQ(d.Input(DropInput::PageUp).index, 13);
  CHECK_EQ(d.Input(DropInput::Home).index, 0);
  CHECK_EQ(d.Scroll(), 0);
  CHECK_EQ(d.Input(DropInput::End).index, 19);
  CHECK_EQ(d.Scroll(), 14);
}

TEST(accept_commits_the_highlight_and_cancel_keeps_the_old_choice) {
  Dropdown d(6, 8);
  d.SetSelected(2);
  d.Open();
  d.Input(DropInput::Down);
  d.Input(DropInput::Down);
  const DropEvent c = d.Input(DropInput::Accept);
  CHECK(c.kind == DropEventKind::Committed);
  CHECK_EQ(c.index, 4);
  CHECK_EQ(d.Selected(), 4);
  CHECK(!d.IsOpen());
  d.Open();
  d.Input(DropInput::Home);
  CHECK_EQ(d.Input(DropInput::Cancel).kind == DropEventKind::Cancelled, true);
  CHECK_EQ(d.Selected(), 4);  // restored
  CHECK(!d.IsOpen());
  d.Open();
  CHECK_EQ(d.Highlighted(), 4);  // and the next opening starts there again
}

TEST(disabled_items_are_shown_but_cannot_be_chosen) {
  Dropdown d(7, 8);
  d.SetDisabled(6, true);
  d.SetSelected(5);
  d.Open();
  CHECK_EQ(d.Input(DropInput::Down).index, 6);  // reachable: the list explains why it is off
  const DropEvent e = d.Input(DropInput::Accept);
  CHECK(e.kind == DropEventKind::Blocked);
  CHECK_EQ(e.index, 6);
  CHECK(d.IsOpen());
  CHECK_EQ(d.Selected(), 5);
  d.Input(DropInput::Up);
  CHECK(d.Input(DropInput::Accept).kind == DropEventKind::Committed);
}

TEST(step_is_the_left_right_fast_path) {
  Dropdown d(4, 8);
  d.SetSelected(3);
  DropEvent e = d.Step(1);
  CHECK(e.kind == DropEventKind::Committed);
  CHECK_EQ(e.index, 0);  // wraps
  CHECK_EQ(d.Selected(), 0);
  e = d.Step(-1);
  CHECK_EQ(e.index, 3);
  d.SetDisabled(2, true);
  d.SetDisabled(1, true);
  e = d.Step(-1);
  CHECK_EQ(e.index, 0);  // skips the disabled ones
  Dropdown one(1, 8);
  CHECK(one.Step(1).kind == DropEventKind::None);  // nothing else to step to
  d.Open();
  CHECK(d.Step(1).kind == DropEventKind::None);  // not while the list is open
}

TEST(wheel_scrolls_without_moving_the_highlight) {
  Dropdown d(10, 4);
  d.SetSelected(1);
  d.Open();
  d.Input(DropInput::WheelDown);
  d.Input(DropInput::WheelDown);
  CHECK_EQ(d.Scroll(), 2);
  CHECK_EQ(d.Highlighted(), 1);
  for (int i = 0; i < 20; ++i) d.Input(DropInput::WheelDown);
  CHECK_EQ(d.Scroll(), 6);  // clamped to the last full page
  for (int i = 0; i < 20; ++i) d.Input(DropInput::WheelUp);
  CHECK_EQ(d.Scroll(), 0);
  CHECK_EQ(d.ItemAt(0), 0);
  CHECK_EQ(d.ItemAt(3), 3);
  CHECK_EQ(d.ItemAt(4), -1);
  CHECK_EQ(d.ItemAt(-1), -1);
}

TEST(mouse_hover_click_and_click_outside) {
  Dropdown d(10, 4);
  d.SetSelected(2);
  CHECK(d.ClickHeader().kind == DropEventKind::Opened);
  CHECK(d.Hover(3).kind == DropEventKind::Moved);
  CHECK_EQ(d.Highlighted(), 3);
  CHECK(d.Hover(3).kind == DropEventKind::None);   // no change
  CHECK(d.Hover(-1).kind == DropEventKind::None);  // pointer left the list: the highlight stays
  d.Input(DropInput::WheelDown);
  d.Input(DropInput::WheelDown);
  const DropEvent c = d.ClickRow(1);  // the row shown second is item 3
  CHECK(c.kind == DropEventKind::Committed);
  CHECK_EQ(c.index, 3);
  CHECK_EQ(d.Selected(), 3);
  CHECK(!d.IsOpen());
  d.Open();
  CHECK(d.ClickOutside().kind == DropEventKind::Cancelled);
  CHECK_EQ(d.Selected(), 3);
  d.Open();
  CHECK(d.ClickHeader().kind == DropEventKind::Cancelled);  // a second click on the row closes it
  CHECK(d.ClickRow(0).kind == DropEventKind::None);          // (closed: nothing to click)
}

TEST(a_short_list_has_no_scroll) {
  Dropdown d(3, 8);
  CHECK_EQ(d.Visible(), 3);
  d.Open();
  d.Input(DropInput::WheelDown);
  CHECK_EQ(d.Scroll(), 0);
  d.Input(DropInput::PageDown);
  CHECK_EQ(d.Highlighted(), 2);
  CHECK_EQ(d.Scroll(), 0);
}

TEST(list_goes_below_above_or_is_shortened) {
  // plenty of room below
  DropLayout l = LayoutList(100, 130, 28, 8, 8, 40, 640);
  CHECK(!l.above);
  CHECK_EQ(l.rows, 8);
  CHECK_EQ(l.y, 130.0f);
  CHECK_EQ(l.height, 8 * 28.0f + 8);
  // near the bottom: above
  l = LayoutList(560, 590, 28, 8, 8, 40, 640);
  CHECK(l.above);
  CHECK_EQ(l.rows, 8);
  CHECK_EQ(l.y + l.height, 560.0f);  // ends where the row begins
  // a short list near the bottom still fits below
  l = LayoutList(560, 590, 28, 1, 8, 40, 640);
  CHECK(!l.above);
  CHECK_EQ(l.rows, 1);
  // little room on both sides: the side with more room, shortened
  l = LayoutList(300, 330, 28, 8, 8, 280, 400);
  CHECK(l.rows < 8 && l.rows >= 1);
  CHECK(l.y >= 280.0f && l.y + l.height <= 400.0f);
}

TEST(list_hangs_right_aligned_under_the_value_box_without_invading_the_name_column) {
  // a value box ending at x=900, the name column ends at 600, the page's right limit is 1000
  DropX p = PlaceList(900, 300, 600, 1000);
  CHECK_EQ(p.width, 300.0f);
  CHECK_EQ(p.x + p.width, 900.0f);  // right edges line up
  CHECK(p.x >= 600.0f);
  // a wider list is cut to the room after the name column (never below the 240 floor)
  p = PlaceList(900, 500, 600, 1000);
  CHECK_EQ(p.x, 600.0f);
  CHECK_EQ(p.width, 400.0f);
  // a narrow room keeps the floor and only then reaches left
  p = PlaceList(700, 500, 600, 800);
  CHECK_EQ(p.width, 240.0f);
  CHECK(p.x + p.width <= 800.0f);
  // a box beyond the page's right limit is pulled back inside
  p = PlaceList(1200, 300, 600, 1000);
  CHECK_EQ(p.x + p.width, 1000.0f);
  // the list opens strictly below the value box
  const DropLayout l = LayoutList(300, 328, 27, 4, 8, 100, 700);
  CHECK(!l.above);
  CHECK_EQ(l.y, 328.0f);
}

MINITEST_MAIN()
