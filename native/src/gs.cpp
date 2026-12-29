#include "gs.h"
#include "present_repeat.h"
#include "screen_state.h"
#include "prim_fast.h"
#include <map>
#include <optional>

#include "adapter_pick.h"
#include "app_identity.h"
#include "apply_shortcut.h"
#include "close_ask.h"
#include "audio.h"
#include "colorpack.h"
#include "pacing.h"
#include "controls.h"
#include "gfx_device.h"
#include "i18n.h"
#include "frame_rate.h"
#include "dpi_util.h"
#include "monitor_enum.h"
#include "mouse_nav.h"
#include "overlay.h"
#include "auto_scale.h"
#include "overlay_ini.h"
#include "input_gate.h"
#include "pad_device.h"
#include "perf.h"
#include "present.h"
#include "stall_record.h"
#include "startup_card_draw.h"
#include "dev_hud.h"  // (empty unless HP2_DEV_HUD)
#include "gs_gpu.h"
#include "gs_lowres.h"
#include "hd_option.h"
#include "hw_budget.h"
#include "menu_repeat.h"
#include "nav_repeat.h"
#include "hwinfo.h"
#include "tex_content_cache.h"
#include "texture_pack.h"
#include "userdata.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <functional>
#include <immintrin.h>
#include <intrin.h>
#include <memory>
#include <mutex>
#include <filesystem>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace gs {
void FlushGs();  // (the GS thread: defined at the end) everything queued done
void StopGs();

// Development: threads the HP2_SAMPLE profiler also samples (each registers itself when it starts).
std::mutex g_profiledMutex;
std::vector<std::pair<std::string, void*>> g_profiled;
void RegisterProfiledThread(const char* group) {
  HANDLE h = nullptr;
  DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &h,
                  THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, 0);
  std::lock_guard<std::mutex> lock(g_profiledMutex);
  g_profiled.emplace_back(group, h);
}
std::vector<std::pair<std::string, void*>> ProfiledThreads() {
  std::lock_guard<std::mutex> lock(g_profiledMutex);
  return g_profiled;
}
namespace {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using i32 = std::int32_t;
using i64 = std::int64_t;

constexpr u32 kRamSize = 4u << 20;
std::vector<u8> g_mem;
Stats g_stats;
// Adds the time of a scope to a counter, in CPU time-stamp cycles (GetStats converts them to QPC ticks): it runs for every
// vertex, where two QueryPerformanceCounter calls cost ~0.15 us per triangle.
struct TscBase {
  u64 tsc;
  LARGE_INTEGER qpc;
  TscBase() : tsc(__rdtsc()) { QueryPerformanceCounter(&qpc); }
};
const TscBase g_tscBase;
struct Ticks {
  u64& total;
  u64 start;
  explicit Ticks(u64& t) : total(t), start(__rdtsc()) {}
  ~Ticks() { total += __rdtsc() - start; }
  Ticks(const Ticks&) = delete;
  Ticks& operator=(const Ticks&) = delete;
};
// GS set-up (report 97): timed once per vertex packet (DoGifPacket, GS thread), not twice per vertex; the clock reads in Kick were
// ~2 per vertex. A vertex written outside a packet (GIF paths 2 and 3) is still timed on its own. HP2_PRIM_FAST=0: per vertex.
bool g_timedPacket = false;  // the running packet is timed, Kick is inside it

u64 g_pageVersion[512] = {};  // bumped on every write into an 8 KB page of local memory (texture cache)
u64 g_memEpoch = 1;           // bumped wherever a page version is (any write into local memory): the per-primitive texture memo (GpuTexture)
// ---- pixel storage formats -------------------------------------------------------------------
enum Psm : u32 {
  CT32 = 0x00, CT24 = 0x01, CT16 = 0x02, CT16S = 0x0A, T8 = 0x13, T4 = 0x14, T8H = 0x1B, T4HL = 0x24, T4HH = 0x2C,
  Z32 = 0x30, Z24 = 0x31, Z16 = 0x32, Z16S = 0x3A
};

const int kBlk32[4][8] = {{0, 1, 4, 5, 16, 17, 20, 21}, {2, 3, 6, 7, 18, 19, 22, 23}, {8, 9, 12, 13, 24, 25, 28, 29}, {10, 11, 14, 15, 26, 27, 30, 31}};
const int kBlkZ32[4][8] = {{24, 25, 28, 29, 8, 9, 12, 13}, {26, 27, 30, 31, 10, 11, 14, 15}, {16, 17, 20, 21, 0, 1, 4, 5}, {18, 19, 22, 23, 2, 3, 6, 7}};
const int kCol32[2][8] = {{0, 1, 4, 5, 8, 9, 12, 13}, {2, 3, 6, 7, 10, 11, 14, 15}};
const int kBlk16[8][4] = {{0, 2, 8, 10}, {1, 3, 9, 11}, {4, 6, 12, 14}, {5, 7, 13, 15}, {16, 18, 24, 26}, {17, 19, 25, 27}, {20, 22, 28, 30}, {21, 23, 29, 31}};
const int kBlk16S[8][4] = {{0, 2, 16, 18}, {1, 3, 17, 19}, {8, 10, 24, 26}, {9, 11, 25, 27}, {4, 6, 20, 22}, {5, 7, 21, 23}, {12, 14, 28, 30}, {13, 15, 29, 31}};
const int kBlkZ16[8][4] = {{24, 26, 16, 18}, {25, 27, 17, 19}, {28, 30, 20, 22}, {29, 31, 21, 23}, {8, 10, 0, 2}, {9, 11, 1, 3}, {12, 14, 4, 6}, {13, 15, 5, 7}};
const int kBlkZ16S[8][4] = {{24, 26, 8, 10}, {25, 27, 9, 11}, {16, 18, 0, 2}, {17, 19, 1, 3}, {28, 30, 12, 14}, {29, 31, 13, 15}, {20, 22, 4, 6}, {21, 23, 5, 7}};
const int kCol16[2][16] = {{0, 2, 8, 10, 16, 18, 24, 26, 1, 3, 9, 11, 17, 19, 25, 27}, {4, 6, 12, 14, 20, 22, 28, 30, 5, 7, 13, 15, 21, 23, 29, 31}};
const int kBlk4[8][4] = {{0, 2, 8, 10}, {1, 3, 9, 11}, {4, 6, 12, 14}, {5, 7, 13, 15}, {16, 18, 24, 26}, {17, 19, 25, 27}, {20, 22, 28, 30}, {21, 23, 29, 31}};
const int kColWord[2][2][8] = {{{0, 1, 4, 5, 8, 9, 12, 13}, {2, 3, 6, 7, 10, 11, 14, 15}}, {{8, 9, 12, 13, 0, 1, 4, 5}, {10, 11, 14, 15, 2, 3, 6, 7}}};

enum class Kind { C32, C16, C16S, Z32, Z16, Z16S, I8, I4 };
Kind KindOf(u32 psm) {
  switch (psm) {
    case CT16: return Kind::C16;
    case CT16S: return Kind::C16S;
    case Z32: case Z24: return Kind::Z32;
    case Z16: return Kind::Z16;
    case Z16S: return Kind::Z16S;
    case T8: case T8H: return Kind::I8;
    case T4: case T4HL: case T4HH: return Kind::I4;
    default: return Kind::C32;
  }
}

struct PageGeometry { u32 w, h; };
PageGeometry PageOf(Kind k) {
  switch (k) {
    case Kind::C32: case Kind::Z32: return {64, 32};
    case Kind::I8: return {128, 64};
    case Kind::I4: return {128, 128};
    default: return {64, 64};
  }
}

// Offset of a pixel inside its 8 KB page, in bytes (for 4-bit pixels: in nibbles). Built once per format.
// (All eight tables are built together on the first use, once: several threads read them while drawing.)
std::vector<u32> g_pageOffset[8];
void BuildOffsetsOf(Kind k);
void BuildOffsets(Kind) {
  static std::once_flag once;
  std::call_once(once, [] {
    for (int i = 0; i < 8; ++i) BuildOffsetsOf(static_cast<Kind>(i));
  });
}
void BuildOffsetsOf(Kind k) {
  const PageGeometry pg = PageOf(k);
  std::vector<u32>& t = g_pageOffset[static_cast<int>(k)];
  if (!t.empty()) return;
  t.resize(pg.w * pg.h);
  for (u32 y = 0; y < pg.h; ++y)
    for (u32 x = 0; x < pg.w; ++x) {
      u32 off = 0;
      switch (k) {
        case Kind::C32: case Kind::Z32: {
          const int blk = (k == Kind::C32 ? kBlk32 : kBlkZ32)[y / 8][x / 8];
          const u32 col = (y % 8) / 2;
          off = static_cast<u32>(blk) * 256 + col * 64 + 4 * static_cast<u32>(kCol32[y & 1][x & 7]);
          break;
        }
        case Kind::C16: case Kind::C16S: case Kind::Z16: case Kind::Z16S: {
          const int blk = (k == Kind::C16 ? kBlk16 : k == Kind::C16S ? kBlk16S : k == Kind::Z16 ? kBlkZ16 : kBlkZ16S)[y / 8][x / 16];
          const u32 col = (y % 8) / 2;
          off = static_cast<u32>(blk) * 256 + col * 64 + 2 * static_cast<u32>(kCol16[y & 1][x & 15]);
          break;
        }
        case Kind::I8: {
          const int blk = kBlk32[y / 16][x / 16];
          u32 wy = y % 16, wx = x % 16;
          const u32 col = wy / 4;
          wy %= 4;
          u32 table = (wy & 2) >> 1;
          u32 byte = ((wx & 8) >> 2) + ((wy & 2) >> 1);
          table ^= (y / 4) & 1;
          wx &= 7;
          wy &= 1;
          off = static_cast<u32>(blk) * 256 + col * 64 + static_cast<u32>(kColWord[table][wy][wx]) * 4 + byte;
          break;
        }
        case Kind::I4: {
          const int blk = kBlk4[y / 16][x / 32];
          u32 wy = y % 16, wx = x % 32;
          const u32 col = wy / 4;
          wy %= 4;
          const u32 shift = (wx & 0x18) + ((wy & 2) << 1);
          const u32 nibble = shift / 4;
          const u32 sub = ((wy & 2) >> 1) ^ (col & 1);
          wx &= 7;
          wy &= 1;
          off = (col * 64 + static_cast<u32>(blk) * 256 + static_cast<u32>(kColWord[sub][wy][wx]) * 4) * 2 + nibble;
          break;
        }
      }
      t[y * pg.w + x] = off;
    }
}

// Address of a pixel: base block pointer (units of 256 bytes), buffer width in 64-pixel units. Returns the byte offset
// into local memory (for 4-bit pixels in nibbles).
u32 PixelAddress(u32 psm, u32 bp, u32 bw, u32 x, u32 y) {
  const Kind k = KindOf(psm);
  BuildOffsets(k);
  const PageGeometry pg = PageOf(k);
  const u32 perRow = std::max<u32>(1, bw * 64 / pg.w);
  const u32 page = x / pg.w + (y / pg.h) * perRow;
  const u32 off = g_pageOffset[static_cast<int>(k)][(y % pg.h) * pg.w + (x % pg.w)];
  const u32 base = bp * 256 + page * 8192;
  if (k == Kind::I4) return (base * 2 + off) & (kRamSize * 2 - 1);
  return (base + off) & (kRamSize - 1);
}

u32 ReadPixel(u32 psm, u32 bp, u32 bw, u32 x, u32 y) {  // raw stored value
  const u32 a = PixelAddress(psm, bp, bw, x, y);
  u32 v = 0;
  switch (KindOf(psm)) {
    case Kind::C32: case Kind::Z32:
      memcpy(&v, &g_mem[a & ~3u], 4);
      return psm == CT24 || psm == Z24 ? (v & 0xFFFFFF) : v;
    case Kind::C16: case Kind::C16S: case Kind::Z16: case Kind::Z16S: {
      u16 h;
      memcpy(&h, &g_mem[a & ~1u], 2);
      return h;
    }
    case Kind::I8: {
      v = g_mem[a];
      return v;
    }
    case Kind::I4: {
      const u8 b = g_mem[a >> 1];
      return (a & 1) ? (b >> 4) : (b & 15);
    }
  }
  return 0;
}

void WritePixel(u32 psm, u32 bp, u32 bw, u32 x, u32 y, u32 value, u32 mask = 0xFFFFFFFFu) {
  const u32 a = PixelAddress(psm, bp, bw, x, y);
  ++g_pageVersion[((KindOf(psm) == Kind::I4 ? a >> 1 : a) >> 13) & 511];
  ++g_memEpoch;
  switch (KindOf(psm)) {
    case Kind::C32: case Kind::Z32: {
      u32 old;
      memcpy(&old, &g_mem[a & ~3u], 4);
      u32 m = psm == CT24 || psm == Z24 ? (mask & 0x00FFFFFFu) : mask;
      old = (old & ~m) | (value & m);
      memcpy(&g_mem[a & ~3u], &old, 4);
      break;
    }
    case Kind::C16: case Kind::C16S: case Kind::Z16: case Kind::Z16S: {
      u16 old;
      memcpy(&old, &g_mem[a & ~1u], 2);
      const u16 m = static_cast<u16>(mask);
      old = static_cast<u16>((old & ~m) | (value & m));
      memcpy(&g_mem[a & ~1u], &old, 2);
      break;
    }
    case Kind::I8: g_mem[a] = static_cast<u8>(value); break;
    case Kind::I4: {
      u8& b = g_mem[a >> 1];
      b = (a & 1) ? static_cast<u8>((b & 0x0F) | ((value & 15) << 4)) : static_cast<u8>((b & 0xF0) | (value & 15));
      break;
    }
  }
}

u32 BitsOf(u32 psm) {
  switch (KindOf(psm)) {
    case Kind::C32: case Kind::Z32: return psm == CT24 || psm == Z24 ? 24 : 32;
    case Kind::I8: return 8;
    case Kind::I4: return 4;
    default: return 16;
  }
}


// ---- fast surface access (frame and depth buffers) and page change tracking (texture cache) ----------------
// Page sizes are powers of two (64x32, 64x64, 128x64, 128x128): shifts and masks instead of divisions in the per-pixel path.
struct Surf { Kind kind; u32 psm, base, perRow, pw, ph, pwShift, phShift; const u32* table; };
u32 Log2(u32 v) { u32 n = 0; while ((1u << n) < v) ++n; return n; }
Surf MakeSurf(u32 psm, u32 bp, u32 bw) {
  Surf s = {};
  s.kind = KindOf(psm);
  BuildOffsets(s.kind);
  const PageGeometry pg = PageOf(s.kind);
  s.psm = psm; s.base = bp * 256; s.pw = pg.w; s.ph = pg.h;
  s.pwShift = Log2(pg.w); s.phShift = Log2(pg.h);
  s.perRow = std::max<u32>(1, bw * 64 / pg.w);
  s.table = g_pageOffset[static_cast<int>(s.kind)].data();
  return s;
}
inline u32 SurfPage(const Surf& s, u32 x, u32 y) {  // byte address of the page holding (x, y)
  return (s.base + ((x >> s.pwShift) + (y >> s.phShift) * s.perRow) * 8192) & (kRamSize - 1);
}
inline u32 SurfOffset(const Surf& s, u32 x, u32 y) {  // offset inside the page (bytes; nibbles for 4-bit)
  return s.table[((y & (s.ph - 1)) << s.pwShift) + (x & (s.pw - 1))];
}
inline u32 SurfAddr(const Surf& s, u32 x, u32 y) { return (SurfPage(s, x, y) + SurfOffset(s, x, y)) & (kRamSize - 1); }
inline u32 SurfReadRaw(const Surf& s, u32 x, u32 y) {  // stored value (any format), through the precomputed surface
  const u32 page = SurfPage(s, x, y), off = SurfOffset(s, x, y);
  switch (s.kind) {
    case Kind::C32: case Kind::Z32: {
      u32 v;
      memcpy(&v, &g_mem[(page + off) & (kRamSize - 4)], 4);
      return s.psm == CT24 || s.psm == Z24 ? (v & 0xFFFFFF) : v;
    }
    case Kind::C16: case Kind::C16S: case Kind::Z16: case Kind::Z16S: {
      u16 h;
      memcpy(&h, &g_mem[(page + off) & (kRamSize - 2)], 2);
      return h;
    }
    case Kind::I8: return g_mem[(page + off) & (kRamSize - 1)];
    case Kind::I4: {
      const u32 a = (page * 2 + off) & (kRamSize * 2 - 1);
      const u8 b = g_mem[a >> 1];
      return (a & 1) ? (b >> 4) : (b & 15u);
    }
  }
  return 0;
}
inline u32 SurfRead(const Surf& s, u32 x, u32 y) {
  const u32 a = SurfAddr(s, x, y);
  if (s.kind == Kind::C32 || s.kind == Kind::Z32) {
    u32 v;
    memcpy(&v, &g_mem[a & ~3u], 4);
    return (s.psm == CT24 || s.psm == Z24) ? (v & 0xFFFFFF) : v;
  }
  u16 h;
  memcpy(&h, &g_mem[a & ~1u], 2);
  return h;
}
// Primitive drawing writes from several threads (rows split between them): the page versions of the
// texture cache are bumped once per primitive over its rectangle (BumpRect) instead of per pixel. Writes are whole 16/32-bit
// units, so pixels of different rows never share a word.
template <class Fn>
void ForPages(const Surf& s, int x0, int x1, int y0, int y1, Fn&& fn) {  // every page of `s` that the rectangle touches
  if (x1 < x0 || y1 < y0) return;
  for (u32 py = static_cast<u32>(y0) / s.ph; py <= static_cast<u32>(y1) / s.ph; ++py)
    for (u32 px = static_cast<u32>(x0) / s.pw; px <= static_cast<u32>(x1) / s.pw; ++px)
      fn(((s.base + (px + py * s.perRow) * 8192) & (kRamSize - 1)) >> 13);
}
void BumpRect(const Surf& s, int x0, int x1, int y0, int y1) {
  ++g_memEpoch;
  ForPages(s, x0, x1, y0, y1, [](u32 page) { ++g_pageVersion[page]; });
}

// ---- band-parallel drawing: synchronisation with the queued primitives ---------------------------------------------
// Pages that queued (not yet drawn) primitives write or read as frame/depth buffers. Anything that reads or writes GS
// memory outside the workers (texture and palette decoding, image transfers, the display read-out) first waits for the
// workers when it touches one of them.
// Each page remembers the queue position just after the last queued primitive that draws to (or depth-tests on) it; a
// sync waits until the workers have passed that position - not until everything queued is drawn (full barriers made the
// GS thread wait ~11% of its time, and longer in scenes of large sprites).
u64 g_pageJob[512] = {};
std::string g_waitNotes;  // (HP2_LOG_WAITS) long texture syncs, read with WaitNotes()
void DrawBarrier();          // (defined with the band pool) every queued primitive drawn
u64 NextJobEnd();            // the queue position after the primitive being queued
enum WaitReason { kWaitTexture, kWaitUpload, kWaitPalette, kWaitDisplay, kWaitFull };  // (perf line: why the GS thread waited)
void WaitForJobs(u64 end, int reason);   // every primitive before `end` drawn
void MarkPending(const Surf& s, int x0, int x1, int y0, int y1) {
  const u64 end = NextJobEnd();
  ForPages(s, x0, x1, y0, y1, [&](u32 page) { g_pageJob[page] = end; });
}
void SyncPages(u32 first, u32 count, int reason) {
  u64 end = 0;
  for (u32 i = 0; i < count; ++i) end = std::max(end, g_pageJob[(first + i) & 511]);
  if (end) WaitForJobs(end, reason);
}
void SyncRect(const Surf& s, int x0, int x1, int y0, int y1, int reason) {
  u64 end = 0;
  ForPages(s, x0, x1, y0, y1, [&](u32 page) { end = std::max(end, g_pageJob[page]); });
  if (end) WaitForJobs(end, reason);
}

// Spin windows (L7, hw_budget.h): with 4 or fewer logical CPUs a thread that spins waiting for work takes the core the driver or
// the presenter needs, so the windows are a tenth of what a bigger CPU gets. HP2_FIXED_SPINS=1: the same on every PC (as before).
u64 SpinWindow(u64 baseCycles) {
  static const bool fixed = std::getenv("HP2_FIXED_SPINS") != nullptr;
  return fixed ? baseCycles : hw::SpinCycles(baseCycles, hw::LogicalCpus());
}
int PauseWindow(int basePauses) {
  static const bool fixed = std::getenv("HP2_FIXED_SPINS") != nullptr;
  return fixed ? basePauses : hw::PauseSpins(basePauses, hw::LogicalCpus());
}

// ---- row-parallel rasterisation ------------------------------------------------------------------------
// Large primitives are split into blocks of rows shared by a pool of worker threads (one per extra core, up to 15)
// and the calling thread. Small ones run on the calling thread: the hand-off costs more than they do.
class RowPool {
 public:
  RowPool() {
    const char* env = std::getenv("HP2_GS_THREADS");  // (physical cores: hwinfo.h; HP2_CORES_LOGICAL=1 counts logical CPUs as before)
    const unsigned want = env ? static_cast<unsigned>(std::atoi(env)) : hw::RowWorkers(hw::PhysicalCores());
    for (unsigned i = 0; i < std::min(want, 15u); ++i) m_workers.emplace_back([this] { Worker(); });
  }
  ~RowPool() {
    {
      std::lock_guard<std::mutex> lock(m_mutex);
      m_quit = true;
      ++m_generation;
    }
    m_wake.notify_all();
    for (auto& t : m_workers) t.join();
  }
  // Calls fn(y) for every row in [y0, y1]; returns once all rows are done.
  template <class Fn>
  void Run(int y0, int y1, Fn&& fn) {
    if (m_workers.empty()) {
      for (int y = y0; y <= y1; ++y) fn(y);
      return;
    }
    std::function<void(int)> f = std::forward<Fn>(fn);
    {
      std::lock_guard<std::mutex> lock(m_mutex);
      m_fn = &f;
      m_next = y0;
      m_end = y1;
      m_busy = static_cast<int>(m_workers.size());
      ++m_generation;
    }
    m_wake.notify_all();
    Take();
    const stall::Scope hold(stall::Site::GsRowPool);
    std::unique_lock<std::mutex> lock(m_mutex);
    m_done.wait(lock, [this] { return m_busy == 0; });
    m_fn = nullptr;
  }

 private:
  static constexpr int kBlock = 4;  // rows per grab
  void Take() {
    for (;;) {
      const int y = m_next.fetch_add(kBlock);
      if (y > m_end) return;
      for (int r = y; r < y + kBlock && r <= m_end; ++r) (*m_fn)(r);
    }
  }
  void Worker() {
    hw::NameThread(L"row");
    u64 seen = 0;
    for (;;) {
      {
        std::unique_lock<std::mutex> lock(m_mutex);
        m_wake.wait(lock, [&] { return m_generation != seen; });
        seen = m_generation;
        if (m_quit) return;
      }
      Take();
      {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (--m_busy == 0) m_done.notify_one();
      }
    }
  }
  std::vector<std::thread> m_workers;
  std::mutex m_mutex;
  std::condition_variable m_wake, m_done;
  const std::function<void(int)>* m_fn = nullptr;
  std::atomic<int> m_next{0};
  int m_end = 0, m_busy = 0;
  u64 m_generation = 0;
  bool m_quit = false;
};
RowPool& Pool() {
  static RowPool pool;
  return pool;
}
constexpr i64 kParallelArea = 4096;  // bounding-box pixels from which a primitive is split between threads
std::atomic<u64> g_pixelCount{0}, g_texturedCount{0}, g_unsupportedTexels{0}, g_shadedCount{0};
thread_local u64 tl_shaded = 0;  // pixels given to Shade by this thread (written or not), flushed by CountPixels
std::atomic<u64> g_targetPixels[512] = {};  // diagnostic: pixels written per frame-buffer base page (FBP / 32)

// ---- register state -----------------------------------------------------------------------------
struct Vertex { i32 x, y; u32 z; float r, g, b, a, s, t, q, u, v; };
struct Ctx { u64 tex0 = 0, tex1 = 0, clamp = 0, xyoffset = 0, scissor = 0, alpha = 0, test = 0, frame = 0, zbuf = 0; };

u64 g_prim = 0;
Ctx g_ctx[2];
u64 g_rgbaq = 0, g_texa = 0, g_fogcol = 0, g_colclamp = 1, g_pabe = 0;
u64 g_dimx = 0, g_dthe = 0;  // DIMX (4x4 dither matrix, 16 nibbles) and DTHE (bit 0: dither on): used by 16-bit frame buffers only
float g_q = 1.0f;
u64 g_st = 0, g_uv = 0, g_fba[2] = {0, 0};
u64 g_bitbltbuf = 0, g_trxpos = 0, g_trxreg = 0, g_trxdir = 0;
Vertex g_queue[3];
int g_queued = 0;

// image transfer state: the destination surface is worked out once per transfer and the position advances pixel by pixel
// (the per-pixel generic address path cost 3-7 ms per refresh in races, where textures are uploaded every frame)
struct Transfer {
  bool active = false;
  u32 psm = 0, bp = 0, bw = 0, x0 = 0, y0 = 0, w = 0, h = 0, pos = 0;
  u32 x = 0, y = 0;            // next pixel
  u32 shift = 0, mask = ~0u;   // T8H / T4HL / T4HH: index bits placed in the alpha byte of a CT32 word
  bool written = false;        // pixels since the last page-version bump
  bool checked = false;        // `overTarget` was worked out (with the first data)
  bool overTarget = false;     // a GPU target covers the rectangle: what arrives replaces its picture even if memory held the same bytes
} g_xfer;
// The page versions of a transfer's rectangle are bumped when it completes, or before anything decodes texels or a palette
// while it is still running (bumping them for every chunk of image data cost ~3% of the game's thread).
void BumpTransferPages();
inline void FlushTransferPages() {
  if (g_xfer.written || g_xfer.overTarget) BumpTransferPages();
}

// privileged registers
u64 g_csr = 0, g_imr = 0xFF00, g_siglblid = 0;
void CsrTrace(char kind, u64 value);  // diagnostic ring of event-register activity (defined with PrivRead)  // GS_CSR event bits (0 SIGNAL, 1 FINISH, 2 HSINT, 3 VSINT, 4 EDWINT), GS_IMR, GS_SIGLBLID
void (*g_irqCallback)() = nullptr;
u64 g_pmode = 0, g_dispfb[2] = {0, 0}, g_display[2] = {0, 0}, g_smode2 = 0;

// ---- window ------------------------------------------------------------------------------------
std::mutex g_frameMutex;
std::vector<u32> g_frame;  // BGRA
int g_frameW = 640, g_frameH = 448;
std::atomic<bool> g_closed{false};
std::atomic<int> g_scalePercent{100};
HWND g_hwnd = nullptr;
std::thread g_windowThread;
bool g_gpuPicture = false;  // the window shows the GPU renderer's picture (under g_frameMutex)
std::uint64_t g_frameSeq = 0;                                       // bumped by Present (under g_frameMutex)
std::uint64_t g_pictureSeq = 0;                                     // bumped when the picture is a new one (under g_frameMutex)
std::deque<std::string> g_windowShot;                                          // development: next window picture to a file (under g_frameMutex)
HANDLE g_frameEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);  // wakes the window thread for a new frame
std::atomic<bool> g_d3dActive{false};                               // the D3D11 presenter draws (else GDI WM_PAINT)
constexpr UINT kMenuMessage = WM_APP + 2;                           // wParam: a ui::Input from the raw controller (MenuPad)
constexpr UINT kPadMessage = WM_APP + 1;                            // wParam: newly pressed pad buttons, bit 16 = menu toggle
// window thread only
ui::Settings g_settings;
bool g_overlayDirty = true, g_redraw = true;
std::vector<u32> g_overlayPixels;
int g_overlayW = 0, g_overlayH = 0;
RECT g_windowedRect = {};
const bool g_noActivate = std::getenv("HP2_NO_ACTIVATE") != nullptr;  // test runs: the window never takes the focus
const UINT g_swpActivate = g_noActivate ? SWP_NOACTIVATE : 0;

void ApplyDisplayMode(HWND h) {  // borderless full screen on the window's monitor, or back to the remembered window
  const LONG style = GetWindowLongW(h, GWL_STYLE);
  if (g_settings.fullscreen && (style & WS_OVERLAPPEDWINDOW)) {
    GetWindowRect(h, &g_windowedRect);
    MONITORINFO mi = {};
    mi.cbSize = sizeof mi;
    GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi);
    SetWindowLongW(h, GWL_STYLE, (style & ~WS_OVERLAPPEDWINDOW) | WS_POPUP);
    SetWindowPos(h, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top,
                 SWP_FRAMECHANGED | SWP_NOOWNERZORDER | g_swpActivate);
  } else if (!g_settings.fullscreen && !(style & WS_OVERLAPPEDWINDOW)) {
    SetWindowLongW(h, GWL_STYLE, (style & ~WS_POPUP) | WS_OVERLAPPEDWINDOW);
    SetWindowPos(h, nullptr, g_windowedRect.left, g_windowedRect.top, g_windowedRect.right - g_windowedRect.left,
                 g_windowedRect.bottom - g_windowedRect.top, SWP_FRAMECHANGED | SWP_NOZORDER | SWP_NOOWNERZORDER | g_swpActivate);
  }
}
// Effective DPI of a monitor (shcore.dll, loaded once; 96 when unknown). With the Per-Monitor-V2 manifest the frame metrics differ per monitor.
UINT MonitorDpi(HMONITOR m) {
  using GetDpiFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
  static const GetDpiFn fn = [] {
    HMODULE sh = LoadLibraryW(L"shcore.dll");
    return sh ? reinterpret_cast<GetDpiFn>(reinterpret_cast<void*>(GetProcAddress(sh, "GetDpiForMonitor"))) : nullptr;
  }();
  UINT x = 0, y = 0;
  if (m && fn && SUCCEEDED(fn(m, 0 /* MDT_EFFECTIVE_DPI */, &x, &y)) && x) return x;
  return dpiutil::kBaseDpi;
}
// ---- monitor choice (ADR 0040). Window thread only.
char g_displayLine[160] = {};  // HP2_DISPLAY test runs: the "display: monitor ..." log line, once (main.cpp logs it through TakeDisplayLine)
std::atomic<bool> g_displayReady{false};
char g_monitorDesc[200] = "monitor default";  // the chosen monitor, for the always-on "display:" line
bool g_missingNoted = false;                   // the "saved monitor not found" note was written for the current state
bool g_displayMissing = false;                 // HP2_DISPLAY names a monitor that is not connected: the window stays hidden
int g_placedMonitor = 0;                       // the Settings::monitor the window was last placed for
struct MonitorChoice {
  monenum::Monitor mon;
  bool valid = false;     // false: no monitor could be listed (Windows' default placement stays)
  bool explicitly = false;  // the player (or HP2_DISPLAY) chose one: the window is centred on it; Auto keeps Windows' default placement
};
// The monitor the window belongs on. HP2_DISPLAY=<id|n|auto> (test runs: id = the monitor's stable identity, what tools/test-env.ps1 passes;
// n = EnumDisplayMonitors order; auto = the non-primary monitor with the largest area, else the primary) wins over the player's choice
// (Settings::monitor, by identity). An id that no connected monitor has keeps the window hidden: a test never lands on another screen.
MonitorChoice ChooseWindowMonitor(const ui::Settings& s) {
  MonitorChoice c;
  const char* env = std::getenv("HP2_DISPLAY");
  const bool testRun = env && *env;
  // (Per-Monitor-V2 awareness comes from the embedded manifest, native/res/hp2-native.manifest: every rect here is in physical pixels, for
  // players and for test runs alike.)
  const std::vector<monenum::Monitor> mons = monenum::Enumerate();
  if (mons.empty()) return c;
  std::size_t pick = 0;
  if (testRun) {
    if (std::strcmp(env, "auto") == 0) {
      long long best = -1;
      for (std::size_t i = 0; i < mons.size(); ++i) {
        const long long area = static_cast<long long>(mons[i].rcMonitor.right - mons[i].rcMonitor.left) * (mons[i].rcMonitor.bottom - mons[i].rcMonitor.top);
        if (!mons[i].info.primary && area > best) { best = area; pick = i; }
      }
      if (best < 0)
        for (std::size_t i = 0; i < mons.size(); ++i) if (mons[i].info.primary) pick = i;
    } else if (std::strspn(env, "0123456789") == std::strlen(env)) {
      pick = std::min<std::size_t>(std::strtoull(env, nullptr, 10), mons.size() - 1);
    } else {
      const int found = monpick::FindSaved(monenum::Infos(mons), env, "", 0, 0);
      g_displayMissing = found < 0;
      pick = found < 0 ? 0 : static_cast<std::size_t>(found);
    }
    const RECT& rc = mons[pick].rcMonitor;
    if (g_displayMissing)
      snprintf(g_displayLine, sizeof g_displayLine, "display: the HP2_DISPLAY monitor is not connected: the window stays hidden");
    else
      snprintf(g_displayLine, sizeof g_displayLine, "display: monitor %zu %ld,%ld,%ld,%ld (%s) %s", pick, rc.left, rc.top, rc.right, rc.bottom,
               mons[pick].info.primary ? "primary" : "secondary", mons[pick].info.name.c_str());
    g_displayReady = true;
  } else {
    const monpick::Saved sv = ui::MonitorSavedFor(s.monitor);
    const int idx = monpick::ChooseMonitor(monenum::Infos(mons), sv.id, sv.device, sv.w, sv.h);
    pick = idx < 0 ? 0 : static_cast<std::size_t>(idx);
  }
  c.mon = mons[pick];
  c.valid = true;
  c.explicitly = testRun || s.monitor != 0;
  snprintf(g_monitorDesc, sizeof g_monitorDesc, "%s%s", monpick::FormatLabel(static_cast<int>(pick), c.mon.info).c_str(),
           testRun ? " (HP2_DISPLAY)" : s.monitor != 0 ? " (chosen)" : " (auto)");
  return c;
}
RECT CentredIn(const RECT& r, const RECT& area) {  // the same size (cut to the area), in the middle of the area
  const LONG w = std::min(r.right - r.left, area.right - area.left), h = std::min(r.bottom - r.top, area.bottom - area.top);
  const LONG x = area.left + (area.right - area.left - w) / 2, y = area.top + (area.bottom - area.top - h) / 2;
  return RECT{x, y, x + w, y + h};
}
// Puts the window on the chosen monitor: full screen covers its rcMonitor; a window that is not on it moves, centred in its work area.
// A window already on it stays where the player put it. (The remembered window of a full-screen session follows too.)
void PlaceOnChosenMonitor(HWND h) {
  if (!h) return;
  const MonitorChoice c = ChooseWindowMonitor(g_settings);
  if (!c.valid) return;
  const RECT& mon = c.mon.rcMonitor;
  const RECT& work = c.mon.rcWork;
  RECT wr = {};
  GetWindowRect(h, &wr);
  if (!(GetWindowLongW(h, GWL_STYLE) & WS_OVERLAPPEDWINDOW)) {  // borderless full screen
    const POINT mid = {(g_windowedRect.left + g_windowedRect.right) / 2, (g_windowedRect.top + g_windowedRect.bottom) / 2};
    if (g_windowedRect.right <= g_windowedRect.left || !PtInRect(&mon, mid)) g_windowedRect = CentredIn(g_windowedRect.right > g_windowedRect.left ? g_windowedRect : RECT{0, 0, 1280, 720}, work);
    if (!EqualRect(&wr, &mon))
      SetWindowPos(h, HWND_TOP, mon.left, mon.top, mon.right - mon.left, mon.bottom - mon.top, SWP_NOOWNERZORDER | g_swpActivate);
  } else {
    const POINT mid = {(wr.left + wr.right) / 2, (wr.top + wr.bottom) / 2};
    if (!PtInRect(&mon, mid)) {
      const RECT r = CentredIn(wr, work);
      SetWindowPos(h, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOOWNERZORDER | g_swpActivate);
    }
  }
  g_placedMonitor = g_settings.monitor;
}
// A saved monitor that is not connected: the primary one is used and the ini keeps the choice; said once per state in <exe>.log.
void NoteMonitorState() {
  const bool missing = ui::SavedMonitorMissing();
  if (missing && !g_missingNoted) {
    const monpick::Saved sv = monenum::LoadSaved(ui::IniPath());
    present::Note(("display: saved monitor " + (sv.device.empty() ? sv.id : sv.device) + " not found, using the primary monitor (the choice stays in hp2native.ini)").c_str());
  }
  g_missingNoted = missing;
}
// The renderer settings, handed from the window thread to the GS thread (applied there between frames: DoPresent).
std::atomic<int> g_wantRenderer{-1}, g_wantScale{1}, g_wantWide{-1}, g_want60{-1};
std::atomic<int> g_wantMode{1};  // Settings::frameRate (2..6: experimental presentation multiples / Auto-match; FrameRate60 stays true)
std::atomic<bool> g_wantHudEdges{true};  // Settings::hudEdges
std::atomic<bool> g_wantLetterboxWide{true};  // Settings::letterboxWide
std::atomic<bool> g_wantLowResDust{true};  // Settings::lowResDust
std::atomic<int> g_wantAniso{16};  // Settings::aniso as a tap count
std::atomic<bool> g_wantSharpen{false};  // Settings::sharpen > 0 (the renderer then collects the HUD / text mask)
std::atomic<int> g_wantHdFilter{-1};  // Settings::hdFilter (L10, ADR 0051)
std::atomic<bool> g_wantAutoRes{true};      // Settings::autoResolution (L12)
std::atomic<int> g_lowResDustOverride{-1};  // OverrideLowResDust
std::atomic<bool> g_stepUpAsked{false};     // RequestResolutionStepUp
std::atomic<bool> g_stepDownAsked{false};  // RequestResolutionStepDown: for the GS thread's next frame
std::atomic<int> g_drawScale{1};            // the GPU renderer's scale (0: not drawing on the GPU), for DrawScale
std::atomic<bool> g_widePicture{false};  // the game draws for 16:9 (SetWidePicture, once at start)
std::atomic<int> g_movie{0};             // the full-screen movie playing (SetFullScreenMovie), 0 none
std::atomic<std::uint32_t> g_movieSector{0};  // the AVI's first sector of that movie (movie_fit.h)
void PublishRendererSettings(const ui::Settings& s) {
  g_wantScale = ui::ResolutionScale(s);  // (automatic: auto_scale.h)
  g_wantWide = s.aspect == 0 ? 1 : 0;
  g_want60 = s.frameRate >= 1 ? 1 : 0;  // (the multiples keep the game's 60 Hz simulation: only the presents repeat)
  g_wantMode = s.frameRate;
  g_wantRenderer = s.renderer;
  g_wantHudEdges = s.hudEdges != 0;
  g_wantLetterboxWide = s.letterboxWide != 0;
  g_wantAniso = 1 << std::clamp(s.aniso, 0, 4);
  g_wantSharpen = s.sharpen > 0;
  g_wantHdFilter = s.hdFilter;
  g_wantLowResDust = s.lowResDust != 0;
  g_wantAutoRes = s.autoResolution != 0;
  mousenav::SetEnabled(s.mouseMenus != 0);  // "Mouse in game menus"
  ctl::SetActivePadLayout(s.padLayout);  // the controller layout (F1 menu): PadPoll reads it
  ctl::SetDeadzone(s.deadzone);          // the sticks' dead zone (launcher Settings / [controls] deadzone)
  rumble::Live() = rumble::Clamp(s.rumble);  // the vibration strength (F1 Controls tab / [controls] rumble)
}

