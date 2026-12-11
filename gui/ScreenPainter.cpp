#include "ScreenPainter.h"

#include "KeyEncoder.h"
#include "KittyGraphics.h"
#include "Mosaic.h"
#include "VtScreen.h"

#include <array>
#include <cmath>
#include <map>
#include <memory>
#include <utility>

namespace QdlessGui
{
namespace
{
struct Rgbf
{
  double r = 0;
  double g = 0;
  double b = 0;
  bool operator==(const Rgbf& o) const { return r == o.r && g == o.g && b == o.b; }
  bool operator!=(const Rgbf& o) const { return !(*this == o); }
};

constexpr Rgbf kDefaultFg{0.85, 0.85, 0.85};
constexpr Rgbf kDefaultBg{0.0, 0.0, 0.0};

// xterm's default 256-colour palette
Rgbf indexed(int i)
{
  static const std::array<std::array<int, 3>, 16> base = {{{0, 0, 0},
                                                           {205, 0, 0},
                                                           {0, 205, 0},
                                                           {205, 205, 0},
                                                           {0, 0, 238},
                                                           {205, 0, 205},
                                                           {0, 205, 205},
                                                           {229, 229, 229},
                                                           {127, 127, 127},
                                                           {255, 0, 0},
                                                           {0, 255, 0},
                                                           {255, 255, 0},
                                                           {92, 92, 255},
                                                           {255, 0, 255},
                                                           {0, 255, 255},
                                                           {255, 255, 255}}};
  int r = 0;
  int g = 0;
  int b = 0;
  if (i < 16)
  {
    r = base[i][0];
    g = base[i][1];
    b = base[i][2];
  }
  else if (i < 232)
  {
    const int k = i - 16;
    const auto level = [](int v) { return v == 0 ? 0 : 55 + 40 * v; };
    r = level(k / 36);
    g = level((k / 6) % 6);
    b = level(k % 6);
  }
  else
    r = g = b = 8 + 10 * (i - 232);
  return {r / 255.0, g / 255.0, b / 255.0};
}

Rgbf resolve(const Color& c, const Rgbf& dflt)
{
  switch (c.kind)
  {
    case Color::Indexed:
      return indexed(c.index);
    case Color::Rgb:
      return {c.r / 255.0, c.g / 255.0, c.b / 255.0};
    case Color::Default:
    default:
      return dflt;
  }
}

void cellColours(const Attrs& a, Rgbf& fg, Rgbf& bg)
{
  fg = resolve(a.fg, kDefaultFg);
  bg = resolve(a.bg, kDefaultBg);
  if (a.reverse)
    std::swap(fg, bg);
  if (a.dim)
    fg = {fg.r * 0.6, fg.g * 0.6, fg.b * 0.6};
}

bool sameColor(const Color& a, const Color& b)
{
  return a.kind == b.kind && a.index == b.index && a.r == b.r && a.g == b.g && a.b == b.b;
}

bool sameAttrs(const Attrs& a, const Attrs& b)
{
  return sameColor(a.fg, b.fg) && sameColor(a.bg, b.bg) && a.bold == b.bold && a.dim == b.dim &&
         a.reverse == b.reverse && a.underline == b.underline;
}

struct SurfaceDeleter
{
  void operator()(cairo_surface_t* s) const { cairo_surface_destroy(s); }
};
using SurfacePtr = std::unique_ptr<cairo_surface_t, SurfaceDeleter>;

struct LayoutDeleter
{
  void operator()(PangoLayout* l) const { g_object_unref(l); }
};
}  // namespace

ScreenPainter::ScreenPainter(const std::string& fontDesc, double deviceScale)
{
  itsFont = pango_font_description_from_string(fontDesc.c_str());
  if (pango_font_description_get_size(itsFont) <= 0)
    pango_font_description_set_size(itsFont, 11 * PANGO_SCALE);
  // Work in device pixels: scale the point size instead of the context
  const double size = pango_font_description_get_size(itsFont) * deviceScale;
  if (pango_font_description_get_size_is_absolute(itsFont))
    pango_font_description_set_absolute_size(itsFont, size);
  else
    pango_font_description_set_size(itsFont, static_cast<int>(std::lround(size)));
  itsBoldFont = pango_font_description_copy(itsFont);
  pango_font_description_set_weight(itsBoldFont, PANGO_WEIGHT_BOLD);

  PangoFontMap* map = pango_cairo_font_map_get_default();
  PangoContext* ctx = pango_font_map_create_context(map);
  PangoFontMetrics* m = pango_context_get_metrics(ctx, itsFont, nullptr);
  const int width = std::max(pango_font_metrics_get_approximate_digit_width(m),
                             pango_font_metrics_get_approximate_char_width(m));
  const int ascent = pango_font_metrics_get_ascent(m);
  const int descent = pango_font_metrics_get_descent(m);
  itsMetrics.cellW = std::max(1, static_cast<int>(std::ceil(double(width) / PANGO_SCALE)));
  itsMetrics.cellH =
      std::max(1, static_cast<int>(std::ceil(double(ascent + descent) / PANGO_SCALE)));
  itsMetrics.ascent = static_cast<int>(std::lround(double(ascent) / PANGO_SCALE));
  pango_font_metrics_unref(m);
  g_object_unref(ctx);
}

ScreenPainter::~ScreenPainter()
{
  pango_font_description_free(itsFont);
  pango_font_description_free(itsBoldFont);
}

void ScreenPainter::paint(cairo_t* cr, const VtScreen& screen, const ImageStore& images) const
{
  cairo_save(cr);
  cairo_set_antialias(cr, CAIRO_ANTIALIAS_NONE);
  paintBackgrounds(cr, screen);
  paintImages(cr, screen, images);
  cairo_set_antialias(cr, CAIRO_ANTIALIAS_DEFAULT);
  paintText(cr, screen);
  cairo_restore(cr);
}

void ScreenPainter::paintBackgrounds(cairo_t* cr, const VtScreen& screen) const
{
  const int cw = itsMetrics.cellW;
  const int ch = itsMetrics.cellH;
  for (int r = 0; r < screen.rows(); ++r)
  {
    int c = 0;
    while (c < screen.cols())
    {
      Rgbf fg;
      Rgbf bg;
      const Cell& first = screen.at(r, c);
      if (first.imageId != 0)
        bg = kDefaultBg;  // transparent image pixels show the default background
      else
        cellColours(first.attrs, fg, bg);
      int end = c + 1;
      for (; end < screen.cols(); ++end)
      {
        const Cell& x = screen.at(r, end);
        Rgbf xfg;
        Rgbf xbg = kDefaultBg;
        if (x.imageId == 0)
          cellColours(x.attrs, xfg, xbg);
        if (xbg != bg)
          break;
      }
      cairo_set_source_rgb(cr, bg.r, bg.g, bg.b);
      cairo_rectangle(cr, c * cw, r * ch, (end - c) * cw, ch);
      cairo_fill(cr);
      c = end;
    }
  }
}

void ScreenPainter::paintImages(cairo_t* cr, const VtScreen& screen, const ImageStore& images) const
{
  const int cw = itsMetrics.cellW;
  const int ch = itsMetrics.cellH;
  std::map<int, SurfacePtr> surfaces;
  for (int r = 0; r < screen.rows(); ++r)
  {
    int c = 0;
    while (c < screen.cols())
    {
      const Cell& first = screen.at(r, c);
      if (first.imageId == 0)
      {
        ++c;
        continue;
      }
      // Merge a horizontal run of consecutive tiles of the same image
      int end = c + 1;
      while (end < screen.cols() && screen.at(r, end).imageId == first.imageId &&
             screen.at(r, end).imgCol == first.imgCol + (end - c) &&
             screen.at(r, end).imgRow == first.imgRow)
        ++end;

      auto it = surfaces.find(first.imageId);
      if (it == surfaces.end())
      {
        SurfacePtr surface;
        if (const Image* img = images.get(first.imageId))
          surface.reset(cairo_image_surface_create_for_data(
              reinterpret_cast<unsigned char*>(const_cast<std::uint32_t*>(img->argb.data())),
              CAIRO_FORMAT_ARGB32,
              img->w,
              img->h,
              img->w * 4));
        it = surfaces.emplace(first.imageId, std::move(surface)).first;
      }
      if (it->second)
      {
        cairo_save(cr);
        cairo_rectangle(cr, c * cw, r * ch, (end - c) * cw, ch);
        cairo_clip(cr);
        cairo_set_source_surface(
            cr, it->second.get(), (c - first.imgCol) * cw, (r - first.imgRow) * ch);
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_NEAREST);
        cairo_paint(cr);
        cairo_restore(cr);
      }
      c = end;
    }
  }
}

