#include "hp2/discart.h"

#include <algorithm>
#include <cctype>

#include "hp2/lzc.h"

namespace hp2::discart {

namespace {
bool iequals(std::string_view a, std::string_view b) {
  return a.size() == b.size() &&
         std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
           return std::toupper(static_cast<unsigned char>(x)) == std::toupper(static_cast<unsigned char>(y));
         });
}
}  // namespace

std::optional<ZdirRecord> find_record(const std::vector<ZdirRecord>& records, std::string_view path) {
  const std::uint32_t h = name_hash(path);
  for (const ZdirRecord& r : records)
    if (r.hash == h && r.size != 0) return r;
  return std::nullopt;
}

std::optional<Image> decode_texture(ByteView file, std::string_view name) {
  for (std::size_t off : find_tpks(file))
    for (const TpkTexture& t : parse_tpk(file, off)) {
      if (!iequals(t.name, name)) continue;
      Image img;
      img.w = t.w;
      img.h = t.h;
      if (!decode_tpk_texture(file, t, img.rgba)) return std::nullopt;
      return img;
    }
  return std::nullopt;
}

std::optional<Image> load_texture(const ZFileset& set, std::string_view path, std::string_view texture) {
  const std::uint32_t h = name_hash(path);
  for (const Entry& e : set.entries()) {
    if (e.record.hash != h || e.record.size == 0) continue;
    Bytes raw = set.read(e);
    if (is_lzc(raw)) raw = lzc_decompress(raw);
    return decode_texture(raw, texture);
  }
  return std::nullopt;
}

}  // namespace hp2::discart
