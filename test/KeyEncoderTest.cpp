#define BOOST_TEST_MODULE KeyEncoderTest
#include "KeyEncoder.h"
#include "VtParser.h"

#include <boost/test/included/unit_test.hpp>

using namespace QdlessGui;

namespace
{
KeyEvent key(Key k, bool ctrl = false, bool alt = false, bool shift = false)
{
  KeyEvent e;
  e.key = k;
  e.ctrl = ctrl;
  e.alt = alt;
  e.shift = shift;
  return e;
}

KeyEvent chr(char32_t ch, bool ctrl = false, bool alt = false)
{
  KeyEvent e;
  e.key = Key::Char;
  e.ch = ch;
  e.ctrl = ctrl;
  e.alt = alt;
  return e;
}

MouseEvent mouse(MouseAction a, int button, int row, int col, bool held = false)
{
  MouseEvent e;
  e.action = a;
  e.button = button;
  e.row = row;
  e.col = col;
  e.anyButtonHeld = held;
  return e;
}
}  // namespace

BOOST_AUTO_TEST_CASE(arrows_app_cursor)
{
  Modes m;
  BOOST_CHECK_EQUAL(encodeKey(key(Key::Up), m), "\x1b[A");
  BOOST_CHECK_EQUAL(encodeKey(key(Key::Left), m), "\x1b[D");
  BOOST_CHECK_EQUAL(encodeKey(key(Key::Home), m), "\x1b[H");
  m.appCursor = true;
  BOOST_CHECK_EQUAL(encodeKey(key(Key::Up), m), "\x1bOA");
  BOOST_CHECK_EQUAL(encodeKey(key(Key::Right), m), "\x1bOC");
  BOOST_CHECK_EQUAL(encodeKey(key(Key::End), m), "\x1bOF");
}

BOOST_AUTO_TEST_CASE(modified_arrow)
{
  Modes m;
  m.appCursor = true;
  BOOST_CHECK_EQUAL(encodeKey(key(Key::Up, true), m), "\x1b[1;5A");
  BOOST_CHECK_EQUAL(encodeKey(key(Key::Down, false, false, true), m), "\x1b[1;2B");
  BOOST_CHECK_EQUAL(encodeKey(key(Key::Left, true, true, true), m), "\x1b[1;8D");
}

BOOST_AUTO_TEST_CASE(function_keys)
{
  Modes m;
  BOOST_CHECK_EQUAL(encodeKey(key(Key::F1), m), "\x1bOP");
  BOOST_CHECK_EQUAL(encodeKey(key(Key::F4), m), "\x1bOS");
  BOOST_CHECK_EQUAL(encodeKey(key(Key::F5), m), "\x1b[15~");
  BOOST_CHECK_EQUAL(encodeKey(key(Key::F8), m), "\x1b[19~");
  BOOST_CHECK_EQUAL(encodeKey(key(Key::F9), m), "\x1b[20~");
  BOOST_CHECK_EQUAL(encodeKey(key(Key::F11), m), "\x1b[23~");
  BOOST_CHECK_EQUAL(encodeKey(key(Key::F12), m), "\x1b[24~");
  BOOST_CHECK_EQUAL(encodeKey(key(Key::F5, false, false, true), m), "\x1b[15;2~");
  BOOST_CHECK_EQUAL(encodeKey(key(Key::F1, true), m), "\x1b[1;5P");
}

BOOST_AUTO_TEST_CASE(editing_keys)
{
  Modes m;
  BOOST_CHECK_EQUAL(encodeKey(key(Key::PageUp), m), "\x1b[5~");
  BOOST_CHECK_EQUAL(encodeKey(key(Key::PageDown), m), "\x1b[6~");
  BOOST_CHECK_EQUAL(encodeKey(key(Key::Insert), m), "\x1b[2~");
  BOOST_CHECK_EQUAL(encodeKey(key(Key::Delete), m), "\x1b[3~");
  BOOST_CHECK_EQUAL(encodeKey(key(Key::Enter), m), "\r");
  BOOST_CHECK_EQUAL(encodeKey(key(Key::Backspace), m), "\x7f");
  BOOST_CHECK_EQUAL(encodeKey(key(Key::Tab), m), "\t");
  BOOST_CHECK_EQUAL(encodeKey(key(Key::Tab, false, false, true), m), "\x1b[Z");
}

