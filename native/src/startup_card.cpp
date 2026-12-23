// The startup controls card, drawn at real size (ADR 0037 C). See startup_card_draw.h.
#include "startup_card_draw.h"

#include "hp2_style.h"
#include "i18n.h"

namespace startupcard {
namespace {

using namespace Gdiplus;
namespace st = hp2style;

constexpr float kHead = 44, kRowH = 30, kRowTop = 52, kDividerGap = 14, kFoot = 34;
constexpr int kRaceRows = 8, kMenuRows = 3;
constexpr float kLabelX = 20, kLabelW = 230, kGlyphRight = 400, kGlyphH = 20;
constexpr ARGB kAmber = 0xFFFF8C1A, kSteelBlue = 0xFF5B8DB8, kSteelLine = 0xFF6A7884;

struct Row {
  const wchar_t* label;
  std::vector<glyphs::Glyph> glyphs;
  int plusAfter = -1;  // draw a "+" after this glyph index (Back + Start)
};

glyphs::Glyph KeyCap(const wchar_t* name) { return {glyphs::Kind::Key, name, 0}; }

std::vector<glyphs::Glyph> Cat(std::vector<glyphs::Glyph> a, const std::vector<glyphs::Glyph>& b) {
  a.insert(a.end(), b.begin(), b.end());
  return a;
}

std::vector<Row> Rows(glyphs::Device dev, const ctl::Config& cfg, int* race) {
  const auto bind = [&](int action) { return glyphs::ForAction(dev, cfg, action); };
  std::vector<Row> rows = {
      {L"Accelerate", bind(ctl::kAccelerate)},
      {L"Brake", bind(ctl::kBrake)},
      {L"Steer", Cat(bind(ctl::kSteerLeft), bind(ctl::kSteerRight))},
      {L"Nitro", bind(ctl::kBoost)},
      {L"Handbrake", bind(ctl::kHandbrake)},
      {L"Look back", bind(ctl::kLookBack)},
      {L"Change view", bind(ctl::kView)},
      {L"Pause", bind(ctl::kPause)},
  };
  *race = static_cast<int>(rows.size());
  if (dev == glyphs::Device::Pad) rows.push_back({L"Settings menu", {{glyphs::Kind::Back, L"", 0}, {glyphs::Kind::Start, L"", 0}}, 0});
  else rows.push_back({L"Settings menu", {KeyCap(L"F1")}});
  rows.push_back({L"Switch tabs", glyphs::ForRole(dev, glyphs::Role::Tabs)});
  rows.push_back({L"Screenshot", {KeyCap(L"F12")}});
  return rows;
}

void PanelPath(GraphicsPath& p, float w, float h, float cutTl, float cutTr, float cutBr, float cutBl) {
  const PointF pts[] = {{cutTl, 0.5f},     {w - cutTr, 0.5f},     {w - 0.5f, cutTr},     {w - 0.5f, h - cutBr},
                        {w - cutBr, h - 0.5f}, {cutBl, h - 0.5f}, {0.5f, h - cutBl}, {0.5f, cutTl}};
  p.AddPolygon(pts, 8);
}

void DrawGlyphRow(Graphics& g, float y, const Row& r) {
  const float gap = 6;
  float total = 0;
  std::vector<float> widths;
  for (const glyphs::Glyph& gl : r.glyphs) {
    widths.push_back(st::DrawGlyph(g, 0, 0, kGlyphH, gl, false));
    total += widths.back() + (widths.size() > 1 ? gap : 0);
  }
  const float plusW = r.plusAfter >= 0 ? 12.0f : 0.0f;
  float x = kGlyphRight - total - plusW;
  if (r.glyphs.empty()) {
    st::Plain(g, L"-", RectF(kGlyphRight - 40, y, 40, kRowH), 16, st::col::faint, st::Align::Right);
    return;
  }
  for (std::size_t i = 0; i < r.glyphs.size(); ++i) {
    if (i > 0) x += gap;
    st::DrawGlyph(g, x, y + (kRowH - kGlyphH) / 2, kGlyphH, r.glyphs[i]);
    x += widths[i];
    if (static_cast<int>(i) == r.plusAfter && i + 1 < r.glyphs.size()) {
      st::Plain(g, L"+", RectF(x, y, plusW + gap, kRowH), 15, st::col::dim, st::Align::Center, false, true);
      x += plusW;
    }
  }
}

}  // namespace

float DesignHeight() { return kRowTop + (kRaceRows + kMenuRows) * kRowH + kDividerGap + kFoot; }

bool Render(const Placement& place, glyphs::Device dev, const ctl::Config& cfg, Image& out) {
  if (place.w < 16 || place.h < 16) return false;
  st::Startup();
  out.w = place.w;
  out.h = place.h;
  out.pixels.assign(static_cast<std::size_t>(place.w) * place.h, 0);
  const float H = DesignHeight();
  {
    Bitmap bmp(place.w, place.h, place.w * 4, PixelFormat32bppPARGB, reinterpret_cast<BYTE*>(out.pixels.data()));
    Graphics g(&bmp);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    g.ScaleTransform(static_cast<float>(place.w) / kCardW, static_cast<float>(place.h) / H);
    const float hair = std::max(1.0f, 1.0f / std::max(0.25f, place.scale));  // one device pixel in design units

    // smoked-carbon glass: dark translucent body, a sheen at the top, the grid in hairlines, beveled corners
    GraphicsPath panel;
    PanelPath(panel, kCardW, H, 16, 6, 16, 6);
    {
      LinearGradientBrush body(PointF(0, 0), PointF(0, H), Color(0xE8, 0x0C, 0x12, 0x18), Color(0xEE, 0x04, 0x06, 0x09));
      g.FillPath(&body, &panel);
      const GraphicsState s0 = g.Save();
      g.SetClip(&panel);
      LinearGradientBrush sheen(PointF(0, 0), PointF(0, 90), Color(0x26, 0xB4, 0xCC, 0xE0), Color(0x00, 0xB4, 0xCC, 0xE0));
      g.FillRectangle(&sheen, RectF(0, 0, kCardW, 90));
      Pen fine(Color(0x1C, 0x5B, 0x8D, 0xB8), hair), major(Color(0x2E, 0x5B, 0x8D, 0xB8), hair);
      for (int i = 1; i * 20 < kCardW; ++i) g.DrawLine(i % 4 == 0 ? &major : &fine, static_cast<float>(i * 20), 0.0f, static_cast<float>(i * 20), H);
      for (int i = 1; i * 20 < H; ++i) g.DrawLine(i % 4 == 0 ? &major : &fine, 0.0f, static_cast<float>(i * 20), kCardW, static_cast<float>(i * 20));
      // the title strip
      LinearGradientBrush strip(PointF(0, 0), PointF(kCardW, 0), Color(0xD0, 0x2A, 0x36, 0x42), Color(0x20, 0x14, 0x1C, 0x24));
      g.FillRectangle(&strip, RectF(0, 0, kCardW, kHead));
      g.Restore(s0);
    }
    Pen border(Color(0xC0, 0x6A, 0x78, 0x84), hair);
    g.DrawPath(&border, &panel);
    {  // an inner hairline, a short amber bar on the top-left bevel and steel-blue corner ticks
      GraphicsPath inner;
      PanelPath(inner, kCardW - 8, H - 8, 12, 3, 12, 3);
      Matrix mv;
      mv.Translate(4, 4);
      inner.Transform(&mv);
      Pen innerPen(Color(0x30, 0x5B, 0x8D, 0xB8), hair);
      g.DrawPath(&innerPen, &inner);
      Pen amber(Color(kAmber), 2.0f * hair);
      g.DrawLine(&amber, 17.0f, 1.0f, 17.0f + 96.0f, 1.0f);
      Pen tick(Color(kSteelBlue), 1.6f * hair);
      g.DrawLine(&tick, kCardW - 20, 1.0f, kCardW - 6, 1.0f);
      g.DrawLine(&tick, kCardW - 1.0f, 6.0f, kCardW - 1.0f, 18.0f);
      g.DrawLine(&tick, 1.0f, H - 18, 1.0f, H - 7);
      g.DrawLine(&tick, 7.0f, H - 1.0f, 20.0f, H - 1.0f);
    }

    // title and the amber accent rule under it
    st::Outlined(g, L"Controls", RectF(kLabelX, 4, 260, kHead - 6), st::ItemFamily(), FontStyleBold, 24, st::col::silver, st::Align::Left, 0.0f);
    {
      SolidBrush amber{Color(kAmber)};
      g.FillRectangle(&amber, RectF(0, kHead, 132, 2.0f));
      SolidBrush steel{Color(0x90, 0x6A, 0x78, 0x84)};
      g.FillRectangle(&steel, RectF(132, kHead + 0.5f, kCardW - 132, hair));
    }

    int race = 0;
    const std::vector<Row> rows = Rows(dev, cfg, &race);
    for (std::size_t i = 0; i < rows.size(); ++i) {
      const bool menu = static_cast<int>(i) >= race;
      const float y = kRowTop + static_cast<float>(i) * kRowH + (menu ? kDividerGap : 0.0f);
      if (i % 2 == 0) {
        SolidBrush band{Color(0x12, 0xFF, 0xFF, 0xFF)};
        g.FillRectangle(&band, RectF(8, y, kCardW - 16, kRowH));
      }
      if (static_cast<int>(i) == race) {  // the divider between the race controls and the menu keys
        Pen div(Color(0x90, 0xFF, 0x8C, 0x1A), hair);
        g.DrawLine(&div, 14.0f, y - kDividerGap / 2, kCardW - 14, y - kDividerGap / 2);
      }
      const st::FitResult fit = st::FitOutlined(g, rows[i].label, kLabelW, 18);
      st::Outlined(g, fit.text, RectF(kLabelX, y, kLabelW + 8, kRowH), st::ItemFamily(), FontStyleBold, fit.size,
                   menu ? st::col::text : st::col::silver, st::Align::Left, 0.0f);
      DrawGlyphRow(g, y, rows[i]);
    }
    const float footY = kRowTop + (kRaceRows + kMenuRows) * kRowH + kDividerGap;
    const st::FitResult foot = st::FitPlain(g, L"Shown at every start - change in Controls", kCardW - 2 * kLabelX, 13);
    st::Plain(g, foot.text, RectF(kLabelX, footY + 4, kCardW - 2 * kLabelX, 22), foot.size, st::col::dim, st::Align::Left);
  }
  return true;
}

}  // namespace startupcard
