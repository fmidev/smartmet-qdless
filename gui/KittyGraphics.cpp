#include "KittyGraphics.h"

#include "VtScreen.h"

#include <fmt/format.h>

#include <sys/mman.h>
#include <sys/stat.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>

namespace QdlessGui
{
namespace
{
constexpr int kMaxDimension = 16384;
// Largest chunked transfer accepted (base64 of a large RGBA frame)
constexpr std::size_t kMaxPayloadBytes = 512U * 1024U * 1024U;

// Decode base64, ignoring padding and anything outside the alphabet
std::string decodeBase64(std::string_view in)
{
  static const std::array<int, 256> table = []
  {
    std::array<int, 256> t{};
    t.fill(-1);
    const std::string_view abc = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (std::size_t i = 0; i < abc.size(); ++i)
      t[static_cast<unsigned char>(abc[i])] = static_cast<int>(i);
    return t;
  }();
  std::string out;
  out.reserve(in.size() * 3 / 4);
  unsigned acc = 0;
  int bits = 0;
  for (char ch : in)
  {
    const int v = table[static_cast<unsigned char>(ch)];
    if (v < 0)
      continue;
    acc = (acc << 6) | static_cast<unsigned>(v);
    bits += 6;
    if (bits >= 8)
    {
      bits -= 8;
      out += static_cast<char>((acc >> bits) & 0xFF);
    }
  }
  return out;
}

std::uint32_t premultiply(unsigned r, unsigned g, unsigned b, unsigned a)
{
  if (a != 255)
  {
    r = (r * a + 127) / 255;
    g = (g * a + 127) / 255;
    b = (b * a + 127) / 255;
  }
  return (a << 24) | (r << 16) | (g << 8) | b;
}

// Is `name` one of the child's own frame objects?
bool ownShmName(const std::string& name, const std::string& prefix)
{
  return !prefix.empty() && name.size() > prefix.size() &&
         name.compare(0, prefix.size(), prefix) == 0 && name.find('/', 1) == std::string::npos;
}

// Read and unlink a POSIX shared memory object. Empty on failure.
std::string readShm(const std::string& name, std::size_t expected)
{
  const int fd = shm_open(name.c_str(), O_RDONLY, 0);
  if (fd < 0)
    return {};
  shm_unlink(name.c_str());
  std::string out;
  struct stat st{};
  if (fstat(fd, &st) == 0 && static_cast<std::size_t>(st.st_size) >= expected && expected > 0)
  {
    void* mem = mmap(nullptr, expected, PROT_READ, MAP_SHARED, fd, 0);
    if (mem != MAP_FAILED)
    {
      out.assign(static_cast<const char*>(mem), expected);
      munmap(mem, expected);
    }
  }
  close(fd);
  return out;
}

int toInt(std::string_view v)
{
  int n = 0;
  for (char ch : v)
  {
    if (ch < '0' || ch > '9')
      return n;
    // Client ids stay below the auto-id range (1 << 30); no int overflow
    constexpr int kMax = (1 << 30) - 1;
    if (n > (kMax - (ch - '0')) / 10)
      return kMax;
    n = n * 10 + (ch - '0');
  }
  return n;
}
}  // namespace

int ImageStore::add(Image img, int id)
{
  if (id == 0)
    id = itsNextAuto++;
  itsImages[id] = std::move(img);
  return id;
}

const Image* ImageStore::get(int id) const
{
  const auto it = itsImages.find(id);
  return it == itsImages.end() ? nullptr : &it->second;
}

void ImageStore::erase(int id)
{
  itsImages.erase(id);
}

void ImageStore::retainOnly(const std::vector<int>& ids)
{
  for (auto it = itsImages.begin(); it != itsImages.end();)
  {
    if (isAutoId(it->first) && !std::binary_search(ids.begin(), ids.end(), it->first))
      it = itsImages.erase(it);
    else
      ++it;
  }
}

KittyGraphics::KittyGraphics(VtScreen& screen, ImageStore& store)
    : itsScreen(screen), itsStore(store)
{
}

KittyGraphics::Command KittyGraphics::parseKeys(std::string_view keys)
{
  Command cmd;
  std::size_t pos = 0;
  while (pos < keys.size())
  {
    const auto end = std::min(keys.find(',', pos), keys.size());
    const auto kv = keys.substr(pos, end - pos);
    pos = end + 1;
    if (kv.size() < 3 || kv[1] != '=')
      continue;
    const auto v = kv.substr(2);
    switch (kv[0])
    {
      case 'a':
        cmd.action = v[0];
        break;
      case 't':
        cmd.medium = v[0];
        break;
      case 'd':
        cmd.deleteWhat = v[0];
        break;
      case 'f':
        cmd.format = toInt(v);
        break;
      case 's':
        cmd.width = toInt(v);
        break;
      case 'v':
        cmd.height = toInt(v);
        break;
      case 'i':
        cmd.id = std::min(toInt(v), ImageStore::kFirstAutoId - 1);
        break;
      case 'q':
        cmd.quiet = toInt(v);
        break;
      case 'm':
        cmd.more = (v[0] == '1');
        break;
      default:
        break;  // placement / cropping keys: unused by qdless
    }
  }
  return cmd;
}

std::string KittyGraphics::reply(const Command& cmd, const std::string& msg)
{
  // Kitty answers only commands that carry an image id
  if (cmd.id == 0 || cmd.quiet >= 2 || (msg == "OK" && cmd.quiet >= 1))
    return {};
  return fmt::format("\x1b_Gi={};{}\x1b\\", cmd.id, msg);
}

void KittyGraphics::place(int storeId)
{
  const Image* img = itsStore.get(storeId);
  if (img == nullptr)
    return;
  itsScreen.placeImage(storeId, img->w, img->h);
  const auto live = itsScreen.referencedImageIds();
  itsStore.retainOnly(live);
  itsScreen.forgetImages(live);
}

std::string KittyGraphics::handleApc(std::string_view body)
{
  if (body.empty() || body[0] != 'G')
    return {};
  body.remove_prefix(1);
  const auto semi = body.find(';');
  const auto keys = body.substr(0, semi);
  const auto data = semi == std::string_view::npos ? std::string_view() : body.substr(semi + 1);

  Command cmd = parseKeys(keys);
  if (itsInChunks)
  {
    // Continuation chunk: only m (and q) are meaningful
    if (itsPayload.size() + data.size() > kMaxPayloadBytes)
    {
      itsInChunks = false;  // oversized transfer: drop it
      std::string().swap(itsPayload);
      return {};
    }
    itsPayload.append(data);
    if (cmd.more)
      return {};
    itsInChunks = false;
    Command first = itsPending;
    std::string payload;
    payload.swap(itsPayload);
    return finish(first, payload);
  }
  if (cmd.more)
  {
    itsInChunks = true;
    itsPending = cmd;
    itsPayload.assign(data);
    return {};
  }
  return finish(cmd, std::string(data));
}

std::string KittyGraphics::finish(const Command& cmd, const std::string& payload)
{
  if (cmd.action == 'd')
  {
    if (cmd.deleteWhat == 'i' || cmd.deleteWhat == 'I')
    {
      itsScreen.removeImage(cmd.id);
      itsStore.erase(cmd.id);
    }
    else
    {
      itsScreen.removeImage(0);
      itsStore.clear();
    }
    return {};
  }
  if (cmd.action == 'p')
  {
    if (itsStore.get(cmd.id) == nullptr)
      return reply(cmd, "ENOENT:no such image");
    place(cmd.id);
    return reply(cmd, "OK");
  }

  // A t=s object is the child's frame: always unlink it, even when the
  // command is rejected below, but never touch anyone else's object
  std::string shmName;
  if (cmd.medium == 's')
  {
    shmName = decodeBase64(payload);
    if (!ownShmName(shmName, itsShmPrefix))
      return reply(cmd, "EINVAL:bad shm name");
  }
  struct UnlinkGuard
  {
    const std::string& name;
    ~UnlinkGuard()
    {
      if (!name.empty())
        shm_unlink(name.c_str());
    }
  } unlinkGuard{shmName};

  int bpp = 0;
  if (cmd.format == 24)
    bpp = 3;
  else if (cmd.format == 32)
    bpp = 4;
  if (bpp == 0)
    return reply(cmd, "EINVAL:unsupported format");
  if (cmd.width <= 0 || cmd.height <= 0 || cmd.width > kMaxDimension || cmd.height > kMaxDimension)
    return reply(cmd, "EINVAL:bad dimensions");
  const std::size_t expected = static_cast<std::size_t>(cmd.width) * cmd.height * bpp;

  std::string raw;
  if (cmd.medium == 'd')
    raw = decodeBase64(payload);
  else if (cmd.medium == 's')
  {
    raw = readShm(shmName, expected);
    ++itsShmTransfers;
  }
  else
    return reply(cmd, "EINVAL:unsupported medium");
  if (raw.size() < expected)
    return reply(cmd, "ENODATA:insufficient image data");

  if (cmd.action == 'q')
    return reply(cmd, "OK");

  Image img;
  img.w = cmd.width;
  img.h = cmd.height;
  img.argb.resize(static_cast<std::size_t>(img.w) * img.h);
  const auto* p = reinterpret_cast<const unsigned char*>(raw.data());
  for (std::size_t i = 0; i < img.argb.size(); ++i, p += bpp)
    img.argb[i] = premultiply(p[0], p[1], p[2], bpp == 4 ? p[3] : 255U);

  const int storeId = itsStore.add(std::move(img), cmd.id);
  if (cmd.action == 'T')
    place(storeId);
  return reply(cmd, "OK");
}
}  // namespace QdlessGui
