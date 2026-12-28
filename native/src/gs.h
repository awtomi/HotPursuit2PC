// The graphics synthesizer of the native runtime (ADR 0012): our own implementation, written for this project.
// Local memory, the host-to-local image transfer, a software rasteriser for the GS primitives and a window that
// shows the display buffer. (The hardware layout tables of the GS memory are facts of the console; the code is ours.)
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace gs {

void Reset();
// A GS register write (GIF A+D, REGLIST, or a PACKED register converted to its register number).
void RegWrite(std::uint32_t reg, std::uint64_t value);
// PACKED ST: S, T and Q as raw float bits.
void StQ(std::uint32_t s, std::uint32_t t, std::uint32_t q);
// PACKED RGBA: the colour (R | G<<8 | B<<16 | A<<24) only; Q keeps the last latched value (unlike an RGBAQ register write).
void RgbaPacked(std::uint32_t rgba);
// Image data of a host-to-local transfer (GIF IMAGE tag or HWREG): whole quadwords.
void ImageData(const std::uint8_t* data, std::size_t bytes);
// Complete GIF path-1 packets (VU1 XGKICK, no IMAGE tags, no transfer/event registers): queued raw and decoded on the GS thread.
void GifPacket(const std::uint8_t* qwords, std::size_t count);
// Privileged registers (PMODE, SMODE2, DISPFB1/2, DISPLAY1/2, BGCOLOR...), address 0x12000000 + offset.
// Privileged registers: `size` is the access width in bytes (4 or 8); a 32-bit write changes only its half of the register.
void PrivWrite(std::uint32_t address, std::uint64_t value, std::uint32_t size);
// GS_CSR (0x12001000) and GS_IMR (0x12001010) reads; `field` = current field bit (0/1).
std::uint64_t PrivRead(std::uint32_t address, std::uint32_t field);
// Vertical blank start: sets CSR.VSINT.
void VBlankStart();
// Called when CSR.SIGNAL or CSR.FINISH is raised and not masked in GS_IMR (the host raises INTC cause 0, GS).
void SetInterruptCallback(void (*callback)());
// Vertical blank: show the display buffer.
void Present();
// The game's current screen name, in order with the drawing commands: what is queued after it is laid out under `name`
// (gpu::SetScreenName on the thread that draws). `drawing`: a drawing DMA is about to be queued (else: the refresh).
// Game thread. True when the name was handed on (screenstate::LastName).
bool ScreenName(const char* name, bool drawing);
bool WindowClosed();
void Shutdown();
// Diagnostic: the last GS event-register activity (F FINISH write, W CSR write, R CSR read, M IMR), oldest first.
std::string CsrTraceText();
// Diagnostic: the frame buffers that received the most pixels since the last call (by FBP), PMODE and DISPFB1/2.
std::string TargetsText();
// Diagnostic: log every large primitive (rectangle >= 2048 px) while on; the text collected so far.
void SetPrimLog(bool on);
// Diagnostic: a buffer of GS memory (base page = FBP, width in 64-pixel units) written as a BMP file.
bool DumpPage(std::uint32_t page, std::uint32_t fbw, std::uint32_t w, std::uint32_t h, std::uint32_t psm, const char* path);
std::string PrimLogText();  // before leaving main: closes the window, joins its thread
bool WindowFocused();
// Closing (close_ask.h, E6): the game thread says whether progress is at risk; RequestUserClose acts as the title bar's X (tests).
void SetProgressAtRisk(bool atRisk);
void RequestUserClose();
#ifdef HP2_AUTOPILOT
void TestAltEnter();  // Alt+Enter's message, posted to the game's own window only
#endif
const char* TakeDisplayLine();  // test runs (HP2_DISPLAY): the "display: monitor ..." log line, once; else nullptr
// Settings overlay (ADR 0013): while it is open the game gets no pad input. `pressed` = buttons held this vblank in libpad's bit
// order (0x0001 select, 0x0008 start, 0x0010 up, 0x0020 right, 0x0040 down, 0x0080 left, 0x2000 circle, 0x4000 cross).
bool OverlayVisible();
bool TakeEscape();  // an Esc key press (no auto-repeat) happened since the last call
void OverlayPad(std::uint16_t pressed);
// Opens the graphics settings (from the game's Options > Display menu); no effect if already open.
void OpenSettings();
// A settings-menu input (ui::Input value) read from the raw controller; independent of the controller layout.
void MenuPad(int input);
// A local-to-host transfer (TRXDIR 1) read by the game's DMA (VIF1, direction "to memory"): the next `bytes` of the
// rectangle, after the GS has drawn everything queued before it; the rest (if any) zeros. Returns the bytes taken.
std::size_t LocalToHost(std::uint8_t* out, std::size_t bytes);
// The game's thread: CPU cycles it has waited for the GS thread so far (a full queue, a refresh, a flush).
std::uint64_t GameWaitCycles();
// The Aspect ratio setting is 16:9: the runtime keeps the game's widescreen patches written (ADR 0015). Any thread.
bool Widescreen();
// The Frame rate setting is 60: the runtime keeps the game's 60 fps patch written (ADR 0015). Any thread; applies at once.
bool FrameRate60();
// Dynamic resolution guard (perf round 3, L12; main.cpp decides once per second): the GPU renderer steps its internal resolution
// down at its next frame. DrawScale: the scale it draws at (0: not on the GPU). AutoResolution: the setting (auto_resolution).
void RequestResolutionStepDown();
void RequestResolutionStepUp();  // one level back up (never above the chosen one)
int DrawScale();
bool AutoResolution();
// Tests (HP2_LOWRES_DUST_WINDOWS): overrides the low-resolution dust setting (-1: the setting).
void OverrideLowResDust(int on);
// The game draws its picture for 16:9 (the widescreen patches are in place, decided at start): the window shows it at 16:9.
void SetWidePicture(bool wide);
// A full-screen movie plays (its sound started): at 16:9 the window enlarges the picture 4/3 so the movie, drawn by the
// game at 3/4 width like its menus, fills the screen's width at its own shape.
void SetFullScreenMovie(int movie, std::uint32_t sector = 0);  // the movie's number (each new movie another), 0 none; sector: its AVI's first sector on the disc (movie_fit.h)
// Development: writes the last presented frame as a BMP file (kept out of git: .cache).
bool DumpFrame(const char* path);
// Development: the next picture the window shows (post-processing and settings menu included) as a BMP file.
void RequestWindowShot(const char* path);

// Tests (run with HP2_GS_ASYNC=0: register writes act at once on the calling thread).
// The 4 MiB of GS local memory.
const std::uint8_t* TestLocalMemory(std::size_t* size);
void TestSetClutMemo(int mode);  // palette snapshots: 1 on, 0 off, -1 as the environment says
std::uint64_t TestClutState(std::uint32_t* clut256, bool* c16);  // the palette buffer and its version
void TestLoadLocalMemory(const std::uint8_t* data, std::size_t size);  // replaces the local memory's contents
// Image uploads: 1 per-pixel path (as HP2_UPLOAD_SLOW=1), 0 the block path, -1 as the environment says.
void TestSetUploadSlow(int mode);
// The decoded texels of a texture as the game would set it up (TEX0 with CLD, TEXA); the buffer is shared with the cache.
std::shared_ptr<const std::uint32_t[]> TestDecodeTexture(std::uint64_t tex0, std::uint64_t texa);
// The texture the GPU renderer's per-primitive memo answers for (TME on): tests that a write into local memory shows in the next answer.
std::shared_ptr<const std::uint32_t[]> TestGpuTexture(std::uint64_t tex0, std::uint64_t texa);

struct Stats {
  std::uint64_t triangles = 0, sprites = 0, lines = 0, points = 0, pixels = 0, textured = 0, transfers = 0, transferBytes = 0, frames = 0;
  std::uint64_t unsupported = 0;
  // time spent (QPC ticks) drawing primitives, decoding textures (and how many), reading out the display, transfers
  std::uint64_t drawTicks = 0, textureTicks = 0, textureDecodes = 0, presentTicks = 0, transferTicks = 0;
  std::uint64_t waitTicks = 0;  // the GS thread waiting for the band workers (display read-out, render-to-texture, uploads)
  // ... by reason: texture (render to texture), upload, palette, display read-out, full barrier; time and number of waits
  std::uint64_t waitByReason[5] = {}, waitsByReason[5] = {};
  std::uint64_t shaded = 0;  // pixels shaded (written or rejected by the depth/alpha tests)
  std::uint64_t directTextures = 0;  // buffer copies that read GS memory directly (no wait, no decode)
  std::uint64_t skippedDepthFog = 0;  // 1 once the race's depth-fog pass has been skipped
  // Counters for rarely used GS state (summarised at the end of the log):
  std::uint64_t depthFogSprites = 0;      // R5: every sprite the depth-fog rule skipped ...
  std::uint64_t depthFogKinds[8] = {};    // ... and the distinct (CLUT base << 32 | ALPHA) among them, the first eight
  std::uint32_t depthFogKindCount = 0;
  std::uint64_t highlight2Prims = 0;      // R6: textured triangles / sprites with TFX = HIGHLIGHT2 and TCC = 1
  std::uint64_t foggedPrims = 0;          // N2: triangles / sprites with PRIM.FGE (vertex fog, not drawn)
  std::uint64_t flips = 0;            // changes of DISPFB1: frames the game finished
  std::uint64_t textureStale = 0, textureSame = 0;  // cached textures whose pages changed; of those, same bytes (not decoded)
};
const Stats& GetStats();
// Prefer this window size (client area); 0 = the game's own display size.
void SetWindowScale(int percent);
// Development (HP2_GS_FILLTEST=1): full-screen textured triangles through the whole GS path; million pixels per second.
double FillTest(int quads, bool linear, bool blend);
// Development (HP2_LOG_WAITS=1): texture read-backs that waited long for the band workers.
std::string WaitNotes();
// Development (HP2_SAMPLE profiler): the GS's own threads, by group ("gs", "workers"), as thread handles.
std::vector<std::pair<std::string, void*>> ProfiledThreads();

}  // namespace gs
