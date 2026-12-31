// perch-edit: plain text editor.
#include "print.h"
#include <cairo/cairo-pdf.h>
#include <pango/pangocairo.h>
#include <cerrno>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <cstring>

using namespace perch;

namespace {
App& app = App::get();

class Edit : public View {
 public:
  string doc, file, savedText;
  vector<size_t> starts{0};  // offset of each line
  size_t cur = 0, anchor = 0;
  double goalX = -1, sx = 0, sy = 0;
  bool dirtyDoc = false, follow = true, finding = false;
  struct Change { size_t at; string removed, inserted; size_t curBefore; bool joined; };
  vector<Change> undo, redo;
  size_t savedDepth = 0;
  bool savedReachable = true;
  int lastKind = 0;  // for joining typed characters into one undo step
  TextField find, replaceWith;
  string note;
  int noteTimer = 0;
  Dialog dialog;
  PrintSheet printer;
  Chooser chooser;
  double fontSize = 13.5, lineH = 20;
  Rect area;
  TextStyle st() const { return {fontSize, false, true}; }

  explicit Edit(const string& path) : View("Untitled", 800, 580) {
    find.placeholder = "Find";
    replaceWith.placeholder = "Replace with";
    find.onEnter = [this] { next(1); };
    find.onChange = [this] { if (!find.text.empty()) { cur = anchor = std::min(cur, anchor); next(1, true); } };
    replaceWith.onEnter = [this] { replaceOne(); };
    if (!path.empty()) load(path);
    title();
    show();
  }
  void say(const string& s) {
    note = s;
    if (noteTimer) app.cancel(noteTimer);
    noteTimer = app.timer(4000, [this] { noteTimer = 0; note = ""; redraw(); });
    redraw();
  }
  bool modified() const { return !(savedReachable && undo.size() == savedDepth); }
  void title() { setTitle((modified() ? "• " : "") + (file.empty() ? "Untitled" : file.substr(file.rfind('/') + 1))); }
  void index() {
    starts.assign(1, 0);
    for (size_t p = doc.find('\n'); p != string::npos; p = doc.find('\n', p + 1)) starts.push_back(p + 1);
  }
  int lineOf(size_t p) const { return int(std::upper_bound(starts.begin(), starts.end(), p) - starts.begin()) - 1; }
  size_t lineEnd(int l) const { return l + 1 < int(starts.size()) ? starts[l + 1] - 1 : doc.size(); }
  string lineText(int l) const { return doc.substr(starts[l], std::min<size_t>(lineEnd(l) - starts[l], 4000)); }

