#define BOOST_TEST_MODULE MosaicTest
#include "Mosaic.h"

#include <boost/test/included/unit_test.hpp>

using QdlessGui::mosaicShape;
using QdlessGui::Point;

namespace
{
// Area covered by the shape, in cell units (polygons do not overlap)
double area(const QdlessGui::MosaicShape& s)
{
  double total = 0;
  for (const auto& poly : s.polygons)
  {
    double a = 0;
    for (std::size_t i = 0; i < poly.size(); ++i)
    {
      const Point& p = poly[i];
      const Point& q = poly[(i + 1) % poly.size()];
      a += p.x * q.y - q.x * p.y;
    }
    total += std::abs(a) / 2;
  }
  return total;
}

bool covers(const QdlessGui::MosaicShape& s, double x, double y)
{
  for (const auto& poly : s.polygons)
  {
    bool inside = false;
    for (std::size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++)
      if ((poly[i].y > y) != (poly[j].y > y) &&
          x < (poly[j].x - poly[i].x) * (y - poly[i].y) / (poly[j].y - poly[i].y) + poly[i].x)
        inside = !inside;
    if (inside)
      return true;
  }
  return false;
}
}  // namespace

BOOST_AUTO_TEST_CASE(not_a_mosaic)
{
  BOOST_CHECK(!mosaicShape(U'a'));
  BOOST_CHECK(!mosaicShape(U'─'));
  BOOST_CHECK(!mosaicShape(U'\U0001FB70'));
}

BOOST_AUTO_TEST_CASE(block_elements)
{
  const auto upper = mosaicShape(U'▀');
  BOOST_REQUIRE(upper);
  BOOST_CHECK_CLOSE(area(*upper), 0.5, 1e-9);
  BOOST_CHECK(covers(*upper, 0.5, 0.25));
  BOOST_CHECK(!covers(*upper, 0.5, 0.75));

  const auto full = mosaicShape(U'█');
  BOOST_REQUIRE(full);
  BOOST_CHECK_CLOSE(area(*full), 1.0, 1e-9);

  const auto lowerEighth = mosaicShape(U'▁');
  BOOST_REQUIRE(lowerEighth);
  BOOST_CHECK_CLOSE(area(*lowerEighth), 0.125, 1e-9);

  const auto leftEighth = mosaicShape(U'▏');
  BOOST_REQUIRE(leftEighth);
  BOOST_CHECK(covers(*leftEighth, 0.05, 0.5));
  BOOST_CHECK(!covers(*leftEighth, 0.2, 0.5));

  const auto upperEighth = mosaicShape(U'▔');
  BOOST_REQUIRE(upperEighth);
  BOOST_CHECK(covers(*upperEighth, 0.5, 0.05));

  const auto quadrants = mosaicShape(U'▚');  // TL + BR
  BOOST_REQUIRE(quadrants);
  BOOST_CHECK(covers(*quadrants, 0.25, 0.25));
  BOOST_CHECK(covers(*quadrants, 0.75, 0.75));
  BOOST_CHECK(!covers(*quadrants, 0.75, 0.25));

  const auto shade = mosaicShape(U'▒');
  BOOST_REQUIRE(shade);
  BOOST_CHECK_CLOSE(shade->alpha, 0.5, 1e-9);
  BOOST_CHECK_CLOSE(area(*shade), 1.0, 1e-9);
}

BOOST_AUTO_TEST_CASE(sextants)
{
  const auto tl = mosaicShape(U'\U0001FB00');  // mask 1 = top-left
  BOOST_REQUIRE(tl);
  BOOST_CHECK(covers(*tl, 0.25, 1.0 / 6));
  BOOST_CHECK(!covers(*tl, 0.75, 1.0 / 6));
  BOOST_CHECK_CLOSE(area(*tl), 1.0 / 6, 1e-9);

  // U+1FB13 is mask 20 (ML + BL), U+1FB14 skips mask 21 and is mask 22
  const auto m20 = mosaicShape(U'\U0001FB13');
  BOOST_REQUIRE(m20);
  BOOST_CHECK(covers(*m20, 0.25, 0.5) && covers(*m20, 0.25, 5.0 / 6));
  BOOST_CHECK(!covers(*m20, 0.25, 1.0 / 6));
  const auto m22 = mosaicShape(U'\U0001FB14');
  BOOST_REQUIRE(m22);
  BOOST_CHECK(covers(*m22, 0.75, 1.0 / 6) && covers(*m22, 0.25, 0.5));
  BOOST_CHECK(!covers(*m22, 0.25, 1.0 / 6));

  const auto last = mosaicShape(U'\U0001FB3B');  // mask 62: all but top-left
  BOOST_REQUIRE(last);
  BOOST_CHECK_CLOSE(area(*last), 5.0 / 6, 1e-9);
  BOOST_CHECK(!covers(*last, 0.25, 1.0 / 6));
}

BOOST_AUTO_TEST_CASE(braille)
{
  BOOST_CHECK(!mosaicShape(U'⠀') || mosaicShape(U'⠀')->polygons.empty());
  const auto dot1 = mosaicShape(U'⠁');
  BOOST_REQUIRE(dot1);
  BOOST_CHECK_EQUAL(dot1->polygons.size(), 1U);
  BOOST_CHECK(covers(*dot1, 0.25, 0.125));
  const auto dot8 = mosaicShape(U'⢀');  // bottom right
  BOOST_REQUIRE(dot8);
  BOOST_CHECK(covers(*dot8, 0.75, 0.875));
  BOOST_CHECK_EQUAL(mosaicShape(U'⣿')->polygons.size(), 8U);
}

BOOST_AUTO_TEST_CASE(corner_bevels)
{
  const auto ul = mosaicShape(U'\U0001FB57');  // upper-left corner triangle
  BOOST_REQUIRE(ul);
  BOOST_CHECK(covers(*ul, 0.05, 0.05));
  BOOST_CHECK(!covers(*ul, 0.6, 0.05));
  BOOST_CHECK_CLOSE(area(*ul), 0.5 * 0.5 * (1.0 / 3), 1e-9);
  const auto ur = mosaicShape(U'\U0001FB62');
  BOOST_REQUIRE(ur);
  BOOST_CHECK(covers(*ur, 0.95, 0.05));
  const auto ll = mosaicShape(U'\U0001FB3C');
  BOOST_REQUIRE(ll);
  BOOST_CHECK(covers(*ll, 0.05, 0.95));
  const auto lr = mosaicShape(U'\U0001FB47');
  BOOST_REQUIRE(lr);
  BOOST_CHECK(covers(*lr, 0.95, 0.95));
}
