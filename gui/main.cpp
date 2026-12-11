// qdless-gui: a window with a built-in terminal emulator that runs qdless.
//
//   qdless-gui [--font DESC] [--size WxH] -- qdless [args]        window mode
//   qdless-gui --snapshot OUT.png [--size WxH] [--settle-ms N]
//              [--keys K1,K2,...] [--report-unknown] [--report-images]
//              -- qdless [args]
//
// Snapshot mode needs no display: it runs the child headlessly until its
// output settles, optionally sends keys, and renders the screen to a PNG.

#include "KeyEncoder.h"
#include "PtyChild.h"
#include "ScreenPainter.h"
#include "Terminal.h"

#include <fmt/format.h>

#include <chrono>
#include <cstdio>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <poll.h>
#include <stdexcept>
#include <string>
#include <vector>

namespace QdlessGui
{
int runWindow(const std::vector<std::string>& childArgv,
              const std::string& fontDesc,
              int initialW,
              int initialH);
}

namespace
{
using namespace QdlessGui;

struct Options
{
  std::string snapshot;
  std::string font = "Monospace 11";
  int width = 1600;
  int height = 900;
  int settleMs = 1500;
  std::vector<std::string> keys;
  bool reportUnknown = false;
  bool reportImages = false;
  std::vector<std::string> child;
};

void usage()
{
  std::cerr << "Usage: qdless-gui [--font DESC] [--size WxH] -- qdless [args]\n"
               "       qdless-gui --snapshot OUT.png [--size WxH] [--settle-ms N]\n"
               "                  [--keys K1,K2,...] [--report-unknown] [--report-images]\n"
               "                  -- qdless [args]\n";
}

bool parseSize(const std::string& s, int& w, int& h)
{
  return std::sscanf(s.c_str(), "%dx%d", &w, &h) == 2 && w > 0 && h > 0;
}

std::vector<std::string> split(const std::string& s, char sep)
{
  std::vector<std::string> out;
  std::string cur;
  for (char c : s)
  {
    if (c == sep)
    {
      out.push_back(cur);
      cur.clear();
    }
    else
      cur += c;
  }
  out.push_back(cur);
  return out;
}

Options parseOptions(int argc, char** argv)
{
  Options o;
  int i = 1;
  const auto value = [&](const char* name) -> std::string
  {
    if (i + 1 >= argc)
      throw std::runtime_error(fmt::format("{} needs a value", name));
    return argv[++i];
  };
  for (; i < argc; ++i)
  {
    const std::string a = argv[i];
    if (a == "--")
    {
      for (++i; i < argc; ++i)
        o.child.emplace_back(argv[i]);
      break;
    }
    if (a == "--snapshot")
      o.snapshot = value("--snapshot");
    else if (a == "--font")
      o.font = value("--font");
    else if (a == "--size")
    {
      if (!parseSize(value("--size"), o.width, o.height))
        throw std::runtime_error("--size must be WIDTHxHEIGHT");
    }
    else if (a == "--settle-ms")
      o.settleMs = std::stoi(value("--settle-ms"));
    else if (a == "--keys")
      o.keys = split(value("--keys"), ',');
    else if (a == "--report-unknown")
      o.reportUnknown = true;
    else if (a == "--report-images")
      o.reportImages = true;
    else if (a == "-h" || a == "--help")
    {
      usage();
      std::exit(0);
    }
    else
      throw std::runtime_error(fmt::format("unknown option '{}'", a));
  }
  if (o.child.empty())
    throw std::runtime_error("no command given after --");
  return o;
}

// Key names for --keys: a single character, or a named key
std::optional<KeyEvent> keyByName(const std::string& name)
{
  static const std::map<std::string, Key> named = {
      {"Enter", Key::Enter},   {"Esc", Key::Esc},
      {"Tab", Key::Tab},       {"Backspace", Key::Backspace},
      {"Up", Key::Up},         {"Down", Key::Down},
      {"Left", Key::Left},     {"Right", Key::Right},
      {"Home", Key::Home},     {"End", Key::End},
      {"PageUp", Key::PageUp}, {"PageDown", Key::PageDown},
      {"Insert", Key::Insert}, {"Delete", Key::Delete},
      {"F1", Key::F1},         {"F2", Key::F2},
      {"F3", Key::F3},         {"F4", Key::F4},
      {"F5", Key::F5},         {"F6", Key::F6},
      {"F7", Key::F7},         {"F8", Key::F8},
      {"F9", Key::F9},         {"F10", Key::F10},
      {"F11", Key::F11},       {"F12", Key::F12}};
  KeyEvent ev;
  if (name == "space")
  {
    ev.ch = U' ';
    return ev;
  }
  if (name.size() == 1)
  {
    ev.ch = static_cast<unsigned char>(name[0]);
    return ev;
  }
  const auto it = named.find(name);
  if (it == named.end())
    return std::nullopt;
  ev.key = it->second;
  return ev;
}

std::vector<std::pair<std::string, std::string>> childEnvironment()
{
  return {{"TERM", "xterm-256color"},
          {"COLORTERM", "truecolor"},
          {"ESCDELAY", "25"},
          {"QDLESS_GUI", "1"},
          {"QDLESS_KITTY_SHM", "1"}};
}

// Headless driver: child + terminal, pumped until the output settles
class Snapshot
{
 public:
  explicit Snapshot(const Options& o)
      : itsOpts(o),
        itsPainter(o.font, 1.0),
        itsMetrics(itsPainter.metrics()),
        itsTerm(rows(o.height), cols(o.width), itsMetrics.cellW, itsMetrics.cellH),
        itsChild(o.child,
                 childEnvironment(),
                 rows(o.height),
                 cols(o.width),
                 itsMetrics.cellW,
                 itsMetrics.cellH),
        itsWidth(o.width),
        itsHeight(o.height)
  {
  }

