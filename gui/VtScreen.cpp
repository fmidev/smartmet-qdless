#include "VtScreen.h"

#include <algorithm>

namespace QdlessGui
{
namespace
{
// DEC special graphics (ESC ( 0) for 0x5f..0x7e, as xterm maps them
constexpr char32_t kDecSpecial[] = {
    U' ',                                            // _ blank
    U'◆', U'▒', U'␉', U'␌', U'␍', U'␊', U'°', U'±',  // ` a b c d e f g
    U'␤', U'␋', U'┘', U'┐', U'┌', U'└', U'┼', U'⎺',  // h i j k l m n o
    U'⎻', U'─', U'⎼', U'⎽', U'├', U'┤', U'┴', U'┬',  // p q r s t u v w
    U'│', U'≤', U'≥', U'π', U'≠', U'£', U'·'         // x y z { | } ~
};

char32_t mapDec(char32_t ch)
{
  if (ch >= 0x5f && ch <= 0x7e)
    return kDecSpecial[ch - 0x5f];
  return ch;
}
}  // namespace

VtScreen::VtScreen(int rows, int cols, int cellPxW, int cellPxH)
    : itsRows(std::max(1, rows)),
      itsCols(std::max(1, cols)),
      itsCellPxW(std::max(1, cellPxW)),
      itsCellPxH(std::max(1, cellPxH)),
      itsCells(static_cast<std::size_t>(itsRows) * itsCols),
      itsOtherCells(itsCells.size()),
      itsScrollBottom(itsRows - 1)
{
}

void VtScreen::resize(int rows, int cols, int cellPxW, int cellPxH)
{
  rows = std::max(1, rows);
  cols = std::max(1, cols);
  auto remap = [&](const std::vector<Cell>& old)
  {
    std::vector<Cell> out(static_cast<std::size_t>(rows) * cols);
    for (int r = 0; r < std::min(rows, itsRows); ++r)
      for (int c = 0; c < std::min(cols, itsCols); ++c)
        out[static_cast<std::size_t>(r) * cols + c] =
            old[static_cast<std::size_t>(r) * itsCols + c];
    return out;
  };
  itsCells = remap(itsCells);
  itsOtherCells = remap(itsOtherCells);
  itsRows = rows;
  itsCols = cols;
  itsCellPxW = std::max(1, cellPxW);
  itsCellPxH = std::max(1, cellPxH);

  // An image cut by the new edge would show as a partial tile: drop every
  // placement that no longer fits completely. The next frame repaints.
  for (auto* cells : {&itsCells, &itsOtherCells})
  {
    std::vector<int> cut;
    for (int r = 0; r < itsRows; ++r)
      for (int c = 0; c < itsCols; ++c)
      {
        const Cell& x = (*cells)[static_cast<std::size_t>(r) * itsCols + c];
        if (x.imageId == 0)
          continue;
        const auto it = itsSpans.find(x.imageId);
        if (it == itsSpans.end() || r - x.imgRow + it->second.first > itsRows ||
            c - x.imgCol + it->second.second > itsCols)
          cut.push_back(x.imageId);
      }
    for (Cell& x : *cells)
      if (x.imageId != 0 && std::find(cut.begin(), cut.end(), x.imageId) != cut.end())
        x = Cell{};
  }

  itsRow = std::min(itsRow, itsRows - 1);
  itsCol = std::min(itsCol, itsCols - 1);
  itsPendingWrap = false;
  itsScrollTop = 0;
  itsScrollBottom = itsRows - 1;
  touch();
}

const Cell& VtScreen::at(int row, int col) const
{
  return itsCells[static_cast<std::size_t>(row) * itsCols + col];
}

Cell VtScreen::blank() const
{
  Cell c;
  c.attrs.bg = itsAttrs.bg;  // background colour erase (bce)
  return c;
}

void VtScreen::moveTo(int row, int col)
{
  itsRow = std::clamp(row, 0, itsRows - 1);
  itsCol = std::clamp(col, 0, itsCols - 1);
  itsPendingWrap = false;
  touch();
}

void VtScreen::putChar(char32_t ch)
{
  if (itsPendingWrap && itsAutowrap)
  {
    itsCol = 0;
    lineFeed();
  }
  itsPendingWrap = false;
  if (itsDecGraphics)
    ch = mapDec(ch);
  Cell& c = cell(itsRow, itsCol);
  c.ch = ch;
  c.attrs = itsAttrs;
  c.imageId = 0;
  c.imgCol = 0;
  c.imgRow = 0;
  itsLastChar = ch;
  if (itsCol == itsCols - 1)
    itsPendingWrap = itsAutowrap;
  else
    ++itsCol;
  touch();
}

void VtScreen::carriageReturn()
{
  itsCol = 0;
  itsPendingWrap = false;
  touch();
}

void VtScreen::lineFeed()
{
  itsPendingWrap = false;
  if (itsRow == itsScrollBottom)
    scrollRegion(itsScrollTop, itsScrollBottom, 1);
  else if (itsRow < itsRows - 1)
    ++itsRow;
  touch();
}

void VtScreen::reverseIndex()
{
  itsPendingWrap = false;
  if (itsRow == itsScrollTop)
    scrollRegion(itsScrollTop, itsScrollBottom, -1);
  else if (itsRow > 0)
    --itsRow;
  touch();
}

void VtScreen::backspace()
{
  if (itsCol > 0)
    --itsCol;
  itsPendingWrap = false;
  touch();
}

void VtScreen::tab()
{
  itsCol = std::min(itsCols - 1, (itsCol / 8 + 1) * 8);
  itsPendingWrap = false;
  touch();
}

void VtScreen::clearRange(int row, int colFrom, int colTo)
{
  colFrom = std::max(0, colFrom);
  colTo = std::min(itsCols, colTo);
  const Cell b = blank();
  for (int c = colFrom; c < colTo; ++c)
    cell(row, c) = b;
}

void VtScreen::eraseInDisplay(int mode)
{
  if (mode == 0)
  {
    clearRange(itsRow, itsCol, itsCols);
    for (int r = itsRow + 1; r < itsRows; ++r)
      clearRange(r, 0, itsCols);
  }
  else if (mode == 1)
  {
    for (int r = 0; r < itsRow; ++r)
      clearRange(r, 0, itsCols);
    clearRange(itsRow, 0, itsCol + 1);
  }
  else
  {
    for (int r = 0; r < itsRows; ++r)
      clearRange(r, 0, itsCols);
  }
  touch();
}

void VtScreen::eraseInLine(int mode)
{
  if (mode == 0)
    clearRange(itsRow, itsCol, itsCols);
  else if (mode == 1)
    clearRange(itsRow, 0, itsCol + 1);
  else
    clearRange(itsRow, 0, itsCols);
  touch();
}

void VtScreen::eraseChars(int n)
{
  clearRange(itsRow, itsCol, itsCol + std::max(1, n));
  touch();
}

void VtScreen::insertChars(int n)
{
  n = std::clamp(n, 1, itsCols - itsCol);
  for (int c = itsCols - 1; c >= itsCol + n; --c)
    cell(itsRow, c) = cell(itsRow, c - n);
  clearRange(itsRow, itsCol, itsCol + n);
  itsPendingWrap = false;
  touch();
}

void VtScreen::deleteChars(int n)
{
  n = std::clamp(n, 1, itsCols - itsCol);
  for (int c = itsCol; c + n < itsCols; ++c)
    cell(itsRow, c) = cell(itsRow, c + n);
  clearRange(itsRow, itsCols - n, itsCols);
  itsPendingWrap = false;
  touch();
}

void VtScreen::scrollRegion(int top, int bottom, int n)
{
  const int height = bottom - top + 1;
  if (height <= 0 || n == 0)
    return;
  const int k = std::min(std::abs(n), height);
  if (n > 0)
  {
    for (int r = top; r + k <= bottom; ++r)
      for (int c = 0; c < itsCols; ++c)
        cell(r, c) = cell(r + k, c);
    for (int r = bottom - k + 1; r <= bottom; ++r)
      clearRange(r, 0, itsCols);
  }
  else
  {
    for (int r = bottom; r - k >= top; --r)
      for (int c = 0; c < itsCols; ++c)
        cell(r, c) = cell(r - k, c);
    for (int r = top; r < top + k; ++r)
      clearRange(r, 0, itsCols);
  }
}

void VtScreen::insertLines(int n)
{
  if (itsRow < itsScrollTop || itsRow > itsScrollBottom)
    return;
  scrollRegion(itsRow, itsScrollBottom, -std::max(1, n));
  itsCol = 0;
  itsPendingWrap = false;
  touch();
}

void VtScreen::deleteLines(int n)
{
  if (itsRow < itsScrollTop || itsRow > itsScrollBottom)
    return;
  scrollRegion(itsRow, itsScrollBottom, std::max(1, n));
  itsCol = 0;
  itsPendingWrap = false;
  touch();
}

void VtScreen::scrollUp(int n)
{
  scrollRegion(itsScrollTop, itsScrollBottom, std::max(1, n));
  touch();
}

void VtScreen::scrollDown(int n)
{
  scrollRegion(itsScrollTop, itsScrollBottom, -std::max(1, n));
  touch();
}

void VtScreen::repeatLast(int n)
{
  const char32_t ch = itsLastChar;
  const bool dec = itsDecGraphics;
  itsDecGraphics = false;  // itsLastChar is already mapped
  for (int i = 0; i < std::max(1, n); ++i)
    putChar(ch);
  itsDecGraphics = dec;
}

void VtScreen::setScrollRegion(int top, int bottom)
{
  top = std::clamp(top, 0, itsRows - 1);
  bottom = std::clamp(bottom, 0, itsRows - 1);
  if (top >= bottom)
  {
    top = 0;
    bottom = itsRows - 1;
  }
  itsScrollTop = top;
  itsScrollBottom = bottom;
  moveTo(0, 0);
}

void VtScreen::saveCursor()
{
  itsSaved = {itsRow, itsCol, itsAttrs, itsDecGraphics};
}

void VtScreen::restoreCursor()
{
  itsRow = std::min(itsSaved.row, itsRows - 1);
  itsCol = std::min(itsSaved.col, itsCols - 1);
  itsAttrs = itsSaved.attrs;
  itsDecGraphics = itsSaved.decGraphics;
  itsPendingWrap = false;
  touch();
}

void VtScreen::useAltScreen(bool on)
{
  if (on == itsAltActive)
    return;
  if (on)
  {
    itsAltSaved = {itsRow, itsCol, itsAttrs, itsDecGraphics};
    std::swap(itsCells, itsOtherCells);
    itsAltActive = true;
    for (int r = 0; r < itsRows; ++r)
      clearRange(r, 0, itsCols);
  }
  else
  {
    std::swap(itsCells, itsOtherCells);
    itsAltActive = false;
    itsRow = std::min(itsAltSaved.row, itsRows - 1);
    itsCol = std::min(itsAltSaved.col, itsCols - 1);
    itsAttrs = itsAltSaved.attrs;
    itsDecGraphics = itsAltSaved.decGraphics;
  }
  itsPendingWrap = false;
  touch();
}

void VtScreen::placeImage(int imageId, int widthPx, int heightPx)
{
  const int spanCols = (std::max(1, widthPx) + itsCellPxW - 1) / itsCellPxW;
  const int spanRows = (std::max(1, heightPx) + itsCellPxH - 1) / itsCellPxH;
  for (int r = 0; r < spanRows && itsRow + r < itsRows; ++r)
    for (int c = 0; c < spanCols && itsCol + c < itsCols; ++c)
    {
      Cell& x = cell(itsRow + r, itsCol + c);
      x.ch = U' ';
      x.imageId = imageId;
      x.imgCol = static_cast<std::uint16_t>(c);
      x.imgRow = static_cast<std::uint16_t>(r);
    }
  itsSpans[imageId] = {std::min(spanRows, itsRows - itsRow), std::min(spanCols, itsCols - itsCol)};
  touch();
}

std::vector<int> VtScreen::referencedImageIds() const
{
  std::vector<int> ids;
  for (const auto* cells : {&itsCells, &itsOtherCells})
    for (const Cell& c : *cells)
      if (c.imageId != 0)
        ids.push_back(c.imageId);
  std::sort(ids.begin(), ids.end());
  ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
  return ids;
}

void VtScreen::forgetImages(const std::vector<int>& keep)
{
  for (auto it = itsSpans.begin(); it != itsSpans.end();)
  {
    if (std::binary_search(keep.begin(), keep.end(), it->first))
      ++it;
    else
      it = itsSpans.erase(it);
  }
}

void VtScreen::removeImage(int imageId)
{
  for (auto* cells : {&itsCells, &itsOtherCells})
    for (Cell& x : *cells)
      if (x.imageId != 0 && (imageId == 0 || x.imageId == imageId))
        x = Cell{};
  if (imageId == 0)
    itsSpans.clear();
  else
    itsSpans.erase(imageId);
  touch();
}
}  // namespace QdlessGui
