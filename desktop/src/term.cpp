// perch-term: terminal emulator speaking the commonly used part of xterm's language.
#include "perch.h"
#include <X11/Xatom.h>
#include <algorithm>
#include <cerrno>
#include <climits>
#include <cmath>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fcntl.h>
#include <pango/pangocairo.h>
#include <pty.h>
#include <pwd.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>
#include <unordered_map>
#include <wchar.h>

using namespace perch;

namespace {
enum Attr : unsigned short { Bold = 1, Dim = 2, Italic = 4, Under = 8, Inverse = 16, Strike = 32, Wide = 64, WideTail = 128, Hidden = 256 };
// Colour encoding: 0 default, 1..256 palette index + 1, bit 24 set for direct RGB
struct Cell { unsigned ch = ' ', fg = 0, bg = 0; unsigned short at = 0; };
using Line = vector<Cell>;

Color paletteColor(int i) {
  static const unsigned base[16] = {0x3A3A44, 0xFF6B66, 0x5FD07A, 0xF5C451, 0x5AA9FF, 0xC792F5, 0x4FD1CF, 0xD8D8E0,
                                    0x7C7C8A, 0xFF8F8A, 0x8BE69F, 0xFFD97A, 0x8CC4FF, 0xDDB5FF, 0x82E6E2, 0xFFFFFF};
  if (i < 16) return rgb(base[i]);
  if (i >= 232) { double v = (8 + (i - 232) * 10) / 255.0; return {v, v, v, 1}; }
  i -= 16;
  auto f = [](int n) { return n ? (55 + n * 40) / 255.0 : 0.0; };
  return {f(i / 36), f(i / 6 % 6), f(i % 6), 1};
}
const Color Back = rgb(0x15151B), Fore = rgb(0xEDEDF2), CursorInk = rgb(0xF2F2F7);
constexpr double Top = 40, Left = 12;  // the text starts below the title bar

class Term : public View {
 public:
  int fd = -1;
  pid_t child = 0;
  int cols = 0, rows = 0;
  vector<Line> screen, other;       // other holds the main screen while an application uses the alternate one
  std::deque<Line> history;
  int cx = 0, cy = 0, top = 0, bottom = 0;
  bool wrapNext = false, alt = false;
  Cell pen;
  struct Saved { int x = 0, y = 0; Cell pen; bool g0 = false; } saved, savedMain;
  bool autowrap = true, appCursor = false, appKeypad = false, showCursor = true, bracketed = false, insertMode = false, originMode = false, focusEvents = false;
  int mouseMode = 0;
  bool mouseSgr = false;
  bool g0 = false, g1 = false, shiftOut = false;  // true: DEC line drawing
  int cursorShape = 2;
  unsigned lastChar = ' ';
  double scrollBack = 0;  // lines above the bottom
  double goBack = -1;     // where the wheel sent it
  double wheelRest = 0;
  // parser
  enum { Ground, Esc, Csi, Osc, OscEsc, Str, StrEsc, Charset } state = Ground;
  char charset = 0;
  string seq, utf;
  int need = 0;
  string outgoing;
  // selection, in absolute lines (history + screen)
  struct Pos { long line; int col; } selA{0, 0}, selB{0, 0};
  bool selecting = false, hasSel = false;
  vector<bool> tabs;
  // font
  double fontSize = 13, cellW = 8, cellH = 17, ascent = 13;
  cairo_scaled_font_t* fonts[4]{};
  std::unordered_map<unsigned, unsigned long> glyphs[4];
  bool blinkOn = true;

  string heading = "Terminal";
  void name_(const string& t) { heading = t; setTitle(t); }
  vector<AppMenu> menus() override {
    return {{"Shell", {{"New Window", [] { launch({"perch-term"}); }, true, false, "Shift Ctrl N"}, {"", nullptr}, {"Close", [this] { closeRequest(); }, true, false, "Super Q"}}},
            {"Edit", {{"Copy", [this] { copySel(false); }, hasSel, false, "Shift Ctrl C"}, {"Paste", [this] { App::get().requestPaste(this); }, true, false, "Shift Ctrl V"}}},
            {"View", {{"Larger Text", [this] { zoom(1); }, true, false, "Ctrl +"}, {"Smaller Text", [this] { zoom(-1); }, true, false, "Ctrl -"}, {"Normal Size", [this] { zoom(0); }, true, false, "Ctrl 0"}}}};
  }

  Term() : View("Terminal", 760, 500) { loadFont(); resized(); }

  void loadFont() {
    App& a = App::get();
    cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_A8, 1, 1);
    cairo_t* cr = cairo_create(s);
    cairo_scale(cr, a.scale, a.scale);
    for (int i = 0; i < 4; i++) {
      if (fonts[i]) cairo_scaled_font_destroy(fonts[i]);
      glyphs[i].clear();
      PangoFontDescription* d = pango_font_description_from_string("JetBrains Mono, DejaVu Sans Mono, monospace");
      pango_font_description_set_absolute_size(d, fontSize * PANGO_SCALE);
      if (i & 1) pango_font_description_set_weight(d, PANGO_WEIGHT_BOLD);
      if (i & 2) pango_font_description_set_style(d, PANGO_STYLE_ITALIC);
      PangoContext* ctx = pango_cairo_create_context(cr);
      PangoFont* f = pango_context_load_font(ctx, d);
      fonts[i] = cairo_scaled_font_reference(pango_cairo_font_get_scaled_font(PANGO_CAIRO_FONT(f)));
      g_object_unref(f);
      g_object_unref(ctx);
      pango_font_description_free(d);
    }
    cairo_font_extents_t fe;
    cairo_scaled_font_extents(fonts[0], &fe);
    cairo_text_extents_t te;
    cairo_scaled_font_text_extents(fonts[0], "M", &te);
    cellW = std::round(te.x_advance * a.scale) / a.scale;  // whole pixels, so columns stay crisp
    cellH = std::ceil((fe.ascent + fe.descent) * a.scale) / a.scale;
    ascent = std::round(fe.ascent * a.scale) / a.scale;
    cairo_destroy(cr);
    cairo_surface_destroy(s);
  }

