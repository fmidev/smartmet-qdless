#include "VtParser.h"

#include "VtScreen.h"

#include <fmt/format.h>

#include <algorithm>

namespace QdlessGui
{
namespace
{
constexpr std::size_t kMaxSamples = 32;
constexpr std::size_t kMaxApcBytes = 512U * 1024U * 1024U;

// Parse "1;;3" into {1, -1, 3}; ':' sub-parameters are treated as ';'
std::vector<int> parseParams(const std::string& s)
{
  std::vector<int> out;
  int value = -1;
  for (char ch : s)
  {
    if (ch >= '0' && ch <= '9')
      value = std::min((value < 0 ? 0 : value) * 10 + (ch - '0'), 1000000);
    else if (ch == ';' || ch == ':')
    {
      out.push_back(value);
      value = -1;
    }
  }
  out.push_back(value);
  return out;
}

int param(const std::vector<int>& p, std::size_t i, int dflt)
{
  if (i >= p.size() || p[i] < 0)
    return dflt;
  return p[i];
}

// CSI cursor counts: 0 and missing both mean 1
int count(const std::vector<int>& p, std::size_t i)
{
  return std::max(1, param(p, i, 1));
}
}  // namespace

VtParser::VtParser(VtScreen& screen, ApcHandler apc) : itsScreen(screen), itsApc(std::move(apc)) {}

std::string VtParser::takeReplies()
{
  std::string out;
  out.swap(itsReplies);
  return out;
}

void VtParser::unknown(const std::string& what)
{
  ++itsUnknownCount;
  if (itsUnknownSamples.size() < kMaxSamples &&
      std::find(itsUnknownSamples.begin(), itsUnknownSamples.end(), what) ==
          itsUnknownSamples.end())
    itsUnknownSamples.push_back(what);
}

void VtParser::feed(std::string_view bytes)
{
  for (char c : bytes)
  {
    const auto b = static_cast<unsigned char>(c);
    switch (itsState)
    {
      case State::Ground:
        ground(b);
        break;
      case State::Escape:
        escape(b);
        break;
      case State::EscCharset:
        if (itsCharsetTarget == '(')
          itsScreen.setDecGraphics(b == '0');
        itsState = State::Ground;
        break;
      case State::EscHash:
        itsState = State::Ground;  // DECALN etc.: ignored
        break;
      case State::Csi:
        csiByte(b);
        break;
      case State::String:
      case State::StringEsc:
        stringByte(b);
        break;
      case State::Apc:
      case State::ApcEsc:
        apcByte(b);
        break;
    }
  }
}

void VtParser::csiByte(unsigned char b)
{
  if (b == 0x1b)
  {
    unknown("CSI aborted");
    itsState = State::Escape;
  }
  else if (b >= 0x40 && b <= 0x7e)
  {
    itsState = State::Ground;
    csiDispatch(static_cast<char>(b));
  }
  else if (b >= 0x3c && b <= 0x3f && itsCsiParams.empty() && itsCsiPrefix == 0)
    itsCsiPrefix = static_cast<char>(b);
  else if ((b >= '0' && b <= '9') || b == ';' || b == ':')
    itsCsiParams += static_cast<char>(b);
  else if (b >= 0x20 && b <= 0x2f)
    itsCsiIntermediates += static_cast<char>(b);
  else if (b == 0x08)
    itsScreen.backspace();
  else if (b == 0x0d)
    itsScreen.carriageReturn();
  // other bytes inside CSI are ignored
}

void VtParser::stringByte(unsigned char b)
{
  if (itsState == State::String)
  {
    if (b == 0x07)
      itsState = State::Ground;
    else if (b == 0x1b)
      itsState = State::StringEsc;
    return;
  }
  if (b == '\\')
    itsState = State::Ground;
  else if (b != 0x1b)
    itsState = State::String;
}

void VtParser::apcByte(unsigned char b)
{
  if (itsState == State::Apc)
  {
    if (b == 0x1b)
      itsState = State::ApcEsc;
    else if (itsApcBody.size() < kMaxApcBytes)
      itsApcBody += static_cast<char>(b);
    return;
  }
  if (b == '\\')
  {
    if (itsApc)
      itsReplies += itsApc(itsApcBody);
    itsApcBody.clear();
    itsState = State::Ground;
    return;
  }
  itsApcBody += '\x1b';
  itsApcBody += static_cast<char>(b);
  itsState = State::Apc;
}

void VtParser::ground(unsigned char b)
{
  if (itsUtf8Remaining > 0)
  {
    if ((b & 0xC0) == 0x80)
    {
      itsCodepoint = (itsCodepoint << 6) | (b & 0x3F);
      if (--itsUtf8Remaining == 0)
        putCodepoint(itsCodepoint);
      return;
    }
    // Truncated sequence: emit a replacement and reprocess this byte
    itsUtf8Remaining = 0;
    putCodepoint(U'�');
  }

  if (b < 0x20)
  {
    switch (b)
    {
      case 0x08:
        itsScreen.backspace();
        break;
      case 0x09:
        itsScreen.tab();
        break;
      case 0x0a:
      case 0x0b:
      case 0x0c:
        itsScreen.lineFeed();
        break;
      case 0x0d:
        itsScreen.carriageReturn();
        break;
      case 0x1b:
        itsState = State::Escape;
        break;
      default:
        break;  // BEL, SO, SI, NUL...: ignored
    }
    return;
  }
  if (b == 0x7f)
    return;
  if (b < 0x80)
  {
    putCodepoint(b);
    return;
  }
  if ((b & 0xE0) == 0xC0)
  {
    itsCodepoint = b & 0x1F;
    itsUtf8Remaining = 1;
  }
  else if ((b & 0xF0) == 0xE0)
  {
    itsCodepoint = b & 0x0F;
    itsUtf8Remaining = 2;
  }
  else if ((b & 0xF8) == 0xF0)
  {
    itsCodepoint = b & 0x07;
    itsUtf8Remaining = 3;
  }
  else
    putCodepoint(U'�');
}

void VtParser::putCodepoint(char32_t cp)
{
  itsScreen.putChar(cp);
}

void VtParser::escape(unsigned char b)
{
  itsState = State::Ground;
  switch (b)
  {
    case '[':
      itsCsiPrefix = 0;
      itsCsiParams.clear();
      itsCsiIntermediates.clear();
      itsState = State::Csi;
      return;
    case ']':
    case 'P':
    case '^':
    case 'X':
      itsState = State::String;
      return;
    case '_':
      itsApcBody.clear();
      itsState = State::Apc;
      return;
    case '(':
    case ')':
    case '*':
    case '+':
      itsCharsetTarget = static_cast<char>(b);
      itsState = State::EscCharset;
      return;
    case '#':
      itsState = State::EscHash;
      return;
    case '7':
      itsScreen.saveCursor();
      return;
    case '8':
      itsScreen.restoreCursor();
      return;
    case 'M':
      itsScreen.reverseIndex();
      return;
    case 'D':
      itsScreen.lineFeed();
      return;
    case 'E':
      itsScreen.carriageReturn();
      itsScreen.lineFeed();
      return;
    case '=':
      itsModes.appKeypad = true;
      return;
    case '>':
      itsModes.appKeypad = false;
      return;
    case 'c':
      itsScreen.useAltScreen(false);
      itsScreen.attrs() = Attrs{};
      itsScreen.setDecGraphics(false);
      itsScreen.setAutowrap(true);
      itsScreen.setScrollRegion(0, itsScreen.rows() - 1);
      itsScreen.eraseInDisplay(2);
      itsModes = Modes{};
      return;
    case '\\':
      return;  // stray string terminator
    case 0x1b:
      itsState = State::Escape;
      return;
    default:
      unknown(fmt::format("ESC {}", static_cast<char>(b)));
      return;
  }
}

void VtParser::setPrivateMode(int mode, bool on)
{
  switch (mode)
  {
    case 1:
      itsModes.appCursor = on;
      break;
    case 7:
      itsScreen.setAutowrap(on);
      break;
    case 12:  // cursor blink
      break;
    case 25:
      itsModes.cursorVisible = on;
      break;
    case 47:
    case 1047:
      itsScreen.useAltScreen(on);
      break;
    case 1048:
      if (on)
        itsScreen.saveCursor();
      else
        itsScreen.restoreCursor();
      break;
    case 1049:
      itsScreen.useAltScreen(on);
      break;
    case 1000:
    case 1002:
    case 1003:
      if (on)
        itsModes.mouseTracking = mode;
      else if (itsModes.mouseTracking == mode || mode == 1000)
        itsModes.mouseTracking = 0;
      break;
    case 1006:
      itsModes.sgrMouse = on;
      break;
    case 1004:  // focus events
    case 1005:  // UTF-8 mouse encoding
    case 1015:  // urxvt mouse encoding
      break;
    case 2004:
      itsModes.bracketedPaste = on;
      break;
    case 2026:
      itsModes.syncOutput = on;
      break;
    default:
      unknown(fmt::format("CSI ?{}{}", mode, on ? 'h' : 'l'));
      break;
  }
}

void VtParser::csiDispatch(char final)
{
  const auto p = parseParams(itsCsiParams);
  auto& s = itsScreen;
  const auto sample = [&]()
  {
    return fmt::format("CSI {}{}{}{}",
                       itsCsiPrefix == 0 ? std::string() : std::string(1, itsCsiPrefix),
                       itsCsiParams,
                       itsCsiIntermediates,
                       final);
  };

  if (!itsCsiIntermediates.empty() || itsCsiPrefix != 0)
  {
    csiSpecial(final, p, sample);
    return;
  }
  if (csiCursor(final, p))
    return;

  const int row = s.cursorRow();
  const int col = s.cursorCol();
  switch (final)
  {
    case 'J':
      s.eraseInDisplay(param(p, 0, 0));
      break;
    case 'K':
      s.eraseInLine(param(p, 0, 0));
      break;
    case 'X':
      s.eraseChars(count(p, 0));
      break;
    case '@':
      s.insertChars(count(p, 0));
      break;
    case 'P':
      s.deleteChars(count(p, 0));
      break;
    case 'L':
      s.insertLines(count(p, 0));
      break;
    case 'M':
      s.deleteLines(count(p, 0));
      break;
    case 'S':
      s.scrollUp(count(p, 0));
      break;
    case 'T':
      s.scrollDown(count(p, 0));
      break;
    case 'b':
      s.repeatLast(count(p, 0));
      break;
    case 'r':
      s.setScrollRegion(count(p, 0) - 1, param(p, 1, s.rows()) - 1);
      break;
    case 's':
      s.saveCursor();
      break;
    case 'u':
      s.restoreCursor();
      break;
    case 'm':
      sgr(p);
      break;
    case 'h':
    case 'l':
      // ANSI modes (IRM 4, LNM 20): not used by ncurses' xterm entry
      break;
    case 'n':
      if (param(p, 0, 0) == 6)
        itsReplies += fmt::format("\x1b[{};{}R", row + 1, col + 1);
      else if (param(p, 0, 0) == 5)
        itsReplies += "\x1b[0n";
      break;
    case 'c':
      if (param(p, 0, 0) == 0)
        itsReplies += "\x1b[?62;22c";
      break;
    case 't':
      switch (param(p, 0, 0))
      {
        case 14:
          itsReplies +=
              fmt::format("\x1b[4;{};{}t", s.rows() * s.cellPxH(), s.cols() * s.cellPxW());
          break;
        case 16:
          itsReplies += fmt::format("\x1b[6;{};{}t", s.cellPxH(), s.cellPxW());
          break;
        case 18:
          itsReplies += fmt::format("\x1b[8;{};{}t", s.rows(), s.cols());
          break;
        case 22:
        case 23:
          break;  // title stack
        default:
          unknown(sample());
          break;
      }
      break;
    default:
      unknown(sample());
      break;
  }
}

void VtParser::csiSpecial(char final,
                          const std::vector<int>& p,
                          const std::function<std::string()>& sample)
{
  auto& s = itsScreen;
  if (!itsCsiIntermediates.empty())
  {
    // DECSCUSR (cursor style, "SP q") and DECSTR (soft reset, "! p")
    if (itsCsiIntermediates == " " && final == 'q')
      return;
    if (itsCsiIntermediates == "!" && final == 'p')
    {
      s.attrs() = Attrs{};
      s.setAutowrap(true);
      s.setDecGraphics(false);
      s.setScrollRegion(0, s.rows() - 1);
      itsModes.appCursor = false;
      itsModes.appKeypad = false;
      itsModes.cursorVisible = true;
      return;
    }
    unknown(sample());
    return;
  }
  if (itsCsiPrefix == '?')
  {
    if (final == 'h' || final == 'l')
    {
      for (int m : p)
        if (m >= 0)
          setPrivateMode(m, final == 'h');
      return;
    }
    unknown(sample());
    return;
  }
  if (itsCsiPrefix == '>')
  {
    if (final == 'c')  // DA2
    {
      itsReplies += "\x1b[>0;0;0c";
      return;
    }
    if (final == 'm')  // xterm modifyOtherKeys etc.: ignored
      return;
    unknown(sample());
    return;
  }
  if (itsCsiPrefix != 0)
  {
    unknown(sample());
    return;
  }

  unknown(sample());
}

bool VtParser::csiCursor(char final, const std::vector<int>& p)
{
  auto& s = itsScreen;
  const int row = s.cursorRow();
  const int col = s.cursorCol();
  switch (final)
  {
    case 'A':
      s.moveTo(row - count(p, 0), col);
      break;
    case 'B':
    case 'e':
      s.moveTo(row + count(p, 0), col);
      break;
    case 'C':
    case 'a':
      s.moveTo(row, col + count(p, 0));
      break;
    case 'D':
      s.moveTo(row, col - count(p, 0));
      break;
    case 'E':
      s.moveTo(row + count(p, 0), 0);
      break;
    case 'F':
      s.moveTo(row - count(p, 0), 0);
      break;
    case 'G':
    case '`':
      s.moveTo(row, count(p, 0) - 1);
      break;
    case 'H':
    case 'f':
      s.moveTo(count(p, 0) - 1, count(p, 1) - 1);
      break;
    case 'd':
      s.moveTo(count(p, 0) - 1, col);
      break;
    default:
      return false;
  }
  return true;
}

// 38;5;n / 38;2;r;g;b (and 48 for the background). Advances i past the
// consumed parameters; false for an unsupported colour space.
bool VtParser::extendedColor(const std::vector<int>& p, std::size_t& i, Color& out)
{
  const int mode = param(p, i + 1, -1);
  if (mode == 5)
  {
    out = {Color::Indexed, static_cast<std::uint8_t>(std::clamp(param(p, i + 2, 0), 0, 255))};
    i += 2;
    return true;
  }
  if (mode == 2)
  {
    out = Color{};
    out.kind = Color::Rgb;
    out.r = static_cast<std::uint8_t>(std::clamp(param(p, i + 2, 0), 0, 255));
    out.g = static_cast<std::uint8_t>(std::clamp(param(p, i + 3, 0), 0, 255));
    out.b = static_cast<std::uint8_t>(std::clamp(param(p, i + 4, 0), 0, 255));
    i += 4;
    return true;
  }
  return false;
}

void VtParser::sgr(const std::vector<int>& p)
{
  Attrs& a = itsScreen.attrs();
  for (std::size_t i = 0; i < p.size(); ++i)
  {
    const int v = std::max(0, p[i]);
    if (v == 0)
      a = Attrs{};
    else if (v == 1)
      a.bold = true;
    else if (v == 2)
      a.dim = true;
    else if (v == 4)
      a.underline = true;
    else if (v == 7)
      a.reverse = true;
    else if (v == 22)
      a.bold = a.dim = false;
    else if (v == 24)
      a.underline = false;
    else if (v == 27)
      a.reverse = false;
    else if (v >= 30 && v <= 37)
      a.fg = {Color::Indexed, static_cast<std::uint8_t>(v - 30)};
    else if (v >= 40 && v <= 47)
      a.bg = {Color::Indexed, static_cast<std::uint8_t>(v - 40)};
    else if (v >= 90 && v <= 97)
      a.fg = {Color::Indexed, static_cast<std::uint8_t>(v - 90 + 8)};
    else if (v >= 100 && v <= 107)
      a.bg = {Color::Indexed, static_cast<std::uint8_t>(v - 100 + 8)};
    else if (v == 39)
      a.fg = Color{};
    else if (v == 49)
      a.bg = Color{};
    else if (v == 38 || v == 48)
    {
      if (!extendedColor(p, i, v == 38 ? a.fg : a.bg))
        break;
    }
    // 3 italic, 5 blink, 8 invisible, 9 strike etc.: ignored
  }
}
}  // namespace QdlessGui
