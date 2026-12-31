// What the login screen and the lock screen share: clock, account picture, password field.
#pragma once
#include "perch.h"
#include "power.h"
#include <X11/XKBlib.h>
#include <algorithm>
#include <cmath>
#include <ctime>

namespace perch {

class LoginView : public View {
 public:
  string user, fullName, note;
  TextField password, name;
  bool askName = false;  // of someone who is not in the list, such as from a domain
  bool busy = false;
  long long shakeFrom = 0;
  cairo_surface_t* back = nullptr;
  string backKey;
  double shade = 0, shadeTo = 0;  // the login screen comes out of the dark and goes back into it
  std::function<void()> dark;

  LoginView() : View("Login", 10, 10, Popup) {
    password.secret = true;
    password.placeholder = "Password";
    password.onEnter = [this] { if (!busy) { busy = true; note = ""; submit(password.text); redraw(); } };
    password.onChange = [this] { note = ""; };
    name.onEnter = [this] { focus = &password; redraw(); };
    name.onChange = [this] { note = ""; };
    focus = &password;
    cover();
  }
  virtual void submit(const string& pw) = 0;
  void closeRequest() override {}
  void fadeIn() { shade = 1; shadeTo = 0; redraw(); }
  void fadeOut(std::function<void()> then) { dark = std::move(then); shadeTo = 1; redraw(); }
  void cover() {
    App& a = App::get();
    pw = 0;  // the scale may have changed too
    moveResize(0, 0, DisplayWidth(a.dpy, a.screen), DisplayHeight(a.dpy, a.screen));
  }
  static long long now() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000LL + t.tv_nsec / 1000000; }
  void rejected(const string& why) {
    busy = false;
    password.set("");
    note = why;
    shakeFrom = now();
    redraw();
  }
  bool key(const Key& k) override {
    if (k.sym == XK_Escape) { password.set(""); note = ""; }
    if (askName && (k.sym == XK_Tab || k.sym == XK_ISO_Left_Tab)) { focus = focus == &name ? &password : &name; redraw(); }
    return true;
  }

  // Buttons along the bottom edge: icon, label, action
  struct Foot { string icon, label; std::function<void()> action; };
  virtual vector<Foot> feet() { return {}; }
  virtual void between(Canvas&, double, double, double) {}  // clock and account picture: middle, top, bottom
  virtual void extra(Canvas&, double, double) {}  // below the password field

