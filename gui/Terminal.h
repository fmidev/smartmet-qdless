#pragma once

// One emulated terminal: screen, image store, Kitty decoder and parser wired
// together so the parser's APC handler feeds the Kitty decoder.

#include "KittyGraphics.h"
#include "VtParser.h"
#include "VtScreen.h"

namespace QdlessGui
{
struct Terminal
{
  Terminal(int rows, int cols, int cellPxW, int cellPxH)
      : screen(rows, cols, cellPxW, cellPxH),
        kitty(screen, images),
        parser(screen, [this](std::string_view body) { return kitty.handleApc(body); })
  {
  }
  Terminal(const Terminal&) = delete;
  Terminal& operator=(const Terminal&) = delete;
  Terminal(Terminal&&) = delete;
  Terminal& operator=(Terminal&&) = delete;
  ~Terminal() = default;

  VtScreen screen;
  ImageStore images;
  KittyGraphics kitty;
  VtParser parser;
};
}  // namespace QdlessGui
