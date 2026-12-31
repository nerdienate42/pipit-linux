// Modal sheets drawn inside an application window.
#pragma once
#include "perch.h"
#include <algorithm>
#include <dirent.h>
#include <sys/stat.h>

namespace perch {

// The icon that suits a file, by its extension
inline string fileIcon(const string& name, bool dir, bool exec = false) {
  if (dir) return "bigfolder";
  size_t d = name.rfind('.');
  string x = d == string::npos ? "" : lower(name.substr(d + 1));
  static const std::map<string, string> k = [] {
    std::map<string, string> m;
    auto add = [&](const char* icon, std::initializer_list<const char*> l) { for (auto s : l) m[s] = string("doc:") + icon; };
    add("picture", {"png", "jpg", "jpeg", "gif", "webp", "svg", "bmp", "ico", "avif", "heic", "heif", "tif", "tiff"});
    add("music", {"mp3", "ogg", "oga", "flac", "wav", "opus", "m4a", "aac", "wma"});
    add("video", {"mp4", "m4v", "mkv", "webm", "mov", "avi", "ogv", "mpg", "mpeg", "wmv"});
    add("archive", {"zip", "tar", "gz", "xz", "bz2", "zst", "7z", "deb", "iso", "tgz"});
    add("code", {"c", "h", "cpp", "hpp", "cc", "py", "js", "ts", "rs", "go", "java", "sh", "html", "css", "json", "xml", "yml", "yaml", "cmake"});
    return m;
  }();
  auto i = k.find(x);
  return i != k.end() ? i->second : exec ? "doc:terminal" : "doc:text";
}

// Dims the window and draws the card a sheet sits on
inline void drawSheet(View* w, Canvas& c, Rect d) {
  const Theme& t = theme();
  c.fill({0, 0, w->w, w->h}, rgb(0x000000, t.dark ? 0.42 : 0.22));
  w->zone(c, {0, 0, w->w, w->h}, [d](const Mouse& m) { if (!d.has(m.x, m.y)) chime("error"); });  // it wants an answer first
  w->wheelZone(c, {0, 0, w->w, w->h}, [](double) {});
  for (int i = 12; i > 0; i--) c.fill({d.x - i, d.y - i + 6, d.w + 2 * i, d.h + 2 * i}, rgb(0x000000, 0.012), 18 + i);
  c.fill(d, t.dark ? rgb(0x2A2A2F) : rgb(0xFBFBFD), 18);
  c.stroke(d, t.hair, 18);
}

struct Dialog {
  struct Button { string label; std::function<void()> action; View::Style style = View::Plain; };
  bool open = false, hasField = false, hasSecond = false;
  double shown = 0;
  string title, message;
  TextField input, second;  // two fields for sizes: width × height
  vector<Button> buttons;  // the last one is the default

