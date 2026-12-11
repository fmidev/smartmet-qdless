#include "GtkView.h"

#include "GdkKeys.h"
#include "KeyEncoder.h"
#include "PtyChild.h"
#include "QdlessGuiPointer.h"
#include "ScreenPainter.h"
#include "Terminal.h"

#include <fmt/format.h>
#include <gtk/gtk.h>
#include <glib-unix.h>

#include <chrono>
#include <csignal>
#include <cstdio>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <unistd.h>

namespace QdlessGui
{
namespace
{
using Clock = std::chrono::steady_clock;

// Window title: the last non-option argument, usually the data file
std::string windowTitle(const std::vector<std::string>& child)
{
  for (auto it = child.rbegin(); it != child.rend(); ++it)
    if (it + 1 != child.rend() && !it->empty() && (*it)[0] != '-')
    {
      // No std::filesystem: GCC 8 (RHEL 8) would need -lstdc++fs
      const auto slash = it->find_last_of('/');
      return fmt::format("qdless — {}", slash == std::string::npos ? *it : it->substr(slash + 1));
    }
  return "qdless";
}

class Window
{
 public:
  explicit Window(const WindowOptions& opts) : itsOpts(opts)
  {
    itsWindow = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(itsWindow), windowTitle(opts.child).c_str());
    gtk_window_set_default_size(GTK_WINDOW(itsWindow), opts.width, opts.height);

    itsArea = gtk_drawing_area_new();
    gtk_widget_set_can_focus(itsArea, TRUE);
    gtk_widget_add_events(itsArea,
                          GDK_KEY_PRESS_MASK | GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK |
                              GDK_POINTER_MOTION_MASK | GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
    gtk_container_add(GTK_CONTAINER(itsWindow), itsArea);

    g_signal_connect(itsArea, "draw", G_CALLBACK(onDraw), this);
    g_signal_connect(itsArea, "size-allocate", G_CALLBACK(onSizeAllocate), this);
    g_signal_connect(itsArea, "key-press-event", G_CALLBACK(onKeyPress), this);
    g_signal_connect(itsArea, "button-press-event", G_CALLBACK(onButton), this);
    g_signal_connect(itsArea, "button-release-event", G_CALLBACK(onButton), this);
    g_signal_connect(itsArea, "motion-notify-event", G_CALLBACK(onMotion), this);
    g_signal_connect(itsArea, "scroll-event", G_CALLBACK(onScroll), this);
    g_signal_connect(itsArea, "notify::scale-factor", G_CALLBACK(onScaleChanged), this);
    g_signal_connect(itsWindow, "delete-event", G_CALLBACK(onDelete), this);

    // Start the child at the requested size; size-allocate corrects it
    makePainter(1);
    const int rows = std::max(1, opts.height / itsMetrics.cellH);
    const int cols = std::max(1, opts.width / itsMetrics.cellW);
    itsTerm = std::make_unique<Terminal>(rows, cols, itsMetrics.cellW, itsMetrics.cellH);
    auto env = childEnvironment();
    itsPointerName = fmt::format("/qdless-ptr-{}", ::getpid());
    itsPointer = Qdless::createGuiPointer(itsPointerName);
    if (itsPointer != nullptr)
      env.emplace_back("QDLESS_GUI_POINTER", itsPointerName);
    try
    {
      itsChild = std::make_unique<PtyChild>(
          opts.child, env, rows, cols, itsMetrics.cellW, itsMetrics.cellH);
    }
    catch (...)
    {
      // ~Window does not run for a throwing constructor
      Qdless::destroyGuiPointer(itsPointer, itsPointerName);
      gtk_widget_destroy(itsWindow);
      throw;
    }
    itsTerm->kitty.setShmPrefix(fmt::format("/qdless-{}-", itsChild->pid()));

    itsIoSource = g_unix_fd_add(itsChild->fd(), G_IO_IN, onChildOutput, this);
    itsTimer = g_timeout_add(50, onTick, this);
    itsLastOutput = Clock::now();

    gtk_widget_show_all(itsWindow);
    gtk_widget_grab_focus(itsArea);
  }

