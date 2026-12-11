#pragma once

// Pointer position shared by qdless-gui with the qdless child.
//
// Terminal mouse reports carry only the cell. qdless-gui also publishes the
// pointer's position in device pixels through a small POSIX shared-memory
// object (name in $QDLESS_GUI_POINTER), so qdless can anchor zooms, pans
// and probes to the exact pixel. A seqlock keeps reads consistent; a read
// is used only when it lies in the cell the mouse event reports, so a
// stale or racing position falls back to the cell centre.

#include <sys/mman.h>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fcntl.h>
#include <optional>
#include <string>
#include <unistd.h>
#include <utility>

namespace Qdless
{
struct GuiPointer
{
  std::atomic<std::uint32_t> seq;  // odd while being written
  std::atomic<std::int32_t> pxX;   // device pixels from the screen's top-left
  std::atomic<std::int32_t> pxY;
  std::atomic<std::int32_t> cellPxW;  // 0 until the first write
  std::atomic<std::int32_t> cellPxH;
};

inline GuiPointer* mapGuiPointer(int fd, bool writable)
{
  void* mem = ::mmap(nullptr,
                     sizeof(GuiPointer),
                     writable ? PROT_READ | PROT_WRITE : PROT_READ,
                     MAP_SHARED,
                     fd,
                     0);
  ::close(fd);
  return mem == MAP_FAILED ? nullptr : static_cast<GuiPointer*>(mem);
}

// qdless-gui side: create (zero-filled) and map the object
inline GuiPointer* createGuiPointer(const std::string& name)
{
  // Replace any leftover of ours; O_EXCL so a pre-created object of
  // someone else is never adopted (we then run without the pointer)
  ::shm_unlink(name.c_str());
  const int fd = ::shm_open(name.c_str(), O_CREAT | O_EXCL | O_RDWR, 0600);
  if (fd < 0)
    return nullptr;
  if (::ftruncate(fd, sizeof(GuiPointer)) != 0)
  {
    ::close(fd);
    ::shm_unlink(name.c_str());
    return nullptr;
  }
  return mapGuiPointer(fd, true);
}

inline void destroyGuiPointer(GuiPointer* p, const std::string& name)
{
  if (p != nullptr)
    ::munmap(p, sizeof(GuiPointer));
  ::shm_unlink(name.c_str());
}

inline void writeGuiPointer(GuiPointer* p, int pxX, int pxY, int cellPxW, int cellPxH)
{
  if (p == nullptr)
    return;
  p->seq.fetch_add(1, std::memory_order_acq_rel);
  p->pxX.store(pxX, std::memory_order_relaxed);
  p->pxY.store(pxY, std::memory_order_relaxed);
  p->cellPxW.store(cellPxW, std::memory_order_relaxed);
  p->cellPxH.store(cellPxH, std::memory_order_relaxed);
  p->seq.fetch_add(1, std::memory_order_release);
}

// qdless side: the object named by $QDLESS_GUI_POINTER, or nullptr
inline const GuiPointer* attachGuiPointer()
{
  const char* name = std::getenv("QDLESS_GUI_POINTER");
  if (name == nullptr || *name == '\0')
    return nullptr;
  const int fd = ::shm_open(name, O_RDONLY, 0);
  if (fd < 0)
    return nullptr;
  return mapGuiPointer(fd, false);
}

// Fractional (column, row) of the pointer, if it lies inside the cell
// (eventRow, eventCol) the terminal mouse event reported
inline std::optional<std::pair<double, double>> readPointerCell(const GuiPointer* p,
                                                                int eventRow,
                                                                int eventCol)
{
  if (p == nullptr)
    return std::nullopt;
  for (int attempt = 0; attempt < 100; ++attempt)
  {
    const std::uint32_t before = p->seq.load(std::memory_order_acquire);
    if ((before & 1U) != 0)
      continue;
    const int x = p->pxX.load(std::memory_order_relaxed);
    const int y = p->pxY.load(std::memory_order_relaxed);
    const int cw = p->cellPxW.load(std::memory_order_relaxed);
    const int ch = p->cellPxH.load(std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_acquire);
    if (p->seq.load(std::memory_order_relaxed) != before)
      continue;
    if (cw <= 0 || ch <= 0)
      return std::nullopt;
    const double col = static_cast<double>(x) / cw;
    const double row = static_cast<double>(y) / ch;
    if (static_cast<int>(std::floor(col)) != eventCol ||
        static_cast<int>(std::floor(row)) != eventRow)
      return std::nullopt;
    return std::make_pair(col, row);
  }
  return std::nullopt;
}
}  // namespace Qdless
