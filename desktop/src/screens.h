// Keeps the picture filling the screen: follows the size a virtual machine's window asks for,
// turns on monitors that are plugged in and turns off those that are gone.
#pragma once
#include "perch.h"
#include <X11/extensions/Xrandr.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <unistd.h>

namespace perch {

// The size in the name of a mode: Pipit's own ones end in "_own"
inline string sizeOf(const string& mode) { return mode.substr(0, mode.find('_')); }

// A picture of any size for screens that do not offer it, with VESA's reduced blanking at 60 Hz. Its mode gets a name of its own, SIZE_own:
// the X server keeps a size a virtual machine once asked for under its plain name, out of reach, and refuses a second one
inline string timing(int w, int h) {
  double line = (1e6 / 60 - 460) / h;  // microseconds
  int blank = std::max(int(460 / line) + 1, 19), across = w + 160, down = h + blank;
  char b[200];
  int khz = int(60.0 * across * down / 250000) * 250;  // whole numbers, whatever the language's decimal sign
  snprintf(b, sizeof b, "%d.%02d %d %d %d %d %d %d %d %d +hsync -vsync", khz / 1000, khz % 1000 / 10, w, w + 48, w + 80, across, h, h + 3, h + 13, down);
  return b;
}

// Everything xrandr says about the monitors, how they are arranged, and the command that arranges them.
// An arrangement is kept as text: "HDMI-1=1920x1080@60.00+0+0,main;eDP-1=1366x768@60.00+1920+0;DP-2=off", with
// left, right or inverted for a turned picture and copy for one that shows what the main display shows.
struct Monitors {
  struct Mode { string name, size; double rate; bool now, best; };
  struct Out {
    string name, label;  // the socket, and what the monitor calls itself
    bool here = false, on = false, main = false, copy = false;
    int x = 0, y = 0, w = 0, h = 0;  // of the picture as it is seen
    string size, mode, turn = "normal";  // size: of the mode, before turning
    double rate = 0;
    vector<Mode> modes;
    string best() const { for (auto& m : modes) if (m.best) return m.size; return modes.empty() ? "" : modes[0].size; }
    bool offers(const string& s) const { for (auto& m : modes) if (m.size == s) return true; return false; }
    // Its real width and height after turning
    void measure() { int a = 0, b = 0; sscanf(size.c_str(), "%dx%d", &a, &b); bool side = turn == "left" || turn == "right"; w = side ? b : a; h = side ? a : b; }
  };
  vector<Out> outs;