  ~Window()
  {
    if (itsIoSource != 0)
      g_source_remove(itsIoSource);
    if (itsTimer != 0)
      g_source_remove(itsTimer);
    itsChild.reset();  // SIGHUP / SIGKILL and shm cleanup
    if (itsPointer != nullptr)
      Qdless::destroyGuiPointer(itsPointer, itsPointerName);
    if (itsWindow != nullptr)
      gtk_widget_destroy(itsWindow);
  }

  Window(const Window&) = delete;
  Window& operator=(const Window&) = delete;
  Window(Window&&) = delete;
  Window& operator=(Window&&) = delete;

  int exitStatus() const { return itsExitStatus; }

 private:
  void makePainter(int scale)
  {
    itsScale = std::max(1, scale);
    itsPainter = std::make_unique<ScreenPainter>(itsOpts.font, itsScale);
    itsMetrics = itsPainter->metrics();
  }

  // Grid size for the current allocation; resizes screen + child on change
  void applySize()
  {
    GtkAllocation a;
    gtk_widget_get_allocation(itsArea, &a);
    const int rows = std::max(1, a.height * itsScale / itsMetrics.cellH);
    const int cols = std::max(1, a.width * itsScale / itsMetrics.cellW);
    auto& s = itsTerm->screen;
    if (rows == s.rows() && cols == s.cols() && s.cellPxW() == itsMetrics.cellW &&
        s.cellPxH() == itsMetrics.cellH)
      return;
    s.resize(rows, cols, itsMetrics.cellW, itsMetrics.cellH);
    itsChild->resize(rows, cols, itsMetrics.cellW, itsMetrics.cellH);
    gtk_widget_queue_draw(itsArea);
  }

  void send(const std::string& bytes)
  {
    if (!bytes.empty())
      itsChild->write(bytes);
  }

  void handleKey(guint keyval, GdkModifierType state)
  {
    if (const auto ev = keyFromGdk(keyval, state))
      send(encodeKey(*ev, itsTerm->parser.modes()));
  }

  void mouse(MouseAction action, int button, double x, double y, guint state)
  {
    MouseEvent ev;
    ev.action = action;
    ev.button = button;
    ev.col = std::min(cellFromPointer(x, itsScale, itsMetrics.cellW), itsTerm->screen.cols() - 1);
    ev.row = std::min(cellFromPointer(y, itsScale, itsMetrics.cellH), itsTerm->screen.rows() - 1);
    ev.ctrl = (state & GDK_CONTROL_MASK) != 0;
    ev.alt = (state & GDK_MOD1_MASK) != 0;
    ev.shift = (state & GDK_SHIFT_MASK) != 0;
    ev.anyButtonHeld = itsHeldButton >= 0;
    // Publish the exact position before the report reaches the child
    Qdless::writeGuiPointer(itsPointer,
                            static_cast<int>(x * itsScale),
                            static_cast<int>(y * itsScale),
                            itsMetrics.cellW,
                            itsMetrics.cellH);
    if (action == MouseAction::Motion && itsHeldButton >= 0)
      ev.button = itsHeldButton;
    if (const auto bytes = encodeMouse(ev, itsTerm->parser.modes()))
      send(*bytes);
  }

  void childExited(int status)
  {
    if (status != 0)
      std::cerr << fmt::format("qdless exited with status {}\n", status);
    itsExitStatus = status;
    gtk_main_quit();
  }

  // --- self-test driver ------------------------------------------------

  void selftestStep()
  {
    const auto quiet =
        std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - itsLastOutput);
    if (quiet.count() < itsOpts.settleMs || !itsTerm->parser.frameComplete())
      return;
    if (itsNextKey < itsOpts.keys.size())
    {
      const std::string& k = itsOpts.keys[itsNextKey++];
      int w = 0;
      int h = 0;
      if (k.rfind("resize:", 0) == 0 && std::sscanf(k.c_str() + 7, "%dx%d", &w, &h) == 2)
        gtk_window_resize(GTK_WINDOW(itsWindow), w, h);
      else if (const guint kv = keyvalFromName(k); kv != 0)
        handleKey(kv, GdkModifierType(0));
      else
        std::cerr << fmt::format("qdless-gui: unknown key name '{}'\n", k);
      itsLastOutput = Clock::now();  // settle again
      return;
    }
    writeSelftestPng();
    if (itsOpts.reportImages)
      std::cerr << imageReport(*itsTerm);
    itsOpts.selftestPng.clear();
    gtk_window_close(GTK_WINDOW(itsWindow));  // same path as the user closing it
  }

