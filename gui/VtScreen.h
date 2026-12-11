#pragma once

// Cell grid of the qdless-gui built-in terminal emulator.
//
// Models the part of an xterm screen that ncurses (TERM=xterm-256color) and
// qdless' raw ANSI output use: cursor, SGR attributes, scroll region, the
// edit operations (insert / delete / erase), the DEC special graphics
// charset and the ?1049 alternate screen. Kitty graphics placements are
// stored per cell: a cell either shows text or a cell-sized tile of an
// image. Writing text into a cell replaces the tile there (sixel-like
// semantics), so popups drawn over the map stay visible.

#include <cstdint>
#include <map>
#include <utility>
#include <vector>

namespace QdlessGui
{
struct Color
{
  enum Kind : std::uint8_t
  {
    Default,
    Indexed,
    Rgb
  };
  Kind kind = Default;
  std::uint8_t index = 0;
  std::uint8_t r = 0;
  std::uint8_t g = 0;
  std::uint8_t b = 0;
};

struct Attrs
{
  Color fg;
  Color bg;
  bool bold = false;
  bool dim = false;
  bool reverse = false;
  bool underline = false;
};

struct Cell
{
  char32_t ch = U' ';
  Attrs attrs;
  int imageId = 0;  // 0 = text cell
  std::uint16_t imgCol = 0;
  std::uint16_t imgRow = 0;
};

class VtScreen
{
 public:
  VtScreen(int rows, int cols, int cellPxW, int cellPxH);

  void resize(int rows, int cols, int cellPxW, int cellPxH);
  int rows() const { return itsRows; }
  int cols() const { return itsCols; }
  int cellPxW() const { return itsCellPxW; }
  int cellPxH() const { return itsCellPxH; }

  const Cell& at(int row, int col) const;
  int cursorRow() const { return itsRow; }
  int cursorCol() const { return itsCol; }

  // Current SGR state applied to subsequently written characters
  Attrs& attrs() { return itsAttrs; }

  void moveTo(int row, int col);  // 0-based, clamped to the screen
  void putChar(char32_t ch);      // DEC graphics mapping + deferred autowrap
  void carriageReturn();
  void lineFeed();
  void reverseIndex();
  void backspace();
  void tab();

  void eraseInDisplay(int mode);  // 0 = to end, 1 = from start, 2/3 = all
  void eraseInLine(int mode);     // 0 = to end, 1 = from start, 2 = all
  void eraseChars(int n);
  void insertChars(int n);
  void deleteChars(int n);
  void insertLines(int n);
  void deleteLines(int n);
  void scrollUp(int n);    // CSI S within the scroll region
  void scrollDown(int n);  // CSI T within the scroll region
  void repeatLast(int n);  // CSI b

  void setScrollRegion(int top, int bottom);  // 0-based inclusive; homes the cursor
  void saveCursor();
  void restoreCursor();
  void setAutowrap(bool on) { itsAutowrap = on; }
  void setDecGraphics(bool g0IsDecSpecial) { itsDecGraphics = g0IsDecSpecial; }
  void useAltScreen(bool on);  // ?1049: save cursor + clear on enter, restore on leave

  // Show image `imageId` with its top-left at the cursor. The span is
  // ceil(px / cellPx) cells, clipped to the screen. The cursor does not move.
  void placeImage(int imageId, int widthPx, int heightPx);
  std::vector<int> referencedImageIds() const;  // sorted, unique, both buffers
  void forgetImages(const std::vector<int>& keep);
  void removeImage(int imageId);  // clear its cells in both buffers; 0 = every image  // prune span
                                  // records of dropped images

  std::uint64_t generation() const { return itsGeneration; }

 private:
  struct Saved
  {
    int row = 0;
    int col = 0;
    Attrs attrs;
    bool decGraphics = false;
  };

  Cell& cell(int row, int col) { return itsCells[static_cast<std::size_t>(row) * itsCols + col]; }
  Cell blank() const;
  void clearRange(int row, int colFrom, int colTo);  // [colFrom, colTo)
  void scrollRegion(int top, int bottom, int n);     // n > 0 up, n < 0 down
  void touch() { ++itsGeneration; }

  int itsRows;
  int itsCols;
  int itsCellPxW;
  int itsCellPxH;
  std::vector<Cell> itsCells;
  std::vector<Cell> itsOtherCells;  // the inactive (main or alt) buffer
  bool itsAltActive = false;

  int itsRow = 0;
  int itsCol = 0;
  bool itsPendingWrap = false;
  Attrs itsAttrs;
  bool itsAutowrap = true;
  bool itsDecGraphics = false;
  int itsScrollTop = 0;
  int itsScrollBottom = 0;
  char32_t itsLastChar = U' ';
  Saved itsSaved;
  Saved itsAltSaved;
  std::map<int, std::pair<int, int>> itsSpans;  // image id -> visible (rows, cols)
  std::uint64_t itsGeneration = 0;
};
}  // namespace QdlessGui