void ScreenPainter::paintText(cairo_t* cr, const VtScreen& screen) const
{
  const int cw = itsMetrics.cellW;
  const int ch = itsMetrics.cellH;
  std::unique_ptr<PangoLayout, LayoutDeleter> layout(pango_cairo_create_layout(cr));

  const auto draw = [&](const std::string& text, const Attrs& attrs, int row, int col)
  {
    Rgbf fg;
    Rgbf bg;
    cellColours(attrs, fg, bg);
    pango_layout_set_font_description(layout.get(), attrs.bold ? itsBoldFont : itsFont);
    pango_layout_set_text(layout.get(), text.data(), static_cast<int>(text.size()));
    cairo_set_source_rgb(cr, fg.r, fg.g, fg.b);
    const int baseline = pango_layout_get_baseline(layout.get()) / PANGO_SCALE;
    cairo_move_to(cr, col * cw, row * ch + itsMetrics.ascent - baseline);
    pango_cairo_show_layout(cr, layout.get());
  };

  // Mosaic glyphs are geometry: exact cell tiling, no font needed
  const auto drawMosaic = [&](const MosaicShape& shape, const Attrs& attrs, int row, int col)
  {
    Rgbf fg;
    Rgbf bg;
    cellColours(attrs, fg, bg);
    cairo_set_source_rgba(cr, fg.r, fg.g, fg.b, shape.alpha);
    for (const auto& poly : shape.polygons)
    {
      for (std::size_t i = 0; i < poly.size(); ++i)
      {
        const double x = (col + poly[i].x) * cw;
        const double y = (row + poly[i].y) * ch;
        if (i == 0)
          cairo_move_to(cr, x, y);
        else
          cairo_line_to(cr, x, y);
      }
      cairo_close_path(cr);
    }
    cairo_fill(cr);
  };

  for (int r = 0; r < screen.rows(); ++r)
  {
    int c = 0;
    while (c < screen.cols())
    {
      const Cell& first = screen.at(r, c);
      if (first.imageId != 0 || first.ch == U' ')
      {
        if (first.imageId == 0 && first.attrs.underline)
        {
          Rgbf fg;
          Rgbf bg;
          cellColours(first.attrs, fg, bg);
          cairo_set_source_rgb(cr, fg.r, fg.g, fg.b);
          cairo_rectangle(cr, c * cw, (r + 1) * ch - 1, cw, 1);
          cairo_fill(cr);
        }
        ++c;
        continue;
      }
      if (const auto shape = mosaicShape(first.ch))
      {
        drawMosaic(*shape, first.attrs, r, c);
        ++c;
        continue;
      }
      if (first.ch >= 0x80)
      {
        // Non-ASCII glyphs may come from a fallback font with other
        // advances: draw each on its own cell to keep the grid aligned.
        draw(utf8(first.ch), first.attrs, r, c);
        ++c;
        continue;
      }
      // ASCII run with identical attributes: one layout
      std::string run;
      int end = c;
      while (end < screen.cols())
      {
        const Cell& x = screen.at(r, end);
        if (x.imageId != 0 || x.ch >= 0x80 || x.ch == 0 || !sameAttrs(x.attrs, first.attrs))
          break;
        run += static_cast<char>(x.ch);
        ++end;
      }
      draw(run, first.attrs, r, c);
      if (first.attrs.underline)
      {
        cairo_rectangle(cr, c * cw, (r + 1) * ch - 1, (end - c) * cw, 1);
        cairo_fill(cr);
      }
      c = end;
    }
  }
}
}  // namespace QdlessGui