  void writeSelftestPng() const
  {
    GtkAllocation a;
    gtk_widget_get_allocation(itsArea, &a);
    cairo_surface_t* surface =
        cairo_image_surface_create(CAIRO_FORMAT_RGB24, a.width * itsScale, a.height * itsScale);
    cairo_t* cr = cairo_create(surface);
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_paint(cr);
    itsPainter->paint(cr, itsTerm->screen, itsTerm->images);
    cairo_destroy(cr);
    cairo_surface_write_to_png(surface, itsOpts.selftestPng.c_str());
    cairo_surface_destroy(surface);
  }

  // --- GTK callbacks -----------------------------------------------------

  static gboolean onDraw(GtkWidget* /*widget*/, cairo_t* cr, gpointer self)
  {
    auto* w = static_cast<Window*>(self);
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_paint(cr);
    // The target has the device scale applied: undo it so the painter and
    // the Kitty images work in device pixels, one image pixel per pixel.
    cairo_save(cr);
    cairo_scale(cr, 1.0 / w->itsScale, 1.0 / w->itsScale);
    w->itsPainter->paint(cr, w->itsTerm->screen, w->itsTerm->images);
    cairo_restore(cr);
    return TRUE;
  }

  static void onSizeAllocate(GtkWidget* /*widget*/, GdkRectangle* /*alloc*/, gpointer self)
  {
    static_cast<Window*>(self)->applySize();
  }

  static void onScaleChanged(GObject* /*obj*/, GParamSpec* /*spec*/, gpointer self)
  {
    auto* w = static_cast<Window*>(self);
    w->makePainter(gtk_widget_get_scale_factor(w->itsArea));
    w->applySize();
  }

  static gboolean onKeyPress(GtkWidget* /*widget*/, GdkEventKey* ev, gpointer self)
  {
    static_cast<Window*>(self)->handleKey(ev->keyval, static_cast<GdkModifierType>(ev->state));
    return TRUE;
  }

  static gboolean onButton(GtkWidget* /*widget*/, GdkEventButton* ev, gpointer self)
  {
    auto* w = static_cast<Window*>(self);
    if (ev->type != GDK_BUTTON_PRESS && ev->type != GDK_BUTTON_RELEASE)
      return TRUE;  // ncurses detects double clicks itself
    if (ev->button < 1 || ev->button > 3)
      return TRUE;
    const int button = static_cast<int>(ev->button) - 1;  // GDK: 1 left, 2 middle, 3 right
    const bool press = ev->type == GDK_BUTTON_PRESS;
    w->mouse(press ? MouseAction::Press : MouseAction::Release, button, ev->x, ev->y, ev->state);
    w->itsHeldButton = press ? button : -1;
    gtk_widget_grab_focus(w->itsArea);
    return TRUE;
  }

  static gboolean onMotion(GtkWidget* /*widget*/, GdkEventMotion* ev, gpointer self)
  {
    auto* w = static_cast<Window*>(self);
    const int col = cellFromPointer(ev->x, w->itsScale, w->itsMetrics.cellW);
    const int row = cellFromPointer(ev->y, w->itsScale, w->itsMetrics.cellH);
    if (col == w->itsLastMotionCol && row == w->itsLastMotionRow)
    {
      // Terminals report motion per cell; the exact position still moves
      Qdless::writeGuiPointer(w->itsPointer,
                              static_cast<int>(ev->x * w->itsScale),
                              static_cast<int>(ev->y * w->itsScale),
                              w->itsMetrics.cellW,
                              w->itsMetrics.cellH);
      return TRUE;
    }
    w->itsLastMotionCol = col;
    w->itsLastMotionRow = row;
    w->mouse(MouseAction::Motion, 0, ev->x, ev->y, ev->state);
    return TRUE;
  }