// hp2native.ini is written once, when the menu closes (or the window ends), not at each press or Apply: g_settingsDirty.
bool g_settingsDirty = false;
void FlushSettings() {
  if (!g_settingsDirty) return;
  g_settingsDirty = false;
  ui::Save(g_settings);
  ui::SaveHd(g_settings.hdTextures);
}
int g_hdApplied = -1;  // the HD Textures option the texture pack and the GPU renderer run with
void ApplyHdTextures() {
  if (g_hdApplied < 0 || g_settings.hdTextures == g_hdApplied) return;
  const int before = g_hdApplied, now = g_settings.hdTextures;
  g_hdApplied = now;
  texpack::SetHd(hdopt::Enabled(now), hdopt::ScaleOf(now, hdopt::kDefaultScale));
  // the GPU copies only change for on/off and for the real-time upscaler's factor (min(scale, 4)): 4x <-> 8x reloads nothing
  const bool offOn = hdopt::Enabled(before) != hdopt::Enabled(now);
  const bool factor = std::min(hdopt::ScaleOf(before, 4), 4) != std::min(hdopt::ScaleOf(now, 4), 4);
  if (offOn || (hdopt::Enabled(now) && factor)) gpu::ReloadHd();
}
// The screen the window is on decides the automatic internal resolution (auto_scale.h). A change takes the same live path as the
// F1 menu's resolution row (gpu::SetScale, between frames).
void NoteOutputHeight(HWND h) {
  static int lines = 0;
  if (!h || IsIconic(h)) return;  // (a minimised window is nowhere)
  MONITORINFO mi = {sizeof(MONITORINFO)};
  if (!GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi)) return;
  const int now = mi.rcMonitor.bottom - mi.rcMonitor.top;
  if (now == lines) return;
  lines = now;
  ui::SetOutputHeight(now);
  if (g_settings.resolution != autoscale::kIndex) return;
  PublishRendererSettings(g_settings);
  present::Note(("display: automatic internal resolution " + std::to_string(ui::ResolutionScale(g_settings)) + "x for a " + std::to_string(now) + "-line screen").c_str());
  g_overlayDirty = g_redraw = true;
}
void SettingsChanged(HWND h) {
  g_settingsDirty = true;
  audio::SetVolumes(g_settings.vol);
  PublishRendererSettings(g_settings);
  ApplyHdTextures();
  if (g_settings.monitor != g_placedMonitor) PlaceOnChosenMonitor(h);  // Monitor row: the window moves at once, no restart
  ApplyDisplayMode(h);
  NoteOutputHeight(h);
  g_overlayDirty = g_redraw = true;
}
void ResetMenuRepeaters(bool tabsToo);
void MenuInput(HWND h, ui::Input in) {
  // A tab switch: the directions start afresh. The tab repeaters are NOT reset here: a held Q/E/LB/RB would read as a new edge at the
  // next poll and switch tabs again at every pass.
  if (in == ui::Input::PrevTab || in == ui::Input::NextTab) ResetMenuRepeaters(false);
  if (ui::Navigate(in, g_settings)) SettingsChanged(h);
  if (ui::TakeQuit()) PostMessageW(h, WM_CLOSE, 0, 0);  // Quit game: the same ending as the window's close button
  g_redraw = true;  // (the picture is drawn again only when ui::Signature changes: WindowThread)
}
// The menu's own key / button input on a real clock (nav_repeat.h): edge + 40 ms release debounce, repeat from 240 ms every 95 ms for
// the directions, one step per press for the tab keys. Polled at every pass of the window thread (not once per game refresh);
// WM_KEYDOWN (and Windows' typematic repeat) is ignored for the arrows and Q/E while the menu is open.
double MenuNowMs() {
  static const double perMs = [] {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    return static_cast<double>(f.QuadPart) / 1000.0;
  }();
  LARGE_INTEGER c;
  QueryPerformanceCounter(&c);
  return static_cast<double>(c.QuadPart) / perMs;
}
navrep::Repeater g_navKey[4] = {navrep::Repeater(navrep::kDir), navrep::Repeater(navrep::kDir), navrep::Repeater(navrep::kDir),
                                navrep::Repeater(navrep::kDir)};  // up, down, left, right (ui::Input 0..3)
navrep::Repeater g_navPad[4] = {navrep::Repeater(navrep::kDir), navrep::Repeater(navrep::kDir), navrep::Repeater(navrep::kDir),
                                navrep::Repeater(navrep::kDir)};
navrep::Repeater g_navTabKey[2] = {navrep::Repeater(navrep::kTab), navrep::Repeater(navrep::kTab)};  // Q, E
navrep::Repeater g_navTabPad[2] = {navrep::Repeater(navrep::kTab), navrep::Repeater(navrep::kTab)};  // LB, RB
void ResetMenuRepeaters(bool tabsToo) {
  for (auto& r : g_navKey) r.Reset();
  for (auto& r : g_navPad) r.Reset();
  if (!tabsToo) return;
  for (auto& r : g_navTabKey) r.Reset();
  for (auto& r : g_navTabPad) r.Reset();
}
bool g_menuPrimed = false;               // the first poll after opening only learns what is already held
void PollMenuDevices(HWND h) {
  static const bool noInput = std::getenv("HP2_NO_INPUT") != nullptr;
  static unsigned padPrev = 0;
  const double now = MenuNowMs();
  const bool primed = g_menuPrimed;
  g_menuPrimed = true;
  static const int kKeys[4] = {VK_UP, VK_DOWN, VK_LEFT, VK_RIGHT};
  const bool focused = !noInput && GetForegroundWindow() == h;
  const bool modifier = ((GetAsyncKeyState(VK_CONTROL) | GetAsyncKeyState(VK_MENU) | GetAsyncKeyState(VK_SHIFT)) & 0x8000) != 0;
  for (int i = 0; i < 4 && ui::Visible(); ++i) {  // the keyboard: polled (WM_KEYDOWN is ignored for the arrows)
    const bool down = focused && (GetAsyncKeyState(kKeys[i]) & 0x8000) != 0;
    if (g_navKey[i].Step(now, down) && primed) MenuInput(h, static_cast<ui::Input>(i));
  }
  for (int i = 0; i < 2 && ui::Visible(); ++i) {  // Q / E: previous / next tab (no modifier)
    const bool down = focused && !modifier && (GetAsyncKeyState(i == 0 ? 'Q' : 'E') & 0x8000) != 0;
    if (g_navTabKey[i].Step(now, down) && primed) MenuInput(h, i == 0 ? ui::Input::PrevTab : ui::Input::NextTab);
  }
  // the controller in use (pad_device.h; raw XInput, so any controller layout works): D-pad / left stick move and change, A accepts, B goes back,
  // Start applies (not together with Back: that pair is the menu's open / close chord)
  unsigned held = 0;
  {
    ctl::PadState st;
    if (paddev::Pad().Read(st)) {
      static padgate::FocusGate gate;
      st = gate.Filter(st, focused);  // (E2: as the keyboard above)
      held = st.buttons & 0x733Fu;  // D-pad, Start / Back, A / B, LB / RB, X (apply_shortcut.h)
      const int dead = 16000;
      if (std::abs(st.lx) > dead || std::abs(st.ly) > dead) {  // the larger axis picks the direction
        if (std::abs(st.ly) >= std::abs(st.lx)) held |= st.ly > 0 ? 0x0001u : 0x0002u;
        else held |= st.lx < 0 ? 0x0004u : 0x0008u;
      }
    }
  }
  static const unsigned kPadBit[8] = {0x0001, 0x0002, 0x0004, 0x0008, 0x1000, 0x2000, 0x0010, applyshortcut::kPadMask};
  for (int i = 0; i < 8 && ui::Visible(); ++i) {  // 6 = Start, 7 = X: both are Input::Apply
    const bool down = (held & kPadBit[i]) != 0;
    bool fire;
    if (i < 4) {
      fire = g_navPad[i].Step(now, down) != 0;
    } else {
      fire = down && !(padPrev & kPadBit[i]);
      if (i == 6 && (held & 0x0020u)) fire = false;
    }
    if (fire && primed) MenuInput(h, static_cast<ui::Input>(std::min(i, 6)));
  }
  for (int i = 0; i < 2 && ui::Visible(); ++i) {  // LB / RB
    const bool down = (held & (i == 0 ? 0x0100u : 0x0200u)) != 0;
    if (g_navTabPad[i].Step(now, down) && primed) MenuInput(h, i == 0 ? ui::Input::PrevTab : ui::Input::NextTab);
  }
  padPrev = held;
}
// Mouse pointer: hidden after 3 s without moving (it comes back on the next move); the F1 menu keeps it visible (it is clickable).
bool g_cursorHidden = false;
std::atomic<int> g_escape{0};  // an Esc press waiting for the game's pad poll
std::atomic<bool> g_progressAtRisk{false};  // (SetProgressAtRisk, close_ask.h)
POINT g_lastMouse = {-1, -1};
ULONGLONG g_lastMouseMove = 0;
constexpr ULONGLONG kCursorHideMs = 3000;
void ShowCursorNow() {
  g_cursorHidden = false;
  mousenav::SetCursorHidden(false);
  g_lastMouseMove = GetTickCount64();
  SetCursor(LoadCursorW(nullptr, IDC_ARROW));
}
void UpdateCursor(HWND h) {  // each pass of the window thread's loop
  if (ui::Visible()) {
    if (g_cursorHidden) ShowCursorNow();
    return;
  }
  if (g_cursorHidden || GetTickCount64() - g_lastMouseMove < kCursorHideMs || GetForegroundWindow() != h) return;
  POINT p = {};
  RECT rc = {};
  GetCursorPos(&p);
  ScreenToClient(h, &p);
  GetClientRect(h, &rc);
  if (!PtInRect(&rc, p)) return;  // (outside the picture the pointer is the system's)
  g_cursorHidden = true;
  mousenav::SetCursorHidden(true);  // (a hidden pointer: the mouse leaves the game's menus alone)
  SetCursor(nullptr);
}
void MouseMenu(HWND h, LPARAM l, int kind, int wheel = 0) {  // kind: 0 move, 1 left, 2 right, 3 wheel
  RECT rc = {};
  GetClientRect(h, &rc);
  POINT p = {static_cast<int>(static_cast<short>(LOWORD(l))), static_cast<int>(static_cast<short>(HIWORD(l)))};
  if (kind == 3) ScreenToClient(h, &p);  // (the wheel message carries screen coordinates)
  bool applied = false, redraw = false;
  if (kind == 0) redraw = ui::MouseMove(p.x, p.y, rc.right, rc.bottom);
  else if (kind == 3) applied = ui::MouseWheel(wheel, p.x, p.y, rc.right, rc.bottom, g_settings), redraw = true;
  else applied = ui::MouseButton(kind == 1 ? ui::MouseBtn::Left : ui::MouseBtn::Right, p.x, p.y, rc.right, rc.bottom, g_settings), redraw = true;
  if (applied) SettingsChanged(h);
  if (ui::TakeQuit()) PostMessageW(h, WM_CLOSE, 0, 0);
  if (redraw) g_redraw = true;  // (ui::Signature decides whether the picture changed)
}
// ---- the startup controls card (ADR 0037 C): state of the window thread ----
startupcard::Card g_card;
startupcard::Trigger g_cardTrigger;
void ToggleMenu() {
  if (!g_d3dActive) return;  // the menu needs the D3D11 presenter
  g_card.Dismiss(MenuNowMs());  // F1 closes the card (it fades out under the menu) and opens the menu as usual
  ui::Toggle();
  g_menuPrimed = false;
  ResetMenuRepeaters(true);
  g_escape.store(0);  // nothing queued crosses the menu
  g_overlayDirty = g_redraw = true;
}

// Stall record (report 53r): one line with the clock and the number of monitors before and after a display or device change,
// and the event for the watcher. Nothing while the record is off. (Window thread.)
int g_monitorsSeen = 0;  // the count of the line before (set when the window is made)
void NoteDisplayEvent(const char* what, stall::Event event) {
  if (!stall::g_on) return;
  stall::NoteEvent(event);
  SYSTEMTIME st;
  GetLocalTime(&st);
  char text[128];
  const int monitors = GetSystemMetrics(SM_CMONITORS);
  std::snprintf(text, sizeof text, "%s, %d monitor(s), %d before%s", what, monitors, g_monitorsSeen,
                stall::ClockText(st.wHour, st.wMinute, st.wSecond, st.wMilliseconds).c_str());
  present::Note(text);
  g_monitorsSeen = monitors;
}

stall::Burst g_deviceNotes;  // device messages can come by the dozen (window thread)


bool g_moving = false;  // inside the window's move / size loop (window thread)
LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
  switch (m) {
    case WM_SYSCOMMAND:
      // E6: only the player's own close (X, Alt+F4, taskbar) may be asked about. WM_CLOSE itself (the game's ending, F1 Quit,
      // scripts, device lost) and a Windows shutdown never come here.
      if ((w & 0xFFF0) == SC_CLOSE && closeask::Ask(g_d3dActive && !present::DeviceLost(), g_progressAtRisk, ui::QuitQuestionShowing())) {
        if (IsIconic(h)) ShowWindow(h, SW_RESTORE);
        if (!ui::Visible()) ToggleMenu();
        ui::AskQuit();
        present::Note("close: progress may be unsaved, asking first");
        g_overlayDirty = g_redraw = true;
        return 0;
      }
      break;
    case WM_CLOSE: g_closed = true; DestroyWindow(h); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_DISPLAYCHANGE:  // a monitor was plugged / unplugged or changed mode: the list is read again and the window is put back on the chosen monitor
      NoteDisplayEvent("display change: before", stall::Event::DisplayChange);
      if (g_d3dActive) present::InvalidateRefreshHz();
      ui::RefreshMonitors(g_settings);
      PlaceOnChosenMonitor(h);
      NoteMonitorState();
      NoteOutputHeight(h);
      g_overlayDirty = g_redraw = true;
      NoteDisplayEvent("display change: after", stall::Event::DisplayHandled);
      return DefWindowProcW(h, m, w, l);
    case WM_DEVICECHANGE:  // (top-level windows get the device tree broadcast without asking; only noted)
      if (!stall::g_on || !g_deviceNotes.Allow(stall::NowMs())) break;
      {
        char before[64] = "device change: before";
        if (const unsigned skipped = g_deviceNotes.TakeSkipped()) std::snprintf(before, sizeof before, "device change: before (%u earlier not noted)", skipped);
        NoteDisplayEvent(before, stall::Event::DeviceChange);
        const LRESULT handled = DefWindowProcW(h, m, w, l);
        NoteDisplayEvent("device change: after", stall::Event::DeviceHandled);
        return handled;
      }
    case WM_DPICHANGED: {  // the window moved to a monitor with another scale (or the scale was changed): all rects are physical pixels
      const bool full = !(GetWindowLongW(h, GWL_STYLE) & WS_OVERLAPPEDWINDOW);  // borderless full screen: never resized, it stays on its monitor rectangle
      if (dpiutil::UseSuggestedRect(full)) {
        const RECT* r = reinterpret_cast<const RECT*>(l);
        SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE);
      }
      g_overlayDirty = g_redraw = true;
      return 0;
    }
    case WM_MOVE:
      if (g_d3dActive) present::InvalidateRefreshHz();
      if (!g_moving) NoteOutputHeight(h);  // (a drag over two screens: the resolution changes once, where it ends)
      return 0;
    case WM_ENTERSIZEMOVE: g_moving = true; return 0;
    case WM_EXITSIZEMOVE:
      g_moving = false;
      NoteOutputHeight(h);
      return 0;
    case WM_SIZE:
      if (g_d3dActive) present::Resize();
      g_overlayDirty = g_redraw = true;
      return 0;
    case WM_SYSKEYDOWN:
      if (w == VK_RETURN && (l & (1 << 29))) {  // Alt+Enter
        g_settings.fullscreen ^= 1;
        SettingsChanged(h);
#ifdef HP2_AUTOPILOT
        RECT r = {};
        GetWindowRect(h, &r);
        std::snprintf(g_displayLine, sizeof g_displayLine, "test: Alt+Enter: %s, window %ld,%ld %ldx%ld, frame %s", g_settings.fullscreen ? "full screen" : "window", r.left, r.top, r.right - r.left, r.bottom - r.top,
                     GetWindowLongW(h, GWL_STYLE) & WS_OVERLAPPEDWINDOW ? "yes" : "no");
        g_displayReady = true;  // (logged as the display line is)
#endif
        return 0;
      }
      break;
    case WM_KEYDOWN:
      switch (w) {
        case VK_F1: if (!(l & (1 << 30))) ToggleMenu(); return 0;  // (held: no flicker)
        case VK_F11: g_settings.fullscreen ^= 1; SettingsChanged(h); return 0;
        case VK_F12:  // screenshot: <folder of the executable>\screenshots (the launcher's gallery)
          if (g_d3dActive) {
            static std::wstring folder;  // the presenter keeps the pointer until its next Draw
            folder = (userdata::Root() / L"screenshots").wstring();
            present::RequestScreenshot(folder.c_str());
            g_redraw = true;
          }
          return 0;
        default: break;
      }
      if (ui::Visible()) {
        const bool typematic = (l & (1 << 30)) != 0;  // Windows' own repeat: the menu repeats by itself (PollMenuDevices)
        switch (w) {
          case VK_UP: case VK_DOWN: case VK_LEFT: case VK_RIGHT: case 'Q': case 'E':
            return 0;  // (polled by PollMenuDevices: one repeat controller for every device)
          case VK_RETURN: case VK_SPACE: if (!typematic) MenuInput(h, ui::Input::Accept); return 0;
          case VK_F5: if (!typematic) MenuInput(h, ui::Input::Apply); return 0;  // apply_shortcut.h
          case VK_ESCAPE: case VK_BACK: if (!typematic) MenuInput(h, ui::Input::Back); return 0;
          default: break;
        }
      }
      if (w == VK_ESCAPE) {  // the game's Back / Start (main.cpp PadPoll); bit 30 = auto-repeat
        if (g_card.Visible() && g_card.phase() != startupcard::Phase::Out) {  // the startup card is up: this press closes it, the game never sees it
          if (!(l & (1 << 30))) g_card.Dismiss(MenuNowMs());
          g_redraw = true;
          return 0;
        }
        if (!(l & (1 << 30))) g_escape.store(1);
        return 0;
      }
      break;
    case WM_SETCURSOR:
      if (LOWORD(l) == HTCLIENT && g_cursorHidden && !ui::Visible()) {
        SetCursor(nullptr);
        return TRUE;
      }
      break;
    case WM_MOUSEMOVE: {
      const POINT p = {static_cast<int>(static_cast<short>(LOWORD(l))), static_cast<int>(static_cast<short>(HIWORD(l)))};
      if (p.x == g_lastMouse.x && p.y == g_lastMouse.y) return 0;  // (no real movement)
      g_lastMouse = p;
      ShowCursorNow();
      if (ui::Visible()) MouseMenu(h, l, 0);
      else mousenav::OnMove(p.x, p.y);  // (the game's own menus)
      return 0;
    }
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
      ShowCursorNow();
      if (ui::Visible()) {
        MouseMenu(h, l, m == WM_LBUTTONDOWN ? 1 : 2);
      } else {
        mousenav::OnMove(static_cast<int>(static_cast<short>(LOWORD(l))), static_cast<int>(static_cast<short>(HIWORD(l))));
        mousenav::OnButton(m == WM_LBUTTONDOWN);
      }
      return 0;
    case WM_MOUSEWHEEL:
      ShowCursorNow();
      if (ui::Visible()) MouseMenu(h, l, 3, GET_WHEEL_DELTA_WPARAM(w));
      else mousenav::OnWheel(GET_WHEEL_DELTA_WPARAM(w));
      return 0;
    case kPadMessage:
      if (w & 0x10000) { ToggleMenu(); return 0; }
      if (w & 0x20000) {  // open from the game's menu
        if (!ui::Visible()) {
          ToggleMenu();
          ui::SetOpenedFromGame(true);
        }
        return 0;
      }
      return 0;  // (the menu's navigation comes from the raw controller: kMenuMessage)
    case kMenuMessage:
      if (ui::Visible()) MenuInput(h, static_cast<ui::Input>(w));
      return 0;
    case WM_PAINT: {
      if (g_d3dActive) {
        ValidateRect(h, nullptr);
        g_redraw = true;
        return 0;
      }
      PAINTSTRUCT ps;
      HDC dc = BeginPaint(h, &ps);
      RECT rc;
      GetClientRect(h, &rc);
      std::lock_guard<std::mutex> lock(g_frameMutex);
      if (!g_frame.empty()) {
        BITMAPINFO bi = {};
        bi.bmiHeader.biSize = sizeof bi.bmiHeader;
        bi.bmiHeader.biWidth = g_frameW;
        bi.bmiHeader.biHeight = -g_frameH;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        SetStretchBltMode(dc, COLORONCOLOR);
        int x = 0, y = 0, dw = rc.right, hgt = rc.bottom;  // the Aspect ratio setting's shape (integer scale: as 4:3)
        if ((g_settings.aspect != 3 || g_widePicture) && dw > 0 && hgt > 0) {
          const bool wide = g_widePicture;
          const int num = wide ? 16 : 4, den = wide ? 9 : 3;
          if (dw * den > hgt * num) dw = hgt * num / den; else hgt = dw * den / num;
          x = (rc.right - dw) / 2;
          y = (rc.bottom - hgt) / 2;
          PatBlt(dc, 0, 0, rc.right, y, BLACKNESS);
          PatBlt(dc, 0, y + hgt, rc.right, rc.bottom - y - hgt, BLACKNESS);
          PatBlt(dc, 0, y, x, hgt, BLACKNESS);
          PatBlt(dc, x + dw, y, rc.right - x - dw, hgt, BLACKNESS);
        }
        StretchDIBits(dc, x, y, dw, hgt, 0, 0, g_frameW, g_frameH, g_frame.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
      }
      EndPaint(h, &ps);
      return 0;
    }
    default: break;
  }
  return DefWindowProcW(h, m, w, l);
}

// L11: no Direct3D 11 device (a GPU of feature level 10.x or older, or none): the game runs on the software renderer (GDI window,
// original resolution, no in-game menu), and says so once: in <exe>.log and in a message that does not stop the game.
// HP2_NO_GPU_MESSAGE=1 (and HP2_NO_ACTIVATE test runs) keep the log line and skip the message.
void ReportNoDirect3D11() {
  const int level = gfx::FeatureLevelFound();  // -1: a device exists (the swap chain or a shader failed instead); else major * 10 + minor
  char note[200];
  if (level < 0) std::snprintf(note, sizeof note, "gpu: the presenter could not start (a device exists); software renderer, original resolution");
  else if (level == 0) std::snprintf(note, sizeof note, "gpu: no Direct3D 11 device (the GPU gives no feature level); software renderer, original resolution");
  else std::snprintf(note, sizeof note, "gpu: this GPU gives Direct3D feature level %d.%d, the runtime needs 11.0; software renderer, original resolution", level / 10, level % 10);
  gpu::NoteForLog(note);
  static const bool quiet = std::getenv("HP2_NO_GPU_MESSAGE") != nullptr || g_noActivate;
  if (quiet || level < 0) return;
  gpuadapter::Card card;  // once per card: the launcher's Play page says it from then on
  const std::wstring seen = (gpuadapter::Read(card) ? card.name : L"none") + L" " + std::to_wstring(level);
  if (!gpuadapter::FirstNoDirect3D11(userdata::IniPath().c_str(), seen)) return;
  const std::wstring text =
      level == 0 ? std::wstring(i18n::T(L"No Direct3D 11 graphics device was found. The game will run on the software renderer at the original resolution, which can be slow. Updating the graphics driver may help."))
                 : i18n::F(L"This PC's graphics card only supports Direct3D {0}; the game needs Direct3D 11.0. It will run on the software renderer at the original resolution, which can be slow. Updating the graphics driver may help.",
                           {std::to_wstring(level / 10) + L"." + std::to_wstring(level % 10)});
  const std::wstring title = i18n::T(L"Need for Speed: Hot Pursuit 2 - graphics");
  std::thread([text, title] { MessageBoxW(nullptr, text.c_str(), title.c_str(), MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND); }).detach();
}

