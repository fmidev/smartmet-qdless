#define BOOST_TEST_MODULE VtParserTest
#include "VtParser.h"
#include "VtScreen.h"

#include <boost/test/included/unit_test.hpp>

#include <string>
#include <vector>

using QdlessGui::VtParser;
using QdlessGui::VtScreen;

namespace
{
VtParser::ApcHandler noApc()
{
  return [](std::string_view) { return std::string(); };
}
}  // namespace

BOOST_AUTO_TEST_CASE(split_utf8_and_csi)
{
  VtScreen s(24, 80, 9, 18);
  VtParser p(s, noApc());
  p.feed("\xe2\x96");
  p.feed("\x88\x1b[");
  p.feed("2;3H");
  BOOST_CHECK(s.at(0, 0).ch == U'█');
  BOOST_CHECK_EQUAL(s.cursorRow(), 1);
  BOOST_CHECK_EQUAL(s.cursorCol(), 2);
  BOOST_CHECK_EQUAL(p.unknownCount(), 0U);
}

BOOST_AUTO_TEST_CASE(sgr_truecolor_and_256)
{
  VtScreen s(2, 10, 9, 18);
  VtParser p(s, noApc());
  p.feed("\x1b[38;2;1;2;3;48;5;196mX");
  const auto& a = s.at(0, 0).attrs;
  BOOST_CHECK(a.fg.kind == QdlessGui::Color::Rgb);
  BOOST_CHECK(a.fg.r == 1 && a.fg.g == 2 && a.fg.b == 3);
  BOOST_CHECK(a.bg.kind == QdlessGui::Color::Indexed);
  BOOST_CHECK_EQUAL(a.bg.index, 196);
}

BOOST_AUTO_TEST_CASE(sgr_basic_colours_and_reset)
{
  VtScreen s(2, 10, 9, 18);
  VtParser p(s, noApc());
  p.feed("\x1b[1;2;7;4;31;102mA\x1b[22;27;24;39;49mB\x1b[0;95mC\x1b[mD");
  const auto& a = s.at(0, 0).attrs;
  BOOST_CHECK(a.bold && a.dim && a.reverse && a.underline);
  BOOST_CHECK(a.fg.kind == QdlessGui::Color::Indexed && a.fg.index == 1);
  BOOST_CHECK(a.bg.kind == QdlessGui::Color::Indexed && a.bg.index == 10);
  const auto& b = s.at(0, 1).attrs;
  BOOST_CHECK(!b.bold && !b.dim && !b.reverse && !b.underline);
  BOOST_CHECK(b.fg.kind == QdlessGui::Color::Default && b.bg.kind == QdlessGui::Color::Default);
  BOOST_CHECK(s.at(0, 2).attrs.fg.index == 13);
  BOOST_CHECK(s.at(0, 3).attrs.fg.kind == QdlessGui::Color::Default);
}

BOOST_AUTO_TEST_CASE(device_replies)
{
  VtScreen s(24, 80, 9, 18);
  VtParser p(s, noApc());
  p.feed("\x1b[c\x1b[16t");
  BOOST_CHECK_EQUAL(p.takeReplies(), std::string("\x1b[?62;22c\x1b[6;18;9t"));
  BOOST_CHECK_EQUAL(p.takeReplies(), std::string());
  p.feed("\x1b[5;7H\x1b[6n\x1b[14t");
  BOOST_CHECK_EQUAL(p.takeReplies(), std::string("\x1b[5;7R\x1b[4;432;720t"));
}

BOOST_AUTO_TEST_CASE(sync_frame)
{
  VtScreen s(2, 2, 9, 18);
  VtParser p(s, noApc());
  BOOST_CHECK(p.frameComplete());
  p.feed("\x1b[?2026h");
  BOOST_CHECK(!p.frameComplete());
  p.feed("x\x1b[?2026l");
  BOOST_CHECK(p.frameComplete());
}

BOOST_AUTO_TEST_CASE(mouse_modes)
{
  VtScreen s(2, 2, 9, 18);
  VtParser p(s, noApc());
  p.feed("\x1b[?1000;1006h");
  BOOST_CHECK_EQUAL(p.modes().mouseTracking, 1000);
  BOOST_CHECK(p.modes().sgrMouse);
  p.feed("\x1b[?1003h");
  BOOST_CHECK_EQUAL(p.modes().mouseTracking, 1003);
  p.feed("\x1b[?1003l\x1b[?1006l");
  BOOST_CHECK_EQUAL(p.modes().mouseTracking, 0);
  BOOST_CHECK(!p.modes().sgrMouse);
}

BOOST_AUTO_TEST_CASE(cursor_and_keypad_modes)
{
  VtScreen s(2, 2, 9, 18);
  VtParser p(s, noApc());
  p.feed("\x1b[?1h\x1b=\x1b[?25l");
  BOOST_CHECK(p.modes().appCursor);
  BOOST_CHECK(p.modes().appKeypad);
  BOOST_CHECK(!p.modes().cursorVisible);
  p.feed("\x1b[?1l\x1b>\x1b[?25h");
  BOOST_CHECK(!p.modes().appCursor);
  BOOST_CHECK(!p.modes().appKeypad);
  BOOST_CHECK(p.modes().cursorVisible);
}

