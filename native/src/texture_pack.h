// Texture packs (ADR 0018): the GPU renderer's textures identified by a hash of their decoded texels, written to a folder
// (dump mode) and replaced at run time by higher-resolution images from another folder. Folders, next to the executable
// (or under HP2_TEX_DIR):
//   textures\dump\     HP2_TEX_DUMP=1 (developers only; the player's "Collect" is gone, ADR 0026): every texture the game uses, once, as <hash>-<w>x<h>.png
//   textures\disc\     the 1x originals the launcher extracts from the player's disc (hp2-texup --extract), same names
//   textures\replace\  replacements (any sub-folders): <hash>[anything].png, the texture's size times 1, 2, 4, 8 or 16;
//                      replace\disc\ made from the disc by the launcher, replace\auto\ made while playing (real-time method)
// [textures] hd_method (disc | realtime | hybrid, HP2_HD_METHOD): which of those folders the game reads, and whether it makes
// replacements for unknown textures itself while playing (ADR 0026).
// Files hold the GS's texels as they are decoded (RGBA, palette applied) except alpha: the GS's 0..128 (128 = opaque) is
// stored doubled (0..255) so that image editors and upscalers see ordinary transparency, and halved again on loading.
// Nothing of the game leaves the player's PC: dumps and packs are made there from their own disc.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace texcache {
class Reader;  // tex_cache.h
}

