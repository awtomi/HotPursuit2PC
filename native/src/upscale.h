// Classic image upscaling for texture packs (ADR 0018, hp2-texup): no models, no downloads.
#pragma once
#include <cstdint>
#include <vector>

namespace texup {

enum class Filter { Nearest, Lanczos };

// BGRA texels with straight alpha (as texture_pack's files hold them), w x h, enlarged `scale` times each way.
// Lanczos (3 lobes, edges clamped): colour is interpolated premultiplied by alpha, so transparent texels do not bleed
// their (often black) colour into the edges of cut-outs; where the result is fully transparent the colour is the plain
// interpolation (textures drawn without their alpha still show it). Results are clamped to 0..255 (ringing).
std::vector<std::uint32_t> Upscale(const std::vector<std::uint32_t>& bgra, std::uint32_t w, std::uint32_t h, std::uint32_t scale, Filter filter);

// A visible marker for tests: an opaque magenta frame `thickness` texels wide around the image.
void Mark(std::vector<std::uint32_t>& bgra, std::uint32_t w, std::uint32_t h, std::uint32_t thickness);

}  // namespace texup
