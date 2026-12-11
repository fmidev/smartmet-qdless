#pragma once

// Geometry of block-mosaic glyphs, drawn by the painter instead of taken from
// a font: block elements (U+2580..259F), braille (U+2800..28FF), sextants
// (U+1FB00..1FB3B) and the four corner bevels qdless' SmallTriangle style
// uses. Fonts often lack these ranges, and font glyphs leave seams between
// cells; drawn shapes tile exactly. Coordinates are in cell units:
// (0,0) top-left, (1,1) bottom-right.

#include <optional>
#include <vector>

namespace QdlessGui
{
struct Point
{
  double x = 0;
  double y = 0;
};

struct MosaicShape
{
  std::vector<std::vector<Point>> polygons;  // filled with the foreground colour
  double alpha = 1.0;                        // < 1 for the shade characters
};

std::optional<MosaicShape> mosaicShape(char32_t cp);
}  // namespace QdlessGui
