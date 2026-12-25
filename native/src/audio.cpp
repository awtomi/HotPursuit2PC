// Audio output (XAudio2) and an SPU2-style mixer. PS-ADPCM ("VAG") is the SPU's sample format: 16-byte blocks of 28
// samples, byte 0 = predictor << 4 | shift, byte 1 = flags (bit 0 end of a loop, bit 1 repeat, bit 2 loop start), then 14
// bytes of 4-bit samples. A voice reaching a block with bit 0 jumps to its loop start when bit 1 is set, else it stops.
#include "audio.h"

#include "audio_gain.h"
#include "audio_ini.h"
#include "audio_recovery.h"
#include "hwinfo.h"
#include "perf.h"
#include "stall_record.h"
#include "userdata.h"

#include <windows.h>
#include <mmdeviceapi.h>
#include <xaudio2.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <string>
#include <utility>
#include <vector>

namespace audio {
namespace {

using CreateFn = HRESULT(WINAPI*)(IXAudio2**, UINT32, XAUDIO2_PROCESSOR);

// ~43 ms queued ahead of the device. The mixing thread never waits for the disc: a second thread (Feeder) reads and decodes
// the disc streams about half a second ahead, so the game's own disc reads and loading cannot starve the output.
constexpr std::uint32_t kRate = 48000, kFrames = 256, kQueued = 8;
constexpr std::uint32_t kSpuSize = 2u << 20, kVoices = 48, kStreams = 8;
constexpr std::size_t kDecodedAhead = 24000;  // source samples kept decoded per stream

// The device objects belong to whoever runs: Init before the threads exist, then the mixing thread alone.
CreateFn g_create = nullptr;
IXAudio2* g_xa = nullptr;
IXAudio2MasteringVoice* g_master = nullptr;
IXAudio2SourceVoice* g_out = nullptr;
std::wstring g_openedOn;  // the default device when the output was opened
HANDLE g_event = nullptr;
std::atomic<bool> g_running{false};           // the mixer runs (with or without an output)
std::atomic<const char*> g_lost{nullptr};     // set by the device's callbacks: why the output has to be opened again
std::atomic<std::uint64_t> g_ended{0};        // buffers the device has finished
audiorec::Output g_output;
audiorec::Simulated g_simulated;
std::uint64_t g_startMs = 0;
LogFn g_log = nullptr;
char g_error[128] = "";
std::thread g_thread, g_feeder;
std::atomic<bool> g_quit{false};
std::mutex g_mutex;
std::condition_variable g_feed;  // wakes the feeder (a stream started, was queued or ran low)
std::vector<std::uint8_t> g_spu(kSpuSize);

int DecodeBlock(const std::uint8_t* blk, int hist[2], std::int16_t* out, std::size_t stride) {  // returns the flags byte
  static const int kF0[5] = {0, 60, 115, 98, 122}, kF1[5] = {0, 0, -52, -55, -60};
  const int pred = std::min(blk[0] >> 4, 4), shift = blk[0] & 15;
  for (int i = 0; i < 28; ++i) {
    const int nib = (blk[2 + i / 2] >> ((i & 1) * 4)) & 15;
    int s = shift > 12 ? 0 : static_cast<std::int16_t>(static_cast<std::uint16_t>(nib << 12)) >> shift;
    s += (hist[0] * kF0[pred] + hist[1] * kF1[pred] + 32) >> 6;
    s = std::clamp(s, -32768, 32767);
    hist[1] = hist[0];
    hist[0] = s;
    out[static_cast<std::size_t>(i) * stride] = static_cast<std::int16_t>(s);
  }
  return blk[1];
}

float Vol(std::uint16_t v) { return static_cast<float>(std::min<std::uint16_t>(v & 0x7FFF, 0x3FFF)) / 16383.0f; }

struct Voice {
  bool on = false, release = false, last = false;
  std::uint32_t start = 0, addr = 0, block = 0, loop = 0, pitch = 0x1000, frac = 0;
  int hist[2] = {}, pos = 28, s0 = 0, s1 = 0;
  std::int16_t pcm[28] = {};
  float left = 0, right = 0, env = 0;
  float outL = 0, outR = 0, tailL = 0, tailR = 0;  // last output; at a key on the old output fades out (~2 ms), no click
  int Next() {  // next source sample; clears `on` after the last block
    if (pos == 28) {
      if (last) {
        on = false;
        return 0;
      }
      block = addr & (kSpuSize - 16);
      const int flags = DecodeBlock(g_spu.data() + block, hist, pcm, 1);
      if (flags & 4) loop = block;
      if (flags & 1) {
        if (flags & 2) addr = loop;
        else last = true;
      } else {
        addr = block + 16;
      }
      pos = 0;
    }
    return pcm[pos++];
  }
} g_voice[kVoices];

struct Stream {
  bool on = false, eof = false, paused = false;  // paused: the game set its voices' pitch to 0 (the pause menu)
  Reader read = nullptr;
  int channels = 2;
  std::uint64_t start = 0, generation = 0, played = 0;
  std::uint32_t bytes = 0, pos = 0, interleave = 0x8000, pitch = 0x1000, frac = 0;
  std::deque<std::pair<std::uint64_t, std::uint32_t>> queue;
  int hist[2][2] = {}, s0[2] = {}, s1[2] = {};
  std::vector<std::int16_t> pcm[2];
  std::size_t rd = 0;
  float left = 1, right = 1, wantLeft = 1, wantRight = 1;  // volumes move to the wanted ones over ~20 ms (StreamVolume)
  std::size_t Available() const { return pcm[0].size() - rd; }
} g_stream[kStreams];

// Reads and decodes the next part of a stream (called with the lock held; releases it while reading the disc).
void Refill(std::unique_lock<std::mutex>& lock, int id, std::vector<std::uint8_t>& raw) {
  Stream& s = g_stream[id];
  if (s.pos >= s.bytes) {
    if (s.queue.empty()) {
      s.eof = true;
      return;
    }
    s.start = s.queue.front().first;
    s.bytes = s.queue.front().second;
    s.queue.pop_front();
    s.pos = 0;
    std::memset(s.hist, 0, sizeof s.hist);
  }
  const std::uint32_t per = s.channels == 2 ? s.interleave : 0x4000;
  const std::uint32_t n = std::min(per * static_cast<std::uint32_t>(s.channels), s.bytes - s.pos) & ~15u;
  if (n == 0) {
    s.pos = s.bytes;
    return;
  }
  raw.resize(n);
  const Reader read = s.read;
  const std::uint64_t at = s.start + s.pos, generation = s.generation;
  lock.unlock();
  const bool ok = read && read(at, raw.data(), n);
  lock.lock();
  if (s.generation != generation || !s.on) return;  // replaced or stopped while reading
  s.pos += n;
  if (!ok) {
    s.eof = true;
    return;
  }
  const std::uint32_t half = s.channels == 2 ? n / 2 : n;
  const std::size_t blocks = half / 16;
  if (s.rd > 0) {
    for (int c = 0; c < s.channels; ++c) s.pcm[c].erase(s.pcm[c].begin(), s.pcm[c].begin() + static_cast<std::ptrdiff_t>(s.rd));
    s.rd = 0;
  }
  for (int c = 0; c < s.channels; ++c) {
    const std::size_t base = s.pcm[c].size();
    s.pcm[c].resize(base + blocks * 28);
    std::size_t b = 0;
    for (; b < blocks; ++b) {
      const int flags = DecodeBlock(raw.data() + c * half + b * 16, s.hist[c], s.pcm[c].data() + base + b * 28, 1);
      if ((flags & 3) == 1) {  // end of data
        ++b;
        s.pos = s.bytes;
        s.queue.clear();
        break;
      }
    }
    s.pcm[c].resize(base + b * 28);
  }
  if (s.channels == 2) {  // keep both channels the same length
    const std::size_t m = std::min(s.pcm[0].size(), s.pcm[1].size());
    s.pcm[0].resize(m);
    s.pcm[1].resize(m);
  }
}

// Volume sliders (audio_gain.h): Master x one gain per class, percent 0..100, set from any thread. Classes by source:
//   effects = the SPU2 voices (sound memory banks), music = disc stream 0 (the soundtrack AND the AVI movies' sound: a movie is the
//   soundtrack of a cut scene, so it follows Music), radio = disc stream 2 (the speech / radio channel: police radio, narrator).
// Each class's gain moves linearly over one buffer (~5 ms) from where the last buffer ended: no zipper noise.
enum Class { kEffects, kMusic, kRadio };
std::atomic<int> g_percent[4] = {audiogain::kDefault, audiogain::kDefault, audiogain::kDefault, audiogain::kDefault};  // Volumes order
float g_classGain[3] = {1, 1, 1};  // the gain at the end of the last buffer (Mix only)
bool g_classGainKnown = false;

void Mix(float* out) {  // kFrames stereo frames, lock held
  std::memset(out, 0, sizeof(float) * kFrames * 2);
  const float master = audiogain::GainFromPercent(g_percent[0]);
  const float target[3] = {master * audiogain::GainFromPercent(g_percent[2]), master * audiogain::GainFromPercent(g_percent[1]),
                           master * audiogain::GainFromPercent(g_percent[3])};
  if (!g_classGainKnown) {  // the first buffer starts at the wanted gain
    std::copy(target, target + 3, g_classGain);
    g_classGainKnown = true;
  }
  const float from[3] = {g_classGain[0], g_classGain[1], g_classGain[2]};
  std::copy(target, target + 3, g_classGain);
  // development: HP2_AUDIO_ONLY=voices (sound effects) or =streams (music and speech) mixes only that part
  static const char* only = std::getenv("HP2_AUDIO_ONLY");
  static const bool noVoices = only && std::strcmp(only, "streams") == 0, noStreams = only && std::strcmp(only, "voices") == 0;
  for (Voice& v : g_voice) {
    if (noVoices) break;
    if (v.tailL != 0 || v.tailR != 0) {
      for (std::uint32_t f = 0; f < kFrames; ++f) {
        const float gfx = audiogain::RampAt(from[kEffects], target[kEffects], f, kFrames);
        out[f * 2] += v.tailL * gfx;
        out[f * 2 + 1] += v.tailR * gfx;
        v.tailL *= 0.97f;
        v.tailR *= 0.97f;
      }
      if (std::fabs(v.tailL) + std::fabs(v.tailR) < 1e-5f) v.tailL = v.tailR = 0;
    }
    if (!v.on) continue;
    for (std::uint32_t f = 0; f < kFrames && v.on; ++f) {
      v.frac += v.pitch;
      while (v.frac >= 0x1000 && v.on) {
        v.frac -= 0x1000;
        v.s0 = v.s1;
        v.s1 = v.Next();
      }
      const float s = (static_cast<float>(v.s0) + static_cast<float>(v.s1 - v.s0) * static_cast<float>(v.frac) / 4096.0f) / 32768.0f;
      if (v.release) {
        v.env -= 1.0f / (kRate * 0.03f);  // 30 ms release
        if (v.env <= 0) {
          v.on = false;
          break;
        }
      } else if (v.env < 1.0f) {
        v.env = std::min(1.0f, v.env + 1.0f / 64.0f);  // no click at key on
      }
      v.outL = s * v.left * v.env;
      v.outR = s * v.right * v.env;
      const float gfx = audiogain::RampAt(from[kEffects], target[kEffects], f, kFrames);
      out[f * 2] += v.outL * gfx;
      out[f * 2 + 1] += v.outR * gfx;
    }
    if (!v.on) v.outL = v.outR = 0;
  }
  for (int id = 0; id < static_cast<int>(kStreams); ++id) {
    Stream& s = g_stream[id];
    const int cls = id == 2 ? kRadio : kMusic;
    if (!s.on || s.paused) continue;
    if (!s.eof && s.Available() < kDecodedAhead / 2) g_feed.notify_one();
    if (!s.eof && s.Available() == 0) perf::Add(perf::g.audioStarve, 1);  // (stutter.log: the feeder is late)
    for (std::uint32_t f = 0; f < kFrames; ++f) {
      if (s.Available() > 0) s.frac += s.pitch;  // starved (the feeder is late): hold the last sample, no jump later
      while (s.frac >= 0x1000 && s.Available() > 0) {
        s.frac -= 0x1000;
        for (int c = 0; c < s.channels; ++c) {
          s.s0[c] = s.s1[c];
          s.s1[c] = s.pcm[c][s.rd];
        }
        ++s.rd;
        ++s.played;
      }
      s.frac = std::min<std::uint32_t>(s.frac, 0x1000);
      if (s.Available() == 0 && s.eof) {
        s.on = false;
        break;
      }
      float o[2];
      for (int c = 0; c < s.channels; ++c)
        o[c] = (static_cast<float>(s.s0[c]) + static_cast<float>(s.s1[c] - s.s0[c]) * static_cast<float>(s.frac) / 4096.0f) / 32768.0f;
      if (s.channels == 1) o[1] = o[0];
      if (noStreams) continue;  // still played at its rate, so the game sees it end on time
      constexpr float kStep = 1.0f / 1024.0f;
      if (s.left != s.wantLeft) s.left = s.left < s.wantLeft ? std::min(s.left + kStep, s.wantLeft) : std::max(s.left - kStep, s.wantLeft);
      if (s.right != s.wantRight)
        s.right = s.right < s.wantRight ? std::min(s.right + kStep, s.wantRight) : std::max(s.right - kStep, s.wantRight);
      const float gc = audiogain::RampAt(from[cls], target[cls], f, kFrames);
      out[f * 2] += o[0] * s.left * gc;
      out[f * 2 + 1] += o[1] * s.right * gc;
    }
  }
}

class Callback : public IXAudio2VoiceCallback {
 public:
  void STDMETHODCALLTYPE OnVoiceProcessingPassStart(UINT32) noexcept override {}
  void STDMETHODCALLTYPE OnVoiceProcessingPassEnd() noexcept override {}
  void STDMETHODCALLTYPE OnStreamEnd() noexcept override {}
  void STDMETHODCALLTYPE OnBufferStart(void*) noexcept override {}
  void STDMETHODCALLTYPE OnBufferEnd(void*) noexcept override {
    ++g_ended;
    SetEvent(g_event);
  }
  void STDMETHODCALLTYPE OnLoopEnd(void*) noexcept override {}
  void STDMETHODCALLTYPE OnVoiceError(void*, HRESULT) noexcept override {
    g_lost = "the output voice failed";
    SetEvent(g_event);
  }
} g_callback;

class EngineCallback : public IXAudio2EngineCallback {
 public:
  void STDMETHODCALLTYPE OnProcessingPassStart() noexcept override {}
  void STDMETHODCALLTYPE OnProcessingPassEnd() noexcept override {}
  void STDMETHODCALLTYPE OnCriticalError(HRESULT) noexcept override {  // the device is gone
    g_lost = "the device was lost";
    SetEvent(g_event);
  }
} g_engineCallback;

void Note(const char* format, ...) {
  if (!g_log) return;
  char line[256];
  va_list args;
  va_start(args, format);
  vsnprintf(line, sizeof line, format, args);
  va_end(args);
  g_log(line);
}

// The clock of the recorder's lines, for the output's close and open lines; empty while the stall record is off. Notes the event
// for the watcher too. No device name: this code holds only an endpoint id, and none goes into a log.
std::string Stamp(stall::Event event) {
  if (!stall::g_on) return {};
  stall::NoteEvent(event);
  SYSTEMTIME st;
  GetLocalTime(&st);
  return stall::ClockText(st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
}

std::wstring DefaultDevice() {  // "" when there is none or it cannot be asked
  std::wstring id;
  IMMDeviceEnumerator* all = nullptr;
  if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&all))))
    return id;
  IMMDevice* device = nullptr;
  if (SUCCEEDED(all->GetDefaultAudioEndpoint(eRender, eConsole, &device))) {
    LPWSTR text = nullptr;
    if (SUCCEEDED(device->GetId(&text))) {
      id = text;
      CoTaskMemFree(text);
    }
    device->Release();
  }
  all->Release();
  return id;
}

