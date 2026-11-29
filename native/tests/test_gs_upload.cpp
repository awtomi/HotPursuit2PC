// Host-to-local image uploads (P4 of the performance plan): the block path must leave GS local memory byte for byte as the
// per-pixel path (HP2_UPLOAD_SLOW=1) does, for random rectangles in every transfer format - block aligned ones, ragged
// ones, wide ones, ones that wrap the 4 MiB - delivered in chunks of random size, over memory full of noise.
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

#include "gs.h"
#include "minitest.h"
#include "perf.h"

// CHECK with the case that failed in the message
#define CHECK_MSG(cond, text)                                                      \
  do {                                                                             \
    if (!(cond)) ::minitest::report(__FILE__, __LINE__, std::string(text));        \
  } while (0)

namespace {
using u32 = std::uint32_t;
using u64 = std::uint64_t;

struct Env {
  Env() {
    _putenv("HP2_GS_ASYNC=0");  // register writes act at once, on this thread
    _putenv("HP2_GS_THREADS=0");
    _putenv("HP2_GPU=0");
  }
} g_env;

struct Format { u32 psm; u32 bits; const char* name; };
const Format kFormats[] = {{0x00, 32, "CT32"}, {0x01, 24, "CT24"}, {0x02, 16, "CT16"}, {0x0A, 16, "CT16S"}, {0x13, 8, "T8"}, {0x14, 4, "T4"},
                           {0x1B, 8, "T8H"},   {0x24, 4, "T4HL"}, {0x2C, 4, "T4HH"}, {0x30, 32, "Z32"},   {0x31, 24, "Z24"}, {0x32, 16, "Z16"},
                           {0x3A, 16, "Z16S"}};

struct Trial { u32 psm, bp, bw, x0, y0, w, h; std::vector<std::uint8_t> data; std::vector<std::size_t> chunks; };

// Block size in pixels of a format's transfers (the block path's alignment).
void BlockSize(u32 psm, u32* bw, u32* bh) {
  switch (psm) {
    case 0x00: case 0x01: case 0x30: case 0x31: case 0x1B: case 0x24: case 0x2C: *bw = 8; *bh = 8; break;  // (the high-bit formats live in CT32 blocks)
    case 0x13: *bw = 16; *bh = 16; break;
    case 0x14: *bw = 32; *bh = 16; break;
    default: *bw = 16; *bh = 8; break;
  }
  if (psm == 0x1B) { *bw = 16; *bh = 16; }  // (T8H is addressed like CT32 but its pixels are 8 bits: any alignment must still match)
}

void Run(const Trial& t) {
  gs::RegWrite(0x50, (static_cast<u64>(t.bp) << 32) | (static_cast<u64>(t.bw) << 48) | (static_cast<u64>(t.psm) << 56));
  gs::RegWrite(0x51, (static_cast<u64>(t.x0) << 32) | (static_cast<u64>(t.y0) << 48));
  gs::RegWrite(0x52, t.w | (static_cast<u64>(t.h) << 32));
  gs::RegWrite(0x53, 0);
  std::size_t at = 0;
  for (std::size_t n : t.chunks) {
    gs::ImageData(t.data.data() + at, n);
    at += n;
  }
}

Trial MakeTrial(std::mt19937_64& rng, const Format& f, bool aligned) {
  const auto pick = [&](u32 lo, u32 hi) { return lo + static_cast<u32>(rng() % (hi - lo + 1)); };
  Trial t;
  t.psm = f.psm;
  u32 bw = 8, bh = 8;
  BlockSize(f.psm, &bw, &bh);
  t.bw = pick(1, 10);
  t.bp = rng() % 4 == 0 ? pick(0, 0x3FFF) : pick(0, 0x1FF) * 32;  // sometimes anywhere in the 4 MiB (blocks may wrap it), else page aligned
  if (aligned) {
    t.x0 = pick(0, 3) * bw;
    t.y0 = pick(0, 3) * bh;
    t.w = pick(1, 6) * bw;
    t.h = pick(1, 5) * bh;
    if (rng() % 3 == 0) t.h += pick(1, bh - 1);  // a ragged last block row
  } else {
    t.x0 = pick(0, 70);
    t.y0 = pick(0, 70);
    t.w = pick(1, 150);
    t.h = pick(1, 60);
  }
  if (rng() % 6 == 0) t.w = pick(1, 700);  // may be wider than its buffer (rows overlap)
  const std::size_t bytes = (static_cast<std::size_t>(t.w) * t.h * f.bits + 7) / 8;
  t.data.resize(bytes);
  for (auto& b : t.data) b = static_cast<std::uint8_t>(rng());
  for (std::size_t left = bytes; left;) {  // chunks of whole quadwords, the last one what is left
    std::size_t n = std::min<std::size_t>(left, 16u * pick(1, 400));
    t.chunks.push_back(n);
    left -= n;
  }
  return t;
}
}  // namespace