  int run()
  {
    pump();
    for (const auto& k : itsOpts.keys)
    {
      if (k.rfind("resize:", 0) == 0)
      {
        int w = 0;
        int h = 0;
        if (!parseSize(k.substr(7), w, h))
          throw std::runtime_error(fmt::format("bad key '{}'", k));
        resize(w, h);
      }
      else
      {
        const auto ev = keyByName(k);
        if (!ev)
          throw std::runtime_error(fmt::format("unknown key name '{}'", k));
        itsChild.write(encodeKey(*ev, itsTerm.parser.modes()));
      }
      pump();
    }
    writePng();
    if (itsOpts.reportImages)
    {
      std::cerr << fmt::format("cell={}x{} grid={}x{}\n",
                               itsMetrics.cellW,
                               itsMetrics.cellH,
                               itsTerm.screen.cols(),
                               itsTerm.screen.rows());
      std::cerr << fmt::format("shm-frames={}\n", itsTerm.kitty.shmTransfers());
      for (int id : itsTerm.screen.referencedImageIds())
        if (const Image* img = itsTerm.images.get(id))
          std::cerr << fmt::format("image={}x{}\n", img->w, img->h);
    }
    if (itsOpts.reportUnknown)
    {
      std::cerr << "unknown=" << itsTerm.parser.unknownCount() << '\n';
      for (const auto& s : itsTerm.parser.unknownSamples())
        std::cerr << "  " << s << '\n';
    }
    if (const auto st = itsChild.pollExit(); st && *st != 0)
    {
      std::cerr << fmt::format("qdless exited with status {}\n", *st);
      return 1;
    }
    return 0;
  }

 private:
  int rows(int h) const { return std::max(1, h / itsMetrics.cellH); }
  int cols(int w) const { return std::max(1, w / itsMetrics.cellW); }

  void resize(int w, int h)
  {
    itsWidth = w;
    itsHeight = h;
    itsTerm.screen.resize(rows(h), cols(w), itsMetrics.cellW, itsMetrics.cellH);
    itsChild.resize(rows(h), cols(w), itsMetrics.cellW, itsMetrics.cellH);
  }

  // Feed child output until it has been quiet for settleMs with no
  // synchronized update open, the child exits, or 60 s pass.
  void pump()
  {
    using clock = std::chrono::steady_clock;
    const auto hardDeadline = clock::now() + std::chrono::seconds(60);
    auto lastOutput = clock::now();
    while (clock::now() < hardDeadline)
    {
      pollfd pfd{itsChild.fd(), POLLIN, 0};
      ::poll(&pfd, 1, 20);
      const std::string data = itsChild.readAvailable();
      if (!data.empty())
      {
        itsTerm.parser.feed(data);
        const std::string replies = itsTerm.parser.takeReplies();
        if (!replies.empty())
          itsChild.write(replies);
        lastOutput = clock::now();
        continue;
      }
      if (itsChild.pollExit())
        return;
      const auto quiet =
          std::chrono::duration_cast<std::chrono::milliseconds>(clock::now() - lastOutput);
      if (quiet.count() >= itsOpts.settleMs && itsTerm.parser.frameComplete())
        return;
    }
  }

  void writePng() const
  {
    cairo_surface_t* surface = cairo_image_surface_create(CAIRO_FORMAT_RGB24, itsWidth, itsHeight);
    cairo_t* cr = cairo_create(surface);
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_paint(cr);
    itsPainter.paint(cr, itsTerm.screen, itsTerm.images);
    cairo_destroy(cr);
    const auto st = cairo_surface_write_to_png(surface, itsOpts.snapshot.c_str());
    cairo_surface_destroy(surface);
    if (st != CAIRO_STATUS_SUCCESS)
      throw std::runtime_error(
          fmt::format("cannot write {}: {}", itsOpts.snapshot, cairo_status_to_string(st)));
  }

  const Options& itsOpts;
  ScreenPainter itsPainter;
  FontMetrics itsMetrics;
  Terminal itsTerm;
  PtyChild itsChild;
  int itsWidth;
  int itsHeight;
};
}  // namespace

int main(int argc, char** argv)
{
  try
  {
    const Options opts = parseOptions(argc, argv);
    if (!opts.snapshot.empty())
    {
      Snapshot snap(opts);
      return snap.run();
    }
    return QdlessGui::runWindow(opts.child, opts.font, opts.width, opts.height);
  }
  catch (const std::exception& e)
  {
    std::cerr << "qdless-gui: " << e.what() << '\n';
    usage();
    return 2;
  }
}
