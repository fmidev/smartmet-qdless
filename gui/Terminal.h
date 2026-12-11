#pragma once

// One emulated terminal: screen, image store, Kitty decoder and parser wired
// together so the parser's APC handler feeds the Kitty decoder.

#include "KittyGraphics.h"
#include "VtParser.h"
#include "VtScreen.h"

#include <fmt/format.h>

#include <string>
#include <utility>
#include <vector>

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

// Environment qdless-gui gives the qdless child
inline std::vector<std::pair<std::string, std::string>> childEnvironment()
{
  return {{"TERM", "xterm-256color"},
          {"COLORTERM", "truecolor"},
          {"ESCDELAY", "25"},
          {"QDLESS_GUI", "1"},
          {"QDLESS_KITTY_SHM", "1"}};
}

// --report-images text: cell / grid size, shm transfer count, live images
inline std::string imageReport(const Terminal& t)
{
  std::string out = fmt::format("cell={}x{} grid={}x{}\nshm-frames={}\n",
                                t.screen.cellPxW(),
                                t.screen.cellPxH(),
                                t.screen.cols(),
                                t.screen.rows(),
                                t.kitty.shmTransfers());
  int braille = 0;  // braille glyphs on screen (overlays punch image cells)
  for (int r = 0; r < t.screen.rows(); ++r)
    for (int c = 0; c < t.screen.cols(); ++c)
    {
      const char32_t ch = t.screen.at(r, c).ch;
      braille += (ch >= 0x2801 && ch <= 0x28FF) ? 1 : 0;
    }
  out += fmt::format("braille-cells={}\n", braille);
  for (int id : t.screen.referencedImageIds())
    if (const Image* img = t.images.get(id))
      out += fmt::format("image={}x{}\n", img->w, img->h);
  return out;
}
}  // namespace QdlessGui
