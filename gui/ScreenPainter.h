#pragma once

// Renders a VtScreen and its Kitty images with Cairo + Pango, in device
// pixels. Fonts come from fontconfig, so glyphs the main monospace font lacks
// (sextants, braille) are taken from fallback fonts.

#include <pango/pangocairo.h>
#include <cairo.h>

#include <string>

namespace QdlessGui
{
class VtScreen;
class ImageStore;

struct FontMetrics
{
  int cellW = 0;  // device pixels
  int cellH = 0;
  int ascent = 0;
};

class ScreenPainter
{
 public:
  ScreenPainter(const std::string& fontDesc, double deviceScale);
  ~ScreenPainter();
  ScreenPainter(const ScreenPainter&) = delete;
  ScreenPainter& operator=(const ScreenPainter&) = delete;
  ScreenPainter(ScreenPainter&&) = delete;
  ScreenPainter& operator=(ScreenPainter&&) = delete;

  FontMetrics metrics() const { return itsMetrics; }

  // Paints the whole screen at the origin of `cr` (device pixel units).
  // Pixels right of / below the cell grid are left untouched.
  void paint(cairo_t* cr, const VtScreen& screen, const ImageStore& images) const;

 private:
  void paintBackgrounds(cairo_t* cr, const VtScreen& screen) const;
  void paintImages(cairo_t* cr, const VtScreen& screen, const ImageStore& images) const;
  void paintText(cairo_t* cr, const VtScreen& screen) const;

  PangoFontDescription* itsFont = nullptr;
  PangoFontDescription* itsBoldFont = nullptr;
  FontMetrics itsMetrics;
};
}  // namespace QdlessGui
