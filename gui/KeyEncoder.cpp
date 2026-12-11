#include "KeyEncoder.h"

#include "VtParser.h"

#include <fmt/format.h>

namespace QdlessGui
{
namespace
{
int modifierParam(const KeyEvent& ev)
{
  return 1 + (ev.shift ? 1 : 0) + (ev.alt ? 2 : 0) + (ev.ctrl ? 4 : 0);
}

// Keys sent as CSI/SS3 <final>: arrows, Home/End, F1-F4
std::string letterKey(const KeyEvent& ev, char final, bool ss3)
{
  const int m = modifierParam(ev);
  if (m > 1)
    return fmt::format("\x1b[1;{}{}", m, final);
  return fmt::format("{}{}", ss3 ? "\x1bO" : "\x1b[", final);
}

// Keys sent as CSI <n> ~
std::string tildeKey(const KeyEvent& ev, int n)
{
  const int m = modifierParam(ev);
  if (m > 1)
    return fmt::format("\x1b[{};{}~", n, m);
  return fmt::format("\x1b[{}~", n);
}

std::string charKey(const KeyEvent& ev)
{
  std::string out;
  char32_t ch = ev.ch;
  if (ev.ctrl)
  {
    if (ch >= U'a' && ch <= U'z')
      ch = ch - U'a' + 1;
    else if (ch >= U'A' && ch <= U'Z')
      ch = ch - U'A' + 1;
    else if (ch == U' ' || ch == U'@' || ch == U'2')
      ch = 0;
    else if (ch >= U'[' && ch <= U'_')
      ch = ch - U'[' + 0x1b;
  }
  if (ev.alt)
    out += '\x1b';
  out += utf8(ch);
  return out;
}
}  // namespace

std::string utf8(char32_t cp)
{
  std::string out;
  if (cp < 0x80)
    out += static_cast<char>(cp);
  else if (cp < 0x800)
  {
    out += static_cast<char>(0xC0 | (cp >> 6));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  }
  else if (cp < 0x10000)
  {
    out += static_cast<char>(0xE0 | (cp >> 12));
    out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  }
  else
  {
    out += static_cast<char>(0xF0 | (cp >> 18));
    out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
    out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  }
  return out;
}

std::string encodeKey(const KeyEvent& ev, const Modes& modes)
{
  const bool app = modes.appCursor;
  switch (ev.key)
  {
    case Key::Char:
      return charKey(ev);
    case Key::Enter:
      return ev.alt ? "\x1b\r" : "\r";
    case Key::Esc:
      return "\x1b";
    case Key::Tab:
      return ev.shift ? "\x1b[Z" : "\t";
    case Key::Backspace:
      return ev.alt ? "\x1b\x7f" : "\x7f";
    case Key::Up:
      return letterKey(ev, 'A', app);
    case Key::Down:
      return letterKey(ev, 'B', app);
    case Key::Right:
      return letterKey(ev, 'C', app);
    case Key::Left:
      return letterKey(ev, 'D', app);
    case Key::Home:
      return letterKey(ev, 'H', app);
    case Key::End:
      return letterKey(ev, 'F', app);
    case Key::F1:
      return letterKey(ev, 'P', true);
    case Key::F2:
      return letterKey(ev, 'Q', true);
    case Key::F3:
      return letterKey(ev, 'R', true);
    case Key::F4:
      return letterKey(ev, 'S', true);
    case Key::Insert:
      return tildeKey(ev, 2);
    case Key::Delete:
      return tildeKey(ev, 3);
    case Key::PageUp:
      return tildeKey(ev, 5);
    case Key::PageDown:
      return tildeKey(ev, 6);
    case Key::F5:
      return tildeKey(ev, 15);
    case Key::F6:
      return tildeKey(ev, 17);
    case Key::F7:
      return tildeKey(ev, 18);
    case Key::F8:
      return tildeKey(ev, 19);
    case Key::F9:
      return tildeKey(ev, 20);
    case Key::F10:
      return tildeKey(ev, 21);
    case Key::F11:
      return tildeKey(ev, 23);
    case Key::F12:
      return tildeKey(ev, 24);
  }
  return {};
}

std::optional<std::string> encodeMouse(const MouseEvent& ev, const Modes& modes)
{
  if (modes.mouseTracking == 0)
    return std::nullopt;

  int code = 0;
  switch (ev.action)
  {
    case MouseAction::Press:
    case MouseAction::Release:
      code = ev.button;
      break;
    case MouseAction::WheelUp:
      code = 64;
      break;
    case MouseAction::WheelDown:
      code = 65;
      break;
    case MouseAction::Motion:
      if (modes.mouseTracking == 1000)
        return std::nullopt;
      if (modes.mouseTracking == 1002 && !ev.anyButtonHeld)
        return std::nullopt;
      code = 32 + (ev.anyButtonHeld ? ev.button : 3);
      break;
  }
  code += (ev.shift ? 4 : 0) + (ev.alt ? 8 : 0) + (ev.ctrl ? 16 : 0);

  if (modes.sgrMouse)
    return fmt::format("\x1b[<{};{};{}{}",
                       code,
                       ev.col + 1,
                       ev.row + 1,
                       ev.action == MouseAction::Release ? 'm' : 'M');

  // X10 encoding: one byte per value, offset by 32; release has no button
  if (ev.action == MouseAction::Release)
    code = 3 + (code & ~3);
  if (ev.col + 1 > 223 || ev.row + 1 > 223)
    return std::nullopt;
  std::string out = "\x1b[M";
  out += static_cast<char>(32 + code);
  out += static_cast<char>(32 + ev.col + 1);
  out += static_cast<char>(32 + ev.row + 1);
  return out;
}
}  // namespace QdlessGui
