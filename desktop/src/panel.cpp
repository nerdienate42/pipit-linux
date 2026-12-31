// perch-panel: the menu bar, the dock, the app launcher and the control centre.
#include "bluetooth.h"
#include "network.h"
#include "power.h"
#include "sounds.h"
#include <X11/Xatom.h>
#include <X11/extensions/shape.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace perch;

namespace {
App& app = App::get();
constexpr double MenuH = 30, DockIcon = 48, DockH = 66, DockGap = 8, DockRoom = 150;
bool canLock = false;  // an account without a password (the live session) cannot be locked

vector<long> getProp(XWindow w, const char* name) {
  Atom t; int f; unsigned long n, left; unsigned char* d = nullptr;
  vector<long> v;
  if (XGetWindowProperty(app.dpy, w, app.atom(name), 0, 1024, False, AnyPropertyType, &t, &f, &n, &left, &d) == Success && d) {
    if (f == 32) v.assign((long*)d, (long*)d + n);
    XFree(d);
  }
  return v;
}
string getText(XWindow w, const char* name) {
  Atom t; int f; unsigned long n, left; unsigned char* d = nullptr;
  string s;
  if (XGetWindowProperty(app.dpy, w, app.atom(name), 0, 1024, False, AnyPropertyType, &t, &f, &n, &left, &d) == Success && d) {
    if (f == 8) s.assign((char*)d, n);
    XFree(d);
  }
  return s;
}
void tellWm(XWindow w, const char* type, long a = 0, long b = 0) {
  XEvent e{};
  e.xclient.type = ClientMessage;
  e.xclient.window = w;
  e.xclient.message_type = app.atom(type);
  e.xclient.format = 32;
  e.xclient.data.l[0] = a;
  e.xclient.data.l[1] = b;
  XSendEvent(app.dpy, app.root, False, SubstructureRedirectMask | SubstructureNotifyMask, &e);
}



struct Task { XWindow win = 0; string title, cls; bool active = false, hidden = false, urgent = false; long desk = 0; int app = -1; };
struct State {  // shared by the bar and the dock
  vector<Task> tasks;
  vector<DesktopApp> apps;
  long desktop = 0;
  Net net;
  Power bat;
  Sound snd;
  double light = -1;  // screen brightness, -1 if there is no control
  XWindow active = 0;
  const Task* front() const { for (auto& t : tasks) if (t.active) return &t; return nullptr; }
} state;
std::function<void()> changed;  // redraws bar and dock
std::function<void()> repoll;
std::function<void()> resound;
double readLight() {  // of the built-in screen, 0 to 1; -1 without one
  double r = -1;
  if (DIR* d = opendir("/sys/class/backlight")) {
    while (dirent* e = readdir(d)) if (e->d_name[0] != '.') {
      string b = string("/sys/class/backlight/") + e->d_name;
      double most = atof(readFile(b + "/max_brightness").c_str());
      if (most > 0) r = atof(readFile(b + "/brightness").c_str()) / most;
    }
    closedir(d);
  }
  return r;
}

App::Screen primary() { auto s = app.screens(); for (auto& x : s) if (x.primary) return x; return s[0]; }

int appOf(const string& cls, const string& name) {
  for (const string& k : {cls, name}) {
    if (k.empty()) continue;
    for (size_t i = 0; i < state.apps.size(); i++) {
      auto& a = state.apps[i];
      string stem = lower(a.id.substr(0, a.id.rfind(".desktop")));
      string bin = a.argv.empty() ? "" : lower(a.argv[0].substr(a.argv[0].rfind('/') + 1));
      if (k == stem || k == bin || k == lower(a.name)) return int(i);
    }
  }
  return -1;
}
void readTasks() {
  std::map<XWindow, bool> known;
  for (auto& t : state.tasks) known[t.win] = true;
  state.tasks.clear();
  auto act = getProp(app.root, "_NET_ACTIVE_WINDOW"), desk = getProp(app.root, "_NET_CURRENT_DESKTOP");
  state.desktop = desk.empty() ? 0 : desk[0];
  state.active = act.empty() ? 0 : XWindow(act[0]);
  for (long w : getProp(app.root, "_NET_CLIENT_LIST")) {
    Task t;
    t.win = XWindow(w);
    if (!known.count(t.win)) XSelectInput(app.dpy, t.win, PropertyChangeMask);
    t.title = getText(t.win, "_NET_WM_NAME");
    if (t.title.empty()) t.title = getText(t.win, "WM_NAME");
    XClassHint ch;
    string inst;
    if (XGetClassHint(app.dpy, t.win, &ch)) {
      inst = lower(ch.res_name ? ch.res_name : ""); t.cls = lower(ch.res_class ? ch.res_class : "");
      XFree(ch.res_name); XFree(ch.res_class);
    }
    t.active = t.win == state.active;
    t.app = appOf(t.cls, inst);
    for (long s : getProp(t.win, "_NET_WM_STATE")) {
      t.hidden |= Atom(s) == app.atom("_NET_WM_STATE_HIDDEN");
      t.urgent |= Atom(s) == app.atom("_NET_WM_STATE_DEMANDS_ATTENTION");
    }
    auto d = getProp(t.win, "_NET_WM_DESKTOP");
    if (d.empty() && t.cls.empty() && t.title.empty()) continue;  // it ended just now, and the window manager has not said so yet
    t.desk = d.empty() ? 0 : d[0];
    state.tasks.push_back(t);
  }
}
string taskName(const Task& t) {
  if (t.app >= 0) return state.apps[t.app].name;
  string n = t.cls.empty() ? t.title : t.cls;
  if (!n.empty()) n[0] = char(toupper(n[0]));
  return n;
}

// ---------------------------------------------------------------- panels that drop from the menu bar

class Flyout : public View {
 public:
  static inline std::function<void(Flyout*, const Mouse&)> outside;
  Flyout(const string& name, double lw, double lh) : View(name, lw, lh, Popup) {}
  virtual void opening() {}
  double tall = 0;  // height to open with, 0 to keep it
  void openAt(double right, bool grab = true) {  // logical, relative to the primary screen
    auto s = primary();
    opening();
    int x = std::clamp(s.x + app.px(right) - pw, s.x + app.px(8), std::max(s.x, s.x + s.w - pw - app.px(8)));
    moveResize(x, s.y + app.px(MenuH + 7), pw, tall > 0 ? app.px(tall) : ph);
    show();
    if (grab) grabInput();
  }
  void closeRequest() override { hide(); if (changed) changed(); }
  void mouse(const Mouse& m) override {
    if (m.type != Mouse::Press || Rect{0, 0, w, h}.has(m.x, m.y)) return;
    closeRequest();
    if (outside) outside(this, m);
  }
  bool key(const Key& k) override {
    if (k.sym == XK_Escape) closeRequest();
    return true;
  }
  void frame(Canvas& c) { c.glass({0, 0, w, h}, 20, Glass::Panel, true); }
  void card(Canvas& c, Rect r, double rad = 14) { c.fill(r, theme().glassLift, rad); }
};

// A question before something that ends the session
class Confirm : public Flyout {
 public:
  string title, text, verb;
  vector<string> argv;
  Confirm() : Flyout("confirm", 340, 168) {}
  void ask(const string& t, const string& s, const string& v, vector<string> a) {
    title = t; text = s; verb = v; argv = std::move(a);
    auto sc = primary();
    moveResize(sc.x + (sc.w - pw) / 2, sc.y + int((sc.h - ph) * 0.4), pw, ph);
    show();
    grabInput();
  }
  void go() { closeRequest(); launch(argv); }
  bool key(const Key& k) override { if (k.sym == XK_Return || k.sym == XK_KP_Enter) go(); else Flyout::key(k); return true; }
  void paint(Canvas& c) override {
    const Theme& t = theme();
    frame(c);
    c.text(title, {20, 22, w - 40, 26}, t.glassInk, {16, true, false, false, 0});
    c.text(text, {24, 54, w - 48, 44}, t.glassDim, {13, false, false, true, 0});
    double bw = (w - 50) / 2;
    button(c, {20, h - 52, bw, 34}, "Cancel", [this] { closeRequest(); });
    button(c, {30 + bw, h - 52, bw, 34}, verb, [this] { go(); }, Primary);
  }
};

class NetFly : public Flyout, public Networks {
 public:
  double scroll = 0;
  NetFly() : Flyout("network", 320, 380) {
    pass.secret = true;
    pass.placeholder = "Password";
    pass.onEnter = [this] { connect(asking, pass.text); };
    updated = [this] { redraw(); };
    wantPassword = [this] { focusField(&pass); };
    changed = [] { repoll(); };
  }
  void opening() override {
    status = ""; asking = ""; pass.set(""); focus = nullptr;
    refresh(true);
    fit();
    readConnections([this] {  // the tunnels are known a moment after
      fit();
      if (visible && app.px(tall) != ph) moveResize(px, py, pw, app.px(tall));
    });
  }
  int tunnels() const { int n = 0; for (auto& k : conns) n += k.tunnel(); return n; }
  double below() const { return tunnels() * 40 + 44; }
  void fit() { tall = (net.hasWifi ? 380 : 132) + below(); }
  void paint(Canvas& c) override {
    const Theme& t = theme();
    frame(c);
    // at the foot: tunnels, and the way to everything else
    double h = this->h - below(), fy = h;
    for (auto& k : conns) if (k.tunnel()) {
      c.icon("shield", {20, fy + 10, 18, 18}, k.active ? t.accent : t.glassInk);
      c.text(k.name, {48, fy, w - 124, 38}, t.glassInk, {13, k.active});
      toggle(c, {w - 60, fy, 42, 38}, k.active, [this, id = k.uuid, on = k.active] { switchTunnel(id, !on); });
      fy += 40;
    }
    button(c, {10, fy + 4, w - 20, 32}, "Network Settings…", [this] { closeRequest(); launch({"perch-settings", "network"}); });
    c.text("Network", {18, 12, 120, 28}, t.glassInk, {14, true});
    if (net.hasWifi) {
      c.text("Wi-Fi", {w - 136, 12, 66, 28}, t.glassDim, {12.5, false, false, false, 1});
      toggle(c, {w - 60, 12, 42, 28}, radio, [this] {
        radio = !radio;
        aps.clear();
        app.exec({"nmcli", "radio", "wifi", radio ? "on" : "off"}, [this](string, int) { app.timer(2500, [this] { refresh(true); changed(); }); });
      });
    }
    card(c, {10, 48, w - 20, 44});
    bool up = !wired.empty();
    c.fill({18, 56, 28, 28}, up ? t.accent : Color{t.glassInk.r, t.glassInk.g, t.glassInk.b, 0.12}, 14);
    c.icon("wired", {24, 62, 16, 16}, up ? t.onAccent : t.glassInk);
    c.text(!managed ? "Network service is not running" : up ? "Cable connected" : "Cable not connected", {56, 48, w - 76, 44}, t.glassInk);
    if (!net.hasWifi) { c.text("No Wi-Fi adapter found", {18, 96, w - 36, 28}, t.glassDim, {12.5}); return; }
    if (!radio) { c.text("Wi-Fi is off", {18, 100, w - 36, 28}, t.glassDim); return; }
    double foot = status.empty() ? 8 : 36;
    Rect list{10, 100, w - 20, h - 100 - foot};
    double total = 0;
    for (auto& a : aps) total += a.ssid == asking ? 84 : 38;
    c.clip(list);
    if (aps.empty()) c.text(scanning ? "Looking for networks…" : "No networks in range", {18, 100, w - 36, 30}, t.glassDim);
    double ry = list.y - scroll;
    for (auto& a : aps) {
      Rect r{10, ry, w - 20, 36};
      if (hovering(r)) c.fill(r, t.glassLift, 10);
      Color sig = t.glassInk;
      sig.a = 0.35 + 0.65 * a.signal / 100;
      c.icon("wifi", {20, ry + 9, 18, 18}, a.active ? t.accent : sig);
      c.text(a.ssid, {48, ry, w - 118, 36}, t.glassInk, {13, a.active});
      if (a.active) c.icon("check", {w - 42, ry + 10, 16, 16}, t.accent);
      else if (!a.sec.empty()) c.icon("lock", {w - 42, ry + 10, 15, 15}, t.glassDim);
      string id = a.ssid;
      bool act = a.active;
      zone(c, r, [this, id, act](const Mouse&) { if (act) return; status = ""; asking = ""; connect(id, ""); });
      ry += 38;
      if (a.ssid == asking) {
        field(c, {48, ry + 4, w - 158, 32}, pass);
        button(c, {w - 102, ry + 4, 82, 32}, "Connect", [this] { connect(asking, pass.text); }, Primary, !busy && !pass.text.empty());
        ry += 46;
      }
    }
    c.unclip();
    scrollbar(c, list, scroll, total);
    if (!status.empty()) c.text(status, {18, h - foot, w - 36, foot - 4}, t.glassDim, {12});
  }
};

class ControlFly : public Flyout {
 public:
  std::function<void()> openNet, lock;
  ControlFly() : Flyout("controls", 320, 100) {}
  Blue blue;
  bool hasBlue = false, choosing = false;  // choosing: the list of speakers is open
  SoundDevices devices;
  double soundHeight() const { size_t n = devices.outputs.size(); return 66 + (n > 1 ? 30 + (choosing ? double(n) * 30 + 4 : 0) : 0); }
  void fit() { if (visible && app.px(height()) != ph) moveResize(px, py, pw, app.px(height())); redraw(); }
  double height() const { return 158 + (hasBlue ? 72 : 0) + soundHeight() + 8 + (state.light >= 0 ? 74 : 0) + (state.bat.percent >= 0 ? 48 : 0); }
  void opening() override {
    hasBlue = Blue::hardware();
    choosing = false;
    devices.changed = [this] { fit(); };
    devices.read();
    repoll();
    resound();
    if (hasBlue) { blue.changed = [this] { if (visible) redraw(); }; blue.open(false); }
    tall = height();
  }
  void setSound(double v) {
    state.snd.volume = v; state.snd.muted = false;
    applySound(v, false);
    redraw();
    if (changed) changed();
  }
  void setLight(double v) {
    state.light = v;
    app.exec({"brightnessctl", "-q", "-c", "backlight", "set", std::to_string(std::max(1, int(v * 100 + 0.5))) + "%"});
    redraw();
  }
  void tile(Canvas& c, Rect r, const string& icon, const string& name, const string& sub, bool on, std::function<void()> f) {
    const Theme& t = theme();
    card(c, r, 16);
    if (hovering(r)) c.fill(r, Color{t.glassInk.r, t.glassInk.g, t.glassInk.b, 0.05}, 16);
    double cy = r.y + r.h / 2;
    c.fill({r.x + 10, cy - 16, 32, 32}, on ? t.accent : Color{t.glassInk.r, t.glassInk.g, t.glassInk.b, 0.12}, 16);
    c.icon(icon, {r.x + 17, cy - 9, 18, 18}, on ? t.onAccent : t.glassInk);
    c.text(name, {r.x + 50, cy - 18, r.w - 56, 18}, t.glassInk, {13, true});
    c.text(sub, {r.x + 50, cy, r.w - 56, 17}, t.glassDim, {11.5});
    zone(c, r, [f](const Mouse&) { f(); });
  }
  void level(Canvas& c, double y, const string& name, const string& icon, double v, bool ok, std::function<void(double)> f, std::function<void()> press, double tall = 66) {
    const Theme& t = theme();
    card(c, {12, y, w - 24, tall}, 16);
    c.text(name, {26, y + 7, 160, 20}, t.glassInk, {12.5, true});
    c.text(ok ? std::to_string(int(v * 100 + 0.5)) + "%" : "Not available", {w - 146, y + 7, 120, 20}, t.glassDim, {12, false, false, false, 1});
    iconButton(c, {20, y + 30, 28, 28}, icon, press, ok);
    if (ok) slider(c, {50, y + 30, w - 74, 28}, v, f);
  }
  void paint(Canvas& c) override {
    frame(c);
    double tw = (w - 34) / 2;
    auto& n = state.net;
    bool dark = theme().dark;
    int at = 0;
    auto next = [&](bool wide = false) { Rect r{12 + (at % 2) * (tw + 10), 12 + (at / 2) * 72.0, wide ? w - 24 : tw, 62}; at++; return r; };
    tile(c, next(), n.wired ? "wired" : n.wifi ? "wifi" : "offline", "Network", n.wired ? "Cable" : n.wifi ? "Wi-Fi" : "Offline", n.wired || n.wifi, [this] { closeRequest(); openNet(); });
    if (hasBlue) {
      string sub = blue.powered ? "On" : "Off";
      for (auto& d : blue.devices) if (d.connected) { sub = d.name; break; }
      tile(c, next(), "bluetooth", "Bluetooth", sub, blue.powered, [this] { closeRequest(); launch({"perch-settings", "bluetooth"}); });
    }
    tile(c, next(), dark ? "moon" : "sun", dark ? "Dark" : "Light", "Appearance", dark, [dark] { config::set("mode", dark ? "light" : "dark"); });
    tile(c, next(), "lock", "Lock", canLock ? "Super L" : "No password set", false, [this] { if (canLock) { closeRequest(); lock(); } });
    tile(c, next(hasBlue), "sliders", "Settings", "All settings", false, [this] { closeRequest(); launch({"perch-settings"}); });
    double y = hasBlue ? 228 : 156;
    if (state.light >= 0) { level(c, y, "Display", "sun", state.light, true, [this](double v) { setLight(v); }, [] {}); y += 74; }
    auto& s = state.snd;
    level(c, y, "Sound", s.ok && !s.muted ? "volume" : "mute", s.muted ? 0 : s.volume, s.ok, [this](double v) { setSound(v); }, [this] {
      state.snd.muted = !state.snd.muted;
      applySound(state.snd.volume, state.snd.muted);
      redraw();
      if (changed) changed();
    }, soundHeight());
    if (devices.outputs.size() > 1) {
      const Theme& t = theme();
      string now = "Choose where it comes out";
      for (auto& o : devices.outputs) if (o.current) now = o.label;
      double q = y + 64;
      Rect head{20, q, w - 40, 28};
      if (hovering(head)) c.fill(head, Color{t.glassInk.r, t.glassInk.g, t.glassInk.b, 0.07}, 9);
      c.text(now, {28, q, w - 84, 28}, t.glassInk, {12.5});
      double cx = w - 36, cy = q + 14, d = choosing ? -1 : 1;
      c.line(cx - 4, cy - 2 * d, cx, cy + 2 * d, t.glassDim, 1.6); c.line(cx, cy + 2 * d, cx + 4, cy - 2 * d, t.glassDim, 1.6);
      zone(c, head, [this](const Mouse&) { choosing = !choosing; fit(); });
      q += 32;
      if (choosing) for (auto& o : devices.outputs) {
        Rect r{20, q, w - 40, 28};
        if (hovering(r)) c.fill(r, Color{t.glassInk.r, t.glassInk.g, t.glassInk.b, 0.07}, 9);
        c.icon(o.icon, {28, q + 6, 16, 16}, o.current ? t.accent : t.glassInk);
        c.text(o.label + (o.detail.empty() || o.detail == o.label ? "" : ", " + o.detail), {52, q, w - 104, 28}, t.glassInk, {12.5, o.current});
        if (o.current) c.icon("check", {w - 44, q + 7, 14, 14}, t.accent);
        zone(c, r, [this, o](const Mouse&) { if (!o.current) { devices.use(o, false); app.timer(600, [] { resound(); }); } });
        q += 30;
      }
    }
    y += soundHeight() + 8;
    if (state.bat.percent >= 0) {
      const Theme& t = theme();
      card(c, {12, y, w - 24, 38}, 14);
      c.text("Battery", {26, y, 100, 38}, t.glassInk, {12.5, true});
      c.text(std::to_string(state.bat.percent) + "%" + (state.bat.plugged ? ", plugged in" : ""), {w - 186, y, 160, 38}, t.glassDim, {12, false, false, false, 1});
    }
  }
};

// What a click on the battery shows. It also comes by itself when the battery runs low
class PowerFly : public Flyout {
 public:
  PowerFly() : Flyout("power", 290, 170) {}
  bool low() const { return !state.bat.plugged && state.bat.percent <= 10; }
  void paint(Canvas& c) override {
    const Theme& t = theme();
    frame(c);
    auto& b = state.bat;
    c.text(low() ? "The battery is low" : "Battery", {18, 12, w - 90, 28}, t.glassInk, {14, true});
    c.text(std::to_string(b.percent) + "%", {w - 88, 12, 70, 28}, t.glassInk, {14, true, false, false, 1});
    Rect bar{18, 50, w - 36, 14};
    c.fill(bar, Color{t.glassInk.r, t.glassInk.g, t.glassInk.b, 0.14}, 7);
    c.fill({bar.x, bar.y, std::max(14.0, bar.w * b.percent / 100), 14}, low() ? rgb(0xE0483E) : rgb(0x2FB457), 7);
    c.text(low() ? "Plug in the charger. " + b.state() : b.state(), {18, 72, w - 36, 24}, t.glassInk, {13});
    if (b.health > 0) c.text("Holds " + std::to_string(b.health) + "% of what it held when it was new", {18, 94, w - 36, 22}, t.glassDim, {12});
    button(c, {10, h - 42, w - 20, 32}, "Power Settings…", [this] { closeRequest(); launch({"perch-settings", "power"}); });
  }
};

class CalendarFly : public Flyout {
 public:
  int shift = 0;
  CalendarFly() : Flyout("calendar", 296, 320) {}
  void opening() override { shift = 0; }
  void paint(Canvas& c) override {
    const Theme& t = theme();
    frame(c);
    time_t now = time(nullptr);
    tm today = *localtime(&now), first = today;
    first.tm_mday = 1; first.tm_mon += shift; first.tm_hour = 12; first.tm_isdst = -1;
    mktime(&first);
    tm last = first;
    last.tm_mon++; last.tm_mday = 0;
    mktime(&last);
    char b[64];
    strftime(b, sizeof b, "%B %Y", &first);
    c.text(b, {20, 14, 180, 28}, t.glassInk, {15, true});
    iconButton(c, {w - 78, 14, 28, 28}, "back", [this] { shift--; });
    iconButton(c, {w - 46, 14, 28, 28}, "forward", [this] { shift++; });
    double cw = (w - 28) / 7;
    const char* days[] = {"M", "T", "W", "T", "F", "S", "S"};
    for (int i = 0; i < 7; i++) c.text(days[i], {14 + i * cw, 52, cw, 22}, t.glassDim, {11.5, true, false, false, 0});
    int off = (first.tm_wday + 6) % 7;
    for (int d = 1; d <= last.tm_mday; d++) {
      int k = off + d - 1;
      Rect r{14 + (k % 7) * cw, 78 + (k / 7) * 37.0, cw, 37};
      bool is = shift == 0 && d == today.tm_mday;
      if (is) c.fill({r.x + cw / 2 - 16, r.y + 2.5, 32, 32}, t.accent, 16);
      c.text(std::to_string(d), r, is ? t.onAccent : k % 7 > 4 ? t.glassDim : t.glassInk, {13, is, false, false, 0});
    }
    wheelZone(c, {0, 0, w, h}, [this](double d) { shift += d > 0 ? 1 : -1; });
  }
};

// ---------------------------------------------------------------- app launcher

class Launchpad : public Flyout {
 public:
  vector<DesktopApp*> shown;
  TextField search;
  double scroll = 0;
  int cursor = 0, cols = 1;
  bool follow = false;
  Launchpad() : Flyout("launcher", 10, 10) {
    search.placeholder = "Search";
    search.onChange = [this] { filter(); };
    search.onEnter = [this] { start(cursor); };
  }
  void toggle_() {
    if (visible) { closeRequest(); return; }
    state.apps = installedApps();
    readTasks();
    search.set("");
    focus = &search;
    filter();
    auto s = primary();
    moveResize(s.x, s.y, s.w, s.h);
    show();
    grabInput();
  }
  void filter() {
    string q = lower(trim(search.text));
    shown.clear();
    for (auto& a : state.apps) if (q.empty() || lower(a.name).find(q) != string::npos || lower(a.comment).find(q) != string::npos) shown.push_back(&a);
    std::stable_sort(shown.begin(), shown.end(), [&](auto a, auto b) { return !q.empty() && (lower(a->name).rfind(q, 0) == 0) > (lower(b->name).rfind(q, 0) == 0); });
    cursor = 0;
    scroll = 0;
    redraw();
  }
  void start(int i) {
    if (i < 0 || i >= int(shown.size())) return;
    DesktopApp a = *shown[i];
    closeRequest();
    a.start();
  }
  bool key(const Key& k) override {
    int n = int(shown.size()), d = k.sym == XK_Down ? cols : k.sym == XK_Up ? -cols : k.sym == XK_Tab ? 1 : 0;
    if (k.sym == XK_Super_L || k.sym == XK_Super_R) return true;
    if (!d) return Flyout::key(k);
    if (n && cursor + d >= 0 && cursor + d < n) cursor += d;
    follow = true;
    return true;
  }
  void mouse(const Mouse& m) override { if (m.type == Mouse::Press) closeRequest(); }
  void paint(Canvas& c) override {
    Color white = rgb(0xFFFFFF);
    c.glass({0, 0, w, h}, 0, Glass::Scrim);
    const double cw = 132, ch = 132, sw = std::min(320.0, w - 40), top = std::max(100.0, h * 0.15);
    cols = std::clamp(int((w - 80) / cw), 1, 7);
    Rect sf{(w - sw) / 2, top - 62, sw, 38};
    c.fill(sf, rgb(0xFFFFFF, 0.16), 19);
    c.stroke(sf, rgb(0xFFFFFF, 0.24), 19);
    c.icon("search", {sf.x + 13, sf.y + 11, 16, 16}, rgb(0xFFFFFF, 0.8));
    c.text(search.text.empty() ? search.placeholder : search.text, {sf.x + 38, sf.y, sf.w - 50, sf.h}, search.text.empty() ? rgb(0xFFFFFF, 0.65) : white, {14});
    c.fill({sf.x + 38 + (search.text.empty() ? -2 : std::min(sf.w - 52, c.textWidth(search.text.substr(0, search.cursor), {14}))), sf.y + 10, 1.5, 18}, white);
    zone(c, sf, [](const Mouse&) {});
    int n = int(shown.size()), rows = (n + cols - 1) / cols;
    Rect grid{(w - cols * cw) / 2, top, cols * cw, std::floor((h - top - 30) / ch) * ch};
    if (follow) { scroll = std::min(scroll, (cursor / cols) * ch); scroll = std::max(scroll, (cursor / cols + 1) * ch - grid.h); follow = false; }
    c.clip(grid);
    scrollbar(c, grid, scroll, rows * ch);
    for (int i = 0; i < n; i++) {
      Rect r{grid.x + (i % cols) * cw, grid.y + (i / cols) * ch - scroll, cw, ch};
      if (r.y + ch < grid.y || r.y > grid.y + grid.h) continue;
      bool hot = hovering(r);
      if (hot || (i == cursor && !search.text.empty())) c.fill(r.inset(8, 4), rgb(0xFFFFFF, hot ? 0.13 : 0.18), 20);
      drawAppIcon(c, shown[i]->icon, shown[i]->name, {r.x + cw / 2 - 36, r.y + 14, 72, 72});
      c.text(shown[i]->name, {r.x + 10, r.y + 92, cw - 20, 24}, white, {13, true, false, false, 0});
      zone(c, r.inset(8, 4), [this, i](const Mouse&) { start(i); });
    }
    if (!n) c.text("No app matches “" + search.text + "”", {0, top + 20, w, 30}, white, {14, false, false, false, 0});
    c.unclip();
  }
};

// ---------------------------------------------------------------- dock

class Dock : public View {
 public:
  struct Item { int app; string id; double x = 0, size = 0; string key = "", name = "", icon = ""; bool gone = false; };  // key: what stays the same while programs come and go
  vector<Item> items;  // app -1 trash, -2 launcher, below that an unknown program (window index)
  Launchpad* pad;
  double zoom = 0, slide = 0, lastX = 0;
  int hot = -1;
  struct Launch { long long since; size_t windows; };  // when it was asked for, and how many windows it had then
  std::map<string, Launch> launching;
  std::map<string, double> grown;  // icons that come or go: 0 no room yet, 1 in place
  std::map<string, double> high;   // how far up a bouncing icon is
  bool built = false;
  bool trashFull = false;
  vector<XRectangle> shape;
  // Dragging an icon to another place. The others make room, sliding there by the distances in offset.
  struct { bool down = false, moving = false; Item item{}; double from = 0, at = 0, lift = 0; } grab;
  bool stale = false;
  std::map<int, double> offset;
  double cellW = 0, firstX = 0;
  std::map<XWindow, string> spots;