void CloseDevice() {
  if (g_out) g_out->DestroyVoice();
  g_out = nullptr;
  if (g_master) g_master->DestroyVoice();
  g_master = nullptr;
  if (g_xa) {
    g_xa->UnregisterForCallbacks(&g_engineCallback);
    g_xa->Release();
  }
  g_xa = nullptr;
}

bool OpenDevice() {  // false: g_error says why, nothing is left open
  const auto failed = [](const char* what, HRESULT hr) {
    snprintf(g_error, sizeof g_error, "%s failed (%08lX)", what, static_cast<unsigned long>(hr));
    CloseDevice();
    return false;
  };
  g_lost = nullptr;  // (anything reported belongs to the device before)
  HRESULT hr = g_create(&g_xa, 0, XAUDIO2_DEFAULT_PROCESSOR);
  if (FAILED(hr)) return failed("XAudio2Create", hr);
  g_xa->RegisterForCallbacks(&g_engineCallback);
  hr = g_xa->CreateMasteringVoice(&g_master);
  if (FAILED(hr)) return failed("CreateMasteringVoice", hr);
  if (const char* q = std::getenv("HP2_AUDIO_SILENT"); q && *q && *q != '0') g_master->SetVolume(0.0f);  // tests: everything runs, nothing is heard
  WAVEFORMATEX wf = {};
  wf.wFormatTag = WAVE_FORMAT_PCM;
  wf.nChannels = 2;
  wf.nSamplesPerSec = kRate;
  wf.wBitsPerSample = 16;
  wf.nBlockAlign = 4;
  wf.nAvgBytesPerSec = kRate * 4;
  hr = g_xa->CreateSourceVoice(&g_out, &wf, 0, 2.0f, &g_callback);
  if (FAILED(hr)) return failed("CreateSourceVoice", hr);
  hr = g_out->Start();
  if (FAILED(hr)) return failed("starting the output", hr);
  g_openedOn = DefaultDevice();
  return true;
}

