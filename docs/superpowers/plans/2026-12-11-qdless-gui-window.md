# qdless `-X` GUI Window Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** `qdless -X <args>` opens its own window where maps, and later 3D, curtain and globe views, are drawn at the window's native pixel resolution, while every existing key, popup and mouse gesture keeps working.

**Architecture:** A new helper binary `qdless-gui` (GTK3 + Cairo + Pango) holds a small built-in terminal emulator. It runs the unchanged `qdless` as a child process on a pty (`TERM=xterm-256color`). It understands the subset of VT/xterm sequences that ncurses and qdless emit, plus the Kitty graphics protocol. Map frames go through POSIX shared memory (Kitty `t=s`) rather than base64. `qdless -X` only re-execs `qdless-gui`, so the main binary and its RPM never depend on GTK. Pointer positions at pixel accuracy reach the child through a small shared-memory side channel.

**Tech Stack:** C++17, GTK 3 (`gtk+-3.0`), pangocairo, `forkpty` (`-lutil`), POSIX shm (`-lrt` on el8), Boost.Test.

**Spec:** this conversation's decision (2026-12-11): "Option 3, architecture A — built-in terminal window; the point is full-resolution maps". Background: 2D `drawMap` already has a Kitty pixel path (`source/QdlessApp.cpp:6293-6318`). 3D, curtain, globe and cross-section are block-glyph only (`itsRenderer.render` at `QdlessApp.cpp:6705, 7168, 7581, 8374, 9028`).

## Global Constraints

- RHEL 8, 9 and 10 must all build: GCC 8 + boost169 on el8, glibc 2.28 there (so `forkpty` needs `-lutil` and `shm_open` needs `-lrt`), GTK ≥ 3.22.
- `qdless` itself gains no GTK/Pango/Cairo link dependency. GTK lives only in `qdless-gui`, packaged as subpackage `smartmet-qdless-gui` (`Requires: smartmet-qdless = %{version}-%{release}`).
- Never run `make format` in qdless (it reformats 54 files). Run `clang-format -i` only on new files.
- Use `fmt::format` everywhere, including debug output; no `printf`/`snprintf` in new code. Never use `std::regex`.
- Child environment set by `qdless-gui`: `TERM=xterm-256color`, `COLORTERM=truecolor`, `ESCDELAY=25`, `QDLESS_GUI=1`, `QDLESS_KITTY_SHM=1`, `QDLESS_GUI_POINTER=<shm name>`.
- Shm names: frames `/qdless-<childpid>-<counter>`, pointer `/qdless-ptr-<guipid>`.
- Default font `Monospace 11`, overridable with `qdless-gui --font "<pango desc>"`.
- Work on local branch `gui-window` in `~/hub/qdless`. Commit per task; push nothing until told.
- Spec bump (`YY.M.D-1.fmi`) happens once, in the packaging task.

## Review Focus

1. **Popup over a map image:** a popup drawn as text over a Kitty placement must be fully visible. Text written into a cell hides the image there (sixel-like semantics), and the image returns only when a new placement covers that cell. Test: Task 1 `text_punches_image_cell`, Task 3 `placement_then_text_then_placement`.
2. **Window resize during animation or inside a popup:** the child gets `SIGWINCH` with new `ws_xpixel`/`ws_ypixel`, placements left outside the new grid are dropped, and the next frame fills the window. Test: Task 1 `resize_drops_out_of_range_placements`, Task 6 `snapshot_resize_mid_run`.
3. **Shutdown:** closing the window kills the child (SIGHUP, then SIGKILL after 2 s), and a crashed child closes the window with its exit status on stderr. Neither may leak `/dev/shm/qdless-*`. Test: Task 5 `child_exit_is_reported`, Task 7 shm-leak check.
4. **Esc and Alt keys:** Esc must reach qdless promptly (ESCDELAY=25) and must not merge with the next key. Test: Task 4 `esc_is_single_byte`, Task 8 manual check.
5. **Large windows:** a 4K window means about 33 MB RGBA per frame. That must go through shm (no base64), and animation must not grow memory, because replaced images are freed. Test: Task 3 `fully_covered_image_is_freed`, Task 8 RSS check.

