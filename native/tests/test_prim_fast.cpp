// The rules of the per-primitive shortcuts (prim_fast.h, report 97): when the open batch's key may be kept, the switches, and what
// a check logs.
#include <cstdint>

#include "minitest.h"
#include "prim_fast.h"

using primfast::SameBatch;

namespace {
struct Key {
  int id = 0;
  float taps = 0;
};
// Add's tail on toy keys: a batch of primitives, a limit of three, draws counted.
struct Batch {
  primfast::BatchSerial serial;
  Key key;
  int size = 0, draws = 0, next = 0;  // next: the id of the key the last draw was told is coming
  bool kept = false, rebuilt = false;

  // One primitive with key `k`, memoised as `memoSerial` (0: not memoised). `grew`: a target grew and drew the batch first.
  void Add(Key k, std::uint64_t memoSerial, bool memoHit, bool grew = false) {
    std::optional<Key> own;
    kept = serial.Keeps(memoHit, size != 0, memoSerial, k.taps, key.taps);
    rebuilt = false;
    if (!kept) own = k;
    if (grew) Draw();
    serial.Join(
        key, own, kept, memoSerial != 0, memoSerial, [this] { return size != 0; },
        [this](const Key& a) { return a.id != key.id || a.taps != key.taps; }, [this] { return size + 1 > 3; },
        [this](const Key& a) {
          next = a.id;
          Draw();
        },
        [&] {
          own = k;
          rebuilt = true;
        });
    ++size;
  }
  void Draw() {
    if (size != 0) ++draws;
    size = 0;
  }
};
}  // namespace

TEST(batch_key_is_kept_only_when_everything_holds) {
  CHECK(SameBatch(true, true, 7, 7, 2.f, 2.f));
  CHECK(!SameBatch(false, true, 7, 7, 2.f, 2.f));  // the state, texture, scale or an epoch changed
  CHECK(!SameBatch(true, false, 7, 7, 2.f, 2.f));  // the batch was drawn: the key is stored again
  CHECK(!SameBatch(true, true, 8, 7, 2.f, 2.f));   // the memo was filled anew
  CHECK(!SameBatch(true, true, 7, 0, 2.f, 2.f));   // the batch's key came from a primitive that was not memoised
  CHECK(!SameBatch(true, true, 7, 7, 1.f, 2.f));   // the vertices' depth picked other taps
}

TEST(taps_are_compared_bit_for_bit) {
  CHECK(!SameBatch(true, true, 1, 1, 0.f, -0.f));  // (memcmp of the constants tells them apart)
  CHECK(SameBatch(true, true, 1, 1, -1.f, -1.f));
}

TEST(switches_read_as_numbers) {
  CHECK(primfast::SwitchedOn(nullptr, true));
  CHECK(!primfast::SwitchedOn(nullptr, false));
  CHECK(!primfast::SwitchedOn("0", true));
  CHECK(primfast::SwitchedOn("1", false));
}

TEST(a_check_logs_the_first_one_and_the_first_mismatches) {
  primfast::Check c;
  CHECK(c.Count(true));
  CHECK(!c.Count(true));
  int logged = 0;
  for (int i = 0; i < 30; ++i) logged += c.Count(false) ? 1 : 0;
  CHECK(logged == 20);
  CHECK(c.checked == 32);
  CHECK(c.mismatches == 30);
}

TEST(the_first_primitive_stores_its_key_and_the_next_one_of_the_memo_keeps_it) {
  Batch b;
  b.Add({1, 2.f}, 5, false);
  CHECK(!b.kept);
  CHECK(b.key.id == 1);
  CHECK(b.serial.proven == 5);
  b.Add({1, 2.f}, 5, true);
  CHECK(b.kept);
  CHECK(!b.rebuilt);
  CHECK(b.draws == 0);
  CHECK(b.size == 2);
}

TEST(a_kept_key_is_stored_again_when_the_batch_was_drawn_after_all) {
  Batch b;
  b.Add({1, 2.f}, 5, false);
  b.Add({1, 2.f}, 5, true);
  b.Add({1, 2.f}, 5, true);
  b.key.id = 99;  // (only a store can put 1 back)
  b.Add({1, 2.f}, 5, true);  // the fourth: over the limit of three
  CHECK(b.kept);
  CHECK(b.rebuilt);
  CHECK(b.draws == 1);
  CHECK(b.next == 99);  // (kept: the flush is given the batch's own key, the empty `own` is not read)
  CHECK(b.key.id == 1);
  b.key.id = 99;
  b.Add({1, 2.f}, 5, true, true);  // a target grew
  CHECK(b.kept);
  CHECK(b.rebuilt);
  CHECK(b.draws == 2);
  CHECK(b.key.id == 1);
}

TEST(after_a_draw_from_elsewhere_the_key_is_not_kept) {
  Batch b;
  b.Add({1, 2.f}, 5, false);
  b.Draw();
  b.key.id = 99;
  b.Add({1, 2.f}, 5, true);
  CHECK(!b.kept);
  CHECK(b.key.id == 1);
}

TEST(a_serial_is_only_as_good_as_the_last_primitive) {
  Batch b;
  b.Add({1, 2.f}, 5, false);
  b.Add({1, 2.f}, 0, false);  // not memoised, same key: joins, proves nothing
  CHECK(b.serial.proven == 0);
  b.Add({1, 2.f}, 5, true);
  CHECK(!b.kept);
  CHECK(b.serial.proven == 5);  // (equal to the batch's key: proven again without a draw)
  CHECK(b.draws == 0);
  b.Add({2, 2.f}, 6, false);  // the memo filled anew with another key
  CHECK(b.draws == 1);
  CHECK(b.key.id == 2);
  CHECK(b.serial.proven == 6);
}

TEST(a_box_is_handed_on_only_while_the_vertices_stayed) {
  primfast::HandOver h;
  const int box = 1;
  CHECK(h.Known(true, box) == &box);
  CHECK(h.Known(false, box) == nullptr);
  h.moved = true;
  CHECK(h.Known(true, box) == nullptr);
}

MINITEST_MAIN()