// One attempt, at most every audiorec::kRetryMs.
bool Attempt(std::uint64_t nowMs) {
  bool ok = false;
  if (g_simulated.Refuses(static_cast<double>(nowMs - g_startMs) / 1000.0))
    snprintf(g_error, sizeof g_error, "no device (simulated, HP2_AUDIO_LOSE_AT)");
  else
    ok = OpenDevice();
  g_output.Attempted(ok, nowMs);
  return ok;
}

std::uint64_t Microseconds() {
  return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

void Feeder() {  // keeps every playing disc stream decoded ahead (Refill releases the lock while it reads the disc)
  hw::NameThread(L"audio-feed");
  std::vector<std::uint8_t> raw;
  std::unique_lock<std::mutex> lock(g_mutex);
  while (!g_quit) {
    bool busy = false;
    for (int id = 0; id < static_cast<int>(kStreams); ++id) {
      Stream& s = g_stream[id];
      if (s.on && !s.eof && s.Available() < kDecodedAhead) {
        Refill(lock, id, raw);
        busy = true;
      }
    }
    if (!busy) g_feed.wait_for(lock, std::chrono::milliseconds(20));
  }
}

// Above 0.9 of full scale the output gain drops at once and recovers over ~0.3 s, so a loud race does not hard-clip.
float g_gain = 1.0f;
void Limit(std::vector<float>& mix) {
  float peak = 0;
  for (const float x : mix) peak = std::max(peak, std::fabs(x));
  const float target = peak * g_gain > 0.9f ? 0.9f / peak : std::min(1.0f, g_gain + static_cast<float>(kFrames) / (kRate * 0.3f));
  const float from = g_gain, step = (target - from) / static_cast<float>(kFrames);
  for (std::uint32_t f = 0; f < kFrames; ++f) {
    const float g = target < from ? target : from + step * static_cast<float>(f);  // attack at once, release ramped
    mix[f * 2] *= g;
    mix[f * 2 + 1] *= g;
  }
  g_gain = target;
}

void Worker() {
  hw::NameThread(L"audio");
  const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  std::vector<std::int16_t> bufs[kQueued + 2];
  for (auto& b : bufs) b.resize(kFrames * 2);
  std::vector<float> mix(kFrames * 2);
  std::size_t next = 0;
  // development: HP2_AUDIO_DUMP=1 writes the mixed output (48 kHz 16-bit stereo, up to 10 minutes) to .cache/native/audio.raw
  FILE* dump = nullptr;
  std::uint64_t dumped = 0;
  if (std::getenv("HP2_AUDIO_DUMP") && fopen_s(&dump, ".cache/native/audio.raw", "wb") != 0) dump = nullptr;
  audiorec::Stall stall;
  audiorec::SilentClock silent;
  std::uint64_t checked = GetTickCount64(), lostAt = checked;
  stall.Reset(checked);
  silent.Start(Microseconds());
  // what the device did in the first two seconds after it came back (for the log: sound, not only an open device)
  std::uint64_t proofAt = 0, proofFrom = 0;
  int proofPeak = 0;
  while (!g_quit) {
    const std::uint64_t now = GetTickCount64();
    if (g_output.Open()) {
      const char* why = g_lost.exchange(nullptr);
      if (g_simulated.LosesNow(static_cast<double>(now - g_startMs) / 1000.0)) why = "simulated loss (HP2_AUDIO_LOSE_AT)";
      if (!why && now - checked >= audiorec::kCheckMs) {
        checked = now;
        if (audiorec::DefaultMoved(g_openedOn, DefaultDevice())) why = "the default output device changed";
      }
      if (why) {
        CloseDevice();  // (what was queued on it is gone with it: no old sound later)
        g_output.Closed();
        lostAt = now;
        proofAt = 0;
        silent.Start(Microseconds());
        const stall::Event event = std::strstr(why, "default") ? stall::Event::AudioDefaultChanged : stall::Event::AudioLost;
        Note("Audio: output closed, %s%s", why, Stamp(event).c_str());
      }
    }
    if (g_output.TryNow(now)) {
      const std::uint64_t before = Microseconds();
      if (Attempt(now)) {
        checked = now;
        stall.Reset(now);
        proofAt = now + 2000;
        proofFrom = g_ended;
        proofPeak = 0;
        Note("Audio: output open again after %.1f s (opening took %.1f ms)%s", static_cast<double>(now - lostAt) / 1000.0,
             static_cast<double>(Microseconds() - before) / 1000.0, Stamp(stall::Event::AudioOpenAgain).c_str());
      }
    }
    if (!g_output.Open()) {
      WaitForSingleObject(g_event, 10);
      for (std::uint32_t due = silent.Due(Microseconds(), kRate, kFrames); due > 0 && !g_quit; --due) {
        std::lock_guard<std::mutex> lock(g_mutex);
        Mix(mix.data());
      }
      continue;
    }
    WaitForSingleObject(g_event, 20);
    bool full = false;
    while (!g_quit) {
      XAUDIO2_VOICE_STATE st{};
      g_out->GetState(&st, XAUDIO2_VOICE_NOSAMPLESPLAYED);
      if (st.BuffersQueued >= kQueued) {
        full = true;
        break;
      }
      {
        std::lock_guard<std::mutex> lock(g_mutex);
        Mix(mix.data());
      }
      Limit(mix);
      std::vector<std::int16_t>& pcm = bufs[next];
      next = (next + 1) % (kQueued + 2);
      for (std::size_t i = 0; i < mix.size(); ++i) pcm[i] = static_cast<std::int16_t>(std::clamp(mix[i], -1.0f, 1.0f) * 32767.0f);
      if (proofAt)
        for (const std::int16_t x : pcm) proofPeak = std::max(proofPeak, std::abs(static_cast<int>(x)));
      if (dump && dumped < static_cast<std::uint64_t>(kRate) * 600) {
        fwrite(pcm.data(), 4, kFrames, dump);
        dumped += kFrames;
        if (dumped % (kRate * 5) < kFrames) fflush(dump);
      }
      XAUDIO2_BUFFER xb = {};
      xb.AudioBytes = kFrames * 4;
      xb.pAudioData = reinterpret_cast<const BYTE*>(pcm.data());
      if (FAILED(g_out->SubmitSourceBuffer(&xb))) {
        g_lost = "the output refused a buffer";
        break;
      }
    }
    if (stall.Dead(full, g_ended, GetTickCount64())) g_lost = "the device stopped taking sound";
    if (proofAt && now >= proofAt) {
      proofAt = 0;
      Note("Audio: 2 s after reopening the device had played %llu buffers, peak %d of 32767",
           static_cast<unsigned long long>(g_ended - proofFrom), proofPeak);
    }
  }
  CloseDevice();  // here, while the buffers it may still be reading exist
  g_output.Closed();
  if (dump) fclose(dump);
  if (SUCCEEDED(com)) CoUninitialize();
}

// A process that ends without Shutdown (an error path) must not find the threads still running.
struct AtExit {
  ~AtExit() { Shutdown(); }
} g_atExit;

}  // namespace