  static gboolean onScroll(GtkWidget* /*widget*/, GdkEventScroll* ev, gpointer self)
  {
    auto* w = static_cast<Window*>(self);
    int steps = 0;
    if (ev->direction == GDK_SCROLL_UP)
      steps = -1;
    else if (ev->direction == GDK_SCROLL_DOWN)
      steps = 1;
    else if (ev->direction == GDK_SCROLL_SMOOTH)
    {
      // Touchpads: one wheel click per accumulated unit of scroll
      w->itsScrollAccum += ev->delta_y;
      while (w->itsScrollAccum >= 1.0)
      {
        ++steps;
        w->itsScrollAccum -= 1.0;
      }
      while (w->itsScrollAccum <= -1.0)
      {
        --steps;
        w->itsScrollAccum += 1.0;
      }
    }
    for (; steps < 0; ++steps)
      w->mouse(MouseAction::WheelUp, 0, ev->x, ev->y, ev->state);
    for (; steps > 0; --steps)
      w->mouse(MouseAction::WheelDown, 0, ev->x, ev->y, ev->state);
    return TRUE;
  }

  static gboolean onDelete(GtkWidget* /*widget*/, GdkEvent* /*ev*/, gpointer self)
  {
    auto* w = static_cast<Window*>(self);
    w->itsExitStatus = 0;
    gtk_main_quit();
    return TRUE;  // the Window destructor tears down child and widgets
  }

  static gboolean onChildOutput(gint /*fd*/, GIOCondition /*cond*/, gpointer self)
  {
    auto* w = static_cast<Window*>(self);
    const std::string data = w->itsChild->readAvailable();
    if (!data.empty())
    {
      w->itsTerm->parser.feed(data);
      w->send(w->itsTerm->parser.takeReplies());
      w->itsLastOutput = Clock::now();
      if (w->itsTerm->parser.frameComplete())
        gtk_widget_queue_draw(w->itsArea);
      return G_SOURCE_CONTINUE;
    }
    if (!w->itsChild->outputClosed())
      return G_SOURCE_CONTINUE;  // spurious wakeup
    // The child side closed (EIO). Its exit is reported by the timer once
    // waitpid sees it; stop watching the fd meanwhile.
    w->itsIoSource = 0;
    return G_SOURCE_REMOVE;
  }

  static gboolean onTick(gpointer self)
  {
    auto* w = static_cast<Window*>(self);
    w->itsChild->flush();
    if (const auto st = w->itsChild->pollExit())
    {
      // Drain whatever the child wrote last, then report
      w->itsTerm->parser.feed(w->itsChild->readAvailable());
      w->itsTimer = 0;
      w->childExited(*st);
      return G_SOURCE_REMOVE;
    }
    if (!w->itsOpts.selftestPng.empty())
      w->selftestStep();
    return G_SOURCE_CONTINUE;
  }

  WindowOptions itsOpts;
  GtkWidget* itsWindow = nullptr;
  GtkWidget* itsArea = nullptr;
  std::unique_ptr<ScreenPainter> itsPainter;
  FontMetrics itsMetrics;
  int itsScale = 1;
  std::unique_ptr<Terminal> itsTerm;
  std::unique_ptr<PtyChild> itsChild;
  std::string itsPointerName;
  Qdless::GuiPointer* itsPointer = nullptr;
  guint itsIoSource = 0;
  guint itsTimer = 0;
  Clock::time_point itsLastOutput;
  std::size_t itsNextKey = 0;
  int itsHeldButton = -1;
  int itsLastMotionCol = -1;
  int itsLastMotionRow = -1;
  double itsScrollAccum = 0;
  int itsExitStatus = 0;
};
}  // namespace

int runWindow(const WindowOptions& opts)
{
  if (gtk_init_check(nullptr, nullptr) == FALSE)
    throw std::runtime_error("cannot open a display");
  Window window(opts);
  // Ctrl-C in the launching terminal, closing it, or kill: leave through
  // gtk_main so ~Window stops the child and removes the shm objects
  auto quit = [](gpointer) -> gboolean
  {
    gtk_main_quit();
    return G_SOURCE_CONTINUE;
  };
  const guint sigSources[] = {g_unix_signal_add(SIGINT, quit, nullptr),
                              g_unix_signal_add(SIGTERM, quit, nullptr),
                              g_unix_signal_add(SIGHUP, quit, nullptr)};
  gtk_main();
  for (const guint id : sigSources)
    g_source_remove(id);
  return window.exitStatus();
}
}  // namespace QdlessGui