---

## File Structure

```
gui/                         # new: qdless-gui sources (no qdless headers except QdlessGuiPointer.h)
  main.cpp                   # option parsing, GTK window mode, --snapshot mode
  VtScreen.{h,cpp}           # cell grid, cursor, attrs, scroll region, image cell ownership
  VtParser.{h,cpp}           # byte state machine → VtScreen calls; device replies; modes
  KittyGraphics.{h,cpp}      # APC G parsing, chunk assembly, base64/shm decode, ImageStore
  KeyEncoder.{h,cpp}         # key + mouse events → xterm byte sequences
  PtyChild.{h,cpp}           # forkpty/exec, resize, nonblocking I/O, exit, shm cleanup
  ScreenPainter.{h,cpp}      # Cairo/Pango rendering of VtScreen + images; font metrics
  GtkView.{h,cpp}            # GtkWindow + GtkDrawingArea, event wiring, frame pacing
include/QdlessGuiPointer.h   # new: shared pointer struct (both binaries)
test/Makefile                # new: Boost.Test build for gui/ units + snapshot script
test/{VtScreen,VtParser,KittyGraphics,KeyEncoder,PtyChild}Test.cpp
test/gui-snapshot.sh         # headless end-to-end checks
main/qdless.cpp              # -X
source/QdlessGraphics.cpp    # renderKittyShm + kittyShmEnabled
source/QdlessApp.cpp         # GUI default mode, emitRaster/rasterGrid, precise pointer
Makefile, smartmet-qdless.spec, docs/user-guide.md, CLAUDE.md
```

All `gui/` code is in `namespace QdlessGui`. Everything except `GtkView` and `main.cpp` must compile without GTK headers, so tests link with nothing but pangocairo (ScreenPainter) or with no graphics libraries at all.

---

### Task 1: VtScreen cell grid + test harness

**Files:** Create `gui/VtScreen.{h,cpp}`, `test/Makefile`, `test/VtScreenTest.cpp`; modify top-level `Makefile` (`test` already delegates to `test/Makefile`).

**Interfaces — Produces:**
```cpp
struct Color { enum Kind : uint8_t { Default, Indexed, Rgb } kind = Default; uint8_t index = 0, r = 0, g = 0, b = 0; };
struct Attrs { Color fg, bg; bool bold = false, dim = false, reverse = false, underline = false; };
struct Cell  { char32_t ch = U' '; Attrs attrs; int imageId = 0; uint16_t imgCol = 0, imgRow = 0; }; // imageId 0 = text
class VtScreen {
 public:
  VtScreen(int rows, int cols, int cellPxW, int cellPxH);
  void resize(int rows, int cols, int cellPxW, int cellPxH);
  int rows() const; int cols() const; int cellPxW() const; int cellPxH() const;
  const Cell& at(int row, int col) const;
  int cursorRow() const; int cursorCol() const;
  Attrs& attrs();                               // current SGR state
  void moveTo(int row, int col);                // 0-based, clamped
  void putChar(char32_t ch);                    // DEC graphics mapping, autowrap, sets imageId=0
  void carriageReturn(); void lineFeed(); void reverseIndex(); void backspace(); void tab();
  void eraseInDisplay(int mode); void eraseInLine(int mode); void eraseChars(int n);
  void insertChars(int n); void deleteChars(int n); void insertLines(int n); void deleteLines(int n);
  void repeatLast(int n);                       // CSI b
  void setScrollRegion(int top, int bottom);    // 0-based inclusive; resets cursor home
  void saveCursor(); void restoreCursor();
  void setAutowrap(bool); void setDecGraphics(bool g0IsDecSpecial);
  void useAltScreen(bool);                      // ?1049 semantics incl. save/restore cursor
  void placeImage(int imageId, int widthPx, int heightPx); // at cursor; span = ceil(px/cellPx)
  std::vector<int> referencedImageIds() const;  // for ImageStore GC
  uint64_t generation() const;                  // bumped on every mutation
};
```

