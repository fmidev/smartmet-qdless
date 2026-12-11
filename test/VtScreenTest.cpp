#define BOOST_TEST_MODULE VtScreenTest
#include "VtScreen.h"

#include <boost/test/included/unit_test.hpp>

#include <algorithm>
#include <string>

using QdlessGui::VtScreen;

namespace
{
void write(VtScreen& s, const std::u32string& text)
{
  for (char32_t ch : text)
    s.putChar(ch);
}

std::u32string row(const VtScreen& s, int r)
{
  std::u32string out;
  for (int c = 0; c < s.cols(); ++c)
    out += s.at(r, c).ch;
  return out;
}
}  // namespace

BOOST_AUTO_TEST_CASE(put_and_wrap)
{
  VtScreen s(3, 4, 8, 16);
  write(s, U"abcde");
  BOOST_CHECK(row(s, 0) == U"abcd");
  BOOST_CHECK(s.at(1, 0).ch == U'e');

  VtScreen t(3, 4, 8, 16);
  t.setAutowrap(false);
  write(t, U"abcde");
  BOOST_CHECK(row(t, 0) == U"abce");
  BOOST_CHECK(t.at(1, 0).ch == U' ');
}

BOOST_AUTO_TEST_CASE(pending_wrap_is_deferred)
{
  // xterm: writing the last column leaves the cursor there; the wrap happens
  // only when the next printable arrives. A CR after the last column must
  // not have advanced the row.
  VtScreen s(3, 4, 8, 16);
  write(s, U"abcd");
  s.carriageReturn();
  write(s, U"x");
  BOOST_CHECK(row(s, 0) == U"xbcd");
}

BOOST_AUTO_TEST_CASE(dec_graphics_maps_box)
{
  VtScreen s(2, 4, 8, 16);
  s.setDecGraphics(true);
  write(s, U"qxl");
  BOOST_CHECK(s.at(0, 0).ch == U'─');
  BOOST_CHECK(s.at(0, 1).ch == U'│');
  BOOST_CHECK(s.at(0, 2).ch == U'┌');
  s.setDecGraphics(false);
  write(s, U"q");
  BOOST_CHECK(s.at(0, 3).ch == U'q');
}

BOOST_AUTO_TEST_CASE(scroll_region_linefeed)
{
  VtScreen s(4, 2, 8, 16);
  for (int r = 0; r < 4; ++r)
  {
    s.moveTo(r, 0);
    s.putChar(static_cast<char32_t>(U'0' + r));
  }
  s.setScrollRegion(1, 2);
  s.moveTo(2, 0);
  s.lineFeed();
  BOOST_CHECK(s.at(0, 0).ch == U'0');
  BOOST_CHECK(s.at(1, 0).ch == U'2');
  BOOST_CHECK(s.at(2, 0).ch == U' ');
  BOOST_CHECK(s.at(3, 0).ch == U'3');
}

BOOST_AUTO_TEST_CASE(erase_modes)
{
  VtScreen s(3, 4, 8, 16);
  for (int r = 0; r < 3; ++r)
  {
    s.moveTo(r, 0);
    write(s, U"abcd");
  }
  s.attrs().bg = {QdlessGui::Color::Indexed, 4, 0, 0, 0};
  s.moveTo(1, 2);
  s.eraseInLine(0);
  BOOST_CHECK(row(s, 1) == U"ab  ");
  BOOST_CHECK(s.at(1, 3).attrs.bg.kind == QdlessGui::Color::Indexed);  // bce
  BOOST_CHECK(s.at(1, 3).attrs.bg.index == 4);
  s.moveTo(1, 1);
  s.eraseInLine(1);
  BOOST_CHECK(row(s, 1) == U"    ");
  s.moveTo(0, 0);
  write(s, U"abcd");
  s.moveTo(0, 2);
  s.eraseInLine(2);
  BOOST_CHECK(row(s, 0) == U"    ");

  s.moveTo(2, 0);
  write(s, U"wxyz");
  s.moveTo(1, 1);
  s.eraseInDisplay(1);  // start of screen to cursor inclusive
  BOOST_CHECK(row(s, 2) == U"wxyz");
  s.moveTo(1, 1);
  s.eraseInDisplay(0);  // cursor to end
  BOOST_CHECK(row(s, 2) == U"    ");
  s.moveTo(0, 0);
  write(s, U"q");
  s.eraseInDisplay(2);
  BOOST_CHECK(row(s, 0) == U"    ");
}

BOOST_AUTO_TEST_CASE(erase_chars)
{
  VtScreen s(1, 5, 8, 16);
  write(s, U"abcde");
  s.moveTo(0, 1);
  s.eraseChars(2);
  BOOST_CHECK(row(s, 0) == U"a  de");
  BOOST_CHECK(s.cursorCol() == 1);
}

