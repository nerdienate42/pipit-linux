// The Display page of Settings: how the monitors stand beside each other, and what each of them shows.
#pragma once
#include "dialog.h"
#include "screens.h"

namespace perch {

class DisplayPage {
 public:
  DisplayPage(View* v, Dialog* d) : view(v), dialog(d) {}
  void opened() { chosen = ""; read(); }
  void read(bool probe = true) {  // probe: also ask the cables, which takes a moment
    if (countdown > 0 || held) return;
    App::get().exec(probe ? vector<string>{"xrandr", "--prop"} : vector<string>{"xrandr", "--current", "--prop"}, [this](string o, int st) {
      if (held) return;
      now = st ? Monitors{} : Monitors::parse(o);
      ready = true;
      if (!now.find(chosen) || !now.find(chosen)->here) chosen = now.main() ? now.main()->name : "";
      view->redraw();
    });
  }
  void mouse(const Mouse& m) { if (m.type == Mouse::Release && held) drop(); }
  void paint(Canvas& c, Rect r, double& scroll) {
    const Theme& t = theme();
    auto all = now.connected();
    if (all.empty()) { c.text(ready ? "No display information available" : "", {r.x + 4, r.y, r.w, 30}, t.dim); return; }
    c.clip(r);
    double y = r.y - scroll, W = r.w - 12;
    if (all.size() > 1) y = arrangement(c, {r.x, y, W, 0});
    if (Monitors::Out* o = now.find(chosen)) y = one(c, {r.x, y, W, 0}, *o, all.size() > 1);
    c.text("Size of text and windows", {r.x + 4, y, 400, 24}, t.ink, {13, true});
    y += 30;
    string s = config::get("scale", "auto");
    drawChoice(view, c, {r.x, y, W, 34}, {{"auto", "Automatic"}, {"1", "100%"}, {"1.25", "125%"}, {"1.5", "150%"}, {"2", "200%"}}, s, [this, s](string id) {
      if (s == id) return;
      dialog->ask(view, "Restart the desktop?", "Your programs stay open. Windows that are already open keep their size until you reopen them.", {{"Cancel", nullptr}, {"Restart Desktop", [id] {
        config::set("scale", id);
        launch({"perch-session", "--restart"});
      }, View::Primary}});
    });
    y += 44;
    c.unclip();
    view->scrollbar(c, r, scroll, y + scroll - r.y);
  }

 private:
  View* view;
  Dialog* dialog;
  Monitors now;
  string chosen, before, tried;
  bool ready = false;
  int countdown = 0, ticking = 0;
  // Dragging a monitor
  string dragged;
  bool held = false;
  double fromX = 0, fromY = 0, ratio = 1;
  int startX = 0, startY = 0;
  Rect frame;  // the monitors' own coordinates shown in the box; stays while one is dragged

  static string pretty(const string& size) { size_t x = size.find('x'); return x == string::npos ? size : size.substr(0, x) + " × " + size.substr(x + 1); }
  static string called(const Monitors::Out& o) { return o.label.empty() ? o.name : o.label; }
  void card(Canvas& c, Rect r) { const Theme& t = theme(); c.fill(r, t.dark ? t.raised : t.surface, 14); c.stroke(r, t.hair, 14); }

  // ---- changing things

