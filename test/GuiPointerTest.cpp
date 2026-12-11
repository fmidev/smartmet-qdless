#define BOOST_TEST_MODULE GuiPointerTest
#include "QdlessGuiPointer.h"

#include <boost/test/included/unit_test.hpp>

#include <cstdlib>
#include <string>
#include <unistd.h>

using namespace Qdless;

namespace
{
struct Shm
{
  std::string name = "/qdless-ptr-test-" + std::to_string(::getpid());
  GuiPointer* writer = createGuiPointer(name);
  ~Shm() { destroyGuiPointer(writer, name); }
};
}  // namespace

BOOST_AUTO_TEST_CASE(pointer_cell_fraction)
{
  Shm shm;
  BOOST_REQUIRE(shm.writer != nullptr);
  writeGuiPointer(shm.writer, 105, 47, 10, 20);
  const auto cell = readPointerCell(shm.writer, 2, 10);
  BOOST_REQUIRE(cell);
  BOOST_CHECK_CLOSE(cell->first, 10.5, 1e-9);
  BOOST_CHECK_CLOSE(cell->second, 2.35, 1e-9);
}

BOOST_AUTO_TEST_CASE(pointer_stale_rejected)
{
  Shm shm;
  writeGuiPointer(shm.writer, 45, 70, 10, 20);  // cell col 4, row 3
  BOOST_CHECK(!readPointerCell(shm.writer, 3, 3));
  BOOST_CHECK(readPointerCell(shm.writer, 3, 4));
}

BOOST_AUTO_TEST_CASE(never_written_or_absent)
{
  Shm shm;
  BOOST_CHECK(!readPointerCell(shm.writer, 0, 0));  // cell size 0 = nothing yet
  BOOST_CHECK(!readPointerCell(nullptr, 0, 0));
}

BOOST_AUTO_TEST_CASE(attach_from_environment)
{
  Shm shm;
  writeGuiPointer(shm.writer, 15, 25, 10, 20);
  ::setenv("QDLESS_GUI_POINTER", shm.name.c_str(), 1);
  const GuiPointer* reader = attachGuiPointer();
  BOOST_REQUIRE(reader != nullptr);
  const auto cell = readPointerCell(reader, 1, 1);
  BOOST_REQUIRE(cell);
  BOOST_CHECK_CLOSE(cell->first, 1.5, 1e-9);
  ::unsetenv("QDLESS_GUI_POINTER");
}