BOOST_AUTO_TEST_CASE(insert_delete)
{
  VtScreen s(3, 5, 8, 16);
  write(s, U"abcde");
  s.moveTo(0, 1);
  s.insertChars(2);
  BOOST_CHECK(row(s, 0) == U"a  bc");
  s.deleteChars(2);
  BOOST_CHECK(row(s, 0) == U"abc  ");

  for (int r = 0; r < 3; ++r)
  {
    s.moveTo(r, 0);
    s.putChar(static_cast<char32_t>(U'0' + r));
  }
  s.moveTo(1, 3);
  s.insertLines(1);
  BOOST_CHECK(s.at(0, 0).ch == U'0');
  BOOST_CHECK(s.at(1, 0).ch == U' ');
  BOOST_CHECK(s.at(2, 0).ch == U'1');
  BOOST_CHECK(s.cursorCol() == 0);  // IL homes the column
  s.deleteLines(1);
  BOOST_CHECK(s.at(1, 0).ch == U'1');
  BOOST_CHECK(s.at(2, 0).ch == U' ');
}

BOOST_AUTO_TEST_CASE(repeat_last)
{
  VtScreen s(1, 5, 8, 16);
  write(s, U"x");
  s.repeatLast(3);
  BOOST_CHECK(row(s, 0) == U"xxxx ");
}

BOOST_AUTO_TEST_CASE(save_restore_and_alt_screen)
{
  VtScreen s(2, 4, 8, 16);
  write(s, U"ab");
  s.useAltScreen(true);
  BOOST_CHECK(row(s, 0) == U"    ");
  s.moveTo(1, 3);
  write(s, U"z");
  s.useAltScreen(false);
  BOOST_CHECK(row(s, 0) == U"ab  ");
  BOOST_CHECK(s.cursorRow() == 0);
  BOOST_CHECK(s.cursorCol() == 2);

  s.moveTo(1, 1);
  s.saveCursor();
  s.moveTo(0, 0);
  s.restoreCursor();
  BOOST_CHECK(s.cursorRow() == 1);
  BOOST_CHECK(s.cursorCol() == 1);
}

BOOST_AUTO_TEST_CASE(text_punches_image_cell)
{
  VtScreen s(4, 6, 8, 16);
  s.moveTo(0, 0);
  s.placeImage(7, 32, 32);  // 4 x 2 cells
  for (int r = 0; r < 2; ++r)
    for (int c = 0; c < 4; ++c)
    {
      BOOST_CHECK(s.at(r, c).imageId == 7);
      BOOST_CHECK(s.at(r, c).imgCol == c);
      BOOST_CHECK(s.at(r, c).imgRow == r);
    }
  BOOST_CHECK(s.at(0, 4).imageId == 0);
  BOOST_CHECK(s.cursorRow() == 0);  // placement does not move the cursor
  BOOST_CHECK(s.cursorCol() == 0);

  s.moveTo(0, 1);
  s.putChar(U'x');
  BOOST_CHECK(s.at(0, 1).imageId == 0);
  BOOST_CHECK(s.at(0, 1).ch == U'x');
  BOOST_CHECK(s.at(0, 0).imageId == 7);
  BOOST_CHECK(s.at(0, 2).imageId == 7);
}

BOOST_AUTO_TEST_CASE(erase_display_clears_images)
{
  VtScreen s(2, 2, 8, 16);
  s.placeImage(3, 16, 32);
  s.eraseInDisplay(2);
  BOOST_CHECK(s.referencedImageIds().empty());
}

BOOST_AUTO_TEST_CASE(resize_drops_out_of_range_placements)
{
  VtScreen s(10, 10, 8, 16);
  s.moveTo(0, 0);
  s.placeImage(1, 16, 16);  // 2 x 1 at top-left
  s.moveTo(8, 8);
  s.placeImage(2, 16, 32);  // 2 x 2 at bottom-right
  auto ids = s.referencedImageIds();
  BOOST_CHECK_EQUAL(ids.size(), 2U);

  s.resize(5, 5, 8, 16);
  ids = s.referencedImageIds();
  BOOST_REQUIRE_EQUAL(ids.size(), 1U);
  BOOST_CHECK_EQUAL(ids[0], 1);
  BOOST_CHECK(s.cursorRow() < 5);
  BOOST_CHECK(s.cursorCol() < 5);
}

BOOST_AUTO_TEST_CASE(generation_bumps)
{
  VtScreen s(2, 2, 8, 16);
  const auto g0 = s.generation();
  s.putChar(U'a');
  BOOST_CHECK(s.generation() > g0);
}