  void apply(bool ask) {
    now.tidy();
    string key = now.key(), text = now.text();
    if (text == before) { read(); return; }
    config::set("trial", text + "|" + std::to_string(time(nullptr) + (ask ? 30 : 5)));  // so nothing takes it back meanwhile
    App::get().exec({"sh", "-c", now.command()}, [this, ask, key, text](string o, int st) {
      if (st) {
        config::set("trial", "");
        dialog->ask(view, "The display does not accept this", trim(split(o + "\n", '\n')[0]), {{"OK", nullptr, View::Primary}});
        revert();
        return;
      }
      if (!ask) { keep(key, text); return; }
      tried = text;
      countdown = 15;  // a picture the screen cannot show must undo itself
      question(key, text);
      ticking = App::get().timer(1000, [this, key, text] {
        if (--countdown <= 0 || !dialog->open) { dialog->open = false; revert(); } else question(key, text);
        view->redraw();
      }, true);
    });
  }
  void question(const string& key, const string& text) {
    double shown = dialog->open ? dialog->shown : 0;
    dialog->ask(view, "Keep this picture?", "It changes back in " + std::to_string(countdown) + " seconds.", {{"Change Back", [this] { revert(); }}, {"Keep", [this, key, text] {
      App::get().cancel(ticking); countdown = 0;
      keep(key, text);
      if (App::get().wantedScale() != App::get().scale) { launch({"perch-settings", "display"}); App::get().quit(); }  // a window keeps the scale it was opened with
    }, View::Primary}});
    dialog->shown = shown;
  }
  void keep(const string& key, const string& text) {
    keepArrangement(key, text);
    config::set("resolution", "");
    config::set("trial", "");
    read();
  }
  void revert() {
    App::get().cancel(ticking);
    countdown = 0;
    config::set("trial", "");
    Monitors m = now;
    if (m.arrange(before)) App::get().exec({"sh", "-c", m.command()}, [this](string, int) { read(); }); else read();
  }
  void change(std::function<void(Monitors::Out&)> f, bool ask) {
    before = now.text();
    if (auto* o = now.find(chosen)) {
      int w = o->w, h = o->h;
      f(*o);
      o->measure();
      // Those to the right and below keep touching it
      for (auto& x : now.outs) if (&x != o && x.on && !x.copy) { if (x.x >= o->x + w) x.x += o->w - w; else if (x.y >= o->y + h) x.y += o->h - h; }
    }
    apply(ask);
  }
  void automatic() {  // forgets what was chosen for these monitors
    keepArrangement(now.key(), "");
    config::set("resolution", "");
    App::get().exec({"xrandr", "--output", chosen, "--preferred"}, [this](string, int) { read(); });
  }
  void setSize(const string& size) {
    change([size](Monitors::Out& o) { o.size = size; o.rate = 0; for (auto& m : o.modes) if (m.size == size) o.rate = std::max(o.rate, m.best ? 1000 : m.rate); for (auto& m : o.modes) if (m.size == size && m.best) o.rate = m.rate; }, true);
  }
  void otherSize(const string& is) {
    size_t x = is.find('x');
    dialog->promptPair(view, "Width and height in pixels", is.substr(0, x), x == string::npos ? "" : is.substr(x + 1), "Use This Size", [this](string a, string b) {
      int w = atoi(trim(a).substr(0, 6).c_str()), h = atoi(trim(b).substr(0, 6).c_str());
      if (w >= 640 && h >= 480 && w <= 8192 && h <= 8192) setSize(std::to_string(w) + "x" + std::to_string(h));
      else dialog->ask(view, "That is not a size", "The smallest is 640 × 480, the largest 8192 × 8192.", {{"OK", nullptr, View::Primary}});
    });
  }
  void use(bool on) {
    before = now.text();
    auto* o = now.find(chosen);
    if (!o) return;
    if (!on) {
      if (o->main) for (auto x : now.connected()) if (x != o && x->on) { x->main = true; x->copy = false; o->main = false; break; }
      o->on = false;
    } else {
      int right = 0;
      for (auto& x : now.outs) if (x.on) right = std::max(right, x.x + x.w);
      o->on = true; o->copy = false; o->size = o->best(); o->turn = "normal"; o->measure();
      for (auto& m : o->modes) if (m.size == o->size && (m.best || !o->rate)) o->rate = m.rate;
      o->x = right; o->y = 0;
    }
    apply(!on);
  }
  void makeMain() {
    before = now.text();
    for (auto& x : now.outs) { x.main = x.name == chosen; if (x.main) x.copy = false; }
    apply(false);
  }
  bool mirrored() { for (auto& x : now.outs) if (x.on && x.copy) return true; return false; }
  void mirror(bool on) {
    before = now.text();
    auto* m = now.main();
    if (!m) return;
    int right = m->x + m->w;
    for (auto x : now.connected()) {
      if (x == m) continue;
      if (on) {
        x->on = true; x->turn = "normal";
        x->size = x->offers(m->size) ? m->size : x->best();
        x->rate = 0;
        for (auto& k : x->modes) if (k.size == x->size) x->rate = std::max(x->rate, k.rate);
        x->copy = true;
      } else if (x->copy) { x->copy = false; x->measure(); x->x = right; x->y = m->y; right += x->w; }
    }
    apply(true);
  }