void WindowThread() {
  hw::NameThread(L"window");
  hw::NameThread(L"window");  // (the presenter runs here too)
  WNDCLASSW wc = {};
  wc.lpfnWndProc = WndProc;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = L"HP2NativeWindow";
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.hIcon = appid::Load(GetSystemMetrics(SM_CXICON));  // the embedded app icon (null in test binaries without the resource)
  RegisterClassW(&wc);
  g_settings = ui::Load();
  PublishRendererSettings(g_settings);
  g_hdApplied = g_settings.hdTextures;
  ui::SetHdLive(g_settings.hdTextures > 0);  // started with replacements off: their folders were not read, turning them on needs a restart
  const MonitorChoice chosen = ChooseWindowMonitor(g_settings);  // HP2_DISPLAY (test runs) or Settings::monitor; Auto keeps Windows' placement
  g_placedMonitor = g_settings.monitor;
  NoteMonitorState();
  const bool wide = g_settings.aspect == 0;  // the window starts in the picture's shape: 16:9 or 4:3
  RECT r = {0, 0, (wide ? 854 : 640) * g_scalePercent / 100, 480 * g_scalePercent / 100};
  if (g_scalePercent == 100) {  // default: 80% of the primary monitor's work area height (and at most 90% of its width)
    RECT work = {};
    if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0) && work.bottom - work.top > 600) {
      r.bottom = (work.bottom - work.top) * 8 / 10;
      r.right = r.bottom * (wide ? 16 : 4) / (wide ? 9 : 3);
      if (r.right > (work.right - work.left) * 9 / 10) {
        r.right = (work.right - work.left) * 9 / 10;
        r.bottom = r.right * (wide ? 9 : 3) / (wide ? 16 : 4);
      }
    }
  }
  int winX = CW_USEDEFAULT, winY = CW_USEDEFAULT;
  if (chosen.valid && chosen.explicitly) {  // a chosen monitor (Monitor row, HP2_DISPLAY): the window is centred on it, 80% of its work area high
    const MONITORINFO mi = {sizeof(MONITORINFO), chosen.mon.rcMonitor, chosen.mon.rcWork, 0};
    const int ww = mi.rcWork.right - mi.rcWork.left, wh = mi.rcWork.bottom - mi.rcWork.top;
    if (g_scalePercent == 100 || std::getenv("HP2_DISPLAY")) {  // (an explicit window scale keeps its size)
      r.bottom = wh * 8 / 10;
      if (const char* e = std::getenv("HP2_WINDOW_H"); e && std::atoi(e) >= 240) r.bottom = std::min(std::atoi(e), wh);  // (captures at a fixed size, e.g. 1080)
      r.right = r.bottom * (wide ? 16 : 4) / (wide ? 9 : 3);
      if (r.right > ww * 9 / 10) {
        r.right = ww * 9 / 10;
        r.bottom = r.right * (wide ? 9 : 3) / (wide ? 16 : 4);
      }
    }
    AdjustWindowRectExForDpi(&r, WS_OVERLAPPEDWINDOW, FALSE, 0, MonitorDpi(chosen.mon.handle));  // (the frame of the monitor the window opens on)
    winX = mi.rcWork.left + (ww - (r.right - r.left)) / 2;
    winY = mi.rcWork.top + (wh - (r.bottom - r.top)) / 2;
  } else {
    AdjustWindowRectExForDpi(&r, WS_OVERLAPPEDWINDOW, FALSE, 0, GetDpiForSystem());  // (Windows places it on the primary monitor)
  }
  g_hwnd = CreateWindowExW(g_noActivate ? WS_EX_NOACTIVATE | WS_EX_TOPMOST : 0, L"HP2NativeWindow",  // (test runs: above what would cover them)
                           L"Need for Speed: Hot Pursuit 2 - native runtime (development)   [F1 settings]",
                           WS_OVERLAPPEDWINDOW | (g_noActivate || g_displayMissing ? 0 : WS_VISIBLE), winX, winY, r.right - r.left, r.bottom - r.top, nullptr,
                           nullptr, wc.hInstance, nullptr);
  if (g_hwnd) {  // title bar / taskbar icons from the embedded resource (the class only carries the big one)
    if (HICON big = appid::Load(GetSystemMetrics(SM_CXICON))) SendMessageW(g_hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(big));
    if (HICON smallIcon = appid::Load(GetSystemMetrics(SM_CXSMICON))) SendMessageW(g_hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(smallIcon));
  }
  if (g_noActivate && !g_displayMissing) ShowWindow(g_hwnd, SW_SHOWNOACTIVATE);  // HP2_NO_ACTIVATE: shown without taking the keyboard focus
  if (stall::g_on) g_monitorsSeen = GetSystemMetrics(SM_CMONITORS);
  g_d3dActive = !std::getenv("HP2_GDI") && present::Init(g_hwnd);
  if (!g_d3dActive && !std::getenv("HP2_GDI")) ReportNoDirect3D11();
  ApplyDisplayMode(g_hwnd);
  NoteOutputHeight(g_hwnd);
  if (g_d3dActive && std::getenv("HP2_MENU")) ui::Toggle();  // development: start with the settings menu open
  const char* shotEnv = std::getenv("HP2_PRESENT_SHOT");     // development: back buffer to .cache/native/present.bmp after N frames
  std::uint64_t shotAt = shotEnv ? std::strtoull(shotEnv, nullptr, 10) : 0, drawn = 0;
  std::vector<u32> frame;
  int fw = 0, fh = 0;
  std::uint64_t seen = 0, seenPicture = 0;
  bool gpuPicture = false;  // the GPU renderer's picture instead of `frame`
  // Experimental 120 fps cadence (frameRate 2): the game keeps its 60 Hz simulation and vblank; after presenting a new GS frame the
  // same picture is presented again half a tick later (frameChanged = false), so the overlay, menu and cursor animate at 120.
  // The plan is re-decided once per second (pacing::Decide) and a FallbackGuard drops back to 60 when the pacing is bad.
  LARGE_INTEGER qpfL = {};
  QueryPerformanceFrequency(&qpfL);
  const std::uint64_t qpf = static_cast<std::uint64_t>(qpfL.QuadPart), tickQ = qpf * 1001u / 60000u, spinQ = qpf * 300u / 1000000u;
  const auto qpcNow = [] { LARGE_INTEGER q; QueryPerformanceCounter(&q); return static_cast<std::uint64_t>(q.QuadPart); };
  pacing::Plan plan;
  pacing::StepGuard guard;
  std::string lastReason, lastDisplayLine;
  std::uint64_t subDue = 0, subBase = 0, planAt = 0, framesSec = 0, guardWarm = 0, steadySec = 0;
  int subIdx = 0, subN = 0;  // the next sub-present (1..n-1) of the tick that began at subBase
  static const int presentCap = framerate::LoadCap(ui::IniPath());  // [graphics] present_cap_n: Auto-match's ceiling (ini only)
  std::uint64_t lastPresents = 0, lastSwapCyc = 0, lastTsc = 0, lastGsUs = 0, lastGsN = 0, lastPrUs = 0, lastPrN = 0, lastLost = 0;
  const bool uploadEnvSet = std::getenv("HP2_UPLOAD_BUDGET_MB") != nullptr;  // (the environment wins over the phase budget)
  int budgetPhase = -2;
  for (;;) {
    // one present per new game frame (at most the game's 60; more only with real in-between frames, ADR 0013 §4)
    DWORD waitMs = ui::Visible() ? 16 : 50;  // (the menu's glint animates)
    if (subDue) {  // a second present of this tick is due: wake a little early, the rest is spun
      const std::uint64_t t = qpcNow();
      const std::uint64_t left = subDue > t + spinQ ? subDue - t - spinQ : 0;
      waitMs = std::min<DWORD>(waitMs, static_cast<DWORD>(left * 1000u / qpf));
    }
    stall::Scope idleHold(stall::Site::WinIdle);
    MsgWaitForMultipleObjects(1, &g_frameEvent, FALSE, waitMs, QS_ALLINPUT);
    idleHold.Stop();
    MSG msg;
    bool quit = false;
    stall::Scope messagesHold(stall::Site::WinMessages);
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
      if (msg.message == WM_QUIT) { quit = true; break; }
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
    messagesHold.Stop();
    if (quit) break;
    if (!g_d3dActive) continue;
    bool changed = false, fresh = false;  // a refresh's picture arrived; it differs from the last one
    {
      std::lock_guard<std::mutex> lock(g_frameMutex);
      if (!g_windowShot.empty()) {
        static std::string pending;  // the presenter keeps the pointer until its next Draw
        pending = g_windowShot.front();  // (one per pass: each pass draws, which writes the file)
        g_windowShot.pop_front();
        present::RequestShot(pending.c_str());
        g_redraw = true;
      }
      if (g_frameSeq != seen && (g_gpuPicture || !g_frame.empty())) {
        gpuPicture = g_gpuPicture;
        if (!gpuPicture) {
          frame = g_frame;
          fw = g_frameW;
          fh = g_frameH;
        }
        seen = g_frameSeq;
        changed = true;
        fresh = g_pictureSeq != seenPicture;
        seenPicture = g_pictureSeq;
      }
    }
    static bool shownWide = false;
    static int shownMovie = 0;
    if (g_widePicture != shownWide || g_movie != shownMovie) {
      shownWide = g_widePicture;
      shownMovie = g_movie;
      g_redraw = true;
    }
    if (changed) ++framesSec;
    {  // texture pack upload budget by phase: unlimited in Boot / Menu / PreRace, 16 MiB per refresh in RaceStart / MidRace
      const int ph = perf::phase.load(std::memory_order_relaxed);
      if (!uploadEnvSet && ph != budgetPhase) {
        budgetPhase = ph;
        texpack::SetUploadBudget(ph == static_cast<int>(pacing::Phase::RaceStart) || ph == static_cast<int>(pacing::Phase::MidRace) ? (16ull << 20) : 0);
      }
    }
    const bool presentable = !IsIconic(g_hwnd) && !present::DeviceLost();
    {  // once per second: the 120 plan, the fallback guard on what was measured
      const std::uint64_t t = qpcNow();
      if (planAt == 0 || t - planAt >= qpf) {
        const double dt = planAt == 0 ? 1.0 : static_cast<double>(t - planAt) / static_cast<double>(qpf);
        const std::uint64_t presents = perf::Get(perf::g.presents), swapCyc = perf::Get(perf::g.swapPresent), tsc = __rdtsc();
        const std::uint64_t gsUs = perf::Get(perf::g.gpuMicros), gsN = perf::Get(perf::g.gpuFrames);
        const std::uint64_t prUs = perf::Get(perf::g.presentGpuMicros), prN = perf::Get(perf::g.presentGpuFrames);
        // seconds since a movie or turbo last ran: the guard judges only steady state (>= 3 s after either ended)
        if (shownMovie != 0 || perf::turbo.load(std::memory_order_relaxed)) steadySec = 0;
        else ++steadySec;
        if (planAt != 0 && plan.presentsPerTick >= 2 && presentable && shownMovie == 0 && steadySec >= 3 && perf::phase.load(std::memory_order_relaxed) >= static_cast<int>(pacing::Phase::RaceStart) &&
            (static_cast<double>(framesSec) >= 54.0 * dt || perf::Get(perf::g.ticksLost) - lastLost >= 2)) {  // (seconds with frames count; so do seconds that lost ticks: an overloaded GPU produces fewer frames)
          const double pps = static_cast<double>(presents - lastPresents) / dt;
          const double swapMs = presents > lastPresents && tsc > lastTsc
                                    ? static_cast<double>(swapCyc - lastSwapCyc) / static_cast<double>(tsc - lastTsc) * dt * 1000.0 / static_cast<double>(presents - lastPresents)
                                    : 0.0;
          const double gsMs = gsN > lastGsN ? static_cast<double>(gsUs - lastGsUs) / 1000.0 / static_cast<double>(gsN - lastGsN) : 0.0;
          const double prMs = prN > lastPrN ? static_cast<double>(prUs - lastPrUs) / 1000.0 / static_cast<double>(prN - lastPrN) : 0.0;
          const std::uint64_t lostNow = perf::Get(perf::g.ticksLost);
          const std::uint64_t lostSec = lostNow - lastLost;
          lastLost = lostNow;
          // GPU work per tick: one GS frame + the presenter pass of each of the n presents (must fit the tick, not 1/n of it)
          const int pn = plan.presentsPerTick;
          const double gpuTick = gsMs + static_cast<double>(pn) * prMs;
          if (++guardWarm > 3) {
            const pacing::GuardEvent ev = guard.Tick(pn, pps, pacing::kTickHz * pn, swapMs, gpuTick, lostSec, gsMs, prMs, plan.ceilingN);
            if (ev.kind != pacing::GuardEvent::None) {
              guardWarm = 0;  // cool-down: the first seconds of a new plan are not judged
              char why[160], note[420];
              const double limit = pacing::kGpuTickShare * pacing::kTickMs;
              if (ev.kind == pacing::GuardEvent::Climb)
                std::snprintf(why, sizeof why, "predicted gpu work %.2f ms < %.2f", gsMs + ev.to * prMs, limit);
              else if (pacing::FallbackGuard::GpuSpanMiss(pps, pacing::kTickHz * pn, gpuTick, lostSec)) {
                if (lostSec >= 1) std::snprintf(why, sizeof why, "gpu work %.1f ms >= %.1f with %llu ticks lost", gpuTick, limit, static_cast<unsigned long long>(lostSec));
                else std::snprintf(why, sizeof why, "gpu work %.1f ms >= %.1f with presents/s %.1f < 0.97*%.1f", gpuTick, limit, pps, pacing::kTickHz * pn);
              }
              else if (swapMs >= 4.0) std::snprintf(why, sizeof why, "swap %.2f ms >= 4", swapMs);
              else if (lostSec >= 2) std::snprintf(why, sizeof why, "%llu ticks lost", static_cast<unsigned long long>(lostSec));
              else std::snprintf(why, sizeof why, "presents/s %.1f < %.1f", pps, 0.9 * pacing::kTickHz * pn);
              if (ev.kind == pacing::GuardEvent::Climb)
                std::snprintf(note, sizeof note, "plan %d (%dx) <- probing up from %dx after %d calm s: %s", ev.to * 60, ev.to, ev.from, ev.retryAfter, why);
              else if (ev.kind == pacing::GuardEvent::StepDown)
                std::snprintf(note, sizeof note, "plan %d (%dx) <- stepped down from %dx: %s (presents/s %.1f, swap %.2f ms, ticks lost %llu); %dx probed again after %d calm s",
                              ev.to * 60, ev.to, ev.from, why, pps, swapMs, static_cast<unsigned long long>(lostSec), ev.from, ev.retryAfter);
              else
                std::snprintf(note, sizeof note, "plan 60 (1x) <- latched from %dx: %s (presents/s %.1f, swap %.2f ms, ticks lost %llu); retry in %d s",
                              ev.from, why, pps, swapMs, static_cast<unsigned long long>(lostSec), ev.retryAfter);
              present::Note(note);
            }
          }
        } else if (planAt != 0 && guard.Latched() && g_wantMode >= framerate::kExperimental && guard.Wait().kind == pacing::GuardEvent::Unlatch) {
          present::Note("plan 120 (2x) <- retrying after the pacing latch");
          guardWarm = 0;
        }
        lastLost = perf::Get(perf::g.ticksLost);
        {  // late intermediate presents skipped during the last second (only counted in the multiple plans)
          static std::uint64_t lastSkips = 0;
          const std::uint64_t skips = perf::Get(perf::g.subSkips);
          if (skips > lastSkips) {
            char sk[96];
            std::snprintf(sk, sizeof sk, "pacing: %llu late intermediate presents skipped", static_cast<unsigned long long>(skips - lastSkips));
            present::Note(sk);
          }
          lastSkips = skips;
        }
        lastPresents = presents; lastSwapCyc = swapCyc; lastTsc = tsc; lastGsUs = gsUs; lastGsN = gsN; lastPrUs = prUs; lastPrN = prN;
        framesSec = 0;
        planAt = t;
        pacing::Inputs in;
        in.fpsMode = g_wantMode >= framerate::kExperimental ? static_cast<int>(g_wantMode) : g_want60 == 1 ? 1 : 0;
        in.presentCap = presentCap;
        in.vsync = g_settings.vsync != 0;
        in.refreshHz = present::RefreshHz();
        in.tearing = present::TearingSupported();
        in.movie = shownMovie != 0;
        in.turbo = perf::turbo.load(std::memory_order_relaxed);
        in.reduceMotion = overlayini::LoadReduceMotion(ui::IniPath()) != 0;
        in.latchedFallback = guard.Latched();
        in.capN = guard.Cap();
        static const bool allowHook120 = [] { const char* e = std::getenv("HP2_ALLOW_HOOK_120"); return e && std::atoi(e) != 0; }();
        in.hook = present::PresentHookSeen() && !allowHook120;
        static const pacing::PresentMode presentMode = [] {  // HP2_PRESENT_MODE=vsync|tearing|auto (vsync = always the classic vsync interval)
          const char* e = std::getenv("HP2_PRESENT_MODE");
          return e && !_stricmp(e, "vsync") ? pacing::PresentMode::Vsync : e && !_stricmp(e, "tearing") ? pacing::PresentMode::Tearing : pacing::PresentMode::Auto;
        }();
        in.presentMode = presentMode;
        plan = pacing::Decide(in);
        const bool tearingPresent = plan.tearingPresent;
        present::SetTearingPresent(tearingPresent);
        present::SetSyncInterval(plan.presentsPerTick >= 2 && in.vsync ? plan.syncInterval : 0);
        {  // always-on display line (startup and on any change)
          const int shownSync = tearingPresent || !in.vsync ? 0 : plan.presentsPerTick >= 2 ? plan.syncInterval : 1;
          static const char* const kModeText[] = {"30", "60", "120", "180", "240", "360", "auto"};
          char line[560];
          std::snprintf(line, sizeof line, "display: %s, %.0f Hz, vsync %d, syncInterval %d, tearing %d, present %s, present hook %d, framerate mode %s, plan %d (%dx), reason %s",
                        g_monitorDesc, in.refreshHz, in.vsync ? 1 : 0, shownSync, (tearingPresent || (!in.vsync && in.tearing)) ? 1 : 0,
                        tearingPresent ? "tearing-present" : in.vsync ? "vsync" : "immediate",
                        present::PresentHookSeen() ? 1 : 0, kModeText[std::clamp(in.fpsMode, 0, 6)], plan.presentsPerTick * 60, plan.presentsPerTick,
                        guard.Latched() ? "fallback latched" : *plan.reason ? plan.reason : plan.steppedFrom > 0 ? ("stepped down from " + std::to_string(plan.steppedFrom) + "x").c_str() : "none");
          if (lastDisplayLine != line) {
            present::Note(line);
            lastDisplayLine = line;
          }
        }
        const std::string reason = in.fpsMode >= 2 && !guard.Latched() ? plan.reason : "";  // (a latch was noted with its numbers)
        if (reason != lastReason) {
          if (!reason.empty()) present::Note((std::to_string(plan.requestedN * 60) + "->60: " + reason).c_str());
          else if (in.fpsMode >= 2 && !lastReason.empty()) present::Note((std::string("60->") + std::to_string(plan.presentsPerTick * 60) + ": conditions back").c_str());
          lastReason = reason;
        }
      }
    }
    if (!presentable || plan.presentsPerTick < 2) subDue = 0;
    bool subPresent = false;
    if (subDue) {
      if (changed) {
        subDue = 0;  // a new game frame supersedes the pending presents of the old one
      } else if (pacing::SubIsLate(qpcNow(), subDue, tickQ, static_cast<std::uint64_t>(subN))) {
        // an intermediate present late by more than one slot (the thread was blocked): skip it, the next one (or the next real frame) follows
        perf::Add(perf::g.subSkips, 1);
        subDue = ++subIdx < subN && subIdx < plan.presentsPerTick ? pacing::SubDeadline(subBase, tickQ, static_cast<std::uint64_t>(subIdx), static_cast<std::uint64_t>(subN)) : 0;
      } else if (qpcNow() + spinQ >= subDue) {
        while (qpcNow() < subDue) YieldProcessor();
        subPresent = true;
        // the next of the n - 1 repeats, always from the tick's own stamp (no accumulated drift)
        subDue = ++subIdx < subN && subIdx < plan.presentsPerTick ? pacing::SubDeadline(subBase, tickQ, static_cast<std::uint64_t>(subIdx), static_cast<std::uint64_t>(subN)) : 0;
      }
    }
    if (ui::Visible()) PollMenuDevices(g_hwnd);
    else FlushSettings();  // the menu closed (or F11 / Alt+Enter): hp2native.ini is written once
    const bool menu = ui::Visible();
    UpdateCursor(g_hwnd);
    if (menu) g_redraw = true;  // the lettering's glint moves every pass
    bool menuChanged = false;
    if (menu) {  // the picture is drawn again only when what it shows changed
      static std::uint64_t lastSignature = 0;
      const std::uint64_t sig = ui::Signature(g_settings);
      if (sig != lastSignature) {
        lastSignature = sig;
        g_overlayDirty = true;
      }
    }
    if (menu && g_overlayDirty) {
      RECT rc = {};
      GetClientRect(g_hwnd, &rc);
      if (ui::Render(g_settings, rc.right, rc.bottom, g_overlayPixels)) {
        g_overlayW = rc.right;
        g_overlayH = rc.bottom;
        menuChanged = true;
      }
      g_overlayDirty = false;
    }
    // The startup controls card (ADR 0037 C): shown once per start after the boot movies (or by F1 > System > Show controls card), rendered
    // at its real size only when something it shows changed; the presenter animates opacity and position.
    present::Layer cardLayer;
    bool cardOn = false;
    if (g_d3dActive) {
      static startupcard::Image cardImg;
      static startupcard::Placement placed;
      static ctl::Config cardCfg;
      static glyphs::Device cardDev = glyphs::Device::Keyboard;
      static int cardLang = -1;
      static bool cardDirty = true, cardAuto = false;
      const double nowMs = MenuNowMs();
      const auto startCard = [&](bool automatic) {
        cardCfg = ctl::Load(ui::IniPath());
        if (ctl::ActivePadLayout() >= 0) cardCfg.padLayout = ctl::ActivePadLayout();  // (the F1 menu may have changed it)
        g_card.Show(nowMs, overlayini::LoadReduceMotion(ui::IniPath()) != 0);
        cardAuto = automatic;
        cardDirty = true;
      };
      static const bool devCard = std::getenv("HP2_CARD_SHOW") != nullptr;  // development: the card at the first picture, over movies too
      static bool devShown = false;
      if (devCard && changed && !devShown) {
        devShown = true;
        g_cardTrigger.MarkDone();
        startCard(false);
      } else if (ui::TakeShowCard()) {
        g_cardTrigger.MarkDone();
        startCard(false);
      } else if (g_cardTrigger.Update(g_settings.controlsCard != 0, shownMovie != 0, menu, changed)) {
        startCard(true);
      }
      if (shownMovie != 0 && g_card.Visible() && !devCard) {  // never over a full-screen movie: gone, and due again after it
        g_card.Cancel();
        if (cardAuto) g_cardTrigger.Reopen();
      }
      if (g_card.Tick(nowMs)) {
        RECT crc = {};
        GetClientRect(g_hwnd, &crc);
        float safe[4] = {0, 0, static_cast<float>(crc.right), static_cast<float>(crc.bottom)};
        float pic[4] = {};
        if (!g_widePicture && present::PictureRect(pic) && pic[2] > 0 && pic[3] > 0) std::copy(pic, pic + 4, safe);  // 4:3: inside the picture
        const startupcard::Placement pl = startupcard::Place(safe[0], safe[1], safe[2], safe[3], startupcard::DesignHeight());
        static const bool devPad = devCard && std::string(std::getenv("HP2_CARD_SHOW")) == "pad";  // development: HP2_CARD_SHOW=pad draws the controller legend
        const glyphs::Device dev = devPad ? glyphs::Device::Pad : glyphs::Current();
        const bool redo = cardDirty || dev != cardDev || i18n::Get() != cardLang || pl.w != placed.w || pl.h != placed.h;
        placed = pl;
        if (redo) {
          cardDev = dev;
          cardLang = i18n::Get();
          cardDirty = !startupcard::Render(pl, dev, cardCfg, cardImg);
        }
        if (!cardDirty && !cardImg.pixels.empty()) {
          cardLayer.pixels = cardImg.pixels.data();
          cardLayer.w = cardImg.w;
          cardLayer.h = cardImg.h;
          cardLayer.x = pl.x;
          cardLayer.y = pl.y;
          cardLayer.offsetY = static_cast<int>(std::lround(g_card.OffsetY(nowMs) * pl.scale));
          cardLayer.opacity = g_card.Opacity(nowMs);
          cardLayer.changed = redo;
          cardOn = true;
        }
        g_redraw = true;  // (the animation draws every pass)
      }
    }
#ifdef HP2_DEV_HUD
    // Dev-only HUD (ADR 0042): fps + frame-time + smoothness score, top right, in debug runs only; absent from the shipped build.
    static devhud::Image hudImg;
    static bool hudPending = false;
    present::Layer hudLayer;
    bool hudOn = false;
    if (g_d3dActive && devhud::Enabled()) {
      RECT hrc = {};
      GetClientRect(g_hwnd, &hrc);
      const double hudTarget = 1001.0 / 60.0 / std::max(1, plan.presentsPerTick);
      if (devhud::Update(static_cast<double>(qpcNow()) / static_cast<double>(qpf), hudTarget, hrc.right, hrc.bottom, hudImg)) hudPending = true;
      if (cardOn) {
        hudPending = true;  // (the one layer slot shows the card; the HUD is uploaded again afterwards)
      } else if (!hudImg.pixels.empty()) {
        hudLayer.pixels = hudImg.pixels.data();
        hudLayer.w = hudImg.w;
        hudLayer.h = hudImg.h;
        hudLayer.x = hudImg.x;
        hudLayer.y = hudImg.y;
        hudLayer.changed = hudPending;
        hudOn = true;
      }
    }
#endif
    static std::uint64_t sentAt = 0;  // (QPC: when a picture last went to the swap chain)
    const bool send = changed && repeat::SendPicture(fresh, plan.presentsPerTick, static_cast<double>(qpcNow() - sentAt) * 1000.0 / static_cast<double>(qpf));
    if (send || menuChanged || g_redraw || subPresent) {
      if (shotAt && ++drawn == shotAt) present::RequestShot(".cache/native/present.bmp");
      int gw = 0, gh = 0;
      static hudmask::Shot hudShot;  // the picture's HUD / text mask (ADR 0053)
      hudShot.sharpen = false;
      void* gpuFrame = gpuPicture ? gpu::AcquireFrame(&gw, &gh, &hudShot) : nullptr;
      stall::Scope slotHold(stall::Site::WinFrameSlot);
      present::WaitForFrameSlot(50);  // (before the graphics lock: the GS thread's renderer keeps drawing meanwhile)
      slotHold.Stop();
      const std::uint64_t drawStamp = qpcNow();
      sentAt = drawStamp;
      ui::Settings shown = g_settings;  // the game's picture is 16:9 or 4:3 from the start (a change of mode needs a restart)
      if (g_widePicture) shown.aspect = 0;
      else if (shown.aspect == 0) shown.aspect = 1;
      present::Draw(gpuFrame || frame.empty() ? nullptr : frame.data(), fw, fh, changed && !gpuFrame,
                    menu && !g_overlayPixels.empty() ? g_overlayPixels.data() : nullptr, g_overlayW, g_overlayH, menuChanged, shown, gpuFrame,
                    gw, gh, shownMovie, g_movieSector,  // (a full-screen movie: its picture fills the window)
#ifdef HP2_DEV_HUD
                    cardOn ? &cardLayer : hudOn ? &hudLayer : nullptr, &hudShot);
      if (hudOn) hudPending = false;
      if (devhud::Enabled()) {
        static std::uint64_t hudLastLost = 0;
        const std::uint64_t lostNow = perf::Get(perf::g.ticksLost);
        devhud::Sample(static_cast<double>(qpcNow()) / static_cast<double>(qpf), changed, static_cast<unsigned>(lostNow - hudLastLost));
        hudLastLost = lostNow;
      }
#else
                    cardOn ? &cardLayer : nullptr, &hudShot);
#endif
      gpu::ReleaseFrame(gpuFrame);
      g_redraw = false;
      // Multiples (n >= 2): this new game frame is presented again at i/n of a tick, i = 1..n-1 (the stamp is when it went out)
      if (changed && presentable && plan.presentsPerTick >= 2) {
        subBase = drawStamp;
        subIdx = 1;
        subN = plan.presentsPerTick;
        subDue = pacing::SubDeadline(subBase, tickQ, 1, static_cast<std::uint64_t>(subN));
      }
    }
  }
  FlushSettings();
  if (g_d3dActive) present::Shutdown();
  g_d3dActive = false;
  g_closed = true;
}

// ---- rasteriser -----------------------------------------------------------------------------------
struct Rgba { int r, g, b, a; };