Volumes LoadVolumes() { return audioini::Load(userdata::IniPath().wstring()); }
void SaveVolumes(const Volumes& v) { audioini::Save(userdata::IniPath().wstring(), v); }

void SetVolumes(const Volumes& v) {
  g_percent[0] = audiogain::Clamp(v.master);
  g_percent[1] = audiogain::Clamp(v.music);
  g_percent[2] = audiogain::Clamp(v.effects);
  g_percent[3] = audiogain::Clamp(v.radio);
}

const char* LastError() { return g_error; }
void SetLog(LogFn log) { g_log = log; }

bool Init() {
  if (g_running) return true;
  SetVolumes(LoadVolumes());
  HMODULE dll = LoadLibraryW(L"xaudio2_9.dll");
  if (!dll) dll = LoadLibraryW(L"xaudio2_8.dll");
  g_create = dll ? reinterpret_cast<CreateFn>(reinterpret_cast<void*>(GetProcAddress(dll, "XAudio2Create"))) : nullptr;
  if (!g_create) {
    snprintf(g_error, sizeof g_error, "XAudio2 DLL or XAudio2Create missing (error %lu)", GetLastError());
    return false;
  }
  CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  g_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  g_simulated = audiorec::Simulated::Parse(std::getenv("HP2_AUDIO_LOSE_AT"));
  g_startMs = GetTickCount64();
  g_output = {};
  if (!Attempt(g_startMs)) Note("Audio: no output (%s), trying again every 2 s", g_error);
  g_simulated.lost = g_simulated.Refuses(0);  // (started without one: there is nothing to lose later)
  g_quit = false;
  g_running = true;
  g_thread = std::thread(Worker);
  g_feeder = std::thread(Feeder);
  return true;
}

