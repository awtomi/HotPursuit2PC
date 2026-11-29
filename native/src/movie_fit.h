// Full-screen movies in the 16:9 picture (ADR 0022): where each of the game's two movies sits in the 512 x 444 GS frame, known
// from the disc (the AVI's first sector), so the window shows it right from the first frame instead of waiting for a
// measurement that settles after a second or two. Pure logic (the presenter uses it; a test checks it).
//
// The game draws a movie into the front end's 4:3 area (columns 64..447 of the 512, ADR 0015) and leaves the rest of the
// frame to the movie player's junk: streaks and a black separator line at columns 63 and 447, stretched edge colours beyond.
// None of that may be shown; the areas below hold only the picture itself.
#pragma once
#include <algorithm>
#include <cstdint>

namespace moviefit {

constexpr int kFrameW = 512, kFrameH = 444;  // the GS frame the game draws into (before the internal-resolution scale)

enum class Kind {
  Unknown,    // measured at run time (the picture's non-black part, settled after a while)
  Fullscreen, // a 4:3 picture that fills the front end's area (the EA logo): shown as it is, with flat bars matching its edge colour
  Letterbox,  // a wider picture inside the area: scaled to fill the window's width, centred
};

struct Area {
  int x0, y0, x1, y1;  // frame pixels, x1/y1 exclusive
};

struct Movie {
  std::uint32_t sector;  // first sector of the AVI file on the NTSC-U disc (SLUS-20362)
  Kind kind;
  Area area;
};

// EA logo: white columns 64..441 on every row (the game draws it 6 columns to the left of its area, columns 442..447 stay black).
// Intro: picture columns 64..446, rows 60..343 (column 447 is the black separator); the area is one column narrower on each side
// so that the linear filter at the window's edge never blends in the junk next to it (columns 63 and 447).
inline constexpr Movie kMovies[] = {
    {1208333, Kind::Fullscreen, {64, 0, 442, 444}},
    {1389270, Kind::Letterbox, {65, 60, 446, 344}},
};

inline const Movie* Find(std::uint32_t sector) {
  for (const Movie& m : kMovies)
    if (m.sector == sector) return &m;
  return nullptr;
}

// The area as 0..1 fractions of the picture: x0, y0, x1, y1.
inline void Fractions(const Area& a, float out[4]) {
  out[0] = static_cast<float>(a.x0) / kFrameW;
  out[1] = static_cast<float>(a.y0) / kFrameH;
  out[2] = static_cast<float>(a.x1) / kFrameW;
  out[3] = static_cast<float>(a.y1) / kFrameH;
}

struct Viewport {
  float x, y, w, h;
};

// The viewport that puts the picture's part `box` (fractions x0 y0 x1 y1) as large as the window allows (cw x ch), its centre on
// the window's centre; `shape` is the whole picture's width / height when shown (16/9).
inline Viewport FitBox(const float box[4], float shape, float cw, float ch) {
  const float bw = (box[2] - box[0]) * shape, bh = box[3] - box[1];  // the box in picture heights
  const float k = std::min(cw / bw, ch / bh);                         // window pixels per picture height
  const float vw = k * shape, vh = k;
  return {cw / 2 - (box[0] + box[2]) / 2 * vw, ch / 2 - (box[1] + box[3]) / 2 * vh, vw, vh};
}

}  // namespace moviefit
