#include "Mosaic.h"

namespace QdlessGui
{
namespace
{
std::vector<Point> rect(double x0, double y0, double x1, double y1)
{
  return {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
}

// Quadrant bits: 1 = TL, 2 = TR, 4 = BL, 8 = BR
MosaicShape quadrants(unsigned mask)
{
  MosaicShape s;
  if ((mask & 1U) != 0)
    s.polygons.push_back(rect(0, 0, 0.5, 0.5));
  if ((mask & 2U) != 0)
    s.polygons.push_back(rect(0.5, 0, 1, 0.5));
  if ((mask & 4U) != 0)
    s.polygons.push_back(rect(0, 0.5, 0.5, 1));
  if ((mask & 8U) != 0)
    s.polygons.push_back(rect(0.5, 0.5, 1, 1));
  return s;
}

std::optional<MosaicShape> blockElement(char32_t cp)
{
  MosaicShape s;
  if (cp == 0x2580)  // upper half
    s.polygons.push_back(rect(0, 0, 1, 0.5));
  else if (cp >= 0x2581 && cp <= 0x2588)  // lower 1/8 .. full
    s.polygons.push_back(rect(0, 1 - (cp - 0x2580) / 8.0, 1, 1));
  else if (cp >= 0x2589 && cp <= 0x258F)  // left 7/8 .. 1/8
    s.polygons.push_back(rect(0, 0, (0x2590 - cp) / 8.0, 1));
  else if (cp == 0x2590)  // right half
    s.polygons.push_back(rect(0.5, 0, 1, 1));
  else if (cp >= 0x2591 && cp <= 0x2593)  // light / medium / dark shade
  {
    s.polygons.push_back(rect(0, 0, 1, 1));
    s.alpha = (cp - 0x2590) / 4.0;
  }
  else if (cp == 0x2594)  // upper 1/8
    s.polygons.push_back(rect(0, 0, 1, 0.125));
  else if (cp == 0x2595)  // right 1/8
    s.polygons.push_back(rect(0.875, 0, 1, 1));
  else
  {
    // U+2596..259F quadrant combinations
    static constexpr unsigned kMasks[] = {4, 8, 1, 13, 9, 7, 11, 2, 6, 14};
    if (cp < 0x2596 || cp > 0x259F)
      return std::nullopt;
    return quadrants(kMasks[cp - 0x2596]);
  }
  return s;
}

MosaicShape sextant(char32_t cp)
{
  // U+1FB00 is mask 1; the code points skip masks 21 (left half) and 42
  // (right half), which exist as block elements. Bits: 0 TL, 1 TR, 2 ML,
  // 3 MR, 4 BL, 5 BR.
  unsigned mask = cp - 0x1FB00 + 1;
  if (mask >= 21)
    ++mask;
  if (mask >= 42)
    ++mask;
  MosaicShape s;
  for (unsigned bit = 0; bit < 6; ++bit)
    if ((mask & (1U << bit)) != 0)
    {
      const double x = (bit % 2) * 0.5;
      const double y = (bit / 2) / 3.0;
      s.polygons.push_back(rect(x, y, x + 0.5, y + 1.0 / 3));
    }
  return s;
}

MosaicShape braille(char32_t cp)
{
  // Dot bits: 0..2 left column rows 0..2, 3..5 right column rows 0..2,
  // 6 left row 3, 7 right row 3
  static constexpr int kCol[8] = {0, 0, 0, 1, 1, 1, 0, 1};
  static constexpr int kRow[8] = {0, 1, 2, 0, 1, 2, 3, 3};
  const unsigned bits = cp - 0x2800;
  MosaicShape s;
  for (int i = 0; i < 8; ++i)
    if ((bits & (1U << i)) != 0)
    {
      const double cx = 0.25 + 0.5 * kCol[i];
      const double cy = 0.125 + 0.25 * kRow[i];
      s.polygons.push_back(rect(cx - 0.12, cy - 0.06, cx + 0.12, cy + 0.06));
    }
  return s;
}
}  // namespace

std::optional<MosaicShape> mosaicShape(char32_t cp)
{
  if (cp >= 0x2580 && cp <= 0x259F)
    return blockElement(cp);
  if (cp >= 0x2800 && cp <= 0x28FF)
    return braille(cp);
  if (cp >= 0x1FB00 && cp <= 0x1FB3B)
    return sextant(cp);

  // Corner bevels: triangle from an edge midpoint to the 1/3 mark
  MosaicShape s;
  switch (cp)
  {
    case 0x1FB3C:  // lower left
      s.polygons.push_back({{0, 2.0 / 3}, {0.5, 1}, {0, 1}});
      return s;
    case 0x1FB47:  // lower right
      s.polygons.push_back({{1, 2.0 / 3}, {1, 1}, {0.5, 1}});
      return s;
    case 0x1FB57:  // upper left
      s.polygons.push_back({{0, 0}, {0.5, 0}, {0, 1.0 / 3}});
      return s;
    case 0x1FB62:  // upper right
      s.polygons.push_back({{0.5, 0}, {1, 0}, {1, 1.0 / 3}});
      return s;
    default:
      return std::nullopt;
  }
}
}  // namespace QdlessGui
