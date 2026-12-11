#define BOOST_TEST_MODULE GdkKeysTest
#include "GdkKeys.h"

#include <boost/test/included/unit_test.hpp>

#include <gdk/gdkkeysyms.h>

using namespace QdlessGui;

BOOST_AUTO_TEST_CASE(printable_and_shifted)
{
  auto ev = keyFromGdk(GDK_KEY_a, GdkModifierType(0));
  BOOST_REQUIRE(ev);
  BOOST_CHECK(ev->key == Key::Char && ev->ch == U'a');
  ev = keyFromGdk(GDK_KEY_question, GDK_SHIFT_MASK);
  BOOST_REQUIRE(ev);
  BOOST_CHECK(ev->ch == U'?');
  BOOST_CHECK(!ev->shift);  // shift is already in the character
  ev = keyFromGdk(GDK_KEY_adiaeresis, GdkModifierType(0));
  BOOST_REQUIRE(ev);
  BOOST_CHECK(ev->ch == U'ä');
  ev = keyFromGdk(GDK_KEY_space, GdkModifierType(0));
  BOOST_REQUIRE(ev);
  BOOST_CHECK(ev->ch == U' ');
}

BOOST_AUTO_TEST_CASE(modifiers)
{
  auto ev = keyFromGdk(GDK_KEY_c, GDK_CONTROL_MASK);
  BOOST_REQUIRE(ev);
  BOOST_CHECK(ev->ctrl && ev->ch == U'c');
  ev = keyFromGdk(GDK_KEY_x, GDK_MOD1_MASK);
  BOOST_REQUIRE(ev);
  BOOST_CHECK(ev->alt);
  ev = keyFromGdk(GDK_KEY_Up, GdkModifierType(GDK_SHIFT_MASK | GDK_CONTROL_MASK));
  BOOST_REQUIRE(ev);
  BOOST_CHECK(ev->key == Key::Up && ev->shift && ev->ctrl);
}

BOOST_AUTO_TEST_CASE(named_keys)
{
  const std::pair<guint, Key> cases[] = {{GDK_KEY_Return, Key::Enter},
                                         {GDK_KEY_KP_Enter, Key::Enter},
                                         {GDK_KEY_Escape, Key::Esc},
                                         {GDK_KEY_Tab, Key::Tab},
                                         {GDK_KEY_BackSpace, Key::Backspace},
                                         {GDK_KEY_Left, Key::Left},
                                         {GDK_KEY_KP_Right, Key::Right},
                                         {GDK_KEY_Home, Key::Home},
                                         {GDK_KEY_End, Key::End},
                                         {GDK_KEY_Page_Up, Key::PageUp},
                                         {GDK_KEY_Page_Down, Key::PageDown},
                                         {GDK_KEY_Insert, Key::Insert},
                                         {GDK_KEY_Delete, Key::Delete},
                                         {GDK_KEY_F1, Key::F1},
                                         {GDK_KEY_F12, Key::F12}};
  for (const auto& [keyval, key] : cases)
  {
    const auto ev = keyFromGdk(keyval, GdkModifierType(0));
    BOOST_REQUIRE(ev);
    BOOST_CHECK(ev->key == key);
  }
  const auto backtab = keyFromGdk(GDK_KEY_ISO_Left_Tab, GDK_SHIFT_MASK);
  BOOST_REQUIRE(backtab);
  BOOST_CHECK(backtab->key == Key::Tab && backtab->shift);
}

BOOST_AUTO_TEST_CASE(modifier_only_keys_ignored)
{
  BOOST_CHECK(!keyFromGdk(GDK_KEY_Shift_L, GDK_SHIFT_MASK));
  BOOST_CHECK(!keyFromGdk(GDK_KEY_Control_R, GdkModifierType(0)));
  BOOST_CHECK(!keyFromGdk(GDK_KEY_Alt_L, GdkModifierType(0)));
}

BOOST_AUTO_TEST_CASE(key_names_for_scripts)
{
  BOOST_CHECK_EQUAL(keyvalFromName("Esc"), GDK_KEY_Escape);
  BOOST_CHECK_EQUAL(keyvalFromName("Enter"), GDK_KEY_Return);
  BOOST_CHECK_EQUAL(keyvalFromName("PageUp"), GDK_KEY_Page_Up);
  BOOST_CHECK_EQUAL(keyvalFromName("space"), GDK_KEY_space);
  BOOST_CHECK_EQUAL(keyvalFromName("?"), GDK_KEY_question);
  BOOST_CHECK_EQUAL(keyvalFromName("F9"), GDK_KEY_F9);
  BOOST_CHECK_EQUAL(keyvalFromName("NoSuchKey"), 0U);
}

BOOST_AUTO_TEST_CASE(cell_from_pointer)
{
  // logical px 50.5 at scale 2 = device px 101; 9-px cells → column 11
  BOOST_CHECK_EQUAL(cellFromPointer(50.5, 2, 9), 11);
  BOOST_CHECK_EQUAL(cellFromPointer(-3, 1, 9), 0);
}
