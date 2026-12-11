#pragma once

// A child process on a pseudo terminal: the qdless instance a qdless-gui
// window displays. Owns the pty master; I/O is nonblocking.

#include <sys/types.h>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace QdlessGui
{
class PtyChild
{
 public:
  // forkpty + execvp(argv[0]); `env` entries override the inherited
  // environment. A failed exec makes the child exit with status 127.
  // Throws std::runtime_error when the pty cannot be created.
  PtyChild(const std::vector<std::string>& argv,
           const std::vector<std::pair<std::string, std::string>>& env,
           int rows,
           int cols,
           int pxW,
           int pxH);
  ~PtyChild();  // SIGHUP, up to 2 s grace, SIGKILL; reap; remove leftover shm frames
  PtyChild(const PtyChild&) = delete;
  PtyChild& operator=(const PtyChild&) = delete;
  PtyChild(PtyChild&&) = delete;
  PtyChild& operator=(PtyChild&&) = delete;

  int fd() const { return itsFd; }
  pid_t pid() const { return itsPid; }

  // TIOCSWINSZ incl. ws_xpixel / ws_ypixel (pxW, pxH = one cell in pixels)
  void resize(int rows, int cols, int pxW, int pxH);
  std::string readAvailable();         // "" when nothing is pending
  void write(std::string_view bytes);  // buffered when the pty is full
  bool hasPendingWrite() const { return !itsPending.empty(); }
  bool outputClosed() const { return itsClosed; }  // read saw EIO / EOF
  void flush();                                    // retry buffered writes
  std::optional<int> pollExit();                   // exit status (128+signal when killed)

 private:
  void removeShmFrames() const;

  int itsFd = -1;
  pid_t itsPid = -1;
  std::optional<int> itsExit;
  std::string itsPending;
  bool itsClosed = false;
};
}  // namespace QdlessGui