  // ---- size

  Line blank() const { return Line(cols, Cell{' ', 0, pen.bg, 0}); }
  void resized() override {
    int nc = std::max(2, int((w - 2 * Left) / cellW)), nr = std::max(1, int((h - Top - 8) / cellH));
    if (nc == cols && nr == rows) return;
    auto fit = [&](vector<Line>& s, bool keep, int& y) {
      while (int(s.size()) > nr) {
        if (y < int(s.size()) - 1) s.pop_back();  // empty space below the cursor goes first
        else { if (keep) history.push_back(s.front()); s.erase(s.begin()); y = std::max(0, y - 1); }
      }
      while (int(s.size()) < nr) {
        if (keep && !history.empty()) { s.insert(s.begin(), history.back()); history.pop_back(); y++; }
        else s.push_back(Line(nc));
      }
      for (auto& l : s) l.resize(nc);
    };
    if (alt) { fit(screen, false, cy); fit(other, true, savedMain.y); }
    else fit(screen, true, cy);
    cols = nc; rows = nr;
    top = 0; bottom = rows - 1;
    cx = std::min(cx, cols - 1); cy = std::clamp(cy, 0, rows - 1);
    wrapNext = false;
    hasSel = false;
    tabs.assign(cols, false);
    for (int i = 0; i < cols; i += 8) tabs[i] = true;
    scrollBack = std::min(scrollBack, double(history.size()));
    tellSize();
    dirty = true;
  }
  void tellSize() {
    if (fd < 0) return;
    winsize z{(unsigned short)rows, (unsigned short)cols, (unsigned short)pw, (unsigned short)ph};
    ioctl(fd, TIOCSWINSZ, &z);
  }

  // ---- child process

  bool start(vector<string> cmd) {
    winsize z{(unsigned short)rows, (unsigned short)cols, 0, 0};
    child = forkpty(&fd, nullptr, nullptr, &z);
    if (child < 0) return false;
    if (!child) {
      setenv("TERM", "xterm-256color", 1);
      setenv("COLORTERM", "truecolor", 1);
      signal(SIGPIPE, SIG_DFL);
      if (cmd.empty()) {
        const char* sh = getenv("SHELL");
        if (!sh || !*sh) { passwd* p = getpwuid(getuid()); sh = p && *p->pw_shell ? p->pw_shell : "/bin/sh"; }
        execl(sh, sh, nullptr);
      } else {
        vector<char*> v;
        for (auto& s : cmd) v.push_back(s.data());
        v.push_back(nullptr);
        execvp(v[0], v.data());
        fprintf(stderr, "Cannot run %s: %s\r\n", v[0], strerror(errno));
        sleep(3);
      }
      _exit(127);
    }
    fcntl(fd, F_SETFL, O_NONBLOCK);
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    App::get().watch(fd, [this] { readChild(); });
    return true;
  }
  void readChild() {
    char b[65536];
    size_t total = 0;
    while (total < 1 << 19) {
      ssize_t n = ::read(fd, b, sizeof b);
      if (n > 0) { feed(b, n); total += n; continue; }
      if (n < 0 && errno == EINTR) continue;
      if (n < 0 && errno == EAGAIN) break;
      App::get().unwatch(fd);
      App::get().quit();
      return;
    }
    dirty = true;
  }
  void send(const string& s) {
    outgoing += s;
    flush();
  }
  void flush() {
    while (!outgoing.empty()) {
      ssize_t n = ::write(fd, outgoing.data(), outgoing.size());
      if (n > 0) outgoing.erase(0, n);
      else if (n < 0 && errno == EINTR) continue;
      else { if (errno == EAGAIN) App::get().timer(10, [this] { flush(); }); else outgoing.clear(); return; }
    }
  }

  // ---- screen operations