- [ ] **Step 1: Write failing tests** in `test/VtScreenTest.cpp` (Boost.Test):
  - `put_and_wrap`: a 3×4 screen; write "abcde" → row 0 "abcd", (1,0)='e'; with autowrap off, "abcde" → row 0 "abce".
  - `dec_graphics_maps_box`: `setDecGraphics(true)`, `putChar('q')` → `U'─'`, `'x'` → `U'│'`, `'l'` → `U'┌'`.
  - `scroll_region_linefeed`: region rows 1..2 on a 4-row screen; LF at row 2 scrolls only rows 1..2.
  - `erase_modes`: ED 0/1/2 and EL 0/1/2 clear the right cells to the current bg (bce).
  - `insert_delete`: ICH/DCH/IL/DL shift contents as xterm does.
  - `text_punches_image_cell`: an 8×16 cell, `placeImage(7, 32, 32)` at (0,0) marks 4×2 cells with `imageId==7` and correct `imgCol/imgRow`; `putChar('x')` at (0,1) → that cell `imageId==0`, the neighbours remain 7.
  - `resize_drops_out_of_range_placements`: after `resize` to a smaller grid, `referencedImageIds()` excludes images whose cells were cut.
- [ ] **Step 2:** `make -C test test` → FAIL (does not compile).
- [ ] **Step 3: Implement.** Create `test/Makefile` modelled on other SmartMet `test/Makefile`s (`-I../gui`, link `-lboost_unit_test_framework`, one executable per `*Test.cpp`, `test:` runs them all). Then implement VtScreen. Keep a main and an alt buffer; ED 2 also clears image cells.
- [ ] **Step 4:** `make -C test test` → all VtScreen tests PASS.
- [ ] **Step 5: Commit** `gui: VtScreen cell grid with image cell ownership`.

### Task 2: VtParser + device replies

**Files:** Create `gui/VtParser.{h,cpp}`, `test/VtParserTest.cpp`.

**Interfaces — Consumes:** VtScreen (Task 1); `KittyGraphics::handleApc` (Task 3; until then, store APC bodies in a vector for tests). **Produces:**
```cpp
struct Modes { bool appCursor = false, appKeypad = false, cursorVisible = true, syncOutput = false;
               int mouseTracking = 0; /* 0, 1000, 1002, 1003 */ bool sgrMouse = false; };
class VtParser {
 public:
  using ApcHandler = std::function<std::string(std::string_view body)>; // returns reply bytes
  VtParser(VtScreen& screen, ApcHandler apc);
  void feed(std::string_view bytes);        // handles split UTF-8 / split escapes across calls
  std::string takeReplies();                // bytes the child expects back (DA1, 16t, 6n, APC)
  const Modes& modes() const;
  bool frameComplete() const;               // false while inside ?2026h … ?2026l
  std::size_t unknownCount() const; const std::vector<std::string>& unknownSamples() const; // first 32
};
```
Replies (exact): DA1 `\x1b[c` → `\x1b[?62;22c` (no sixel bit, so qdless never selects Sixel). `\x1b[16t` → `\x1b[6;<cellPxH>;<cellPxW>t`. DSR `\x1b[6n` → `\x1b[<row+1>;<col+1>R`. `\x1b[14t` → `\x1b[4;<rows*cellPxH>;<cols*cellPxW>t`.