void Shutdown() {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_quit = true;
  }
  g_feed.notify_all();
  if (g_event) SetEvent(g_event);
  if (g_thread.joinable()) g_thread.join();
  if (g_feeder.joinable()) g_feeder.join();
  g_running = false;
  if (g_event) CloseHandle(g_event);
  g_event = nullptr;
}

bool Available() { return g_running; }

void SpuWrite(std::uint32_t address, const void* data, std::uint32_t bytes) {
  std::lock_guard<std::mutex> lock(g_mutex);
  address &= kSpuSize - 1;
  bytes = std::min(bytes, kSpuSize - address);
  std::memcpy(g_spu.data() + address, data, bytes);
  if (std::getenv("HP2_SPU_DUMP")) {  // development: the sound memory after every bank load
    FILE* f = nullptr;
    if (fopen_s(&f, ".cache/native/spu.bin", "wb") == 0 && f) {
      fwrite(g_spu.data(), 1, g_spu.size(), f);
      fclose(f);
    }
  }
}

void VoiceSetup(int voice, std::uint32_t address, std::uint16_t pitch, std::uint16_t left, std::uint16_t right) {
  if (voice < 0 || voice >= static_cast<int>(kVoices)) return;
  std::lock_guard<std::mutex> lock(g_mutex);
  Voice& v = g_voice[voice];
  v.start = address & (kSpuSize - 16);
  v.pitch = std::min<std::uint32_t>(pitch, 0x3FFF);
  v.left = Vol(left);
  v.right = Vol(right);
}