  void ask(View* w, const string& t, const string& m, vector<Button> b) {
    title = t; message = m; buttons = std::move(b); hasField = hasSecond = false; open = true; shown = 0;
    w->focusField(nullptr);
    w->redraw();
  }
  void prompt(View* w, const string& t, const string& initial, const string& ok, std::function<void(string)> f) {
    ask(w, t, "", {{"Cancel", nullptr}, {ok, [this, f] { f(input.text); }, View::Primary}});
    hasField = true;
    input.secret = false;
    input.set(initial, true);
    input.onEnter = [this, w] { finish(w, int(buttons.size()) - 1); };
    w->focusField(&input);
  }
  void promptPair(View* w, const string& t, const string& a, const string& b, const string& ok, std::function<void(string, string)> f) {
    prompt(w, t, a, ok, [this, f](string) { f(input.text, second.text); });
    hasSecond = true;
    second.secret = false;
    second.set(b, true);
    second.cursor = second.anchor = 0;
    second.onEnter = input.onEnter;
  }
  void finish(View* w, int i) {
    open = false;
    w->focusField(nullptr);
    auto f = i >= 0 ? buttons[i].action : nullptr;
    if (f) f();
    w->redraw();
  }
  bool key(View* w, const Key& k) {
    if (!open) return false;
    if (hasSecond && (k.sym == XK_Tab || k.sym == XK_ISO_Left_Tab)) {
      TextField* to = w->focus == &input ? &second : &input;
      w->focusField(to);
      to->anchor = 0; to->cursor = to->text.size();
    } else if (k.sym == XK_Escape) finish(w, -1);
    else if ((k.sym == XK_Return || k.sym == XK_KP_Enter) && buttons.back().style != View::Danger) finish(w, int(buttons.size()) - 1);
    return true;
  }
  void paint(View* w, Canvas& c) {
    if (!open) return;
    const Theme& t = theme();
    shown = approach(shown, 1, 0.20);
    if (shown < 1) w->animate();
    c.beginFade();
    double dw = std::min(380.0, w->w - 24), mh = message.empty() ? 0 : c.textHeight(message, dw - 48) + 14;
    double dh = 60 + mh + (hasField ? 50 : 0) + 58;
    Rect d{(w->w - dw) / 2, std::max(10.0, (w->h - dh) / 2.5) + 16 * (1 - shown), dw, dh};
    drawSheet(w, c, d);
    c.text(title, {d.x + 24, d.y + 20, d.w - 48, 26}, t.ink, {15, true, false, false, 0});
    double y = d.y + 54;
    if (mh > 0) { c.text(message, {d.x + 24, y, d.w - 48, mh}, t.dim, {13, false, false, true, 0}); y += mh; }
    if (hasSecond) {
      double fw = (d.w - 48 - 36) / 2;
      w->field(c, {d.x + 24, y, fw, 34}, input);
      c.text("×", {d.x + 24 + fw, y, 36, 34}, t.dim, {16, false, false, false, 0});
      w->field(c, {d.x + 60 + fw, y, fw, 34}, second);
    } else if (hasField) w->field(c, {d.x + 24, y, d.w - 48, 34}, input);
    double n = double(buttons.size()), bw = n < 2 ? 140 : (d.w - 48 - 8 * (n - 1)) / n, x = n < 2 ? d.x + (d.w - bw) / 2 : d.x + 24;
    for (int i = 0; i < int(buttons.size()); i++, x += bw + 8)
      w->button(c, {x, d.y + d.h - 54, bw, 34}, buttons[i].label, [this, w, i] { finish(w, i); }, buttons[i].style);
    c.endFade(shown);
  }
};

// File picker for Open and Save As
struct Chooser {
  bool open = false, saving = false;
  string dir;
  TextField name;
  vector<std::pair<string, bool>> entries;  // name, is a folder
  double scroll = 0, shown = 0;
  std::function<void(string)> done;

