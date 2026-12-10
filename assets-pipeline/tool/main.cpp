// hp2assets - developer tool around the asset pipeline library.
//
//   hp2assets info      <rom_dir>
//   hp2assets inventory <rom_dir> [--sha256] [--out <file.tsv>]
//   hp2assets unpack    <rom_dir> <out_dir> [--verify] [--repair]
//   hp2assets lzc       <in.lzc> <out.bin>
//   hp2assets hash      <name> [<name> ...]
//   hp2assets tpklist   <rom_dir> [<entry-name-substring>]
//   hp2assets tpkpng    <rom_dir> <entry-name> <texture-name> <out.png>   (dev preview, write under .cache only)
//
// The ROM folder is only ever opened for reading.
#include <windows.h>

#include <chrono>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <map>

#include "hp2/fileset.h"
#include "hp2/lzc.h"
#include "hp2/tpk.h"

using namespace hp2;

namespace {

std::string narrow(const wchar_t* w) { return to_utf8(fs::path(w)); }

int usage() {
  std::puts(
      "hp2assets - Hot Pursuit 2 (PS2, SLUS-20362) asset pipeline tool\n"
      "\n"
      "  hp2assets info      <rom_dir>                          directory + layout summary\n"
      "  hp2assets inventory <rom_dir> [--sha256] [--out FILE]  one line per file (TSV)\n"
      "  hp2assets unpack    <rom_dir> <out_dir> [--verify] [--repair]\n"
      "  hp2assets lzc       <in.lzc> <out.bin>                 decompress one COMP stream\n"
      "  hp2assets hash      <name> [...]                       name hash as stored in ZDIR.BIN\n"
      "\n"
      "<rom_dir> is the extracted disc root (SYSTEM.CNF, SLUS_203.62, NFSHP2\\...).\n"
      "It is opened read-only.");
  return 2;
}

int cmd_info(const fs::path& rom) {
  const ZFileset set = ZFileset::open(rom);
  const ZdirLayout& l = set.layout();
  std::printf("ZDIR records          : %zu\n", l.records);
  std::printf("distinct name hashes  : %zu\n", l.distinct_hashes);
  std::printf("empty records         : %zu\n", l.empty_records);
  std::printf("distinct extents      : %zu\n", l.distinct_extents);
  std::printf("repeated-hash records : %zu\n", l.duplicate_hash_records);
  std::printf("ZZDATA.BIN            : %llu bytes, %llu sectors\n",
              static_cast<unsigned long long>(set.data().size()),
              static_cast<unsigned long long>(l.data_sectors));
  std::printf("sorted by sector      : %s\n", l.sorted_by_sector ? "yes" : "no");
  std::printf("unreferenced sectors  : %llu\n", static_cast<unsigned long long>(l.gap_sectors));
  std::printf("exact tiling          : %s\n", l.exact_tiling() ? "yes" : "no");
  std::printf("named entries         : %zu of %zu\n", set.named_count(), set.entries().size());
  for (const std::string& w : l.warnings) std::printf("warning: %s\n", w.c_str());

  std::map<std::string_view, std::pair<std::size_t, std::uint64_t>> kinds;
  for (const Entry& e : set.entries()) {
    auto& k = kinds[e.kind.id];
    ++k.first;
    if (!e.duplicate_of) k.second += e.record.size;
  }
  std::printf("\n%-20s %6s %15s\n", "kind", "files", "bytes");
  for (const auto& [id, v] : kinds)
    std::printf("%-20.*s %6zu %15llu\n", static_cast<int>(id.size()), id.data(), v.first,
                static_cast<unsigned long long>(v.second));
  return 0;
}

int cmd_inventory(const fs::path& rom, bool sha, const fs::path& out_path) {
  const ZFileset set = ZFileset::open(rom);
  InventoryOptions opt;
  opt.with_sha256 = sha;
  if (out_path.empty()) {
    write_inventory_tsv(set, std::cout, opt);
  } else {
    std::ofstream out(out_path, std::ios::binary);
    if (!out) fail("cannot write '{}'", to_utf8(out_path));
    write_inventory_tsv(set, out, opt);
    std::printf("wrote %s (%zu entries)\n", to_utf8(out_path).c_str(), set.entries().size());
  }
  return 0;
}

int cmd_unpack(const fs::path& rom, const fs::path& out_dir, bool verify, bool repair) {
  const ZFileset set = ZFileset::open(rom);
  UnpackOptions opt;
  opt.verify_existing = verify;
  opt.repair = repair;
  const auto t0 = std::chrono::steady_clock::now();
  int last_pct = -1;
  const UnpackResult r = unpack(set, out_dir, opt, [&](const UnpackProgress& p) {
    const int pct = p.bytes_total ? static_cast<int>(p.bytes_done * 100 / p.bytes_total) : 100;
    if (pct != last_pct) {
      last_pct = pct;
      std::printf("\r%3d%%  %u/%u files  %-50.50s", pct, p.files_done, p.files_total,
                  std::string(p.current).c_str());
      std::fflush(stdout);
    }
  });
  const double secs =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  std::printf("\nwritten %u, already present %u, repaired %u, duplicate records %u, %.1f MB in %.1f s\n",
              r.written, r.kept, r.repaired, r.duplicates, r.bytes_written / 1048576.0, secs);
  for (const std::string& n : r.notes) std::printf("note: %s\n", n.c_str());
  std::printf("manifest: %s\n", to_utf8(r.manifest).c_str());
  return 0;
}

int cmd_lzc(const fs::path& in, const fs::path& out_path) {
  const Bytes packed = read_whole_file(in, 1ull << 30);
  const Bytes raw = lzc_decompress(packed);
  OutputFile out(out_path);
  out.write(raw);
  out.commit();
  std::printf("%s: %zu -> %zu bytes\n", to_utf8(out_path).c_str(), packed.size(), raw.size());
  return 0;
}

// Whole content of an entry, LZC-decompressed when it is a COMP stream.
Bytes read_plain(const ZFileset& set, const Entry& e) {
  Bytes raw = set.read(e);
  if (is_lzc(raw)) return lzc_decompress(raw);
  return raw;
}

int cmd_tpklist(const fs::path& rom, const std::string& filter) {
  const ZFileset set = ZFileset::open(rom);
  for (const Entry& e : set.entries()) {
    if (e.record.size == 0 || e.duplicate_of) continue;
    if (!filter.empty() && e.name.find(filter) == std::string::npos) continue;
    if (e.kind.id != "texture-pack" && e.kind.id != "bundle" && e.kind.id != "bundle-lzc") continue;
    Bytes data;
    try { data = read_plain(set, e); } catch (const std::exception&) { continue; }
    for (std::size_t off : find_tpks(data)) {
      const auto texs = parse_tpk(data, off);
      std::printf("# %s (index %u, sector %u, size %u) tpk@0x%zX textures %zu\n", e.name.c_str(), e.index,
                  e.record.sector, e.record.size, off, texs.size());
      for (const TpkTexture& t : texs)
        std::printf("%s\t%08X\t%ux%u\ttex %ux%u\tpsm %02X\tdata %llu\tpal %llu\n", t.name.c_str(), t.nameHash, t.w, t.h,
                    t.tw, t.th, t.psm, static_cast<unsigned long long>(t.dataOff),
                    static_cast<unsigned long long>(t.palOff));
    }
  }
  return 0;
}

std::uint32_t crc32_of(const std::uint8_t* p, std::size_t n, std::uint32_t crc = 0) {
  crc = ~crc;
  for (std::size_t i = 0; i < n; ++i) {
    crc ^= p[i];
    for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
  }
  return ~crc;
}

// Minimal PNG writer (stored deflate blocks, RGBA8): enough for a preview.
void write_png(const fs::path& path, std::uint32_t w, std::uint32_t h, const std::vector<std::uint32_t>& rgba) {
  Bytes raw;
  for (std::uint32_t y = 0; y < h; ++y) {
    raw.push_back(0);
    for (std::uint32_t x = 0; x < w; ++x) {
      const std::uint32_t v = rgba[static_cast<std::size_t>(y) * w + x];
      const std::uint32_t a = std::min<std::uint32_t>(255, ((v >> 24) & 0xFF) * 2);
      raw.push_back(static_cast<std::uint8_t>(v));
      raw.push_back(static_cast<std::uint8_t>(v >> 8));
      raw.push_back(static_cast<std::uint8_t>(v >> 16));
      raw.push_back(static_cast<std::uint8_t>(a));
    }
  }
  Bytes z{0x78, 0x01};
  std::uint32_t s1 = 1, s2 = 0;
  for (std::uint8_t b : raw) { s1 = (s1 + b) % 65521; s2 = (s2 + s1) % 65521; }
  for (std::size_t pos = 0; pos < raw.size(); pos += 65535) {
    const std::size_t n = std::min<std::size_t>(65535, raw.size() - pos);
    z.push_back(pos + n >= raw.size() ? 1 : 0);
    z.push_back(static_cast<std::uint8_t>(n)); z.push_back(static_cast<std::uint8_t>(n >> 8));
    z.push_back(static_cast<std::uint8_t>(~n)); z.push_back(static_cast<std::uint8_t>(~n >> 8));
    z.insert(z.end(), raw.begin() + static_cast<std::ptrdiff_t>(pos), raw.begin() + static_cast<std::ptrdiff_t>(pos + n));
  }
  const std::uint32_t ad = (s2 << 16) | s1;
  for (int i = 3; i >= 0; --i) z.push_back(static_cast<std::uint8_t>(ad >> (8 * i)));
  Bytes png{0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
  auto be32 = [&](Bytes& b, std::uint32_t v) { for (int i = 3; i >= 0; --i) b.push_back(static_cast<std::uint8_t>(v >> (8 * i))); };
  auto chunk = [&](const char* type, const Bytes& body) {
    be32(png, static_cast<std::uint32_t>(body.size()));
    Bytes tb(reinterpret_cast<const std::uint8_t*>(type), reinterpret_cast<const std::uint8_t*>(type) + 4);
    tb.insert(tb.end(), body.begin(), body.end());
    png.insert(png.end(), tb.begin(), tb.end());
    be32(png, crc32_of(tb.data(), tb.size()));
  };
  Bytes ihdr;
  be32(ihdr, w); be32(ihdr, h);
  for (int b : {8, 6, 0, 0, 0}) ihdr.push_back(static_cast<std::uint8_t>(b));
  chunk("IHDR", ihdr); chunk("IDAT", z); chunk("IEND", {});
  std::ofstream out(path, std::ios::binary);
  out.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
}

int cmd_tpkpng(const fs::path& rom, const std::string& entry, const std::string& tex, const fs::path& out) {
  const ZFileset set = ZFileset::open(rom);
  for (const Entry& e : set.entries()) {
    if (e.name != entry || e.record.size == 0) continue;
    const Bytes data = read_plain(set, e);
    for (std::size_t off : find_tpks(data))
      for (const TpkTexture& t : parse_tpk(data, off))
        if (t.name == tex) {
          std::vector<std::uint32_t> px;
          if (!decode_tpk_texture(data, t, px)) fail("texture '{}' uses a format the decoder does not cover", tex);
          write_png(out, t.w, t.h, px);
          std::printf("%s: %ux%u psm %02X\n", to_utf8(out).c_str(), t.w, t.h, t.psm);
          return 0;
        }
  }
  std::fprintf(stderr, "not found\n");
  return 1;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  SetConsoleOutputCP(CP_UTF8);
  try {
    if (argc < 2) return usage();
    const std::wstring cmd = argv[1];
    if (cmd == L"info" && argc == 3) return cmd_info(argv[2]);
    if (cmd == L"inventory" && argc >= 3) {
      bool sha = false;
      fs::path out;
      for (int i = 3; i < argc; ++i) {
        const std::wstring a = argv[i];
        if (a == L"--sha256") sha = true;
        else if (a == L"--out" && i + 1 < argc) out = argv[++i];
        else return usage();
      }
      return cmd_inventory(argv[2], sha, out);
    }
    if (cmd == L"unpack" && argc >= 4) {
      bool verify = false, repair = false;
      for (int i = 4; i < argc; ++i) {
        const std::wstring a = argv[i];
        if (a == L"--verify") verify = true;
        else if (a == L"--repair") repair = true;
        else return usage();
      }
      return cmd_unpack(argv[2], argv[3], verify, repair);
    }
    if (cmd == L"lzc" && argc == 4) return cmd_lzc(argv[2], argv[3]);
    if (cmd == L"tpklist" && argc >= 3) return cmd_tpklist(argv[2], argc >= 4 ? narrow(argv[3]) : std::string());
    if (cmd == L"tpkpng" && argc == 6) return cmd_tpkpng(argv[2], narrow(argv[3]), narrow(argv[4]), argv[5]);
    if (cmd == L"hash" && argc >= 3) {
      for (int i = 2; i < argc; ++i) {
        const std::string name = narrow(argv[i]);
        std::printf("%08X  %s\n", name_hash(name), name.c_str());
      }
      return 0;
    }
    return usage();
  } catch (const std::exception& e) {
    std::fprintf(stderr, "error: %s\n", e.what());
    return 1;
  }
}
