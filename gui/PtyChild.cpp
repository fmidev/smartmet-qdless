#include "PtyChild.h"

#include <fmt/format.h>

#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <pty.h>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <unistd.h>

namespace QdlessGui
{
namespace
{
winsize makeWinsize(int rows, int cols, int pxW, int pxH)
{
  winsize ws{};
  ws.ws_row = static_cast<unsigned short>(rows);
  ws.ws_col = static_cast<unsigned short>(cols);
  ws.ws_xpixel = static_cast<unsigned short>(cols * pxW);
  ws.ws_ypixel = static_cast<unsigned short>(rows * pxH);
  return ws;
}

int decodeStatus(int status)
{
  if (WIFEXITED(status))
    return WEXITSTATUS(status);
  if (WIFSIGNALED(status))
    return 128 + WTERMSIG(status);
  return 1;
}
}  // namespace

PtyChild::PtyChild(const std::vector<std::string>& argv,
                   const std::vector<std::pair<std::string, std::string>>& env,
                   int rows,
                   int cols,
                   int pxW,
                   int pxH)
{
  if (argv.empty())
    throw std::runtime_error("PtyChild: empty command");

  // Build everything the child needs before fork: only async-signal-safe
  // calls are allowed between fork and exec.
  std::vector<char*> args;
  args.reserve(argv.size() + 1);
  for (const auto& a : argv)
    args.push_back(const_cast<char*>(a.c_str()));
  args.push_back(nullptr);

  // The child's environment: ours, with `env` overriding (setenv after
  // fork is not async-signal-safe in a threaded GTK process)
  std::vector<std::string> envStrings;
  for (char** e = environ; *e != nullptr; ++e)
  {
    const std::string_view entry(*e);
    const auto key = entry.substr(0, entry.find('='));
    const bool overridden =
        std::any_of(env.begin(), env.end(), [&](const auto& kv) { return kv.first == key; });
    if (!overridden)
      envStrings.emplace_back(entry);
  }
  for (const auto& [k, v] : env)
    envStrings.push_back(k + "=" + v);
  std::vector<char*> envp;
  envp.reserve(envStrings.size() + 1);
  for (auto& e : envStrings)
    envp.push_back(e.data());
  envp.push_back(nullptr);

  winsize ws = makeWinsize(rows, cols, pxW, pxH);
  const pid_t pid = forkpty(&itsFd, nullptr, nullptr, &ws);
  if (pid < 0)
    throw std::runtime_error(fmt::format("forkpty failed: {}", std::strerror(errno)));
  if (pid == 0)
  {
    ::execvpe(args[0], args.data(), envp.data());
    ::_exit(127);
  }
  itsPid = pid;
  ::fcntl(itsFd, F_SETFL, ::fcntl(itsFd, F_GETFL) | O_NONBLOCK);
  ::fcntl(itsFd, F_SETFD, FD_CLOEXEC);
}

PtyChild::~PtyChild()
{
  if (itsPid > 0 && !pollExit())
  {
    ::kill(-itsPid, SIGHUP);  // the child leads its own session / process group
    ::kill(itsPid, SIGHUP);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!pollExit() && std::chrono::steady_clock::now() < deadline)
    {
      readAvailable();  // keep the pty drained so the child can't block on output
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    if (!pollExit())
    {
      ::kill(-itsPid, SIGKILL);
      ::kill(itsPid, SIGKILL);
      int status = 0;
      ::waitpid(itsPid, &status, 0);
      itsExit = decodeStatus(status);
    }
  }
  if (itsPid > 0)
    removeShmFrames();
  if (itsFd >= 0)
    ::close(itsFd);
}

void PtyChild::removeShmFrames() const
{
  // Frames the child created but we never read (it was killed mid-frame)
  const std::string prefix = fmt::format("qdless-{}-", itsPid);
  DIR* dir = ::opendir("/dev/shm");
  if (dir == nullptr)
    return;
  while (const dirent* e = ::readdir(dir))
  {
    const std::string name = e->d_name;
    if (name.compare(0, prefix.size(), prefix) == 0)
      ::shm_unlink(("/" + name).c_str());
  }
  ::closedir(dir);
}

void PtyChild::resize(int rows, int cols, int pxW, int pxH)
{
  winsize ws = makeWinsize(rows, cols, pxW, pxH);
  ::ioctl(itsFd, TIOCSWINSZ, &ws);
}

std::string PtyChild::readAvailable()
{
  flush();
  std::string out;
  char buf[65536];
  for (;;)
  {
    const ssize_t n = ::read(itsFd, buf, sizeof(buf));
    if (n > 0)
    {
      out.append(buf, static_cast<std::size_t>(n));
      continue;
    }
    if (n < 0 && errno == EINTR)
      continue;
    if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK))
      itsClosed = true;  // EIO once the child side is closed
    break;
  }
  return out;
}

void PtyChild::write(std::string_view bytes)
{
  itsPending.append(bytes);
  flush();
}

void PtyChild::flush()
{
  while (!itsPending.empty())
  {
    const ssize_t n = ::write(itsFd, itsPending.data(), itsPending.size());
    if (n > 0)
      itsPending.erase(0, static_cast<std::size_t>(n));
    else if (n < 0 && errno == EINTR)
      continue;
    else
      break;
  }
}

std::optional<int> PtyChild::pollExit()
{
  if (itsExit || itsPid <= 0)
    return itsExit;
  int status = 0;
  if (::waitpid(itsPid, &status, WNOHANG) == itsPid)
    itsExit = decodeStatus(status);
  return itsExit;
}
}  // namespace QdlessGui
