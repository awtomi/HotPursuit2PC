// GS ALPHA register -> D3D11 blend mapping (pure function, extracted from gs_gpu.cpp without behaviour change).
// GS equation: ((A - B) * C >> 7) + D, A/B/D 0 Cs, 1 Cd, 2 zero; C 0 As, 1 Ad, 2 FIX.
#pragma once
#include <cstdint>
#include <d3d11.h>

namespace gsblend {

struct BlendKey {
  std::int32_t blend[4] = {0, 0, 0, 0};  // constant-buffer blend[]: enable, source colour factor, source offset, C selector
  float fix = 0.0f;                      // FIX / 128 (constant buffer blendf[0])
  int misc2 = -1;                        // constant-buffer misc[2]; -1 = leave the existing value alone
  std::uint32_t srcBlend = D3D11_BLEND_ONE;
  std::uint32_t destBlend = D3D11_BLEND_ZERO;
  std::uint32_t op = D3D11_BLEND_OP_ADD;
  int approximations = 0;                // equations the fixed-function blender cannot express exactly (0..2)
};

// abe = PRIM.ABE; alpha = the ALPHA register.
inline BlendKey MapAlpha(bool abe, std::uint64_t alpha) {
  BlendKey k;
  if (!abe) return k;
  using u32 = std::uint32_t;
  const u32 A = static_cast<u32>(alpha & 3), B = static_cast<u32>((alpha >> 2) & 3), Cs = static_cast<u32>((alpha >> 4) & 3),
            D = static_cast<u32>((alpha >> 6) & 3);
  const int scC = (A == 0 ? 1 : 0) - (B == 0 ? 1 : 0), sc0 = D == 0 ? 1 : 0;
  const int dcC = (A == 1 ? 1 : 0) - (B == 1 ? 1 : 0), dc0 = D == 1 ? 1 : 0;
  k.blend[0] = 1;
  k.blend[1] = scC;
  k.blend[2] = sc0;
  k.blend[3] = static_cast<std::int32_t>(Cs > 2 ? 2 : Cs);
  k.fix = static_cast<float>((alpha >> 32) & 255) / 128.0f;
  const bool ad = Cs == 1;  // C = Ad: DEST_ALPHA factors (targets store alpha / 128), on the source side as well
  const u32 f = ad ? D3D11_BLEND_DEST_ALPHA : D3D11_BLEND_SRC1_ALPHA, invf = ad ? D3D11_BLEND_INV_DEST_ALPHA : D3D11_BLEND_INV_SRC1_ALPHA;
  if (ad) {  // the shader passes Cs as it is; the source factor comes from the table
    k.blend[1] = 0;
    k.blend[2] = 1;
    k.srcBlend = scC == 0 ? (sc0 ? D3D11_BLEND_ONE : D3D11_BLEND_ZERO)
                 : scC == 1 ? (sc0 ? D3D11_BLEND_ONE : D3D11_BLEND_DEST_ALPHA)
                            : (sc0 ? D3D11_BLEND_INV_DEST_ALPHA : D3D11_BLEND_DEST_ALPHA);
    if (scC == 1 && sc0) ++k.approximations;  // 1 + Ad
  }
  if (scC == -1 && sc0 == 0) {  // Cd*dc - Cs*C
    k.misc2 = ad ? 0 : 1;
    k.op = D3D11_BLEND_OP_REV_SUBTRACT;
    k.destBlend = dcC == 1 ? f : dc0 ? (dcC == -1 ? invf : D3D11_BLEND_ONE) : D3D11_BLEND_ZERO;
  } else if (dcC == -1 && dc0 == 0) {  // Cs*sc - Cd*C
    k.op = D3D11_BLEND_OP_SUBTRACT;
    k.destBlend = f;
  } else {
    if (dcC == 0) k.destBlend = dc0 ? D3D11_BLEND_ONE : D3D11_BLEND_ZERO;
    else if (dcC == 1 && dc0 == 0) k.destBlend = f;
    else if (dcC == -1) k.destBlend = invf;
    else { k.destBlend = D3D11_BLEND_ONE; ++k.approximations; }  // 1 + C
  }
  return k;
}

// The fixed-function factors read the target's alpha (Ad).
inline bool UsesDestAlpha(const BlendKey& k) {
  const auto ad = [](std::uint32_t f) { return f == D3D11_BLEND_DEST_ALPHA || f == D3D11_BLEND_INV_DEST_ALPHA; };
  return ad(k.srcBlend) || ad(k.destBlend);
}

}  // namespace gsblend