  // ---- the picture of all monitors

  void drop() {  // the dragged one goes to the nearest place where it touches another
    held = false;
    auto* o = now.find(dragged);
    if (!o) return;
    int bestX = startX, bestY = startY;
    double least = 1e18;
    auto free = [&](int x, int y) { for (auto& q : now.outs) if (&q != o && q.on && !q.copy && x < q.x + q.w && q.x < x + o->w && y < q.y + q.h && q.y < y + o->h) return false; return true; };
    for (auto& q : now.outs) {
      if (&q == o || !q.on || q.copy) continue;
      auto near = [&](int v, int from, int size, int own) {  // along an edge: lines up with its ends or its middle when close
        v = std::clamp(v, from - own + own / 6, from + size - own / 6);
        for (int s : {from, from + size - own, from + (size - own) / 2}) if (std::abs(v - s) < std::max(size, own) / 12) return s;
        return v;
      };
      int ay = near(o->y, q.y, q.h, o->h), ax = near(o->x, q.x, q.w, o->w);
      for (auto [x, y] : {std::pair{q.x - o->w, ay}, std::pair{q.x + q.w, ay}, std::pair{ax, q.y - o->h}, std::pair{ax, q.y + q.h}}) {
        double d = std::hypot(x - o->x, y - o->y);
        if (d < least && free(x, y)) { least = d; bestX = x; bestY = y; }
      }
    }
    bool moved = bestX != startX || bestY != startY;
    o->x = bestX; o->y = bestY;
    if (moved) apply(false); else view->redraw();
  }
  double arrangement(Canvas& c, Rect r) {
    const Theme& t = theme();
    c.text("Arrangement", {r.x + 4, r.y, 300, 24}, t.ink, {13, true});
    Rect b{r.x, r.y + 30, r.w, 236};
    card(c, b);
    Rect in{b.x + 20, b.y + 14, b.w - 40, 162};
    if (!held) {
      int x1 = 1 << 30, y1 = 1 << 30, x2 = 0, y2 = 0;
      for (auto& x : now.outs) if (x.on) { x1 = std::min(x1, x.x); y1 = std::min(y1, x.y); x2 = std::max(x2, x.x + x.w); y2 = std::max(y2, x.y + x.h); }
      frame = {double(x1), double(y1), double(std::max(1, x2 - x1)), double(std::max(1, y2 - y1))};
      ratio = std::min({in.w / frame.w, in.h / frame.h, 0.09});
    }
    double ox = in.x + (in.w - frame.w * ratio) / 2 - frame.x * ratio, oy = in.y + (in.h - frame.h * ratio) / 2 - frame.y * ratio;
    vector<Monitors::Out*> order;
    for (auto& x : now.outs) if (x.on && x.name != dragged && !x.copy) order.push_back(&x);
    if (auto* d = now.find(dragged)) { if (d->on && !d->copy) order.push_back(d); }
    int nr = 0;
    for (auto o : order) {
      Rect q = Rect{ox + o->x * ratio, oy + o->y * ratio, o->w * ratio, o->h * ratio}.inset(1.5);
      bool sel = o->name == chosen;
      c.gradient(q, 6, sel ? mix(t.accent, rgb(0xFFFFFF), 0.25) : mix(t.dim, t.surface, 0.45), sel ? t.accent : mix(t.dim, t.surface, 0.25));
      c.stroke(q, t.hair, 6);
      if (o->main) c.fill({q.x + 5, q.y + 5, q.w - 10, 4}, rgb(0xFFFFFF, 0.92), 2);  // where the menu bar is
      c.text(called(*o), {q.x + 6, q.y, q.w - 12, q.h}, rgb(0xFFFFFF), {12, true, false, false, 0});
      string n = o->name;
      view->zone(c, q, [this, n](const Mouse& m) {
        chosen = dragged = n;
        auto* o = now.find(n);
        if (m.button != 1 || !o || countdown > 0) return;
        before = now.text();
        held = true; fromX = m.x; fromY = m.y; startX = o->x; startY = o->y;
      }, [this](const Mouse& m) {
        auto* o = now.find(dragged);
        if (!held || !o) return;
        o->x = startX + int((m.x - fromX) / ratio); o->y = startY + int((m.y - fromY) / ratio);
        view->redraw();
      });
      nr++;
    }
    // Those that are switched off or show a copy
    double x = b.x + 16, fy = b.y + b.h - 50;
    c.fill({b.x + 16, fy, b.w - 32, 1}, t.hair);
    bool m = mirrored();
    c.text("Same picture on all displays", {b.x + 16, fy, 260, 50}, t.ink);
    view->toggle(c, {b.x + b.w - 58, fy, 42, 50}, m, [this, m] { mirror(!m); });
    x = b.x + b.w - 76;
    for (auto o : now.connected()) if (!o->on || o->copy) {
      double bw = c.textWidth(called(*o), {12.5}) + 26;
      x -= bw + 6;
      string n = o->name;
      if (x > b.x + 230) view->button(c, {x, fy + 10, bw, 30}, called(*o), [this, n] { chosen = n; }, n == chosen ? View::Primary : View::Plain);
    }
    c.text(m ? "" : nr > 1 ? "Drag a display to where it stands. The one with the white bar has the menu bar and the dock." : "", {b.x + 4, b.y + b.h + 2, b.w, 22}, t.dim, {12});
    return b.y + b.h + (nr > 1 && !m ? 34 : 18);
  }