void VoiceKeyOn(int voice) {
  if (voice < 0 || voice >= static_cast<int>(kVoices) || !g_running) return;
  std::lock_guard<std::mutex> lock(g_mutex);
  Voice& v = g_voice[voice];
  if (v.on) {
    v.tailL += v.outL;
    v.tailR += v.outR;
  }
  v.outL = v.outR = 0;
  v.on = true;
  v.release = v.last = false;
  v.addr = v.loop = v.block = v.start;
  v.frac = 0;
  v.pos = 28;
  v.hist[0] = v.hist[1] = v.s0 = v.s1 = 0;
  v.env = 0;
}

void VoiceKeyOff(int voice) {
  if (voice < 0 || voice >= static_cast<int>(kVoices)) return;
  std::lock_guard<std::mutex> lock(g_mutex);
  g_voice[voice].release = true;
}

void VoicePitch(int voice, std::uint16_t pitch) {
  if (voice < 0 || voice >= static_cast<int>(kVoices)) return;
  std::lock_guard<std::mutex> lock(g_mutex);
  g_voice[voice].pitch = std::min<std::uint32_t>(pitch, 0x3FFF);
}

void VoiceVolume(int voice, std::uint16_t left, std::uint16_t right) {
  if (voice < 0 || voice >= static_cast<int>(kVoices)) return;
  std::lock_guard<std::mutex> lock(g_mutex);
  g_voice[voice].left = Vol(left);
  g_voice[voice].right = Vol(right);
}