  void scrollUp(int n, int from) {
    n = std::min(n, bottom - from + 1);
    for (int i = 0; i < n; i++) {
      if (from == 0 && !alt) {
        history.push_back(std::move(screen[0]));
        if (history.size() > 10000) { history.pop_front(); selA.line--; selB.line--; }
        else if (scrollBack > 0) scrollBack++;
      }
      screen.erase(screen.begin() + from);
      screen.insert(screen.begin() + bottom, blank());
    }
  }
  void scrollDown(int n, int from) {
    n = std::min(n, bottom - from + 1);
    for (int i = 0; i < n; i++) { screen.erase(screen.begin() + bottom); screen.insert(screen.begin() + from, blank()); }
  }
  void lineFeed() {
    if (cy == bottom) scrollUp(1, top);
    else if (cy < rows - 1) cy++;
    wrapNext = false;
  }
  void moveTo(int x, int y) {
    int lo = originMode ? top : 0, hi = originMode ? bottom : rows - 1;
    cx = std::clamp(x, 0, cols - 1);
    cy = std::clamp(y, lo, hi);
    wrapNext = false;
  }
  void erase(int y, int x1, int x2) { for (int x = std::max(0, x1); x < std::min(cols, x2); x++) screen[y][x] = Cell{' ', 0, pen.bg, 0}; }
  void setAlt(bool on, bool clear) {
    if (on == alt) return;
    if (on) { savedMain = {cx, cy, pen, g0}; other = screen; alt = true; if (clear) for (auto& l : screen) l = blank(); }
    else { screen = other; other.clear(); alt = false; cx = std::min(savedMain.x, cols - 1); cy = std::min(savedMain.y, rows - 1); pen = savedMain.pen; g0 = savedMain.g0; }
    scrollBack = 0; goBack = -1;
    hasSel = false;
    wrapNext = false;
    top = 0; bottom = rows - 1;
  }
  void put(unsigned c) {
    if ((shiftOut ? g1 : g0) && c >= 0x5F && c <= 0x7E) {
      static const unsigned dec[] = {' ', 0x25C6, 0x2592, 0x2409, 0x240C, 0x240D, 0x240A, 0xB0, 0xB1, 0x2424, 0x240B, 0x2518, 0x2510, 0x250C, 0x2514, 0x253C,
                                     0x23BA, 0x23BB, 0x2500, 0x23BC, 0x23BD, 0x251C, 0x2524, 0x2534, 0x252C, 0x2502, 0x2264, 0x2265, 0x3C0, 0x2260, 0xA3, 0xB7};
      c = dec[c - 0x5F];
    }
    int width = c < 0x300 ? 1 : wcwidth(wchar_t(c));
    if (width < 0) width = 1;
    if (!width) return;  // combining marks are not drawn
    if (wrapNext && autowrap) { cx = 0; lineFeed(); }
    if (width == 2 && cx == cols - 1) { if (!autowrap) return; erase(cy, cx, cols); cx = 0; lineFeed(); }
    auto& l = screen[cy];
    if (insertMode) { l.insert(l.begin() + cx, width, Cell{}); l.resize(cols); }
    if (l[cx].at & WideTail && cx) l[cx - 1] = Cell{};
    int end = cx + width;
    if (end < cols && l[end].at & WideTail) l[end] = Cell{};
    l[cx] = pen;
    l[cx].ch = c;
    if (width == 2) { l[cx].at |= Wide; l[cx + 1] = pen; l[cx + 1].ch = ' '; l[cx + 1].at |= WideTail; }
    lastChar = c;
    if (end >= cols) { cx = cols - 1; wrapNext = true; } else { cx = end; wrapNext = false; }
  }

  // ---- parser

