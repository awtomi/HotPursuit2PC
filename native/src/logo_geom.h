// Straight letters for the five NFS HP2 logos (ADR 0026, "Logo letters"): the 4x model bends the edges of the lettering. This pass
// finds each letter's edges in the disc's own small picture, makes them straight (one slant, shared heights and stroke widths; real
// curves stay curves) and paints the letters again with the model's own colours. Everything is measured on the player's PC from the
// player's disc; the code holds words, search boxes, tuning numbers and general letter rules, never pictures or outlines.
// Images are BGRA, straight alpha, as texture_pack reads and writes them.
#pragma once

#include <array>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace texup::logogeom {

// One line of lettering: its text ('|' starts the small stacked letters; '&' is an L and an E that touch), its box in 4x pixels, and
// how the half-way level between metal and ground is chosen in the original.
struct RowSpec {
  std::string text;
  int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  float levelLo = 80, levelHi = 122, levelShare = 0.6f;
  bool lower = false;  // the lower line: read from the original only (the model's version of it is too broken)
};

// A straightened loading logo, kept for the menu logo of the same language (the same artwork at another size).
struct Straight {
  bool ok = false;
  int w = 0, h = 0;                // 4x size
  std::vector<std::uint8_t> bgra;  // colours as seen on black
  std::vector<float> cover;        // how much of each pixel is letter, 0..1
  double gap = std::numeric_limits<double>::quiet_NaN();  // the slanted boundary between the last letter and the "2" ('&' row only)
};

// `big` (w*4 x h*4) is the 4x picture of `orig` (w x h). False: something was not found; `big` is untouched. `log` gets the reason.
bool StraightenRows(const std::vector<RowSpec>& rows, std::vector<std::uint32_t>& big, const std::vector<std::uint32_t>& orig, int w, int h,
                    Straight& out, std::string* log = nullptr);

// The loading logos and the title, by file name key (<hash>-<w>x<h>). False for any other key.
bool StraightenLogo(const std::string& key, std::vector<std::uint32_t>& big, const std::vector<std::uint32_t>& orig, int w, int h, Straight& out,
                    std::string* log = nullptr);

// The menu corner logos: letters and banner from the straightened loading logo of the same disc. False: `big` is untouched.
bool StraightenMenu(const std::string& key, std::vector<std::uint32_t>& big, const std::vector<std::uint32_t>& orig, int w, int h,
                    const Straight& loading, std::string* log = nullptr);

// The loading logo a menu logo needs; "" for every other key. And the other way round. (Inline: the launcher asks too, logo_state.h.)
struct MenuPair { const char *menu, *loading; bool french; };
inline constexpr MenuPair kMenuPairs[] = {
    {"7BB821C724420A72-296x80", "3361A69E988F55C9-512x184", false},
    {"3BF7AAE9E9266E00-296x80", "70EC7019CDD5018C-512x184", true},
};
inline std::string LoadingKeyOf(const std::string& menuKey) {
  for (const MenuPair& m : kMenuPairs)
    if (menuKey == m.menu) return m.loading;
  return {};
}
inline std::string MenuKeyOf(const std::string& loadingKey) {
  for (const MenuPair& m : kMenuPairs)
    if (loadingKey == m.loading) return m.menu;
  return {};
}

// Where the artwork `big` (W x H) lies in the smaller picture `sm` (w x h): 4 * x = p0 + p1 * X, 4 * y = p2 + p3 * Y; [4] is the rms
// error left. Fitted over the box (in `sm` pixels) from the start values `p`.
std::array<double, 5> Register(const std::vector<float>& big, int W, int H, const std::vector<float>& sm, int w, int h, const std::array<double, 4>& p,
                               int x0, int y0, int x1, int y1);

}  // namespace texup::logogeom