bool VoicePlaying(int voice, std::uint32_t* address, std::uint32_t* start) {
  if (voice < 0 || voice >= static_cast<int>(kVoices)) return false;
  std::lock_guard<std::mutex> lock(g_mutex);
  const Voice& v = g_voice[voice];
  if (address) *address = v.block;
  if (start) *start = v.start;
  return v.on;
}

void StreamStart(int stream, Reader read, std::uint64_t start, std::uint32_t bytes, int channels, std::uint32_t interleave,
                 std::uint16_t pitch, std::uint16_t left, std::uint16_t right) {
  if (stream < 0 || stream >= static_cast<int>(kStreams) || !g_running) return;
  std::lock_guard<std::mutex> lock(g_mutex);
  Stream& s = g_stream[stream];
  s.on = true;
  s.eof = false;
  s.read = read;
  s.start = start;
  s.bytes = bytes;
  s.pos = 0;
  s.channels = channels == 1 ? 1 : 2;
  s.interleave = std::clamp<std::uint32_t>(interleave & ~15u, 0x800, 0x40000);
  s.pitch = std::clamp<std::uint32_t>(pitch, 0x100, 0x3FFF);
  s.paused = false;
  s.frac = 0;
  s.left = s.wantLeft = Vol(left);
  s.right = s.wantRight = Vol(right);
  s.queue.clear();
  std::memset(s.hist, 0, sizeof s.hist);
  s.s0[0] = s.s0[1] = s.s1[0] = s.s1[1] = 0;
  s.pcm[0].clear();
  s.pcm[1].clear();
  s.rd = 0;
  s.played = 0;
  ++s.generation;
  g_feed.notify_one();
}