Rgba Unpack32(u32 v) { return {static_cast<int>(v & 255), static_cast<int>((v >> 8) & 255), static_cast<int>((v >> 16) & 255), static_cast<int>(v >> 24)}; }
u32 Pack32(Rgba c) { return static_cast<u32>(c.r) | (static_cast<u32>(c.g) << 8) | (static_cast<u32>(c.b) << 16) | (static_cast<u32>(c.a) << 24); }
Rgba Unpack16(u32 v, int a1, int a0) {
  return {static_cast<int>((v & 31) << 3), static_cast<int>(((v >> 5) & 31) << 3), static_cast<int>(((v >> 10) & 31) << 3), (v & 0x8000) ? a1 : a0};
}
int Clamp8(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

// ---- CLUT buffer ---------------------------------------------------------------------------------
// The GS keeps a 256-entry palette buffer that is filled from local memory when TEX0/TEX2 is written with CLD != 0;
// later changes to the memory do not reach it until the next load. Entries are kept raw (32-bit, or 16-bit in the low half).
u32 g_clut[256] = {};
bool g_clut16 = false;        // the buffer holds 16-bit entries (CPSM CT16/CT16S)
u64 g_clutVersion = 1;        // bumped at every load (texture cache)
u64 g_texclut = 0;            // TEXCLUT: CBW [0:5], COU [6:11], COV [12:21] (CSM2 only)
u32 g_lastCbp[2] = {0xFFFFFFFFu, 0xFFFFFFFFu};

bool IsIndexed(u32 psm) { return psm == T8 || psm == T4 || psm == T8H || psm == T4HL || psm == T4HH; }

// Palette loads that find the same palette in the same unchanged memory (a game sends one with most TEX0 writes: ~2000 per
// refresh in a race) are answered from a snapshot of what the load read: CSM1 only, valid while the bytes the load reads
// (at most 2560 from CBP * 256) are the same. The result (g_clut, g_clut16 and the palette version) is what a full load
// would have made.
struct ClutMemo {
  u64 key = ~0ull;  // CBP, CPSM, CSA (4-bit only) and entry count of the load
  u8 bytes[2560];   // the memory the load read
  u32 entries[256];
};
ClutMemo g_clutMemo[128];
int g_clutMemoOverride = -1;  // tests: 1 snapshots on, 0 off, -1 HP2_NO_CLUT_MEMO decides
void ForgetClutMemos() { for (ClutMemo& m : g_clutMemo) m.key = ~0ull; }

// Entry `e` of the palette TEX0 describes, read from local memory through `src` (the palette's buffer).
u32 ReadClutEntry(const Surf& src, u32 e, u64 tex0) {
  const u32 psm = static_cast<u32>((tex0 >> 20) & 0x3F), cpsm = static_cast<u32>((tex0 >> 51) & 15), csa = static_cast<u32>((tex0 >> 56) & 31);
  const bool csm2 = ((tex0 >> 55) & 1) != 0, is4 = KindOf(psm) == Kind::I4, c16 = cpsm == CT16 || cpsm == CT16S;
  u32 x, y;
  if (csm2) {  // CSM2: entries in a line of a buffer whose width and start come from TEXCLUT
    x = static_cast<u32>((g_texclut >> 6) & 63) * 16 + e;
    y = static_cast<u32>((g_texclut >> 12) & 0x3FF);
  } else if (is4) {  // CSM1, 4-bit: 16 entries; CT32 as 8x2 groups tiled in a 16x16 area, CT16 as one row of 16 per group
    if (c16) { x = e; y = csa; }
    else { x = (csa & 1) * 8 + (e & 7); y = (csa >> 1) * 2 + (e >> 3); }
  } else {  // CSM1, 8-bit: 16x16 entries, index bits 3 and 4 swapped
    const u32 i = (e & 0xE7) | ((e & 8) << 1) | ((e & 16) >> 1);
    x = i & 15; y = i >> 4;
  }
  return SurfReadRaw(src, x, y);
}

void LoadClut(u64 tex0) {
  const u32 psm = static_cast<u32>((tex0 >> 20) & 0x3F);
  if (!IsIndexed(psm)) return;
  perf::Add(perf::g.clutCalls, 1);
  const u32 cbp = static_cast<u32>((tex0 >> 37) & 0x3FFF), cpsm = static_cast<u32>((tex0 >> 51) & 15), csa = static_cast<u32>((tex0 >> 56) & 31);
  const bool csm2 = ((tex0 >> 55) & 1) != 0;
  const bool is4 = KindOf(psm) == Kind::I4;
  const bool c16 = cpsm == CT16 || cpsm == CT16S;
  const u32 entries = is4 ? 16 : 256;
  FlushTransferPages();
  static const bool envNoMemo = std::getenv("HP2_NO_CLUT_MEMO") != nullptr;  // diagnostic: always read the palette
  const bool noMemo = g_clutMemoOverride >= 0 ? g_clutMemoOverride == 0 : envNoMemo;
  ClutMemo* memo = nullptr;
  if (csm2) DrawBarrier();               // (a line anywhere in a buffer)
  else {
    const u32 firstPage = cbp * 256 / 8192;
    SyncPages(firstPage, 2, kWaitPalette);   // the palette block may have just been drawn
    // The bytes the load reads (what the palette's formats lay out in blocks from CBP * 256): compared, not page versions -
    // an upload's version bump names the pages from its own start, so bytes that spill into the next page went unnoticed.
    const u32 base0 = (cbp * 256) & (kRamSize - 1);
    const u32 span = !c16 ? 1024 : !is4 ? 512 : cpsm == CT16S ? 2560 : 1536;
    if (!noMemo && base0 + span <= kRamSize) {
      const u64 key = static_cast<u64>(cbp) | (static_cast<u64>(cpsm) << 14) | (static_cast<u64>(is4 ? csa + 1 : 0) << 18) | (static_cast<u64>(is4) << 24);
      memo = &g_clutMemo[(key * 0x9E3779B97F4A7C15ull) >> 57];
      if (memo->key == key && std::memcmp(memo->bytes, &g_mem[base0], span) == 0) {  // the same bytes: the same palette
        const u32 base = is4 ? csa * 16 : 0;
        static const bool verify = std::getenv("HP2_VERIFY_CACHES") != nullptr;  // development: read the palette again and compare
        if (verify) {
          const Surf vs = MakeSurf(cpsm == CT16S ? CT16S : (c16 ? CT16 : CT32), cbp, 1);
          bool equal = true;
          for (u32 e = 0; e < entries; ++e) equal = equal && ReadClutEntry(vs, e, tex0) == memo->entries[e];
          perf::Add(perf::g.verifyChecks, 1);
          if (!equal) perf::Add(perf::g.verifyMismatches, 1);
        }
        bool same = g_clut16 == c16;
        for (u32 e = 0; e < entries && same; ++e) same = g_clut[(base + e) & 255] == memo->entries[e];
        if (!same) {
          g_clut16 = c16;
          for (u32 e = 0; e < entries; ++e) g_clut[(base + e) & 255] = memo->entries[e];
          u64 h = 1469598103934665603ull;
          for (u32 v : g_clut) h = (h ^ v) * 1099511628211ull;
          g_clutVersion = h | 1;
        }
        perf::Add(perf::g.clutSkips, 1);
        return;
      }
      memo->key = key;
      std::memcpy(memo->bytes, &g_mem[base0], span);
    }
  }
  g_clut16 = c16;
  const u32 fmt = cpsm == CT16S ? CT16S : (c16 ? CT16 : CT32);
  const Surf src = MakeSurf(fmt, cbp, csm2 ? static_cast<u32>(g_texclut & 63) : 1);  // (a palette load comes with most TEX0 writes)
  for (u32 e = 0; e < entries; ++e) {
    g_clut[((is4 ? csa * 16 : 0) + e) & 255] = ReadClutEntry(src, e, tex0);
    if (memo) memo->entries[e] = g_clut[((is4 ? csa * 16 : 0) + e) & 255];
  }
  // the version is the palette's content: games reload the same palette with every TEX0 write, which must not
  // invalidate the decoded indexed textures (hundreds of needless decodes per frame in races)
  u64 h = 1469598103934665603ull;
  for (u32 v : g_clut) h = (h ^ v) * 1099511628211ull;
  g_clutVersion = h | 1;
}

// CLD: 0 keep the buffer, 1 load, 2 load and remember CBP as CBP0, 3 load and remember it as CBP1,
// 4 load if CBP differs from CBP0 (and remember), 5 the same with CBP1.
void ApplyCld(u64 tex0) {
  const u32 cld = static_cast<u32>(tex0 >> 61) & 7;
  const u32 cbp = static_cast<u32>((tex0 >> 37) & 0x3FFF);
  switch (cld) {
    case 1: LoadClut(tex0); break;
    case 2: g_lastCbp[0] = cbp; LoadClut(tex0); break;
    case 3: g_lastCbp[1] = cbp; LoadClut(tex0); break;
    case 4: if (g_lastCbp[0] != cbp) { g_lastCbp[0] = cbp; LoadClut(tex0); } break;
    case 5: if (g_lastCbp[1] != cbp) { g_lastCbp[1] = cbp; LoadClut(tex0); } break;
    default: break;
  }
}

Rgba ClutLookup(const Ctx& c, u32 index) {
  const u32 psm = static_cast<u32>((c.tex0 >> 20) & 0x3F);
  const u32 csa = static_cast<u32>((c.tex0 >> 56) & 31);
  const u32 i = (KindOf(psm) == Kind::I4 ? csa * 16 + (index & 15) : index) & 255;
  return g_clut16 ? Unpack16(g_clut[i], static_cast<int>((g_texa >> 32) & 255), static_cast<int>(g_texa & 255)) : Unpack32(g_clut[i]);
}

Rgba TexelRaw(const Ctx& c, u32 x, u32 y) {  // texel (x, y) of the texture of context `c`, no wrapping (inside the texture)
  const u32 tbp = static_cast<u32>(c.tex0 & 0x3FFF), tbw = static_cast<u32>((c.tex0 >> 14) & 63), psm = static_cast<u32>((c.tex0 >> 20) & 0x3F);
  const int ta0 = static_cast<int>(g_texa & 255), ta1 = static_cast<int>((g_texa >> 32) & 255);
  const bool aem = ((g_texa >> 15) & 1) != 0;
  Rgba t = {0, 0, 0, 0};
  switch (psm) {
    case CT32: t = Unpack32(ReadPixel(CT32, tbp, tbw, x, y)); break;
    case CT24: {
      const u32 v = ReadPixel(CT24, tbp, tbw, x, y);
      t = Unpack32(v & 0xFFFFFF);
      t.a = (aem && (v & 0xFFFFFF) == 0) ? 0 : ta0;
      break;
    }
    case CT16: case CT16S: t = Unpack16(ReadPixel(psm, tbp, tbw, x, y), ta1, ta0); if (aem && (t.r | t.g | t.b) == 0 && t.a == ta0) t.a = 0; break;
    case Z32: t = Unpack32(ReadPixel(Z32, tbp, tbw, x, y)); break;  // the depth buffer read back as colours (post effects)
    case Z24: { const u32 v = ReadPixel(Z24, tbp, tbw, x, y); t = Unpack32(v & 0xFFFFFF); t.a = (aem && (v & 0xFFFFFF) == 0) ? 0 : ta0; break; }
    case Z16: case Z16S: t = Unpack16(ReadPixel(psm, tbp, tbw, x, y), ta1, ta0); if (aem && (t.r | t.g | t.b) == 0 && t.a == ta0) t.a = 0; break;
    case T8: t = ClutLookup(c, ReadPixel(T8, tbp, tbw, x, y)); break;
    case T4: t = ClutLookup(c, ReadPixel(T4, tbp, tbw, x, y)); break;
    case T8H: t = ClutLookup(c, ReadPixel(CT32, tbp, tbw, x, y) >> 24); break;
    case T4HL: t = ClutLookup(c, (ReadPixel(CT32, tbp, tbw, x, y) >> 24) & 15); break;
    case T4HH: t = ClutLookup(c, ReadPixel(CT32, tbp, tbw, x, y) >> 28); break;
    default: {  // (called from several threads while a texture is decoded: atomic counter and note)
      g_unsupportedTexels.fetch_add(1, std::memory_order_relaxed);
      static std::atomic<bool> noted{false};  // development note, once: which format reached the texture decoder
      if (!noted.exchange(true)) {
        if (FILE* f = fopen(".cache/native/gs_unsupported.txt", "w")) { fprintf(f, "TexelRaw: psm %02X tex0 %016llX\n", psm, static_cast<unsigned long long>(c.tex0)); fclose(f); }
      }
      break;
    }
  }
  return t;
}

// TexelRaw through a surface made once per texture (the generic per-texel address path made decoding cost ~3.5 ms per
// refresh in races). Formats it does not know fall back to TexelRaw.
Rgba TexelFast(const Ctx& c, const Surf& s, u32 psm, u32 x, u32 y) {
  const int ta0 = static_cast<int>(g_texa & 255), ta1 = static_cast<int>((g_texa >> 32) & 255);
  const bool aem = ((g_texa >> 15) & 1) != 0;
  switch (psm) {
    case CT32: case Z32: return Unpack32(SurfReadRaw(s, x, y));
    case CT24: case Z24: {
      const u32 v = SurfReadRaw(s, x, y);
      Rgba t = Unpack32(v);
      t.a = (aem && v == 0) ? 0 : ta0;
      return t;
    }
    case CT16: case CT16S: case Z16: case Z16S: {
      Rgba t = Unpack16(SurfReadRaw(s, x, y), ta1, ta0);
      if (aem && (t.r | t.g | t.b) == 0 && t.a == ta0) t.a = 0;
      return t;
    }
    case T8: case T4: return ClutLookup(c, SurfReadRaw(s, x, y));
    case T8H: return ClutLookup(c, SurfReadRaw(s, x, y) >> 24);
    case T4HL: return ClutLookup(c, (SurfReadRaw(s, x, y) >> 24) & 15);
    case T4HH: return ClutLookup(c, SurfReadRaw(s, x, y) >> 28);
    default: return TexelRaw(c, x, y);
  }
}

// A decoded copy of a texture (and its palette), valid while the GS memory pages it came from are unchanged.
struct TexCache {
  u64 tex0 = 0, texa = 0;
  u32 w = 0, h = 0, clutPage = 0;
  std::vector<u16> pageList;  // the pages its texels come from
  u64 version = 0;
  u64 used = 0;
  std::shared_ptr<const u32[]> pix;  // packed RGBA, row after row; never changed once made (queued primitives use it)
  std::size_t count = 0;
  u64 rawHash = 0;  // the stored bytes (and palette) it was decoded from
};
// Keyed by TEX0 (without CLD) and TEXA. A race uses far more than the 48 textures the first cache held: with a
// round-robin use LRU missed every time (hundreds of decodes per frame). Now a hash table with a memory budget.
struct TexKey {
  u64 tex0, texa;
  bool operator==(const TexKey& o) const { return tex0 == o.tex0 && texa == o.texa; }
};
struct TexKeyHash {
  std::size_t operator()(const TexKey& k) const { return std::hash<u64>()(k.tex0 * 0x9E3779B97F4A7C15ull ^ k.texa); }
};
std::unordered_map<TexKey, TexCache, TexKeyHash> g_texCache;
u64 g_texClock = 0, g_texBytes = 0;
// Budgets of the decoded-texture caches, by installed RAM (L4, hw_budget.h: 512/256 MB from 8.5 GB up, 256/128 up to 8 GB,
// 128/64 up to 4 GB). HP2_FIXED_CACHES=1: 512/256 MB whatever the PC has (the behaviour before). The player's choice
// ([memory] ram_cache_mb in hp2native.ini, HP2_RAM_CACHE_MB wins, 0 = Auto) is clamped by hw::ResolveRamCaches.
unsigned RamCacheSettingMb() {
  static const unsigned mb = [] {
    if (const char* e = std::getenv("HP2_RAM_CACHE_MB")) return static_cast<unsigned>(std::max(0, std::atoi(e)));
    return GetPrivateProfileIntW(L"memory", L"ram_cache_mb", 0, ui::IniPath().c_str());
  }();
  return mb;
}
hw::CacheBudgets RamBudgets() {
  static const hw::CacheBudgets b =
      std::getenv("HP2_FIXED_CACHES") ? hw::RamCacheBudgets(0) : hw::ResolveRamCaches(RamCacheSettingMb(), hw::InstalledRam());
  return b;
}
const u64 kTexBudget = RamBudgets().texCache;  // decoded texels kept (bytes)
TexContentCache g_contentCache(RamBudgets().content);  // decoded textures by content (tex_content_cache.h); shares buffers with g_texCache

// The pages a texture's rectangle covers (exactly: a range of whole buffer rows also took in render targets next to the
// texture, which change every frame, so the texture looked changed every frame).
using PageList = std::vector<u16>;
void TexturePages(const Surf& s, u32 tw, u32 th, PageList& out) {
  out.clear();
  ForPages(s, 0, static_cast<int>(tw) - 1, 0, static_cast<int>(th) - 1, [&](u32 page) { out.push_back(static_cast<u16>(page)); });
}
u64 PageVersionSum(const PageList& list) {
  u64 s = 0;
  for (u16 page : list) s += g_pageVersion[page];
  return s;
}
void SyncPageList(const PageList& list) {
  u64 end = 0;
  for (u16 page : list) end = std::max(end, g_pageJob[page]);
  if (!end) return;
  const u64 before = g_stats.waitByReason[kWaitTexture];
  WaitForJobs(end, kWaitTexture);
  static int noted = 0;  // development: which textures are read back while being drawn, when that costs > 2 ms
  if (g_stats.waitByReason[kWaitTexture] - before > 8'000'000 && noted < 12 && std::getenv("HP2_LOG_WAITS")) {
    ++noted;
    char line[96];
    snprintf(line, sizeof line, "gs: waited %.1f Mcycles for texture pages %u.. (%zu pages)", static_cast<double>(g_stats.waitByReason[kWaitTexture] - before) / 1e6,
             list.empty() ? 0u : list[0], list.size());
    g_waitNotes += line;
    g_waitNotes += "\n";
  }
}
u64 RawHash(const PageList& list) {  // the stored bytes of the pages (64-bit words, four independent lanes)
  u64 h[4] = {0x9E3779B97F4A7C15ull, 0xC2B2AE3D27D4EB4Full, 0x165667B19E3779F9ull, 0x27D4EB2F165667C5ull};
  for (u16 page : list) {
    const u8* p = &g_mem[static_cast<std::size_t>(page) * 8192];
    for (u32 o = 0; o < 8192; o += 32)
      for (int l = 0; l < 4; ++l) {
        u64 w;
        memcpy(&w, p + o + l * 8, 8);
        h[l] = (h[l] ^ w) * 0x100000001B3ull + (h[l] >> 29);
      }
  }
  return (h[0] * 31 + h[1]) * 31 + h[2] * 7 + h[3];
}


// The 256-byte blocks a texture's texels are read from (exact: the decode reads nothing else, so what lies in the rest of the pages
// it touches, or in the page after an unaligned texture's last one, does not matter). A block is 8x8 texels of 32 bits,
// 16x8 of 16 bits, 16x16 of 8 bits, 32x16 of 4 bits; the first texel of each tile names its block.
using BlockList = std::vector<u32>;
void TextureBlocks(const Surf& s, u32 tw, u32 th, BlockList& out) {
  out.clear();
  u32 bw = 8, bh = 8;
  switch (s.kind) {
    case Kind::C16: case Kind::C16S: case Kind::Z16: case Kind::Z16S: bw = 16; bh = 8; break;
    case Kind::I8: bw = 16; bh = 16; break;
    case Kind::I4: bw = 32; bh = 16; break;
    default: break;
  }
  for (u32 y = 0; y < th; y += bh)
    for (u32 x = 0; x < tw; x += bw) {
      const u32 off = s.kind == Kind::I4 ? SurfOffset(s, x, y) >> 1 : SurfOffset(s, x, y);
      out.push_back((SurfPage(s, x, y) + (off & ~255u)) & (kRamSize - 1));
    }
}
u64 BlockHash(const BlockList& list) {  // RawHash's mix over 256-byte blocks
  u64 h[4] = {0x9E3779B97F4A7C15ull, 0xC2B2AE3D27D4EB4Full, 0x165667B19E3779F9ull, 0x27D4EB2F165667C5ull};
  for (u32 base : list) {
    const u8* p = &g_mem[base];
    for (u32 o = 0; o < 256; o += 32)
      for (int l = 0; l < 4; ++l) {
        u64 w;
        memcpy(&w, p + o + l * 8, 8);
        h[l] = (h[l] ^ w) * 0x100000001B3ull + (h[l] >> 29);
      }
  }
  return (h[0] * 31 + h[1]) * 31 + h[2] * 7 + h[3];
}

u64 PaletteHash(const Ctx& c, u32 psm) {  // the entries this texture can index (16 or 256), as they are now
  const u32 entries = psm == T8 || psm == T8H ? 256 : 16;
  u64 h = 1469598103934665603ull;
  for (u32 i = 0; i < entries; ++i) h = (h ^ Pack32(ClutLookup(c, i))) * 1099511628211ull;
  return h;
}

const TexCache& GetTexture(const Ctx& c) {
  FlushTransferPages();
  const u32 tbp = static_cast<u32>(c.tex0 & 0x3FFF), tbw = static_cast<u32>((c.tex0 >> 14) & 63), psm = static_cast<u32>((c.tex0 >> 20) & 0x3F);
  const u32 tw = 1u << ((c.tex0 >> 26) & 15), th = 1u << ((c.tex0 >> 30) & 15);
  const Surf src = MakeSurf(psm == T8H || psm == T4HL || psm == T4HH ? CT32 : psm, tbp, tbw);
  static PageList list;
  TexturePages(src, tw, th, list);
  const u32 cbp = static_cast<u32>((c.tex0 >> 37) & 0x3FFF);
  const bool indexed = psm == T8 || psm == T4 || psm == T8H || psm == T4HL || psm == T4HH;
  const u32 clutPage = cbp * 256 / 8192;  // (kept for reference; the buffer version decides)
  const u64 ver = PageVersionSum(list) + (indexed ? g_clutVersion * 7 : 0);
  const u64 key = c.tex0 & ~(0x7ull << 61);  // CLD (clut load control) does not change the pixels
  const TexKey cacheKey{key, g_texa};
  auto found = g_texCache.find(cacheKey);
  static const bool noCache = std::getenv("HP2_NOTEXCACHE") != nullptr;  // diagnostic: decode at every use
  if (found != g_texCache.end() && found->second.version == ver && !noCache) {
    found->second.used = ++g_texClock;
    return found->second;
  }
  const u64 bytes = static_cast<u64>(tw) * th * 4;
  const bool fresh = found == g_texCache.end();
  if (fresh) {
    while (g_texBytes + bytes > kTexBudget && !g_texCache.empty()) {  // over budget: drop the least recently used
      auto lru = std::min_element(g_texCache.begin(), g_texCache.end(), [](const auto& a, const auto& b) { return a.second.used < b.second.used; });
      g_texBytes -= lru->second.count * 4;
      g_texCache.erase(lru);
    }
    found = g_texCache.emplace(cacheKey, TexCache{}).first;
  }
  SyncPageList(list);  // texels still being drawn (render to texture): wait for the band workers
  // The stored bytes: a texture that does not start on a page boundary also reads the start of the page after each of its pages.
  // HP2_PAGE_HASH=1: the old way, whole pages (and the page after an unaligned texture's pages). Otherwise only the blocks it reads.
  static const bool pageHash = std::getenv("HP2_PAGE_HASH") != nullptr;
  u64 rawBytes;
  if (pageHash) {
    static PageList hashPages;
    hashPages = list;
    if ((tbp * 256) & 8191) {
      bool seen[512] = {};
      for (u16 p : list) seen[p & 511] = true;
      for (u16 p : list)
        if (!seen[(p + 1) & 511]) { seen[(p + 1) & 511] = true; hashPages.push_back(static_cast<u16>((p + 1) & 511)); }
    }
    rawBytes = RawHash(hashPages);
  } else {
    static BlockList blocks;
    TextureBlocks(src, tw, th, blocks);
    rawBytes = BlockHash(blocks);
  }
  const u64 raw = rawBytes ^ (indexed ? PaletteHash(c, psm) : 0);  // (the texture's own palette entries: another palette of the CLUT changing leaves it as it was)
  const std::size_t count = static_cast<std::size_t>(tw) * th;
  const auto decodeInto = [&](u32* out) {
    // Indexed textures: the palette packed once, then one table look-up per texel (per texel it was a CLUT unpack and repack).
    u32 pal[256];
    const u32 entries = psm == T8 || psm == T8H ? 256 : 16;
    const u32 shift = psm == T8H || psm == T4HL ? 24 : psm == T4HH ? 28 : 0;
    if (indexed)
      for (u32 i = 0; i < entries; ++i) pal[i] = Pack32(ClutLookup(c, i));
    auto row = [&](int y) {  // rows are independent (read-only GS memory and CLUT): large textures are split between threads
      u32* line = out + static_cast<std::size_t>(y) * tw;
      if (indexed)
        for (u32 x = 0; x < tw; ++x) line[x] = pal[(SurfReadRaw(src, x, static_cast<u32>(y)) >> shift) & (entries - 1)];
      else
        for (u32 x = 0; x < tw; ++x) line[x] = Pack32(TexelFast(c, src, psm, x, static_cast<u32>(y)));
    };
    // (the row pool's hand-off costs more than a small texture: only large ones are split)
    if (count >= 65536) Pool().Run(0, static_cast<int>(th) - 1, row);
    else for (u32 y = 0; y < th; ++y) row(static_cast<int>(y));
  };
  static const bool verify = std::getenv("HP2_VERIFY_CACHES") != nullptr;  // development: decode again and compare
  if (!fresh) {
    // Stale (its pages or palette changed): games upload the same texels again every frame. If the stored bytes and the
    // palette are what the cached copy was decoded from, it only takes the new version.
    ++g_stats.textureStale;
    if (raw == found->second.rawHash && !noCache) {
      ++g_stats.textureSame;
      if (verify && found->second.pix && found->second.count == count) {
        std::vector<u32> again(count);
        decodeInto(again.data());
        perf::Add(perf::g.verifyChecks, 1);
        if (std::memcmp(again.data(), found->second.pix.get(), count * 4) != 0) perf::Add(perf::g.verifyMismatches, 1);
      }
      found->second.version = ver;
      found->second.used = ++g_texClock;
      return found->second;
    }
    g_texBytes -= found->second.count * 4;  // decoded again (into a new buffer)
  }
  g_texBytes += bytes;
  TexCache* slot = &found->second;
  slot->tex0 = key; slot->texa = g_texa; slot->version = ver; slot->used = ++g_texClock;
  slot->w = tw; slot->h = th; slot->pageList = list; slot->clutPage = clutPage;
  slot->rawHash = raw;
  slot->count = count;
  // The same texels decoded before (by content, whatever address they were at): share that buffer. TEXA only matters to texels that
  // are not 32-bit colours (16/24-bit textures, or a 16-bit palette), so the others share one buffer whatever TEXA is.
  const bool texaFree = !pageHash && (psm == CT32 || (indexed && !g_clut16));
  const TexContentKey contentKey{TexContentShape(c.tex0), texaFree ? 0 : g_texa, raw};
  if (!noCache) {
    if (auto hit = g_contentCache.Find(contentKey)) {
      if (verify) {
        std::vector<u32> again(count);
        decodeInto(again.data());
        perf::Add(perf::g.verifyChecks, 1);
        if (std::memcmp(again.data(), hit.get(), count * 4) != 0) perf::Add(perf::g.verifyMismatches, 1);
      }
      slot->pix = std::move(hit);
      perf::Add(perf::g.texCacheHits, 1);
      return *slot;
    }
  }
  perf::Add(perf::g.texCacheMisses, 1);
  Ticks timer(g_stats.textureTicks);
  ++g_stats.textureDecodes;
  std::shared_ptr<u32[]> pix(new u32[count]);  // (not zero-filled: every texel is written below)
  slot->pix = pix;
  if (!noCache) g_contentCache.Insert(contentKey, pix, bytes);
  decodeInto(pix.get());
  return *slot;
}

// DIMX entry i (0..15, row-major [y][x]): a 4-bit field at bits 4i, its low 3 bits a two's complement value -4..3 (bit 3 unused).
inline std::int8_t DimxEntry(u64 dimx, u32 i) {
  const u32 v = static_cast<u32>((dimx >> (4 * i)) & 7);
  return static_cast<std::int8_t>(v >= 4 ? static_cast<int>(v) - 8 : static_cast<int>(v));
}

// Everything a pixel needs, decoded once per primitive.
// Primitives may be drawn later by the band workers: a Pipe holds copies of everything Shade needs (no pointers into
// registers that the game keeps changing; `c` is only for the diagnostic log at submission).
struct Pipe {
  const Ctx* c;
  bool tme, abe, fst, flat, linear, tcc, ate, zte, zmsk, aem, date, datm, fba, is16, pabe, repeat;
  bool dither;    // DTHE on and a 16-bit frame buffer: dm (DIMX, -4..3 per entry, [y & 3][x & 3]) is added before the 5-bit cut
  std::int8_t dm[16];
  bool direct;    // CT32 texels read straight from GS memory (texSurf): see DrawSprite
  Surf texSurf;
  u32 tfx, atst, aref, ztst, zpsm, fpsm, fbmsk, afail;
  int sx0, sx1, sy0, sy1;
  u32 tw, th, wms, wmt, minu, maxu, minv, maxv;
  u64 alpha;
  const u32* texPix;                           // decoded texels (kept alive by `texKeep`)
  std::shared_ptr<const u32[]> texKeep;
  Surf fb, zb;
};

__forceinline u32 WrapCoord(i32 v, u32 size, u32 mode, u32 minv, u32 maxv) {
  switch (mode) {
    case 0: return static_cast<u32>(v) & (size - 1);
    case 1: return v < 0 ? 0 : (static_cast<u32>(v) >= size ? size - 1 : static_cast<u32>(v));
    case 2: return static_cast<u32>(std::clamp<i32>(v, static_cast<i32>(minv), static_cast<i32>(maxv)));
    default: return (static_cast<u32>(v) & minv) | maxv;
  }
}

bool g_pipeValid = false;  // (cleared by every register write but vertex data: RegWrite)
Pipe g_pipe = {};
std::vector<u16> g_pipeTexPages;
u64 g_pipeTexVer = 0;
bool g_pipeTexIndexed = false;

Pipe BuildPipe(bool flat, bool direct = false) {
  Pipe p = {};
  const Ctx& c = g_ctx[(g_prim >> 9) & 1];
  p.c = &c;
  p.tme = (g_prim >> 4) & 1; p.abe = (g_prim >> 6) & 1; p.fst = (g_prim >> 8) & 1; p.flat = flat;
  const u32 fbp = static_cast<u32>(c.frame & 0x1FF) * 32, fbw = static_cast<u32>((c.frame >> 16) & 63);
  p.fpsm = static_cast<u32>((c.frame >> 24) & 0x3F);
  p.fbmsk = colorpack::FrameMask(p.fpsm, static_cast<u32>(c.frame >> 32));
  p.zpsm = 0x30 | static_cast<u32>((c.zbuf >> 24) & 15);
  p.zmsk = ((c.zbuf >> 32) & 1) != 0;
  p.zte = ((c.test >> 16) & 1) != 0;
  p.ztst = static_cast<u32>((c.test >> 17) & 3);
  p.ate = (c.test & 1) != 0;
  p.atst = static_cast<u32>((c.test >> 1) & 7); p.aref = static_cast<u32>((c.test >> 4) & 255);
  p.afail = static_cast<u32>((c.test >> 12) & 3);
  p.date = ((c.test >> 14) & 1) != 0;  // destination alpha test: only where the frame buffer's alpha bit equals DATM
  p.datm = ((c.test >> 15) & 1) != 0;
  p.fba = (g_fba[(g_prim >> 9) & 1] & 1) != 0;  // FBA: written pixels get their alpha bit set (masks for later passes)
  p.is16 = p.fpsm == CT16 || p.fpsm == CT16S;
  p.dither = p.is16 && (g_dthe & 1) != 0;
  for (u32 i = 0; i < 16; ++i) p.dm[i] = DimxEntry(g_dimx, i);
  p.sx0 = static_cast<int>(c.scissor & 0x7FF); p.sx1 = static_cast<int>((c.scissor >> 16) & 0x7FF);
  p.sy0 = static_cast<int>((c.scissor >> 32) & 0x7FF); p.sy1 = static_cast<int>((c.scissor >> 48) & 0x7FF);
  p.tfx = static_cast<u32>((c.tex0 >> 35) & 3);
  p.tcc = ((c.tex0 >> 34) & 1) != 0;
  p.tw = 1u << ((c.tex0 >> 26) & 15); p.th = 1u << ((c.tex0 >> 30) & 15);
  p.linear = ((c.tex1 >> 5) & 1) != 0;
  p.wms = static_cast<u32>(c.clamp & 3); p.wmt = static_cast<u32>((c.clamp >> 2) & 3);
  p.repeat = p.wms == 0 && p.wmt == 0;  // REPEAT both ways: a mask (Texel's fast path)
  p.minu = static_cast<u32>((c.clamp >> 4) & 0x3FF); p.maxu = static_cast<u32>((c.clamp >> 14) & 0x3FF);
  p.minv = static_cast<u32>((c.clamp >> 24) & 0x3FF); p.maxv = static_cast<u32>((c.clamp >> 34) & 0x3FF);
  p.fb = MakeSurf(p.fpsm, fbp, fbw);
  p.zb = MakeSurf(p.zpsm, static_cast<u32>(c.zbuf & 0x1FF) * 32, fbw);
  p.alpha = c.alpha;
  p.pabe = (g_pabe & 1) != 0;
  if (p.tme && direct) {
    p.direct = true;
    p.texSurf = MakeSurf(CT32, static_cast<u32>(c.tex0 & 0x3FFF), static_cast<u32>((c.tex0 >> 14) & 63));
  } else if (p.tme) {
    const TexCache& t = GetTexture(c);
    p.texKeep = t.pix;
    p.texPix = p.texKeep.get();
    g_pipeTexPages = t.pageList; g_pipeTexVer = t.version;
    g_pipeTexIndexed = IsIndexed(static_cast<u32>((c.tex0 >> 20) & 0x3F));
  }
  return p;
}

// The pipe of the previous primitive, while no drawing register changed (strips and lists send only vertices between
// primitives): rebuilding it with its texture lookup for each of ~15000 primitives per refresh cost several ms. The
// texture is still checked (its pages or palette may have changed since).
Pipe MakePipe(bool flat) {
  FlushTransferPages();  // (the cached texture's check below reads the page versions)
  if (!g_pipeValid) {
    g_pipe = BuildPipe(flat);
    g_pipeValid = true;
    return g_pipe;
  }
  if (g_pipe.tme && PageVersionSum(g_pipeTexPages) + (g_pipeTexIndexed ? g_clutVersion * 7 : 0) != g_pipeTexVer) {
    const TexCache& t = GetTexture(*g_pipe.c);
    g_pipe.texKeep = t.pix;
    g_pipe.texPix = g_pipe.texKeep.get();
    g_pipeTexPages = t.pageList; g_pipeTexVer = t.version;
  }
  g_pipe.flat = flat;
  return g_pipe;
}

// Colour lanes (r, g, b, a as 32-bit integers: the layout of Rgba) for the per-pixel arithmetic, four channels at once.
static_assert(sizeof(Rgba) == 16, "Rgba is four ints: loaded as one vector");
inline __m128i Lanes(u32 packed) { return _mm_cvtepu8_epi32(_mm_cvtsi32_si128(static_cast<int>(packed))); }
inline __m128i LanesOf(const Rgba& c) { return _mm_loadu_si128(reinterpret_cast<const __m128i*>(&c)); }
inline Rgba RgbaOf(__m128i v) {
  Rgba c;
  _mm_storeu_si128(reinterpret_cast<__m128i*>(&c), v);
  return c;
}
inline __m128i Clamp255(__m128i v) { return _mm_min_epi32(_mm_max_epi32(v, _mm_setzero_si128()), _mm_set1_epi32(255)); }
inline u32 PackLanes(__m128i v) {  // (lanes already 0..255)
  const __m128i w = _mm_packus_epi32(v, v);
  return static_cast<u32>(_mm_cvtsi128_si32(_mm_packus_epi16(w, w)));
}
__forceinline u32 TexelPacked(const Pipe& p, i32 x, i32 y) {
  if (p.direct) {
    const u32 ux = (p.repeat ? static_cast<u32>(x) : WrapCoord(x, p.tw, p.wms, p.minu, p.maxu)) & (p.tw - 1);
    const u32 uy = (p.repeat ? static_cast<u32>(y) : WrapCoord(y, p.th, p.wmt, p.minv, p.maxv)) & (p.th - 1);
    return SurfReadRaw(p.texSurf, ux, uy);
  }
  if (p.repeat) return p.texPix[static_cast<std::size_t>(static_cast<u32>(y) & (p.th - 1)) * p.tw + (static_cast<u32>(x) & (p.tw - 1))];
  const u32 ux = WrapCoord(x, p.tw, p.wms, p.minu, p.maxu), uy = WrapCoord(y, p.th, p.wmt, p.minv, p.maxv);
  return p.texPix[static_cast<std::size_t>(uy & (p.th - 1)) * p.tw + (ux & (p.tw - 1))];
}
inline u32 ReadAt(const Surf& s, u32 a) {  // a stored pixel at a byte address from SurfAddr
  if (s.kind == Kind::C32 || s.kind == Kind::Z32) {
    u32 v;
    memcpy(&v, &g_mem[a & ~3u], 4);
    return (s.psm == CT24 || s.psm == Z24) ? (v & 0xFFFFFF) : v;
  }
  u16 h;
  memcpy(&h, &g_mem[a & ~1u], 2);
  return h;
}
inline void WriteAt(const Surf& s, u32 a, u32 value, u32 mask) {
  if (s.kind == Kind::C32 || s.kind == Kind::Z32) {
    if (s.psm == CT24 || s.psm == Z24) mask &= 0x00FFFFFFu;
    u32 old;
    memcpy(&old, &g_mem[a & ~3u], 4);
    old = (old & ~mask) | (value & mask);
    memcpy(&g_mem[a & ~3u], &old, 4);
  } else {
    u16 old;
    memcpy(&old, &g_mem[a & ~1u], 2);
    old = static_cast<u16>((old & ~mask) | (value & mask));
    memcpy(&g_mem[a & ~1u], &old, 2);
  }
}

// One pixel: texture, depth/alpha tests, blending, write. `col` is the interpolated vertex colour, (tu, tv) the texel position.
// Compiled for each combination of texturing, bilinear filtering and blending (DrawRows picks one per primitive): no
// per-pixel branches on them. Colour arithmetic runs on four channels at once; bilinear weights are 8-bit fixed point (the
// GS's own precision); each buffer address is worked out once per pixel.
template <bool kTme, bool kLinear, bool kAbe>
inline bool Shade(const Pipe& p, int px, int py, u32 z, __m128i vcol, float tu, float tv) {  // vcol: vertex colour lanes
  const u32 zv = p.zpsm == Z24 ? (z >> 8) : (p.zpsm == Z32 ? z : (z >> 16) & 0xFFFF);
  const u32 za = p.zte ? SurfAddr(p.zb, static_cast<u32>(px), static_cast<u32>(py)) : 0;
  if (p.zte && p.ztst != 1) {
    if (p.ztst == 0) return false;
    const u32 old = ReadAt(p.zb, za);
    if (p.ztst == 2 ? zv < old : zv <= old) return false;  // GEQUAL / GREATER
  }
  const u32 fa = SurfAddr(p.fb, static_cast<u32>(px), static_cast<u32>(py));
  if (p.date) {  // destination alpha test (stencil-like masks: car shadows, effects): a failed pixel is not written at all
    const u32 d = ReadAt(p.fb, fa);
    if (((d & (p.is16 ? 0x8000u : 0x80000000u)) != 0) != p.datm) return false;
  }
  __m128i c;
  if constexpr (kTme) {
    __m128i tex;
    if constexpr (kLinear) {
      const float fx = tu - 0.5f, fy = tv - 0.5f;
      const __m128 fl = _mm_floor_ps(_mm_setr_ps(fx, fy, 0, 0));  // (inline: std::floor was a library call per pixel)
      const float flx = _mm_cvtss_f32(fl), fly = _mm_cvtss_f32(_mm_shuffle_ps(fl, fl, 1));
      const i32 ix = static_cast<i32>(flx), iy = static_cast<i32>(fly);
      const int wx = static_cast<int>((fx - flx) * 256.0f), wy = static_cast<int>((fy - fly) * 256.0f);
      // the two columns and two rows wrapped once each (CLAMP / REGION textures wrapped every one of the four texels twice)
      u32 x0, x1, y0, y1;
      if (p.repeat) {
        x0 = static_cast<u32>(ix) & (p.tw - 1); x1 = static_cast<u32>(ix + 1) & (p.tw - 1);
        y0 = static_cast<u32>(iy) & (p.th - 1); y1 = static_cast<u32>(iy + 1) & (p.th - 1);
      } else {
        x0 = WrapCoord(ix, p.tw, p.wms, p.minu, p.maxu) & (p.tw - 1); x1 = WrapCoord(ix + 1, p.tw, p.wms, p.minu, p.maxu) & (p.tw - 1);
        y0 = WrapCoord(iy, p.th, p.wmt, p.minv, p.maxv) & (p.th - 1); y1 = WrapCoord(iy + 1, p.th, p.wmt, p.minv, p.maxv) & (p.th - 1);
      }
      u32 t00, t10, t01, t11;
      if (p.direct) {
        t00 = SurfReadRaw(p.texSurf, x0, y0); t10 = SurfReadRaw(p.texSurf, x1, y0);
        t01 = SurfReadRaw(p.texSurf, x0, y1); t11 = SurfReadRaw(p.texSurf, x1, y1);
      } else {
        const u32* r0 = p.texPix + static_cast<std::size_t>(y0) * p.tw;
        const u32* r1 = p.texPix + static_cast<std::size_t>(y1) * p.tw;
        t00 = r0[x0]; t10 = r0[x1]; t01 = r1[x0]; t11 = r1[x1];
      }
      // 16-bit lanes, both rows at once: left = (t00 | t01), right = (t10 | t11); each step a * (256 - w) + b * w <= 255 * 256
      const __m128i left = _mm_cvtepu8_epi16(_mm_set_epi32(0, 0, static_cast<int>(t01), static_cast<int>(t00)));
      const __m128i right = _mm_cvtepu8_epi16(_mm_set_epi32(0, 0, static_cast<int>(t11), static_cast<int>(t10)));
      const __m128i rows = _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(left, _mm_set1_epi16(static_cast<short>(256 - wx))),
                                                         _mm_mullo_epi16(right, _mm_set1_epi16(static_cast<short>(wx)))), 8);  // top | bottom
      const __m128i both = _mm_add_epi16(_mm_mullo_epi16(rows, _mm_setr_epi16(static_cast<short>(256 - wy), static_cast<short>(256 - wy), static_cast<short>(256 - wy),
                                                                              static_cast<short>(256 - wy), static_cast<short>(wy), static_cast<short>(wy),
                                                                              static_cast<short>(wy), static_cast<short>(wy))),
                                         _mm_setzero_si128());
      tex = _mm_cvtepu16_epi32(_mm_srli_epi16(_mm_add_epi16(both, _mm_srli_si128(both, 8)), 8));
    } else {
      i32 ix = static_cast<i32>(tu), iy = static_cast<i32>(tv);
      if (tu < 0 && static_cast<float>(ix) != tu) --ix;
      if (tv < 0 && static_cast<float>(iy) != tv) --iy;
      tex = Lanes(TexelPacked(p, ix, iy));
    }
    switch (p.tfx) {
      case 0:  // MODULATE
        c = Clamp255(_mm_srai_epi32(_mm_mullo_epi32(tex, vcol), 7));
        if (!p.tcc) c = _mm_insert_epi32(c, _mm_extract_epi32(vcol, 3), 3);
        break;
      case 1:  // DECAL
        c = p.tcc ? tex : _mm_insert_epi32(tex, _mm_extract_epi32(vcol, 3), 3);
        break;
      default: {  // HIGHLIGHT, HIGHLIGHT2
        const Rgba t = RgbaOf(tex), col = RgbaOf(vcol);
        c = LanesOf(Rgba{Clamp8((t.r * col.r >> 7) + col.a), Clamp8((t.g * col.g >> 7) + col.a), Clamp8((t.b * col.b >> 7) + col.a),
                         p.tcc ? Clamp8(t.a + col.a) : col.a});
        break;
      }
    }
  } else {
    c = Clamp255(vcol);
  }
  const int sa = _mm_extract_epi32(c, 3);  // source alpha
  bool writeZ = true;  // (alpha test fail modes can drop the depth write or the alpha channel)
  u32 keep = 0;
  if (p.ate) {
    const u32 av = static_cast<u32>(sa);
    bool pass = true;
    switch (p.atst) {
      case 0: pass = false; break;
      case 2: pass = av < p.aref; break;
      case 3: pass = av <= p.aref; break;
      case 4: pass = av == p.aref; break;
      case 5: pass = av >= p.aref; break;
      case 6: pass = av > p.aref; break;
      case 7: pass = av != p.aref; break;
      default: break;
    }
    if (!pass) {  // AFAIL: what a failed pixel still updates
      switch (p.afail) {
        case 1: writeZ = false; break;  // FB_ONLY: colour and alpha, no depth
        case 2:                         // ZB_ONLY: depth only
          if (!p.zmsk && p.zte) WriteAt(p.zb, za, zv, 0xFFFFFFFFu);
          return true;
        case 3: writeZ = false; keep |= p.is16 ? 0x8000u : 0xFF000000u; break;  // RGB_ONLY: no alpha, no depth
        default: return false;  // KEEP
      }
    }
  }
  const bool is16 = p.is16;
  bool blend = false;
  if constexpr (kAbe) blend = !p.pabe || (sa & 0x80);
  if (blend) {  // ((A - B) * C >> 7) + D, A/B/D from source, destination or 0, C from source alpha, destination alpha or FIX
    const u32 raw = ReadAt(p.fb, fa);
    const __m128i d = is16 ? LanesOf(Unpack16(raw, 128, 0)) : Lanes(raw);
    const u32 A = static_cast<u32>(p.alpha & 3), B = static_cast<u32>((p.alpha >> 2) & 3), C = static_cast<u32>((p.alpha >> 4) & 3), D = static_cast<u32>((p.alpha >> 6) & 3);
    const int ac = C == 0 ? sa : C == 1 ? _mm_extract_epi32(d, 3) : static_cast<int>((p.alpha >> 32) & 255);
    auto pick = [&](u32 sel) { return sel == 0 ? c : sel == 1 ? d : _mm_setzero_si128(); };
    const __m128i r = _mm_add_epi32(_mm_srai_epi32(_mm_mullo_epi32(_mm_sub_epi32(pick(A), pick(B)), _mm_set1_epi32(ac)), 7), pick(D));
    c = _mm_insert_epi32(Clamp255(r), sa, 3);  // (alpha stays the source's)
  }
  if (p.fba) c = _mm_insert_epi32(c, sa | 0x80, 3);
  u32 out;
  if (is16) {
    Rgba o = RgbaOf(c);
    if (p.dither) {  // the GS adds the matrix entry to each 8-bit component (clamped) before the cut to 5 bits
      const int d = p.dm[((py & 3) << 2) | (px & 3)];
      o.r = std::clamp(o.r + d, 0, 255); o.g = std::clamp(o.g + d, 0, 255); o.b = std::clamp(o.b + d, 0, 255);
    }
    out = static_cast<u32>((o.r >> 3) | ((o.g >> 3) << 5) | ((o.b >> 3) << 10) | ((o.a & 0x80) << 8));
  } else {
    out = PackLanes(c);
  }
  WriteAt(p.fb, fa, out, ~(p.fbmsk | keep));
  if (writeZ && !p.zmsk && p.zte) WriteAt(p.zb, za, zv, 0xFFFFFFFFu);
  return true;
}

