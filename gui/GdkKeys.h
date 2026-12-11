#pragma once

// GDK input → terminal events, kept free of widget code so it can be tested.

#include "KeyEncoder.h"

#include <gdk/gdk.h>

#include <optional>
#include <string>

namespace QdlessGui
{
// nullopt for modifier-only and other unmapped keys
std::optional<KeyEvent> keyFromGdk(guint keyval, GdkModifierType state);

// Keyval for a --keys name: a single character, a GDK key name, or one of
// the aliases Esc, Enter, PageUp, PageDown. 0 when unknown.
guint keyvalFromName(const std::string& name);

// Cell index for a logical pointer coordinate (never negative)
int cellFromPointer(double logical, int scale, int cellPx);
}  // namespace QdlessGui