  static bool isVirtual(const string& output) { return output.rfind("Virtual", 0) == 0; }
  static Monitors parse(const string& o) {
    Monitors m;
    string edid;
    bool inEdid = false;
    auto name = [&] { if (!m.outs.empty() && edid.size() >= 256) m.outs.back().label = nameIn(edid); edid.clear(); };
    for (auto& l : split(o, '\n')) {
      if (l.empty() || l.rfind("Screen ", 0) == 0) continue;
      if (l[0] == '\t') {
        string t = trim(l);
        if (t == "EDID:") inEdid = true;
        else if (inEdid && t.size() == 32 && t.find_first_not_of("0123456789abcdef") == string::npos) edid += t;
        else inEdid = false;
        continue;
      }
      inEdid = false;
      if (l[0] != ' ') {
        name();
        auto f = split(l.substr(0, l.find('(')), ' ');
        if (f.size() < 2) continue;
        Out x;
        x.name = f[0]; x.here = f[1] == "connected";
        for (auto& w : f) {
          int a, b, c, d;
          if (w == "primary") x.main = true;
          else if (w == "left" || w == "right" || w == "inverted") x.turn = w;
          else if (sscanf(w.c_str(), "%dx%d+%d+%d", &a, &b, &c, &d) == 4) { x.on = true; x.w = a; x.h = b; x.x = c; x.y = d; }
        }
        m.outs.push_back(x);
      } else if (!m.outs.empty()) {
        string t = trim(l);
        size_t sp = t.find(' ');
        if (sp == string::npos) continue;
        string n = t.substr(0, sp), s = sizeOf(n);
        int a, b;
        if (sscanf(s.c_str(), "%dx%d", &a, &b) != 2) continue;
        for (const char* p = t.c_str() + sp; *p;) {  // "60.00*+  50.00    59.94"
          char* e;
          double r = strtod(p, &e);
          if (e == p) { p++; continue; }
          Mode k{n, s, r, false, false};
          for (p = e; *p == '*' || *p == '+' || *p == ' '; p++) { if (*p == '*') k.now = true; if (*p == '+') k.best = true; if (*p == ' ' && p[1] != '+' && p[1] != '*') break; }
          auto& v = m.outs.back();
          if (k.now) { v.mode = n; v.size = s; v.rate = r; }
          v.modes.push_back(k);
        }
      }
    }
    name();
    for (auto& x : m.outs) for (auto& y : m.outs) if (&x != &y && x.on && y.on && y.main && x.x == y.x && x.y == y.y) x.copy = true;
    bool any = false;
    for (auto& x : m.outs) any |= x.on && x.main;
    if (!any) for (auto& x : m.outs) if (x.on) { x.main = true; break; }
    return m;
  }
  static string nameIn(const string& hex) {  // the monitor's name, from the four descriptions in its EDID
    auto at = [&](size_t i) { return int(strtol(hex.substr(i * 2, 2).c_str(), nullptr, 16)); };
    for (size_t d = 54; d <= 108; d += 18) if (!at(d) && !at(d + 1) && !at(d + 2) && at(d + 3) == 0xFC) {
      string s;
      for (size_t i = d + 5; i < d + 18; i++) { int c = at(i); if (c == 10) break; if (c >= 32 && c < 127) s += char(c); }
      return trim(s);
    }
    return "";
  }
  vector<Out*> connected() { vector<Out*> v; for (auto& x : outs) if (x.here) v.push_back(&x); return v; }
  Out* find(const string& n) { for (auto& x : outs) if (x.name == n) return &x; return nullptr; }
  Out* main() { for (auto& x : outs) if (x.on && x.main) return &x; for (auto& x : outs) if (x.on) return &x; return nullptr; }
  // The same monitors in the same sockets have the same key, so that home and office each keep their own arrangement
  string key() {
    vector<string> v;
    for (auto x : connected()) { string l; for (char c : x->label) if (isalnum((unsigned char)c)) l += c; v.push_back(x->name + (l.empty() ? "" : "~" + l)); }
    std::sort(v.begin(), v.end());
    string s;
    for (auto& n : v) s += (s.empty() ? "" : "&") + n;
    return s;
  }
  string text() {
    string s;
    for (auto x : connected()) {
      char b[160];
      if (!x->on) snprintf(b, sizeof b, "%s=off", x->name.c_str());
      else snprintf(b, sizeof b, "%s=%s@%d.%02d+%d+%d%s%s%s", x->name.c_str(), x->size.c_str(), int(x->rate), int(x->rate * 100 + 0.5) % 100, x->x, x->y, x->turn == "normal" ? "" : ("," + x->turn).c_str(), x->copy ? ",copy" : "", x->main ? ",main" : "");
      s += (s.empty() ? "" : ";") + string(b);
    }
    return s;
  }
  // Takes over an arrangement; false if it does not fit the monitors that are there
  bool arrange(const string& t) {
    if (t.empty()) return false;
    bool any = false;
    for (auto x : connected()) { x->main = false; x->copy = false; }
    for (auto& e : split(t, ';')) {
      size_t q = e.find('=');
      Out* x = q == string::npos ? nullptr : find(e.substr(0, q));
      if (!x || !x->here) return false;
      auto f = split(e.substr(q + 1), ',');
      if (f[0] == "off") { x->on = false; continue; }
      int w, h, r = 0, c = 0;
      if (sscanf(f[0].c_str(), "%dx%d@%d.%d+%d+%d", &w, &h, &r, &c, &x->x, &x->y) != 6 || w < 320 || h < 200 || w > 16384 || h > 16384) return false;
      x->on = any = true;
      x->size = std::to_string(w) + "x" + std::to_string(h);
      x->rate = r + c / 100.0;
      x->turn = "normal";
      for (size_t i = 1; i < f.size(); i++) if (f[i] == "main") x->main = true; else if (f[i] == "copy") x->copy = true; else if (f[i] == "left" || f[i] == "right" || f[i] == "inverted") x->turn = f[i];
      x->measure();
    }
    return any;
  }
  // Moves everything so that the upper left corner is at 0, 0, and gives copies the place of the main display
  void tidy() {
    Out* m = main();
    if (!m) return;
    for (auto& x : outs) if (x.on && x.copy) { x.x = m->x; x.y = m->y; }
    int a = 1 << 30, b = 1 << 30;
    for (auto& x : outs) if (x.on) { a = std::min(a, x.x); b = std::min(b, x.y); }
    for (auto& x : outs) if (x.on) { x.x -= a; x.y -= b; }
  }
  // The shell command that makes it so
  string command() {
    tidy();
    string first, s = "xrandr";
    Out* m = main();
    for (auto& x : outs) {
      if (!x.here) { if (x.on) s += " --output " + x.name + " --off"; continue; }
      if (!x.on) { s += " --output " + x.name + " --off"; continue; }
      const Mode* pick = nullptr;
      for (auto& k : x.modes) if (k.size == x.size && (!pick || std::abs(k.rate - x.rate) < std::abs(pick->rate - x.rate))) pick = &k;
      string mode = pick ? pick->name : x.size + "_own";
      int w = 0, h = 0;
      sscanf(x.size.c_str(), "%dx%d", &w, &h);
      if (!pick) first += "xrandr --newmode " + mode + " " + timing(w, h) + " 2>/dev/null; xrandr --addmode " + x.name + " " + mode + " 2>/dev/null; ";
      s += " --output " + x.name + " --mode " + mode;
      if (pick && pick->rate > 0) { char b[32]; snprintf(b, sizeof b, " --rate %d.%02d", int(pick->rate), int(pick->rate * 100 + 0.5) % 100); s += b; }
      s += " --pos " + std::to_string(x.x) + "x" + std::to_string(x.y) + " --rotate " + x.turn;
      s += x.copy && m && m != &x ? " --scale-from " + std::to_string(m->w) + "x" + std::to_string(m->h) : x.modes.empty() || isVirtual(x.name) ? "" : " --scale 1x1";
      if (&x == m) s += " --primary";
    }
    return first + s;
  }
};

// Arrangements the user has made, one for each set of monitors: displays=KEY:TEXT|KEY:TEXT
inline string keptArrangement(const string& key) {
  for (auto& e : split(config::get("displays"), '|')) if (e.rfind(key + ":", 0) == 0) return e.substr(key.size() + 1);
  return "";
}
inline void keepArrangement(const string& key, const string& text) {
  string s = text.empty() ? "" : key + ":" + text;
  int n = 0;
  for (auto& e : split(config::get("displays"), '|')) if (!e.empty() && e.rfind(key + ":", 0) != 0 && ++n < 10) s += (s.empty() ? "" : "|") + e;
  config::set("displays", s);
}

struct ScreenFit {
  std::function<void()> settled;  // after a change, and once at the start
  int base = -1000, timer = 0, tries = 0;