  void feed(const char* p, size_t n) {
    for (size_t i = 0; i < n; i++) byte((unsigned char)p[i]);
  }
  void byte(unsigned char b) {
    switch (state) {
      case Osc: case Str:
        if (b == 0x1B) state = state == Osc ? OscEsc : StrEsc;
        else if (b == 7) { if (state == Osc) osc(); state = Ground; }
        else if (seq.size() < 1 << 16) seq += char(b);
        return;
      case OscEsc: if (b == '\\') osc(); state = Ground; if (b != '\\') { state = Esc; byte(b); } return;
      case StrEsc: state = Ground; if (b != '\\') { state = Esc; byte(b); } return;
      default: break;
    }
    if (b < 32) { need = 0; control(b); return; }
    switch (state) {
      case Ground:
        if (need) {
          if ((b & 0xC0) == 0x80) {
            utf += char(b);
            if (!--need) { size_t i = 0; put(decodeUtf8(utf, i)); }
            return;
          }
          need = 0;
          put(0xFFFD);
        }
        if (b < 0x7F) put(b);
        else if (b >= 0xC2 && b < 0xF5) { utf.assign(1, char(b)); need = b >= 0xF0 ? 3 : b >= 0xE0 ? 2 : 1; }
        else if (b != 0x7F) put(0xFFFD);
        return;
      case Esc: escape(b); return;
      case Charset: if (charset == '(') g0 = b == '0'; else if (charset == ')') g1 = b == '0'; state = Ground; return;
      case Csi: if (b >= 0x40 && b <= 0x7E) { state = Ground; csi(char(b)); } else if (seq.size() < 256) seq += char(b); return;
      default: return;
    }
  }
  void control(unsigned char b) {
    switch (b) {
      case 0x1B: state = Esc; seq.clear(); break;
      case '\n': case 11: case 12: lineFeed(); break;
      case '\r': cx = 0; wrapNext = false; break;
      case '\b': if (cx) cx--; wrapNext = false; break;
      case '\t': wrapNext = false; do cx++; while (cx < cols && !tabs[cx]); cx = std::min(cx, cols - 1); break;
      case 14: shiftOut = true; break;
      case 15: shiftOut = false; break;
      case 24: case 26: state = Ground; break;
    }
  }
  void escape(unsigned char b) {
    state = Ground;
    switch (b) {
      case '[': state = Csi; seq.clear(); break;
      case ']': state = Osc; seq.clear(); break;
      case 'P': case '_': case '^': case 'X': state = Str; seq.clear(); break;
      case '(': case ')': case '*': case '+': case '#': case '%': case ' ': state = Charset; charset = char(b); break;
      case '7': saved = {cx, cy, pen, g0}; break;
      case '8': cx = std::min(saved.x, cols - 1); cy = std::min(saved.y, rows - 1); pen = saved.pen; g0 = saved.g0; wrapNext = false; break;
      case 'D': lineFeed(); break;
      case 'E': cx = 0; lineFeed(); break;
      case 'M': if (cy == top) scrollDown(1, top); else if (cy) cy--; wrapNext = false; break;
      case 'H': tabs[cx] = true; break;
      case '=': appKeypad = true; break;
      case '>': appKeypad = false; break;
      case 'c': reset(); break;
    }
  }
  void reset() {
    setAlt(false, false);
    pen = {};
    for (auto& l : screen) l = blank();
    cx = cy = top = 0; bottom = rows - 1;
    autowrap = showCursor = true;
    appCursor = appKeypad = bracketed = insertMode = originMode = mouseSgr = g0 = g1 = shiftOut = wrapNext = focusEvents = false;
    mouseMode = 0; cursorShape = 2;
  }
  void osc() {
    size_t s = seq.find(';');
    if (s == string::npos) return;
    int code = atoi(seq.c_str());
    string v = seq.substr(s + 1);
    if (code == 0 || code == 2) name_(v.empty() ? "Terminal" : v);
    else if ((code == 10 || code == 11) && v == "?") {
      Color c = code == 10 ? Fore : Back;
      char b[64];
      snprintf(b, sizeof b, "\033]%d;rgb:%02x%02x/%02x%02x/%02x%02x\033\\", code, int(c.r * 255), int(c.r * 255), int(c.g * 255), int(c.g * 255), int(c.b * 255), int(c.b * 255));
      send(b);
    }
  }
  void sgr(const vector<int>& p) {
    for (size_t i = 0; i < p.size(); i++) {
      int n = p[i];
      if (n == 0) { pen = {}; }
      else if (n == 1) pen.at |= Bold;
      else if (n == 2) pen.at |= Dim;
      else if (n == 3) pen.at |= Italic;
      else if (n == 4) pen.at |= Under;
      else if (n == 7) pen.at |= Inverse;
      else if (n == 8) pen.at |= Hidden;
      else if (n == 9) pen.at |= Strike;
      else if (n == 21 || n == 22) pen.at &= ~(Bold | Dim);
      else if (n == 23) pen.at &= ~Italic;
      else if (n == 24) pen.at &= ~Under;
      else if (n == 27) pen.at &= ~Inverse;
      else if (n == 28) pen.at &= ~Hidden;
      else if (n == 29) pen.at &= ~Strike;
      else if (n >= 30 && n < 38) pen.fg = n - 30 + 1;
      else if (n >= 40 && n < 48) pen.bg = n - 40 + 1;
      else if (n >= 90 && n < 98) pen.fg = n - 90 + 9;
      else if (n >= 100 && n < 108) pen.bg = n - 100 + 9;
      else if (n == 39) pen.fg = 0;
      else if (n == 49) pen.bg = 0;
      else if (n == 38 || n == 48) {
        unsigned& t = n == 38 ? pen.fg : pen.bg;
        if (i + 2 < p.size() && p[i + 1] == 5) { t = unsigned(std::clamp(p[i + 2], 0, 255)) + 1; i += 2; }
        else if (i + 4 < p.size() && p[i + 1] == 2) { t = 1u << 24 | (p[i + 2] & 255) << 16 | (p[i + 3] & 255) << 8 | (p[i + 4] & 255); i += 4; }
        else break;
      }
    }
  }
  void csi(char f) {
    char lead = !seq.empty() && strchr("?>=<", seq[0]) ? seq[0] : 0;
    char mid = !seq.empty() && seq.back() >= 0x20 && seq.back() <= 0x2F ? seq.back() : 0;
    vector<int> p;
    int cur = 0;
    bool any = false;
    for (size_t i = lead ? 1 : 0; i < seq.size(); i++) {
      if (isdigit((unsigned char)seq[i])) { cur = std::min(cur * 10 + seq[i] - '0', 100000); any = true; }
      else if (seq[i] == ';' || seq[i] == ':') { p.push_back(cur); cur = 0; any = true; }
    }
    if (any) p.push_back(cur);
    auto arg = [&](size_t i, int d) { return i < p.size() && p[i] ? p[i] : d; };
    int n = arg(0, 1);
    if (lead == '?') { if (f == 'h' || f == 'l') for (int m : p) mode(m, f == 'h'); return; }
    if (lead == '>') { if (f == 'c') send("\033[>0;10;0c"); return; }
    if (lead) return;
    if (mid) { if (mid == ' ' && f == 'q') cursorShape = p.empty() ? 2 : p[0]; else if (mid == '!' && f == 'p') { pen = {}; showCursor = autowrap = true; originMode = insertMode = appCursor = false; top = 0; bottom = rows - 1; } return; }
    switch (f) {
      case 'A': cy = std::max(cy >= top ? top : 0, cy - n); wrapNext = false; break;
      case 'B': case 'e': cy = std::min(cy <= bottom ? bottom : rows - 1, cy + n); wrapNext = false; break;
      case 'C': case 'a': cx = std::min(cols - 1, cx + n); wrapNext = false; break;
      case 'D': cx = std::max(0, cx - n); wrapNext = false; break;
      case 'E': cx = 0; cy = std::min(bottom, cy + n); wrapNext = false; break;
      case 'F': cx = 0; cy = std::max(top, cy - n); wrapNext = false; break;
      case 'G': case '`': cx = std::clamp(n - 1, 0, cols - 1); wrapNext = false; break;
      case 'd': moveTo(cx, n - 1 + (originMode ? top : 0)); break;
      case 'H': case 'f': moveTo(arg(1, 1) - 1, n - 1 + (originMode ? top : 0)); break;
      case 'J': {
        int k = arg(0, 0);
        if (k == 0) { erase(cy, cx, cols); for (int y = cy + 1; y < rows; y++) erase(y, 0, cols); }
        else if (k == 1) { erase(cy, 0, cx + 1); for (int y = 0; y < cy; y++) erase(y, 0, cols); }
        else if (k == 2) for (int y = 0; y < rows; y++) erase(y, 0, cols);
        else if (k == 3) { history.clear(); scrollBack = 0; hasSel = false; }
        break;
      }
      case 'K': { int k = arg(0, 0); erase(cy, k == 0 ? cx : 0, k == 1 ? cx + 1 : cols); break; }
      case 'L': if (cy >= top && cy <= bottom) scrollDown(n, cy); break;
      case 'M': if (cy >= top && cy <= bottom) deleteLines(n); break;
      case 'S': scrollUp(n, top); break;
      case 'T': scrollDown(n, top); break;
      case '@': { auto& l = screen[cy]; n = std::min(n, cols - cx); l.insert(l.begin() + cx, n, Cell{' ', 0, pen.bg, 0}); l.resize(cols); break; }
      case 'P': { auto& l = screen[cy]; n = std::min(n, cols - cx); l.erase(l.begin() + cx, l.begin() + cx + n); l.resize(cols, Cell{' ', 0, pen.bg, 0}); break; }
      case 'X': erase(cy, cx, cx + n); break;
      case 'b': for (int i = 0; i < std::min(n, cols * rows); i++) put(lastChar); break;
      case 'I': while (n-- > 0) control('\t'); break;
      case 'Z': while (n-- > 0) { do cx--; while (cx > 0 && !tabs[cx]); cx = std::max(cx, 0); } break;
      case 'g': if (arg(0, 0) == 0) tabs[cx] = false; else if (n == 3) std::fill(tabs.begin(), tabs.end(), false); break;
      case 'm': if (p.empty()) p.push_back(0); sgr(p); break;
      case 'r': {
        int t = n - 1, b = arg(1, rows) - 1;
        b = std::min(b, rows - 1);
        if (t < b) { top = t; bottom = b; moveTo(0, originMode ? top : 0); }
        break;
      }
      case 's': saved = {cx, cy, pen, g0}; break;
      case 'u': cx = std::min(saved.x, cols - 1); cy = std::min(saved.y, rows - 1); wrapNext = false; break;
      case 'h': case 'l': for (int m : p) if (m == 4) insertMode = f == 'h'; break;
      case 'c': send("\033[?62;22c"); break;
      case 'n': if (n == 6) send("\033[" + std::to_string(cy + 1 - (originMode ? top : 0)) + ";" + std::to_string(cx + 1) + "R"); else if (n == 5) send("\033[0n"); break;
      case 't': if (n == 18) send("\033[8;" + std::to_string(rows) + ";" + std::to_string(cols) + "t"); break;
    }
  }
  void deleteLines(int n) {  // like scrolling, but never into the history
    n = std::min(n, bottom - cy + 1);
    for (int i = 0; i < n; i++) { screen.erase(screen.begin() + cy); screen.insert(screen.begin() + bottom, blank()); }
  }
  void mode(int m, bool on) {
    switch (m) {
      case 1: appCursor = on; break;
      case 6: originMode = on; moveTo(0, on ? top : 0); break;
      case 7: autowrap = on; break;
      case 25: showCursor = on; break;
      case 47: case 1047: setAlt(on, true); break;
      case 1048: if (on) saved = {cx, cy, pen, g0}; else { cx = std::min(saved.x, cols - 1); cy = std::min(saved.y, rows - 1); } break;
      case 1049: setAlt(on, true); break;
      case 1000: case 1002: case 1003: mouseMode = on ? m : 0; break;
      case 1004: focusEvents = on; break;
      case 1006: mouseSgr = on; break;
      case 2004: bracketed = on; break;
    }
  }