  explicit Dock(Launchpad* p) : View("Dock", 100, DockRoom, View::Dock), pad(p) { place(); show(); }
  static bool autohide() { return config::get("dock") == "hide"; }
  void place() {
    auto s = primary();
    int H = app.px(DockRoom);
    moveResize(s.x, s.y + s.h - H, s.w, H);
    int room = autohide() ? 0 : app.px(DockH + DockGap + 4);
    long st[12] = {0, 0, 0, DisplayHeight(app.dpy, app.screen) - (s.y + s.h) + room, 0, 0, 0, 0, 0, 0, s.x, s.x + s.w - 1};
    XChangeProperty(app.dpy, xid, app.atom("_NET_WM_STRUT_PARTIAL"), XA_CARDINAL, 32, PropModeReplace, (unsigned char*)st, 12);
  }
  static vector<string> pinned() {
    vector<string> v;
    for (auto& s : split(config::get("pinned", "perch-files.desktop,firefox.desktop,perch-term.desktop,perch-edit.desktop,perch-monitor.desktop,perch-settings.desktop"), ','))
      if (!trim(s).empty()) v.push_back(trim(s));
    return v;
  }
  static void pin(const string& id, bool on) {
    auto v = pinned();
    v.erase(std::remove(v.begin(), v.end(), id), v.end());
    if (on) v.push_back(id);
    string s;
    for (auto& p : v) s += (s.empty() ? "" : ",") + p;
    config::set("pinned", s.empty() ? "," : s);
  }
  vector<const Task*> windowsOf(const Item& it) const {
    vector<const Task*> v;
    for (size_t i = 0; i < state.tasks.size(); i++)
      if (it.app >= 0 ? state.tasks[i].app == it.app : it.app == -10 - int(i)) v.push_back(&state.tasks[i]);
    return v;
  }
  void slot(int app, size_t to) {  // moves an icon among the programs; the first item is the launcher, the last the trash
    size_t i = 0;
    while (i < items.size() && items[i].app != app) i++;
    if (i >= items.size() || i == to) return;
    Item it = items[i];
    items.erase(items.begin() + long(i));
    items.insert(items.begin() + long(to), it);
    for (size_t k = std::min(i, to); k <= std::max(i, to); k++) if (k != to) offset[items[k].app] += i < to ? cellW : -cellW;
  }
  void drop() {
    vector<string> before = pinned(), after;
    auto was = [&](const string& id) { return std::find(before.begin(), before.end(), id) != before.end(); };
    for (auto& i : items) if (i.app >= 0 && (was(i.id) || i.app == grab.item.app)) after.push_back(i.id);
    for (auto& id : before) if (std::find(after.begin(), after.end(), id) == after.end()) after.push_back(id);  // not installed at the moment
    string s;
    for (auto& p : after) s += (s.empty() ? "" : ",") + p;
    offset[grab.item.app] = grab.at - firstX - cellW * double(std::find_if(items.begin(), items.end(), [&](auto& i) { return i.app == grab.item.app; }) - items.begin()) - cellW / 2;
    config::set("pinned", s);
  }
  void rebuild() {
    if (grab.down) { stale = true; return; }
    std::map<string, double> still;  // the numbers of programs may change
    for (auto& i : items) if (offset.count(i.app) && !i.id.empty()) still[i.id] = offset[i.app];
    vector<Item> before = std::move(items);
    items.clear();
    items.push_back({-2, "launcher"});
    auto add = [&](int a) { for (auto& i : items) if (i.app == a) return; items.push_back({a, a >= 0 ? state.apps[a].id : ""}); };
    for (auto& p : pinned()) for (size_t i = 0; i < state.apps.size(); i++) if (state.apps[i].id == p) add(int(i));
    for (size_t i = 0; i < state.tasks.size(); i++) add(state.tasks[i].app >= 0 ? state.tasks[i].app : -10 - int(i));
    for (auto l = launching.begin(); l != launching.end();) {  // there from the click on, not only once the window is
      int a = -1;
      for (size_t i = 0; i < state.apps.size(); i++) if (state.apps[i].id == l->first) a = int(i);
      if (a < 0) { l = launching.erase(l); continue; }
      add(a);
      size_t n = 0;
      for (auto& t : state.tasks) n += t.app == a;
      if (n > l->second.windows) l = launching.erase(l); else ++l;
    }
    items.push_back({-1, "trash"});
    for (auto& it : items) {
      auto w = windowsOf(it);
      it.key = !it.id.empty() ? it.id : w.empty() ? "?" : "window " + std::to_string(w[0]->win);
      if (it.app >= 0) { it.name = state.apps[it.app].name; it.icon = state.apps[it.app].icon; }
      else if (it.app <= -10 && !w.empty()) { it.name = taskName(*w[0]); it.icon = w[0]->cls; }
      bool was = false;
      for (auto& o : before) was |= o.key == it.key;
      if (!was && built) grown[it.key] = 0;
    }
    // Icons that leave shrink where they were
    for (size_t i = 0; i < before.size(); i++) {
      auto& o = before[i];
      bool here = false;
      for (auto& it : items) here |= it.key == o.key;
      if (here || (o.gone && !grown.count(o.key))) continue;
      if (!o.gone) grown.try_emplace(o.key, 1);
      o.gone = true; o.app = -1000000 - int(i);
      size_t at = items.size() - 1;
      for (size_t k = i; k--;) { bool hit = false; for (size_t j = 0; j < items.size(); j++) if (items[j].key == before[k].key) { at = j + 1; hit = true; } if (hit) break; }
      items.insert(items.begin() + long(std::min(at, items.size() - 1)), o);
    }
    built = true;
    offset.clear();
    for (auto& it : items) if (still.count(it.id)) offset[it.app] = still[it.id];
    redraw();
  }
  // Somebody asked for a program: the dock shows it at once
  void starting(const string& program) {
    int a = appOf(lower(program), "");
    if (a < 0) return;
    auto l = launching.find(state.apps[a].id);
    if (l != launching.end() && now() - l->second.since < 1500) return;
    size_t n = 0;
    for (auto& t : state.tasks) n += t.app == a;
    launching[state.apps[a].id] = {now(), n};
    rebuild();
  }
  void checkTrash() {
    bool full = false;
    if (DIR* d = opendir((home() + "/.local/share/Trash/files").c_str())) {
      while (dirent* e = readdir(d)) full |= strcmp(e->d_name, ".") && strcmp(e->d_name, "..");
      closedir(d);
    }
    if (full != trashFull) { trashFull = full; redraw(); }
  }
  string label(const Item& it) const {
    if (it.app == -2) return "Apps";
    if (it.app == -1) return "Trash";
    if (it.app >= 0) return state.apps[it.app].name;
    auto w = windowsOf(it);
    return w.empty() ? "" : taskName(*w[0]);
  }
  void startApp(const Item& it) {
    if (it.app < 0) return;
    launching[it.id] = {now(), windowsOf(it).size()};
    state.apps[it.app].start();
    redraw();
  }
  static long long now() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000LL + t.tv_nsec / 1000000; }
  void click(size_t i, const Mouse& m) {
    if (i >= items.size() || items[i].gone) return;
    Item it = items[i];
    auto wins = windowsOf(it);
    if (m.button == 3) return context(it, wins, m);
    if (it.app == -2) return pad->toggle_();
    if (it.app == -1) return launch({"perch-files", home() + "/.local/share/Trash/files"});
    if (wins.empty() || m.button == 2) return startApp(it);
    for (size_t k = 0; k < wins.size(); k++)
      if (wins[k]->active) {
        if (wins.size() == 1) tellWm(wins[0]->win, "WM_CHANGE_STATE", IconicState);
        else tellWm(wins[(k + 1) % wins.size()]->win, "_NET_ACTIVE_WINDOW", 2);
        return;
      }
    const Task* best = wins.back();
    for (auto w : wins) if (!w->hidden && w->desk == state.desktop) best = w;
    tellWm(best->win, "_NET_ACTIVE_WINDOW", 2);
  }
  void context(const Item& it, const vector<const Task*>& wins, const Mouse& m) {
    vector<MenuItem> v;
    if (it.app == -2) v = {{"Show Apps", [this] { pad->toggle_(); }}};
    else if (it.app == -1) v = {{"Open Trash", [] { launch({"perch-files", home() + "/.local/share/Trash/files"}); }}};
    else {
      for (auto w : wins) {
        XWindow id = w->win;
        string t = w->title;
        if (t.size() > 48) { size_t n = 0; while (n < 44) n = nextChar(t, n); t = t.substr(0, n) + "…"; }
        v.push_back({t, [id] { tellWm(id, "_NET_ACTIVE_WINDOW", 2); }, true, w->active});
      }
      if (!v.empty()) v.push_back({"", nullptr});
      if (it.app >= 0) {
        v.push_back({"New Window", [this, it] { startApp(it); }});
        auto p = pinned();
        bool in = std::find(p.begin(), p.end(), it.id) != p.end();
        string id = it.id;
        v.push_back({"Keep in Dock", [id, in] { pin(id, !in); }, true, in});
      }
      if (!wins.empty()) {
        vector<XWindow> ids;
        for (auto w : wins) ids.push_back(w->win);
        v.push_back({wins.size() > 1 ? "Close All Windows" : "Close Window", [ids] { for (auto w : ids) tellWm(w, "_NET_CLOSE_WINDOW"); }});
      }
    }
    double mh = 12;
    for (auto& i : v) mh += i.label.empty() ? 11 : 27;
    auto s = primary();
    app.menu(m.rootX - app.px(30), s.y + s.h - app.px(DockH + DockGap + 14 + mh), v);
  }
  void mouse(const Mouse& m) override {
    if (m.type == Mouse::Move) lastX = m.x;
    if (m.type != Mouse::Release || m.button != 1 || !grab.down) return;
    bool moved = grab.moving;
    if (moved) drop();
    grab.down = grab.moving = false;
    if (stale || moved) { stale = false; app.later([] { readTasks(); }); app.later([this] { rebuild(); }); }
    if (!moved) for (size_t i = 0; i < items.size(); i++) if (items[i].app == grab.item.app) { click(i, m); break; }
    redraw();
  }
  void press(size_t i, const Mouse& m) {
    if (m.button != 1) return click(i, m);
    if (i >= items.size() || items[i].gone) return;
    grab.down = true; grab.moving = false; grab.item = items[i]; grab.from = grab.at = m.x;
  }
  void drag(const Mouse& m) {
    if (!grab.down || grab.item.app < 0) return;
    grab.at = lastX = m.x;
    if (!grab.moving && std::abs(m.x - grab.from) < 6) return;
    grab.moving = true;
    int last = 0;
    for (size_t i = 0; i < items.size(); i++) if (items[i].app >= 0) last = int(i);
    if (last > 0) slot(grab.item.app, size_t(std::clamp(int((m.x - firstX) / cellW), 1, last)));
    redraw();
  }
  void closeRequest() override {}
  void setShape(vector<XRectangle> r) {
    if (r.size() == shape.size() && !memcmp(r.data(), shape.data(), r.size() * sizeof(XRectangle))) return;
    shape = r;
    XShapeCombineRectangles(app.dpy, xid, ShapeInput, 0, 0, r.data(), int(r.size()), ShapeSet, Unsorted);
  }
  void paint(Canvas& c) override {
    const Theme& t = theme();
    bool rich = app.composited && config::get("magnify", "on") != "off";
    double target = mouseIn && rich && !grab.moving ? 1 : 0;
    zoom = approach(zoom, target, 0.22);
    grab.lift = approach(grab.lift, grab.moving ? 1 : 0, 0.25);
    if (grab.lift != (grab.moving ? 1 : 0)) animate();
    for (auto o = offset.begin(); o != offset.end();) { o->second = approach(o->second, 0, 0.22); if (std::abs(o->second) < 0.3) o = offset.erase(o); else { ++o; animate(); } }
    double hide = autohide() && !mouseIn && !grab.down && launching.empty() ? 1 : 0;
    slide = approach(slide, hide, 0.18);
    if (zoom != target || slide != hide) animate();
    if (mouseIn) lastX = mx;
    for (size_t i = 0; i < items.size(); i++) {
      auto g = grown.find(items[i].key);
      if (g == grown.end()) continue;
      double to = items[i].gone ? 0 : 1;
      g->second = approach(g->second, to, 0.12);
      if (std::abs(g->second - to) > 0.004) { animate(); continue; }
      grown.erase(g);
      if (items[i].gone) items.erase(items.begin() + long(i--));
    }
    size_t n = items.size();
    auto part = [&](size_t i) { auto g = grown.find(items[i].key); return g == grown.end() ? 1.0 : g->second; };
    const double gap = 10, pad = 10, sep = 14, base = std::min(DockIcon, (w - 60) / double(std::max<size_t>(1, n)) - gap);
    auto widthAll = [&](auto size) { double s = 2 * pad + sep; for (size_t i = 0; i < n; i++) s += (size(i) + gap) * part(i); return s; };
    // Sizes come from where the pointer is over the resting dock, so nothing jitters
    double bw = widthAll([&](size_t) { return base; }), bx = (w - bw) / 2;
    vector<double> size(n), centre(n);
    double x = bx + pad, under = 0;
    cellW = base + gap; firstX = x;
    double at = -1;
    for (size_t i = 0; i < n; i++) {
      if (i == n - 1) x += sep;
      double cell = (base + gap) * part(i);
      centre[i] = x + cell / 2;
      double d = std::abs(lastX - centre[i]) / 130;
      size[i] = base + (d < 1 ? 24 * zoom * std::pow(std::cos(d * M_PI / 2), 2) : 0);
      if (at < 0 && lastX < x + cell) { at = double(i) + std::clamp((lastX - x) / std::max(0.01, cell), 0.0, 1.0); }
      x += cell;
    }
    if (at < 0) at = double(n);
    for (size_t i = 0; i < n; i++) under += (size[i] + gap) * part(i) * std::clamp(at - double(i), 0.0, 1.0);
    double full = widthAll([&](size_t i) { return size[i]; });
    double anchor = std::clamp(lastX, bx + pad, bx + bw - pad);
    double left = anchor - under - pad - (at >= double(n - 1) ? sep : 0);
    left = bx + (left - bx) * zoom;
    double top = h - DockGap - DockH + slide * (DockH + DockGap + 6);
    Rect pill{left, top, full, DockH};
    c.glass(pill, 22, Glass::Dock, true);
    hot = -1;
    x = left + pad;
    for (size_t i = 0; i < n; i++) {
      if (i == n - 1) { c.fill({x + sep / 2 - 0.5, top + 13, 1, DockH - 26}, t.dark ? rgb(0xFFFFFF, 0.22) : rgb(0x000000, 0.16)); x += sep; }
      Item& it = items[i];
      const double slotX = x;
      bool held = grab.moving && it.app == grab.item.app;
      if (held) x = std::clamp(grab.at - (size[i] + gap) / 2, left, left + full - size[i] - gap);
      else if (auto o = offset.find(it.app); o != offset.end()) x += o->second;
      const double p = part(i), room = (size[i] + gap) * p;
      double s = size[i] * p, y = top + DockH - 11 - s - (it.app == grab.item.app ? 9 * grab.lift : 0);
      if (p < 1) y = top + (DockH - s) / 2 - 1 + (DockH - 11 - size[i] - (DockH - size[i]) / 2 + 1) * p;  // grows out of the middle of the glass
      auto l = launching.find(it.id);
      bool starts = l != launching.end();
      if (starts) {
        double e = double(now() - l->second.since);
        if (e > 20000) { launching.erase(l); starts = false; app.later([this] { rebuild(); }); }
        else {
          high[it.id] = std::abs(std::sin(e / 390.0 * M_PI / 2)) * 20 * std::min(1.0, e / 60);
          animate();
        }
      }
      if (auto up = high.find(it.id); up != high.end()) {  // the window is there: it comes down softly
        if (!starts) { up->second = approach(up->second, 0, 0.2); animate(); }
        y -= up->second;
        if (up->second < 0.1 && !starts) high.erase(up);
      }
      Rect cell{x, top - (zoom > 0 ? 26 : 0), room, DockH + DockGap + 26};
      Rect ir{x + gap / 2 * p, y, s, s};
      if (mouseIn && !grab.moving && !it.gone && cell.has(mx, my)) hot = int(i);
      if (s >= 2) {
        bool down = grab.down && !grab.moving && it.app == grab.item.app;  // answers to the finger at once
        if (p < 1 || down) c.beginFade();
        if (it.app == -2) c.icon("perch-launcher", ir, {});
        else if (it.app == -1) c.icon(trashFull ? "perch-trash-full" : "perch-trash", ir, {});
        else drawAppIcon(c, it.icon, it.name, ir);
        if (p < 1 || down) c.endFade(down ? 0.55 : std::min(1.0, p * 1.3));
      }
      auto wins = windowsOf(it);
      if (!wins.empty()) {
        bool urgent = false;
        for (auto k : wins) urgent |= k->urgent;
        Color dot = urgent ? t.warn : t.dark ? rgb(0xFFFFFF, 0.85) : rgb(0x16161B, 0.70);
        c.fill({x + room / 2 - 2, top + DockH - 7, 4, 4}, dot, 2);
      } else if (starts) {  // a light runs to and fro where the dot will be
        double f = (std::sin(double(now() - launching[it.id].since) / 240) + 1) / 2, wide = 20;
        c.fill({x + room / 2 - wide / 2, top + DockH - 7, wide, 4}, Color{t.glassInk.r, t.glassInk.g, t.glassInk.b, 0.14}, 2);
        c.fill({x + room / 2 - wide / 2 + f * (wide - 8), top + DockH - 7, 8, 4}, t.glassInk, 2);
      }
      zone(c, cell, [this, i](const Mouse& m) { press(i, m); }, [this](const Mouse& m) { drag(m); });
      if (zoom == 0 && !grab.down && offset.empty() && grown.empty() && !starts) for (auto k : wins) {  // windows shrink to here
        long g[4] = {px + app.px(ir.x), py + app.px(ir.y), app.px(s), app.px(s)};
        string now((char*)g, sizeof g);
        auto& sent = spots[k->win];
        if (sent != now) { sent = now; XChangeProperty(app.dpy, k->win, app.atom("_NET_WM_ICON_GEOMETRY"), XA_CARDINAL, 32, PropModeReplace, (unsigned char*)g, 4); }
      }
      it.x = x; it.size = s;
      x = slotX + room;
    }
    if (hot >= 0 && app.composited && slide < 0.1) {
      string s = label(items[hot]);
      double tw = c.textWidth(s, {12.5, true}) + 26;
      Rect r{std::clamp(items[hot].x + (items[hot].size + gap) / 2 - tw / 2, 4.0, w - tw - 4), top + DockH - 11 - DockIcon - 24 * zoom - 44, tw, 28};
      c.glass(r, 14, Glass::Panel, true);
      c.text(s, r, t.glassInk, {12.5, true, false, false, 0});
    }
    double up = zoom > 0.02 ? 26 : 0;
    if (slide > 0.9) setShape({{short(app.px(bx)), short(ph - app.px(3)), (unsigned short)app.px(bw), (unsigned short)app.px(3)}});
    else setShape({{short(app.px(left)), short(app.px(top - up)), (unsigned short)app.px(full), (unsigned short)app.px(h - top + up)}});
  }
};