  bool load(const string& p) {
    struct stat s;
    if (!stat(p.c_str(), &s)) {
      if (S_ISDIR(s.st_mode)) { dialog.ask(this, "Cannot open", p + " is a folder.", {{"OK", nullptr, Primary}}); return false; }
      if (s.st_size > 64 << 20) { dialog.ask(this, "Cannot open", "This file is larger than 64 MB.", {{"OK", nullptr, Primary}}); return false; }
      FILE* f = fopen(p.c_str(), "rb");
      if (!f) { dialog.ask(this, "Cannot open", p + ": " + strerror(errno), {{"OK", nullptr, Primary}}); return false; }
      fclose(f);
      doc = readFile(p);
    } else doc.clear();
    char r[PATH_MAX];
    file = realpath(p.c_str(), r) ? r : p;
    cur = anchor = 0;
    sx = sy = 0;
    undo.clear(); redo.clear();
    savedDepth = 0; savedReachable = true; lastKind = 0;
    index();
    title();
    redraw();
    return true;
  }
  void save(std::function<void()> then = nullptr) {
    if (file.empty()) return saveAs(then);
    if (!writeFile(file, doc)) { dialog.ask(this, "Not saved", file + ": " + strerror(errno), {{"OK", nullptr}, {"Save elsewhere", [this, then] { saveAs(then); }, Primary}}); return; }
    savedDepth = undo.size(); savedReachable = true; lastKind = 0;
    title();
    say("Saved");
    if (then) then();
  }
  void saveAs(std::function<void()> then = nullptr) {
    string dir = file.empty() ? home() + "/Documents" : file.substr(0, file.rfind('/')), name = file.empty() ? "Untitled.txt" : file.substr(file.rfind('/') + 1);
    chooser.start(this, true, dir, name, [this, then](string p) {
      struct stat s;
      auto go = [this, p, then] { file = p; save(then); };
      if (!stat(p.c_str(), &s) && p != file) dialog.ask(this, "Replace the file?", p.substr(p.rfind('/') + 1) + " already exists. Its contents will be replaced.", {{"Cancel", nullptr}, {"Replace", go, Danger}});
      else go();
    });
  }
  void guard(std::function<void()> then) {  // offer to save before losing changes
    if (!modified()) return then();
    dialog.ask(this, "Save your changes?", (file.empty() ? "This document" : file.substr(file.rfind('/') + 1)) + " has changes that are not saved.",
               {{"Cancel", nullptr}, {"Discard", then}, {"Save", [this, then] { save(then); }, Primary}});
  }
  void openFile() {
    guard([this] { chooser.start(this, false, file.empty() ? home() + "/Documents" : file.substr(0, file.rfind('/')), "", [this](string p) { load(p); }); });
  }
  void closeRequest() override { if (!dialog.open) guard([] { app.quit(); }); }

  // ---- editing

  size_t lo() const { return std::min(cur, anchor); }
  size_t hi() const { return std::max(cur, anchor); }
  void change(size_t at, size_t n, const string& ins, int kind = 0, bool joined = false) {
    string removed = doc.substr(at, n);
    if (removed.empty() && ins.empty()) return;
    if (savedReachable && undo.size() < savedDepth) savedReachable = false;
    bool merge = kind && kind == lastKind && !undo.empty() && undo.size() != savedDepth;
    if (merge) {
      Change& c = undo.back();
      if (kind == 1 && at == c.at + c.inserted.size() && removed.empty()) c.inserted += ins;
      else if (kind == 2 && ins.empty() && c.inserted.empty() && at + n == c.at) { c.removed = removed + c.removed; c.at = at; }
      else merge = false;
    }
    if (!merge) undo.push_back({at, removed, ins, cur, joined});
    redo.clear();
    lastKind = ins == "\n" || ins == " " ? 0 : kind;
    doc.replace(at, n, ins);
    index();
    cur = anchor = at + ins.size();
    follow = true; goalX = -1;
    title();
    redraw();
  }
  void insert(const string& s, int kind = 0) { change(lo(), hi() - lo(), s, hi() > lo() ? 0 : kind); }
  void step(vector<Change>& from, vector<Change>& to, bool undoing) {
    bool more = true;
    while (more && !from.empty()) {
      Change c = from.back();
      from.pop_back();
      if (undoing) { doc.replace(c.at, c.inserted.size(), c.removed); cur = c.at + c.removed.size(); more = c.joined; }
      else { doc.replace(c.at, c.removed.size(), c.inserted); cur = c.at + c.inserted.size(); more = !from.empty() && from.back().joined; }
      to.push_back(c);
    }
    anchor = cur;
    lastKind = 0;
    index();
    follow = true; goalX = -1;
    title();
  }
  void pasted(const string& s) override {
    if (focus) return View::pasted(s);
    string o;
    for (size_t i = 0; i < s.size(); i++) if (s[i] != '\r') o += s[i]; else if (i + 1 >= s.size() || s[i + 1] != '\n') o += '\n';
    insert(o);
  }
  void copySel(bool cut) {
    if (cur == anchor) return;
    app.copy(doc.substr(lo(), hi() - lo()));
    if (cut) insert("");
  }
  void indent(bool out) {
    int a = lineOf(lo()), b = lineOf(hi());
    if (hi() > lo() && hi() == starts[b] && b > a) b--;
    size_t from = starts[a], to = lineEnd(b);
    string s;
    for (int l = a; l <= b; l++) {
      string t = doc.substr(starts[l], lineEnd(l) - starts[l]);
      if (!out) { if (!t.empty()) t = "    " + t; }
      else if (!t.empty() && t[0] == '\t') t.erase(0, 1);
      else { int n = 0; while (n < 4 && n < int(t.size()) && t[n] == ' ') n++; t.erase(0, n); }
      s += t;
      if (l < b) s += '\n';
    }
    change(from, to - from, s);
    anchor = from;
  }
  bool next(int dir, bool stay = false) {
    if (find.text.empty()) return false;
    string hay = lower(doc), n = lower(find.text);
    size_t p;
    if (dir > 0) { p = hay.find(n, stay ? lo() : hi()); if (p == string::npos) p = hay.find(n); }
    else { p = lo() ? hay.rfind(n, lo() - 1) : string::npos; if (p == string::npos) p = hay.rfind(n); }
    if (p == string::npos) { say("“" + find.text + "” was not found"); return false; }
    anchor = p; cur = p + n.size();
    follow = true;
    redraw();
    return true;
  }
  void replaceOne() {
    if (hi() - lo() == find.text.size() && lower(doc.substr(lo(), hi() - lo())) == lower(find.text)) insert(replaceWith.text);
    next(1);
  }
  void replaceAll() {
    if (find.text.empty()) return;
    string hay = lower(doc), n = lower(find.text), out;
    int count = 0;
    size_t p = 0, q;
    while ((q = hay.find(n, p)) != string::npos) { out += doc.substr(p, q - p) + replaceWith.text; p = q + n.size(); count++; }
    out += doc.substr(p);
    if (count) change(0, doc.size(), out);
    say(std::to_string(count) + " replaced");
  }