  void start(View* w, bool save, const string& folder, const string& initial, std::function<void(string)> f) {
    open = true; shown = 0; saving = save; dir = folder.empty() ? home() : folder; done = std::move(f);
    name.placeholder = save ? "File name" : "File name or path";
    name.set(initial, true);
    name.onEnter = [this, w] { accept(w); };
    w->focusField(&name);
    list();
  }
  void list() {
    entries.clear();
    scroll = 0;
    if (DIR* d = opendir(dir.c_str())) {
      while (dirent* e = readdir(d)) {
        struct stat st;
        if (e->d_name[0] == '.' || stat((dir + "/" + e->d_name).c_str(), &st)) continue;
        entries.push_back({e->d_name, S_ISDIR(st.st_mode)});
      }
      closedir(d);
    }
    std::sort(entries.begin(), entries.end(), [](auto& a, auto& b) { return a.second != b.second ? a.second : lower(a.first) < lower(b.first); });
  }
  void enter(const string& d) { char r[4096]; if (realpath(d.c_str(), r)) dir = r; list(); }
  void accept(View* w) {
    string n = trim(name.text);
    if (n.empty()) return;
    string p = n[0] == '/' ? n : n.rfind("~/", 0) == 0 ? home() + n.substr(1) : dir + "/" + n;
    struct stat st;
    if (!stat(p.c_str(), &st) && S_ISDIR(st.st_mode)) { enter(p); name.set(""); return; }
    open = false;
    w->focusField(nullptr);
    done(p);
  }
  bool key(View* w, const Key& k) {
    if (!open) return false;
    if (k.sym == XK_Escape) { open = false; w->focusField(nullptr); }
    return true;
  }
  void paint(View* w, Canvas& c) {
    if (!open) return;
    const Theme& t = theme();
    shown = approach(shown, 1, 0.20);
    if (shown < 1) w->animate();
    c.beginFade();
    Rect d{(w->w - std::min(540.0, w->w - 20)) / 2, 0, std::min(540.0, w->w - 20), std::min(430.0, w->h - 20)};
    d.y = (w->h - d.h) / 2 + 16 * (1 - shown);
    drawSheet(w, c, d);
    c.text(saving ? "Save As" : "Open", {d.x + 20, d.y + 14, 200, 28}, t.ink, {15, true});
    w->iconButton(c, {d.x + 14, d.y + 46, 30, 30}, "up", [this] { enter(dir + "/.."); });
    w->iconButton(c, {d.x + 46, d.y + 46, 30, 30}, "home", [this] { enter(home()); });
    c.text(dir, {d.x + 84, d.y + 46, d.w - 104, 30}, t.dim);
    Rect l{d.x + 14, d.y + 82, d.w - 28, d.h - 82 - 66};
    c.fill(l, Color{t.ink.r, t.ink.g, t.ink.b, 0.045}, 10);
    c.clip(l);
    for (size_t i = 0; i < entries.size(); i++) {
      Rect r{l.x + 4, l.y + 4 + i * 30.0 - scroll, l.w - 18, 30};
      if (r.y + 30 < l.y || r.y > l.y + l.h) continue;
      auto [n, folder] = entries[i];
      Color ink = w->row(c, r, n == name.text);
      c.icon(fileIcon(n, folder), {r.x + 8, r.y + 4, 22, 22}, t.dim);
      c.text(n, {r.x + 38, r.y, r.w - 46, 30}, ink);
      w->zone(c, r, [this, w, n = n, folder = folder](const Mouse& m) {
        if (folder) { if (m.clicks > 1 || !saving) enter(dir + "/" + n); return; }
        name.set(n);
        if (m.clicks > 1) accept(w);
      });
    }
    c.unclip();
    w->scrollbar(c, l, scroll, entries.size() * 30.0 + 8);
    double y = d.y + d.h - 50;
    w->field(c, {d.x + 14, y, d.w - 28 - 190, 34}, name);
    w->button(c, {d.x + d.w - 196, y, 86, 34}, "Cancel", [this, w] { open = false; w->focusField(nullptr); });
    w->button(c, {d.x + d.w - 102, y, 86, 34}, saving ? "Save" : "Open", [this, w] { accept(w); }, View::Primary, !name.text.empty());
    c.endFade(shown);
  }
};

// A few choices beside each other in one pill
inline void drawChoice(View* w, Canvas& c, Rect r, const vector<std::pair<string, string>>& opts, const string& now, std::function<void(string)> f) {
  const Theme& t = theme();
  c.fill(r, Color{t.ink.r, t.ink.g, t.ink.b, 0.07}, r.h / 2);
  double bw = r.w / double(opts.size()), x = r.x;
  for (auto& [id, label] : opts) {
    Rect b{x + 2, r.y + 2, bw - 4, r.h - 4};
    bool on = id == now;
    if (on) { c.fill({b.x, b.y + 1, b.w, b.h}, rgb(0, 0.10), b.h / 2); c.fill(b, t.dark ? rgb(0x68686F) : rgb(0xFFFFFF), b.h / 2); }
    c.text(label, b, on ? t.ink : t.dim, {12.5, on, false, false, 0});
    string v = id;
    w->zone(c, b, [f, v](const Mouse&) { f(v); });
    x += bw;
  }
}

}  // namespace perch