// ---------------------------------------------------------------- menu bar

class Bar : public View {
 public:
  double deskAt = -1;  // the workspace mark, on its way
  Launchpad* pad;
  Confirm confirm;
  NetFly net;
  ControlFly controls;
  CalendarFly calendar;
  PowerFly power;
  bool warnPower = false, warned = false;  // the battery flyout is due, came by itself
  struct Hit { Rect r; int menu; Flyout* fly; };  // what a press on the bar opens
  vector<Hit> hits;
  int openMenu = -1;
  int menuSerial = 0;

  explicit Bar(Launchpad* p) : View("Menu bar", 100, MenuH, View::Dock), pad(p) {
    controls.openNet = [this] { toggle_(&net); };
    controls.lock = [] { launch({"perch-session", "--lock"}); };
    Flyout::outside = [this](Flyout* from, const Mouse& m) {  // a click on another part of the bar goes straight there
      double x = (m.rootX - px) / app.scale, y = (m.rootY - py) / app.scale;
      for (auto& h : hits) if (h.r.has(x, y) && h.fly != from) { if (h.fly) toggle_(h.fly); else showMenu(h.menu); return; }
    };
    place();
    show();
  }
  void place() {
    auto s = primary();
    int H = app.px(MenuH);
    moveResize(s.x, s.y, s.w, H);
    long st[12] = {0, 0, s.y + H, 0, 0, 0, 0, 0, s.x, s.x + s.w - 1, 0, 0};
    XChangeProperty(app.dpy, xid, app.atom("_NET_WM_STRUT_PARTIAL"), XA_CARDINAL, 32, PropModeReplace, (unsigned char*)st, 12);
  }
  void closeRequest() override {}
  void toggle_(Flyout* f) {
    warned = false;
    if (f->visible) return f->closeRequest();
    for (auto& h : hits) if (h.fly == f) { f->openAt(h.r.x + h.r.w + 4); redraw(); return; }
    f->openAt(w - 8);
  }

