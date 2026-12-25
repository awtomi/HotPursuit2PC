// Performance counters (development): written by the GS thread, the presenter, the audio mixer and the game's thread, read
// once per refresh by the stutter recorder (stutter.log). Times are CPU time-stamp cycles (__rdtsc); relaxed atomics, so a
// reader may see a slightly old value, never a torn one.
#pragma once
#include <atomic>
#include <cstdint>

namespace perf {

struct Counters {
  std::atomic<std::uint64_t> gsBusy{0};        // cycles the GS thread spent processing commands (not spinning or sleeping)
  std::atomic<std::uint64_t> lockWait{0};      // cycles gpu::Flush waited for gfx::Lock (the presenter holds it)
  std::atomic<std::uint64_t> presenterLock{0}; // cycles the presenter held gfx::Lock in Draw
  std::atomic<std::uint64_t> swapPresent{0};   // ... of which inside IDXGISwapChain::Present
  std::atomic<std::uint64_t> gpuUploads{0};    // decoded textures uploaded to the GPU
  std::atomic<std::uint64_t> packUploads{0};   // ... of which looked up in the texture pack
  std::atomic<std::uint64_t> clutCalls{0};     // palette loads asked for (LoadClut)
  std::atomic<std::uint64_t> clutSkips{0};     // ... answered without reading the palette again
  std::atomic<std::uint64_t> flushFallback{0}; // cycles the game's thread waited in LocalToHost's FlushGs
  std::atomic<std::uint64_t> flushFallbacks{0};
  std::atomic<std::uint64_t> depthBlock{0};    // cycles ReadDepth blocked in Map
  std::atomic<std::uint64_t> depthBlocks{0};   // ... and how often it did
  std::atomic<std::uint64_t> audioStarve{0};   // mixer callbacks with a stream out of samples
  std::atomic<std::uint64_t> discBlocked{0};   // cycles the game's thread waited for disc reads
  std::atomic<std::uint64_t> gpuMicros{0};     // GPU time of finished frames (timestamp queries), microseconds
  std::atomic<std::uint64_t> gpuFrames{0};
  std::atomic<std::uint64_t> presentGpuMicros{0};  // GPU time of the presenter's pass (timestamp queries), microseconds
  std::atomic<std::uint64_t> presentGpuFrames{0};
  std::atomic<std::uint64_t> texCacheHits{0};  // decoded-texture cache (P3)
  std::atomic<std::uint64_t> texCacheMisses{0};
  std::atomic<std::uint64_t> verifyChecks{0};      // HP2_VERIFY_CACHES=1: cache answers checked against a fresh decode / palette read
  std::atomic<std::uint64_t> verifyMismatches{0};  // ... and how many differed (must stay 0)
  std::atomic<std::uint64_t> blockRows{0};     // block rows of image uploads written by the block path (P4)
  std::atomic<std::uint64_t> stateCreates{0};  // D3D11 state objects created (blend / depth / rasterizer cache misses)
  std::atomic<std::uint64_t> presents{0};      // IDXGISwapChain::Present calls
  std::atomic<std::uint64_t> hdUploadBytes{0}; // bytes of HD texture data uploaded to the GPU
  std::atomic<std::uint64_t> ticksLost{0};     // ticks skipped by pacing::NextDeadline resyncs (the fallback guard's real-miss signal)
  std::atomic<std::uint64_t> subSkips{0};      // intermediate (duplicate) presents skipped for being late by more than a slot (120 Hz mode)
  std::atomic<std::uint64_t> colorReadbacks{0};  // GPU targets read back into GS memory for a draw that samples them as another format
  std::atomic<std::uint64_t> colorReadNs{0};     // ... and the GS thread's nanoseconds in them
  std::atomic<std::uint64_t> colorMaps{0};       // Map calls of colour read-backs: each waits until the GPU has finished the copy
  std::atomic<std::uint64_t> colorMapCycles{0};  // ... the GS thread's cycles in them (colorReadNs also holds the dispatch and the copy out)
  std::atomic<std::uint64_t> colorMapLongest{0}; // ... the longest since the stutter recorder last took it
  std::atomic<std::uint64_t> bustedNs{0};        // HP2_BUSTED_LOG diagnostic block in GpuTexture (GS thread nanoseconds)
  std::atomic<std::uint64_t> colorStores{0};    // StoreTargetColor runs (read-back picture written into GS memory)
  std::atomic<std::uint64_t> colorStoreNs{0};    // ... and the GS thread's nanoseconds in them
  std::atomic<std::uint64_t> colorStoreSkips{0}; // stores skipped: that generation is already in memory, pages untouched
  std::atomic<std::uint64_t> hdUploadNs{0};  // GS thread nanoseconds spent creating HD textures
};
inline Counters g;
// Time spent inside IDXGISwapChain::Present, one QPC delta per call (single producer: the presenter; single consumer: the stutter
// recorder). Lock-free ring; a consumer that falls more than 256 calls behind skips the old ones.
struct PresentRing {
  std::atomic<std::uint64_t> head{0};
  std::atomic<std::uint64_t> qpc[256];
  void Push(std::uint64_t v) {
    const std::uint64_t h = head.load(std::memory_order_relaxed);
    qpc[h & 255].store(v, std::memory_order_relaxed);
    head.store(h + 1, std::memory_order_release);
  }
};
inline PresentRing presentRing;
// Real IDXGISwapChain::Present calls: head = total `swaps`, qpc = the QPC stamp at the start of each call (ring of the last 256), so
// the log can show swaps per second and the spacing of the two presents of a 120 fps tick. Single producer (the presenter).
struct SwapRing {
  std::atomic<std::uint64_t> head{0};
  std::atomic<std::uint64_t> qpc[256];
  void Push(std::uint64_t stamp) {
    const std::uint64_t h = head.load(std::memory_order_relaxed);
    qpc[h & 255].store(stamp, std::memory_order_relaxed);
    head.store(h + 1, std::memory_order_release);
  }
};
inline SwapRing swaps;
// Shared run state published by main.cpp for other threads: the pacing::Phase of the frame just finished (-1 before the first) and
// whether refreshes run faster than real time (turbo).
inline std::atomic<int> phase{-1};
inline std::atomic<bool> turbo{false};
inline void Add(std::atomic<std::uint64_t>& a, std::uint64_t v) { a.fetch_add(v, std::memory_order_relaxed); }
inline void NoteColorMap(std::uint64_t cycles) {  // (GS thread)
  Add(g.colorMaps, 1);
  Add(g.colorMapCycles, cycles);
  if (cycles > g.colorMapLongest.load(std::memory_order_relaxed)) g.colorMapLongest.store(cycles, std::memory_order_relaxed);
}
inline std::uint64_t Get(const std::atomic<std::uint64_t>& a) { return a.load(std::memory_order_relaxed); }

}  // namespace perf