Must implement: C0 (BEL ignored, BS, HT, LF/VT/FF, CR, SO/SI ignored); ESC `7 8 M D E c = >`, `( 0`/`( B`; CSI `A B C D E F G H f d e a ` J K X @ P L M S T b r s u m n c t h l` with `?` private modes `1, 7, 25, 47, 1047, 1048, 1049, 1000, 1002, 1003, 1006, 2004, 2026`; SGR `0 1 2 4 7 22 24 27 30-37 38;5 38;2 39 40-47 48;5 48;2 49 90-97 100-107`; OSC (consume to BEL/ST, ignore); DCS (consume, ignore); APC (pass body to handler).

- [ ] **Step 1: Write failing tests:**
  - `split_utf8_and_csi`: feeding `"\xe2\x96"` then `"\x88\x1b["` then `"2;3H"` yields `U'█'` at (0,0) and the cursor at (1,2).
  - `sgr_truecolor_and_256`: `\x1b[38;2;1;2;3;48;5;196m` → fg Rgb(1,2,3), bg Indexed 196.
  - `device_replies`: on a screen with cells 9×18 and 24×80, feeding `\x1b[c\x1b[16t` makes `takeReplies()` return `"\x1b[?62;22c\x1b[6;18;9t"`.
  - `sync_frame`: `frameComplete()` is false after `\x1b[?2026h` and true after `\x1b[?2026l`.
  - `mouse_modes`: `\x1b[?1000;1006h` → `mouseTracking==1000 && sgrMouse`.
  - `apc_routed`: `\x1b_Gi=31,a=q;AAAA\x1b\\` calls the handler with body `"Gi=31,a=q;AAAA"`, and its return value appears in `takeReplies()`.
  - `unknown_counted`: `\x1b[5Z` increments `unknownCount()` and does not corrupt the following text.
- [ ] **Step 2:** run → FAIL. **Step 3:** implement (VT500-style state machine: ground/escape/csi_entry/csi_param/osc/dcs/apc). **Step 4:** run → PASS.
- [ ] **Step 5: Commit** `gui: VtParser with xterm subset and device replies`.

### Task 3: Kitty graphics + ImageStore

**Files:** Create `gui/KittyGraphics.{h,cpp}`, `test/KittyGraphicsTest.cpp`.

**Interfaces — Consumes:** `VtScreen::placeImage`, `referencedImageIds`. **Produces:**
```cpp
struct Image { int w = 0, h = 0; std::vector<uint32_t> argb; }; // premultiplied CAIRO_FORMAT_ARGB32
class ImageStore { public: int add(Image img); const Image* get(int id) const;
                   void retainOnly(const std::vector<int>& ids); std::size_t size() const; };
class KittyGraphics {
 public:
  KittyGraphics(VtScreen& screen, ImageStore& store);
  std::string handleApc(std::string_view body);   // body starts with 'G'
};
```
Supported: `a=T` (transmit and display at the cursor), `a=t`/`a=p` (with `i=`), `a=q` (reply `\x1b_Gi=<i>;OK\x1b\\`), `a=d` (delete all/by id), `f=24|32`, `s=,v=`, `m=0|1` chunking, `t=d` (base64), `t=s` (base64 shm name: `shm_open` O_RDONLY, mmap `s*v*bpp`, copy, `shm_unlink`). `q=1|2` suppress OK/error replies as the spec says. After each placement, call `store.retainOnly(screen.referencedImageIds())`. The cursor does not move after a placement (qdless always repositions explicitly).

- [ ] **Step 1: Write failing tests:**
  - `direct_rgba_two_chunks`: 2×1 RGBA (255,0,0,255),(0,0,0,0) split over m=1/m=0 → stored as `{0xFFFF0000, 0x00000000}`, and screen cell (0,0) has an image id.
  - `rgb24`: f=24 1×1 (1,2,3) → `0xFF010203`.
  - `shm_transfer`: test creates `/qdless-test-<pid>` with 4×4 RGBA and sends `t=s` with base64 name → the image matches, and `shm_open` of the name afterwards fails with ENOENT.
  - `query_reply`: `Gi=31,s=1,v=1,a=q,t=d,f=24;AAAA` → `\x1b_Gi=31;OK\x1b\\`.
  - `placement_then_text_then_placement`: place, overwrite one cell with text, place again → every cell has the new image id.
  - `fully_covered_image_is_freed`: two placements over the same rect → `store.size()==1`.
- [ ] **Step 2–4:** FAIL → implement → PASS. Wire it into VtParser via the `ApcHandler` lambda in a small helper `struct Terminal { VtScreen screen; ImageStore images; KittyGraphics kitty; VtParser parser; Terminal(int rows,int cols,int pxW,int pxH); };` in `gui/VtParser.h`.
- [ ] **Step 5: Commit** `gui: Kitty graphics with shm transfer`.

### Task 4: KeyEncoder

**Files:** Create `gui/KeyEncoder.{h,cpp}`, `test/KeyEncoderTest.cpp`.

**Interfaces — Consumes:** `Modes` (Task 2). **Produces:**
```cpp
enum class Key { Char, Enter, Esc, Tab, Backspace, Up, Down, Left, Right, Home, End, PageUp, PageDown, Insert, Delete, F1, F2, F3, F4, F5, F6, F7, F8, F9, F10, F11, F12 };
struct KeyEvent { Key key = Key::Char; char32_t ch = 0; bool ctrl = false, alt = false, shift = false; };
std::string encodeKey(const KeyEvent& ev, const Modes& modes);
enum class MouseAction { Press, Release, Motion, WheelUp, WheelDown };
struct MouseEvent { MouseAction action; int button; /* 0 left, 1 middle, 2 right */ int row, col; bool ctrl, alt, shift; bool anyButtonHeld; };
std::optional<std::string> encodeMouse(const MouseEvent& ev, const Modes& modes); // nullopt = not reported
```
xterm encodings: arrows `\x1b[A` normally and `\x1bOA` when `appCursor`. Modified arrows `\x1b[1;<m>A` (m = 1 + shift + 2·alt + 4·ctrl). Home/End `\x1b[H`/`\x1b[F` (`\x1bOH`/`\x1bOF` in appCursor). PgUp/PgDn `\x1b[5~`/`\x1b[6~`, Ins/Del `\x1b[2~`/`\x1b[3~`. F1–F4 `\x1bOP..S`, F5–F12 `\x1b[15~ 17~ 18~ 19~ 20~ 21~ 23~ 24~`. Enter `\r`, Backspace `\x7f`, Tab `\t`, Shift+Tab `\x1b[Z`. Ctrl+letter → 0x01–0x1a. Alt+X → `\x1b` + X. Mouse: SGR `\x1b[<b;col+1;row+1M/m` when `sgrMouse`, otherwise X10 `\x1b[M` + 3 bytes (32+…). Wheel is button 64/65. Motion: only when 1002 (with a held button) or 1003.

- [ ] **Step 1: Write failing tests** with the exact bytes above: `arrows_app_cursor`, `modified_arrow`, `function_keys`, `esc_is_single_byte` (`encodeKey({Key::Esc})=="\x1b"`), `utf8_char` (`'ä'` → `"\xc3\xa4"`), `ctrl_letter`, `sgr_press_release_wheel`, `motion_only_when_tracking`.
- [ ] **Step 2–4:** FAIL → implement → PASS. **Step 5: Commit** `gui: key and mouse encoder`.

### Task 5: PtyChild + snapshot driver + sequence inventory

**Files:** Create `gui/PtyChild.{h,cpp}`, `gui/ScreenPainter.{h,cpp}`, `gui/main.cpp` (snapshot mode only), `test/PtyChildTest.cpp`, `test/gui-snapshot.sh`; modify `Makefile` (target `qdless-gui`).

**Interfaces — Produces:**
```cpp
class PtyChild {
 public:
  PtyChild(const std::vector<std::string>& argv, const std::vector<std::pair<std::string,std::string>>& env,
           int rows, int cols, int pxW, int pxH);  // forkpty + execvp; throws std::runtime_error
  int fd() const; pid_t pid() const;
  void resize(int rows, int cols, int pxW, int pxH);  // TIOCSWINSZ incl. ws_xpixel/ws_ypixel
  std::string readAvailable();                        // nonblocking; "" when nothing
  void write(std::string_view bytes);                 // buffers on EAGAIN
  std::optional<int> pollExit();                      // waitpid WNOHANG → exit status
  ~PtyChild();                                        // SIGHUP, 2 s, SIGKILL; unlink /dev/shm/qdless-<pid>-*
};
struct FontMetrics { int cellW = 0, cellH = 0, ascent = 0; };  // device pixels
class ScreenPainter {
 public:
  ScreenPainter(const std::string& fontDesc, double deviceScale);
  FontMetrics metrics() const;
  void paint(cairo_t* cr, const VtScreen& screen, const ImageStore& images) const;
};
```
Paint order per frame: cell backgrounds (default bg black, default fg light grey), then image cells (blit the `imgCol/imgRow` sub-rect of each image with `cairo_set_source_surface` + clip), then text. Draw text per row as one PangoLayout per run of equal attrs at fixed cell x positions; Pango's font fallback supplies sextant/braille glyphs. Cell metrics: width = ceil of approximate digit width, height = ascent + descent, both in device pixels.

Snapshot CLI: `qdless-gui --snapshot out.png --size 1600x900 [--settle-ms 1500] [--keys "<keyspec>"] [--report-unknown] -- <qdless args>`. It derives rows/cols from size ÷ cell, starts the child with the Global Constraints env, and pumps I/O and replies until the output has been idle for `settle-ms` and `frameComplete()`. It then sends the `--keys` events (comma-separated names such as `Right,space,q`; settle after each), writes the PNG, and with `--report-unknown` prints `unknown=<n>` plus the samples to stderr. It does not call `gtk_init`.

- [ ] **Step 1: Write failing tests:** `PtyChildTest`: `echo_roundtrip` (`/bin/cat`: write "hi\n", read "hi" back), `resize_seen_by_child` (`stty size` after resize prints `30 100`), `child_exit_is_reported` (`/bin/sh -c 'exit 3'` → `pollExit()==3`). `gui-snapshot.sh` (exits non-zero on failure): runs qdless-gui with `--report-unknown -- /usr/share/smartmet/test/data/metcoop/metcoop.sqd` and asserts `unknown=0`, a PNG of 1600×900, and more than 2000 distinct colours inside the map area (block mode tops out far lower; read with `python3 -I -c` + PIL or `magick identify -format %k`).
- [ ] **Step 2:** run → FAIL. **Step 3:** implement. Add each sequence that `--report-unknown` shows to VtParser, with a unit test in `VtParserTest.cpp`, until unknown=0. Also run the snapshot with `--keys` for `?` (help), `p` (param menu), `L` (legend) and `S` (graphics toggle), keeping unknown=0.
- [ ] **Step 4:** `make -C test test` → PASS.
- [ ] **Step 5: Commit** `gui: pty child, Cairo painter and headless snapshot mode`.

### Task 6: qdless side — GUI defaults, shm frames, `-X`

**Files:** Modify `main/qdless.cpp`, `source/QdlessGraphics.cpp`, `include/QdlessGraphics.h`, `source/QdlessApp.cpp` (`runInteractive` ~9489, `drawMap` switch ~6307).

**Interfaces — Produces:**
```cpp
bool kittyShmEnabled();   // getenv("QDLESS_KITTY_SHM")=="1", cached
void renderKittyShm(std::ostream& os, const std::vector<Rgb>& pixels, int subWidth, int subHeight,
                    int originRow, int originCol);   // same placement as renderKitty, t=s,f=32
```
- `renderKitty` calls `renderKittyShm` when `kittyShmEnabled()`. Name `/qdless-<getpid()>-<counter>`, `O_CREAT|O_EXCL`, size w·h·4, unmap and close after writing. The receiver unlinks it.
- `runInteractive`: after `probeTerminalCapabilities()`, if `getenv("QDLESS_GUI")` and `itsCaps.kitty`, set `itsGraphicsMode = GraphicsMode::Kitty`.
- `-X`/`--x11` option: if combined with `--dump`, `--extrema` or `--help`, exit 1 with `qdless: -X cannot be combined with --dump`. If neither `DISPLAY` nor `WAYLAND_DISPLAY` is set, exit 1 with `qdless: -X needs a graphical display`. Otherwise `execvp("qdless-gui", {"qdless-gui", "--", "/proc/self/exe" resolved path, <argv without -X>})`. On ENOENT: `qdless: -X needs the smartmet-qdless-gui package`. qdless-gui window mode takes the child command after `--`.

- [ ] **Step 1: Write failing test:** extend `gui-snapshot.sh` with `snapshot_resize_mid_run` (`--keys "resize:1200x700"` → PNG 1200×700, map area still has >2000 colours) and `shm_no_leak` (no `/dev/shm/qdless-*` left after the run). Add `qdless -X --dump x` → exit 1 with the exact message.
- [ ] **Step 2:** run → FAIL (base64 path still used, so the shm test and the colour count fail before the GUI default exists). **Step 3:** implement. **Step 4:** run → PASS.
- [ ] **Step 5: Commit** `qdless: -X re-execs qdless-gui; Kitty shm frames; GUI defaults to Kitty`.

### Task 7: GTK window mode

**Files:** Create `gui/GtkView.{h,cpp}`; modify `gui/main.cpp`.

**Interfaces — Consumes:** Terminal (Task 3), PtyChild (Task 5), ScreenPainter, `encodeKey`/`encodeMouse`. **Produces:** `int runWindow(const std::vector<std::string>& childArgv, const std::string& fontDesc, int initialW, int initialH);`

Behaviour:
- GtkWindow titled `qdless — <first file arg basename>`, default 1600×900, containing a GtkDrawingArea that can take focus.
- `g_unix_fd_add` on the pty fd: feed the parser and write replies back. Queue a redraw only when `frameComplete()`, coalesced to at most one per frame clock tick.
- `size-allocate`: rows/cols = floor(alloc × scale ÷ cell). Call `PtyChild::resize` and `VtScreen::resize` only when they change; any leftover pixel margin is painted black.
- HiDPI: `deviceScale = gtk_widget_get_scale_factor`. Cell metrics and the `\x1b[16t` reply are in device pixels, and `cairo_surface_set_device_scale` is applied when painting.
- `key-press-event` → map GDK keyvals to KeyEvent; `button-press/release`, `motion-notify` and `scroll` → MouseEvent with cell = floor(px ÷ cell).
- Child exit → print `qdless exited with status <n>` to stderr only if n≠0, destroy the window, and return n. Window close (`delete-event`) → destroy PtyChild (SIGHUP/SIGKILL plus shm cleanup) and return 0.

- [ ] **Step 1:** Manual verification checklist in `test/gui-manual.md`. GTK window behaviour can't be unit-tested here, so the logic stays in Tasks 1–5. Checklist: launch, pan/zoom/drag, every popup (`?`, `p`, `l`, `L`, `/`, probe click), animation Space, resize while animating, Esc closes popups promptly, close window → `pgrep qdless` empty and no `/dev/shm/qdless-*`, `kill -9` child → window closes.
- [ ] **Step 2:** Implement. **Step 3:** Run the checklist on Wayland and on X11 (`GDK_BACKEND=x11`). All items pass.
- [ ] **Step 4: Commit** `gui: GTK window mode`.

### Task 8: Pixel-precise pointer

**Files:** Create `include/QdlessGuiPointer.h`; modify `gui/GtkView.cpp`, `source/QdlessApp.cpp` (KEY_MOUSE ~5967, `cellToViewport`, `cellToLatLon`).

**Interfaces — Produces:**
```cpp
struct GuiPointer { std::atomic<uint32_t> seq; int32_t pxX, pxY, cellPxW, cellPxH; }; // seqlock: odd seq = writing
GuiPointer* createGuiPointer(const std::string& name);       // gui side, O_CREAT, unlink at exit
const GuiPointer* attachGuiPointer();                         // qdless side, from env; nullptr if absent
std::optional<std::pair<double,double>> readPointerCell(const GuiPointer* p, int eventRow, int eventCol);
// → fractional (col,row); nullopt unless floor() matches the ncurses event cell (stale-guard)
```
App adds `bool cellToViewport(const UI&, double cellX, double cellY, float& u, float& v) const;` and a `cellToLatLon` overload taking doubles. The int versions forward to these with `+0.5`. Drag pan, wheel zoom anchor, probe and cross-section picks use `readPointerCell` when it is available.

- [ ] **Step 1: Write failing test** in `test/KeyEncoderTest.cpp` (pure function): `pointer_cell_fraction` — cell 10×20 with px (105, 47) → (10.5, 2.35); `pointer_stale_rejected` — event cell (3,3) vs px in cell (4,3) → nullopt.
- [ ] **Step 2–4:** FAIL → implement → PASS; manual: wheel-zoom keeps the point under the cursor fixed to within one pixel.
- [ ] **Step 5: Commit** `qdless: pixel-precise pointer from qdless-gui`.

### Task 9: Full-resolution 3D, curtain, globe and cross-section

**Files:** Modify `include/QdlessApp.h`, `source/QdlessApp.cpp` (`drawMap` ~6293-6318, `draw3D` ~6705, `draw3DQueryData` ~7168, `draw3DSurfaceStack` ~7581, `draw3DCrossSection` ~8374, `drawGlobe` ~9028).

**Interfaces — Produces:**
```cpp
struct RasterGrid { int subPerCellX; int subPerCellY; double subPixelAspect; }; // aspect = physical h/w of one sub-pixel
RasterGrid rasterGrid() const;  // gfx: {cellPxW, cellPxH, 1.0}; block: {2, subRowsForStyle, (cellPxH/subRows)/(cellPxW/2)}
void emitRaster(std::ostringstream& os, const std::vector<Rgb>& pixels, int subW, int subH, int row, int col);
```
Replace the `drawMap` switch and the five `itsRenderer.render` calls with `emitRaster`, and derive each view's subW/subH from `rasterGrid()`. Each view's existing cell-aspect correction (its `yscale`, e.g. the 1:2 cell comment above `draw3D`) must use `subPixelAspect` rather than a hard-coded block-mode factor. Leave the popup sparkline (`QdlessApp.cpp:2406`) and the exit effects (`:9377`) block-only. Braille overlays in these views get the same Braille→Thick promotion as `drawMap`.

- [ ] **Step 1: Write failing tests** in `gui-snapshot.sh`: `globe_is_round` (`--globe`, measure the bbox of non-black pixels in the map area: |w/h − 1| < 0.02); `3d_full_res` (`--3d` on metcoop.sqd: >2000 colours); `curtain_full_res` (keys `v`: >2000 colours); `block_mode_unchanged` (`--keys S` toggles back to block; globe still round within 0.05).
- [ ] **Step 2–4:** FAIL → implement view by view, running the tests after each → PASS. Also verify `qdless --dump --globe` output is byte-identical to before the change (block path untouched): `diff <(git stash; ./qdless --dump --globe f) <(./qdless --dump --globe f)`.
- [ ] **Step 5: Commit** `qdless: native-resolution rasters for 3D, curtain, globe`.

### Task 10: Packaging and docs

**Files:** Modify `Makefile`, `smartmet-qdless.spec`, `docs/user-guide.md`, `CLAUDE.md`, `README.md`.

- Makefile: `qdless-gui` target with `$(shell pkg-config --cflags --libs gtk+-3.0 pangocairo) -lutil -lrt`. Use raw `pkg-config`, not `REQUIRES` (allowlist). `all` builds both; `install` installs `$(bindir)/qdless-gui`.
- spec: `BuildRequires: gtk3-devel pango-devel cairo-devel`. Subpackage `%package gui` with `Summary: GTK window front end for qdless (-X)`, `Requires: %{name} = %{version}-%{release}` and `%files gui` → `%{_bindir}/qdless-gui`. Bump version `YY.M.D-1.fmi` and add a changelog line.
- Docs: user-guide section "Graphical window (-X)" covering requirements, font option, what is full-resolution and what stays text, and troubleshooting messages. CLAUDE.md: architecture paragraph plus the gui/ file map.

- [ ] **Step 1:** `make rpm` on el10 locally; then el8 and el9 through local woodpecker (`~/woodpecker`, `--rhel el8`) → all build; `rpm -qpR` shows that `smartmet-qdless` has no gtk dependency.
- [ ] **Step 2:** `make -C test test && test/gui-snapshot.sh` → PASS.
- [ ] **Step 3: Commit** `Version YY.M.D-1: qdless -X GTK window (smartmet-qdless-gui)`.

---

## Estimate

| Task | Days |
|---|---|
| 1 VtScreen | 2 |
| 2 VtParser | 2 |
| 3 Kitty + shm | 1.5 |
| 4 KeyEncoder | 1 |
| 5 PtyChild + painter + snapshot + inventory | 3 |
| 6 qdless side | 1 |
| 7 GTK window | 3 |
| 8 Pixel pointer | 1.5 |
| 9 Other views full-res | 3–5 |
| 10 Packaging/docs | 1 |
| **Total** | **~19–21 working days** |

Tasks 1–7 give a working `-X` window with a full-resolution 2D map. Task 8 adds pixel-accurate mouse, and Task 9 extends full resolution to the 3D, curtain and globe views. Each can stop at its boundary.
