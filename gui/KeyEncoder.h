#pragma once

// Encodes window-system key and mouse events as the xterm byte sequences
// ncurses expects from TERM=xterm-256color.

#include <optional>
#include <string>

namespace QdlessGui
{
struct Modes;

enum class Key
{
  Char,
  Enter,
  Esc,
  Tab,
  Backspace,
  Up,
  Down,
  Left,
  Right,
  Home,
  End,
  PageUp,
  PageDown,
  Insert,
  Delete,
  F1,
  F2,
  F3,
  F4,
  F5,
  F6,
  F7,
  F8,
  F9,
  F10,
  F11,
  F12
};

struct KeyEvent
{
  Key key = Key::Char;
  char32_t ch = 0;  // for Key::Char
  bool ctrl = false;
  bool alt = false;
  bool shift = false;
};

std::string encodeKey(const KeyEvent& ev, const Modes& modes);

enum class MouseAction
{
  Press,
  Release,
  Motion,
  WheelUp,
  WheelDown
};

struct MouseEvent
{
  MouseAction action = MouseAction::Press;
  int button = 0;  // 0 left, 1 middle, 2 right
  int row = 0;     // 0-based cell
  int col = 0;
  bool ctrl = false;
  bool alt = false;
  bool shift = false;
  bool anyButtonHeld = false;  // for Motion
};

// nullopt when the current mouse mode does not report this event
std::optional<std::string> encodeMouse(const MouseEvent& ev, const Modes& modes);

// UTF-8 encoding of one code point
std::string utf8(char32_t cp);
}  // namespace QdlessGui
