// Forgetting cached textures a few at a time. Giving back 2,000 of them in one go held the GS thread 20 ms (report 125): over the
// limit the idle ones are only listed, and every refresh forgets a slice of the list.
#pragma once

#include <cstddef>
#include <vector>

namespace textrim {

constexpr std::size_t kLimit = 3000;  // entries held before the idle ones are forgotten
constexpr std::size_t kSlice = 32;    // forgotten per refresh (about 10 us each); a race creates up to some 17 a refresh

template <class K>
class Queue {
 public:
  bool Empty() const { return m_next == m_keys.size(); }
  // Lists the keys of the entries `idle` accepts. Only when the last list is used up: otherwise it is still being worked off.
  template <class Map, class Idle>
  void Fill(const Map& map, Idle idle) {
    if (!Empty()) return;
    m_keys.clear();
    m_next = 0;
    for (const auto& kv : map)
      if (idle(kv.second)) m_keys.push_back(kv.first);
  }
  // One refresh: erases up to `slice` listed entries that are still idle (`release` first); returns how many. An entry used again
  // since it was listed stays.
  template <class Map, class Idle, class Release>
  std::size_t Step(Map& map, std::size_t slice, Idle idle, Release release) {
    std::size_t gone = 0;
    while (gone < slice && !Empty()) {
      const auto it = map.find(m_keys[m_next++]);
      if (it == map.end() || !idle(it->second)) continue;
      release(it->second);
      map.erase(it);
      ++gone;
    }
    return gone;
  }

 private:
  std::vector<K> m_keys;
  std::size_t m_next = 0;
};

}  // namespace textrim
