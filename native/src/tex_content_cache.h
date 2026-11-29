// Decoded textures kept by what they were decoded from (the GS's texture cache, ADR 0012): the stored bytes of the texture's
// pages and the palette entries it indexes (one hash), its shape (format, buffer width, size, offset inside the first page)
// and TEXA. A game streams different textures through the same few GS addresses; the cache by address alone then decodes
// the same texels again and again, and every new buffer is a new GPU texture and a new texture pack look-up. Found here, the
// decoded buffer is shared: the GPU renderer keys its textures by that buffer, so it keeps its texture and replacement too.
// Least recently used entries go when the decoded bytes exceed the budget.
#pragma once
#include <cstddef>
#include <cstdint>
#include <list>
#include <memory>
#include <unordered_map>

namespace gs {

struct TexContentKey {
  std::uint64_t shape = 0;    // format, buffer width, size and offset in the page (TexContentShape)
  std::uint64_t texa = 0;
  std::uint64_t content = 0;  // hash of the stored bytes and the palette entries
  bool operator==(const TexContentKey& o) const { return shape == o.shape && texa == o.texa && content == o.content; }
};

// The parts of TEX0 that decide how stored bytes become texels (the palette's own fields are covered by the content hash).
inline std::uint64_t TexContentShape(std::uint64_t tex0) {
  const std::uint64_t tbp = tex0 & 0x3FFF, tbw = (tex0 >> 14) & 63, psm = (tex0 >> 20) & 0x3F, tw = (tex0 >> 26) & 15, th = (tex0 >> 30) & 15;
  return psm | (tbw << 6) | (tw << 12) | (th << 16) | ((tbp & 31) << 20);  // (a buffer starts every 256 bytes: 32 per 8 KB page)
}

class TexContentCache {
 public:
  explicit TexContentCache(std::uint64_t budgetBytes) : m_budget(budgetBytes) {}
  // The decoded texels for `key`, or null. A found entry becomes the most recently used.
  std::shared_ptr<const std::uint32_t[]> Find(const TexContentKey& key) {
    const auto it = m_map.find(key);
    if (it == m_map.end()) return nullptr;
    m_lru.splice(m_lru.begin(), m_lru, it->second);
    return it->second->pix;
  }
  void Insert(const TexContentKey& key, std::shared_ptr<const std::uint32_t[]> pix, std::uint64_t bytes) {
    if (const auto it = m_map.find(key); it != m_map.end()) {  // (replaced)
      m_bytes -= it->second->bytes;
      m_lru.erase(it->second);
      m_map.erase(it);
    }
    m_lru.push_front({key, std::move(pix), bytes});
    m_map[key] = m_lru.begin();
    m_bytes += bytes;
    while (m_bytes > m_budget && m_lru.size() > 1) {  // (the newest stays, whatever its size)
      const Entry& old = m_lru.back();
      m_bytes -= old.bytes;
      m_map.erase(old.key);
      m_lru.pop_back();
    }
  }
  void Clear() { m_map.clear(); m_lru.clear(); m_bytes = 0; }
  std::size_t Size() const { return m_lru.size(); }
  std::uint64_t Bytes() const { return m_bytes; }

 private:
  struct Entry {
    TexContentKey key;
    std::shared_ptr<const std::uint32_t[]> pix;
    std::uint64_t bytes;
  };
  struct Hash {
    std::size_t operator()(const TexContentKey& k) const {
      return static_cast<std::size_t>((k.content * 0x9E3779B97F4A7C15ull) ^ (k.shape * 0xC2B2AE3D27D4EB4Full) ^ (k.texa * 0x165667B19E3779F9ull));
    }
  };
  std::uint64_t m_budget, m_bytes = 0;
  std::list<Entry> m_lru;  // newest first
  std::unordered_map<TexContentKey, std::list<Entry>::iterator, Hash> m_map;
};

}  // namespace gs
