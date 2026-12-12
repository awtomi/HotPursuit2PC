// gs_blend.h: ALPHA register -> D3D11 blend mapping.
#include "gs_blend.h"

#include <cstdio>

static int g_fail = 0;
#define CHECK(cond)                                                    \
  do {                                                                 \
    if (!(cond)) {                                                     \
      std::printf("%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
      ++g_fail;                                                        \
    }                                                                  \
  } while (0)

using namespace gsblend;

static std::uint64_t Alpha(unsigned a, unsigned b, unsigned c, unsigned d, unsigned fix = 0) {
  return a | (b << 2) | (c << 4) | (d << 6) | (static_cast<std::uint64_t>(fix) << 32);
}

int main() {
  BlendKey k = MapAlpha(false, Alpha(0, 1, 0, 1));
  CHECK(k.blend[0] == 0 && k.srcBlend == D3D11_BLEND_ONE && k.destBlend == D3D11_BLEND_ZERO && k.op == D3D11_BLEND_OP_ADD);
  k = MapAlpha(true, Alpha(0, 1, 0, 1, 0x40));  // (Cs - Cd) * As + Cd
  CHECK(k.blend[0] == 1 && k.blend[1] == 1 && k.blend[2] == 0 && k.blend[3] == 0 && k.fix == 0.5f);
  CHECK(k.destBlend == D3D11_BLEND_INV_SRC1_ALPHA && k.op == D3D11_BLEND_OP_ADD && k.misc2 < 0 && k.approximations == 0);
  k = MapAlpha(true, Alpha(0, 2, 0, 1));  // Cs * As + Cd
  CHECK(k.destBlend == D3D11_BLEND_ONE && k.approximations == 0);
  k = MapAlpha(true, Alpha(1, 0, 0, 1));  // (Cd - Cs) * As + Cd -> reverse subtract
  CHECK(k.op == D3D11_BLEND_OP_REV_SUBTRACT && k.misc2 == 1);
  k = MapAlpha(true, Alpha(0, 1, 1, 0));  // C = Ad
  CHECK(k.blend[1] == 0 && k.blend[2] == 1 && k.blend[3] == 1);
  k = MapAlpha(true, Alpha(0, 2, 0, 0));  // Cs * As + Cs: not expressible via 1 + C
  CHECK(k.destBlend == D3D11_BLEND_ZERO && k.approximations == 0);
  k = MapAlpha(true, Alpha(1, 2, 0, 2));  // Cd*As -> dest factor SRC1_ALPHA
  CHECK(k.destBlend == D3D11_BLEND_SRC1_ALPHA);
  k = MapAlpha(true, Alpha(0, 2, 1, 0));  // Cs*Ad + Cs: source 1 + Ad is approximated
  CHECK(k.approximations >= 1);
  if (g_fail == 0) std::printf("test_gs_blend: all passed\n");
  return g_fail == 0 ? 0 : 1;
}
