#pragma once

// Byte-stream parser of the qdless-gui terminal emulator.
//
// A VT500-style state machine (ground / escape / CSI / OSC / DCS / APC)
// that applies the xterm subset used by ncurses (TERM=xterm-256color) and
// qdless to a VtScreen. Input may be split anywhere: UTF-8 sequences and
// escape sequences resume across feed() calls. Device queries (DA1, cell
// and window pixel size, cursor position) produce replies collected for the
// caller to write back to the child. APC bodies (Kitty graphics) go to the
// ApcHandler, whose return value is appended to the replies.

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace QdlessGui
{
class VtScreen;
struct Color;

struct Modes
{
  bool appCursor = false;
  bool appKeypad = false;
  bool cursorVisible = true;
  bool syncOutput = false;
  bool bracketedPaste = false;
  int mouseTracking = 0;  // 0, 1000, 1002 or 1003
  bool sgrMouse = false;
};

class VtParser
{
 public:
  using ApcHandler = std::function<std::string(std::string_view body)>;

  VtParser(VtScreen& screen, ApcHandler apc);

  void feed(std::string_view bytes);
  std::string takeReplies();
  const Modes& modes() const { return itsModes; }
  // False while the child is inside a ?2026h ... ?2026l synchronized update
  bool frameComplete() const { return !itsModes.syncOutput; }

  std::size_t unknownCount() const { return itsUnknownCount; }
  const std::vector<std::string>& unknownSamples() const { return itsUnknownSamples; }

 private:
  enum class State : std::uint8_t
  {
    Ground,
    Escape,
    EscCharset,  // after ESC ( ) * + : one designator byte follows
    EscHash,     // after ESC #
    Csi,
    String,     // OSC / DCS / PM / SOS body: consumed and ignored
    StringEsc,  // ESC seen inside a string: '\' terminates
    Apc,
    ApcEsc,
  };

  void ground(unsigned char b);
  void putCodepoint(char32_t cp);
  void escape(unsigned char b);
  void csiByte(unsigned char b);
  void stringByte(unsigned char b);
  void apcByte(unsigned char b);
  void csiDispatch(char final);
  void csiSpecial(char final,
                  const std::vector<int>& p,
                  const std::function<std::string()>& sample);
  bool csiCursor(char final, const std::vector<int>& p);
  static bool extendedColor(const std::vector<int>& p, std::size_t& i, Color& out);
  void sgr(const std::vector<int>& p);
  void setPrivateMode(int mode, bool on);
  void unknown(const std::string& what);

  VtScreen& itsScreen;
  ApcHandler itsApc;
  Modes itsModes;
  State itsState = State::Ground;

  // UTF-8 decoder
  char32_t itsCodepoint = 0;
  int itsUtf8Remaining = 0;

  // CSI collection
  char itsCsiPrefix = 0;  // '?', '>', '=', '<' or 0
  std::string itsCsiParams;
  std::string itsCsiIntermediates;
  char itsCharsetTarget = 0;

  std::string itsApcBody;
  std::string itsReplies;
  std::size_t itsUnknownCount = 0;
  std::vector<std::string> itsUnknownSamples;
};
}  // namespace QdlessGui