void StreamQueue(int stream, std::uint64_t start, std::uint32_t bytes) {
  if (stream < 0 || stream >= static_cast<int>(kStreams)) return;
  std::lock_guard<std::mutex> lock(g_mutex);
  Stream& s = g_stream[stream];
  if (!s.on) return;
  s.queue.emplace_back(start, bytes);
  s.eof = false;
  g_feed.notify_one();
}

void StreamVolume(int stream, int left, int right) {
  if (stream < 0 || stream >= static_cast<int>(kStreams)) return;
  std::lock_guard<std::mutex> lock(g_mutex);
  Stream& s = g_stream[stream];
  if (left >= 0) s.wantLeft = Vol(static_cast<std::uint16_t>(left));
  if (right >= 0) s.wantRight = Vol(static_cast<std::uint16_t>(right));
}

void StreamPitch(int stream, std::uint16_t pitch) {
  if (stream < 0 || stream >= static_cast<int>(kStreams)) return;
  std::lock_guard<std::mutex> lock(g_mutex);
  Stream& s = g_stream[stream];
  s.paused = pitch == 0;  // the voices stop where they are (as on the console): the music resumes from there
  if (pitch) s.pitch = std::clamp<std::uint32_t>(pitch, 0x100, 0x3FFF);
}

void StreamStop(int stream) {
  if (stream < 0 || stream >= static_cast<int>(kStreams)) return;
  std::lock_guard<std::mutex> lock(g_mutex);
  g_stream[stream].on = false;
  g_stream[stream].queue.clear();
  ++g_stream[stream].generation;
}

bool StreamPlaying(int stream) {
  if (stream < 0 || stream >= static_cast<int>(kStreams)) return false;
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_stream[stream].on;
}

std::uint64_t StreamFramesPlayed(int stream) {
  if (stream < 0 || stream >= static_cast<int>(kStreams)) return 0;
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_stream[stream].played;
}

}  // namespace audio