BOOST_AUTO_TEST_CASE(apc_routed)
{
  VtScreen s(2, 2, 9, 18);
  std::vector<std::string> seen;
  VtParser p(s,
             [&](std::string_view body)
             {
               seen.emplace_back(body);
               return std::string("\x1b_Gi=31;OK\x1b\\");
             });
  p.feed("\x1b_Gi=31,a=q;AA");
  p.feed("AA\x1b");
  p.feed("\\z");
  BOOST_REQUIRE_EQUAL(seen.size(), 1U);
  BOOST_CHECK_EQUAL(seen[0], "Gi=31,a=q;AAAA");
  BOOST_CHECK_EQUAL(p.takeReplies(), std::string("\x1b_Gi=31;OK\x1b\\"));
  BOOST_CHECK(s.at(0, 0).ch == U'z');
}

BOOST_AUTO_TEST_CASE(osc_and_dcs_ignored)
{
  VtScreen s(2, 4, 9, 18);
  VtParser p(s, noApc());
  p.feed(
      "\x1b]0;title\x07"
      "a\x1b]2;t\x1b\\"
      "b\x1bPq#0;1;2\x1b\\"
      "c");
  BOOST_CHECK(s.at(0, 0).ch == U'a');
  BOOST_CHECK(s.at(0, 1).ch == U'b');
  BOOST_CHECK(s.at(0, 2).ch == U'c');
  BOOST_CHECK_EQUAL(p.unknownCount(), 0U);
}

BOOST_AUTO_TEST_CASE(edit_sequences)
{
  VtScreen s(4, 6, 9, 18);
  VtParser p(s, noApc());
  p.feed("abcdef\x1b[1;3H\x1b[2P");  // delete 2 at col 2
  BOOST_CHECK(s.at(0, 2).ch == U'e');
  p.feed("\x1b[2@");  // insert 2
  BOOST_CHECK(s.at(0, 2).ch == U' ' && s.at(0, 4).ch == U'e');
  p.feed("\x1b[3X");  // erase 3
  BOOST_CHECK(s.at(0, 4).ch == U' ');
  p.feed("\x1b[2;1Hx\x1b[3b");  // REP
  BOOST_CHECK(s.at(1, 3).ch == U'x');
  p.feed("\x1b[2;3r");  // scroll region rows 2..3 (1-based) homes cursor
  BOOST_CHECK_EQUAL(s.cursorRow(), 0);
  p.feed("\x1b[4;1Hq\x1b[A\x1b[C\x1b[2D\x1b[B");  // relative moves
  BOOST_CHECK_EQUAL(s.cursorRow(), 3);
  BOOST_CHECK_EQUAL(s.cursorCol(), 0);
  p.feed("\x1b[3G\x1b[2d");  // CHA / VPA
  BOOST_CHECK_EQUAL(s.cursorCol(), 2);
  BOOST_CHECK_EQUAL(s.cursorRow(), 1);
  p.feed("\x1b(0q\x1b(Bq");
  BOOST_CHECK(s.at(1, 2).ch == U'─');
  BOOST_CHECK(s.at(1, 3).ch == U'q');
  BOOST_CHECK_EQUAL(p.unknownCount(), 0U);
}

BOOST_AUTO_TEST_CASE(c0_controls)
{
  VtScreen s(3, 10, 9, 18);
  VtParser p(s, noApc());
  p.feed("ab\bc\r\nd\te\x07");
  BOOST_CHECK(s.at(0, 1).ch == U'c');
  BOOST_CHECK(s.at(1, 0).ch == U'd');
  BOOST_CHECK(s.at(1, 8).ch == U'e');
}

BOOST_AUTO_TEST_CASE(alt_screen_and_autowrap)
{
  VtScreen s(2, 3, 9, 18);
  VtParser p(s, noApc());
  p.feed("ab\x1b[?1049hzz\x1b[?1049l");
  BOOST_CHECK(s.at(0, 0).ch == U'a');
  BOOST_CHECK_EQUAL(s.cursorCol(), 2);
  p.feed("\x1b[?7l\x1b[1;1Hwxyz");
  BOOST_CHECK(s.at(0, 2).ch == U'z');
  BOOST_CHECK(s.at(1, 0).ch == U' ');
}

BOOST_AUTO_TEST_CASE(invalid_utf8_replaced)
{
  VtScreen s(1, 4, 9, 18);
  VtParser p(s, noApc());
  p.feed(
      "\xff"
      "a");
  BOOST_CHECK(s.at(0, 0).ch == U'�');
  BOOST_CHECK(s.at(0, 1).ch == U'a');
}

BOOST_AUTO_TEST_CASE(unknown_counted)
{
  VtScreen s(2, 4, 9, 18);
  VtParser p(s, noApc());
  p.feed("\x1b[5Zab");
  BOOST_CHECK_EQUAL(p.unknownCount(), 1U);
  BOOST_REQUIRE(!p.unknownSamples().empty());
  BOOST_CHECK_EQUAL(p.unknownSamples()[0], "CSI 5Z");
  BOOST_CHECK(s.at(0, 0).ch == U'a');
  BOOST_CHECK(s.at(0, 1).ch == U'b');
}