  static void end(const string& what) { launch(what == "suspend" ? vector<string>{"systemctl", what} : vector<string>{"perch-session", "--" + what}); }
  vector<MenuItem> systemMenu() {
    return {{"About This Computer", [] { launch({"perch-settings", "about"}); }}, {"", nullptr},
            {"Settings…", [] { launch({"perch-settings"}); }, true, false, "Super I"}, {"Software Update…", [] { launch({"perch-settings", "updates"}); }},
            {"Apps…", [this] { pad->toggle_(); }, true, false, "Super"}, {"", nullptr},
            {"Lock Screen", [] { launch({"perch-session", "--lock"}); }, canLock, false, "Super L"},
            {"Sleep", [] { end("suspend"); }, Power::canSleep()}, {"", nullptr},
            {"Restart…", [this] { confirm.ask("Restart now?", "Unsaved work in open windows will be lost.", "Restart", {"perch-session", "--reboot"}); }},
            {"Shut Down…", [this] { confirm.ask("Shut down now?", "Unsaved work in open windows will be lost.", "Shut Down", {"perch-session", "--poweroff"}); }},
            {"Log Out…", [this] { confirm.ask("Log out now?", "Unsaved work in open windows will be lost.", "Log Out", {"perch-session", "--logout"}); }}};
  }
  // Menus come from the window in front. Programs that publish none get a plain Window menu.
  vector<AppMenu> frontMenus() {
    vector<AppMenu> v;
    const Task* f = state.front();
    if (!f) {
      auto go = [](const char* n, const string& p) { return MenuItem{n, [p] { launch({"perch-files", p}); }}; };
      v.push_back({"Go", {go("Home", home()), go("Desktop", home() + "/Desktop"), go("Documents", home() + "/Documents"), go("Downloads", home() + "/Downloads"),
                          go("Pictures", home() + "/Pictures"), {"", nullptr}, {"Terminal", [] { launch({"perch-term"}); }, true, false, "Super T"}}});
      return v;
    }
    XWindow id = f->win;
    int menu = -1, item = 0;
    for (auto& l : split(getText(id, "_PERCH_MENUS"), '\n')) {
      auto p = split(l, '\t');
      if (p[0] == "M" && p.size() > 1) { menu++; item = 0; v.push_back({p[1], {}}); }
      else if (menu < 0) continue;
      else if (p[0] == "S") { v.back().items.push_back({"", nullptr}); item++; }
      else if (p[0] == "I" && p.size() > 3) {
        v.back().items.push_back({p[1], [id, menu, item] {
          XEvent e{};
          e.xclient.type = ClientMessage; e.xclient.window = id; e.xclient.format = 32;
          e.xclient.message_type = app.atom("_PERCH_MENU_PICK");
          e.xclient.data.l[0] = menu; e.xclient.data.l[1] = item;
          XSendEvent(app.dpy, id, False, NoEventMask, &e);
        }, p[3][0] == '1', p[3].size() > 1 && p[3][1] == '1', p[2]});
        item++;
      }
    }
    vector<MenuItem> win{{"Minimize", [id] { tellWm(id, "WM_CHANGE_STATE", IconicState); }, true, false, "Super Down"},
                         {"Zoom", [id] { tellWm(id, "_NET_WM_STATE", 2, long(app.atom("_NET_WM_STATE_MAXIMIZED_VERT"))); }, true, false, "Super Up"}, {"", nullptr}};
    if (app.screens().size() > 1) { win.push_back({"Move to Next Display", [id] { tellWm(id, "_PERCH_NEXT_DISPLAY", 1); }, true, false, "Super Shift Right"}); win.push_back({"", nullptr}); }
    for (int i = 0; i < 4; i++) win.push_back({"Move to Workspace " + std::to_string(i + 1), [id, i] { tellWm(id, "_NET_WM_DESKTOP", i); }, i != state.desktop, i == state.desktop});
    win.push_back({"", nullptr});
    for (auto& k : state.tasks) {
      XWindow o = k.win;
      win.push_back({k.title.size() > 60 ? k.title.substr(0, nextChar(k.title, 55)) + "…" : k.title, [o] { tellWm(o, "_NET_ACTIVE_WINDOW", 2); }, true, k.active});
    }
    win.push_back({"", nullptr});
    win.push_back({"Close Window", [id] { tellWm(id, "_NET_CLOSE_WINDOW"); }, true, false, "Super Q"});
    v.push_back({"Window", win});
    return v;
  }
  void showMenu(int i) {
    vector<MenuItem> items;
    if (!i) items = systemMenu();
    else { auto m = frontMenus(); if (i > int(m.size())) return; items = m[i - 1].items; }
    for (auto& h : hits) if (!h.fly && h.menu == i) {
      openMenu = i;
      int serial = ++menuSerial;
      auto s = primary();
      app.menu(s.x + app.px(h.r.x), s.y + app.px(MenuH + 4), items, [this, i](const Mouse& m) {
        double x = (m.rootX - px) / app.scale, y = (m.rootY - py) / app.scale;
        for (auto& k : hits) if (k.r.has(x, y)) {  // slide along the bar to look through the menus
          if (!k.fly && k.menu == i) return m.type == Mouse::Press;
          if (!k.fly) { int n = k.menu; app.later([this, n] { showMenu(n); }); return true; }
          if (m.type == Mouse::Press) { Flyout* f = k.fly; app.later([this, f] { toggle_(f); }); return true; }
        }
        return false;
      }, [this, serial] { if (serial == menuSerial) openMenu = -1; redraw(); });
      redraw();
      return;
    }
  }
  void paint(Canvas& c) override {
    const Theme& t = theme();
    c.glass({0, 0, w, h}, 0, Glass::Bar);
    bool plain = !app.composited || config::get("transparency") == "off";
    bool white = t.dark || (!plain && wallpaperDark(config::get("wallpaper", "tide")));
    Color ink = white ? rgb(0xFFFFFF) : rgb(0x101014), faint = ink;
    faint.a = 0.45;
    Color lift = white ? rgb(0xFFFFFF, 0.20) : rgb(0x000000, 0.10);
    hits.clear();
    // left: system menu, name of the program in front, its menus
    double x = 8;
    auto title = [&](int i, const string& s, bool bold) {
      Rect r{x, 3, s.empty() ? 38 : c.textWidth(s, {13, bold}) + 20, h - 6};
      if (openMenu == i) c.fill(r, lift, 7);
      if (s.empty()) c.icon("bird", {r.x + 10, r.y + 3, 18, 18}, ink); else c.text(s, r, ink, {13, bold, false, false, 0});
      hits.push_back({{r.x, 0, r.w, h}, i, nullptr});
      zone(c, {r.x, 0, r.w, h}, [this, i](const Mouse&) { showMenu(i); });
      x += r.w;
    };
    title(0, "", false);
    const Task* f = state.front();
    string name = f ? taskName(*f) : "Desktop";
    x += 10;
    x += c.text(name, {x, 0, w * 0.25, h}, ink, {13, true}) + 8;
    auto menus = frontMenus();
    for (size_t i = 0; i < menus.size() && x < w * 0.6; i++) title(int(i) + 1, menus[i].title, false);

    // right: clock, control centre, network, battery, workspaces
    x = w - 8;
    auto item = [&](double iw, Flyout* fly, auto draw) {
      x -= iw;
      Rect r{x, 3, iw, h - 6};
      if (fly->visible) c.fill(r, lift, 7);
      draw(r);
      hits.push_back({{x, 0, iw, h}, -1, fly});
      zone(c, {x, 0, iw, h}, [this, fly](const Mouse&) { toggle_(fly); });
    };
    time_t now = time(nullptr);
    char b[64];
    tm lt = *localtime(&now);
    strftime(b, sizeof b, config::get("clock") == "12" ? "%a %-d %b  %-I:%M %p" : "%a %-d %b  %H:%M", &lt);
    item(c.textWidth(b, {13, true}) + 20, &calendar, [&](Rect r) { c.text(b, r, ink, {13, true, false, false, 0}); });
    item(34, &controls, [&](Rect r) { c.icon("controls", {r.x + 8, r.y + 3, 18, 18}, ink); });
    wheelZone(c, {x, 0, 34, h}, [this](double d) { if (state.snd.ok) controls.setSound(std::clamp(state.snd.volume - d * 0.05, 0.0, 1.0)); });
    auto& n = state.net;
    item(34, &net, [&](Rect r) { c.icon(n.wired ? "wired" : n.wifi ? "wifi" : "offline", {r.x + 8, r.y + 3, 18, 18}, n.wired || n.wifi ? ink : faint);
      if (n.tunnel) { c.erase({r.x + 18, r.y + 11, 12, 13}); c.icon("shield", {r.x + 18.5, r.y + 11.5, 11, 11}, ink); }
    });
    if (state.bat.percent >= 0) {
      string s = std::to_string(state.bat.percent) + "%";
      item(c.textWidth(s, {12.5}) + 46, &power, [&](Rect r) {
        Color k = state.bat.percent <= 12 && !state.bat.plugged ? rgb(0xFF6A5E) : ink;
        c.text(s, {r.x + 8, r.y, r.w, r.h}, k, {12.5});
        Rect i{r.x + r.w - 32, r.y + 1, 22, 22};
        c.icon("battery", i, k);
        c.fill({i.x + 4.2, i.y + 8.3, 11.4 * state.bat.percent / 100, 5.4}, k, 1);
        if (state.bat.plugged) c.icon("bolt", {i.x + 3.5, i.y + 4, 13, 14}, (state.bat.percent < 60) == white ? rgb(0xFFFFFF) : rgb(0x101014));
      });
    }
    x -= 4 * 16 + 12;
    // The mark of the workspace glides to the next one, and stretches on its way
    if (deskAt < 0) deskAt = state.desktop;
    deskAt = approach(deskAt, state.desktop, 0.13);
    double way = std::abs(deskAt - state.desktop);
    if (way > 0) animate();
    for (int i = 0; i < 4; i++) {
      bool used = false;
      for (auto& k : state.tasks) used |= k.desk == i;
      Rect cell{x + i * 16.0, 0, 16, h};
      Rect d{cell.x + 5, h / 2 - 3, 6, 6};
      if (used) c.fill(d, faint, 3); else c.stroke(d, faint, 3);
      zone(c, cell, [i](const Mouse&) { tellWm(app.root, "_NET_CURRENT_DESKTOP", i); });
    }
    double wide = 8 + 12 * std::min(1.0, way);
    c.fill({x + deskAt * 16 + 8 - wide / 2, h / 2 - 4, wide, 8}, ink, 4);
  }
};
}  // namespace