// Diagnostic (SetPrimLog): one line per primitive whose rectangle covers at least 2048 pixels.
bool g_primLog = false;
std::string g_primLogText;
void PrimLogLine(const char* kind, const Pipe& p, int minx, int maxx, int miny, int maxy, u64 written) {
  if (!g_primLog || g_primLogText.size() > 2000000) return;
  const Ctx& c = *p.c;
  char line[320];
  snprintf(line, sizeof line,
           "%s %d,%d-%d,%d fb %u/%02X msk %08X z %u/%02X zte%d ztst%u zmsk%d tex%d %u/%02X %ux%u tfx%u tcc%d abe%d alpha %llX ate%d atst%u aref%u afail%u date%d datm%d fba%d px %llu\n",
           kind, minx, miny, maxx, maxy, static_cast<u32>(c.frame & 0x1FF), p.fpsm, p.fbmsk, static_cast<u32>(c.zbuf & 0x1FF), p.zpsm, p.zte, p.ztst,
           p.zmsk, p.tme, static_cast<u32>(c.tex0 & 0x3FFF), static_cast<u32>((c.tex0 >> 20) & 0x3F), p.tw, p.th, p.tfx, p.tcc, p.abe,
           static_cast<unsigned long long>(c.alpha), p.ate, p.atst, p.aref, p.afail, p.date, p.datm, p.fba, static_cast<unsigned long long>(written));
  g_primLogText += line;
}

// ---- primitives: set up on the game's thread, rows drawn by the band workers ---------------------------------------
// A race sends ~8000-13000 small primitives per refresh; drawing them on the game's thread took 13-17 ms of each 16.7 ms
// refresh. Now the game's thread only sets each primitive up (registers, texture, edge functions) and queues it; band
// workers draw it, each in its own rows (stripes of kStripe rows, interleaved between the workers), in queue order - every
// pixel is drawn by one thread in the order the game sent the primitives, as on the console.
struct Job {
  bool sprite = false;
  Pipe p = {};
  int minx = 0, maxx = 0, miny = 0, maxy = 0;
  // triangle: vertices (b and d ordered for a positive area), 1 / area, edge functions at (minx, miny) and their steps
  Vertex a = {}, b = {}, d = {};
  double inv = 0;
  i64 r0 = 0, r1 = 0, r2 = 0, dx0 = 0, dx1 = 0, dx2 = 0, dy0 = 0, dy1 = 0, dy2 = 0;
  // sprite: flat colour and depth, texel coordinates at the corners, upper-left corner and size (1/16 pixel)
  Rgba col = {};
  u32 z = 0;
  float su0 = 0, su1 = 0, sv0 = 0, sv1 = 0, fw = 1, fh = 1;
  i32 x0 = 0, y0 = 0;
};

template <bool kTme, bool kLinear, bool kAbe>
u64 TriangleRow(const Job& j, int py) {
  const Pipe& p = j.p;
  const Vertex &a = j.a, &b = j.b, &d = j.d;
  const float tw = static_cast<float>(p.tw), th = static_cast<float>(p.th);
  const i64 k = py - j.miny;
  i64 w[3] = {j.r0 + j.dy0 * k, j.r1 + j.dy1 * k, j.r2 + j.dy2 * k};
  const i64 dx[3] = {j.dx0, j.dx1, j.dx2};
  // The row's span inside the triangle, from the three edge functions (each linear in x): the bounding box is about twice
  // the triangle, and every pixel outside it used to be visited and tested.
  int lo = j.minx, hi = j.maxx;
  for (int e = 0; e < 3; ++e) {
    if (dx[e] > 0) {
      if (w[e] < 0) lo = static_cast<int>(std::max<i64>(lo, j.minx + (-w[e] + dx[e] - 1) / dx[e]));
    } else if (w[e] < 0) {
      return 0;  // (decreasing or constant and already outside: nothing on this row)
    } else if (dx[e] < 0) {
      hi = static_cast<int>(std::min<i64>(hi, j.minx + w[e] / -dx[e]));
    }
  }
  if (lo > hi) return 0;
  // Attributes at the span's first pixel and their step per pixel (barycentric weights l0 = w0 / area, l1 = w1 / area:
  // value = d + (a - d) l0 + (b - d) l1), stepped by additions instead of evaluating ten of them at every pixel.
  const double l0 = static_cast<double>(w[0] + dx[0] * (lo - j.minx)) * j.inv, l1 = static_cast<double>(w[1] + dx[1] * (lo - j.minx)) * j.inv;
  const double s0 = static_cast<double>(dx[0]) * j.inv, s1 = static_cast<double>(dx[1]) * j.inv;
  auto at = [&](float va, float vb, float vd) { return static_cast<float>(vd + (va - vd) * l0 + (vb - vd) * l1); };
  auto step = [&](float va, float vb, float vd) { return static_cast<float>((va - vd) * s0 + (vb - vd) * s1); };
  double z = static_cast<double>(d.z) + (static_cast<double>(a.z) - d.z) * l0 + (static_cast<double>(b.z) - d.z) * l1;
  const double zs = (static_cast<double>(a.z) - d.z) * s0 + (static_cast<double>(b.z) - d.z) * s1;
  __m128 vc = _mm_setr_ps(at(a.r, b.r, d.r), at(a.g, b.g, d.g), at(a.b, b.b, d.b), at(a.a, b.a, d.a));  // colour, four lanes
  const __m128 vcs = _mm_setr_ps(step(a.r, b.r, d.r), step(a.g, b.g, d.g), step(a.b, b.b, d.b), step(a.a, b.a, d.a));
  float tx = 0, ty = 0, tq = 0, txs = 0, tys = 0, tqs = 0;  // u, v (fixed) or s, t, q (perspective)
  if constexpr (kTme) {
    if (p.fst) { tx = at(a.u, b.u, d.u); ty = at(a.v, b.v, d.v); txs = step(a.u, b.u, d.u); tys = step(a.v, b.v, d.v); }
    else {
      tx = at(a.s, b.s, d.s); ty = at(a.t, b.t, d.t); tq = at(a.q, b.q, d.q);
      txs = step(a.s, b.s, d.s); tys = step(a.t, b.t, d.t); tqs = step(a.q, b.q, d.q);
    }
  }
  tl_shaded += static_cast<u64>(hi - lo + 1);
  const __m128i flatCol = LanesOf(Rgba{static_cast<int>(d.r), static_cast<int>(d.g), static_cast<int>(d.b), static_cast<int>(d.a)});
  u64 written = 0;
  for (int px = lo; px <= hi; ++px, z += zs, vc = _mm_add_ps(vc, vcs), tx += txs, ty += tys, tq += tqs) {
    const u32 zi = static_cast<u32>(std::clamp(z, 0.0, 4294967295.0));
    const __m128i col = p.flat ? flatCol : _mm_cvttps_epi32(vc);
    float tu = 0, tv = 0;
    if constexpr (kTme) {
      if (p.fst) {
        tu = tx * (1.0f / 16.0f);
        tv = ty * (1.0f / 16.0f);
      } else if (tq != 0.0f) {
        const float rq = 1.0f / tq;
        tu = tx * rq * tw;
        tv = ty * rq * th;
      }
    }
    written += Shade<kTme, kLinear, kAbe>(p, px, py, zi, col, tu, tv) ? 1 : 0;
  }
  return written;
}

template <bool kTme, bool kLinear, bool kAbe>
u64 SpriteRow(const Job& j, int py) {
  // texture coordinates at the pixel's integer position, as the GS samples (texel i's centre is at i + 0.5: a 1:1 copy sends
  // u = x + 0.5); at the pixel centre they were half a texel off and bilinear copies blurred every row and column
  const float fy = (static_cast<float>(py * 16 - j.y0)) / j.fh;
  const float tv = j.sv0 + (j.sv1 - j.sv0) * fy;
  const float du = (j.su1 - j.su0) / j.fw;  // texel step per 1/16 pixel (a multiply per pixel, not a division)
  const __m128i col = LanesOf(j.col);
  tl_shaded += static_cast<u64>(j.maxx - j.minx + 1);
  u64 written = 0;
  for (int px = j.minx; px <= j.maxx; ++px)
    written += Shade<kTme, kLinear, kAbe>(j.p, px, py, j.z, col, j.su0 + du * static_cast<float>(px * 16 - j.x0), tv) ? 1 : 0;
  return written;
}

template <bool kTme, bool kLinear, bool kAbe>
u64 DrawRowsT(const Job& j, int y0, int y1) {
  u64 written = 0;
  for (int py = y0; py <= y1; ++py) written += j.sprite ? SpriteRow<kTme, kLinear, kAbe>(j, py) : TriangleRow<kTme, kLinear, kAbe>(j, py);
  return written;
}
u64 DrawRows(const Job& j, int y0, int y1) {
  switch ((j.p.tme ? 4 : 0) | (j.p.tme && j.p.linear ? 2 : 0) | (j.p.abe ? 1 : 0)) {
    case 0: return DrawRowsT<false, false, false>(j, y0, y1);
    case 1: return DrawRowsT<false, false, true>(j, y0, y1);
    case 4: return DrawRowsT<true, false, false>(j, y0, y1);
    case 5: return DrawRowsT<true, false, true>(j, y0, y1);
    case 6: return DrawRowsT<true, true, false>(j, y0, y1);
    default: return DrawRowsT<true, true, true>(j, y0, y1);
  }
}
void CountPixels(const Job& j, u64 written) {
  if (tl_shaded) { g_shadedCount.fetch_add(tl_shaded, std::memory_order_relaxed); tl_shaded = 0; }
  if (!written) return;
  g_pixelCount.fetch_add(written, std::memory_order_relaxed);
  g_targetPixels[(j.p.fb.base >> 13) & 511].fetch_add(written, std::memory_order_relaxed);
  if (j.p.tme) g_texturedCount.fetch_add(written, std::memory_order_relaxed);
}

class BandPool {
 public:
  BandPool() {
    const char* env = std::getenv("HP2_GS_THREADS");  // 0 = draw on the game's thread
    // default (hw::BandWorkers, by physical cores): 5/8 of them from 12 up (10 of 16: fill test, HP2_GS_FILLTEST, best there;
    // 12 slowed flat fills and the game's and GS threads share cores with them), else all but the game's and GS threads
    unsigned want = env ? static_cast<unsigned>(std::atoi(env)) : hw::BandWorkers(hw::PhysicalCores());
    want = std::min(want, 16u);
    if (want < 2) want = 0;  // a single worker gains nothing over drawing in place
    m_count = want;
    if (!want) return;
    m_jobs.resize(kCapacity);
    m_done = std::make_unique<Done[]>(want);
    for (unsigned i = 0; i < want; ++i) m_workers.emplace_back([this, i] { Worker(i); });
  }
  ~BandPool() {
    m_quit.store(true);
    m_signal.fetch_add(1);
    m_signal.notify_all();
    for (auto& t : m_workers) t.join();
  }
  bool Active() const { return m_count != 0; }
  Job& Next() {  // the slot for the next primitive, filled in place (a primitive is ~500 bytes)
    if (m_seq >= m_freeUntil) {  // the slot still holds a primitive some worker has not drawn
      WaitDone(m_seq - kCapacity + 1);
      m_freeUntil = MinDone() + kCapacity;
    }
    return m_jobs[m_seq % kCapacity];
  }
  void Publish() {  // the slot from Next() is ready to draw
    ++m_seq;
    m_published.store(m_seq);
    if (m_sleepers.load() > 0) {
      m_signal.fetch_add(1);
      m_signal.notify_all();
    }
  }
  void Barrier() { WaitDone(m_seq); }
  bool Drawn(u64 end) {  // every primitive before `end` drawn already (no waiting)
    if (m_doneCache >= end) return true;
    m_doneCache = MinDone();
    return m_doneCache >= end;
  }
  u64 NextEnd() const { return m_seq + 1; }
  void WaitUntil(u64 end) {  // (cheap when the workers are already past it)
    if (end > m_seq) end = m_seq;
    if (m_doneCache >= end) return;
    m_doneCache = MinDone();
    if (m_doneCache >= end) return;
    WaitDone(end);
    m_doneCache = MinDone();
  }

 private:
  static constexpr u64 kCapacity = 16384;
  static constexpr int kStripe = 8;
  static constexpr u64 kSpinCycles = 1'000'000;  // time-stamp cycles (~0.3 ms at 3-5 GHz)
#pragma warning(push)
#pragma warning(disable : 4324)  // padded to a cache line on purpose: each worker writes its own
  struct alignas(64) Done { std::atomic<u64> v{0}; };
#pragma warning(pop)

  u64 MinDone() const {
    u64 m = ~0ull;
    for (unsigned i = 0; i < m_count; ++i) m = std::min(m, m_done[i].v.load(std::memory_order_acquire));
    return m;
  }
  void WaitDone(u64 target) {
    static const int pauses = PauseWindow(4000);
    for (unsigned i = 0; i < m_count; ++i)
      for (int spins = 0; m_done[i].v.load(std::memory_order_acquire) < target; ++spins) {
        if (spins < pauses) _mm_pause();
        else std::this_thread::yield();
      }
  }
  void Worker(unsigned w) {
    hw::NameThread(L"band");
    RegisterProfiledThread("workers");
    u64 next = 0;
    const int n = static_cast<int>(m_count);
    const u64 spinWindow = SpinWindow(kSpinCycles);
    for (;;) {
      u64 pub = m_published.load(std::memory_order_acquire);
      // nothing queued: spin ~0.3 ms (while a frame is being set up the next primitive comes within microseconds, and
      // waking a sleeping worker costs the game's thread a system call), then sleep until the next primitive
      for (u64 since = __rdtsc(); pub == next; pub = m_published.load(std::memory_order_acquire)) {
        if (m_quit.load(std::memory_order_relaxed)) return;
        if (__rdtsc() - since < spinWindow) { _mm_pause(); continue; }
        const u32 sig = m_signal.load();
        m_sleepers.fetch_add(1);
        if (m_published.load() == next && !m_quit.load()) m_signal.wait(sig);
        m_sleepers.fetch_sub(1);
        since = __rdtsc();
      }
      for (; next < pub; ++next) {
        const Job& j = m_jobs[next % kCapacity];
        const int first = j.miny / kStripe;
        u64 written = 0;
        for (int s = first + (static_cast<int>(w) - first % n + n) % n; s * kStripe <= j.maxy; s += n)
          written += DrawRows(j, std::max(j.miny, s * kStripe), std::min(j.maxy, s * kStripe + kStripe - 1));
        CountPixels(j, written);
        m_done[w].v.store(next + 1, std::memory_order_release);
      }
    }
  }

  unsigned m_count = 0;
  std::vector<Job> m_jobs;
  std::unique_ptr<Done[]> m_done;
  std::vector<std::thread> m_workers;
  u64 m_seq = 0, m_freeUntil = kCapacity, m_doneCache = 0;  // GS thread only
  std::atomic<u64> m_published{0};
  std::atomic<u32> m_signal{0};
  std::atomic<int> m_sleepers{0};
  std::atomic<bool> m_quit{false};
};
std::atomic<BandPool*> g_bandPool{nullptr};
BandPool& Bands() {
  static BandPool pool;
  g_bandPool.store(&pool);
  return pool;
}
// The pool when it exists. It is made by the first primitive that is drawn by the software rasteriser (Queued, NewJob, Submit):
// with the GPU renderer nothing is, so no worker threads are started (HP2_EAGER_POOLS=1: made at the first question, as before).
BandPool* BandsIfMade() {
  static const bool eager = std::getenv("HP2_EAGER_POOLS") != nullptr;
  if (eager) return &Bands();
  return g_bandPool.load();
}
// Local-to-host transfers (TRXDIR 1): the source rectangle of BITBLTBUF/TRXPOS/TRXREG packed as the GS sends it (32-bit
// formats 4 bytes a pixel, 24-bit 3, 16-bit 2), made on the GS thread when TRXDIR is written. The race reads 32x32 pixels of
// its depth buffer around the sun each frame and dims the glare by how much of it is covered.
std::vector<u8> g_readback;

// Depth read-backs without the game's thread waiting (the sun test): the GS thread keeps its newest answer from the GPU,
// keyed by the depth buffer and the rectangle's size (the rectangle follows the sun, so not by position). When the game
// asks again, it gets that answer at once (a frame or two old) instead of waiting for the GS thread to finish everything
// queued before the request: that wait, every frame the sun was on screen, was a stutter.
std::mutex g_depthAnswerMutex;
u64 g_depthAnswerKey = 0;
std::vector<u8> g_depthAnswer;
u64 DepthAnswerKey(u64 bitbltbuf, u64 trxreg) { return (bitbltbuf & 0x3F3F3FFFull) | ((trxreg & 0xFFF) << 32) | (((trxreg >> 32) & 0xFFF) << 44); }

// Local-to-host transfers (TRXDIR 1): the source rectangle of BITBLTBUF/TRXPOS/TRXREG packed as the GS sends it (32-bit
// formats 4 bytes a pixel, 24-bit 3, 16-bit 2), made on the GS thread when TRXDIR is written. The race reads 32x32 pixels of
// its depth buffer around the sun each frame and dims the glare by how much of it is covered.
void PrepareReadBack() {
  const u32 sbp = static_cast<u32>(g_bitbltbuf & 0x3FFF), sbw = static_cast<u32>((g_bitbltbuf >> 16) & 63),
            spsm = static_cast<u32>((g_bitbltbuf >> 24) & 0x3F);
  const u32 sx = static_cast<u32>(g_trxpos & 0x7FF), sy = static_cast<u32>((g_trxpos >> 16) & 0x7FF);
  const u32 w = static_cast<u32>(g_trxreg & 0xFFF), h = static_cast<u32>((g_trxreg >> 32) & 0xFFF);
  const u32 bytes = (spsm & 0xF) == 0 ? 4 : (spsm & 0xF) == 1 ? 3 : 2;  // (CT32/Z32, CT24/Z24, the 16-bit formats)
  g_readback.clear();
  if (w == 0 || h == 0 || w * h > 1024 * 1024) return;
  std::vector<u32> px(static_cast<std::size_t>(w) * h);
  std::vector<std::uint32_t> z;
  if (gpu::Enabled() && (spsm == Z32 || spsm == Z24) && gpu::ReadDepth(sbp, static_cast<int>(sx), static_cast<int>(sy),
                                                                        static_cast<int>(w), static_cast<int>(h), z)) {
    for (std::size_t i = 0; i < px.size(); ++i) px[i] = spsm == Z24 ? z[i] >> 8 : z[i];  // (Z24 keeps the top 24 bits)
    std::vector<u8> answer(px.size() * bytes);
    for (std::size_t i = 0; i < px.size(); ++i) std::memcpy(&answer[i * bytes], &px[i], bytes);
    std::lock_guard<std::mutex> lock(g_depthAnswerMutex);
    g_depthAnswerKey = DepthAnswerKey(g_bitbltbuf, g_trxreg);
    g_depthAnswer = std::move(answer);
  } else {
    if (gpu::Enabled()) gpu::Note("local to host from GS memory");
    DrawBarrier();
    for (u32 y = 0; y < h; ++y)
      for (u32 x = 0; x < w; ++x) px[static_cast<std::size_t>(y) * w + x] = ReadPixel(spsm, sbp, sbw, sx + x, sy + y);
  }
  g_readback.resize(px.size() * bytes);
  for (std::size_t i = 0; i < px.size(); ++i) std::memcpy(&g_readback[i * bytes], &px[i], bytes);
  static const bool readLog = getenv("HP2_READBACK_LOG") != nullptr;  // development: what the game gets
  static int logged = 0;
  if (readLog && logged++ < 2000)
    if (FILE* f = fopen(".cache/native/gs_readback.txt", logged == 1 ? "w" : "a")) {
      u32 lo = ~0u, hi = 0, zeros = 0;
      for (u32 v : px) { lo = std::min(lo, v); hi = std::max(hi, v); zeros += v == 0; }
      fprintf(f, "%s psm %02X at %u,%u %ux%u: min %08X max %08X zeros %u\n", z.empty() ? "memory" : "gpu", spsm, sx, sy, w, h, lo, hi, zeros);
      fclose(f);
    }
}

void DrawBarrier() {
  BandPool* pool = BandsIfMade();
  if (!pool || !pool->Active()) return;
  const u64 t0 = __rdtsc();
  pool->Barrier();
  const u64 dt = __rdtsc() - t0;
  g_stats.waitTicks += dt;
  g_stats.waitByReason[kWaitFull] += dt;
  if (dt > 20000) ++g_stats.waitsByReason[kWaitFull];
}
u64 NextJobEnd() { return Bands().NextEnd(); }
void WaitForJobs(u64 end, int reason) {
  BandPool* pool = BandsIfMade();
  if (!pool || !pool->Active()) return;
  const u64 t0 = __rdtsc();
  pool->WaitUntil(end);
  const u64 dt = __rdtsc() - t0;
  g_stats.waitTicks += dt;
  g_stats.waitByReason[reason] += dt;
  if (dt > 20000) ++g_stats.waitsByReason[reason];  // (more than a few microseconds: an actual wait)
}

// Where a primitive is set up: its queue slot, or (no workers, or the primitive log wants pixel counts) a local one.
// The worker pools are made only once the software rasteriser has shown a picture (L5): the first primitives of a run come before
// the first present, where the renderer choice (GPU or software) is made, and they are drawn in place. HP2_EAGER_POOLS=1: at once.
std::atomic<bool> g_softwareShown{false};
bool PoolsAllowed() {
  static const bool eager = std::getenv("HP2_EAGER_POOLS") != nullptr;
  return eager || g_softwareShown.load(std::memory_order_relaxed);
}
bool Queued() { return PoolsAllowed() && Bands().Active() && !g_primLog; }
Job& NewJob() {
  static Job serial;
  return Queued() ? Bands().Next() : serial;
}
// Queues a set-up primitive (or draws it at once).
void Submit(Job& j, const char* kind) {
  BumpRect(j.p.fb, j.minx, j.maxx, j.miny, j.maxy);
  if (!j.p.zmsk && j.p.zte) BumpRect(j.p.zb, j.minx, j.maxx, j.miny, j.maxy);
  if (!Queued()) {
    DrawBarrier();  // (in order with what is queued)
    const u64 before = g_pixelCount.load();
    if (PoolsAllowed() && static_cast<i64>(j.maxx - j.minx + 1) * (j.maxy - j.miny + 1) >= kParallelArea) Pool().Run(j.miny, j.maxy, [&](int y) { CountPixels(j, DrawRows(j, y, y)); });
    else CountPixels(j, DrawRows(j, j.miny, j.maxy));
    PrimLogLine(kind, j.p, j.minx, j.maxx, j.miny, j.maxy, g_pixelCount.load() - before);
    return;
  }
  MarkPending(j.p.fb, j.minx, j.maxx, j.miny, j.maxy);
  if (j.p.zte) MarkPending(j.p.zb, j.minx, j.maxx, j.miny, j.maxy);
  Bands().Publish();
}