  // ---- input

  static string expand(const string& s) {  // tabs become spaces for display
    string o;
    int col = 0;
    for (char ch : s) {
      if (ch == '\t') { do { o += ' '; col++; } while (col % 4); }
      else if (ch == '\r') {}
      else { o += ch; if ((ch & 0xC0) != 0x80) col++; }
    }
    return o;
  }
  double xOf(Canvas& c, int line, size_t p) { return c.textWidth(expand(doc.substr(starts[line], std::min<size_t>(p - starts[line], 4000))), st()); }
  template <class F> auto measure(F f) {
    cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_A8, 1, 1);
    cairo_t* cr = cairo_create(s);
    Canvas c(cr);
    auto r = f(c);
    cairo_destroy(cr);
    cairo_surface_destroy(s);
    return r;
  }
  size_t atX(int line, double x) {
    return measure([&](Canvas& c) {
      string t = lineText(line), e = expand(t);
      size_t target = size_t(c.textIndexAt(e, x, st())), best = 0;
      // Map the display offset back to the document
      size_t shown = 0;
      int col = 0;
      for (size_t i = 0; i < t.size(); i = nextChar(t, i)) {
        size_t width = t[i] == '\t' ? 4 - col % 4 : t[i] == '\r' ? 0 : nextChar(t, i) - i;
        if (shown + (t[i] == '\t' ? (width + 1) / 2 : width) > target) return starts[line] + i;
        shown += width;
        col += t[i] == '\t' ? int(width) : t[i] == '\r' ? 0 : 1;
        best = nextChar(t, i);
      }
      return starts[line] + best;
    });
  }
  static bool wordChar(char c) { return isalnum((unsigned char)c) || c == '_' || c & 0x80; }
  size_t word(size_t p, int d) const {
    if (d < 0) { while (p && !wordChar(doc[p - 1])) p--; while (p && wordChar(doc[p - 1])) p--; }
    else { while (p < doc.size() && !wordChar(doc[p])) p++; while (p < doc.size() && wordChar(doc[p])) p++; }
    return p;
  }
  void move(size_t p, bool extend) { cur = p; if (!extend) anchor = p; follow = true; goalX = -1; lastKind = 0; }
  void vertical(int d, bool extend) {
    int l = lineOf(cur), to = std::clamp(l + d, 0, int(starts.size()) - 1);
    if (goalX < 0) goalX = measure([&](Canvas& c) { return xOf(c, l, cur); });
    double g = goalX;
    if (to == l) move(d < 0 ? 0 : doc.size(), extend); else move(atX(to, g), extend);
    goalX = g;
  }
  bool key(const Key& k) override {
    if (dialog.key(this, k) || chooser.key(this, k) || printer.key(this, k)) return true;
    KeySym s = k.sym >= XK_A && k.sym <= XK_Z ? k.sym + 32 : k.sym;
    if (k.sym == XK_Escape) { finding = false; focusField(nullptr); anchor = cur; return true; }
    if (k.sym == XK_F3) { next(k.shift ? -1 : 1); return true; }
    if (k.ctrl && !k.alt) {
      switch (s) {
        case XK_s: if (k.shift) saveAs(); else save(); return true;
        case XK_o: openFile(); return true;
        case XK_n: launch({"perch-edit"}); return true;
        case XK_p: print(); return true;
        case XK_w: case XK_q: closeRequest(); return true;
        case XK_f: case XK_h:
          finding = true;
          if (hi() > lo() && hi() - lo() < 200 && doc.substr(lo(), hi() - lo()).find('\n') == string::npos) find.set(doc.substr(lo(), hi() - lo()), true);
          else find.set(find.text, true);
          focusField(&find);
          return true;
        case XK_g: next(k.shift ? -1 : 1); return true;
        case XK_plus: case XK_equal: fontSize = std::min(36.0, fontSize + 1); return true;
        case XK_minus: fontSize = std::max(8.0, fontSize - 1); return true;
        case XK_0: fontSize = 13.5; return true;
      }
    }
    if (focus) { if (k.sym == XK_Tab) focusField(focus == &find ? &replaceWith : &find); return true; }
    if (k.ctrl && !k.alt) {
      switch (s) {
        case XK_c: copySel(false); return true;
        case XK_x: copySel(true); return true;
        case XK_v: app.requestPaste(this); return true;
        case XK_a: anchor = 0; cur = doc.size(); return true;
        case XK_z: if (k.shift) step(redo, undo, false); else step(undo, redo, true); return true;
        case XK_y: step(redo, undo, false); return true;
        case XK_Left: move(word(cur, -1), k.shift); return true;
        case XK_Right: move(word(cur, 1), k.shift); return true;
        case XK_Home: move(0, k.shift); return true;
        case XK_End: move(doc.size(), k.shift); return true;
        case XK_BackSpace: if (cur == anchor) anchor = word(cur, -1); insert(""); return true;
        case XK_Delete: if (cur == anchor) anchor = word(cur, 1); insert(""); return true;
      }
      return false;
    }
    int page = std::max(1, int(area.h / lineH) - 1), l = lineOf(cur);
    switch (k.sym) {
      case XK_Left: case XK_KP_Left: move(!k.shift && cur != anchor ? lo() : prevChar(doc, cur), k.shift); return true;
      case XK_Right: case XK_KP_Right: move(!k.shift && cur != anchor ? hi() : nextChar(doc, cur), k.shift); return true;
      case XK_Up: case XK_KP_Up: vertical(-1, k.shift); return true;
      case XK_Down: case XK_KP_Down: vertical(1, k.shift); return true;
      case XK_Page_Up: case XK_KP_Page_Up: vertical(-page, k.shift); return true;
      case XK_Page_Down: case XK_KP_Page_Down: vertical(page, k.shift); return true;
      case XK_Home: case XK_KP_Home: {
        size_t p = starts[l];
        while (p < lineEnd(l) && (doc[p] == ' ' || doc[p] == '\t')) p++;
        move(cur == p ? starts[l] : p, k.shift);
        return true;
      }
      case XK_End: case XK_KP_End: move(lineEnd(l), k.shift); return true;
      case XK_BackSpace: if (cur != anchor) insert(""); else if (cur) { size_t p = prevChar(doc, cur); change(p, cur - p, "", 2); } return true;
      case XK_Delete: case XK_KP_Delete: if (cur != anchor) insert(""); else change(cur, nextChar(doc, cur) - cur, ""); return true;
      case XK_Return: case XK_KP_Enter: {
        int fl = lineOf(lo());
        size_t p = starts[fl];
        while (p < lo() && (doc[p] == ' ' || doc[p] == '\t')) p++;
        insert("\n" + doc.substr(starts[fl], p - starts[fl]));
        return true;
      }
      case XK_Tab: if (lineOf(lo()) != lineOf(hi())) indent(false); else insert("    "); return true;
      case XK_ISO_Left_Tab: indent(true); return true;
    }
    if (!k.alt && !k.super && !k.text.empty() && (unsigned char)k.text[0] >= 32 && k.text[0] != 127) insert(k.text, 1);
    return true;
  }

