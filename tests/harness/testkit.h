// Helpers shared by the test executables: scratch folders, dump discovery,
// and a builder for synthetic Z filesets (so tests never need game data).
#pragma once

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <process.h>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace testkit {

namespace fs = std::filesystem;

// A scratch folder under the temp directory, removed when the object dies.
class TempDir {
 public:
  explicit TempDir(const std::string& label) {
    static int counter = 0;
    std::error_code ec;
    path_ = fs::temp_directory_path() / "hp2pc-tests" /
            (label + "-" + std::to_string(static_cast<long long>(std::time(nullptr))) + "-" + std::to_string(_getpid()) + "-" +
             std::to_string(++counter));  // (pid: parallel ctest processes share label, second and counter)
    fs::remove_all(path_, ec);
    fs::create_directories(path_);
  }
  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path_, ec);
  }
  TempDir(const TempDir&) = delete;
  TempDir& operator=(const TempDir&) = delete;
  const fs::path& path() const { return path_; }

 private:
  fs::path path_;
};

// The owner's dump, if present: HP2_ROM_DIR, else <repo>/ROM/<redump name>.
inline std::optional<fs::path> find_dump(const fs::path& source_dir) {
  std::vector<fs::path> candidates;
  if (const wchar_t* env = _wgetenv(L"HP2_ROM_DIR")) candidates.emplace_back(env);
  candidates.push_back(source_dir / "ROM" / "Need for Speed - Hot Pursuit 2 (USA)");
  std::error_code ec;
  for (const fs::path& c : candidates)
    if (fs::is_regular_file(c / "NFSHP2" / "ZDIR.BIN", ec) &&
        fs::is_regular_file(c / "NFSHP2" / "ZZDATA.BIN", ec))
      return c;
  return std::nullopt;
}

inline void write_bytes(const fs::path& p, const std::vector<std::uint8_t>& data) {
  fs::create_directories(p.parent_path());
  std::ofstream out(p, std::ios::binary);
  out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
  if (!out) throw std::runtime_error("testkit: cannot write " + p.string());
}

inline std::vector<std::uint8_t> read_bytes(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  if (!in) throw std::runtime_error("testkit: cannot read " + p.string());
  return std::vector<std::uint8_t>((std::istreambuf_iterator<char>(in)),
                                   std::istreambuf_iterator<char>());
}

// Deterministic pseudo-random bytes (xorshift) - no game data in tests.
inline std::vector<std::uint8_t> pattern(std::size_t n, std::uint32_t seed) {
  std::vector<std::uint8_t> v(n);
  std::uint32_t x = seed * 2654435761u + 1u;
  for (auto& b : v) {
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    b = static_cast<std::uint8_t>(x >> 11);
  }
  return v;
}

struct SynthRecord {
  std::uint32_t hash;
  std::vector<std::uint8_t> data;
};

// Writes <root>/NFSHP2/ZDIR.BIN and ZZDATA.BIN from the records (2048-byte sectors).
inline void write_synthetic_fileset(const fs::path& root, const std::vector<SynthRecord>& recs) {
  std::vector<std::uint8_t> zdir, zz;
  auto put32 = [&](std::uint32_t v) {
    for (int i = 0; i < 4; ++i) zdir.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
  };
  for (const SynthRecord& r : recs) {
    put32(r.hash);
    put32(static_cast<std::uint32_t>(zz.size() / 2048));
    put32(static_cast<std::uint32_t>(r.data.size()));
    zz.insert(zz.end(), r.data.begin(), r.data.end());
    zz.resize((zz.size() + 2047) / 2048 * 2048, 0);
  }
  write_bytes(root / "NFSHP2" / "ZDIR.BIN", zdir);
  write_bytes(root / "NFSHP2" / "ZZDATA.BIN", zz);
}

// ---- synthetic EA TPK chunk (texture pack), shared by the asset and launcher tests ----
struct SynthTex {
  std::string name;
  std::uint32_t w, h, lw, lh, psm;
  std::vector<std::uint8_t> data;  // level 0, as stored
  std::vector<std::uint8_t> pal;   // 4 bytes per entry
  std::uint32_t shared = 0;
};

// A TPK chunk after `lead` bytes of other content: info, records, data (0x11 padding up to the 128-byte boundary, as on the
// disc; offsets relative to that boundary).
inline std::vector<std::uint8_t> make_tpk(const std::vector<SynthTex>& texs, std::size_t lead) {
  using Bytes = std::vector<std::uint8_t>;
  const auto put_u32 = [](Bytes& b, std::size_t at, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) b[at + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(v >> (8 * i));
  };
  const auto put_u16 = [](Bytes& b, std::size_t at, std::uint16_t v) {
    b[at] = static_cast<std::uint8_t>(v);
    b[at + 1] = static_cast<std::uint8_t>(v >> 8);
  };
  Bytes info(0x54, 0), recs(texs.size() * 0xA4, 0);
  std::memcpy(&info[8], "HUD", 3);
  const std::size_t dataPayload = lead + 8 + (8 + info.size()) + (8 + recs.size()) + 8;
  const std::size_t base = (dataPayload + 0x7F) & ~static_cast<std::size_t>(0x7F);
  Bytes data(base - dataPayload, 0x11);
  std::vector<std::pair<std::size_t, std::size_t>> at;
  for (const SynthTex& t : texs) {
    const std::size_t d = data.size() - (base - dataPayload);
    data.insert(data.end(), t.data.begin(), t.data.end());
    while (data.size() % 16) data.push_back(0);
    const std::size_t pl = data.size() - (base - dataPayload);
    data.insert(data.end(), t.pal.begin(), t.pal.end());
    while (data.size() % 16) data.push_back(0);
    at.push_back({d, pl});
  }
  for (std::size_t i = 0; i < texs.size(); ++i) {
    const SynthTex& t = texs[i];
    Bytes r(0xA4, 0);
    std::memcpy(&r[8], t.name.data(), t.name.size());
    put_u16(r, 0x24, static_cast<std::uint16_t>(t.w));
    put_u16(r, 0x26, static_cast<std::uint16_t>(t.h));
    put_u32(r, 0x30, static_cast<std::uint32_t>(at[i].first));
    put_u32(r, 0x34, static_cast<std::uint32_t>(at[i].second));
    put_u32(r, 0x38, static_cast<std::uint32_t>(t.data.size()));
    put_u32(r, 0x3C, static_cast<std::uint32_t>(t.pal.size()));
    put_u32(r, 0x40, t.shared);
    r[0x48] = static_cast<std::uint8_t>(t.lw);
    r[0x49] = static_cast<std::uint8_t>(t.lh);
    r[0x4A] = static_cast<std::uint8_t>(t.psm);
    std::memcpy(&recs[i * 0xA4], r.data(), 0xA4);
  }
  Bytes body;
  const auto sub = [&](Bytes& to, std::uint32_t id, const Bytes& payload) {
    Bytes h(8);
    put_u32(h, 0, id);
    put_u32(h, 4, static_cast<std::uint32_t>(payload.size()));
    to.insert(to.end(), h.begin(), h.end());
    to.insert(to.end(), payload.begin(), payload.end());
  };
  sub(body, 0x30300002, info);
  sub(body, 0x30300003, recs);
  sub(body, 0x30300004, data);
  Bytes out(lead, 0xCC);
  if (lead >= 8) {  // (a leading chunk of another kind, as the bundles have)
    put_u32(out, 0, 0x12345678);
    put_u32(out, 4, static_cast<std::uint32_t>(lead - 8));
  }
  sub(out, 0xB0300001, body);
  return out;
}

}  // namespace testkit