  static bool isVirtual(const string& output) { return Monitors::isVirtual(output); }
  void start() {
    App& a = App::get();
    int err;
    if (!XRRQueryExtension(a.dpy, &base, &err)) return;
    XRRSelectInput(a.dpy, a.root, RRScreenChangeNotifyMask | RROutputChangeNotifyMask);
    // The SPICE agent (UTM, virt-manager) passes on the window's size and shares the clipboard
    if (!access("/dev/virtio-ports/com.redhat.spice.0", F_OK)) launch({"spice-vdagent"});
    look();
  }
  bool event(XEvent& e) {
    if (e.type != base + RRScreenChangeNotify && e.type != base + RRNotify) return false;
    if (e.type == base + RRScreenChangeNotify) XRRUpdateConfiguration(&e);
    App& a = App::get();
    if (timer) a.cancel(timer);  // dragging a window's corner sends many
    timer = a.timer(250, [this] { timer = 0; look(); });
    return true;
  }
  static bool same(Monitors& a, Monitors& b) {
    for (auto& x : a.outs) {
      auto* y = b.find(x.name);
      if (!y || x.on != y->on) return false;
      if (x.on && (x.size != y->size || x.x != y->x || x.y != y->y || x.turn != y->turn || x.main != y->main || (std::abs(x.rate - y->rate) > 0.6 && y->rate > 0))) return false;
    }
    return true;
  }
  // How the monitors should be arranged: as the user left them, or sensibly
  static Monitors wanted(const Monitors& now) {
    Monitors want = now;
    config::reload();
    string kept = keptArrangement(want.key()), old = config::get("resolution"), trial = config::get("trial");  // one being tried out counts until its time is up
    size_t end = trial.rfind('|');
    if (end != string::npos && atoll(trial.c_str() + end + 1) > (long long)time(nullptr)) kept = trial.substr(0, end);
    for (auto& x : want.outs) if (!x.here) x.on = false;
    if (Monitors k = want; k.arrange(kept)) want = k;
    else {  // What nobody has decided: new monitors go to the right of the others, virtual ones follow their window
      auto here = want.connected();
      int right = 0;
      for (auto x : here) if (x->on) right = std::max(right, x->x + x->w);
      for (auto x : here) {
        string best = x->best();
        int a, b;
        if (here.size() == 1 && old.rfind(x->name + ":", 0) == 0 && sscanf(old.c_str() + x->name.size() + 1, "%dx%d", &a, &b) == 2 && a >= 320 && b >= 200)  // chosen before 0.1.5
          best = std::to_string(a) + "x" + std::to_string(b);
        else if (x->on && !isVirtual(x->name)) continue;
        if (best.empty() || (x->on && x->size == best)) continue;
        int was = x->w;
        bool fresh = !x->on;
        x->on = true; x->size = best; x->rate = 0; x->measure();
        for (auto& k : x->modes) if (k.size == best && (k.best || !x->rate)) x->rate = k.rate;
        if (fresh) { x->x = right; x->y = 0; right += x->w; } else for (auto y : here) if (y != x && y->on && y->x >= x->x + was) y->x += x->w - was;
      }
    }
    want.tidy();
    if (auto* m = want.main()) for (auto& x : want.outs) x.main = &x == m;
    return want;
  }
  static void atOnce() {  // before the desktop starts, so that it opens in the right size
    string o;
    char b[4096];
    if (FILE* f = popen("xrandr --prop 2>/dev/null", "r")) { while (size_t n = fread(b, 1, sizeof b, f)) o.append(b, n); if (pclose(f)) return; }
    Monitors now = Monitors::parse(o), want = wanted(now);
    if (!now.connected().empty() && !same(want, now) && system((want.command() + " >/dev/null 2>&1").c_str())) {}
  }
  void look() {
    App::get().exec({"xrandr", "--prop"}, [this](string o, int st) {
      if (st) return;
      Monitors now = Monitors::parse(o), want = wanted(now);
      if (same(want, now) || ++tries > 5) { if (tries <= 5) tries = 0; if (settled) settled(); return; }
      App::get().exec({"sh", "-c", want.command()}, [this](string, int) { look(); });
    });
  }
};

}  // namespace perch