  void print() {
    if (doc.empty()) return;
    printer.start(this, file.empty() ? "Untitled" : file.substr(file.rfind('/') + 1), true, [this](PrintSheet::Job) { string f = PrintSheet::scratchFile(); return writePdf(f) ? f : string(); }, [this](string s) { say(s); });
  }
  bool writePdf(const string& out) {  // A4, long lines wrapped, numbered pages
    const double W = 595, H = 842, m = 50;
    cairo_surface_t* s = cairo_pdf_surface_create(out.c_str(), W, H);
    cairo_t* cr = cairo_create(s);
    PangoFontDescription* f = pango_font_description_from_string("JetBrains Mono, monospace");
    pango_font_description_set_absolute_size(f, 9.5 * PANGO_SCALE);
    double y = m;
    int page = 1;
    auto number = [&] {
      PangoLayout* l = pango_cairo_create_layout(cr);
      pango_layout_set_font_description(l, f);
      pango_layout_set_text(l, std::to_string(page).c_str(), -1);
      int w = 0;
      pango_layout_get_pixel_size(l, &w, nullptr);
      cairo_move_to(cr, (W - w) / 2, H - 34);
      pango_cairo_show_layout(cr, l);
      g_object_unref(l);
    };
    for (int i = 0; i < int(starts.size()); i++) {
      PangoLayout* l = pango_cairo_create_layout(cr);
      pango_layout_set_font_description(l, f);
      pango_layout_set_width(l, int((W - 2 * m) * PANGO_SCALE));
      pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
      string t = expand(lineText(i));
      pango_layout_set_text(l, t.c_str(), int(t.size()));
      for (int n = 0; n < pango_layout_get_line_count(l); n++) {
        if (y > H - m - 14) { number(); cairo_show_page(cr); page++; y = m; }
        cairo_move_to(cr, m, y + 10);
        pango_cairo_show_layout_line(cr, pango_layout_get_line_readonly(l, n));
        y += 13;
      }
      g_object_unref(l);
    }
    number();
    pango_font_description_free(f);
    cairo_destroy(cr);
    cairo_surface_finish(s);
    bool ok = cairo_surface_status(s) == CAIRO_STATUS_SUCCESS;
    cairo_surface_destroy(s);
    return ok;
  }
  void showFind() { finding = true; find.set(find.text, true); focusField(&find); }
  vector<AppMenu> menus() override {
    if (dialog.open || chooser.open || printer.open) return {};
    bool some = cur != anchor;
    return {
      {"File", {{"New", [] { launch({"perch-edit"}); }, true, false, "Ctrl N"}, {"Open…", [this] { openFile(); }, true, false, "Ctrl O"}, {"", nullptr}, {"Save", [this] { save(); }, true, false, "Ctrl S"},
                {"Save As…", [this] { saveAs(); }, true, false, "Shift Ctrl S"}, {"", nullptr}, {"Print…", [this] { print(); }, !doc.empty(), false, "Ctrl P"}, {"", nullptr}, {"Close", [this] { closeRequest(); }, true, false, "Ctrl W"}}},
      {"Edit", {{"Undo", [this] { step(undo, redo, true); }, !undo.empty(), false, "Ctrl Z"}, {"Redo", [this] { step(redo, undo, false); }, !redo.empty(), false, "Shift Ctrl Z"}, {"", nullptr},
                {"Cut", [this] { copySel(true); }, some, false, "Ctrl X"}, {"Copy", [this] { copySel(false); }, some, false, "Ctrl C"}, {"Paste", [this] { app.requestPaste(this); }, true, false, "Ctrl V"},
                {"Select All", [this] { anchor = 0; cur = doc.size(); }, true, false, "Ctrl A"}, {"", nullptr}, {"Find and Replace", [this] { showFind(); }, true, false, "Ctrl F"},
                {"Find Next", [this] { next(1); }, !find.text.empty(), false, "F3"}}},
      {"View", {{"Larger Text", [this] { fontSize = std::min(36.0, fontSize + 1); }, true, false, "Ctrl +"}, {"Smaller Text", [this] { fontSize = std::max(8.0, fontSize - 1); }, true, false, "Ctrl -"},
                {"Normal Size", [this] { fontSize = 13.5; }, true, false, "Ctrl 0"}}},
    };
  }

