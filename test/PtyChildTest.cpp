#define BOOST_TEST_MODULE PtyChildTest
#include "PtyChild.h"

#include <boost/test/included/unit_test.hpp>

#include <chrono>
#include <optional>
#include <poll.h>
#include <string>
#include <thread>

using QdlessGui::PtyChild;

namespace
{
// Read until `needle` appears or the timeout expires
std::string readUntil(PtyChild& c, const std::string& needle, int timeoutMs = 5000)
{
  std::string out;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
  while (std::chrono::steady_clock::now() < deadline && out.find(needle) == std::string::npos)
  {
    pollfd pfd{c.fd(), POLLIN, 0};
    ::poll(&pfd, 1, 50);
    out += c.readAvailable();
  }
  return out;
}

std::optional<int> waitExit(PtyChild& c, int timeoutMs = 5000)
{
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
  while (std::chrono::steady_clock::now() < deadline)
  {
    c.readAvailable();
    if (auto st = c.pollExit())
      return st;
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  return std::nullopt;
}
}  // namespace

BOOST_AUTO_TEST_CASE(echo_roundtrip)
{
  PtyChild c({"/bin/cat"}, {}, 24, 80, 8, 16);
  c.write("hi\n");
  const auto out = readUntil(c, "hi\r\nhi");
  BOOST_CHECK(out.find("hi") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(environment_is_passed)
{
  PtyChild c({"/bin/sh", "-c", "echo \"[$QDLESS_GUI][$TERM]\""},
             {{"QDLESS_GUI", "1"}, {"TERM", "xterm-256color"}},
             24,
             80,
             8,
             16);
  const auto out = readUntil(c, "]");
  BOOST_CHECK(out.find("[1][xterm-256color]") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(resize_seen_by_child)
{
  PtyChild c({"/bin/sh", "-c", "sleep 0.3; stty size"}, {}, 24, 80, 8, 16);
  c.resize(30, 100, 8, 16);
  const auto out = readUntil(c, "100");
  BOOST_CHECK(out.find("30 100") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(child_exit_is_reported)
{
  PtyChild c({"/bin/sh", "-c", "exit 3"}, {}, 24, 80, 8, 16);
  const auto st = waitExit(c);
  BOOST_REQUIRE(st.has_value());
  BOOST_CHECK_EQUAL(*st, 3);
}

BOOST_AUTO_TEST_CASE(missing_program_reports_127)
{
  PtyChild c({"/nonexistent/qdless-binary"}, {}, 24, 80, 8, 16);
  const auto st = waitExit(c);
  BOOST_REQUIRE(st.has_value());
  BOOST_CHECK_EQUAL(*st, 127);
}

BOOST_AUTO_TEST_CASE(destructor_kills_child)
{
  pid_t pid = 0;
  {
    PtyChild c({"/bin/sleep", "60"}, {}, 24, 80, 8, 16);
    pid = c.pid();
    BOOST_REQUIRE(pid > 0);
  }
  BOOST_CHECK(::kill(pid, 0) != 0);  // reaped, so no such process
}