  // ---- input

  bool key(const Key& k) override {
    if (k.ctrl && k.shift) {
      switch (k.sym) {
        case XK_C: case XK_c: copySel(false); return true;
        case XK_V: case XK_v: App::get().requestPaste(this); return true;
        case XK_N: case XK_n: launch({"perch-term"}); return true;
      }
    }
    if (k.ctrl && (k.sym == XK_plus || k.sym == XK_equal || k.sym == XK_KP_Add)) { zoom(1); return true; }
    if (k.ctrl && (k.sym == XK_minus || k.sym == XK_KP_Subtract)) { zoom(-1); return true; }
    if (k.ctrl && k.sym == XK_0) { zoom(0); return true; }
    if (k.shift && k.sym == XK_Insert) { App::get().requestPaste(this, true); return true; }
    if (k.shift && !alt && (k.sym == XK_Page_Up || k.sym == XK_Page_Down)) {
      scrollBack = std::clamp(scrollBack + (k.sym == XK_Page_Up ? rows - 1 : 1 - rows), 0.0, double(history.size()));
      return true;
    }
    int mod = 1 + (k.shift ? 1 : 0) + (k.alt ? 2 : 0) + (k.ctrl ? 4 : 0);
    string out;
    auto letter = [&](char c) { out = mod > 1 ? "\033[1;" + std::to_string(mod) + c : string(appCursor ? "\033O" : "\033[") + c; };
    auto tilde = [&](int n) { out = "\033[" + std::to_string(n) + (mod > 1 ? ";" + std::to_string(mod) : "") + "~"; };
    auto fkey = [&](char c) { out = mod > 1 ? "\033[1;" + std::to_string(mod) + c : string("\033O") + c; };
    switch (k.sym) {
      case XK_Up: case XK_KP_Up: letter('A'); break;
      case XK_Down: case XK_KP_Down: letter('B'); break;
      case XK_Right: case XK_KP_Right: letter('C'); break;
      case XK_Left: case XK_KP_Left: letter('D'); break;
      case XK_Home: case XK_KP_Home: letter('H'); break;
      case XK_End: case XK_KP_End: letter('F'); break;
      case XK_Insert: case XK_KP_Insert: tilde(2); break;
      case XK_Delete: case XK_KP_Delete: tilde(3); break;
      case XK_Page_Up: case XK_KP_Page_Up: tilde(5); break;
      case XK_Page_Down: case XK_KP_Page_Down: tilde(6); break;
      case XK_F1: fkey('P'); break; case XK_F2: fkey('Q'); break; case XK_F3: fkey('R'); break; case XK_F4: fkey('S'); break;
      case XK_F5: tilde(15); break; case XK_F6: tilde(17); break; case XK_F7: tilde(18); break; case XK_F8: tilde(19); break;
      case XK_F9: tilde(20); break; case XK_F10: tilde(21); break; case XK_F11: tilde(23); break; case XK_F12: tilde(24); break;
      case XK_BackSpace: out = string(k.alt ? "\033" : "") + (k.ctrl ? "\b" : "\x7f"); break;
      case XK_ISO_Left_Tab: out = "\033[Z"; break;
      case XK_Tab: out = k.shift ? "\033[Z" : "\t"; break;
      case XK_Return: case XK_KP_Enter: out = k.alt ? "\033\r" : "\r"; break;
      default: if (!k.text.empty() && !k.super) out = (k.alt ? "\033" : "") + k.text;
    }
    if (out.empty()) return true;
    scrollBack = 0; goBack = -1;
    hasSel = false;
    blinkOn = true;
    send(out);
    return true;
  }
  void zoom(int d) {
    fontSize = d ? std::clamp(fontSize + d, 7.0, 36.0) : 13;
    loadFont();
    cols = 1;  // force a relayout; resized() refits every line
    resized();
  }
  void pasted(const string& s) override {
    string o;
    for (size_t i = 0; i < s.size(); i++) {
      if (s[i] == '\r' && i + 1 < s.size() && s[i + 1] == '\n') continue;
      if (s[i] == '\033') continue;  // text must not be able to end the bracket early
      o += s[i] == '\n' ? '\r' : s[i];
    }
    send(bracketed ? "\033[200~" + o + "\033[201~" : o);
    scrollBack = 0; goBack = -1;
    dirty = true;
  }
  long firstLine() const { return long(history.size()) - long(scrollBack); }
  const Line& lineAt(long i) const { return i < long(history.size()) ? history[i] : screen[i - long(history.size())]; }
  Pos posAt(double x, double y) const {
    long l = firstLine() + long(std::floor((y - Top) / cellH));
    return {std::clamp(l, 0L, long(history.size()) + rows - 1), std::clamp(int(std::floor((x - Left) / cellW + 0.5)), 0, cols)};
  }
  void ordered(Pos& a, Pos& b) const { a = selA; b = selB; if (b.line < a.line || (b.line == a.line && b.col < a.col)) std::swap(a, b); }
  string selection() const {
    if (!hasSel) return "";
    Pos a, b;
    ordered(a, b);
    string out;
    for (long l = std::max(0L, a.line); l <= b.line && l < long(history.size()) + rows; l++) {
      const Line& ln = lineAt(l);
      int x1 = l == a.line ? a.col : 0, x2 = std::min(int(ln.size()), l == b.line ? b.col : cols);
      string s;
      for (int x = x1; x < x2; x++) if (!(ln[x].at & WideTail)) appendUtf8(s, ln[x].ch);
      if (l != b.line || b.col >= cols) while (!s.empty() && s.back() == ' ') s.pop_back();
      out += s;
      if (l != b.line) out += '\n';
    }
    return out;
  }
  void copySel(bool primary) { string s = selection(); if (!s.empty()) App::get().copy(s, primary); }
  bool report(const Mouse& m, int btn, bool down) {
    if (!mouseMode || m.shift) return false;
    int x = std::clamp(int((m.x - Left) / cellW), 0, cols - 1) + 1, y = std::clamp(int((m.y - Top) / cellH), 0, rows - 1) + 1;
    if (m.ctrl) btn += 16;
    if (mouseSgr) send("\033[<" + std::to_string(btn) + ";" + std::to_string(x) + ";" + std::to_string(y) + (down ? "M" : "m"));
    else if (x < 223 && y < 223) { string s = "\033[M"; s += char(32 + (down ? btn : 3)); s += char(32 + x); s += char(32 + y); send(s); }
    return true;
  }
  int held = -1;
  Pos lastCell{-1, -1};
  void mouse(const Mouse& m) override {
    if (m.type == Mouse::Wheel) {
      if (report(m, m.wheel < 0 ? 64 : 65, true)) return;
      if (alt) { for (int i = 0; i < 3; i++) send(string(appCursor ? "\033O" : "\033[") + (m.wheel < 0 ? "A" : "B")); return; }
      goBack = std::clamp((goBack < 0 ? scrollBack : goBack) - m.wheel * 3, 0.0, double(history.size()));
      return;
    }
    if (m.type == Mouse::Move) {
      if (selecting) {
        if (m.y < Top) scrollBack = std::min(scrollBack + 1, double(history.size()));
        if (m.y > h) scrollBack = std::max(scrollBack - 1, 0.0);
        selB = posAt(m.x, m.y);
        hasSel = selA.line != selB.line || selA.col != selB.col;
      } else if (held >= 0 && mouseMode >= 1002) {
        Pos p{long((m.y - Top) / cellH), int((m.x - Left) / cellW)};
        if (p.line != lastCell.line || p.col != lastCell.col) { lastCell = p; report(m, held + 32, true); }
      }
      return;
    }
    if (m.type == Mouse::Press) {
      if (m.button <= 3 && report(m, m.button - 1, true)) { held = m.button - 1; return; }
      if (m.button == 1) {
        selA = selB = posAt(m.x, m.y);
        hasSel = false;
        selecting = true;
        if (m.clicks >= 2) {
          const Line& l = lineAt(selA.line);
          if (m.clicks == 2) {
            auto word = [&](int x) { unsigned c = l[x].ch; return c > 127 || isalnum(int(c)) || (c && strchr("_-./~:@%+?=&#", int(c))); };
            int x = std::clamp(int((m.x - Left) / cellW), 0, int(l.size()) - 1), e = x;
            if (word(x)) { while (x > 0 && word(x - 1)) x--; while (e < int(l.size()) && word(e)) e++; } else e = x + 1;
            selA.col = x; selB.col = e;
          } else { selA.col = 0; selB.col = cols; }
          hasSel = true;
          selecting = false;
          copySel(true);
        }
      } else if (m.button == 2) App::get().requestPaste(this, true);
      else if (m.button == 3)
        App::get().menu(m.rootX, m.rootY, {
          {"Copy", [this] { copySel(false); }, hasSel}, {"Paste", [this] { App::get().requestPaste(this); }}, {"", nullptr},
          {"New window", [] { launch({"perch-term"}); }}, {"Larger text", [this] { zoom(1); }}, {"Smaller text", [this] { zoom(-1); }}});
      return;
    }
    if (held >= 0) { report(m, held, false); held = -1; return; }
    if (selecting) { selecting = false; copySel(true); }
  }