// ---- GPU renderer hand-over (ADR 0014): with HP2_GPU=1 primitives go to gs_gpu.cpp instead of the band workers -----------
gpu::State GpuState() {
  const Ctx& c = g_ctx[(g_prim >> 9) & 1];
  return {g_prim, c.frame, c.zbuf, c.test, c.alpha, c.tex0, c.tex1, c.clamp, c.scissor, g_texa, g_fba[(g_prim >> 9) & 1], g_pabe, g_dimx, g_dthe};
}
// A GPU target's picture stored into GS memory in the layout of its own format (CT32, or CT16 for a 16-bit target: its swizzled variant
// is not told apart), so a draw that samples those pages as another format (the indexed T8/T4 read of a frame buffer: its colour
// channels as palette indices) decodes what the GPU drew. The pages' versions change; the target itself stays as it is.
void StoreTargetColor(const gpu::ColorRead& r) {
  const u32 psm = r.is16 ? CT16 : CT32;
  const int pageRows = r.is16 ? 64 : 32;
  for (int y = 0; y < r.h; ++y) {
    if (y / pageRows < 64 && ((r.skipRows >> (y / pageRows)) & 1)) continue;
    for (int x = 0; x < r.w; ++x)
      WritePixel(psm, r.page * 32, r.fbw, static_cast<u32>(x), static_cast<u32>(y), colorpack::Pack(psm, (*r.px)[static_cast<std::size_t>(y) * r.w + x], r.wide));
  }
}
// The 256 colours of the palette as context `c` reads them (RGBA; the same buffer again while the palette stays).
std::shared_ptr<const u32[]> PaletteColours(const Ctx& c) {
  static u64 version = ~0ull, texa = 0;
  static std::shared_ptr<const u32[]> last;
  if (!last || version != g_clutVersion || texa != g_texa) {
    auto pal = std::make_shared<u32[]>(256);
    for (u32 i = 0; i < 256; ++i) {
      const Rgba e = ClutLookup(c, i);
      pal[i] = static_cast<u32>(e.r) | (static_cast<u32>(e.g) << 8) | (static_cast<u32>(e.b) << 16) | (static_cast<u32>(e.a) << 24);
    }
    last = std::move(pal);
    version = g_clutVersion;
    texa = g_texa;
  }
  return last;
}
void ReadBufferRows(u32 bp, u32 bw, int y, int h, std::vector<u32>& rgba) {  // (gpu::ReadMemory)
  DrawBarrier();
  const u32 w = bw * 64;
  rgba.resize(static_cast<std::size_t>(w) * static_cast<u32>(h));
  for (u32 r = 0; r < static_cast<u32>(h); ++r)
    for (u32 x = 0; x < w; ++x) rgba[static_cast<std::size_t>(r) * w + x] = ReadPixel(CT32, bp, bw, x, static_cast<u32>(y) + r);
}
// The answer is by reference (no copy of its two shared_ptrs per primitive): it stays as it is until the next call of this function.
// fresh: past the memo, the full way (HP2_PRIM_CHECK; HP2_VERIFY_CACHES does the same and compares here).
const gpu::Texture& GpuTexture(bool fresh = false) {  // a GPU target when TEX0 names one, else the decoded texture of the CPU cache
  static const gpu::Texture untextured;
  if (!((g_prim >> 4) & 1)) return untextured;
  const Ctx& c = g_ctx[(g_prim >> 9) & 1];
  if (gpu::IsTarget(c.tex0)) {
    static const gpu::Texture target = [] {
      gpu::Texture x;
      x.target = true;
      return x;
    }();
    return target;
  }
  if (gpu::IsIndexedTarget(c.tex0)) {
    static gpu::Texture indexed;
    indexed.target = true;
    indexed.palette = PaletteColours(c);
    return indexed;
  }
  // A primitive that uses the texture state of the one before it (the same TEX0 and TEXA, no write into local memory, no palette load,
  // no change to the GPU's targets in between) gets that answer again: the decode lookup and the target coverage test are skipped.
  // HP2_NO_DRAW_MEMO=1: always asked afresh. HP2_VERIFY_CACHES=1: asked afresh as well, and compared with the memo.
  static const bool noMemo = std::getenv("HP2_NO_DRAW_MEMO") != nullptr;
  static const bool verify = std::getenv("HP2_VERIFY_CACHES") != nullptr;
  struct Memo {
    bool valid = false;
    u64 tex0 = 0, texa = 0, memEpoch = 0, clutVersion = 0, targetEpoch = 0;
    u64 drawSerial = 0;  // non-zero: the answer used a colour read-back, good only while no target is drawn into
    u64 readGen = 0;     // non-zero (drawSerial 0): the answer used that read-back generation, good while the same cache would be served
    std::vector<u16> pages;  // (the texture's pages, to ask gpu::CachedReadGen with)
    gpu::Texture result;
    char what[96] = {};
  };
  static Memo memo;
  FlushTransferPages();  // (a running transfer's page bumps count: they change g_memEpoch)
  const u64 tex0Key = c.tex0 & ~(0x7ull << 61);
  const u64 targetEpoch = gpu::TargetEpoch();
  bool hit = !noMemo && memo.valid && memo.tex0 == tex0Key && memo.texa == g_texa && memo.memEpoch == g_memEpoch &&
             memo.clutVersion == g_clutVersion && memo.targetEpoch == targetEpoch &&
             (!memo.drawSerial || memo.drawSerial == gpu::DrawSerial());
  if (hit && memo.readGen) {
    u64 gen = 0;
    hit = gpu::CachedReadGen(memo.pages, gen) && gen == memo.readGen;
  }
  if (hit && !verify && !fresh) {
    if (memo.what[0]) gpu::Note(memo.what);
    return memo.result;
  }
  gpu::Texture t;
  const TexCache* tcp = &GetTexture(c);
  char what[96] = {};
  u64 readSerial = 0, readGen = 0;
  bool covered = gpu::CoversPages(tcp->pageList);
  // The memory behind a GPU target is stale (the picture is on the GPU): read it back once per drawn picture and decode that
  // (HP2_COLOR_READBACK=0: off, the draw uses the stale memory as before).
  static const bool colorReadback = [] { const char* e = std::getenv("HP2_COLOR_READBACK"); return !(e && e[0] == '0'); }();
  if (covered && colorReadback) {
    // T8H only: its index is the alpha byte, so the target keeps all 8 bits (ADR 0043). A T8 / T4 texture whose rows run past the
    // end of GS memory wraps onto a frame buffer's pages and must not change that buffer.
    if (((c.tex0 >> 20) & 0x3F) == 0x1B) gpu::MarkWideAlpha(tcp->pageList);
    std::vector<gpu::ColorRead> reads;
    const int got = gpu::ReadColor(tcp->pageList, reads);
    if (got > 0) {
      // A picture (generation) already stored into GS memory, with the texture's pages untouched since, is not stored again: the
      // store bumps every page version and would force a decode of the same image for each primitive.
      static std::map<u32, std::pair<u64, u64>> stored;  // target (page, width, 16-bit) -> (generation, page-version sum after its store)
      const auto key = [](const gpu::ColorRead& r) { return r.page | (r.fbw << 16) | (r.is16 ? 1u << 31 : 0u); };
      const u64 sumNow = PageVersionSum(tcp->pageList);
      bool unstored = false;
      for (const gpu::ColorRead& r : reads) {
        const auto it = stored.find(key(r));
        if (it == stored.end() || it->second.first != r.gen || it->second.second != sumNow) unstored = true;
      }
      if (unstored) {
        const auto t0 = std::chrono::steady_clock::now();
        DrawBarrier();
        for (const gpu::ColorRead& r : reads) StoreTargetColor(r);
        tcp = &GetTexture(c);  // (the pages' versions changed: decoded again)
        const u64 sumAfter = PageVersionSum(tcp->pageList);
        for (const gpu::ColorRead& r : reads) stored[key(r)] = {r.gen, sumAfter};
        perf::Add(perf::g.colorStores, 1);
        perf::Add(perf::g.colorStoreNs, static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count()));
      } else {
        perf::Add(perf::g.colorStoreSkips, 1);
      }
      if (reads.size() == 1) readGen = reads[0].gen;
    }
    const bool bustedLog = gpu::BustedOn();
    const auto bustedT0 = bustedLog ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    static std::uint64_t lastHeavyMs = 0;
    static bool heavyDone = false;
    const bool heavyDue = bustedLog && (!heavyDone || gpu::BustedMs() - lastHeavyMs >= 250);  // heavy statistics at most every 250 ms
    std::uint64_t texHash = 0;
    if (heavyDue) {
      const TexCache* dHash = tcp;
      if (dHash->pix) {
        static const std::uint32_t* hp = nullptr;  // hash cached by decode pointer (recomputed only when the decoded picture changes)
        static std::size_t hn = 0;
        static std::uint64_t hh = 0;
        const std::size_t cnt = static_cast<std::size_t>(dHash->w) * dHash->h;
        if (hp != dHash->pix.get() || hn != cnt) {
          hh = gpu::BustedHash(dHash->pix.get(), cnt);
          hp = dHash->pix.get();
          hn = cnt;
        }
        texHash = hh;
      }
    }
    if (heavyDue && gpu::BustedGate(0xC0200000ull | (c.tex0 & 0x3FFF) | (((c.tex0 >> 20) & 0x3F) << 14) | (static_cast<std::uint64_t>(got + 1) << 22), texHash)) {
      heavyDone = true;
      lastHeavyMs = gpu::BustedMs();
      const TexCache& d = *tcp;
      unsigned mn[4] = {255, 255, 255, 255}, mx[4] = {0, 0, 0, 0};
      unsigned long long sum[4] = {0, 0, 0, 0};
      const std::size_t n = d.pix ? static_cast<std::size_t>(d.w) * d.h : 0;
      std::size_t sampled = 0;
      for (std::size_t i = 0; i < n; i += 16, ++sampled)  // statistics only: stride 16
        for (int k = 0; k < 4; ++k) {
          const unsigned b = (d.pix[i] >> (8 * k)) & 255;
          mn[k] = std::min(mn[k], b);
          mx[k] = std::max(mx[k], b);
          sum[k] += b;
        }
      std::string order;
      for (const gpu::ColorRead& r : reads) order += std::to_string(r.page) + ",";
      char line[700];
      snprintf(line, sizeof line,
               "colortex: hash=%016llX got %d tex0 tbp=%u tbw=%u psm=%02X size=%ux%u used_targets=[%s] pix R[%u,%u,%llu] G[%u,%u,%llu] B[%u,%u,%llu] A[%u,%u,%llu] pages=%zu draw_tex0=%016llX prim=%llX",
               static_cast<unsigned long long>(texHash), got, static_cast<u32>(c.tex0 & 0x3FFF), static_cast<u32>((c.tex0 >> 14) & 0x3F), static_cast<u32>((c.tex0 >> 20) & 0x3F), d.w, d.h,
               order.c_str(), mn[0], mx[0], sampled ? sum[0] / sampled : 0, mn[1], mx[1], sampled ? sum[1] / sampled : 0, mn[2], mx[2], sampled ? sum[2] / sampled : 0, mn[3], mx[3],
               sampled ? sum[3] / sampled : 0, tcp->pageList.size(), static_cast<unsigned long long>(c.tex0), static_cast<unsigned long long>(g_prim));
      gpu::BustedLine(0, "%s", line);
      const u32 tpsm = static_cast<u32>((c.tex0 >> 20) & 0x3F);
      if ((tpsm == 0x1B || tpsm == 0x14 || tpsm == 0x13) && !reads.empty() && reads[0].px) {
        const std::vector<std::uint32_t>& rp = *reads[0].px;
        std::size_t bucket[4] = {0, 0, 0, 0}, n80 = 0, n7F = 0;
        std::size_t hist[256] = {};
        for (std::size_t i = 0; i < rp.size(); i += 16) {  // statistics only: stride 16
          const u32 a = rp[i] >> 24;
          ++bucket[a >> 6];
          ++hist[a];
        }
        n80 = hist[0x80];
        n7F = hist[0x7F];
        u32 top = 0;
        for (u32 a = 1; a < 256; ++a)
          if (hist[a] > hist[top]) top = a;
        std::string clutHex;
        for (u32 i = 0; i < 8; ++i) {
          const Rgba e = ClutLookup(c, i);
          char b[16];
          snprintf(b, sizeof b, "%s%02X%02X%02X%02X", i ? " " : "", e.r & 255, e.g & 255, e.b & 255, e.a & 255);
          clutHex += b;
        }
        gpu::BustedLine(5, "colortex-clut: psm=%02X cbp=%u cpsm=%u csm=%u csa=%u cld=%u clut16=%d readA buckets[0-63,64-127,128-191,192-255]=[%zu,%zu,%zu,%zu] a==0x80:%zu a==0x7F:%zu topA=0x%02X(%zu of %zu) clut8(RGBA)=%s",
                        tpsm, static_cast<u32>((c.tex0 >> 37) & 0x3FFF), static_cast<u32>((c.tex0 >> 51) & 15), static_cast<u32>((c.tex0 >> 55) & 1),
                        static_cast<u32>((c.tex0 >> 56) & 31), static_cast<u32>((c.tex0 >> 61) & 7), g_clut16 ? 1 : 0, bucket[0], bucket[1], bucket[2], bucket[3],
                        n80, n7F, top, hist[top], rp.size(), clutHex.c_str());
      }
    }
    if (bustedLog) {
      static std::uint64_t coversMs = 0;
      static int coversN = 0;
      const std::uint64_t ms = gpu::BustedMs();
      if (coversN < 40 || ms - coversMs >= 1000) {
        ++coversN;
        coversMs = ms;
        gpu::BustedLine(5, "covers: tbp=%u tbw=%u -> [%s]", static_cast<u32>(c.tex0 & 0x3FFF), static_cast<u32>((c.tex0 >> 14) & 0x3F),
                        gpu::CoversDesc(static_cast<std::uint16_t>((c.tex0 & 0x3FFF) / 32)).c_str());
      }
      perf::Add(perf::g.bustedNs, static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - bustedT0).count()));
    }
    if (got >= 0) {
      covered = false;
      readSerial = readGen ? 0 : gpu::DrawSerial();
      t.noPack = true;  // (a picture that changes: no pack lookup)
    }
  }
  const TexCache& tc = *tcp;
  if (covered) {
    snprintf(what, sizeof what, "texture %u/%02X %ux%u from GPU-drawn memory", static_cast<u32>(c.tex0 & 0x3FFF),
             static_cast<u32>((c.tex0 >> 20) & 0x3F), tc.w, tc.h);
    gpu::Note(what);
    // (a GPU target's page range can overlap a texture the game uploaded over it - the title logo, 395FC6F68EDBDD7A, sits in the pages
    // of the 352 target's 448 rows - and its bytes are still the uploaded picture: when the pack has a replacement for exactly those
    // bytes, it is served; stale bytes would not match any hash)
    t.noPack = !(tc.pix && texpack::Active() && texpack::Has(texpack::HashCounted(tc.pix.get(), tc.w, tc.h)));
  }
  t.slot = tc.tex0 ^ (tc.texa * 0x9E3779B97F4A7C15ull);
  t.pix = tc.pix;
  t.w = tc.w;
  t.h = tc.h;
  if (hit) {  // verify mode: the memo's answer against the fresh one
    perf::Add(perf::g.verifyChecks, 1);
    if (memo.result.pix != t.pix || memo.result.w != t.w || memo.result.h != t.h || memo.result.noPack != t.noPack || memo.result.slot != t.slot)
      perf::Add(perf::g.verifyMismatches, 1);
  }
  // (GetTexture may have bumped the epochs itself: the memo is filled after it, from the values the next call will see)
  memo.valid = true;
  memo.tex0 = tex0Key;
  memo.texa = g_texa;
  memo.memEpoch = g_memEpoch;
  memo.clutVersion = g_clutVersion;
  memo.targetEpoch = gpu::TargetEpoch();
  memo.drawSerial = readSerial;
  memo.readGen = readGen;
  if (readGen) memo.pages = tcp->pageList;
  memo.result = t;
  std::memcpy(memo.what, what, sizeof what);
  return memo.result;
}
// Development: HP2_DRAW_LOG=1 writes each distinct blended, textured state the GPU renderer draws (texture format and
// size, alpha registers, the texture's alpha range, the primitive's screen size and colour) to .cache/native/draw_log.txt.
u64 g_smokeCount = 0, g_sceneCount = 0;
double g_smokeAlpha = 0, g_smokeArea = 0;
int DrawLogMode() {
  static const int on = getenv("HP2_DRAW_LOG") ? atoi(getenv("HP2_DRAW_LOG")) : 0;  // 2: every draw into frame pages >= 384
  return on;
}
void LogGpuDraw(const char* kind, const gpu::State& st, const gpu::Texture& tex, float w, float h, const Vertex& c) {
  const int on = DrawLogMode();
  if (on == 4) {  // per refresh while HP2_PRIMLOG_AT runs: flat blended 8-bit quads (smoke, dust) summed, written by DoPresent
    if (g_primLog && (st.frame & 0x1FF) < 384) ++g_sceneCount;
    if (g_primLog && (st.prim & 0x5F) == 0x54 && ((st.tex0 >> 20) & 0x3F) == T8 && ((st.frame >> 16) & 0x3F) == 8) {  // (main view)
      ++g_smokeCount;
      g_smokeAlpha += c.a;
      g_smokeArea += static_cast<double>(w) * h;
    }
    return;
  }
  const u32 fbp = static_cast<u32>(st.frame & 0x1FF);
  // 3: every blended draw while HP2_PRIMLOG_AT's two refreshes run (no de-duplication)
  if (on == 3 ? (!g_primLog || !((st.prim >> 6) & 1) || !((st.prim >> 4) & 1) || ((st.tex0 >> 20) & 0x3F) != T8) : on == 2 ? fbp < 384 : (!on || !((st.prim >> 4) & 1) || !((st.prim >> 6) & 1))) return;
  static std::unordered_set<u64> seen;
  static int lines = 0;
  const u64 key = (st.tex0 & 0x3FFFFFFFFFFFC000ull) * 0x9E3779B97F4A7C15ull ^ st.alpha * 31 ^ st.test * 131 ^ (st.prim & 0x7FF) * 7919 ^
                  st.texa * 524287 ^ (st.tex1 & 0xFFFFFFFFull) ^ (static_cast<u64>(w > 24) << 60) ^ st.frame * 6151 ^ st.fba;  // (not the texture's address or K)
  if (lines >= (on == 3 ? 20000 : 3000) || (on != 3 && !seen.insert(key).second)) return;
  ++lines;
  u32 amin = 255, amax = 0;
  const std::size_t n = static_cast<std::size_t>(tex.w) * tex.h;
  for (std::size_t i = 0; tex.pix && i < n; i += 7) {
    const u32 a = tex.pix[i] >> 24;
    amin = std::min(amin, a);
    amax = std::max(amax, a);
  }
  static std::unordered_set<u64> dumped;  // mode 3: each texture once as draw_tex_<TEX0>.bmp (colour left, alpha x2 right)
  if (on == 3 && tex.pix && tex.w <= 512 && tex.h <= 512 && dumped.insert(st.tex0).second) {
    char path[96];
    snprintf(path, sizeof path, ".cache/native/draw_tex_%016llX.bmp", static_cast<unsigned long long>(st.tex0));
    if (FILE* b = fopen(path, "wb")) {
      const u32 W = tex.w * 2, H = tex.h, row = (W * 3 + 3) & ~3u, size = 54 + row * H;
      u8 hdr[54] = {'B', 'M'};
      const auto put = [&](int at, u32 v) { for (int k = 0; k < 4; ++k) hdr[at + k] = static_cast<u8>(v >> (8 * k)); };
      put(2, size); put(10, 54); put(14, 40); put(18, W); put(22, H); hdr[26] = 1; hdr[28] = 24; put(34, row * H);
      fwrite(hdr, 1, 54, b);
      std::vector<u8> line(row);
      for (u32 y = H; y-- > 0;) {
        for (u32 x = 0; x < W; ++x) {
          const u32 p = tex.pix[static_cast<std::size_t>(y) * tex.w + (x % tex.w)];
          const u8 a = static_cast<u8>(std::min<u32>((p >> 24) * 2, 255));
          line[x * 3 + 0] = x < tex.w ? static_cast<u8>(p >> 16) : a;  // (RGBA in memory: B, G, R in the file)
          line[x * 3 + 1] = x < tex.w ? static_cast<u8>(p >> 8) : a;
          line[x * 3 + 2] = x < tex.w ? static_cast<u8>(p) : a;
        }
        fwrite(line.data(), 1, row, b);
      }
      fclose(b);
    }
  }
  if (FILE* f = fopen(".cache/native/draw_log.txt", lines == 1 ? "w" : "a")) {
    fprintf(f, "%s prim %03llX tex %llu/%02llX tbw %llu %ux%u tcc %llu tfx %llu cpsm %02llX csm %llu target %d | alpha %llX test %llX texa %llX "
               "tex1 %llX clamp %llX | tex alpha %u..%u | size %.0fx%.0f rgba %.0f %.0f %.0f %.0f | tex0 %016llX frame %llX zbuf %llX fba %llu\n",
            kind, st.prim & 0x7FF, st.tex0 & 0x3FFF, (st.tex0 >> 20) & 0x3F, (st.tex0 >> 14) & 0x3F, tex.w, tex.h, (st.tex0 >> 34) & 1,
            (st.tex0 >> 35) & 3, (st.tex0 >> 51) & 0xF, (st.tex0 >> 55) & 1, tex.target ? 1 : 0, st.alpha, st.test, st.texa, st.tex1, st.clamp,
            amin, amax, w, h, c.r, c.g, c.b, c.a, static_cast<unsigned long long>(st.tex0), st.frame, st.zbuf, st.fba);
    fclose(f);
  }
}
gpu::Vertex GpuVertex(const Vertex& v, const Vertex& colour) {  // (flat shading: the colour of the primitive's last vertex)
  return {static_cast<float>(v.x) / 16.0f, static_cast<float>(v.y) / 16.0f, v.z, colour.r, colour.g, colour.b, colour.a, v.s, v.t, v.q,
          v.u / 16.0f, v.v / 16.0f};
}
// Development: HP2_TEX_PROBE="x,y;x,y;..." (frame pixels): while HP2_PRIMLOG_AT's refreshes run, every textured triangle the GPU
// renderer draws over one of the points is noted in primlog.txt ("probe" lines: the texture's pack hash, whether the pack has a
// replacement for it, its registers and the triangle's texture coordinates), and its texels are written once per hash as
// .cache/native/probe_<hash>-<w>x<h>.png (the pack's file format: alpha doubled). Which texture a picture's region shows.
void ProbeTextures(const gpu::State& st, const gpu::Texture& tex, const gpu::Vertex v[3]) {
  static const std::vector<std::pair<float, float>> probes = [] {
    std::vector<std::pair<float, float>> out;
    const char* e = getenv("HP2_TEX_PROBE");
    for (const char* p = e; p && *p;) {
      float x = 0, y = 0;
      if (sscanf_s(p, "%f,%f", &x, &y) == 2) out.emplace_back(x, y);
      p = strchr(p, ';');
      if (p) ++p;
    }
    return out;
  }();
  if (probes.empty() || !g_primLog || !tex.pix || tex.target || !((st.prim >> 4) & 1) || (st.frame & 0x1FF) >= 384) return;
  static std::FILE* const out = fopen(".cache/native/probe.txt", "w");
  for (std::size_t k = 0; k < probes.size() && out; ++k) {
    const float px = probes[k].first + 0.5f, py = probes[k].second + 0.5f;
    const auto side = [&](const gpu::Vertex& a, const gpu::Vertex& b) { return (b.x - a.x) * (py - a.y) - (b.y - a.y) * (px - a.x); };
    const float d0 = side(v[0], v[1]), d1 = side(v[1], v[2]), d2 = side(v[2], v[0]);
    if (!((d0 >= 0 && d1 >= 0 && d2 >= 0) || (d0 <= 0 && d1 <= 0 && d2 <= 0))) continue;
    const u64 hash = texpack::Hash(tex.pix.get(), tex.w, tex.h);
    // the texel at the point (nearest; STQ interpolated in screen space, UV for FST)
    const float sum = d0 + d1 + d2;
    const float w0 = sum != 0 ? d1 / sum : 1.f, w1 = sum != 0 ? d2 / sum : 0.f, w2 = sum != 0 ? d0 / sum : 0.f;
    float tu, tv;
    if ((st.prim >> 8) & 1) {
      tu = w0 * v[0].u + w1 * v[1].u + w2 * v[2].u;
      tv = w0 * v[0].v + w1 * v[1].v + w2 * v[2].v;
    } else {
      const float q = w0 * v[0].q + w1 * v[1].q + w2 * v[2].q;
      tu = q != 0 ? (w0 * v[0].s + w1 * v[1].s + w2 * v[2].s) / q * static_cast<float>(tex.w) : 0.f;
      tv = q != 0 ? (w0 * v[0].t + w1 * v[1].t + w2 * v[2].t) / q * static_cast<float>(tex.h) : 0.f;
    }
    const u32 texel = tex.pix[static_cast<std::size_t>(static_cast<u32>(static_cast<int>(std::floor(tv))) & (tex.h - 1)) * tex.w +
                              (static_cast<u32>(static_cast<int>(std::floor(tu))) & (tex.w - 1))];
    char at[96];
    snprintf(at, sizeof at, " at %.1f,%.1f texel %08X frame %llX fba %llu", tu, tv, texel, static_cast<unsigned long long>(st.frame), static_cast<unsigned long long>(st.fba));
    u32 amin = 255, amax = 0;
    for (std::size_t i = 0, n = static_cast<std::size_t>(tex.w) * tex.h; i < n; ++i) {
      amin = std::min(amin, tex.pix[i] >> 24);
      amax = std::max(amax, tex.pix[i] >> 24);
    }
    char line[640];
    snprintf(line, sizeof line,
             "probe %zu (%.0f,%.0f) refresh %llu fb %u tex0 %016llX hash %016llX %s %ux%u tex alpha %u..%u alpha %llX test %llX tex1 %llX clamp %llX texa %llX "
             "| uv %.1f,%.1f %.1f,%.1f %.1f,%.1f stq %.4f,%.4f,%.3f %.4f,%.4f,%.3f %.4f,%.4f,%.3f rgba %.0f,%.0f,%.0f,%.0f %.0f,%.0f,%.0f,%.0f %.0f,%.0f,%.0f,%.0f "
             "z %.5f xy %.1f,%.1f %.1f,%.1f %.1f,%.1f\n",
             k, probes[k].first, probes[k].second, static_cast<unsigned long long>(g_stats.frames), static_cast<u32>(st.frame & 0x1FF), static_cast<unsigned long long>(st.tex0),
             static_cast<unsigned long long>(hash), texpack::Has(hash) ? "HD" : "original", tex.w, tex.h, amin, amax,
             static_cast<unsigned long long>(st.alpha), static_cast<unsigned long long>(st.test), static_cast<unsigned long long>(st.tex1),
             static_cast<unsigned long long>(st.clamp), static_cast<unsigned long long>(st.texa), v[0].u, v[0].v, v[1].u, v[1].v, v[2].u,
             v[2].v, v[0].s, v[0].t, v[0].q, v[1].s, v[1].t, v[1].q, v[2].s, v[2].t, v[2].q, v[0].r, v[0].g, v[0].b, v[0].a, v[1].r, v[1].g,
             v[1].b, v[1].a, v[2].r, v[2].g, v[2].b, v[2].a, static_cast<double>(v[0].z) / 4294967296.0, v[0].x, v[0].y, v[1].x, v[1].y,
             v[2].x, v[2].y);
    if (const std::size_t n = strlen(line); n && line[n - 1] == '\n') line[n - 1] = '\0';
    fputs(line, out);
    fputs(at, out);
    fputs("\n", out);
    fflush(out);
    static std::unordered_set<u64> written;
    if (written.insert(hash).second) {
      std::vector<u32> bgra(static_cast<std::size_t>(tex.w) * tex.h);
      for (std::size_t i = 0; i < bgra.size(); ++i) {
        const u32 p = tex.pix[i];
        bgra[i] = (p & 0x0000FF00u) | ((p & 0xFF) << 16) | ((p >> 16) & 0xFF) | (static_cast<u32>(texpack::AlphaToFile(p >> 24)) << 24);
      }
      texpack::WritePng(std::filesystem::path(".cache/native").wstring() + L"\\probe_" + texpack::DumpName(hash, tex.w, tex.h), tex.w, tex.h, bgra);
    }
  }
}

// R6, N2: counts, per emitted triangle or sprite, two kinds of state the renderers do not draw as the GS does.
inline void CountRareState() {
  g_stats.foggedPrims += (g_prim >> 5) & 1;
  if ((g_prim >> 4) & 1) {
    const u64 tex0 = g_ctx[(g_prim >> 9) & 1].tex0;
    g_stats.highlight2Prims += ((tex0 >> 34) & 7) == 7;  // TCC = 1 (bit 34), TFX = 3 (bits 35-36)
  }
}

// HP2_PRIM_CHECK: the answer the triangle is drawn with against one worked out anew, past the memo (the same texels, palette and
// flags; texels compared by content when the buffers differ). Textured triangles only.
bool SameWords(const std::shared_ptr<const u32[]>& a, const std::shared_ptr<const u32[]>& b, std::size_t count) {
  return a == b || (a && b && std::memcmp(a.get(), b.get(), count * 4) == 0);
}
__declspec(noinline) void CheckTexture(const gpu::Texture& drawn) {
  if (!((g_prim >> 4) & 1)) return;
  static primfast::Check check;
  const gpu::Texture& full = GpuTexture(true);
  const bool same = drawn.w == full.w && drawn.h == full.h && drawn.target == full.target && drawn.noPack == full.noPack && drawn.slot == full.slot &&
                    SameWords(drawn.pix, full.pix, static_cast<std::size_t>(full.w) * full.h) && SameWords(drawn.palette, full.palette, 256);
  if (check.Count(same))
    gpu::NoteForLog("prim-check: texture " + std::to_string(check.checked) + " triangles compared, " + std::to_string(check.mismatches) + " mismatches");
}

void DrawTriangle(const Vertex& v0, const Vertex& v1_, const Vertex& v2_, bool flat) {
  CountRareState();
  static const bool skip = getenv("HP2_NOGS") != nullptr;  // development: measure the rest of the runtime without rasterising
  if (skip) return;
  if (gpu::Enabled()) {
    const gpu::Vertex v[3] = {GpuVertex(v0, flat ? v2_ : v0), GpuVertex(v1_, flat ? v2_ : v1_), GpuVertex(v2_, v2_)};
    const gpu::State st = GpuState();
    const gpu::Texture& answer = GpuTexture();
    std::optional<gpu::Texture> copy;  // HP2_PRIM_FAST=0: by value, as before; HP2_PRIM_CHECK: to compare after the triangle
    if (!primfast::g_on || primfast::Checking()) copy.emplace(answer);
    const gpu::Texture& tex = copy ? *copy : answer;
    if (primfast::Checking()) CheckTexture(*copy);
    if (!primfast::g_on || DrawLogMode() != 0)  // (the box of the three vertices is for the log alone)
      LogGpuDraw("tri", st, tex, static_cast<float>(std::max({v0.x, v1_.x, v2_.x}) - std::min({v0.x, v1_.x, v2_.x})) / 16.0f,
                 static_cast<float>(std::max({v0.y, v1_.y, v2_.y}) - std::min({v0.y, v1_.y, v2_.y})) / 16.0f, v2_);
    ProbeTextures(st, tex, v);
    gpu::Triangle(st, tex, v);
    return;
  }
  Job& j = NewJob();
  j.sprite = false;
  j.p = MakePipe(flat);
  const Pipe& p = j.p;
  Vertex a = v0, b = v1_, d = v2_;
  const i64 area = static_cast<i64>(b.x - a.x) * (d.y - a.y) - static_cast<i64>(b.y - a.y) * (d.x - a.x);
  if (area == 0) return;
  if (area < 0) std::swap(b, d);
  j.inv = 1.0 / static_cast<double>(area < 0 ? -area : area);
  const int minx = std::max((std::min({a.x, b.x, d.x}) >> 4), p.sx0), maxx = std::min((std::max({a.x, b.x, d.x}) + 15) >> 4, p.sx1);
  const int miny = std::max((std::min({a.y, b.y, d.y}) >> 4), p.sy0), maxy = std::min((std::max({a.y, b.y, d.y}) + 15) >> 4, p.sy1);
  if (minx > maxx || miny > maxy) {  // outside the scissor: logged with its unclipped bounds (pixels, offset removed)
    if (g_primLog)
      PrimLogLine("offtri", p, std::min({a.x, b.x, d.x}) >> 4, std::max({a.x, b.x, d.x}) >> 4, std::min({a.y, b.y, d.y}) >> 4,
                  std::max({a.y, b.y, d.y}) >> 4, 0);
    return;
  }
  auto bias = [](const Vertex& s, const Vertex& e) {  // top-left rule
    const i32 dx = e.x - s.x, dy = e.y - s.y;
    return (dy > 0 || (dy == 0 && dx < 0)) ? 0 : -1;
  };
  const i64 bias2 = bias(a, b), bias0 = bias(b, d), bias1 = bias(d, a);
  // edge functions: w2 (weight of d) on a->b, w0 (weight of a) on b->d, w1 (weight of b) on d->a; each steps linearly in x and y
  j.dx2 = -(static_cast<i64>(b.y - a.y)) * 16; j.dy2 = static_cast<i64>(b.x - a.x) * 16;
  j.dx0 = -(static_cast<i64>(d.y - b.y)) * 16; j.dy0 = static_cast<i64>(d.x - b.x) * 16;
  j.dx1 = -(static_cast<i64>(a.y - d.y)) * 16; j.dy1 = static_cast<i64>(a.x - d.x) * 16;
  const i64 X0 = minx * 16 + 8, Y0 = miny * 16 + 8;
  j.r2 = static_cast<i64>(b.x - a.x) * (Y0 - a.y) - static_cast<i64>(b.y - a.y) * (X0 - a.x) + bias2;
  j.r0 = static_cast<i64>(d.x - b.x) * (Y0 - b.y) - static_cast<i64>(d.y - b.y) * (X0 - b.x) + bias0;
  j.r1 = static_cast<i64>(a.x - d.x) * (Y0 - d.y) - static_cast<i64>(a.y - d.y) * (X0 - d.x) + bias1;
  j.a = a; j.b = b; j.d = d;
  j.minx = minx; j.maxx = maxx; j.miny = miny; j.maxy = maxy;
  Submit(j, "tri");
}

// An axis-aligned sprite: corners (a = upper left, b = lower right) with the texture coordinates of each, flat colour.
void DrawSprite(const Vertex& a, const Vertex& b) {
  CountRareState();
  static const bool skip = getenv("HP2_NOGS") != nullptr;
  if (skip) return;
  {  // The race's depth fog: the frame buffer read as T8H (its alpha, filled with depth bits through 16-bit views of the
     // Z buffer, indexes a fog palette) blended over the scene. Until those depth-to-alpha copies are exact the index
     // comes out wrong and the fog colour covers the whole scene: the pass is skipped (HP2_KEEP_DEPTH_FOG=1 keeps it).
    static const bool keepFog = getenv("HP2_KEEP_DEPTH_FOG") != nullptr;
    const Ctx& c = g_ctx[(g_prim >> 9) & 1];
    if (!keepFog && ((g_prim >> 4) & 1) && ((g_prim >> 6) & 1) && ((c.tex0 >> 20) & 0x3F) == T8H) {
      static bool noted = false;
      if (!noted) { noted = true; ++g_stats.skippedDepthFog; }
      ++g_stats.depthFogSprites;
      const u64 kind = (((c.tex0 >> 37) & 0x3FFF) << 32) | (c.alpha & 0xFF000000FFull);
      u32 k = 0;
      while (k < g_stats.depthFogKindCount && g_stats.depthFogKinds[k] != kind) ++k;
      if (k == g_stats.depthFogKindCount && k < 8) g_stats.depthFogKinds[g_stats.depthFogKindCount++] = kind;
      return;
    }
    // ... and its preparation: 8-pixel strips that read the depth buffer as a texture and copy depth bits into the frame
    // buffer's alpha (alpha test NEVER, fail mode FB_ONLY). Only the fog reads that alpha; drawing it forced a wait for the
    // whole scene and a 512x1024 texture decode in every frame (the deepest dips: dust in front of the camera).
    const u32 tpsm = static_cast<u32>((c.tex0 >> 20) & 0x3F);
    if (!keepFog && ((g_prim >> 4) & 1) && (tpsm == Z32 || tpsm == Z24 || tpsm == Z16 || tpsm == Z16S) && (c.test & 1) &&
        ((c.test >> 1) & 7) == 0 && ((c.test >> 12) & 3) == 1)
      return;
  }
  if (gpu::Enabled()) {
    const gpu::State st = GpuState();
    if (gpu::CopyChannel(st, GpuVertex(a, b), GpuVertex(b, b), ReadBufferRows)) return;
    const gpu::Texture tex = GpuTexture();
    LogGpuDraw("sprite", st, tex, static_cast<float>(b.x - a.x) / 16.0f, static_cast<float>(b.y - a.y) / 16.0f, b);
    gpu::Sprite(st, tex, GpuVertex(a, b), GpuVertex(b, b));
    return;
  }
  // A copy of a buffer still being drawn (the game copies each finished frame between its buffers): normally a wait for
  // the whole frame and a decode of the full texture. When texel row v maps to screen row v exactly, the worker drawing a
  // row also drew that row of the source, earlier in its own queue: it reads the texels straight from GS memory instead.
  bool direct = false;
  if (Queued() && ((g_prim >> 4) & 1)) {
    const Ctx& c = g_ctx[(g_prim >> 9) & 1];
    if (((c.tex0 >> 20) & 0x3F) == CT32) {
      const float th = static_cast<float>(1u << ((c.tex0 >> 30) & 15));
      const float sv0 = ((g_prim >> 8) & 1) ? a.v / 16.0f : (a.q != 0 ? a.t / a.q * th : 0);
      const float sv1 = ((g_prim >> 8) & 1) ? b.v / 16.0f : (b.q != 0 ? b.t / b.q * th : 0);
      const float top = static_cast<float>(a.y) / 16.0f, bottom = static_cast<float>(b.y) / 16.0f;
      // (texel row = screen row + 0.5: row py reads its own row only; bilinear gives the next row a weight of 0)
      if (a.y < b.y && std::fabs(sv0 - top - 0.5f) < 0.01f && std::fabs(sv1 - bottom - 0.5f) < 0.01f) {
        const Surf ts = MakeSurf(CT32, static_cast<u32>(c.tex0 & 0x3FFF), static_cast<u32>((c.tex0 >> 14) & 63));
        static PageList pages;
        TexturePages(ts, 1u << ((c.tex0 >> 26) & 15), 1u << ((c.tex0 >> 30) & 15), pages);
        u64 end = 0;
        for (u16 page : pages) end = std::max(end, g_pageJob[page]);
        direct = end && !Bands().Drawn(end);
      }
    }
  }
  Job& j = NewJob();
  j.sprite = true;
  j.p = direct ? BuildPipe(true, true) : MakePipe(true);
  if (direct) {
    g_pipeValid = false;  // (the cached pipe is the decoded kind)
    ++g_stats.directTextures;
  }
  const Pipe& p = j.p;
  const i32 x0 = std::min(a.x, b.x), x1 = std::max(a.x, b.x), y0 = std::min(a.y, b.y), y1 = std::max(a.y, b.y);
  if (x1 == x0 || y1 == y0) return;
  j.minx = std::max((x0 + 15) >> 4, p.sx0); j.maxx = std::min(((x1 + 15) >> 4) - 1, p.sx1);  // pixel centres inside [x0, x1)
  j.miny = std::max((y0 + 15) >> 4, p.sy0); j.maxy = std::min(((y1 + 15) >> 4) - 1, p.sy1);
  if (j.minx > j.maxx || j.miny > j.maxy) return;
  j.col = {static_cast<int>(b.r), static_cast<int>(b.g), static_cast<int>(b.b), static_cast<int>(b.a)};
  j.z = b.z;
  const float tw = static_cast<float>(p.tw), th = static_cast<float>(p.th);
  if (p.fst) { j.su0 = a.u / 16.0f; j.su1 = b.u / 16.0f; j.sv0 = a.v / 16.0f; j.sv1 = b.v / 16.0f; }
  else {
    j.su0 = a.q != 0 ? a.s / a.q * tw : 0; j.su1 = b.q != 0 ? b.s / b.q * tw : 0;
    j.sv0 = a.q != 0 ? a.t / a.q * th : 0; j.sv1 = b.q != 0 ? b.t / b.q * th : 0;
  }
  j.fw = static_cast<float>(x1 - x0); j.fh = static_cast<float>(y1 - y0);
  j.x0 = x0; j.y0 = y0;
  Submit(j, "sprite");
}

Vertex MakeVertex(u64 xyz, bool hasF) {
  Vertex v = {};
  const Ctx& c = g_ctx[(g_prim >> 9) & 1];
  const i32 ofx = static_cast<i32>(c.xyoffset & 0xFFFF), ofy = static_cast<i32>((c.xyoffset >> 32) & 0xFFFF);
  v.x = static_cast<i32>(xyz & 0xFFFF) - ofx;
  v.y = static_cast<i32>((xyz >> 16) & 0xFFFF) - ofy;
  v.z = hasF ? static_cast<u32>((xyz >> 32) & 0xFFFFFF) << 8 : static_cast<u32>(xyz >> 32);
  v.r = static_cast<float>(g_rgbaq & 255);
  v.g = static_cast<float>((g_rgbaq >> 8) & 255);
  v.b = static_cast<float>((g_rgbaq >> 16) & 255);
  v.a = static_cast<float>((g_rgbaq >> 24) & 255);
  float s, t;
  const u32 sb = static_cast<u32>(g_st), tb = static_cast<u32>(g_st >> 32);
  memcpy(&s, &sb, 4);
  memcpy(&t, &tb, 4);
  v.s = s; v.t = t; v.q = g_q;
  v.u = static_cast<float>(g_uv & 0x3FFF);
  v.v = static_cast<float>((g_uv >> 16) & 0x3FFF);
  return v;
}

// draw=false (XYZ3/XYZF3): the vertex is queued but no primitive is emitted (the vertex-kick is only XYZ2/XYZF2).
void Kick(bool hasF, u64 xyz, bool draw) {
  std::optional<Ticks> timer;
  if (!g_timedPacket) timer.emplace(g_stats.drawTicks);
  const u32 type = static_cast<u32>(g_prim & 7);
  const bool flat = ((g_prim >> 3) & 1) == 0;
  Vertex v = MakeVertex(xyz, hasF);
  if (g_primLog && !draw && g_primLogText.size() < 2000000) {  // diagnostic: no-draw vertices (VU1 clipping marks them with ADC)
    char line[96];
    snprintf(line, sizeof line, "adc prim %u fb %u %d,%d z %08X\n", type, static_cast<u32>(g_ctx[(g_prim >> 9) & 1].frame & 0x1FF),
             v.x >> 4, v.y >> 4, v.z);
    g_primLogText += line;
  }
  switch (type) {
    case 0: {  // point: the one pixel it falls in, as a 1x1 sprite (its colour, depth and texel)
      ++g_stats.points;
      if (!draw) break;  // (XYZ3: no drawing kick)
      Vertex b = v;
      b.x += 16;
      b.y += 16;
      DrawSprite(v, b);
      break;
    }
    case 1: case 2: ++g_stats.lines; if (gpu::Enabled()) gpu::Note("lines"); break;  // lines are not drawn yet
    case 3:  // triangle list
      g_queue[g_queued++] = v;
      if (g_queued == 3 && !draw) g_queued = 0;  // (no-kick vertex completing a triangle: dropped)
      if (g_queued == 3) { DrawTriangle(g_queue[0], g_queue[1], g_queue[2], flat); ++g_stats.triangles; g_queued = 0; }
      break;
    case 4:  // strip
      if (g_queued < 3) g_queue[g_queued++] = v;
      else { g_queue[0] = g_queue[1]; g_queue[1] = g_queue[2]; g_queue[2] = v; }
      if (g_queued == 3 && draw) { DrawTriangle(g_queue[0], g_queue[1], g_queue[2], flat); ++g_stats.triangles; }
      break;
    case 5:  // fan
      if (g_queued < 3) g_queue[g_queued++] = v;
      else { g_queue[1] = g_queue[2]; g_queue[2] = v; }
      if (g_queued == 3 && draw) { DrawTriangle(g_queue[0], g_queue[1], g_queue[2], flat); ++g_stats.triangles; }
      break;
    case 6: {  // sprite: two corners, flat colour of the second vertex
      g_queue[g_queued++] = v;
      if (g_queued == 2 && draw) {
        DrawSprite(g_queue[0], g_queue[1]);
        ++g_stats.sprites;
        g_queued = 0;
      }
      break;
    }
    default: ++g_stats.unsupported; break;
  }
}

