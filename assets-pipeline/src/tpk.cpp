#include "hp2/tpk.h"

#include <algorithm>
#include <cstring>

#include "hp2/gs_layout.h"

namespace hp2 {
namespace {

std::uint32_t rd32(ByteView d, std::size_t o) {
  std::uint32_t v = 0;
  if (o <= d.size() && d.size() - o >= 4) std::memcpy(&v, d.data() + o, 4);
  return v;
}
std::uint16_t rd16(ByteView d, std::size_t o) {
  std::uint16_t v = 0;
  if (o <= d.size() && d.size() - o >= 2) std::memcpy(&v, d.data() + o, 2);
  return v;
}
std::string cstr(ByteView d, std::size_t o, std::size_t max) {
  std::string s;
  for (std::size_t i = 0; i < max && o + i < d.size() && d[o + i]; ++i) s.push_back(static_cast<char>(d[o + i]));
  return s;
}

constexpr std::uint32_t kRecords = 0x30300003u, kData = 0x30300004u;
constexpr std::size_t kRecordSize = 0xA4;

// Offsets inside one page for each kind, built once (the decode of the whole disc touches hundreds of millions of texels).
struct PageTables {
  std::vector<std::uint32_t> t[4];
  PageTables() {
    for (int k = 0; k < 4; ++k) {
      const gs::Kind kind = static_cast<gs::Kind>(k);
      const std::uint32_t pw = gs::PageWidth(kind), ph = gs::PageHeight(kind);
      t[k].resize(static_cast<std::size_t>(pw) * ph);
      for (std::uint32_t y = 0; y < ph; ++y)
        for (std::uint32_t x = 0; x < pw; ++x) t[k][static_cast<std::size_t>(y) * pw + x] = gs::PageOffset(kind, x, y);
    }
  }
};
const PageTables& tables() {
  static const PageTables t;
  return t;
}

std::uint32_t addr(gs::Kind kind, std::uint32_t bw, std::uint32_t x, std::uint32_t y) {
  const PageTables& pt = tables();
  const std::uint32_t pw = gs::PageWidth(kind), ph = gs::PageHeight(kind);
  const std::uint32_t perRow = std::max<std::uint32_t>(1, bw * 64 / pw);
  const std::uint32_t page = x / pw + (y / ph) * perRow;
  const std::uint32_t off = pt.t[static_cast<int>(kind)][static_cast<std::size_t>(y % ph) * pw + (x % pw)];
  const std::uint32_t base = page * 8192;
  return kind == gs::Kind::I4 ? (base * 2 + off) & (gs::kMemBytes * 2 - 1) : (base + off) & (gs::kMemBytes - 1);
}

// Writes a w x h image of `kind` (tightly packed in `src`) at bp 0 into `mem`.
void write_image(std::vector<std::uint8_t>& mem, gs::Kind kind, std::uint32_t bw, std::uint32_t w, std::uint32_t h, const std::uint8_t* src) {
  for (std::uint32_t y = 0; y < h; ++y)
    for (std::uint32_t x = 0; x < w; ++x) {
      const std::uint32_t a = addr(kind, bw, x, y);
      const std::size_t i = static_cast<std::size_t>(y) * w + x;
      switch (kind) {
        case gs::Kind::C32: std::memcpy(&mem[a & ~3u], src + i * 4, 4); break;
        case gs::Kind::C16: std::memcpy(&mem[a & ~1u], src + i * 2, 2); break;
        case gs::Kind::I8: mem[a] = src[i]; break;
        case gs::Kind::I4: {
          const std::uint8_t v = (src[i >> 1] >> (4 * (i & 1))) & 15;
          std::uint8_t& b = mem[a >> 1];
          b = (a & 1) ? static_cast<std::uint8_t>((b & 0x0F) | (v << 4)) : static_cast<std::uint8_t>((b & 0xF0) | v);
          break;
        }
      }
    }
}

std::uint32_t read_texel(const std::vector<std::uint8_t>& mem, gs::Kind kind, std::uint32_t bw, std::uint32_t x, std::uint32_t y) {
  const std::uint32_t a = addr(kind, bw, x, y);
  std::uint32_t v = 0;
  switch (kind) {
    case gs::Kind::C32: std::memcpy(&v, &mem[a & ~3u], 4); return v;
    case gs::Kind::C16: std::memcpy(&v, &mem[a & ~1u], 2); return v;
    case gs::Kind::I8: return mem[a];
    case gs::Kind::I4: return (a & 1) ? (mem[a >> 1] >> 4) : (mem[a >> 1] & 15);
  }
  return 0;
}

}  // namespace

std::vector<std::size_t> find_tpks(ByteView file) {
  std::vector<std::size_t> out;
  for (std::size_t o = 0; o + 8 <= file.size();) {
    const std::uint32_t id = rd32(file, o), len = rd32(file, o + 4);
    if (id == kTpkChunkId) out.push_back(o);
    if (static_cast<std::uint64_t>(o) + 8 + len > file.size()) break;
    o += 8 + len;
  }
  return out;
}

std::vector<TpkTexture> parse_tpk(ByteView d, std::size_t off) {
  std::vector<TpkTexture> out;
  if (rd32(d, off) != kTpkChunkId) return out;
  const std::size_t len = rd32(d, off + 4);
  const std::size_t end = std::min(d.size(), off + 8 + len);
  std::size_t recAt = 0, recLen = 0, dataAt = 0;
  for (std::size_t o = off + 8; o + 8 <= end;) {
    const std::uint32_t id = rd32(d, o), l = rd32(d, o + 4);
    if (id == kRecords) { recAt = o + 8; recLen = l; }
    if (id == kData) dataAt = o + 8;
    o += 8 + static_cast<std::size_t>(l);
  }
  if (!recLen || !dataAt || recAt + recLen > d.size()) return out;
  const std::size_t base = (dataAt + 0x7F) & ~static_cast<std::size_t>(0x7F);  // the data block is aligned to 128 bytes in the file
  for (std::size_t r = recAt; r + kRecordSize <= recAt + recLen; r += kRecordSize) {
    TpkTexture t;
    t.name = cstr(d, r + 8, 24);
    t.nameHash = rd32(d, r + 0x20);
    t.w = rd16(d, r + 0x24);
    t.h = rd16(d, r + 0x26);
    t.dataOff = base + rd32(d, r + 0x30);
    t.palOff = base + rd32(d, r + 0x34);
    t.dataSize = rd32(d, r + 0x38);
    t.palSize = rd32(d, r + 0x3C);
    t.sharedWith = rd32(d, r + 0x40);
    const std::uint32_t lw = d[r + 0x48], lh = d[r + 0x49];
    t.tw = lw < 16 ? 1u << lw : 0;
    t.th = lh < 16 ? 1u << lh : 0;
    t.psm = d[r + 0x4A];
    out.push_back(std::move(t));
  }
  return out;
}

bool decode_tpk_texture(ByteView d, const TpkTexture& t, std::vector<std::uint32_t>& rgba) {
  using gs::Kind;
  Kind k;
  switch (t.psm) {
    case 0x00: k = Kind::C32; break;
    case 0x13: k = Kind::I8; break;
    case 0x14: k = Kind::I4; break;
    default: return false;
  }
  const std::uint32_t w = t.w, h = t.h, TW = t.tw, TH = t.th;
  if (!w || !h || !TW || !TH || w > TW || h > TH) return false;
  const std::uint32_t bits = k == Kind::C32 ? 32 : k == Kind::I8 ? 8 : 4;
  const std::uint64_t nbytes = static_cast<std::uint64_t>(w) * h * bits / 8;
  if (t.dataOff + nbytes > d.size()) return false;
  const std::uint8_t* src = d.data() + t.dataOff;
  std::uint32_t pal[256] = {};
  if (k != Kind::C32) {
    const std::uint32_t entries = k == Kind::I8 ? 256 : 16;
    if (t.palOff + entries * 4 > d.size()) return false;  // (palSize is 4 x entries on every texture but a few shared-palette ones)
    for (std::uint32_t i = 0; i < entries; ++i) pal[i] = rd32(d, t.palOff + 4 * (k == Kind::I8 ? gs::Swap34(i) : i));
  }
  const std::uint32_t tbw = std::max<std::uint32_t>(1, TW / 64);
  // A scratch GS memory per thread. Not cleared between textures: every texel read below was written just before.
  thread_local std::vector<std::uint8_t> mem(gs::kMemBytes, 0);
  // Indexed textures that fill at least one page of their format travel as a CT32 image of half the width (the game's
  // loader uploads them that way and reads them back as T4/T8); everything else is stored as itself.
  if (k != Kind::C32 && w == TW && h == TH && w >= 128 && h >= gs::PageHeight(k))
    write_image(mem, Kind::C32, tbw / 2, w / 2, static_cast<std::uint32_t>(nbytes / 4 / (w / 2)), src);
  else
    write_image(mem, k, tbw, w, h, src);
  rgba.resize(static_cast<std::size_t>(w) * h);
  for (std::uint32_t y = 0; y < h; ++y)
    for (std::uint32_t x = 0; x < w; ++x) {
      const std::uint32_t v = read_texel(mem, k, tbw, x, y);
      rgba[static_cast<std::size_t>(y) * w + x] = k == Kind::C32 ? v : pal[v];
    }
  return true;
}

}  // namespace hp2