  // ---- drawing

  Color colour(unsigned v, bool fg, bool bold) const {
    if (!v) return fg ? Fore : Back;
    if (v >> 24) return rgb(v & 0xFFFFFF);
    int i = int(v) - 1;
    if (fg && bold && i < 8) i += 8;
    return paletteColor(i);
  }
  unsigned long glyph(int f, unsigned ch) {
    auto it = glyphs[f].find(ch);
    if (it != glyphs[f].end()) return it->second;
    string s;
    appendUtf8(s, ch);
    cairo_glyph_t* g = nullptr;
    int n = 0;
    unsigned long id = 0;
    if (cairo_scaled_font_text_to_glyphs(fonts[f], 0, 0, s.c_str(), int(s.size()), &g, &n, nullptr, nullptr, nullptr) == CAIRO_STATUS_SUCCESS && n) id = g[0].index;
    cairo_glyph_free(g);
    return glyphs[f][ch] = id;
  }
  // Lines and blocks are drawn as shapes, so frames join without gaps
  bool boxGlyph(Canvas& c, unsigned ch, double x, double y, Color ink) {
    if (ch >= 0x2580 && ch <= 0x259F) {
      auto r = [&](double a, double b, double w2, double h2) { c.fill({x + a * cellW, y + b * cellH, w2 * cellW, h2 * cellH}, ink); };
      if (ch == 0x2580) r(0, 0, 1, .5);
      else if (ch <= 0x2588) { double k = (ch - 0x2580) / 8.0; r(0, 1 - k, 1, k); }
      else if (ch <= 0x258F) r(0, 0, (0x2590 - ch) / 8.0, 1);
      else if (ch == 0x2590) r(.5, 0, .5, 1);
      else if (ch <= 0x2593) { ink.a = (ch - 0x2590) * .25; r(0, 0, 1, 1); }
      else if (ch == 0x2594) r(0, 0, 1, .125);
      else if (ch == 0x2595) r(.875, 0, .125, 1);
      else {
        static const int q[] = {4, 8, 1, 13, 9, 7, 11, 2, 6, 14};
        int m = q[ch - 0x2596];
        if (m & 1) r(0, 0, .5, .5);
        if (m & 2) r(.5, 0, .5, .5);
        if (m & 4) r(0, .5, .5, .5);
        if (m & 8) r(.5, .5, .5, .5);
      }
      return true;
    }
    if (ch < 0x2500 || ch > 0x257F) return false;
    int arms = 0;  // 1 left, 2 right, 4 up, 8 down
    if (ch <= 0x2501 || (ch >= 0x2504 && ch <= 0x2505) || (ch >= 0x2508 && ch <= 0x2509)) arms = 3;
    else if (ch <= 0x250B) arms = 12;
    else if (ch < 0x2550) { static const int g[] = {10, 9, 6, 5}; arms = ch < 0x251C ? g[(ch - 0x250C) / 4] : ch < 0x2524 ? 14 : ch < 0x252C ? 13 : ch < 0x2534 ? 11 : ch < 0x253C ? 7 : ch < 0x254C ? 15 : ch < 0x254E ? 3 : 12; }
    else if (ch == 0x2550) arms = 3;
    else if (ch == 0x2551) arms = 12;
    else if (ch <= 0x256C) { static const int g[] = {10, 9, 6, 5, 14, 13, 11, 7, 15}; arms = g[(ch - 0x2552) / 3]; }
    else if (ch <= 0x2570) { static const int g[] = {10, 9, 5, 6}; arms = g[ch - 0x256D]; }
    else if (ch <= 0x2573) return false;
    else { static const int g[] = {1, 4, 2, 8, 1, 4, 2, 8, 3, 12, 3, 12}; arms = g[ch - 0x2574]; }
    double s = App::get().scale, t = std::max(1.0, std::round(s)) / s;
    double mx2 = std::floor((x + cellW / 2) * s) / s, my2 = std::floor((y + cellH / 2) * s) / s;
    if (arms & 1) c.fill({x, my2, mx2 - x + t, t}, ink);
    if (arms & 2) c.fill({mx2, my2, x + cellW - mx2, t}, ink);
    if (arms & 4) c.fill({mx2, y, t, my2 - y + t}, ink);
    if (arms & 8) c.fill({mx2, my2, t, y + cellH - my2}, ink);
    return true;
  }
  void paint(Canvas& c) override {
    titlebar(c, {0, -8, w, BarH});
    if (goBack >= 0) {  // line by line, quicker the farther it is
      goBack = std::min(goBack, double(history.size()));
      double left = goBack - scrollBack, step = std::clamp(std::ceil(std::abs(left) * 0.3), 1.0, 40.0);
      scrollBack = std::abs(left) <= 1 ? goBack : scrollBack + (left > 0 ? step : -step);
      if (scrollBack == goBack) goBack = -1; else animate();
    }
    c.glass({0, 0, w, h}, 0, Glass::Body);
    lights(c, 18);
    c.text(heading, {LightsW + 10, 0, w - 2 * LightsW - 20, 36}, focused ? rgb(0xFFFFFF, 0.85) : rgb(0xFFFFFF, 0.45), {13, true, false, false, 0});
    Pos a{0, 0}, b{0, 0};
    if (hasSel) ordered(a, b);
    long first = firstLine();
    vector<cairo_glyph_t> run;
    for (int r = 0; r < rows; r++) {
      long ln = first + r;
      const Line& l = lineAt(ln);
      double y = Top + r * cellH;
      bool cursorRow = showCursor && !scrollBack && r == cy;
      auto look = [&](int x, Color& fg, Color& bg) {
        const Cell& k = l[x];
        fg = colour(k.fg, true, k.at & Bold);
        bg = colour(k.bg, false, false);
        if (k.at & Inverse) std::swap(fg, bg);
        if (k.at & Dim) fg = mix(fg, bg, 0.4);
        if (hasSel && ln >= a.line && ln <= b.line && (ln > a.line || x >= a.col) && (ln < b.line || x < b.col)) bg = rgb(0x2B5FB0);
        if (cursorRow && focused && cursorShape <= 2 && (x == cx || (x == cx + 1 && l[x].at & WideTail))) { bg = CursorInk; fg = Back; }
      };
      int n = std::min(cols, int(l.size()));
      Color fg, bg;
      for (int x = 0; x < n;) {
        look(x, fg, bg);
        int e = x + 1;
        for (Color f2, b2; e < n; e++) { look(e, f2, b2); if (memcmp(&b2, &bg, sizeof bg)) break; }
        if (memcmp(&bg, &Back, sizeof bg)) c.fill({Left + x * cellW, y, (e - x) * cellW, cellH}, bg);
        x = e;
      }
      for (int x = 0; x < n;) {
        look(x, fg, bg);
        unsigned short at = l[x].at & (Bold | Italic | Under | Strike | Hidden);
        int f = (at & Bold ? 1 : 0) | (at & Italic ? 2 : 0), start = x;
        run.clear();
        for (Color f2, b2; x < n; x++) {
          look(x, f2, b2);
          if ((l[x].at & (Bold | Italic | Under | Strike | Hidden)) != at || memcmp(&f2, &fg, sizeof fg)) break;
          unsigned ch = l[x].ch;
          if (ch == ' ' || at & Hidden || l[x].at & WideTail) continue;
          double px0 = Left + x * cellW;
          if (boxGlyph(c, ch, px0, y, fg)) continue;
          if (unsigned long g = glyph(f, ch)) run.push_back({g, px0, y + ascent});
          else {
            string s;
            appendUtf8(s, ch);
            c.text(s, {px0, y, cellW * (l[x].at & Wide ? 2 : 1) + 4, cellH}, fg, {fontSize, false, true});
          }
        }
        if (!run.empty()) {
          c.color(fg);
          cairo_set_scaled_font(c.cr, fonts[f]);
          cairo_show_glyphs(c.cr, run.data(), int(run.size()));
        }
        if (at & Under) c.fill({Left + start * cellW, y + ascent + 2, (x - start) * cellW, 1}, fg);
        if (at & Strike) c.fill({Left + start * cellW, y + ascent * 0.68, (x - start) * cellW, 1}, fg);
      }
      if (cursorRow) {
        Rect k{Left + cx * cellW, y, cellW, cellH};
        if (!focused) c.stroke(k, CursorInk);
        else if (cursorShape == 3 || cursorShape == 4) c.fill({k.x, k.y + k.h - 2, k.w, 2}, CursorInk);
        else if (cursorShape >= 5) c.fill({k.x, k.y, 2, k.h}, CursorInk);
      }
    }
    if (!history.empty() && !alt && (scrollBack > 0 || hovering({w - 14, Top, 14, h - Top}))) {
      double total = double(history.size()) + rows, vh = h - Top - 6, th = std::max(24.0, vh * rows / total);
      c.fill({w - 8, Top + (vh - th) * (1 - scrollBack / double(history.size())), 5, th}, rgb(0xFFFFFF, 0.35), 2);
    }
  }
  void closeRequest() override { if (child > 0) kill(child, SIGHUP); App::get().quit(); }
};
}  // namespace

int main(int argc, char** argv) {
  vector<string> cmd;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "-e")) { cmd.assign(argv + i + 1, argv + argc); break; }
    if (!strcmp(argv[i], "-d") && i + 1 < argc && chdir(argv[++i])) {}
  }
  App& app = App::get();
  if (!app.open("perch-term")) return 1;
  Term t;
  if (!cmd.empty()) t.name_(cmd[0]);
  if (!t.start(cmd)) { perror("perch-term: cannot open a terminal"); return 1; }
  t.show();
  return app.run();
}