namespace texpack {

// An image as the GPU receives it: RGBA texels (GS alpha scale) of every mip level, level 0 first.
struct Image {
  std::uint32_t w = 0, h = 0;  // level 0
  std::uint32_t scale = 1;     // level 0 is the texture's size times this (a power of two)
  std::uint32_t levels = 1;    // level n is (w >> n) x (h >> n); the last one has the texture's own size
  std::uint32_t format = 0;    // 0: RGBA texels; 1: BC7 blocks (4 words per 4x4 block, rows of blocks; the prepared cache, ADR 0024)
  std::vector<std::uint32_t> texels;
  // Format 1, a crop picture from the prepared cache: per level, the blocks PadToFull puts beyond the picture (bc7::EncodeEdges),
  // level 0 first. Empty: the last block is repeated.
  std::vector<std::uint32_t> edge;
};

// Hashing is needed (dump mode, or a replacement folder with images). Reads the settings on the first call.
bool Active();
// The texture's identity: its size and decoded texels. Frozen (packs are named by it): a test holds known values.
std::uint64_t Hash(const std::uint32_t* rgba, std::uint32_t w, std::uint32_t h);
// Hash() timed and counted for the statistics (GS thread).
std::uint64_t HashCounted(const std::uint32_t* rgba, std::uint32_t w, std::uint32_t h);
// Dump mode is on (HP2_TEX_DUMP).
bool Dumping();
// Dump mode: called at each use of a texture (`refresh` counts refreshes). Writes it once per hash (on a worker thread;
// the buffer is kept alive until written) when it has been in use for kDumpAfter refreshes: a video's frames (each shown
// for a few refreshes) are not written; a texture the game uploads again and again (the races stream textures through
// the same GS memory every frame) is. True when nothing more is needed for this hash (written, or not dumping).
constexpr std::uint64_t kDumpAfter = 6;
bool Dump(std::uint64_t hash, const std::shared_ptr<const std::uint32_t[]>& rgba, std::uint32_t w, std::uint32_t h, std::uint64_t refresh);
enum class Found { None, Pending, Ready };
// A replacement for the texture: Ready moves it into `out` (the caller uploads and keeps it); Pending: being loaded (ask
// again later); None: no usable replacement. HP2_TEX_SYNC=1 loads on the calling thread (tests: no frames without it).
// `original` (the texture's own texels, w x h RGBA, GS alpha; kept alive by the caller's copy) checks the file against what it
// replaces when it is loaded: see CheckReplacement. A texture smaller than the GS texture it lives in (crop key, below) passes
// its own size as w x h and the GS texture's as padW x padH: the image is then padded to that, repeating its last row and
// column (so that the replacement covers what the GS texture covers; UVs never leave the real picture).
Found Find(std::uint64_t hash, std::uint32_t w, std::uint32_t h, const std::shared_ptr<const std::uint32_t[]>& original,
           std::unique_ptr<Image>& out, std::uint32_t padW = 0, std::uint32_t padH = 0);
// The game's dust / smoke puff sheets (sixteen puffs each; the only two such sheets on the disc, used on every track, tinted by the
// vertex colour). They are drawn magnified, in up to hundreds of layers: a replacement adds no detail and makes heavy dust cost
// several times as much (ADR 0046), so they are always drawn from the game's own texels. Recognised by their texels (the same
// identity replacements are found by), whatever the draw: Has is false, Find answers None and the real-time method makes none.
inline constexpr std::uint64_t kDustSheetHash = 0xF2CF26028A5E2E6Cull;       // 256 x 256
inline constexpr std::uint64_t kSmallDustSheetHash = 0x42023A0B4E5F21BDull;  // 128 x 128
inline bool KeepOriginal(std::uint64_t hash) { return hash == kDustSheetHash || hash == kSmallDustSheetHash; }
// A replacement file exists for the hash (it may still be loading or have failed to load).
bool Has(std::uint64_t hash);
// Glyph list (ADR 0027): hp2-texup writes the hashes of the anti-aliased font / UI-text textures it found to glyphs.txt in the replace
// folder (or one of its sub-folders, or the pack root), one 16-digit hexadecimal hash per line. The renderer draws such textures, with
// or without a replacement, through the sharp text path on screens (HP2_TEXT_SHARP=0 turns that off). Read once at start-up.
bool IsGlyphHash(std::uint64_t hash);
bool AnyGlyphs();
// ADR 0037: ui.txt (written by hp2-texup next to glyphs.txt when the UI and World upscalers differ) lists the textures the UI upscaler made. IsUiHash = glyph or
// listed (the category of the texture for the statistics); AnyUiList: the file was found.
bool IsUiHash(std::uint64_t hash);
bool AnyUiList();
// The hashes of a glyph list's text: one per line, '#' lines and anything that is not a 16-digit hexadecimal number are skipped.
std::vector<std::uint64_t> ParseGlyphList(const std::string& text);

// ---- the three HD methods (ADR 0026) ----
enum class Method { Disc, Realtime, Hybrid };
Method CurrentMethod();  // [textures] hd_method (HP2_HD_METHOD wins); default Disc
// Crop key: many of the disc's textures are smaller than the power-of-two GS texture they are drawn from (the 512x320 car skins
// in 512x512), and the GS hash covers whatever VRAM holds around them. The extractor names such a texture by the hash of just
// its picture (the top-left w x h). FindCropKey: for a GS texture tw x th whose shape some replacement was made for, tries
// each known picture size and returns the one (hash, size, a copy of the cropped texels) that has a replacement.
struct CropKey {
  std::uint64_t hash = 0;
  std::uint32_t w = 0, h = 0;
  std::shared_ptr<const std::uint32_t[]> texels;  // w x h, for the replacement's checks
};
bool FindCropKey(const std::uint32_t* rgba, std::uint32_t tw, std::uint32_t th, CropKey& out);
// Real-time method: the game makes replacements for textures that have none. AutoWanted: on. AutoRequest is asked at each use
// of such a texture (`refresh` counts refreshes); it starts the work once the texture has been in use for kDumpAfter refreshes
// (videos and one-frame images are skipped) and returns true when nothing more is needed (started, or not wanted). The result
// then arrives through Find (Pending, then Ready): at most two such images per refresh.
bool AutoWanted();
bool AutoRequest(std::uint64_t hash, std::uint32_t w, std::uint32_t h, const std::shared_ptr<const std::uint32_t[]>& original, std::uint64_t refresh);
// Pads a replacement (all its levels, RGBA or BC7) to padW x padH texture texels times its scale, repeating the last
// row / column (BC7: the image's edge blocks, which hold them; without those, the last block).
void PadToFull(Image& img, std::uint32_t padW, std::uint32_t padH);
// The F1 menu's HD Textures row, at run time (hd_option.h): enabled=false (Original 1x / Off) finds and makes no replacement, the pack
// on disk is untouched; `scale` (2, 4, 8) sets the real-time upscaler's factor. Returns false when `enabled` could not be honoured: the
// pack's folders were not read at start ([textures] replace=0), so it needs a restart. The GPU renderer drops its copies (gpu::ReloadHd).
bool SetHd(bool enabled, int scale);
bool HdOn();      // HD Textures is 2x / 4x / 8x (hdopt::HdReplacementActive): 1x / Original is false, and then no glyph shader either
bool HdLoaded();  // [textures] replace was on at start (the replacement folders were read)
// Full-screen movies: their frames are textures that change every frame (not dumped, not replaced).
void SetSuspended(bool suspended);
bool Suspended();
// Per-refresh byte budget for the replacements handed to the GPU (all kinds): over it, Find answers Pending (the game draws the
// original meanwhile; the image stays loaded and is taken in a later refresh). 0 = unlimited. HP2_UPLOAD_BUDGET_MB sets the
// start value; SetUploadBudget overrides it. The first image of a refresh always passes (one bigger than the budget still arrives).
void SetUploadBudget(std::uint64_t bytes);
inline bool UploadBudgetAllows(std::uint64_t takenThisFrame, std::uint64_t bytes, std::uint64_t budget) {
  return budget == 0 || takenThisFrame == 0 || takenThisFrame + bytes <= budget;
}
// A refresh ended (the per-refresh maximum of the hashing time).
void FrameEnd();
// "texture pack: ..." since the last call; empty when inactive.
std::string StatsText();

// ---- pure helpers (shared with hp2-texup and the tests) ----
inline std::uint8_t AlphaToFile(std::uint32_t a) { return static_cast<std::uint8_t>(a >= 128 ? 255 : a * 2); }
inline std::uint32_t AlphaFromFile(std::uint32_t a) { return (a + 1) >> 1; }
// The hash at the start of a file name (16 hexadecimal digits); false when the name does not start with one.
bool ParseName(const std::wstring& fileName, std::uint64_t& hash);
std::wstring DumpName(std::uint64_t hash, std::uint32_t w, std::uint32_t h);
// A replacement of iw x ih for a texture of w x h: its scale (1, 2, 4, 8 or 16, the same both ways), or 0 if unusable.
std::uint32_t ReplacementScale(std::uint32_t iw, std::uint32_t ih, std::uint32_t w, std::uint32_t h);
// Level 0 in `img.texels` (img.w x img.h, img.scale set): appends the mip levels down to the texture's own size (2 x 2
// box average, rounded). Colour is weighted by alpha, so that the hidden colour of transparent texels does not reach a
// visible one; where all four alphas are 0 it is the plain mean (textures drawn without alpha show it). `plainColour`: the
// plain mean everywhere (a restored texture: its hidden colour is drawn, and even alpha 1 would else decide the whole block).
void BuildMips(Image& img, bool plainColour = false);

// A replacement (level 0 of `img`) against the texture it replaces (`original`, img.w / img.scale x img.h / img.scale, RGBA,
// GS alpha), each original texel against the average of the img.scale x img.scale it became.
struct ReplacementCheck {
  double alphaDiff = 0;        // mean |alpha| difference, GS units (0..128)
  double hiddenShare = 0;      // share of the original's fully transparent texels
  double hiddenColourDiff = 0; // mean largest colour channel difference over those texels
};
ReplacementCheck CheckReplacement(const Image& img, const std::uint32_t* original);
// The game draws some textures' colour where their alpha is 0: the alpha there is not transparency but a mask kept in the
// frame's alpha for a later layer (the forest's dirt shoulders: dirt colour, alpha = where gravel goes on top). A pack made by an
// upscaler that saw only the visible colour (hp2-texup's model path filled transparent texels from their neighbours) shows a
// flat dark polygon there. Such a replacement - its colour under the original's transparent texels differs by more than
// kHiddenColourLimit on average, over at least kHiddenShareMin of the texture - gets that colour back: every fully transparent
// texel of level 0 takes the original's colour, enlarged bilinearly (its alpha is kept; the visible texels are untouched).
constexpr double kHiddenColourLimit = 12.0;
constexpr double kHiddenShareMin = 1.0 / 32.0;
// A replacement whose alpha is grossly unlike the original's (another texture's picture under this hash) is not used.
constexpr double kAlphaDiffLimit = 24.0;
bool RestoreHiddenColour(Image& img, const std::uint32_t* original);
// A tiling texture (the sky) whose upscaled copy no longer tiles (the upscaler clamps at the edges): per axis, when the original
// wraps smoothly (wrap step <= 1.5 * inner step + 4, and <= 0.4 * the step between lines half the size apart + 2, so that a
// picture whose noisy rows only look alike - a loading-screen photo - keeps its own edges; and its alpha wraps too, so that
// cut-out art touching one edge only - the speedometer - does: texup::AlphaWraps) and the copy does not (wrap step >
// 2 * inner step + 4), the copy's edge
// texels are blended toward the mean of the two opposite edges over min(2 * scale, size / 8) texels. `original` is w x h at 1x,
// `img` is level 0 at img.scale (levels not built yet, or an image of scale 1). A line whose original is fully transparent at one
// edge and at least half opaque at the other (texup::CutAcrossWrap) is not blended. True if anything changed.
bool SeamlessWrap(Image& img, const std::uint32_t* original);
// Whether SeamlessWrap would change `img` (no change made).
bool WrapBroken(const Image& img, const std::uint32_t* original);
// Whether an earlier rule (1: before texcache::kWrapRule2, 2: before kWrapRule3) took the original for tiling along an axis where
// today's does not, or has a line today's rule leaves unblended: a prepared copy made under it may have one edge blended into the other.
bool WrapRuleChanged(const std::uint32_t* original, std::uint32_t w, std::uint32_t h, int rule);
// One replacement's level 0 (in `img`) made ready, the same way on every path (the PNG at run time, the prepared cache, the
// real-time upscaler): checked against `original` (as for CheckReplacement; null: no check, no restore, no wrap), hidden
// colour restored, edges made to tile, then - only with `bleed`, and only if the restore did not run, so that it is not written
// over - the visible colour bled into the transparent texels, then the mips (plain colour means when restored: the hidden colour
// is then the game's own). The cache builder passes `bleed` false: the game draws the colour under alpha 0 of some textures.
// `rejected`: the alpha is unlike the texture's; `img` is unchanged.
struct Prepared {
  ReplacementCheck check;
  bool rejected = false, restored = false, wrapped = false, bled = false;
};
Prepared PrepareReplacement(Image& img, const std::uint32_t* original, bool mayReject = true, bool bleed = true);
// Drops the top `n` levels of an image with its mips built (load-time mip skip, the pack quality setting: a 4x replacement
// becomes 2x for n = 1, a quarter of the memory): w, h, scale and levels follow; the texture's own size level always stays.
void DropTopLevels(Image& img, std::uint32_t n);
// PNG files through the Windows Imaging Component, as BGRA with straight alpha (file alpha 0..255). Thread-safe (each
// call initialises COM for its thread).
// Quarantine: replacement files the runtime skipped because they cannot be used (unreadable PNG, dimensions not matching the hash
// name's texture, damaged prepared entry). Nothing is moved or deleted (the runtime never writes into the texture folders): each
// path is only remembered and reported once ("[quarantine]" in the log). QuarantineAdd is true the first time a path is added.
bool QuarantineAdd(const std::wstring& path, const std::wstring& why);
std::vector<std::wstring> QuarantineList();  // sorted
void QuarantineClear();                      // tests
// Decodes one replacement file for a texture of w x h (no padding): null when unusable (then quarantined). The prepared cache is
// asked first when its entry has this `stamp`: `cache`, or the game's own; stamp 0 matches no entry.
std::unique_ptr<Image> LoadReplacement(std::uint64_t hash, const std::wstring& path, std::uint32_t w, std::uint32_t h, const std::uint32_t* original,
                                       const texcache::Reader* cache = nullptr, std::uint64_t stamp = 0);
bool ReadPng(const std::wstring& path, std::uint32_t& w, std::uint32_t& h, std::vector<std::uint32_t>& bgra);
bool WritePng(const std::wstring& path, std::uint32_t w, std::uint32_t h, const std::vector<std::uint32_t>& bgra);

}  // namespace texpack
