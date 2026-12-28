// The cached textures are forgotten in slices (texture_trim.h, report 125).
#include "minitest.h"
#include "texture_trim.h"

#include <unordered_map>

namespace {
using Map = std::unordered_map<int, int>;  // key -> last use
Map Make(int n) {
  Map m;
  for (int i = 0; i < n; ++i) m[i] = i % 2 ? 1000 : 0;  // odd: in use, even: idle
  return m;
}
}  // namespace

TEST(trim_forgets_only_idle_entries_a_slice_at_a_time) {
  Map m = Make(200);
  const auto idle = [](int used) { return used < 500; };
  int released = 0;
  textrim::Queue<int> q;
  CHECK(q.Empty());
  q.Fill(m, idle);
  CHECK(!q.Empty());
  CHECK(m.size() == 200);  // (listing forgets nothing)
  for (int step = 0; step < 3; ++step) CHECK(q.Step(m, 32, idle, [&](int) { ++released; }) == 32);
  CHECK(m.size() == 104);
  CHECK(q.Step(m, 32, idle, [&](int) { ++released; }) == 4);
  CHECK(q.Empty());
  CHECK(released == 100 && m.size() == 100);
  for (const auto& kv : m) CHECK(kv.second == 1000);
  CHECK(q.Step(m, 32, idle, [&](int) { ++released; }) == 0);
}

TEST(trim_keeps_an_entry_used_again_and_survives_one_gone) {
  Map m = Make(10);
  const auto idle = [](int used) { return used < 500; };
  textrim::Queue<int> q;
  q.Fill(m, idle);
  m[4] = 1000;  // drawn again after it was listed
  m.erase(6);
  CHECK(q.Step(m, 32, idle, [](int) {}) == 3);
  CHECK(m.count(4) == 1);
  CHECK(m.size() == 6);
}

TEST(trim_does_not_list_again_before_the_list_is_used_up) {
  Map m = Make(100);
  const auto idle = [](int used) { return used < 500; };
  textrim::Queue<int> q;
  q.Fill(m, idle);
  q.Step(m, 10, idle, [](int) {});
  m[1001] = 0;
  q.Fill(m, idle);  // (still 40 to go: ignored)
  CHECK(q.Step(m, 1000, idle, [](int) {}) == 40);
  CHECK(m.count(1001) == 1);
  q.Fill(m, idle);
  CHECK(q.Step(m, 1000, idle, [](int) {}) == 1);
}

MINITEST_MAIN()
