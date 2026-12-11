#include "GdkKeys.h"

#include <gdk/gdkkeysyms.h>

#include <algorithm>
#include <cmath>
#include <map>

namespace QdlessGui
{
std::optional<KeyEvent> keyFromGdk(guint keyval, GdkModifierType state)
{
  static const std::map<guint, Key> named = {{GDK_KEY_Return, Key::Enter},
                                             {GDK_KEY_KP_Enter, Key::Enter},
                                             {GDK_KEY_Escape, Key::Esc},
                                             {GDK_KEY_Tab, Key::Tab},
                                             {GDK_KEY_KP_Tab, Key::Tab},
                                             {GDK_KEY_ISO_Left_Tab, Key::Tab},
                                             {GDK_KEY_BackSpace, Key::Backspace},
                                             {GDK_KEY_Up, Key::Up},
                                             {GDK_KEY_KP_Up, Key::Up},
                                             {GDK_KEY_Down, Key::Down},
                                             {GDK_KEY_KP_Down, Key::Down},
                                             {GDK_KEY_Left, Key::Left},
                                             {GDK_KEY_KP_Left, Key::Left},
                                             {GDK_KEY_Right, Key::Right},
                                             {GDK_KEY_KP_Right, Key::Right},
                                             {GDK_KEY_Home, Key::Home},
                                             {GDK_KEY_KP_Home, Key::Home},
                                             {GDK_KEY_End, Key::End},
                                             {GDK_KEY_KP_End, Key::End},
                                             {GDK_KEY_Page_Up, Key::PageUp},
                                             {GDK_KEY_KP_Page_Up, Key::PageUp},
                                             {GDK_KEY_Page_Down, Key::PageDown},
                                             {GDK_KEY_KP_Page_Down, Key::PageDown},
                                             {GDK_KEY_Insert, Key::Insert},
                                             {GDK_KEY_KP_Insert, Key::Insert},
                                             {GDK_KEY_Delete, Key::Delete},
                                             {GDK_KEY_KP_Delete, Key::Delete},
                                             {GDK_KEY_F1, Key::F1},
                                             {GDK_KEY_F2, Key::F2},
                                             {GDK_KEY_F3, Key::F3},
                                             {GDK_KEY_F4, Key::F4},
                                             {GDK_KEY_F5, Key::F5},
                                             {GDK_KEY_F6, Key::F6},
                                             {GDK_KEY_F7, Key::F7},
                                             {GDK_KEY_F8, Key::F8},
                                             {GDK_KEY_F9, Key::F9},
                                             {GDK_KEY_F10, Key::F10},
                                             {GDK_KEY_F11, Key::F11},
                                             {GDK_KEY_F12, Key::F12}};

  KeyEvent ev;
  ev.ctrl = (state & GDK_CONTROL_MASK) != 0;
  ev.alt = (state & GDK_MOD1_MASK) != 0;
  const bool shift = (state & GDK_SHIFT_MASK) != 0;

  if (const auto it = named.find(keyval); it != named.end())
  {
    ev.key = it->second;
    ev.shift = shift || keyval == GDK_KEY_ISO_Left_Tab;
    return ev;
  }
  const guint32 cp = gdk_keyval_to_unicode(keyval);
  if (cp == 0)
    return std::nullopt;
  ev.key = Key::Char;
  ev.ch = cp;  // shift is already applied to the character
  return ev;
}

guint keyvalFromName(const std::string& name)
{
  static const std::map<std::string, guint> aliases = {{"Esc", GDK_KEY_Escape},
                                                       {"Enter", GDK_KEY_Return},
                                                       {"PageUp", GDK_KEY_Page_Up},
                                                       {"PageDown", GDK_KEY_Page_Down}};
  if (const auto it = aliases.find(name); it != aliases.end())
    return it->second;
  if (name.size() == 1)
    return gdk_unicode_to_keyval(static_cast<unsigned char>(name[0]));
  const guint kv = gdk_keyval_from_name(name.c_str());
  return kv == GDK_KEY_VoidSymbol ? 0 : kv;
}

int cellFromPointer(double logical, int scale, int cellPx)
{
  return std::max(0, static_cast<int>(std::floor(logical * scale / cellPx)));
}
}  // namespace QdlessGui