  void paint(Canvas& c) override {
    App& a = App::get();
    string wall = config::get("wallpaper", "tide"), k = wall;
    auto all = a.screens();
    for (auto& s : all) k += " " + std::to_string(s.x) + "," + std::to_string(s.y) + "," + std::to_string(s.w) + "," + std::to_string(s.h);
    if (k != backKey) {
      backKey = k;
      if (back) cairo_surface_destroy(back);
      back = cairo_image_surface_create(CAIRO_FORMAT_RGB24, pw, ph);
      cairo_t* cr = cairo_create(back);
      for (auto& s : all) {  // each monitor its own
        cairo_save(cr);
        cairo_rectangle(cr, s.x, s.y, s.w, s.h);
        cairo_clip(cr);
        cairo_translate(cr, s.x, s.y);
        drawWallpaper(cr, s.w, s.h, wall);
        cairo_restore(cr);
      }
      cairo_set_source_rgba(cr, 0.03, 0.04, 0.12, 0.26);
      cairo_paint(cr);
      cairo_destroy(cr);
    }
    cairo_save(c.cr);
    cairo_scale(c.cr, 1 / a.scale, 1 / a.scale);
    cairo_set_source_surface(c.cr, back, 0, 0);
    cairo_paint(c.cr);
    cairo_restore(c.cr);

    Color white = rgb(0xFFFFFF);
    double sx = 0, sy = 0, sw = w, sh = h;
    for (auto& s : all) if (s.primary) { sx = s.x / a.scale; sy = s.y / a.scale; sw = s.w / a.scale; sh = s.h / a.scale; }
    double mid = sx + sw / 2;
    time_t t = time(nullptr);
    char b[64];
    tm lt = *localtime(&t);
    strftime(b, sizeof b, "%A, %-d %B", &lt);
    c.text(b, {sx, sy + sh * 0.10, sw, 30}, rgb(0xFFFFFF, 0.92), {20, true, false, false, 0});
    strftime(b, sizeof b, config::get("clock") == "12" ? "%-I:%M" : "%H:%M", &lt);
    double big = std::clamp(sh * 0.13, 64.0, 124.0);
    c.text(b, {sx, sy + sh * 0.10 + 28, sw, big * 1.2}, rgb(0xFFFFFF, 0.95), {big, true, false, false, 0});

    double y = sy + sh * 0.60;
    Rect av{mid - 36, y - 20, 72, 72};
    between(c, mid, sy + sh * 0.10 + 28 + big * 1.2, av.y);
    c.gradient(av, 36, rgb(0xFFFFFF, 0.42), rgb(0xFFFFFF, 0.20));
    c.stroke(av, rgb(0xFFFFFF, 0.5), 36, 1);
    string name = askName ? "" : fullName.empty() ? user : fullName;
    if (name.empty()) c.icon("user", av.inset(18), white);
    else {
      size_t n = nextChar(name, 0);
      string first = name.substr(0, n);
      if (first.size() == 1) first[0] = char(toupper(first[0]));
      c.text(first, av, white, {32, true, false, false, 0});
    }
    if (askName) {
      Rect n{mid - 120, y + 56, 240, 34};
      c.fill(n, rgb(0xFFFFFF, focus == &this->name ? 0.24 : 0.14), 17);
      c.stroke(n, rgb(0xFFFFFF, focus == &this->name ? 0.55 : 0.28), 17);
      const string& s = this->name.text;
      double tw = c.text(s.empty() ? "User name" : s, {n.x + 16, n.y, n.w - 32, n.h}, rgb(0xFFFFFF, s.empty() ? 0.65 : 1), {13.5});
      if (focus == &this->name) c.fill({n.x + 16 + (s.empty() ? -2 : std::min(tw, n.w - 32) + 1), n.y + 9, 1.5, 16}, white);
      zone(c, n, [this](const Mouse&) { focus = &this->name; redraw(); });
    } else c.text(name, {mid - 200, y + 58, 400, 28}, white, {16, true, false, false, 0});

    double dx = 0;
    if (shakeFrom) {
      double e = double(now() - shakeFrom) / 420;
      if (e >= 1) shakeFrom = 0; else { dx = std::sin(e * M_PI * 6) * 11 * (1 - e); animate(); }
    }
    Rect f{mid - 120 + dx, y + 96, 240, 38};
    c.fill(f, rgb(0xFFFFFF, 0.20), 19);
    c.stroke(f, rgb(0xFFFFFF, 0.40), 19);
    size_t dots = 0;
    for (size_t i = 0; i < password.text.size(); i = nextChar(password.text, i)) dots++;
    Rect in{f.x + 16, f.y, f.w - 58, f.h};
    if (busy) c.text("Checking…", in, rgb(0xFFFFFF, 0.75), {13.5});
    else if (!dots) { c.text("Password", in, rgb(0xFFFFFF, 0.65), {13.5}); if (!askName || focus == &password) c.fill({in.x - 2, f.y + 11, 1.5, 16}, white); }
    else for (size_t i = 0; i < std::min<size_t>(dots, 15); i++) c.fill({in.x + double(i) * 12, f.y + 15.5, 7, 7}, white, 3.5);
    if (askName) zone(c, f, [this](const Mouse&) { focus = &password; redraw(); });
    Rect go{f.x + f.w - 34, f.y + 4, 30, 30};
    c.fill(go, rgb(0xFFFFFF, hovering(go) ? 0.45 : 0.28), 15);
    c.icon("arrow", go.inset(7), white);
    zone(c, go, [this](const Mouse&) { password.onEnter(); });
    unsigned leds = 0;
    XkbGetIndicatorState(a.dpy, XkbUseCoreKbd, &leds);
    string line = !note.empty() ? note : leds & 1 ? "Caps Lock is on" : "";
    c.text(line, {mid - 240, y + 142, 480, 24}, white, {13, true, false, false, 0});
    extra(c, mid, y + 174);

    auto fs = feet();
    double x = mid - double(fs.size()) * 92 / 2;
    for (auto& i : fs) {
      Rect r{x, sy + sh - 88, 92, 66};
      Rect o{r.x + 28, r.y, 36, 36};
      c.fill(o, rgb(0xFFFFFF, hovering(r) ? 0.36 : 0.20), 18);
      c.icon(i.icon, o.inset(9.5), white);
      c.text(i.label, {r.x, r.y + 40, r.w, 20}, white, {12, false, false, false, 0});
      auto act = i.action;
      zone(c, r, [act](const Mouse& m) { if (m.button == 1) act(); });
      x += 92;
    }
    if (shade != shadeTo) {
      shade += (shadeTo > shade ? 0.045 : -0.035) * frameStep;
      if (std::abs(shade - shadeTo) < 0.05 || shade < 0 || shade > 1) shade = shadeTo;
      animate();
    }
    if (shade > 0) c.fill({0, 0, w, h}, rgb(0x000000, shade * shade * (3 - 2 * shade)));
    if (shade == 1 && shadeTo == 1 && dark) { auto f = std::move(dark); dark = nullptr; a.timer(40, f); }
  }
};

inline void eachMinute(View* v) {
  App::get().timer(int(60 - time(nullptr) % 60) * 1000 + 50, [v] { v->redraw(); eachMinute(v); });
}

}  // namespace perch