// ---- image transfer ------------------------------------------------------------------------------
Surf g_xferSurf = {};
int g_uploadSlowOverride = -1;  // tests: 1 per-pixel upload, 0 block upload, -1 HP2_UPLOAD_SLOW decides

void BumpTransferPages() {  // page versions of the transfer rectangle (texture cache), once per chunk of image data
  if (!g_xfer.written && !g_xfer.overTarget) return;
  if (g_xfer.written)
    BumpRect(g_xferSurf, static_cast<int>(g_xfer.x0), static_cast<int>(g_xfer.x0 + g_xfer.w) - 1, static_cast<int>(g_xfer.y0),
             static_cast<int>(g_xfer.y0 + g_xfer.h) - 1);
  g_xfer.written = g_xfer.overTarget = false;
  // GPU renderer: a finished upload into a frame buffer the GPU holds goes into its target too (CT32/CT24); any other upload
  // over pages a target covers makes GS memory the truth there again (the target is dropped)
  if (gpu::Enabled() && !(!g_xfer.active && (g_xfer.psm == CT32 || g_xfer.psm == CT24) && gpu::HoldsBuffer(g_xfer.bp, g_xfer.bw))) {
    std::vector<u16> pages;
    ForPages(g_xferSurf, static_cast<int>(g_xfer.x0), static_cast<int>(g_xfer.x0 + g_xfer.w) - 1, static_cast<int>(g_xfer.y0),
             static_cast<int>(g_xfer.y0 + g_xfer.h) - 1, [&](u32 page) { pages.push_back(static_cast<u16>(page)); });
    const unsigned dropped = gpu::MemoryWritten(pages);
    if (gpu::BustedOn()) {  // log-only (HP2_BUSTED_LOG), capped; the line prefix already carries clk
      static int logged = 0;
      if (logged < 300) {
        ++logged;
        gpu::BustedLine(5, "upload-drop: bp=%u bw=%u psm=%u rect=%ux%u+%u+%u pages=%zu first=%u src=%s dropped=%u", g_xfer.bp, g_xfer.bw,
                        g_xfer.psm, g_xfer.w, g_xfer.h, g_xfer.x0, g_xfer.y0, pages.size(), pages.empty() ? 0u : static_cast<u32>(pages[0]),
                        g_xfer.active ? "xfer-partial" : "xfer-complete", dropped);
      }
    }
  }
  if (!g_xfer.active && (g_xfer.psm == CT32 || g_xfer.psm == CT24) && gpu::Enabled() && gpu::HoldsBuffer(g_xfer.bp, g_xfer.bw)) {
    std::vector<u32> rgba(static_cast<std::size_t>(g_xfer.w) * g_xfer.h);
    for (u32 y = 0; y < g_xfer.h; ++y)
      for (u32 x = 0; x < g_xfer.w; ++x) rgba[static_cast<std::size_t>(y) * g_xfer.w + x] = SurfReadRaw(g_xferSurf, g_xfer.x0 + x, g_xfer.y0 + y);
    gpu::Uploaded(g_xfer.bp, g_xfer.bw, static_cast<int>(g_xfer.x0), static_cast<int>(g_xfer.y0), static_cast<int>(g_xfer.w),
                  static_cast<int>(g_xfer.h), rgba);
  }
}

void BeginTransfer() {
  BumpTransferPages();  // (an unfinished previous transfer)
  g_xfer.active = true;
  g_xfer.bp = static_cast<u32>((g_bitbltbuf >> 32) & 0x3FFF);
  g_xfer.bw = static_cast<u32>((g_bitbltbuf >> 48) & 63);
  g_xfer.psm = static_cast<u32>((g_bitbltbuf >> 56) & 0x3F);
  g_xfer.x0 = static_cast<u32>((g_trxpos >> 32) & 0x7FF);
  g_xfer.y0 = static_cast<u32>((g_trxpos >> 48) & 0x7FF);
  g_xfer.w = static_cast<u32>(g_trxreg & 0xFFF);
  g_xfer.h = static_cast<u32>((g_trxreg >> 32) & 0xFFF);
  g_xfer.pos = 0;
  g_xfer.x = g_xfer.x0;
  g_xfer.y = g_xfer.y0;
  g_xfer.written = g_xfer.checked = g_xfer.overTarget = false;
  const u32 psm = g_xfer.psm;
  const bool high = psm == T8H || psm == T4HL || psm == T4HH;
  g_xfer.shift = psm == T8H || psm == T4HL ? 24 : psm == T4HH ? 28 : 0;
  g_xfer.mask = psm == T8H ? 0xFF000000u : psm == T4HL ? 0x0F000000u : psm == T4HH ? 0xF0000000u : psm == CT24 || psm == Z24 ? 0x00FFFFFFu : ~0u;
  g_xferSurf = MakeSurf(high ? CT32 : psm, g_xfer.bp, g_xfer.bw);
  if (g_xfer.w == 0 || g_xfer.h == 0) g_xfer.active = false;
  else SyncRect(g_xferSurf, static_cast<int>(g_xfer.x0), static_cast<int>(g_xfer.x0 + g_xfer.w) - 1, static_cast<int>(g_xfer.y0),
                static_cast<int>(g_xfer.y0 + g_xfer.h) - 1, kWaitUpload);  // pages still being drawn by queued primitives
  ++g_stats.transfers;
}

inline void PutPixelStream(u32 value) {  // one pixel (already extracted) of the running transfer
  const Surf& s = g_xferSurf;
  const u32 x = g_xfer.x, y = g_xfer.y;
  if (++g_xfer.x == g_xfer.x0 + g_xfer.w) {
    g_xfer.x = g_xfer.x0;
    if (++g_xfer.y == g_xfer.y0 + g_xfer.h) g_xfer.active = false;
  }
  // `written` only when a value changes: games upload the same textures every frame, and unchanged pages keep their
  // version (their decoded copies stay valid)
  const u32 page = SurfPage(s, x, y), off = SurfOffset(s, x, y);
  switch (s.kind) {
    case Kind::C32: case Kind::Z32: {
      u8* p = &g_mem[(page + off) & (kRamSize - 4)];
      u32 old;
      memcpy(&old, p, 4);
      const u32 now = (old & ~g_xfer.mask) | ((value << g_xfer.shift) & g_xfer.mask);
      if (now != old) { memcpy(p, &now, 4); g_xfer.written = true; }
      break;
    }
    case Kind::C16: case Kind::C16S: case Kind::Z16: case Kind::Z16S: {
      u8* p = &g_mem[(page + off) & (kRamSize - 2)];
      u16 old;
      memcpy(&old, p, 2);
      const u16 v = static_cast<u16>(value);
      if (v != old) { memcpy(p, &v, 2); g_xfer.written = true; }
      break;
    }
    case Kind::I8: {
      u8& b = g_mem[(page + off) & (kRamSize - 1)];
      if (b != static_cast<u8>(value)) { b = static_cast<u8>(value); g_xfer.written = true; }
      break;
    }
    case Kind::I4: {  // table offsets in nibbles
      const u32 a = (page * 2 + off) & (kRamSize * 2 - 1);
      u8& b = g_mem[a >> 1];
      const u8 now = (a & 1) ? static_cast<u8>((b & 0x0F) | ((value & 15) << 4)) : static_cast<u8>((b & 0xF0) | (value & 15));
      if (now != b) { b = now; g_xfer.written = true; }
      break;
    }
  }
}

// Block upload (P4): a GS block is 256 bytes (8x8 pixels of 32 bits, 16x8 of 16, 16x16 of 8, 32x16 of 4). When a transfer
// is block aligned (starts on a block, whole blocks wide) and the data holds a whole block row (block height rows), each block
// is put together in a small buffer through the per-block offset table (pixel position -> offset in the block) and compared
// with and written over memory as one piece, instead of a read-compare-write per pixel. Anything else (a ragged edge, the
// high-bit formats with their masks, 24-bit, a rectangle wider than its buffer, a block that would wrap the 4 MiB) takes the
// per-pixel run below, so the memory is the same as HP2_UPLOAD_SLOW=1 makes.
constexpr u32 BlockW(Kind k) { return k == Kind::C32 || k == Kind::Z32 ? 8 : k == Kind::I8 ? 16 : k == Kind::I4 ? 32 : 16; }
constexpr u32 BlockH(Kind k) { return k == Kind::I8 || k == Kind::I4 ? 16 : 8; }
std::vector<u32> g_blockInner[8];  // [kind][row * BlockW + column] = offset inside its block (bytes; nibbles for 4-bit)
const u32* BlockInner(Kind k) {
  static std::once_flag once;
  std::call_once(once, [] {
    for (int i = 0; i < 8; ++i) {
      const Kind kind = static_cast<Kind>(i);
      BuildOffsets(kind);
      const std::vector<u32>& tab = g_pageOffset[i];
      const PageGeometry pg = PageOf(kind);
      std::vector<u32>& inner = g_blockInner[i];
      inner.resize(static_cast<std::size_t>(BlockW(kind)) * BlockH(kind));
      for (u32 r = 0; r < BlockH(kind); ++r)
        for (u32 c = 0; c < BlockW(kind); ++c) inner[r * BlockW(kind) + c] = tab[r * pg.w + c] - tab[0];
    }
  });
  return g_blockInner[static_cast<int>(k)].data();
}

template <Kind K, class Get>
bool PutBlockRows(const Get& get, std::size_t count, std::size_t& done) {
  constexpr u32 bw = BlockW(K), bh = BlockH(K);
  const Surf& s = g_xferSurf;
  const u32 x = g_xfer.x, y = g_xfer.y, w = g_xfer.w;
  if (g_xfer.mask != ~0u || g_xfer.shift != 0) return false;
  if (x != g_xfer.x0 || (x & (bw - 1)) || (y & (bh - 1)) || (w & (bw - 1)) || y + bh > g_xfer.y0 + g_xfer.h) return false;
  if (count - done < static_cast<std::size_t>(bh) * w) return false;
  if (x + w > s.perRow * s.pw) return false;  // (wider than the buffer: its rows would overlap)
  const u32 blocks = w / bw;
  const u32 rowBase = s.base + (y >> s.phShift) * s.perRow * 8192u;
  const u32* rowTab = s.table + ((y & (s.ph - 1)) << s.pwShift);
  u32 at[1024 / bw * 4];  // memory address of each block (a transfer is at most 2047 pixels wide, buffers 1024)
  if (blocks > sizeof at / sizeof at[0]) return false;
  for (u32 b = 0; b < blocks; ++b) {
    const u32 xx = x + b * bw;
    const u32 page = (rowBase + (xx >> s.pwShift) * 8192u) & (kRamSize - 1);
    const u32 start = rowTab[xx & (s.pw - 1)];
    const u32 a = K == Kind::I4 ? page + start / 2 : page + start;
    if (a + 256 > kRamSize) return false;
    at[b] = a;
  }
  const u32* inner = BlockInner(K);
  bool written = false;
  alignas(16) u8 blk[256];
  for (u32 b = 0; b < blocks; ++b) {
    if constexpr (K == Kind::I4) std::memset(blk, 0, sizeof blk);
    const std::size_t from = done + static_cast<std::size_t>(b) * bw;
    for (u32 r = 0; r < bh; ++r)
      for (u32 c = 0; c < bw; ++c) {
        const u32 value = get(from + static_cast<std::size_t>(r) * w + c);
        const u32 off = inner[r * bw + c];
        if constexpr (K == Kind::C32 || K == Kind::Z32) std::memcpy(blk + off, &value, 4);
        else if constexpr (K == Kind::I8) blk[off] = static_cast<u8>(value);
        else if constexpr (K == Kind::I4) blk[off >> 1] = static_cast<u8>(blk[off >> 1] | ((value & 15) << ((off & 1) * 4)));
        else { const u16 v = static_cast<u16>(value); std::memcpy(blk + off, &v, 2); }
      }
    u8* dst = &g_mem[at[b]];
    if (std::memcmp(dst, blk, 256) != 0) { std::memcpy(dst, blk, 256); written = true; }
  }
  if (written) g_xfer.written = true;
  perf::Add(perf::g.blockRows, 1);
  done += static_cast<std::size_t>(bh) * w;
  g_xfer.y = y + bh;
  if (g_xfer.y == g_xfer.y0 + g_xfer.h) g_xfer.active = false;
  return true;
}

// Run-based upload: per row segment the page row base and the offset-table row are worked out once; Kind and the source
// reader are compile-time. Same memory results as PutPixelStream (HP2_UPLOAD_SLOW=1 keeps the per-pixel path).
template <Kind K, class Get>
void PutRun(const Get& get, std::size_t count) {
  const Surf& s = g_xferSurf;
  const u32 mask = g_xfer.mask, shift = g_xfer.shift;
  std::size_t done = 0;
  while (done < count && g_xfer.active) {
    if (PutBlockRows<K>(get, count, done)) continue;
    const u32 x = g_xfer.x, y = g_xfer.y;
    const u32 rowLeft = g_xfer.x0 + g_xfer.w - x;
    const u32 seg = static_cast<u32>(std::min<std::size_t>(rowLeft, count - done));
    const u32 rowBase = s.base + (y >> s.phShift) * s.perRow * 8192u;
    const u32* rowTab = s.table + ((y & (s.ph - 1)) << s.pwShift);
    const u32 pwShift = s.pwShift, pwMask = s.pw - 1;
    bool written = false;
    for (u32 j = 0; j < seg; ++j) {
      const u32 xx = x + j;
      const u32 page = (rowBase + (xx >> pwShift) * 8192u) & (kRamSize - 1);
      const u32 off = rowTab[xx & pwMask];
      const u32 value = get(done + j);
      if constexpr (K == Kind::C32 || K == Kind::Z32) {
        u8* p = &g_mem[(page + off) & (kRamSize - 4)];
        u32 old;
        memcpy(&old, p, 4);
        const u32 now = (old & ~mask) | ((value << shift) & mask);
        if (now != old) { memcpy(p, &now, 4); written = true; }
      } else if constexpr (K == Kind::C16 || K == Kind::C16S || K == Kind::Z16 || K == Kind::Z16S) {
        u8* p = &g_mem[(page + off) & (kRamSize - 2)];
        u16 old;
        memcpy(&old, p, 2);
        const u16 v = static_cast<u16>(value);
        if (v != old) { memcpy(p, &v, 2); written = true; }
      } else if constexpr (K == Kind::I8) {
        u8& b = g_mem[(page + off) & (kRamSize - 1)];
        if (b != static_cast<u8>(value)) { b = static_cast<u8>(value); written = true; }
      } else {
        const u32 a = (page * 2 + off) & (kRamSize * 2 - 1);
        u8& b = g_mem[a >> 1];
        const u8 now = (a & 1) ? static_cast<u8>((b & 0x0F) | ((value & 15) << 4)) : static_cast<u8>((b & 0xF0) | (value & 15));
        if (now != b) { b = now; written = true; }
      }
    }
    if (written) g_xfer.written = true;
    done += seg;
    g_xfer.x = x + seg;
    if (g_xfer.x == g_xfer.x0 + g_xfer.w) {
      g_xfer.x = g_xfer.x0;
      if (++g_xfer.y == g_xfer.y0 + g_xfer.h) g_xfer.active = false;
    }
  }
}

template <class Get>
void PutRunKind(const Get& get, std::size_t count) {
  switch (g_xferSurf.kind) {
    case Kind::C32: PutRun<Kind::C32>(get, count); break;
    case Kind::Z32: PutRun<Kind::Z32>(get, count); break;
    case Kind::C16: PutRun<Kind::C16>(get, count); break;
    case Kind::C16S: PutRun<Kind::C16S>(get, count); break;
    case Kind::Z16: PutRun<Kind::Z16>(get, count); break;
    case Kind::Z16S: PutRun<Kind::Z16S>(get, count); break;
    case Kind::I8: PutRun<Kind::I8>(get, count); break;
    default: PutRun<Kind::I4>(get, count); break;
  }
}

}  // namespace

void DoReset() {
  DrawBarrier();
  g_pipeValid = false;
  g_dimx = g_dthe = 0;
  ForgetClutMemos();  // (memory is cleared without page versions changing)
  g_mem.assign(kRamSize, 0);
  g_frame.clear();
}

void DoStQ(std::uint32_t s, std::uint32_t t, std::uint32_t q) {
  g_st = s | (static_cast<u64>(t) << 32);
  memcpy(&g_q, &q, 4);
}

void DoImageData(const std::uint8_t* data, std::size_t bytes) {
  if (!g_xfer.active) return;
  const u32 bits = BitsOf(g_xfer.psm == T8H ? T8 : g_xfer.psm == T4HL || g_xfer.psm == T4HH ? T4 : g_xfer.psm);
  if (bits == 24 && bytes > 16) {  // 24-bit pixels never continued across quadwords here (the runtime used to hand over one quadword at a time): same now
    for (std::size_t off = 0; off < bytes && g_xfer.active; off += 16) DoImageData(data + off, std::min<std::size_t>(16, bytes - off));
    return;
  }
  Ticks timer(g_stats.transferTicks);
  if (g_mem.empty()) DoReset();
  g_stats.transferBytes += bytes;
  if (!g_xfer.checked) {
    // A game clears a buffer and uploads a picture over it every refresh. The clear is in the GPU's target only, so memory still holds
    // the picture of the refresh before and nothing changes there; the target must go all the same, or its read-back is stored over
    // the picture (the title screen flickered between the logo and stripes).
    g_xfer.checked = true;
    if (gpu::Enabled()) {
      static std::vector<u16> pages;
      pages.clear();
      ForPages(g_xferSurf, static_cast<int>(g_xfer.x0), static_cast<int>(g_xfer.x0 + g_xfer.w) - 1, static_cast<int>(g_xfer.y0),
               static_cast<int>(g_xfer.y0 + g_xfer.h) - 1, [](u32 page) { pages.push_back(static_cast<u16>(page)); });
      g_xfer.overTarget = gpu::CoversPages(pages);
    }
  }
  static const bool envSlow = [] { const char* e = getenv("HP2_UPLOAD_SLOW"); return e && *e == '1'; }();
  const bool slow = g_uploadSlowOverride >= 0 ? g_uploadSlowOverride != 0 : envSlow;
  if (!slow) {
    if (bits == 32) PutRunKind([data](std::size_t i) { u32 v; memcpy(&v, data + i * 4, 4); return v; }, bytes / 4);
    else if (bits == 24) PutRunKind([data](std::size_t i) { const std::uint8_t* d = data + i * 3; return d[0] | (static_cast<u32>(d[1]) << 8) | (static_cast<u32>(d[2]) << 16); }, bytes / 3);
    else if (bits == 16) PutRunKind([data](std::size_t i) { u16 v; memcpy(&v, data + i * 2, 2); return static_cast<u32>(v); }, bytes / 2);
    else if (bits == 8) PutRunKind([data](std::size_t i) { return static_cast<u32>(data[i]); }, bytes);
    else PutRunKind([data](std::size_t i) { return static_cast<u32>((data[i >> 1] >> ((i & 1) * 4)) & 15); }, bytes * 2);
  } else
  if (bits == 32) {
    for (std::size_t i = 0; i + 4 <= bytes && g_xfer.active; i += 4) { u32 v; memcpy(&v, data + i, 4); PutPixelStream(v); }
  } else if (bits == 24) {
    // 3 bytes per pixel, packed
    for (std::size_t i = 0; i + 3 <= bytes && g_xfer.active; i += 3) PutPixelStream(data[i] | (static_cast<u32>(data[i + 1]) << 8) | (static_cast<u32>(data[i + 2]) << 16));
  } else if (bits == 16) {
    for (std::size_t i = 0; i + 2 <= bytes && g_xfer.active; i += 2) { u16 v; memcpy(&v, data + i, 2); PutPixelStream(v); }
  } else if (bits == 8) {
    for (std::size_t i = 0; i < bytes && g_xfer.active; ++i) PutPixelStream(data[i]);
  } else {
    for (std::size_t i = 0; i < bytes && g_xfer.active; ++i) { PutPixelStream(data[i] & 15); if (g_xfer.active) PutPixelStream(data[i] >> 4); }
  }
  if (!g_xfer.active) BumpTransferPages();  // complete (else FlushTransferPages does it when texels are next read)
}

void DoRegWrite(std::uint32_t reg, std::uint64_t v) {
  if (g_mem.empty()) DoReset();
  // drawing state changes: the next primitive builds its pipe again (vertex data, FOG, image transfers and the event
  // registers leave it; transfers change textures through the page versions, which MakePipe checks)
  if (!(reg >= 0x01 && reg <= 0x05) && reg != 0x0A && reg != 0x0C && reg != 0x0D && !(reg >= 0x50 && reg <= 0x54) && reg < 0x60) g_pipeValid = false;
  switch (reg) {
    case 0x00: g_prim = v & 0x7FF; g_queued = 0; break;
    case 0x01: {  // RGBAQ: the colour and Q (bits 32..63, float). The game's smoke/dust particles give their Q this way (A+D) with
      g_rgbaq = v;  // their atlas S/T in 0..1: a Q left from earlier geometry (15..46) squeezed each puff to a few texels of a flat,
                    // hard-edged quad
      // A Q of 0 counts as 1 (as PCSX2 does): the race HUD's S/T sprites lost every glyph without it (Q = 0 samples texel 0).
      static const bool staleQ = getenv("HP2_STALE_Q") != nullptr;  // development: the old behaviour (Q only from PACKED ST), for A/B
      const u32 q = static_cast<u32>(v >> 32);
      const float one = 1.0f;
      if (!staleQ) {
        const u32 e = (q >> 23) & 0xFF;
        if (e == 0 || e == 0xFF) g_q = one;  // (zero and denormals; NaN and infinity: nothing a texture coordinate can use)
        else memcpy(&g_q, &q, 4);
      }
      break;
    }
    case 0x02: g_st = v; break;
    case 0x03: g_uv = v; break;
    case 0x04: Kick(true, v, true); break;
    case 0x0C: Kick(true, v, false); break;
    case 0x05: Kick(false, v, true); break;
    case 0x0D: Kick(false, v, false); break;
    case 0x06: g_ctx[0].tex0 = v; ApplyCld(v); break;
    case 0x07: g_ctx[1].tex0 = v; ApplyCld(v); break;
    case 0x16: case 0x17: {  // TEX2: only PSM, CBP, CPSM, CSM, CSA and CLD of TEX0 change
      Ctx& c = g_ctx[reg - 0x16];
      const u64 mask = (0x3Full << 20) | (0x7FFFFFull << 37);  // bits 20-25 and 37-63
      c.tex0 = (c.tex0 & ~mask) | (v & mask);
      ApplyCld(c.tex0);
      break;
    }
    case 0x1C: g_texclut = v; break;
    case 0x08: g_ctx[0].clamp = v; break;
    case 0x09: g_ctx[1].clamp = v; break;
    case 0x14: g_ctx[0].tex1 = v; break;
    case 0x15: g_ctx[1].tex1 = v; break;
    case 0x18: g_ctx[0].xyoffset = v; break;
    case 0x19: g_ctx[1].xyoffset = v; break;
    case 0x3B: g_texa = v; break;
    case 0x3D: g_fogcol = v; break;
    case 0x40: g_ctx[0].scissor = v; break;
    case 0x41: g_ctx[1].scissor = v; break;
    case 0x42: g_ctx[0].alpha = v; break;
    case 0x43: g_ctx[1].alpha = v; break;
    case 0x44: g_dimx = v; break;
    case 0x45: g_dthe = v; break;
    case 0x46: g_colclamp = v; break;
    case 0x47: g_ctx[0].test = v; break;
    case 0x48: g_ctx[1].test = v; break;
    case 0x49: g_pabe = v; break;
    case 0x4A: g_fba[0] = v; break;
    case 0x4B: g_fba[1] = v; break;
    case 0x4C: g_ctx[0].frame = v; break;
    case 0x4D: g_ctx[1].frame = v; break;
    case 0x4E: g_ctx[0].zbuf = v; break;
    case 0x4F: g_ctx[1].zbuf = v; break;
    case 0x50: g_bitbltbuf = v; break;
    case 0x51: g_trxpos = v; break;
    case 0x52: g_trxreg = v; break;
    case 0x53:  // TRXDIR
      g_trxdir = v;
      if (gpu::BustedOn()) {  // transfers touching the page 352 area (bp 11264..14847)
        const u32 sbp = static_cast<u32>(g_bitbltbuf & 0x3FFF), dbp = static_cast<u32>((g_bitbltbuf >> 32) & 0x3FFF);
        const u32 dir = static_cast<u32>(v & 3);
        const bool src = dir != 0 && sbp >= 11264 && sbp < 14848, dst = dir != 1 && dbp >= 11264 && dbp < 14848;
        if (src || dst)
          gpu::BustedLine(1, "into352: xfer %s sbp=%u sbw=%u spsm=%02X dbp=%u dbw=%u dpsm=%02X pos=%llX reg=%llX",
                          dir == 0 ? "HOST->LOCAL" : dir == 1 ? "LOCAL->HOST" : "LOCAL->LOCAL", sbp, static_cast<u32>((g_bitbltbuf >> 16) & 63),
                          static_cast<u32>((g_bitbltbuf >> 24) & 0x3F), dbp, static_cast<u32>((g_bitbltbuf >> 48) & 63), static_cast<u32>((g_bitbltbuf >> 56) & 0x3F),
                          static_cast<unsigned long long>(g_trxpos), static_cast<unsigned long long>(g_trxreg));
      }
      if ((v & 3) == 0) BeginTransfer();
      else if ((v & 3) == 1) {  // local to host: the rectangle is prepared here, the game's DMA takes it (LocalToHost)
        PrepareReadBack();
      } else if ((v & 3) == 2) {  // local to local copy
        if (gpu::Enabled()) gpu::Note("local copy");
        const u32 sbp = static_cast<u32>(g_bitbltbuf & 0x3FFF), sbw = static_cast<u32>((g_bitbltbuf >> 16) & 63), spsm = static_cast<u32>((g_bitbltbuf >> 24) & 0x3F);
        const u32 dbp = static_cast<u32>((g_bitbltbuf >> 32) & 0x3FFF), dbw = static_cast<u32>((g_bitbltbuf >> 48) & 63), dpsm = static_cast<u32>((g_bitbltbuf >> 56) & 0x3F);
        const u32 sx = static_cast<u32>(g_trxpos & 0x7FF), sy = static_cast<u32>((g_trxpos >> 16) & 0x7FF);
        const u32 dx = static_cast<u32>((g_trxpos >> 32) & 0x7FF), dy = static_cast<u32>((g_trxpos >> 48) & 0x7FF);
        const u32 w = static_cast<u32>(g_trxreg & 0xFFF), h = static_cast<u32>((g_trxreg >> 32) & 0xFFF);
        ++g_stats.transfers;
        DrawBarrier();  // reads and writes local memory that queued primitives may still draw to
        for (u32 y = 0; y < h; ++y)
          for (u32 x = 0; x < w; ++x) WritePixel(dpsm, dbp, dbw, dx + x, dy + y, ReadPixel(spsm, sbp, sbw, sx + x, sy + y));
      }
      break;
    // (0x60-0x62 SIGNAL, FINISH, LABEL: EventRegWrite, on the game's thread)
    case 0x54: {  // HWREG: 64 bits of image data
      u8 b[8];
      memcpy(b, &v, 8);
      DoImageData(b, 8);
      break;
    }
    default: break;
  }
}

namespace {
void Merge(u64& reg, std::uint32_t address, u64 value, std::uint32_t size) {
  if (size >= 8) reg = value;
  else if (address & 4) reg = (reg & 0xFFFFFFFFull) | (value << 32);
  else reg = (reg & ~0xFFFFFFFFull) | (value & 0xFFFFFFFFull);
}
}  // namespace

// (0x1FF8: the event registers sit at 0x12001000-0x12001080; with 0xFF8 they aliased PMODE/DISPLAY1 and CSR read as 0,
// so a game polling CSR.FINISH, as the race start does, waited forever.)
void DoPrivWrite(std::uint32_t address, std::uint64_t value, std::uint32_t size) {
  switch (address & 0x1FF8) {
    case 0x000: Merge(g_pmode, address, value, size); break;
    case 0x020: Merge(g_smode2, address, value, size); break;
    case 0x070: {  // a new value = the game shows a new frame (flips counted for the perf line)
      const u64 before = g_dispfb[0];
      Merge(g_dispfb[0], address, value, size);
      if (g_dispfb[0] != before) ++g_stats.flips;
      break;
    }
    case 0x080: Merge(g_display[0], address, value, size); break;
    case 0x090: Merge(g_dispfb[1], address, value, size); break;
    case 0x0A0: Merge(g_display[1], address, value, size); break;
    // (CSR, IMR, SIGLBLID: EventPrivWrite, on the game's thread)
    default: break;
  }
}

// Diagnostic: the last GS event-register activity (FINISH/SIGNAL writes, CSR/IMR writes and reads), repeats folded.
namespace {
struct CsrEvent { char kind; u64 value; u64 frame; u64 count; };
CsrEvent g_csrTrace[48] = {};
u64 g_csrPos = 0;
void CsrTrace(char kind, u64 value) {
  CsrEvent& last = g_csrTrace[(g_csrPos + 47) % 48];
  if (g_csrPos && last.kind == kind && last.value == value) { ++last.count; return; }
  g_csrTrace[g_csrPos % 48] = {kind, value, g_stats.frames, 1};
  ++g_csrPos;
}
}  // namespace
void SetPrimLog(bool on) {
  FlushGs();
  g_primLog = on;
}
bool DumpPage(u32 page, u32 fbw, u32 w, u32 h, u32 psm, const char* path) {  // diagnostic: a GS-memory buffer as a BMP
  FlushGs();
  DrawBarrier();
  std::vector<u32> img(static_cast<std::size_t>(w) * h);
  for (u32 y = 0; y < h; ++y)
    for (u32 x = 0; x < w; ++x) {
      const u32 raw = ReadPixel(psm, page * 32, fbw, x, y);
      const Rgba px = (psm == CT16 || psm == CT16S) ? Unpack16(raw, 128, 0) : Unpack32(raw);
      img[static_cast<std::size_t>(y) * w + x] = static_cast<u32>(px.b) | (static_cast<u32>(px.g) << 8) | (static_cast<u32>(px.r) << 16);
    }
  FILE* f = nullptr;
  if (fopen_s(&f, path, "wb") != 0 || !f) return false;
  const u32 size = 54 + w * h * 4, off = 54, dib = 40;
  const i32 negH = -static_cast<i32>(h);
  u8 hdr[54] = {'B', 'M'};
  memcpy(hdr + 2, &size, 4); memcpy(hdr + 10, &off, 4); memcpy(hdr + 14, &dib, 4); memcpy(hdr + 18, &w, 4); memcpy(hdr + 22, &negH, 4);
  hdr[26] = 1; hdr[28] = 32;
  fwrite(hdr, 1, 54, f);
  fwrite(img.data(), 4, img.size(), f);
  fclose(f);
  return true;
}
std::string PrimLogText() {
  FlushGs();
  return g_primLogText;
}
std::string TargetsText() {  // diagnostic: the busiest frame buffers since the last call, and what the display shows
  std::vector<std::pair<u64, u32>> list;
  for (u32 i = 0; i < 512; ++i)
    if (const u64 n = g_targetPixels[i].exchange(0)) list.push_back({n, i});
  std::sort(list.begin(), list.end(), std::greater<>());
  std::string out;
  char one[64];
  for (std::size_t i = 0; i < list.size() && i < 4; ++i) {
    snprintf(one, sizeof one, " page %u: %llu px", list[i].second, static_cast<unsigned long long>(list[i].first));
    out += one;
  }
  snprintf(one, sizeof one, "; PMODE %llX DISPFB1 page %llu DISPFB2 page %llu", static_cast<unsigned long long>(g_pmode & 0xFFFF),
           static_cast<unsigned long long>(g_dispfb[0] & 0x1FF), static_cast<unsigned long long>(g_dispfb[1] & 0x1FF));
  return out + one;
}
std::string CsrTraceText() {
  std::string out;
  for (u64 i = g_csrPos > 48 ? g_csrPos - 48 : 0; i < g_csrPos; ++i) {
    const CsrEvent& e = g_csrTrace[i % 48];
    char line[96];
    snprintf(line, sizeof line, "  frame %llu %c %llX x%llu\n", static_cast<unsigned long long>(e.frame), e.kind,
             static_cast<unsigned long long>(e.value), static_cast<unsigned long long>(e.count));
    out += line;
  }
  return out;
}

std::uint64_t PrivRead(std::uint32_t address, std::uint32_t field) {
  switch (address & 0x1FF8) {
    case 0x1000: CsrTrace('R', g_csr & 0x1F); return (g_csr & 0x1F) | 0x4000 | (static_cast<u64>(field & 1) << 13) | (static_cast<u64>(0x1B) << 16);  // FIFO empty, field, revision
    case 0x1010: return g_imr;
    case 0x1080: return g_siglblid;
    default: return 0;
  }
}

void VBlankStart() { g_csr |= 8; }
void SetInterruptCallback(void (*callback)()) { g_irqCallback = callback; }
void RequestResolutionStepDown() { g_stepDownAsked = true; }
void RequestResolutionStepUp() { g_stepUpAsked = true; }
int DrawScale() { return g_drawScale; }
bool AutoResolution() { return g_wantAutoRes; }
void OverrideLowResDust(int on) { g_lowResDustOverride = on; }