TEST(block_uploads_leave_memory_as_per_pixel_uploads_do) {
  std::mt19937_64 rng(0x5EED1234ull);
  std::size_t size = 0;
  gs::TestLocalMemory(&size);
  REQUIRE(size == (4u << 20));
  std::vector<std::uint8_t> noise(size);
  for (auto& b : noise) b = static_cast<std::uint8_t>(rng());
  std::vector<std::uint8_t> slow(size);
  const u64 blockRowsBefore = perf::Get(perf::g.blockRows);
  int trials = 0, differing = 0;
  for (const Format& f : kFormats)
    for (int i = 0; i < 60; ++i) {
      const Trial t = MakeTrial(rng, f, i % 3 != 0);
      gs::TestLoadLocalMemory(noise.data(), noise.size());
      gs::TestSetUploadSlow(1);
      Run(t);
      std::memcpy(slow.data(), gs::TestLocalMemory(nullptr), size);
      gs::TestLoadLocalMemory(noise.data(), noise.size());
      gs::TestSetUploadSlow(0);
      Run(t);
      const std::uint8_t* fast = gs::TestLocalMemory(nullptr);
      ++trials;
      if (std::memcmp(slow.data(), fast, size) != 0) {
        ++differing;
        std::size_t first = 0;
        while (slow[first] == fast[first]) ++first;
        CHECK_MSG(false, std::string(f.name) + " bp " + std::to_string(t.bp) + " bw " + std::to_string(t.bw) + " at " + std::to_string(t.x0) + "," +
                             std::to_string(t.y0) + " " + std::to_string(t.w) + "x" + std::to_string(t.h) + ": first difference at byte " + std::to_string(first));
      }
    }
  gs::TestSetUploadSlow(-1);
  CHECK_EQ(differing, 0);
  CHECK(trials >= 13 * 60);
  CHECK(perf::Get(perf::g.blockRows) > blockRowsBefore);  // the block path really ran
}

TEST(a_block_aligned_upload_of_every_format_uses_the_block_path) {
  std::mt19937_64 rng(77);
  for (const Format& f : kFormats) {
    if (f.psm == 0x01 || f.psm == 0x31 || f.psm == 0x1B || f.psm == 0x24 || f.psm == 0x2C) continue;  // masked writes: per-pixel by design
    u32 bw = 8, bh = 8;
    BlockSize(f.psm, &bw, &bh);
    Trial t;
    t.psm = f.psm;
    t.bp = 64;
    t.bw = 4;
    t.x0 = 0;
    t.y0 = 0;
    t.w = bw * 3;
    t.h = bh * 2;
    t.data.resize(static_cast<std::size_t>(t.w) * t.h * f.bits / 8);
    for (auto& b : t.data) b = static_cast<std::uint8_t>(rng());
    t.chunks = {t.data.size()};
    gs::TestSetUploadSlow(0);
    const u64 before = perf::Get(perf::g.blockRows);
    Run(t);
    CHECK_MSG(perf::Get(perf::g.blockRows) == before + 2, std::string(f.name) + " block rows");
  }
  gs::TestSetUploadSlow(-1);
}

TEST(upload_speed_report) {  // information only: ms for a block aligned 512x512 upload per format, per-pixel path against block path
  std::mt19937_64 rng(5);
  for (const Format& f : kFormats) {
    if (f.psm == 0x01 || f.psm == 0x31 || f.psm == 0x1B || f.psm == 0x24 || f.psm == 0x2C) continue;
    Trial t;
    t.psm = f.psm;
    t.bp = 0;
    t.bw = 8;
    t.x0 = t.y0 = 0;
    t.w = t.h = 256;
    t.data.resize(static_cast<std::size_t>(t.w) * t.h * f.bits / 8);
    for (auto& b : t.data) b = static_cast<std::uint8_t>(rng());
    t.chunks = {t.data.size()};
    double ms[2] = {0, 0};
    for (int mode = 0; mode < 2; ++mode) {
      gs::TestSetUploadSlow(mode);
      const auto t0 = std::chrono::steady_clock::now();
      for (int i = 0; i < 20; ++i) {
        t.data[0] = static_cast<std::uint8_t>(i);  // (a changed byte: the write happens)
        Run(t);
      }
      ms[mode] = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 20.0;
    }
    std::printf("    %-6s 256x256: per-pixel %.3f ms, block %.3f ms\n", f.name, ms[1], ms[0]);
  }
  gs::TestSetUploadSlow(-1);
}

MINITEST_MAIN()
