// Hot Pursuit 2's front-end style for the port's own UI. See hp2_style.h.
#include "hp2_style.h"

#include "i18n.h"

#include <cmath>
#include <mutex>

using namespace Gdiplus;

namespace hp2style {
namespace {

std::once_flag g_started;
ULONG_PTR g_token = 0;
std::unique_ptr<FontFamily> g_title, g_item, g_body, g_sys;
std::wstring g_names;
std::once_flag g_fonts;

std::unique_ptr<FontFamily> Pick(std::initializer_list<const wchar_t*> names) {
  for (const wchar_t* n : names) {
    auto f = std::make_unique<FontFamily>(n);
    if (f->GetLastStatus() == Ok && f->IsAvailable()) {
      g_names += std::wstring(n) + L"; ";
      return f;
    }
  }
  g_names += L"(generic sans); ";
  return std::unique_ptr<FontFamily>(FontFamily::GenericSansSerif()->Clone());
}

void MakeFonts() {
  std::call_once(g_fonts, [] {
    g_title = Pick({L"Arial Black", L"Bahnschrift SemiBold", L"Segoe UI Black"});
    g_item = Pick({L"Bahnschrift SemiBold Condensed", L"Bahnschrift Condensed", L"Arial Narrow", L"Bahnschrift SemiBold",
                   L"Segoe UI Variable Display", L"Segoe UI Semibold"});
    g_body = Pick({L"Bahnschrift", L"Segoe UI Variable Text", L"Segoe UI"});
    g_sys = Pick({L"Segoe UI Variable Text", L"Segoe UI Variable", L"Segoe UI"});  // the System look's face, and the launcher's body / rows / help text (F1)
  });
}

constexpr float kRowFaceScale = 0.86f;  // the launcher's row text (Segoe UI Variable) vs the sizes laid out for the condensed face

BYTE Scale(ARGB c, float alpha) { return static_cast<BYTE>(std::clamp(static_cast<float>((c >> 24) & 0xFF) * alpha, 0.0f, 255.0f)); }
Color With(ARGB c, float alpha) {
  return Color(Scale(c, alpha), static_cast<BYTE>(c >> 16), static_cast<BYTE>(c >> 8), static_cast<BYTE>(c));
}

void RoundPath(GraphicsPath& p, RectF r, float k) {
  k = std::min(k, std::min(r.Width, r.Height) / 2);
  p.AddArc(r.X, r.Y, k * 2, k * 2, 180, 90);
  p.AddArc(r.GetRight() - k * 2, r.Y, k * 2, k * 2, 270, 90);
  p.AddArc(r.GetRight() - k * 2, r.GetBottom() - k * 2, k * 2, k * 2, 0, 90);
  p.AddArc(r.X, r.GetBottom() - k * 2, k * 2, k * 2, 90, 90);
  p.CloseFigure();
}
// A filled box, with rounded corners where the look has them.
void FillBox(Graphics& g, ARGB c, RectF r, float radius, float alpha = 1.0f) {
  SolidBrush b(With(c, alpha));
  if (radius > 0.5f) {
    GraphicsPath p;
    RoundPath(p, r, radius);
    g.FillPath(&b, &p);
  } else {
    g.FillRectangle(&b, r);
  }
}
void EdgeBox(Graphics& g, ARGB c, RectF r, float radius, float alpha = 1.0f) {
  Pen pen(With(c, alpha), 1.0f);
  r.X += 0.5f;
  r.Y += 0.5f;
  r.Width -= 1;
  r.Height -= 1;
  if (radius > 0.5f) {
    GraphicsPath p;
    RoundPath(p, r, radius);
    g.DrawPath(&pen, &p);
  } else {
    g.DrawRectangle(&pen, r);
  }
}
// A soft drop shadow under a box (a few widening translucent layers).
void Shadow(Graphics& g, RectF r, float radius) {
  for (int i = 5; i >= 1; --i) {
    RectF q(r.X - i * 1.6f, r.Y - i * 0.8f + 3, r.Width + i * 3.2f, r.Height + i * 3.2f - 1);
    SolidBrush b(Color(static_cast<BYTE>(9 - i), 0, 0, 0));
    GraphicsPath p;
    RoundPath(p, q, radius + i * 1.6f);
    g.FillPath(&b, &p);
  }
}

StringFormat* Format(Align a, bool wrap) {
  static StringFormat* formats[6] = {};
  const int i = static_cast<int>(a) + (wrap ? 3 : 0);
  if (!formats[i]) {
    formats[i] = new StringFormat(StringFormat::GenericTypographic());  // lives as long as the process
    formats[i]->SetAlignment(a == Align::Left ? StringAlignmentNear : a == Align::Center ? StringAlignmentCenter : StringAlignmentFar);
    formats[i]->SetLineAlignment(wrap ? StringAlignmentNear : StringAlignmentCenter);
    formats[i]->SetFormatFlags(wrap ? StringFormatFlagsMeasureTrailingSpaces
                                    : StringFormatFlagsNoWrap | StringFormatFlagsMeasureTrailingSpaces);
    if (!wrap) formats[i]->SetTrimming(StringTrimmingEllipsisCharacter);
  }
  return formats[i];
}

bool g_audit = false;
std::vector<std::wstring> g_hits;

// Records `text` when the box (w, h) is smaller than what the text needs (nw x nh).
void AuditNote(const wchar_t* text, float needW, float needH, float w, float h) {
  wchar_t buf[96];
  swprintf(buf, 96, L"[needs %.0fx%.0f in %.0fx%.0f] ", needW, needH, w, h);
  g_hits.push_back(std::wstring(buf) + text);
}

}  // namespace

void ClipAuditEnable(bool on) {
  g_audit = on;
  if (on) g_hits.clear();
}
std::vector<std::wstring>& ClipAuditHits() { return g_hits; }

void Startup() {
  std::call_once(g_started, [] {
    GdiplusStartupInput in;
    GdiplusStartup(&g_token, &in, nullptr);  // shut down by the process's exit
  });
}

FontFamily* TitleFamily() { MakeFonts(); return g_title.get(); }
FontFamily* ItemFamily() { MakeFonts(); return launcherFonts ? g_sys.get() : g_item.get(); }
FontFamily* HeaderFamily() { MakeFonts(); return g_item.get(); }
FontFamily* BodyFamily() { MakeFonts(); return look.kind == LookKind::System || launcherFonts ? g_sys.get() : g_body.get(); }
float Floor(float size) { return std::max(size, minTextSize); }
std::wstring FamilyNames() { MakeFonts(); return g_names; }

void Grid(Graphics& g, RectF area, float cell, float alpha) {
  SolidBrush bg(With(pal.ink, alpha));
  g.FillRectangle(&bg, area);
  if (look.kind == LookKind::System) {  // Mica-like: the surface tinted by the accent, corner to corner; solid in Reduce animations and effects
    if (!look.performance) {
      LinearGradientBrush tint(PointF(area.X, area.Y), PointF(area.GetRight(), area.GetBottom()), With(look.tintA, alpha), With(look.tintB, alpha));
      g.FillRectangle(&tint, area);
    }
    return;
  }
  Pen line(With(pal.grid, alpha), 1.2f), hi(With(pal.gridHi, alpha), 1.4f);
  int i = 0;
  for (float x = area.X + cell * 0.5f; x < area.GetRight(); x += cell, ++i) g.DrawLine(i % 4 == 0 ? &hi : &line, x, area.Y, x, area.GetBottom());
  i = 0;
  for (float y = area.Y + cell * 0.5f; y < area.GetBottom(); y += cell, ++i) g.DrawLine(i % 4 == 0 ? &hi : &line, area.X, y, area.GetRight(), y);
  if (look.kind != LookKind::Game || look.performance) return;  // (flat looks and Reduce animations and effects: no vignette)
  // the vignette of the game's backdrop: darker towards the edges
  GraphicsPath p;
  p.AddEllipse(area.X - area.Width * 0.25f, area.Y - area.Height * 0.35f, area.Width * 1.5f, area.Height * 1.7f);
  PathGradientBrush v(&p);
  v.SetCenterColor(Color(0, 0, 0, 0));
  Color edge(static_cast<BYTE>(150 * alpha), 0, 0, 0);
  int n = 1;
  v.SetSurroundColors(&edge, &n);
  g.FillRectangle(&v, area);
}

void SteelStrip(Graphics& g, RectF r, float alpha) {
  if (look.flat) {  // Simple and System: a flat band with thin edges (the Game look's Reduce animations and effects too)
    FillBox(g, look.strip, r, 0, alpha);
    if (look.kind == LookKind::System) {
      Pen edge(With(look.edge, alpha), 1.0f);
      g.DrawLine(&edge, r.X, r.GetBottom() - 0.5f, r.GetRight(), r.GetBottom() - 0.5f);
    } else {
      Pen top(Color(static_cast<BYTE>(110 * alpha), 220, 230, 240), 1.0f), bottom(With(look.stripEdge, alpha), 1.0f);
      g.DrawLine(&top, r.X, r.Y + 0.5f, r.GetRight(), r.Y + 0.5f);
      g.DrawLine(&bottom, r.X, r.GetBottom() - 0.5f, r.GetRight(), r.GetBottom() - 0.5f);
    }
    return;
  }
  LinearGradientBrush b(PointF(r.X, r.Y), PointF(r.GetRight(), r.Y), With(pal.steelHi, alpha), With(pal.steelLo, alpha));
  Color stops[4] = {With(pal.steelHi, alpha), With(pal.steel, alpha), With(0xFF2A3540, alpha), With(pal.steelLo, alpha)};
  REAL pos[4] = {0, 0.3f, 0.65f, 1};
  b.SetInterpolationColors(stops, pos, 4);
  g.FillRectangle(&b, r);
  LinearGradientBrush shine(PointF(0, r.Y), PointF(0, r.GetBottom()), Color(static_cast<BYTE>(70 * alpha), 255, 255, 255),
                            Color(0, 255, 255, 255));
  g.FillRectangle(&shine, RectF(r.X, r.Y, r.Width, r.Height * 0.45f));
  Pen top(Color(static_cast<BYTE>(110 * alpha), 220, 230, 240), 1.0f), bottom(Color(static_cast<BYTE>(200 * alpha), 0, 0, 0), 1.0f);
  g.DrawLine(&top, r.X, r.Y + 0.5f, r.GetRight(), r.Y + 0.5f);
  g.DrawLine(&bottom, r.X, r.GetBottom() - 0.5f, r.GetRight(), r.GetBottom() - 0.5f);
}

namespace {
// The face and size Outlined really draws with (the look and the launcher's fonts change both).
void OutlinedFace(FontFamily*& family, float& size) {
  if (look.kind == LookKind::System) {  // Segoe UI at a size that matches the condensed face
    MakeFonts();
    if (g_sys) family = g_sys.get();
    size *= look.textScale;
  } else if (launcherFonts) {  // Game / Simple look: rows in Segoe UI are wider than the condensed face, so they are set smaller (as System UI does)
    MakeFonts();
    if (family == g_sys.get()) size *= kRowFaceScale;
  }
  size = Floor(size);
}
}  // namespace

float OutlinedWidth(Graphics& g, const std::wstring& s, FontFamily* family, int style, float size) {
  OutlinedFace(family, size);
  Font font(family, size, style, UnitPixel);
  RectF out;
  g.MeasureString(i18n::T(s.c_str()), -1, &font, PointF(0, 0), Format(Align::Left, false), &out);
  return out.Width;
}

void Outlined(Graphics& g, const std::wstring& text, RectF r, FontFamily* family, int style, float size, ARGB fill, Align a,
              float lean, float outline) {
  if (text.empty()) return;
  if (look.kind == LookKind::System) lean = 0.0f;  // upright, no outline: the same layout in Segoe UI
  OutlinedFace(family, size);
  const wchar_t* s = i18n::T(text.c_str());  // every drawn string is shown in the chosen language (i18n.h)
  GraphicsPath path(FillModeWinding);  // winding: the fonts' overlapping contours stay filled
  if (g_audit) {
    Font font(family, size, style, UnitPixel);
    RectF out;
    g.MeasureString(s, -1, &font, PointF(0, 0), Format(Align::Left, false), &out);
    if (out.Width > r.Width + 1.0f) AuditNote(s, out.Width, out.Height, r.Width, r.Height);
  }
  path.AddString(s, -1, family, style, size, r, Format(a, false));
  if (lean != 0.0f) {  // lean around the middle of the row, so the text stays where it was laid out
    const float cy = r.Y + r.Height / 2;
    Matrix m(1, 0, -lean, 1, lean * cy, 0);
    path.Transform(&m);
  }
  const float w = outline >= 0 ? outline : size * 0.13f;
  if (w > 0 && look.outline) {
    Pen pen(Color(static_cast<BYTE>((fill >> 24) & 0xFF), 0, 0, 0), w);
    pen.SetLineJoin(LineJoinRound);
    g.DrawPath(&pen, &path);
  }
  SolidBrush b{Color(fill)};
  g.FillPath(&b, &path);
}

void Title(Graphics& g, const std::wstring& s, float x, float top, float size) {
  if (look.kind == LookKind::System) {
    Plain(g, s, RectF(x, top + size * 0.11f, 1200, size * 1.25f), size * 0.56f, pal.text, Align::Left, false, true);
    return;
  }
  RectF r(x, top, 1200, size * 1.25f);
  GraphicsPath path(FillModeWinding);  // winding: the fonts' overlapping contours stay filled
  path.AddString(i18n::T(s.c_str()), -1, TitleFamily(), FontStyleRegular, size, r, Format(Align::Left, false));
  const float cy = top + size * 0.62f;
  Matrix lean(1, 0, -0.3f, 1, 0.3f * cy, 0);
  path.Transform(&lean);
  Pen pen(Color(255, 0, 0, 0), size * 0.12f);
  pen.SetLineJoin(LineJoinRound);
  g.DrawPath(&pen, &path);
  LinearGradientBrush fill(PointF(0, top + size * 0.15f), PointF(0, top + size * 1.1f), Color(pal.silver), Color(pal.silverLo));
  g.FillPath(&fill, &path);
}

void Rules(Graphics& g, float x0, float x1, float y, float whiteFrom) {
  if (look.kind == LookKind::System) {  // one hairline
    SolidBrush line{Color(look.edge)};
    g.FillRectangle(&line, x0, y + 2.0f, x1 - x0, 1.0f);
    return;
  }
  SolidBrush red{Color(pal.red)};
  g.FillRectangle(&red, x0, y, x1 - x0, 2.5f);
  SolidBrush white{Color(pal.white)};
  g.FillRectangle(&white, whiteFrom, y + 5.5f, x1 - whiteFrom, 1.2f);
}

void Selection(Graphics& g, RectF r, bool underline) {
  SolidBrush o{Color(pal.orange)};
  if (look.kind == LookKind::System) {  // the accent pill at the left edge
    const float h = r.Height * 0.56f;
    GraphicsPath p;
    RoundPath(p, RectF(r.X + 3.0f, r.Y + (r.Height - h) / 2, 3.0f, h), 1.5f);
    g.FillPath(&o, &p);
  } else if (underline) {
    g.FillRectangle(&o, r.X, r.GetBottom() - 2.0f, r.Width, 2.0f);
  } else {
    g.FillRectangle(&o, r.X, r.Y, 3.0f, r.Height);
  }
}

static void FillShape(Graphics& g, const Brush& b, RectF r) {
  if (look.radius <= 0.5f) {
    g.FillRectangle(&b, r);
    return;
  }
  GraphicsPath p;
  RoundPath(p, r, look.radius);
  g.FillPath(&b, &p);
}

void Panel(Graphics& g, RectF r, float alpha) {
  if (look.flat) {
    if (look.kind == LookKind::System) {
      if (!look.performance) Shadow(g, r, look.radius);
      FillBox(g, look.panelFill, r, look.radius, alpha);
      EdgeBox(g, look.edge, r, look.radius, alpha);
    } else {
      FillBox(g, look.panelFill, r, look.radius, alpha);
      Pen edge(With(look.edge, alpha), 1.0f);
      g.DrawLine(&edge, r.X, r.Y, r.GetRight(), r.Y);
    }
    return;
  }
  LinearGradientBrush b(PointF(r.X, r.Y), PointF(r.GetRight(), r.Y), Color(static_cast<BYTE>(175 * alpha), 34, 34, 34),
                        Color(static_cast<BYTE>(120 * alpha), 30, 32, 34));
  FillShape(g, b, r);
  Pen edge(Color(static_cast<BYTE>(70 * alpha), 200, 200, 200), 1.0f);
  g.DrawLine(&edge, r.X + look.radius, r.Y, r.GetRight() - look.radius, r.Y);
}

void Row(Graphics& g, RectF r, bool selected) {
  if (look.flat) {
    FillBox(g, selected ? look.rowSel : look.rowFill, r, look.radius);
    if (selected) Selection(g, r, true);
    return;
  }
  LinearGradientBrush b(PointF(r.X, r.Y), PointF(r.GetRight(), r.Y), selected ? Color(215, 88, 88, 88) : Color(175, 30, 30, 30),
                        selected ? Color(120, 70, 70, 70) : Color(40, 30, 30, 30));
  FillShape(g, b, r);
  if (selected) Selection(g, r, true);
}

void Cell(Graphics& g, RectF r, bool selected) {
  if (look.flat) {
    FillBox(g, selected ? look.cellSel : look.cellFill, r, look.radius);
    if (look.kind != LookKind::System) {
      Pen sep(Color(150, 0, 0, 0), 1.0f);
      g.DrawLine(&sep, r.X, r.GetBottom() - 0.5f, r.GetRight(), r.GetBottom() - 0.5f);
    }
    if (selected) Selection(g, r, false);
    return;
  }
  LinearGradientBrush b(PointF(r.X, r.Y), PointF(r.GetRight(), r.Y), selected ? Color(220, 70, 70, 70) : Color(200, 38, 38, 38),
                        Color(30, 38, 38, 38));
  FillShape(g, b, r);
  Pen sep(Color(150, 0, 0, 0), 1.0f);
  g.DrawLine(&sep, r.X, r.GetBottom() - 0.5f, r.GetRight(), r.GetBottom() - 0.5f);
  if (selected) Selection(g, r, false);
}

void Item(Graphics& g, const std::wstring& s, RectF r, float size, bool selected, Align a) {
  Outlined(g, s, r, ItemFamily(), FontStyleBold, size, selected ? pal.orange : pal.text, a, 0.0f);
}

void Plain(Graphics& g, const std::wstring& s, RectF r, float size, ARGB c, Align a, bool wrap, bool bold) {
  size = Floor(size);
  Font font(BodyFamily(), size, bold ? FontStyleBold : FontStyleRegular, UnitPixel);
  const Font* f = &font;
  Font fallback(BodyFamily(), size, FontStyleRegular, UnitPixel);
  if (font.GetLastStatus() != Ok) f = &fallback;
  SolidBrush b{Color(c)};
  if (g_audit && !s.empty()) {
    const wchar_t* shown = i18n::T(s.c_str());
    RectF out;
    if (wrap) g.MeasureString(shown, -1, f, RectF(0, 0, r.Width, 100000.0f), Format(Align::Left, true), &out);
    else g.MeasureString(shown, -1, f, PointF(0, 0), Format(Align::Left, false), &out);
    if (wrap ? out.Height > r.Height + 1.0f : out.Width > r.Width + 1.0f) AuditNote(shown, out.Width, out.Height, r.Width, r.Height);
  }
  g.DrawString(i18n::T(s.c_str()), -1, f, r, Format(a, wrap), &b);
}

float PlainWidth(Graphics& g, const std::wstring& s, float size, bool bold) {
  size = Floor(size);
  Font font(BodyFamily(), size, bold ? FontStyleBold : FontStyleRegular, UnitPixel);
  RectF out;
  g.MeasureString(i18n::T(s.c_str()), -1, &font, PointF(0, 0), Format(Align::Left, false), &out);
  return out.Width;
}

float PlainHeight(Graphics& g, const std::wstring& s, float width, float size, bool bold) {
  size = Floor(size);
  Font font(BodyFamily(), size, bold ? FontStyleBold : FontStyleRegular, UnitPixel);
  RectF out;
  g.MeasureString(i18n::T(s.c_str()), -1, &font, RectF(0, 0, std::max(1.0f, width), 100000.0f), Format(Align::Left, true), &out);
  return std::ceil(out.Height);
}

float ItemWidth(Graphics& g, const std::wstring& s, float size) {
  FontFamily* family = ItemFamily();
  if (look.kind == LookKind::System) {  // (as Outlined: Segoe UI at the look's scale)
    MakeFonts();
    if (g_sys) family = g_sys.get();
    size *= look.textScale;
  } else if (launcherFonts) {
    MakeFonts();
    if (family == g_sys.get()) size *= kRowFaceScale;
  }
  size = Floor(size);
  Font font(family, size, FontStyleBold, UnitPixel);
  RectF out;
  g.MeasureString(i18n::T(s.c_str()), -1, &font, PointF(0, 0), Format(Align::Left, false), &out);
  return out.Width + size * 0.13f;
}

namespace {
// The text a fit draws: unchanged `s` (so the drawing function still translates it) when it fits, else the translated, cut string.
FitResult FitIn(const std::wstring& s, float maxW, float size, const MeasureFn& measure) {
  const std::wstring shown = i18n::T(s.c_str());
  // (never shrunk below the launcher's minimum text size: a label that does not fit gets its "..." instead)
  const float minScale = minTextSize > 0 && size > 0 ? std::clamp(minTextSize / size, 0.78f, 1.0f) : 0.78f;
  FitResult r = FitLabel(shown, maxW, size, measure, minScale);
  if (!r.ellipsized) r.text = s;
  else if (g_audit) AuditNote(shown.c_str(), measure(shown, r.size), 0, maxW, 0);
  return r;
}
}  // namespace

FitResult FitOutlined(Graphics& g, const std::wstring& s, float maxW, float size) {
  return FitIn(s, maxW, size, [&](const std::wstring& t, float sz) { return ItemWidth(g, t, sz); });
}

FitResult FitPlain(Graphics& g, const std::wstring& s, float maxW, float size, bool bold) {
  return FitIn(s, maxW, size, [&](const std::wstring& t, float sz) { return PlainWidth(g, t, sz, bold); });
}

void Glyph(Graphics& g, RectF r, const std::wstring& label, bool round, ARGB ring) {
  SolidBrush fill(Color(235, 18, 22, 26));
  Pen edge(Color(ring), 1.6f);
  if (round) {
    g.FillEllipse(&fill, r);
    g.DrawEllipse(&edge, r);
  } else {
    GraphicsPath p;
    const float k = 4;
    p.AddArc(r.X, r.Y, k * 2, k * 2, 180, 90);
    p.AddArc(r.GetRight() - k * 2, r.Y, k * 2, k * 2, 270, 90);
    p.AddArc(r.GetRight() - k * 2, r.GetBottom() - k * 2, k * 2, k * 2, 0, 90);
    p.AddArc(r.X, r.GetBottom() - k * 2, k * 2, k * 2, 90, 90);
    p.CloseFigure();
    g.FillPath(&fill, &p);
    g.DrawPath(&edge, &p);
  }
  Outlined(g, label, RectF(r.X - 4, r.Y, r.Width + 8, r.Height), ItemFamily(), FontStyleBold, r.Height * 0.56f, col::silver,
           Align::Center, 0.0f, 0.0f);
}

namespace {
GraphicsPath* RoundRect(RectF r, float k) {
  auto* p = new GraphicsPath;
  p->AddArc(r.X, r.Y, k * 2, k * 2, 180, 90);
  p->AddArc(r.GetRight() - k * 2, r.Y, k * 2, k * 2, 270, 90);
  p->AddArc(r.GetRight() - k * 2, r.GetBottom() - k * 2, k * 2, k * 2, 0, 90);
  p->AddArc(r.X, r.GetBottom() - k * 2, k * 2, k * 2, 90, 90);
  p->CloseFigure();
  return p;
}
void GlyphText(Graphics& g, RectF r, const std::wstring& s, float size, ARGB c = col::silver) {
  Outlined(g, s, RectF(r.X - 6, r.Y, r.Width + 12, r.Height), ItemFamily(), FontStyleBold, size, c, Align::Center, 0.0f, 0.0f);
}
}  // namespace

float DrawGlyph(Graphics& g, float x, float y, float h, const glyphs::Glyph& gl, bool draw) {
  using glyphs::Kind;
  const SolidBrush dark(Color(235, 18, 22, 26));
  switch (gl.kind) {
    case Kind::FaceA: case Kind::FaceB: case Kind::FaceX: case Kind::FaceY: {
      if (!draw) return h;
      static const ARGB fills[4] = {0xFF3E9A32, 0xFFC93A30, 0xFF2F6FC4, 0xFFD9A81E};
      static const wchar_t* names[4] = {L"A", L"B", L"X", L"Y"};
      const int i = static_cast<int>(gl.kind) - static_cast<int>(Kind::FaceA);
      if (ctl::GlyphStyle() == 1) {  // PlayStation labels (same button): a steel disc with a drawn symbol, A = Cross, B = Circle, X = Square, Y = Triangle
        static const ARGB sym[4] = {0xFF5A80FF, 0xFFBD5A5A, 0xFFFFAFE4, 0xFF6EE86E};  // the game icons' colours (sharp_icons.h)
        Pen ring(Color(col::silverLo), 1.2f);
        g.FillEllipse(&dark, x, y, h, h);
        g.DrawEllipse(&ring, x, y, h, h);
        Pen ink{Color(sym[i]), std::max(1.6f, h * 0.12f)};  // (one width for all four)
        const float c = h * 0.5f, k = h * 0.2f;
        const auto smooth = g.GetSmoothingMode();
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        if (i == 0) {
          g.DrawLine(&ink, x + c - k, y + c - k, x + c + k, y + c + k);
          g.DrawLine(&ink, x + c - k, y + c + k, x + c + k, y + c - k);
        } else if (i == 1) {
          g.DrawEllipse(&ink, x + c - k, y + c - k, k * 2, k * 2);
        } else if (i == 2) {
          g.DrawRectangle(&ink, x + c - k, y + c - k, k * 2, k * 2);
        } else {
          const PointF t[3] = {{x + c, y + c - k * 1.1f}, {x + c + k * 1.15f, y + c + k * 0.9f}, {x + c - k * 1.15f, y + c + k * 0.9f}};
          g.DrawPolygon(&ink, t, 3);
        }
        g.SetSmoothingMode(smooth);
        return h;
      }
      SolidBrush fill{Color(fills[i])};
      Pen edge(Color(0xB0, 0, 0, 0), 1.2f);
      g.FillEllipse(&fill, x, y, h, h);
      g.DrawEllipse(&edge, x, y, h, h);
      GlyphText(g, RectF(x, y, h, h), names[i], h * 0.58f, i == 3 ? 0xFF1A1A1A : 0xFFF2F2F2);
      return h;
    }
    case Kind::LB: case Kind::RB: case Kind::LT: case Kind::RT: {
      const float w = h * 1.6f;
      if (!draw) return w;
      static const wchar_t* names[4] = {L"LB", L"RB", L"LT", L"RT"};
      const bool trig = gl.kind == Kind::LT || gl.kind == Kind::RT;
      const RectF r(x, y + h * 0.1f, w, h * 0.8f);
      std::unique_ptr<GraphicsPath> p(RoundRect(r, h * (trig ? 0.34f : 0.2f)));
      SolidBrush fill{Color(trig ? 0xFF3A444E : 0xFF2A323A)};
      Pen edge(Color(col::silverLo), 1.4f);
      g.FillPath(&fill, p.get());
      g.DrawPath(&edge, p.get());
      GlyphText(g, r, names[static_cast<int>(gl.kind) - static_cast<int>(Kind::LB)], h * 0.5f);
      return w;
    }
    case Kind::Start: case Kind::Back: {
      if (!draw) return h;
      Pen edge(Color(col::silverLo), 1.4f);
      g.FillEllipse(&dark, x, y, h, h);
      g.DrawEllipse(&edge, x, y, h, h);
      Pen ink(Color(col::silver), std::max(1.2f, h * 0.075f));
      if (gl.kind == Kind::Start) {  // three lines
        for (int i = -1; i <= 1; ++i) g.DrawLine(&ink, x + h * 0.28f, y + h * (0.5f + 0.15f * i), x + h * 0.72f, y + h * (0.5f + 0.15f * i));
      } else {  // two overlapping squares
        g.DrawRectangle(&ink, x + h * 0.27f, y + h * 0.34f, h * 0.27f, h * 0.24f);
        g.DrawRectangle(&ink, x + h * 0.44f, y + h * 0.44f, h * 0.27f, h * 0.24f);
      }
      return h;
    }
    case Kind::DPad: {
      if (!draw) return h;
      const float a = h / 3;  // arm width; the cross is h x h
      const RectF arms[4] = {RectF(x + a, y, a, a), RectF(x + a, y + 2 * a, a, a), RectF(x, y + a, a, a), RectF(x + 2 * a, y + a, a, a)};
      const int bits[4] = {glyphs::kUp, glyphs::kDown, glyphs::kLeft, glyphs::kRight};
      SolidBrush body{Color(0xFF2A323A)}, lit{Color(col::silver)};
      Pen edge(Color(col::silverLo), 1.2f);
      g.FillRectangle(&body, x + a, y, a, h);
      g.FillRectangle(&body, x, y + a, h, a);
      for (int i = 0; i < 4; ++i)
        if (gl.dirs & bits[i]) g.FillRectangle(&lit, arms[i].X + 1.5f, arms[i].Y + 1.5f, arms[i].Width - 3, arms[i].Height - 3);
      const PointF o[12] = {{x + a, y}, {x + 2 * a, y}, {x + 2 * a, y + a}, {x + h, y + a}, {x + h, y + 2 * a}, {x + 2 * a, y + 2 * a},
                            {x + 2 * a, y + h}, {x + a, y + h}, {x + a, y + 2 * a}, {x, y + 2 * a}, {x, y + a}, {x + a, y + a}};
      g.DrawPolygon(&edge, o, 12);
      return h;
    }
    case Kind::StickL: case Kind::StickR: {
      const bool arrow = !gl.label.empty();
      const float w = arrow ? h * 1.55f : h;
      if (!draw) return w;
      Pen edge(Color(col::silverLo), 1.6f);
      g.FillEllipse(&dark, x, y, h, h);
      g.DrawEllipse(&edge, x, y, h, h);
      GlyphText(g, RectF(x, y, h, h), gl.kind == Kind::StickL ? L"L" : L"R", h * 0.56f);
      if (arrow) GlyphText(g, RectF(x + h, y, h * 0.55f, h), gl.label, h * 0.5f);
      return w;
    }
    case Kind::Key: default: {
      const float tw = PlainWidth(g, gl.label, h * 0.5f, true);
      const float w = std::max(h * 1.15f, tw + h * 0.55f);
      if (draw) Glyph(g, RectF(x, y, w, h), gl.label, false, col::silverLo);
      return w;
    }
  }
}

float Legend(Graphics& g, float x, float y, float h, const std::vector<LegendItem>& items, float textSize, bool outlined, bool draw) {
  float cx = x;
  for (const LegendItem& it : items) {
    if (it.glyphs.empty()) continue;  // this device has no such control
    for (const glyphs::Glyph& gl : it.glyphs) cx += DrawGlyph(g, cx, y, h, gl, draw) + 5;
    cx += 3;
    const float tw = PlainWidth(g, it.text, textSize);
    if (draw) {
      if (outlined) Outlined(g, it.text, RectF(cx, y, tw + 20, h), ItemFamily(), FontStyleBold, textSize, pal.silver, Align::Left, 0.2f, 2.0f);
      else Plain(g, it.text, RectF(cx, y, tw + 20, h), textSize, pal.text);
    }
    cx += tw + 22;
  }
  return cx - x;
}

void Mark(Graphics& g, float x, float y, float size, bool ok) {
  SolidBrush b(Color(ok ? 0x337BC86C : 0x33E0453A));
  g.FillEllipse(&b, x, y, size, size);
  Pen p(Color(ok ? pal.ok : pal.bad), size * 0.12f);
  p.SetStartCap(LineCapRound);
  p.SetEndCap(LineCapRound);
  if (ok) {
    const PointF t[3] = {{x + size * 0.25f, y + size * 0.53f}, {x + size * 0.44f, y + size * 0.72f}, {x + size * 0.77f, y + size * 0.3f}};
    g.DrawLines(&p, t, 3);
  } else {
    g.DrawLine(&p, x + size * 0.3f, y + size * 0.3f, x + size * 0.7f, y + size * 0.7f);
    g.DrawLine(&p, x + size * 0.7f, y + size * 0.3f, x + size * 0.3f, y + size * 0.7f);
  }
}

void Progress(Graphics& g, RectF r, double fraction) {
  const float w = static_cast<float>(std::clamp(fraction, 0.0, 1.0)) * (r.Width - 4);
  if (look.kind == LookKind::System) {
    FillBox(g, look.cellSel, r, r.Height / 2);
    if (w > 0.5f) FillBox(g, pal.orange, RectF(r.X + 2, r.Y + 2, std::max(w, r.Height - 4), r.Height - 4), (r.Height - 4) / 2);
    return;
  }
  SolidBrush back(Color(220, 12, 14, 16));
  g.FillRectangle(&back, r);
  if (w > 0.5f) {
    LinearGradientBrush b(PointF(0, r.Y), PointF(0, r.GetBottom()), Color(pal.orangeHi), Color(pal.orangeLo));
    g.FillRectangle(&b, r.X + 2, r.Y + 2, w, r.Height - 4);
  }
  Pen edge(Color(160, 120, 130, 140), 1.0f);
  g.DrawRectangle(&edge, r);
}

void Popup(Graphics& g, RectF r) {
  if (look.kind == LookKind::System && !look.performance) Shadow(g, r, look.radius);
  FillBox(g, look.popup | 0xFF000000u, r, look.radius);  // opaque in every look: rows underneath must not show through
  EdgeBox(g, look.popupEdge, r, look.radius);
}

void Arrow(Graphics& g, float cx, float cy, float size, ARGB c, bool up) {
  const float s = size * 0.5f, d = up ? -1.0f : 1.0f;
  const PointF t[3] = {{cx - s, cy - d * s * 0.5f}, {cx + s, cy - d * s * 0.5f}, {cx, cy + d * s * 0.6f}};
  SolidBrush b{Color(c)};
  g.FillPolygon(&b, t, 3);
}

void ScrollBar(Graphics& g, RectF track, int first, int visible, int count) {
  if (count <= visible || visible <= 0) return;
  SolidBrush bg{Color(look.kind == LookKind::System ? look.cellSel : 0x40FFFFFF)};
  g.FillRectangle(&bg, track);
  const float h = std::max(14.0f, track.Height * static_cast<float>(visible) / static_cast<float>(count));
  const float y = track.Y + (track.Height - h) * static_cast<float>(first) / static_cast<float>(count - visible);
  FillBox(g, pal.orange, RectF(track.X, y, track.Width, h), look.kind == LookKind::System ? track.Width / 2 : 0);
}

}  // namespace hp2style
