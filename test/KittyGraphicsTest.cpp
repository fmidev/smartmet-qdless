#define BOOST_TEST_MODULE KittyGraphicsTest
#include "KittyGraphics.h"
#include "Terminal.h"
#include "VtScreen.h"

#include <boost/test/included/unit_test.hpp>

#include <sys/mman.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <unistd.h>
#include <vector>

using QdlessGui::ImageStore;
using QdlessGui::KittyGraphics;
using QdlessGui::VtScreen;

namespace
{
std::string b64(const std::vector<unsigned char>& data)
{
  static const char* tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  std::size_t i = 0;
  for (; i + 2 < data.size(); i += 3)
  {
    const unsigned v = (data[i] << 16) | (data[i + 1] << 8) | data[i + 2];
    out += tbl[(v >> 18) & 63];
    out += tbl[(v >> 12) & 63];
    out += tbl[(v >> 6) & 63];
    out += tbl[v & 63];
  }
  if (i < data.size())
  {
    unsigned v = data[i] << 16;
    if (i + 1 < data.size())
      v |= data[i + 1] << 8;
    out += tbl[(v >> 18) & 63];
    out += tbl[(v >> 12) & 63];
    out += (i + 1 < data.size()) ? tbl[(v >> 6) & 63] : '=';
    out += '=';
  }
  return out;
}

std::string b64(const std::string& s)
{
  return b64(std::vector<unsigned char>(s.begin(), s.end()));
}

struct Fixture
{
  VtScreen screen{10, 10, 2, 2};
  ImageStore store;
  KittyGraphics kitty{screen, store};
};
}  // namespace

BOOST_AUTO_TEST_CASE(direct_rgba_two_chunks)
{
  Fixture f;
  const std::string data = b64(std::vector<unsigned char>{255, 0, 0, 255, 0, 0, 0, 0});
  const auto half = data.size() / 2;
  BOOST_CHECK_EQUAL(f.kitty.handleApc("Gf=32,s=2,v=1,a=T,q=2,m=1;" + data.substr(0, half)), "");
  BOOST_CHECK_EQUAL(f.kitty.handleApc("Gm=0;" + data.substr(half)), "");
  const int id = f.screen.at(0, 0).imageId;
  BOOST_REQUIRE(id != 0);
  const auto* img = f.store.get(id);
  BOOST_REQUIRE(img != nullptr);
  BOOST_CHECK_EQUAL(img->w, 2);
  BOOST_CHECK_EQUAL(img->h, 1);
  BOOST_CHECK_EQUAL(img->argb[0], 0xFFFF0000U);
  BOOST_CHECK_EQUAL(img->argb[1], 0x00000000U);
}

BOOST_AUTO_TEST_CASE(rgb24)
{
  Fixture f;
  f.kitty.handleApc("Gf=24,s=1,v=1,a=T,q=2;" + b64(std::vector<unsigned char>{1, 2, 3}));
  const auto* img = f.store.get(f.screen.at(0, 0).imageId);
  BOOST_REQUIRE(img != nullptr);
  BOOST_CHECK_EQUAL(img->argb[0], 0xFF010203U);
}

BOOST_AUTO_TEST_CASE(partial_alpha_is_premultiplied)
{
  Fixture f;
  f.kitty.handleApc("Gf=32,s=1,v=1,a=T,q=2;" + b64(std::vector<unsigned char>{200, 100, 0, 128}));
  const auto* img = f.store.get(f.screen.at(0, 0).imageId);
  BOOST_REQUIRE(img != nullptr);
  BOOST_CHECK_EQUAL(img->argb[0], 0x80643200U);  // 200*128/255=100, 100*128/255=50
}

BOOST_AUTO_TEST_CASE(shm_transfer)
{
  Fixture f;
  const std::string name = "/qdless-test-" + std::to_string(getpid());
  const int fd = shm_open(name.c_str(), O_CREAT | O_EXCL | O_RDWR, 0600);
  BOOST_REQUIRE(fd >= 0);
  std::vector<unsigned char> px(4 * 4 * 4);
  for (std::size_t i = 0; i < px.size(); i += 4)
  {
    px[i] = static_cast<unsigned char>(i);
    px[i + 1] = 7;
    px[i + 2] = 9;
    px[i + 3] = 255;
  }
  BOOST_REQUIRE(ftruncate(fd, static_cast<off_t>(px.size())) == 0);
  void* mem = mmap(nullptr, px.size(), PROT_WRITE, MAP_SHARED, fd, 0);
  BOOST_REQUIRE(mem != MAP_FAILED);
  std::memcpy(mem, px.data(), px.size());
  munmap(mem, px.size());
  close(fd);

  f.kitty.setShmPrefix("/qdless-test-");
  f.kitty.handleApc("Gf=32,s=4,v=4,a=T,t=s,q=2;" + b64(name));
  const auto* img = f.store.get(f.screen.at(0, 0).imageId);
  BOOST_REQUIRE(img != nullptr);
  BOOST_CHECK_EQUAL(img->w, 4);
  BOOST_CHECK_EQUAL(img->argb[5], 0xFF140709U);  // pixel 5 → r = 20

  errno = 0;
  BOOST_CHECK(shm_open(name.c_str(), O_RDONLY, 0) < 0);
  BOOST_CHECK_EQUAL(errno, ENOENT);
}

namespace
{
std::string makeShm(const std::string& name, std::size_t bytes)
{
  const int fd = shm_open(name.c_str(), O_CREAT | O_EXCL | O_RDWR, 0600);
  BOOST_REQUIRE(fd >= 0);
  BOOST_REQUIRE(ftruncate(fd, static_cast<off_t>(bytes)) == 0);
  close(fd);
  return name;
}
bool shmExists(const std::string& name)
{
  const int fd = shm_open(name.c_str(), O_RDONLY, 0);
  if (fd < 0)
    return false;
  close(fd);
  return true;
}
}  // namespace