  // ---- one monitor

  void popup(Canvas& c, Rect b, const string& s, std::function<vector<MenuItem>()> items) {
    const Theme& t = theme();
    c.fill(b, Color{t.ink.r, t.ink.g, t.ink.b, 0.07}, 9);
    c.text(s, {b.x + 14, b.y, b.w - 44, b.h}, t.ink);
    double cx = b.x + b.w - 18, cy = b.y + b.h / 2;
    for (double k : {-1.0, 1.0}) { c.line(cx - 4, cy + k * 3, cx, cy + k * 7, t.dim, 1.6); c.line(cx, cy + k * 7, cx + 4, cy + k * 3, t.dim, 1.6); }
    view->zone(c, b, [b, items](const Mouse& m) { App& a = App::get(); a.menu(m.rootX - a.px(m.x - b.x), m.rootY - a.px(m.y - b.y - b.h - 4), items()); });
  }
  vector<MenuItem> sizes(const Monitors::Out& o, bool fixed) {
    vector<std::pair<int, int>> v;
    int pw = 0, ph = 0;
    double shape = sscanf(o.best().c_str(), "%dx%d", &pw, &ph) == 2 && ph > 0 ? double(pw) / ph : 0;
    for (auto& m : o.modes) {
      int w, h;
      if (sscanf(m.size.c_str(), "%dx%d", &w, &h) != 2) continue;
      bool fits = w >= 1280 && (w * 20 >= h * 31 || std::abs(double(w) / h - shape) < 0.03);  // wide ones, and those shaped like the screen; the rest is under Other Size
      if ((fits || m.now) && std::find(v.begin(), v.end(), std::make_pair(w, h)) == v.end()) v.push_back({w, h});
    }
    std::sort(v.begin(), v.end(), [](auto a, auto b) { return (long)a.first * a.second > (long)b.first * b.second; });
    string is = o.size, best = o.best();
    vector<MenuItem> items{{"Automatic" + (best.empty() ? "" : " (" + pretty(best) + ")"), [this] { automatic(); }, true, !fixed}, {"", nullptr}};
    for (auto [w, h] : v) {
      string size = std::to_string(w) + "x" + std::to_string(h);
      items.push_back({pretty(size), [this, size] { setSize(size); }, true, fixed && size == is});
    }
    items.push_back({"", nullptr});
    items.push_back({"Other Size…", [this, is] { otherSize(is); }});
    return items;
  }
  static string hertz(double r) { char b[24]; snprintf(b, sizeof b, std::abs(r - std::round(r)) < 0.02 ? "%.0f Hz" : "%.2f Hz", r); return b; }
  double one(Canvas& c, Rect r, const Monitors::Out& o, bool several) {
    const Theme& t = theme();
    constexpr double R = 50;
    double y = r.y;
    c.text(called(o) + (o.label.empty() ? "" : " (" + o.name + ")"), {r.x + 4, y, r.w - 160, 24}, t.ink, {13, true});
    if (several && o.on && !o.main && !o.copy) view->button(c, {r.x + r.w - 150, y - 6, 150, 30}, "Make Main Display", [this] { makeMain(); });
    y += 30;
    vector<double> rates;
    for (auto& m : o.modes) if (m.size == o.size) { bool there = false; for (double k : rates) there |= std::abs(k - m.rate) < 0.05; if (!there) rates.push_back(m.rate); }
    std::sort(rates.rbegin(), rates.rend());
    bool fine = o.on && !o.copy, rate = fine && rates.size() > 1 && !Monitors::isVirtual(o.name);
    int rows = int(several) + (fine ? 2 : 0) + rate, i = 0;
    if (!rows) return y;
    card(c, {r.x, y, r.w, rows * R});
    auto line = [&] { if (++i < rows) c.fill({r.x + 16, y + R - 1, r.w - 32, 1}, t.hair); y += R; };
    Rect field{r.x + r.w - 256, 0, 240, 32};
    if (several) {
      int on = 0;
      for (auto& x : now.outs) on += x.on;
      c.text("Use this display", {r.x + 16, y, 240, R}, t.ink);
      if (on > 1 || !o.on) view->toggle(c, {r.x + r.w - 58, y, 42, R}, o.on, [this, is = o.on] { use(!is); });
      else c.text("The only one in use", {r.x + r.w - 256, y, 240, R}, t.dim, {12.5, false, false, false, 1});
      line();
    }
    if (fine) {
      bool fixed = !keptArrangement(now.key()).empty() ? several ? o.size != o.best() : true : config::get("resolution").rfind(o.name + ":", 0) == 0;
      c.text("Resolution", {r.x + 16, y, 200, R}, t.ink);
      field.y = y + 9;
      popup(c, field, fixed ? pretty(o.size) : "Automatic (" + pretty(o.size) + ")", [this, o, fixed] { return sizes(o, fixed); });
      line();
    }
    if (rate) {
      c.text("Refresh rate", {r.x + 16, y, 200, R}, t.ink);
      field.y = y + 9;
      popup(c, field, hertz(o.rate), [this, rates, is = o.rate] {
        vector<MenuItem> v;
        for (double k : rates) v.push_back({hertz(k), [this, k] { change([k](Monitors::Out& x) { x.rate = k; }, true); }, true, std::abs(k - is) < 0.05});
        return v;
      });
      line();
    }
    if (fine) {
      c.text("Rotation", {r.x + 16, y, 200, R}, t.ink);
      drawChoice(view, c, {r.x + r.w - 16 - 392, y + 9, 392, 32}, {{"normal", "None"}, {"right", "Right"}, {"left", "Left"}, {"inverted", "Upside Down"}}, o.turn, [this, is = o.turn](string v) { if (v != is) change([v](Monitors::Out& x) { x.turn = v; }, true); });
      line();
    }
    if (Monitors::isVirtual(o.name) && !several) { c.text("Automatic follows the size of the virtual machine's window.", {r.x + 4, y + 4, r.w - 8, 20}, t.dim, {12.5}); y += 24; }
    return y + 16;
  }
};

}  // namespace perch