BOOST_AUTO_TEST_CASE(esc_is_single_byte)
{
  Modes m;
  BOOST_CHECK_EQUAL(encodeKey(key(Key::Esc), m), "\x1b");
}

BOOST_AUTO_TEST_CASE(utf8_char)
{
  Modes m;
  BOOST_CHECK_EQUAL(encodeKey(chr(U'a'), m), "a");
  BOOST_CHECK_EQUAL(encodeKey(chr(U'ä'), m), "\xc3\xa4");
  BOOST_CHECK_EQUAL(encodeKey(chr(U'€'), m), "\xe2\x82\xac");
  BOOST_CHECK_EQUAL(encodeKey(chr(U'x', false, true), m), "\x1bx");
}

BOOST_AUTO_TEST_CASE(ctrl_letter)
{
  Modes m;
  BOOST_CHECK_EQUAL(encodeKey(chr(U'a', true), m), "\x01");
  BOOST_CHECK_EQUAL(encodeKey(chr(U'Z', true), m), "\x1a");
  BOOST_CHECK_EQUAL(encodeKey(chr(U' ', true), m), std::string(1, '\0'));
}

BOOST_AUTO_TEST_CASE(sgr_press_release_wheel)
{
  Modes m;
  m.mouseTracking = 1000;
  m.sgrMouse = true;
  BOOST_CHECK_EQUAL(*encodeMouse(mouse(MouseAction::Press, 0, 4, 9), m), "\x1b[<0;10;5M");
  BOOST_CHECK_EQUAL(*encodeMouse(mouse(MouseAction::Release, 0, 4, 9), m), "\x1b[<0;10;5m");
  BOOST_CHECK_EQUAL(*encodeMouse(mouse(MouseAction::Press, 2, 0, 0), m), "\x1b[<2;1;1M");
  BOOST_CHECK_EQUAL(*encodeMouse(mouse(MouseAction::WheelUp, 0, 1, 1), m), "\x1b[<64;2;2M");
  BOOST_CHECK_EQUAL(*encodeMouse(mouse(MouseAction::WheelDown, 0, 1, 1), m), "\x1b[<65;2;2M");
  auto e = mouse(MouseAction::Press, 0, 0, 0);
  e.ctrl = true;
  e.shift = true;
  BOOST_CHECK_EQUAL(*encodeMouse(e, m), "\x1b[<20;1;1M");
}

BOOST_AUTO_TEST_CASE(x10_encoding)
{
  Modes m;
  m.mouseTracking = 1000;
  BOOST_CHECK_EQUAL(*encodeMouse(mouse(MouseAction::Press, 0, 4, 9), m),
                    std::string("\x1b[M") + char(32) + char(32 + 10) + char(32 + 5));
  BOOST_CHECK_EQUAL(*encodeMouse(mouse(MouseAction::Release, 0, 4, 9), m),
                    std::string("\x1b[M") + char(32 + 3) + char(32 + 10) + char(32 + 5));
  // Coordinates beyond the X10 range are not reportable
  BOOST_CHECK(!encodeMouse(mouse(MouseAction::Press, 0, 0, 300), m));
}

BOOST_AUTO_TEST_CASE(motion_only_when_tracking)
{
  Modes m;
  m.sgrMouse = true;
  BOOST_CHECK(!encodeMouse(mouse(MouseAction::Press, 0, 0, 0), m));  // tracking off
  m.mouseTracking = 1000;
  BOOST_CHECK(!encodeMouse(mouse(MouseAction::Motion, 0, 0, 0, true), m));
  m.mouseTracking = 1002;
  BOOST_CHECK(!encodeMouse(mouse(MouseAction::Motion, 0, 0, 0, false), m));
  BOOST_CHECK_EQUAL(*encodeMouse(mouse(MouseAction::Motion, 0, 2, 3, true), m), "\x1b[<32;4;3M");
  m.mouseTracking = 1003;
  BOOST_CHECK_EQUAL(*encodeMouse(mouse(MouseAction::Motion, 0, 2, 3, false), m), "\x1b[<35;4;3M");
}