BOOST_AUTO_TEST_CASE(shm_foreign_name_untouched)
{
  // Only the child's own frame objects may be read and unlinked
  Fixture f;
  f.kitty.setShmPrefix("/qdless-test-" + std::to_string(getpid()) + "-");
  const auto name = makeShm("/qdless-foreign-" + std::to_string(getpid()), 4 * 4 * 4);
  f.kitty.handleApc("Gf=32,s=4,v=4,a=T,t=s,q=2;" + b64(name));
  BOOST_CHECK_EQUAL(f.screen.at(0, 0).imageId, 0);
  BOOST_CHECK(shmExists(name));
  shm_unlink(name.c_str());
}

BOOST_AUTO_TEST_CASE(shm_rejected_command_unlinks)
{
  Fixture f;
  const std::string prefix = "/qdless-test-" + std::to_string(getpid()) + "-";
  f.kitty.setShmPrefix(prefix);
  const auto name = makeShm(prefix + "1", 64);
  f.kitty.handleApc("Gf=99,s=4,v=4,a=T,t=s,q=2;" + b64(name));
  BOOST_CHECK(!shmExists(name));
  shm_unlink(name.c_str());
}

BOOST_AUTO_TEST_CASE(huge_client_id_is_clamped)
{
  Fixture f;
  f.kitty.handleApc("Gf=32,s=1,v=1,a=t,i=99999999999,q=2;" +
                    b64(std::vector<unsigned char>{1, 2, 3, 255}));
  BOOST_CHECK(f.store.get((1 << 30) - 1) != nullptr);
}

BOOST_AUTO_TEST_CASE(query_reply)
{
  Fixture f;
  BOOST_CHECK_EQUAL(f.kitty.handleApc("Gi=31,s=1,v=1,a=q,t=d,f=24;AAAA"),
                    std::string("\x1b_Gi=31;OK\x1b\\"));
  BOOST_CHECK_EQUAL(f.store.size(), 0U);
  BOOST_CHECK_EQUAL(f.screen.at(0, 0).imageId, 0);
}

BOOST_AUTO_TEST_CASE(short_data_rejected)
{
  Fixture f;
  const auto reply =
      f.kitty.handleApc("Gi=5,s=2,v=2,a=T,f=24;" + b64(std::vector<unsigned char>{1, 2, 3}));
  BOOST_CHECK(reply.rfind("\x1b_Gi=5;E", 0) == 0);
  BOOST_CHECK_EQUAL(f.store.size(), 0U);
  BOOST_CHECK_EQUAL(f.screen.at(0, 0).imageId, 0);
}

BOOST_AUTO_TEST_CASE(placement_then_text_then_placement)
{
  Fixture f;
  const std::string px = b64(std::vector<unsigned char>(4 * 4 * 4, 255));
  f.kitty.handleApc("Gf=32,s=4,v=4,a=T,q=2;" + px);  // 2 x 2 cells
  f.screen.moveTo(0, 1);
  f.screen.putChar(U'x');
  f.screen.moveTo(0, 0);
  f.kitty.handleApc("Gf=32,s=4,v=4,a=T,q=2;" + px);
  const int id = f.screen.at(0, 0).imageId;
  BOOST_REQUIRE(id != 0);
  for (int r = 0; r < 2; ++r)
    for (int c = 0; c < 2; ++c)
      BOOST_CHECK_EQUAL(f.screen.at(r, c).imageId, id);
}

BOOST_AUTO_TEST_CASE(fully_covered_image_is_freed)
{
  Fixture f;
  const std::string px = b64(std::vector<unsigned char>(4 * 4 * 4, 255));
  f.kitty.handleApc("Gf=32,s=4,v=4,a=T,q=2;" + px);
  f.kitty.handleApc("Gf=32,s=4,v=4,a=T,q=2;" + px);
  BOOST_CHECK_EQUAL(f.store.size(), 1U);
}

BOOST_AUTO_TEST_CASE(delete_all)
{
  Fixture f;
  f.kitty.handleApc("Gf=24,s=1,v=1,a=T,q=2;" + b64(std::vector<unsigned char>{1, 2, 3}));
  f.kitty.handleApc("Ga=d,d=a");
  BOOST_CHECK_EQUAL(f.store.size(), 0U);
  BOOST_CHECK_EQUAL(f.screen.at(0, 0).imageId, 0);
}

BOOST_AUTO_TEST_CASE(transmit_then_place_by_id)
{
  Fixture f;
  BOOST_CHECK_EQUAL(
      f.kitty.handleApc("Ga=t,i=9,f=24,s=1,v=1;" + b64(std::vector<unsigned char>{1, 2, 3})),
      std::string("\x1b_Gi=9;OK\x1b\\"));
  BOOST_CHECK_EQUAL(f.screen.at(0, 0).imageId, 0);
  BOOST_CHECK_EQUAL(f.store.size(), 1U);
  f.screen.moveTo(2, 3);
  f.kitty.handleApc("Ga=p,i=9,q=2");
  BOOST_CHECK(f.screen.at(2, 3).imageId != 0);
  BOOST_CHECK(f.store.get(f.screen.at(2, 3).imageId) != nullptr);
}

BOOST_AUTO_TEST_CASE(terminal_routes_apc)
{
  QdlessGui::Terminal t(10, 10, 2, 2);
  t.parser.feed("\x1b_Gi=31,s=1,v=1,a=q,t=d,f=24;AAAA\x1b\\");
  BOOST_CHECK_EQUAL(t.parser.takeReplies(), std::string("\x1b_Gi=31;OK\x1b\\"));
}