int main() {
  if (!app.open("perch-panel")) return 1;
  XSelectInput(app.dpy, app.root, PropertyChangeMask | StructureNotifyMask);
  state.apps = installedApps();
  readTasks();
  Launchpad pad;
  Dock dock(&pad);
  Bar bar(&pad);
  changed = [&] { bar.redraw(); dock.redraw(); };
  // Runs every few seconds: redraw only what is new, an idle desktop must cost nothing
  repoll = [&] {
    Net n = readNet();
    Power b = Power::read();
    if (n != state.net || b != state.bat) bar.redraw();
    bool worse = !b.plugged && b.battery() && state.bat.battery() && !state.bat.plugged;
    for (int mark : {10, 5}) if (worse && b.percent <= mark && state.bat.percent > mark && !bar.power.visible) bar.warnPower = true;
    // Before it is empty the computer sleeps, which takes a hundredth of the power; what is open stays open
    if (worse && b.percent <= 3 && state.bat.percent > 3 && Power::canSleep()) launch({"systemctl", "suspend"});
    state.net = n;
    state.bat = b;
    if (bar.power.visible) { if (b.plugged && bar.warned) bar.power.closeRequest(); else bar.power.redraw(); }
    if (bar.warnPower) { bar.warnPower = false; bar.warned = true; bar.power.openAt(bar.w - 60, false); app.timer(15000, [&] { if (bar.warned) { bar.warned = false; bar.power.closeRequest(); } }); }
    state.light = readLight();
    dock.checkTrash();
  };
  // Asking for the volume starts a program, so only when somebody looks or has changed it
  resound = [&] {
    readSound([&](Sound s) { if (bar.controls.captured || s == state.snd) return; state.snd = s; bar.redraw(); if (bar.controls.visible) bar.controls.redraw(); });
  };
  auto lockable = [&] { hasPassword([](bool yes) { canLock = yes; }); };
  lockable();
  dock.rebuild();
  repoll();
  resound();
  restoreSound();
  if (config::get("sounddelays") != "gone") app.timer(9000, [] {
    static SoundDevices d;
    d.read([] { if (d.ready) { d.clearDelays(); config::set("sounddelays", "gone"); } });
  });
  app.timer(8000, [] { resound(); });
  bool pending = false;
  auto refresh = [&] {
    if (pending) return;
    pending = true;
    app.later([&] { pending = false; readTasks(); dock.rebuild(); bar.redraw(); });
  };
  app.filter = [&](XEvent& e) {
    if (e.type == PropertyNotify) {
      Atom a = e.xproperty.atom;
      if (e.xproperty.window == app.root) {
        if (a == app.atom("_NET_CLIENT_LIST") || a == app.atom("_NET_ACTIVE_WINDOW") || a == app.atom("_NET_CURRENT_DESKTOP")) refresh();
      } else if (a == app.atom("_NET_WM_NAME") || a == app.atom("_NET_WM_STATE") || a == app.atom("_NET_WM_DESKTOP") || a == XA_WM_NAME || a == XA_WM_CLASS) refresh();
      else if (a == app.atom("_PERCH_MENUS")) bar.redraw();
      return false;
    }
    if (e.type == ClientMessage && e.xclient.message_type == app.atom("_PERCH_LAUNCH")) {
      if (char* n = XGetAtomName(app.dpy, Atom(e.xclient.data.l[0]))) { dock.starting(n); XFree(n); }
      return true;
    }
    if (e.type == ClientMessage && e.xclient.message_type == app.atom("_PERCH_PANEL")) {
      if (Atom(e.xclient.data.l[0]) == app.atom("MENU")) pad.toggle_(); else { repoll(); resound(); }
      return true;
    }
    return false;
  };
  app.watchScreens([&] { bar.place(); dock.place(); });
  app.onConfig = [&] { if (!pad.visible) state.apps = installedApps(); dock.place(); readTasks(); dock.rebuild(); };
  app.timer(5000, [&] { repoll(); if (bar.controls.visible) resound(); }, true);
  // New programs and a new password show in the dates of files
  auto stamp = [](std::initializer_list<string> files) { long n = 0; struct stat s; for (auto& f : files) if (!stat(f.c_str(), &s)) n = n * 31 + s.st_mtim.tv_sec + s.st_mtim.tv_nsec; return n; };
  auto apps = [stamp] { return stamp({"/usr/share/applications", "/usr/local/share/applications", home() + "/.local/share/applications", "/usr/share/perch/applications"}); };
  auto secret = [stamp] { return stamp({"/etc/shadow"}); };
  app.timer(30000, [&, apps, secret, a = apps(), k = secret()]() mutable {
    if (long n = secret(); n != k) { k = n; lockable(); }
    if (long n = apps(); n != a && !pad.visible) { a = n; state.apps = installedApps(); refresh(); }
  }, true);
  // Tick on the minute
  std::function<void()> tick = [&] { bar.redraw(); app.timer(int(60 - time(nullptr) % 60) * 1000 + 50, tick); };
  tick();
  return app.run();
}
