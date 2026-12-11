#pragma once

// The qdless-gui window: a GtkDrawingArea showing the emulated terminal
// that runs the qdless child.

#include <string>
#include <vector>

namespace QdlessGui
{
struct WindowOptions
{
  std::vector<std::string> child;  // command line to run
  std::string font = "Monospace 11";
  int width = 1600;  // initial window size, logical pixels
  int height = 900;
  // Self-test (used by the test suite): once the child output settles, send
  // `keys` through the real key handler, write the window contents to this
  // PNG and close the window as a user would.
  std::string selftestPng;
  std::vector<std::string> keys;
  int settleMs = 1500;
  bool reportImages = false;  // with selftest: image report on stderr
};

// Runs the GTK main loop. Returns the child's exit status, or 0 when the
// user closed the window.
int runWindow(const WindowOptions& opts);
}  // namespace QdlessGui
