#pragma once

// Kitty graphics protocol decoder for the qdless-gui terminal emulator.
//
// Supports the subset qdless and its capability probe use, plus the
// shared-memory medium that keeps large map frames off the pty:
//   a = t (transmit), T (transmit + display), p (display stored), q (query),
//       d (delete: d=a/A all, d=i/I by id)
//   f = 24 (RGB), 32 (RGBA);  s, v = pixel size;  m = 0/1 chunking
//   t = d (base64 payload), s (base64 POSIX shm name; unlinked after reading)
//   i = client image id;  q = 1 (no OK replies), 2 (no replies at all)
// A displayed image occupies cells from the cursor (VtScreen::placeImage);
// the cursor does not move. Images without a client id that no cell shows
// any more are freed after every placement.

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace QdlessGui
{
class VtScreen;

struct Image
{
  int w = 0;
  int h = 0;
  std::vector<std::uint32_t> argb;  // premultiplied, CAIRO_FORMAT_ARGB32 layout
};

class ImageStore
{
 public:
  // Store under `id`, or under a fresh automatic id when id is 0. Returns the id.
  int add(Image img, int id = 0);
  const Image* get(int id) const;
  void erase(int id);
  void clear() { itsImages.clear(); }
  // Drop automatic-id images not listed in `ids` (sorted). Client ids are
  // kept until deleted explicitly, since a=t stores them for a later a=p.
  void retainOnly(const std::vector<int>& ids);
  std::size_t size() const { return itsImages.size(); }

  static constexpr int kFirstAutoId = 1 << 30;
  static bool isAutoId(int id) { return id >= kFirstAutoId; }

 private:
  std::map<int, Image> itsImages;
  int itsNextAuto = kFirstAutoId;
};

class KittyGraphics
{
 public:
  KittyGraphics(VtScreen& screen, ImageStore& store);
  // `body` is the APC payload starting with 'G'. Returns reply bytes.
  std::string handleApc(std::string_view body);
  std::size_t shmTransfers() const { return itsShmTransfers; }  // images read via t=s
  // t=s accepts only shm objects whose name starts with this (the child's
  // "/qdless-<pid>-"); others are neither read nor unlinked. Empty: none.
  void setShmPrefix(std::string prefix) { itsShmPrefix = std::move(prefix); }

 private:
  struct Command
  {
    char action = 't';
    char medium = 'd';
    char deleteWhat = 'a';
    int format = 32;
    int width = 0;
    int height = 0;
    int id = 0;
    int quiet = 0;
    bool more = false;
  };

  static Command parseKeys(std::string_view keys);
  std::string finish(const Command& cmd, const std::string& payload);
  static std::string reply(const Command& cmd, const std::string& msg);
  void place(int storeId);

  VtScreen& itsScreen;
  ImageStore& itsStore;
  std::string itsShmPrefix;
  bool itsInChunks = false;
  Command itsPending;      // keys of the first chunk of a chunked transfer
  std::string itsPayload;  // base64 accumulated over chunks
  std::size_t itsShmTransfers = 0;
};
}  // namespace QdlessGui