  // ---- drawing

  void paint(Canvas& c) override {
    const Theme& t = theme();
    c.fill({0, 0, w, h}, t.surface);
    titlebar(c, {0, 0, w, BarH});
    double x = w - 44;
    iconButton(c, {x, 11, 30, 30}, "search", [this] { finding = !finding; focusField(finding ? &find : nullptr); }, true, finding);
    iconButton(c, {x -= 34, 11, 30, 30}, "save", [this] { save(); }, modified() || file.empty());
    iconButton(c, {x -= 34, 11, 30, 30}, "folder", [this] { openFile(); });
    string name = file.empty() ? "Untitled" : file.substr(file.rfind('/') + 1);
    double nw = c.text(name, {LightsW + 8, 0, x - LightsW - 80, BarH}, t.ink, {15, true});
    if (modified()) c.text("Edited", {LightsW + 18 + nw, 1, 70, BarH}, t.dim, {12.5});
    double top = BarH;
    if (finding) {
      c.fill({0, top + 45, w, 1}, t.hair);
      double fw = std::max(80.0, (w - 16 - 72 - 270) / 2);
      field(c, {8, top + 7, fw, 32}, find);
      iconButton(c, {fw + 12, top + 8, 30, 30}, "up", [this] { next(-1); });
      iconButton(c, {fw + 42, top + 8, 30, 30}, "down", [this] { next(1); });
      field(c, {fw + 80, top + 7, fw, 32}, replaceWith);
      button(c, {2 * fw + 86, top + 7, 76, 32}, "Replace", [this] { replaceOne(); });
      button(c, {2 * fw + 168, top + 7, 96, 32}, "Replace all", [this] { replaceAll(); });
      top += 46;
    }
    lineH = std::ceil(fontSize * 1.5);
    int n = int(starts.size());
    double gutter = c.textWidth(std::to_string(std::max(n, 99)), {fontSize - 1.5, false, true}) + 24;
    area = {gutter, top, w - gutter, h - top - 26};
    int cl = lineOf(cur);
    if (follow) {
      sy = std::min(sy, cl * lineH);
      sy = std::max(sy, (cl + 1) * lineH + 8 - area.h);
      double cx = xOf(c, cl, cur);
      if (cx < sx) sx = std::max(0.0, cx - 40);
      if (cx > sx + area.w - 30) sx = cx - area.w + 60;
      follow = false;
    }
    double content = n * lineH + 12;
    sy = std::clamp(sy, 0.0, std::max(0.0, content - area.h));
    c.clip({0, top, w, area.h});
    auto at = [this](const Mouse& m) { int l = std::clamp(int((m.y - area.y - 4 + sy) / lineH), 0, int(starts.size()) - 1); return atX(l, m.x - area.x + sx); };
    zone(c, {0, top, w, area.h}, [this, at](const Mouse& m) {
      focusField(nullptr);
      size_t p = at(m);
      if (m.button == 3) {
        if (p < lo() || p > hi()) move(p, false);
        app.menu(m.rootX, m.rootY, {{"Cut", [this] { copySel(true); }, cur != anchor}, {"Copy", [this] { copySel(false); }, cur != anchor}, {"Paste", [this] { app.requestPaste(this); }},
                                    {"", nullptr}, {"Select all", [this] { anchor = 0; cur = doc.size(); redraw(); }}});
        return;
      }
      if (m.button == 2) { move(p, false); app.requestPaste(this, true); return; }
      if (m.clicks == 2) { anchor = p; while (anchor && wordChar(doc[anchor - 1])) anchor--; cur = p; while (cur < doc.size() && wordChar(doc[cur])) cur++; }
      else if (m.clicks >= 3) { int l = lineOf(p); anchor = starts[l]; cur = std::min(doc.size(), lineEnd(l) + 1); }
      else move(p, m.shift);
    }, [this, at](const Mouse& m) { if (m.clicks < 2) { cur = at(m); follow = true; } });
    for (int l = int(sy / lineH); l < n; l++) {
      double y = top + 4 + l * lineH - sy;
      if (y > top + area.h) break;
      if (l == cl) c.fill({8, y, w - 22, lineH}, Color{t.ink.r, t.ink.g, t.ink.b, 0.04}, 6);
      c.text(std::to_string(l + 1), {0, y, gutter - 16, lineH}, l == cl ? t.ink : mix(t.dim, t.surface, 0.45), {fontSize - 1.5, false, true, false, 1});
      c.clip({area.x - 2, top, area.w, area.h});
      if (cur != anchor && lo() <= lineEnd(l) && hi() > starts[l]) {
        double a = lo() > starts[l] ? xOf(c, l, lo()) : 0, b = hi() <= lineEnd(l) ? xOf(c, l, hi()) : xOf(c, l, lineEnd(l)) + 7;
        c.fill({area.x + a - sx, y, b - a, lineH}, mix(t.surface, t.accent, 0.32));
      }
      c.text(expand(lineText(l)), {area.x - sx, y, 1e6, lineH}, t.ink, st());
      if (l == cl && !focus && focused) c.fill({area.x + xOf(c, l, cur) - sx - 0.5, y + 2, 1.5, lineH - 4}, t.accent);
      c.unclip();
    }
    c.unclip();
    scrollbar(c, {0, top, w, area.h}, sy, content);
    c.fill({0, h - 26, w, 1}, t.hair);
    c.text(!note.empty() ? note : file.empty() ? "Not saved yet" : file, {16, h - 26, w - 200, 26}, t.dim, {12});
    int col = 1;
    for (size_t i = starts[cl]; i < cur; i = nextChar(doc, i)) col++;
    c.text("Line " + std::to_string(cl + 1) + ", column " + std::to_string(col), {w - 184, h - 26, 168, 26}, t.dim, {12, false, false, false, 1});
    printer.paint(this, c);
    chooser.paint(this, c);
    dialog.paint(this, c);
  }
};
}  // namespace

int main(int argc, char** argv) {
  if (!app.open("perch-edit")) return 1;
  string p = argc > 1 ? argv[1] : "";
  if (p.rfind("file://", 0) == 0) p = p.substr(7);
  Edit e(p);
  return app.run();
}