void DoPresent() {
  if (g_mem.empty()) return;
  if (g_primLog && getenv("HP2_DRAW_LOG"))  // (development: frame boundaries in draw_log.txt)
    if (FILE* f = fopen(".cache/native/draw_log.txt", "a")) {
      fprintf(f, "present smoke %llu scene %llu dispfb %llX alpha %.1f area %.0f\n", static_cast<unsigned long long>(g_smokeCount),
              static_cast<unsigned long long>(g_sceneCount), static_cast<unsigned long long>(g_dispfb[1] & 0x1FF),
              g_smokeCount ? g_smokeAlpha / static_cast<double>(g_smokeCount) : 0.0, g_smokeCount ? g_smokeArea / static_cast<double>(g_smokeCount) : 0.0);
      fclose(f);
      g_smokeCount = g_sceneCount = 0;
      g_smokeAlpha = g_smokeArea = 0;
    }
  if (!g_windowThread.joinable()) g_windowThread = std::thread(WindowThread);
  // circuit 2 over circuit 1 when both are enabled (the game normally enables one); pick the first enabled
  const int c = (g_pmode & 1) ? 0 : (g_pmode & 2) ? 1 : -1;
  if (c < 0) return;
  const u64 fb = g_dispfb[c], dp = g_display[c];
  static const int forcedPage = [] { const char* e = getenv("HP2_FORCE_FBP"); return e ? atoi(e) : -1; }();  // diagnostic
  const u32 fbp = (forcedPage >= 0 ? static_cast<u32>(forcedPage) : static_cast<u32>(fb & 0x1FF)) * 32, fbw = static_cast<u32>((fb >> 9) & 63),
            psm = static_cast<u32>((fb >> 15) & 31);
  const u32 dbx = static_cast<u32>((fb >> 32) & 0x7FF), dby = static_cast<u32>((fb >> 43) & 0x7FF);
  const u32 magh = static_cast<u32>((dp >> 23) & 15), magv = static_cast<u32>((dp >> 27) & 3);
  const u32 dw = static_cast<u32>((dp >> 32) & 0xFFF) + 1, dh = static_cast<u32>((dp >> 44) & 0x7FF) + 1;
  const u32 w = std::clamp<u32>(dw / (magh + 1), 1, 1024), h = std::clamp<u32>(dh / (magv + 1), 1, 1024);
  {  // renderer settings, between frames: Graphics Settings (hp2native.ini), HP2_GPU=0/1 overriding
    if (g_wantRenderer < 0) PublishRendererSettings(ui::Load());  // (before the window thread has loaded them)
    static const char* force = std::getenv("HP2_GPU");
    const bool gpuWanted = force && (force[0] == '0' || force[0] == '1') ? force[0] == '1' : g_wantRenderer == 1;
    gpu::SetActive(gpuWanted);
    static const char* scale = std::getenv("HP2_GPU_SCALE");  // (tests: without touching hp2native.ini)
    gpu::SetScale(scale ? std::atoi(scale) : g_wantScale.load());
    gpu::SetHudEdges(g_wantHudEdges && g_widePicture);  // (16:9 pictures only)
    gpu::SetLetterboxWide(g_wantLetterboxWide && g_widePicture);
    gpu::SetAnisotropy(g_wantAniso);
    gpu::SetSharpenMask(g_wantSharpen);
    gpu::SetHdFilter(g_wantHdFilter);
    // [graphics] lowres_dust (ADR 0046, on unless 0; F1 menu, live); HP2_LOWRES_DUST=0/1 wins
    static const char* lowResEnv = std::getenv("HP2_LOWRES_DUST");
    const bool lowResDust = lowres::Wanted(lowResEnv, g_wantLowResDust);
    const int lowResOverride = g_lowResDustOverride;
    gpu::SetLowResDust(lowResOverride < 0 ? lowResDust : lowResOverride != 0);
    if (g_stepDownAsked.exchange(false) && gpu::Enabled()) gpu::StepDown("kept the game below its frame rate for 10 s (auto resolution)");
    if (g_stepUpAsked.exchange(false) && gpu::Enabled()) gpu::StepUp("calm for 20 s (auto resolution)");
    g_drawScale = gpu::Enabled() ? gpu::Scale() : 0;
  }
  if (gpu::Enabled()) {  // the GPU renderer's target, copied on the GPU (no read-back)
    bool fresh = true;
    const bool shown = gpu::Present(fb, static_cast<int>(dbx), static_cast<int>(dby), static_cast<int>(w), static_cast<int>(h), &fresh);
    {  // small targets the game has stopped using: their pictures back into GS memory
      static std::vector<gpu::ColorRead> idle;
      gpu::FreeIdleTargets(idle);
      if (!idle.empty()) {
        DrawBarrier();
        for (const gpu::ColorRead& r : idle) StoreTargetColor(r);
      }
    }
    {
      std::lock_guard<std::mutex> lock(g_frameMutex);
      if (repeat::NewPicture(shown, fresh, g_gpuPicture)) ++g_pictureSeq;
      g_gpuPicture = shown;
      if (shown) ++g_frameSeq;
    }
    if (shown) {
      ++g_stats.frames;
      if (g_d3dActive) SetEvent(g_frameEvent);
      return;
    }  // (else a buffer the GPU did not draw: shown from GS memory as below)
  }
  g_softwareShown.store(true, std::memory_order_relaxed);  // (the software rasteriser's picture: from now on it may start its worker pools)
  static std::vector<u32> img;  // (after the swap below it holds the previous picture: same size, no new allocation)
  img.resize(static_cast<std::size_t>(w) * h);
  const Surf src = MakeSurf(psm, fbp, fbw);
  // only the shown buffer's pages must be drawn (the game draws the next frame into the other buffer meanwhile)
  SyncRect(src, static_cast<int>(dbx), static_cast<int>(dbx + w) - 1, static_cast<int>(dby), static_cast<int>(dby + h) - 1, kWaitDisplay);
  Ticks timer(g_stats.presentTicks);
  Pool().Run(0, static_cast<int>(h) - 1, [&](int yi) {  // display read-out, rows split between threads
    const u32 y = static_cast<u32>(yi);
    for (u32 x = 0; x < w; ++x) {
      const u32 raw = SurfReadRaw(src, dbx + x, dby + y);
      Rgba px = (psm == CT16 || psm == CT16S) ? Unpack16(raw, 128, 0) : Unpack32(raw);
      img[y * w + x] = static_cast<u32>(px.b) | (static_cast<u32>(px.g) << 8) | (static_cast<u32>(px.r) << 16);
    }
  });
  {
    std::lock_guard<std::mutex> lock(g_frameMutex);
    g_frame.swap(img);
    g_gpuPicture = false;  // (also when the renderer was switched off: the GPU path above did not run)
    g_frameW = static_cast<int>(w);
    g_frameH = static_cast<int>(h);
    ++g_frameSeq;
    ++g_pictureSeq;
  }
  ++g_stats.frames;
  if (g_d3dActive) SetEvent(g_frameEvent);
  else if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);
}

bool DumpFrame(const char* path) {
  FlushGs();  // the last queued picture read out
  std::lock_guard<std::mutex> lock(g_frameMutex);
  if (g_gpuPicture) {  // GPU renderer: its last picture, read back
    std::vector<u32> pixels;
    int pw = 0, ph = 0;
    if (!gpu::ReadFrame(pixels, &pw, &ph)) return false;
    g_frame.swap(pixels);
    g_frameW = pw;
    g_frameH = ph;
  }
  if (g_frame.empty()) return false;
  FILE* f = nullptr;
  if (fopen_s(&f, path, "wb") != 0 || !f) return false;
  const u32 size = 54 + static_cast<u32>(g_frame.size()) * 4;
  u8 h[54] = {'B', 'M'};
  memcpy(h + 2, &size, 4);
  const u32 off = 54, dib = 40, w = static_cast<u32>(g_frameW), hh = static_cast<u32>(-g_frameH);
  memcpy(h + 10, &off, 4); memcpy(h + 14, &dib, 4); memcpy(h + 18, &w, 4); memcpy(h + 22, &hh, 4);
  h[26] = 1; h[28] = 32;
  fwrite(h, 1, 54, f);
  fwrite(g_frame.data(), 4, g_frame.size(), f);
  fclose(f);
  return true;
}
bool WindowClosed() { return g_closed; }
void Shutdown() {  // closes the window and waits for its thread (a running std::thread at exit would abort the process)
  StopGs();
  if (!g_windowThread.joinable()) return;
  if (g_hwnd) PostMessageW(g_hwnd, WM_CLOSE, 0, 0);
  g_windowThread.join();
}
const char* TakeDisplayLine() { return g_displayReady.exchange(false) ? g_displayLine : nullptr; }
bool WindowFocused() { return g_hwnd && GetForegroundWindow() == g_hwnd; }
bool OverlayVisible() { return ui::Visible(); }
bool TakeEscape() { return g_escape.exchange(0) != 0; }
void SetProgressAtRisk(bool atRisk) { g_progressAtRisk = atRisk; }
#ifdef HP2_AUTOPILOT
void TestAltEnter() {
  if (g_hwnd) PostMessageW(g_hwnd, WM_SYSKEYDOWN, VK_RETURN, (LPARAM{1} << 29) | 1);
}
#endif
void RequestUserClose() {
  if (g_hwnd) PostMessageW(g_hwnd, WM_SYSCOMMAND, SC_CLOSE, 0);
}
void RequestWindowShot(const char* path) {
  std::lock_guard<std::mutex> lock(g_frameMutex);
  g_windowShot.push_back(path);
}
void SetWidePicture(bool wide) {
  ui::SetWidescreenActive(wide);
  if (g_widePicture.exchange(wide) != wide) SetEvent(g_frameEvent);  // the window thread redraws in the new shape
}

void SetFullScreenMovie(int movie, std::uint32_t sector) {
  g_movieSector = sector;
  if (g_movie.exchange(movie) != movie) SetEvent(g_frameEvent);
  texpack::SetSuspended(movie != 0);  // (a movie's frames are textures that change every frame: ADR 0018)
}

bool FrameRate60() {
  if (g_want60 < 0) PublishRendererSettings(ui::Load());  // (before the window thread has loaded them)
  return g_want60 == 1;
}

bool Widescreen() {
  if (g_wantWide < 0) PublishRendererSettings(ui::Load());  // (before the window thread has loaded them)
  return g_wantWide == 1;
}

void MenuPad(int input) {  // emulation thread: a menu input from the raw controller, whatever its layout maps
  if (g_hwnd) PostMessageW(g_hwnd, kMenuMessage, static_cast<WPARAM>(input), 0);
}
void OpenSettings() {
  if (g_hwnd) PostMessageW(g_hwnd, kPadMessage, 0x20000, 0);
}
void OverlayPad(std::uint16_t pressed) {  // emulation thread: newly pressed buttons go to the window thread as a message
  static std::uint16_t previous = 0;
  const std::uint16_t edges = static_cast<std::uint16_t>(pressed & ~previous);
  previous = pressed;
  if (!edges || !g_hwnd) return;
  const bool toggle = (pressed & 0x0009) == 0x0009 && (edges & 0x0009);  // Select + Start
  if (toggle) PostMessageW(g_hwnd, kPadMessage, 0x10000, 0);
}
const Stats& GetStats() {  // the per-pixel and texel counters are atomics (several threads draw)
  static Stats s;
  s = g_stats;
  {  // time counters: time-stamp cycles to QPC ticks, over the time since start-up
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    const u64 cycles = __rdtsc() - g_tscBase.tsc;
    const double ratio = cycles ? static_cast<double>(now.QuadPart - g_tscBase.qpc.QuadPart) / static_cast<double>(cycles) : 0.0;
    for (u64* t : {&s.drawTicks, &s.textureTicks, &s.presentTicks, &s.transferTicks, &s.waitTicks}) *t = static_cast<u64>(static_cast<double>(*t) * ratio);
    for (u64& t : s.waitByReason) t = static_cast<u64>(static_cast<double>(t) * ratio);
  }
  s.pixels = g_pixelCount.load();
  s.textured = g_texturedCount.load();
  s.shaded = g_shadedCount.load();
  s.unsupported = g_stats.unsupported + g_unsupportedTexels.load();
  return s;
}
void SetWindowScale(int percent) { g_scalePercent = percent; }


// ---- the GS on its own thread -------------------------------------------------------------------------------------
// The game's thread only queues what it sends to the GS (register writes, image data, display registers, the refresh's
// picture); a GS thread works through the queue in order - primitive set-up, uploads, texture decoding, the display
// read-out - with the band workers drawing behind it. In a race that was ~14 ms of each ~30 ms game frame on the game's
// thread. What the game reads back stays on its own thread: the event registers (SIGNAL, FINISH, LABEL, CSR, IMR,
// SIGLBLID) and their interrupts. HP2_GS_ASYNC=0 keeps everything on the game's thread.
namespace {
void EventRegWrite(u32 reg, u64 v) {
  switch (reg) {
    case 0x60: {  // SIGNAL: SIGID = (SIGID & ~mask) | (id & mask); raises CSR.SIGNAL
      const u32 id = static_cast<u32>(v), mask = static_cast<u32>(v >> 32);
      g_siglblid = (g_siglblid & ~static_cast<u64>(0xFFFFFFFFu)) | ((static_cast<u32>(g_siglblid) & ~mask) | (id & mask));
      g_csr |= 1;
      if (!(g_imr & 0x100) && g_irqCallback) g_irqCallback();
      break;
    }
    case 0x61:  // FINISH: raises CSR.FINISH once everything before it is drawn (queued drawing counts as drawn: the game
                // cannot read GS memory back)
      g_csr |= 2;
      CsrTrace('F', g_imr);
      if (!(g_imr & 0x200) && g_irqCallback) g_irqCallback();
      break;
    case 0x62: g_siglblid = (g_siglblid & 0xFFFFFFFFull) | (v << 32); break;  // LABEL: LBLID
    default: break;
  }
}
bool EventPrivWrite(std::uint32_t address, u64 value, std::uint32_t size) {  // true: an event register (handled here)
  switch (address & 0x1FF8) {
    case 0x1000: if (!(address & 4)) g_csr &= ~(value & 0x1F); CsrTrace('W', value); return true;  // CSR: write 1 to clear (RESET ignored)
    case 0x1010: Merge(g_imr, address, value, size); CsrTrace('M', g_imr); return true;
    case 0x1080: Merge(g_siglblid, address, value, size); return true;
    default: return false;
  }
}

// Decodes complete GIF path-1 packets (VU1 XGKICK) exactly as main.cpp's GifFeed does, but straight into the GS
// (runs on the GS thread; the game's thread only queues the raw quadwords).
// PACKED RGBA: only the colour; Q stays the one the last PACKED ST (or RGBAQ write) latched. Every PACKED decoder must come
// here: a plain RGBAQ write of the colour alone carries Q = 0, which counts as 1 and dropped the ST's Q (the race minimap,
// path 2/3 PACKED ST then RGBA with Q != 1, sampled outside its track picture and vanished).
void DoRgbaPacked(u32 rgba) {
  if (g_mem.empty()) DoReset();
  u32 q;
  memcpy(&q, &g_q, 4);
  g_rgbaq = rgba | (static_cast<u64>(q) << 32);  // (g_q itself untouched, as the hardware's PACKED RGBA leaves Q)
}

void DoGifPacket(const u8* d, std::size_t bytes) {
  std::optional<Ticks> packetTimer;  // register decode and every primitive of the packet (a path-1 packet carries no image data)
  if (primfast::g_on) {
    packetTimer.emplace(g_stats.drawTicks);
    g_timedPacket = true;
  }
  u32 nloop = 0, nreg = 0, flg = 0, index = 0;
  u64 regs = 0, imageLeft = 0;
  for (std::size_t pos = 0; pos + 16 <= bytes; pos += 16) {
    u64 lo, hi;
    std::memcpy(&lo, d + pos, 8);
    std::memcpy(&hi, d + pos + 8, 8);
    if (imageLeft) { --imageLeft; DoImageData(d + pos, 16); continue; }
    if (nloop == 0) {
      nloop = static_cast<u32>(lo & 0x7FFF);
      flg = static_cast<u32>((lo >> 58) & 3);
      nreg = static_cast<u32>((lo >> 60) & 15);
      if (nreg == 0) nreg = 16;
      regs = hi;
      index = 0;
      if (((lo >> 46) & 1) && flg == 0) DoRegWrite(0x00, (lo >> 47) & 0x7FF);  // PRE: the tag's PRIM
      if (nloop != 0 && flg >= 2) { imageLeft = nloop; nloop = 0; }
      continue;
    }
    const u32 reg = static_cast<u32>((regs >> (index * 4)) & 15);
    if (flg == 0) {  // PACKED
      u32 w[4];
      std::memcpy(w, d + pos, 16);
      const u64 xy = (w[0] & 0xFFFFull) | ((w[1] & 0xFFFFull) << 16);
      switch (reg) {
        case 0: DoRegWrite(0x00, lo & 0x7FF); break;
        case 1: DoRgbaPacked((w[0] & 0xFFu) | ((w[1] & 0xFFu) << 8) | ((w[2] & 0xFFu) << 16) | ((w[3] & 0xFFu) << 24)); break;
        case 2: DoRegWrite(0x02, lo); DoStQ(w[0], w[1], w[2]); break;
        case 3: DoRegWrite(0x03, (w[0] & 0x3FFFull) | ((w[1] & 0x3FFFull) << 16)); break;
        case 4: DoRegWrite((w[3] & 0x8000) ? 0x0C : 0x04, xy | (((w[2] >> 4) & 0xFFFFFFull) << 32) | (((w[3] >> 4) & 0xFFull) << 56)); break;
        case 5: DoRegWrite((w[3] & 0x8000) ? 0x0D : 0x05, xy | (static_cast<u64>(w[2]) << 32)); break;
        case 6: DoRegWrite(0x06, lo); break;
        case 7: DoRegWrite(0x07, lo); break;
        case 8: DoRegWrite(0x08, lo); break;
        case 9: DoRegWrite(0x09, lo); break;
        case 10: DoRegWrite(0x0A, (static_cast<u64>(w[3] >> 4) & 0xFF) << 56); break;
        case 12: DoRegWrite(0x0C, xy | (((w[2] >> 4) & 0xFFFFFFull) << 32) | (((w[3] >> 4) & 0xFFull) << 56)); break;
        case 13: DoRegWrite(0x0D, xy | (static_cast<u64>(w[2]) << 32)); break;
        case 14: DoRegWrite(static_cast<u32>(hi & 0x7F), lo); break;  // A+D
        default: break;
      }
      if (++index == nreg) { index = 0; --nloop; }
    } else {  // REGLIST: two 64-bit values per quadword
      DoRegWrite(reg, lo);
      if (++index == nreg) { index = 0; --nloop; }
      if (nloop) {
        DoRegWrite(static_cast<u32>((regs >> (index * 4)) & 15), hi);
        if (++index == nreg) { index = 0; --nloop; }
      }
    }
  }
  g_timedPacket = false;
}

#pragma warning(push)
#pragma warning(disable : 4324)  // padded on purpose: each side's counters on cache lines of their own
class GsThread {
 public:
  enum Type : u32 { kReg, kStQ, kImage, kPriv, kPresent, kReset, kGif, kRgba, kScreen };
  GsThread() {
    const char* e = std::getenv("HP2_GS_ASYNC");
    m_on = !(e && e[0] == '0');
    if (!m_on) return;
    m_cmds.resize(kCmds);
    m_bytes.resize(kBytes);
    m_thread = std::thread([this] { Run(); });
  }
  ~GsThread() { Stop(); }
  bool On() const { return m_on && !m_stopped; }
  // Commands are published to the GS thread in batches (and whenever the game's thread waits for the GS, a present is
  // queued or Flush is called): publishing each register write made its counter's cache line bounce between the two
  // threads hundreds of thousands of times per refresh (21 % of the game's thread in a race, HP2_SAMPLE).
  void Push(u32 type, u32 a, u64 v, u64 w = 0) {
    if (m_head - m_tailSeen >= kCmds) {  // the GS's progress is read only when the queue looks full (its cache line stays put)
      m_tailSeen = m_tail.load(std::memory_order_acquire);
      if (m_head - m_tailSeen >= kCmds) {
        const stall::Scope hold(stall::Site::GameQueueFull);
        const u64 t0 = __rdtsc();
        while (m_head - m_tailSeen >= kCmds) {
          Pause();
          m_tailSeen = m_tail.load(std::memory_order_acquire);
        }
        m_waitCycles += __rdtsc() - t0;
      }
    }
    m_cmds[m_head % kCmds] = {type, a, v, w};
    ++m_head;
    if (m_head - m_lastPublished >= kBatch) Publish();
  }
  void Publish() {
    if (m_head == m_lastPublished) return;
    m_lastPublished = m_head;
    m_published.store(m_head);  // (seq_cst: ordered before the load of m_sleeping, against a missed wake-up)
    if (m_sleeping.load()) {
      m_signal.fetch_add(1);
      m_signal.notify_one();
    }
  }
  void PushImage(const u8* data, std::size_t n, u32 type = kImage) {
    if (n > kBytes / 4) {  // (not expected: a whole transfer in one piece) done here, in order
      Flush();
      if (type == kGif) DoGifPacket(data, n); else DoImageData(data, n);
      return;
    }
    u64 pos = m_byteHead;
    if (pos % kBytes + n > kBytes) pos += kBytes - pos % kBytes;  // a chunk never wraps
    if (pos + n - m_byteTail.load(std::memory_order_acquire) > kBytes) {
      const stall::Scope hold(stall::Site::GameBytesFull);
      while (pos + n - m_byteTail.load(std::memory_order_acquire) > kBytes) Pause();
    }
    memcpy(&m_bytes[pos % kBytes], data, n);
    m_byteHead = pos + n;
    Push(type, 0, pos, n);
  }
  void PushPresent() {  // at most one refresh queued ahead of the GS: the shown picture stays current
    if (m_presents.load(std::memory_order_acquire) >= 1) {
      const stall::Scope hold(stall::Site::GamePresentQueued);
      const u64 t0 = __rdtsc();
      while (m_presents.load(std::memory_order_acquire) >= 1) Pause();
      m_waitCycles += __rdtsc() - t0;
    }
    m_presents.fetch_add(1);
    Push(kPresent, 0, 0);
    Publish();
  }
  void Flush() {
    Publish();
    if (m_tail.load(std::memory_order_acquire) == m_head) return;
    const stall::Scope hold(stall::Site::GameFlushGs);
    const u64 t0 = __rdtsc();
    while (m_tail.load(std::memory_order_acquire) != m_head) Pause();
    m_waitCycles += __rdtsc() - t0;
  }
  u64 WaitCycles() const { return m_waitCycles; }  // the game's thread waiting for the GS thread (queue full, refresh, flush)
  void Stop() {
    if (!m_thread.joinable()) return;
    Flush();
    m_quit = true;
    m_signal.fetch_add(1);
    m_signal.notify_one();
    m_thread.join();
    m_stopped = true;
  }

 private:
  struct Cmd { u32 type, a; u64 v, w; };
  static constexpr u64 kCmds = 1ull << 18, kBytes = 64ull << 20, kBatch = 256;
  static constexpr u64 kSpinCycles = 2'000'000;  // the GS thread spins ~0.5 ms for more work before it sleeps
  int m_pauses = 0;
  void Pause() {  // the game's thread waiting for the GS (which must see everything queued so far)
    Publish();
    static const int kPauses = PauseWindow(2000);
    if (++m_pauses < kPauses) _mm_pause();
    else { m_pauses = 0; std::this_thread::yield(); }
  }
  void Run() {
    hw::NameThread(L"gs");
    RegisterProfiledThread("gs");
    u64 tail = 0;
    const u64 spinWindow = SpinWindow(kSpinCycles);
    for (;;) {
      u64 pub = m_published.load(std::memory_order_acquire);
      if (pub == tail) stall::Step(stall::Site::GsNoWork);
      for (u64 since = __rdtsc(); pub == tail; pub = m_published.load(std::memory_order_acquire)) {
        if (m_quit.load()) return;
        if (__rdtsc() - since < spinWindow) { _mm_pause(); continue; }
        const u32 sig = m_signal.load();
        m_sleeping.store(true);
        if (m_published.load() == tail && !m_quit.load()) {
          const stall::Scope noWork(stall::Site::GsNoWork);
          m_signal.wait(sig);
        }
        m_sleeping.store(false);
        since = __rdtsc();
      }
      const u64 busyT0 = __rdtsc();
      stall::Step(stall::Site::GsCommands);
      for (; tail < pub; ++tail) {
        if ((tail & 1023) == 1023) stall::Step(stall::Site::GsCommands);  // (a long list without a batch still moves the mark)
        const Cmd& c = m_cmds[tail % kCmds];
        switch (c.type) {
          case kReg: DoRegWrite(c.a, c.v); break;
          case kStQ: DoStQ(c.a, static_cast<u32>(c.v), static_cast<u32>(c.v >> 32)); break;
          case kRgba: DoRgbaPacked(c.a); break;
          case kImage:
            DoImageData(&m_bytes[c.v % kBytes], static_cast<std::size_t>(c.w));
            m_byteTail.store(c.v + c.w, std::memory_order_release);
            break;
          case kGif:
            DoGifPacket(&m_bytes[c.v % kBytes], static_cast<std::size_t>(c.w));
            m_byteTail.store(c.v + c.w, std::memory_order_release);
            break;
          case kPriv: DoPrivWrite(c.a, c.v, static_cast<u32>(c.w)); break;
          case kPresent: DoPresent(); m_presents.fetch_sub(1); break;
          case kReset: DoReset(); break;
          case kScreen:
            gpu::SetScreenName(reinterpret_cast<const char*>(&m_bytes[c.v % kBytes]));
            m_byteTail.store(c.v + c.w, std::memory_order_release);
            break;
          default: break;
        }
        m_tail.store(tail + 1, std::memory_order_release);
      }
      perf::Add(perf::g.gsBusy, __rdtsc() - busyT0);
    }
  }

  bool m_on = false, m_stopped = false;
  std::vector<Cmd> m_cmds;
  std::vector<u8> m_bytes;
  // each side's counters on cache lines of their own (written by one thread, read by the other)
  alignas(64) u64 m_head = 0, m_byteHead = 0, m_lastPublished = 0, m_tailSeen = 0, m_waitCycles = 0;  // game's thread only
  alignas(64) std::atomic<u64> m_published{0};                       // written by the game's thread
  alignas(64) std::atomic<u64> m_tail{0};                            // written by the GS thread
  alignas(64) std::atomic<u64> m_byteTail{0};                        // written by the GS thread
  alignas(64) std::atomic<int> m_presents{0};
  alignas(64) std::atomic<u32> m_signal{0};
  std::atomic<bool> m_sleeping{false}, m_quit{false};
  std::thread m_thread;
};
#pragma warning(pop)
GsThread* g_gsThread = nullptr;  // (a plain pointer: the function-local static's guard was 4 % of the game's thread)
GsThread& Gs() {
  if (!g_gsThread) {
    static GsThread t;
    g_gsThread = &t;
  }
  return *g_gsThread;
}
}  // namespace

void FlushGs() { if (Gs().On()) Gs().Flush(); }
std::uint64_t GameWaitCycles() { return Gs().On() ? Gs().WaitCycles() : 0; }

// The game's thread: its copy of the transfer registers, and a depth answer taken at the TRXDIR write (RegWrite).
u64 g_hostBitbltbuf = 0, g_hostTrxreg = 0;
std::vector<u8> g_hostAnswer;
bool g_hostAnswerReady = false;
void HostRegWrite(std::uint32_t reg, std::uint64_t v) {
  if (reg == 0x50) g_hostBitbltbuf = v;
  else if (reg == 0x52) g_hostTrxreg = v;
  else if (reg == 0x53) {
    g_hostAnswerReady = false;
    static const bool wait = getenv("HP2_DEPTH_READ_WAIT") != nullptr;  // development: this frame's depth (stalls)
    const u32 spsm = static_cast<u32>((g_hostBitbltbuf >> 24) & 0x3F);
    if ((v & 3) != 1 || wait || (spsm != Z32 && spsm != Z24)) return;
    std::lock_guard<std::mutex> lock(g_depthAnswerMutex);
    if (g_depthAnswerKey != DepthAnswerKey(g_hostBitbltbuf, g_hostTrxreg)) return;
    g_hostAnswer = g_depthAnswer;
    g_hostAnswerReady = true;
  }
}

std::size_t LocalToHost(std::uint8_t* out, std::size_t bytes) {
  if (g_hostAnswerReady) {  // a depth answer from the GS thread's newest GPU read-back: no wait
    const std::size_t n = std::min(bytes, g_hostAnswer.size());
    if (n) std::memcpy(out, g_hostAnswer.data(), n);
    if (bytes > n) std::memset(out + n, 0, bytes - n);
    g_hostAnswer.erase(g_hostAnswer.begin(), g_hostAnswer.begin() + static_cast<std::ptrdiff_t>(n));
    if (g_hostAnswer.empty()) g_hostAnswerReady = false;
    return n;
  }
  const u64 flushT0 = __rdtsc();
  FlushGs();  // (the TRXDIR write and every drawing before it are done)
  perf::Add(perf::g.flushFallback, __rdtsc() - flushT0);
  perf::Add(perf::g.flushFallbacks, 1);
  const std::size_t n = std::min(bytes, g_readback.size());
  if (n) std::memcpy(out, g_readback.data(), n);
  if (bytes > n) std::memset(out + n, 0, bytes - n);
  g_readback.erase(g_readback.begin(), g_readback.begin() + static_cast<std::ptrdiff_t>(n));
  return n;
}
void StopGs() { Gs().Stop(); }

const std::uint8_t* TestLocalMemory(std::size_t* size) {
  if (g_mem.empty()) DoReset();
  if (size) *size = g_mem.size();
  return g_mem.data();
}
void TestSetUploadSlow(int mode) { g_uploadSlowOverride = mode; }
void TestSetClutMemo(int mode) { g_clutMemoOverride = mode; ForgetClutMemos(); }
std::uint64_t TestClutState(std::uint32_t* clut256, bool* c16) {
  std::memcpy(clut256, g_clut, sizeof g_clut);
  *c16 = g_clut16;
  return g_clutVersion;
}
void TestLoadLocalMemory(const std::uint8_t* data, std::size_t size) {
  if (g_mem.empty()) DoReset();
  std::memcpy(g_mem.data(), data, std::min(size, g_mem.size()));
  for (u64& v : g_pageVersion) ++v;  // (as if every page was written)
  ++g_memEpoch;
}
std::shared_ptr<const std::uint32_t[]> TestDecodeTexture(std::uint64_t tex0, std::uint64_t texa) {
  RegWrite(0x3B, texa);
  RegWrite(0x06, tex0);
  FlushGs();
  return GetTexture(g_ctx[0]).pix;
}
std::shared_ptr<const std::uint32_t[]> TestGpuTexture(std::uint64_t tex0, std::uint64_t texa) {
  RegWrite(0x3B, texa);
  RegWrite(0x06, tex0);
  RegWrite(0x00, 1ull << 4);  // PRIM with TME
  FlushGs();
  return GpuTexture().pix;
}

void Reset() {
  if (Gs().On()) Gs().Push(GsThread::kReset, 0, 0);
  else DoReset();
}
void StQ(std::uint32_t s, std::uint32_t t, std::uint32_t q) {
  if (Gs().On()) Gs().Push(GsThread::kStQ, s, t | (static_cast<u64>(q) << 32));
  else DoStQ(s, t, q);
}
void RgbaPacked(std::uint32_t rgba) {
  if (Gs().On()) Gs().Push(GsThread::kRgba, rgba, 0);
  else DoRgbaPacked(rgba);
}
void ImageData(const std::uint8_t* data, std::size_t bytes) {
  if (Gs().On()) Gs().PushImage(data, bytes);
  else DoImageData(data, bytes);
}
void GifPacket(const std::uint8_t* qwords, std::size_t count) {
  if (Gs().On()) Gs().PushImage(qwords, count * 16, GsThread::kGif);
  else DoGifPacket(qwords, count * 16);
}
void RegWrite(std::uint32_t reg, std::uint64_t v) {
  if (reg >= 0x60 && reg <= 0x62) EventRegWrite(reg, v);
  else if (Gs().On()) {
    if (reg >= 0x50 && reg <= 0x53) HostRegWrite(reg, v);
    Gs().Push(GsThread::kReg, reg, v);
  }
  else DoRegWrite(reg, v);
}
void PrivWrite(std::uint32_t address, std::uint64_t value, std::uint32_t size) {
  if (EventPrivWrite(address, value, size)) return;
  if (Gs().On()) Gs().Push(GsThread::kPriv, address, value, size);
  else DoPrivWrite(address, value, size);
}
void Present() {
  if (Gs().On()) Gs().PushPresent();
  else DoPresent();
}
bool ScreenName(const char* name, bool drawing) {
  static screenstate::LastName last;  // (game thread only)
  if (!last.Take(name, drawing)) return false;
  if (Gs().On()) Gs().PushImage(reinterpret_cast<const u8*>(last.name), sizeof last.name, GsThread::kScreen);
  else gpu::SetScreenName(last.name);
  return true;
}

double FillTest(int quads, bool linear, bool blend) {  // development: see gs.h
  RegWrite(0x50, (0x2000ull << 32) | (4ull << 48));  // BITBLTBUF: a 256x256 CT32 texture at block 0x2000
  RegWrite(0x51, 0);
  RegWrite(0x52, 256ull | (256ull << 32));
  RegWrite(0x53, 0);
  std::vector<u8> tex(256 * 256 * 4);
  for (std::size_t i = 0; i < tex.size(); ++i) tex[i] = static_cast<u8>((i * 2654435761u) >> 13);
  ImageData(tex.data(), tex.size());
  RegWrite(0x4C, 10ull << 16);                       // FRAME: page 0, 640 wide, CT32
  RegWrite(0x4E, 256ull | (1ull << 24));             // ZBUF: page 256, Z24
  RegWrite(0x47, (1ull << 16) | (2ull << 17));       // TEST: depth GEQUAL
  RegWrite(0x18, 0);                                 // XYOFFSET
  RegWrite(0x40, 511ull << 16 | (447ull << 48));     // SCISSOR 512x448
  RegWrite(0x06, 0x2000ull | (4ull << 14) | (8ull << 26) | (8ull << 30) | (1ull << 34));  // TEX0: 256x256, TCC, modulate
  RegWrite(0x14, linear ? (1ull << 5) : 0);          // TEX1: bilinear magnification
  RegWrite(0x08, 0);                                 // CLAMP: repeat
  RegWrite(0x42, 0x44);                              // ALPHA: (Cs - Cd) * As + Cd
  RegWrite(0x00, 3 | 8 | 16 | (blend ? 64 : 0) | 256);  // PRIM: triangles, Gouraud, textured, (blended), UV
  RegWrite(0x01, 0x80808080u);
  FlushGs();
  DrawBarrier();
  LARGE_INTEGER t0, t1, f;
  QueryPerformanceFrequency(&f);
  QueryPerformanceCounter(&t0);
  auto vtx = [](int x, int y, int u, int v, u64 z) {
    RegWrite(0x03, static_cast<u64>(u * 16) | (static_cast<u64>(v * 16) << 16));
    RegWrite(0x05, static_cast<u64>(x * 16) | (static_cast<u64>(y * 16) << 16) | (z << 32));
  };
  for (int q = 0; q < quads; ++q) {
    const u64 z = 1000 + static_cast<u64>(q);
    vtx(0, 0, 0, 0, z); vtx(512, 0, 300, 0, z); vtx(0, 448, 0, 260, z);
    vtx(512, 0, 300, 0, z); vtx(512, 448, 300, 260, z); vtx(0, 448, 0, 260, z);
  }
  FlushGs();
  DrawBarrier();
  QueryPerformanceCounter(&t1);
  const double seconds = static_cast<double>(t1.QuadPart - t0.QuadPart) / static_cast<double>(f.QuadPart);
  return static_cast<double>(quads) * 512.0 * 448.0 / seconds / 1e6;
}

std::string WaitNotes() {
  FlushGs();
  return g_waitNotes;
}

}  // namespace gs
