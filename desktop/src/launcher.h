// Part of panel.cpp: the app launcher. Icons can be moved, put into folders, and programs removed.

struct Leaving { string name, id, file, package; vector<string> others; string why; };  // why: it cannot go
// Finds out what has to be removed so that a program is gone
void findPackage(const DesktopApp& a, std::function<void(Leaving)> f) {
  Leaving l{a.name, a.id, a.file, "", {}, ""};
  if (a.file.rfind(home() + "/", 0) == 0) return f(l);
  app.exec({"dpkg", "-S", a.file}, [l, f](string o, int st) mutable {
    size_t c = o.find(": ");
    if (st || c == string::npos) { l.why = "It was not installed as a package, so it cannot be removed from here."; return f(l); }
    l.package = o.substr(0, c);
    if (size_t k = l.package.find(','); k != string::npos) l.package.resize(k);
    if (l.package == "perch-desktop") { l.why = "It is a part of Pipit."; return f(l); }
    app.exec({"env", "LC_ALL=C", "apt-get", "-s", "remove", l.package}, [l, f](string o, int st) mutable {
      if (st) l.why = "The package manager could not work out how to remove it.";
      for (auto& s : split(o, '\n')) if (s.rfind("Remv ", 0) == 0) {
        string p = split(s, ' ')[1];
        if (p == "perch-desktop" || p == "pipit-base") l.why = "Pipit needs it.";
        else if (p != l.package) l.others.push_back(p);
      }
      f(l);
    });
  });
}

class Launchpad : public Flyout {
 public:
  struct Cell { int uid = 0; string id, name; vector<string> ids; bool folder() const { return !ids.empty(); } string key() const { return folder() ? "#" + std::to_string(uid) : id; } };
  vector<Cell> cells;
  vector<DesktopApp*> shown;       // what matches the search
  TextField search, title;
  double scroll = 0, inScroll = 0, opened = 0;
  int cursor = -1, cols = 1, open = -1, uids = 0;  // open: the folder that is
  bool follow = false;
  struct { bool down = false, moving = false, inside = false; size_t index = 0; int into = -1; double x0 = 0, y0 = 0, x = 0, y = 0, dx = 0, dy = 0; } drag;
  int waiting = -1, waitTimer = 0;
  std::map<string, std::pair<double, double>> at;  // where each icon is, on its way to where it belongs
  std::function<void(const Leaving&)> uninstall;
  static constexpr double CW = 132, CH = 132;
  Rect grid, panel, inner;

  Launchpad() : Flyout("launcher", 10, 10) {
    search.placeholder = "Search";
    search.onChange = [this] { open = -1; filter(); };
    search.onEnter = [this] { enter(); };
    title.onChange = [this] { if (open >= 0) { cells[open].name = title.text; } };
    title.onEnter = [this] { focusField(&search); save(); };
  }
  static string path() { return home() + "/.config/perch/launcher"; }
  DesktopApp* find(const string& id) { for (auto& a : state.apps) if (a.id == id) return &a; return nullptr; }
  void load() {
    cells.clear();
    std::set<string> used;
    auto take = [&](const string& id) { return find(id) && used.insert(id).second; };
    for (auto& l : split(readFile(path()), '\n')) {
      if (l.empty()) continue;
      if (l[0] != '>') { if (take(l)) cells.push_back({++uids, l, "", {}}); continue; }
      auto f = split(l.substr(1), '\t');
      Cell k{++uids, "", f[0], {}};
      for (size_t i = 1; i < f.size(); i++) if (take(f[i])) k.ids.push_back(f[i]);
      if (k.ids.size() == 1) k = {k.uid, k.ids[0], "", {}};
      if (k.folder() || !k.id.empty()) cells.push_back(k);
    }
    for (auto& a : state.apps) if (used.insert(a.id).second) cells.push_back({++uids, a.id, "", {}});
  }
  void save() {
    string s;
    for (auto& k : cells) {
      if (!k.folder()) { s += k.id + "\n"; continue; }
      string n = trim(agenda::clean(k.name));
      s += ">" + (n.empty() ? "Folder" : n);
      for (auto& i : k.ids) s += "\t" + i;
      s += "\n";
    }
    writeFile(path(), s);
  }
  void toggle_() {
    if (visible) { closeRequest(); return; }
    state.apps = installedApps();
    readTasks();
    load();
    at.clear();
    open = -1; opened = 0; drag = {};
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
    cursor = q.empty() ? -1 : 0;
    scroll = 0;
    redraw();
  }
  bool searching() const { return !trim(search.text).empty(); }
  int count() const { return int(searching() ? shown.size() : open >= 0 ? cells[open].ids.size() : cells.size()); }
  void run(const string& id) {
    DesktopApp* p = find(id);
    if (!p) return;
    DesktopApp a = *p;
    closeRequest();
    a.start();
  }
  void openFolder(int i) { open = i; opened = 0; inScroll = 0; cursor = -1; title.set(cells[i].name); redraw(); }
  void closeFolder() { if (open < 0) return; if (trim(cells[open].name).empty()) cells[open].name = "Folder"; open = -1; cursor = -1; focus = &search; save(); redraw(); }
  void enter() {
    if (cursor < 0 || cursor >= count()) return;
    if (searching()) run(shown[cursor]->id);
    else if (open >= 0) run(cells[open].ids[cursor]);
    else if (cells[cursor].folder()) openFolder(cursor);
    else run(cells[cursor].id);
  }
  void closeRequest() override { if (open >= 0) closeFolder(); drag = {}; Flyout::closeRequest(); }
  bool key(const Key& k) override {
    if (k.sym == XK_Super_L || k.sym == XK_Super_R) return true;
    if (k.sym == XK_Escape && drag.down) { drag = {}; load(); redraw(); return true; }
    if (k.sym == XK_Escape && open >= 0) { closeFolder(); return true; }
    int n = count(), across = open >= 0 ? inCols() : cols;
    int d = k.sym == XK_Down ? across : k.sym == XK_Up ? -across : k.sym == XK_Tab ? 1 : k.sym == XK_ISO_Left_Tab ? -1 : 0;
    if (!d) return Flyout::key(k);
    if (cursor < 0) cursor = n ? 0 : -1; else if (cursor + d >= 0 && cursor + d < n) cursor += d;
    follow = true;
    return true;
  }
  int inCols() const { return std::clamp(int(cells[open].ids.size()), 3, std::clamp(int((w - 120) / CW), 1, 5)); }

  // ---- moving icons
  void press(size_t i, bool inside, const Mouse& m, double cx, double cy) {
    if (m.button == 3) return context(i, inside, m);
    if (m.button != 1) return;
    drag = {};
    drag.down = true; drag.inside = inside; drag.index = i; drag.x0 = drag.x = m.x; drag.y0 = drag.y = m.y; drag.dx = m.x - cx; drag.dy = m.y - cy;
  }
  void move(const Mouse& m) {
    if (!drag.down) return;
    drag.x = m.x; drag.y = m.y;
    if (!drag.moving && std::hypot(m.x - drag.x0, m.y - drag.y0) < 7) return;
    drag.moving = true;
    drop(false);
    redraw();
  }
  void drop(bool end) {  // finds the place under the pointer; the others make room at once
    if (drag.inside && !panel.inset(-14).has(drag.x, drag.y)) {  // out of its folder
      auto& f = cells[open];
      string id = f.ids[drag.index];
      f.ids.erase(f.ids.begin() + long(drag.index));
      if (f.ids.size() == 1) f = {f.uid, f.ids[0], "", {}};
      cells.push_back({++uids, id, "", {}});
      at[id] = {drag.x - drag.dx - grid.x, drag.y - drag.dy - grid.y + scroll};
      open = -1; focus = &search;
      drag.inside = false; drag.index = cells.size() - 1;
    }
    Rect area = drag.inside ? inner : grid;
    int across = drag.inside ? inCols() : cols, n = drag.inside ? int(cells[open].ids.size()) : int(cells.size()), i = int(drag.index);
    double gx = drag.x - area.x, gy = drag.y - area.y + (drag.inside ? inScroll : scroll);
    int col = int(std::floor(gx / CW)), row = std::max(0, int(std::floor(gy / CH)));
    drag.into = -1;
    if (col < 0 || col >= across) return;
    int j = row * across + col, want = i;
    double fx = gx / CW - col;
    if (j >= n) want = n - 1;
    else if (j != i) {
      if (!drag.inside && fx > 0.27 && fx < 0.73 && !cells[i].folder()) { drag.into = j; if (!end) return; }
      else { want = fx < 0.5 ? j : j + 1; if (want > i) want--; }
    }
    if (drag.into >= 0 || want == i) { waiting = -1; return; }
    if (!end && waiting != want) {  // on the way to somewhere else nothing moves
      waiting = want;
      if (waitTimer) app.cancel(waitTimer);
      waitTimer = app.timer(170, [this] { waitTimer = 0; if (drag.moving && waiting >= 0) { drop(false); redraw(); } });
      return;
    }
    if (!end && waitTimer) return;
    waiting = -1;
    auto shift = [&](auto& v) { auto k = v[size_t(i)]; v.erase(v.begin() + i); v.insert(v.begin() + want, k); };
    if (drag.inside) shift(cells[open].ids); else shift(cells);
    drag.index = size_t(want);
  }
  void release() {
    auto d = drag;
    if (!d.moving) {
      drag = {};
      if (d.inside) return run(cells[open].ids[d.index]);
      if (d.index < cells.size()) { if (cells[d.index].folder()) openFolder(int(d.index)); else run(cells[d.index].id); }
      return;
    }
    drop(true);
    string key = drag.inside ? cells[open].ids[drag.index] : cells[drag.index].key();
    Rect area = drag.inside ? inner : grid;
    at[key] = {drag.x - drag.dx - area.x, drag.y - drag.dy - area.y + (drag.inside ? inScroll : scroll)};
    if (drag.into >= 0 && !drag.inside) {
      string id = cells[drag.index].id;
      Cell& to = cells[drag.into];
      if (to.folder()) to.ids.push_back(id);
      else {
        auto a = find(id), b = find(to.id);
        to.ids = {to.id, id};
        to.name = a && b && a->category == b->category ? a->category : "Folder";
        to.id = "";
        at.erase(to.key());
      }
      cells.erase(cells.begin() + long(drag.index));
    }
    drag = {};
    save();
    redraw();
  }
  void mouse(const Mouse& m) override {
    if (m.type == Mouse::Release && m.button == 1 && drag.down) return release();
    if (m.type != Mouse::Press) return;
    if (open >= 0) closeFolder(); else closeRequest();
  }
  void context(size_t i, bool inside, const Mouse& m) {
    vector<MenuItem> v;
    if (!inside && !searching() && cells[i].folder()) {
      v = {{"Open", [this, i] { openFolder(int(i)); }}, {"Rename", [this, i] { openFolder(int(i)); title.set(cells[i].name, true); focusField(&title); }},
           {"Ungroup", [this, i] { auto ids = cells[i].ids; cells.erase(cells.begin() + long(i)); for (size_t k = 0; k < ids.size(); k++) cells.insert(cells.begin() + long(i + k), {++uids, ids[k], "", {}}); save(); redraw(); }}};
    } else {
      DesktopApp* p = find(searching() ? shown[i]->id : inside ? cells[open].ids[i] : cells[i].id);
      if (!p) return;
      DesktopApp a = *p;
      auto pins = Dock::pinned();
      bool in = std::find(pins.begin(), pins.end(), a.id) != pins.end();
      v = {{"Open", [this, a] { run(a.id); }}, {"Keep in Dock", [a, in] { Dock::pin(a.id, !in); }, true, in}};
      if (inside) v.push_back({"Take out of Folder", [this, i] {
        auto& f = cells[open];
        string id = f.ids[i];
        int o = open;
        f.ids.erase(f.ids.begin() + long(i));
        if (f.ids.size() == 1) { f = {f.uid, f.ids[0], "", {}}; open = -1; focus = &search; }
        cells.insert(cells.begin() + o + 1, {++uids, id, "", {}});
        save(); redraw();
      }});
      v.push_back({"", nullptr});
      v.push_back({"Uninstall…", [this, a] { findPackage(a, [this](Leaving l) { closeRequest(); uninstall(l); }); }, a.id.rfind("perch-", 0) != 0 && a.file.rfind("/usr/share/perch/", 0) != 0});
    }
    app.menu(m.rootX, m.rootY, v, nullptr, [this] { if (visible) grabInput(); });
  }

  // ---- drawing
  std::pair<double, double> glide(const string& key, double x, double y) {
    auto i = at.find(key);
    if (i == at.end()) { at[key] = {x, y}; return {x, y}; }
    auto& p = i->second;
    p.first = approach(p.first, x, 0.2); p.second = approach(p.second, y, 0.2);
    if (std::abs(p.first - x) < 0.3) p.first = x;
    if (std::abs(p.second - y) < 0.3) p.second = y;
    if (p.first != x || p.second != y) animate();
    return p;
  }
  void icon(Canvas& c, const string& id, double x, double y, bool lit) {
    DesktopApp* a = find(id);
    if (lit) c.fill(Rect{x, y, CW, CH}.inset(8, 4), rgb(0xFFFFFF, 0.14), 20);
    if (!a) return;
    drawAppIcon(c, a->icon, a->name, {x + CW / 2 - 36, y + 14, 72, 72});
    c.text(a->name, {x + 10, y + 92, CW - 20, 24}, rgb(0xFFFFFF), {13, true, false, false, 0});
  }
  void cell(Canvas& c, const Cell& k, double x, double y, bool lit, bool target) {
    if (!k.folder()) {
      if (target) c.stroke({x + CW / 2 - 43, y + 7, 86, 86}, rgb(0xFFFFFF, 0.85), 22, 2.5);
      return icon(c, k.id, x, y, lit);
    }
    if (lit) c.fill(Rect{x, y, CW, CH}.inset(8, 4), rgb(0xFFFFFF, 0.14), 20);
    double g = target ? 5 : 0;
    Rect b{x + CW / 2 - 36 - g, y + 14 - g, 72 + 2 * g, 72 + 2 * g};
    c.fill(b, rgb(0xFFFFFF, target ? 0.40 : 0.24), 19 + g);
    c.stroke(b, rgb(0xFFFFFF, 0.28), 19 + g);
    for (size_t i = 0; i < k.ids.size() && i < 9; i++) if (auto a = find(k.ids[i])) drawAppIcon(c, a->icon, a->name, {x + CW / 2 - 28 + double(i % 3) * 19.5, y + 22 + double(i / 3) * 19.5, 17, 17});
    c.text(k.name.empty() ? "Folder" : k.name, {x + 10, y + 92, CW - 20, 24}, rgb(0xFFFFFF), {13, true, false, false, 0});
  }
  void edges(Rect area, double& s) {  // an icon held at the edge moves the list
    if (!drag.moving) return;
    double d = drag.y < area.y + 30 ? -7 : drag.y > area.y + area.h - 30 ? 7 : 0;
    if (d != 0) { s += d * frameStep; animate(); }
  }
  void paint(Canvas& c) override {
    Color white = rgb(0xFFFFFF);
    c.glass({0, 0, w, h}, 0, Glass::Scrim);
    const double sw = std::min(320.0, w - 40), top = std::max(100.0, h * 0.15);
    cols = std::clamp(int((w - 80) / CW), 1, 7);
    if (open >= int(cells.size())) open = -1;
    opened = approach(opened, open >= 0 ? 1 : 0, 0.2);
    if (opened > 0 && opened < 1) animate();
    Rect sf{(w - sw) / 2, top - 62, sw, 38};
    c.fill(sf, rgb(0xFFFFFF, 0.16), 19);
    c.stroke(sf, rgb(0xFFFFFF, 0.24), 19);
    c.icon("search", {sf.x + 13, sf.y + 11, 16, 16}, rgb(0xFFFFFF, 0.8));
    c.text(search.text.empty() ? search.placeholder : search.text, {sf.x + 38, sf.y, sf.w - 50, sf.h}, search.text.empty() ? rgb(0xFFFFFF, 0.65) : white, {14});
    if (focus == &search) c.fill({sf.x + 38 + (search.text.empty() ? -2 : std::min(sf.w - 52, c.textWidth(search.text.substr(0, search.cursor), {14}))), sf.y + 10, 1.5, 18}, white);
    zone(c, sf, [this](const Mouse&) { closeFolder(); });
    bool flat = searching();
    int n = int(flat ? shown.size() : cells.size()), rows = (n + cols - 1) / cols;
    grid = {(w - cols * CW) / 2, top, cols * CW, std::floor((h - top - 30) / CH) * CH};
    if (follow && open < 0) { scroll = std::min(scroll, (cursor / cols) * CH); scroll = std::max(scroll, (cursor / cols + 1) * CH - grid.h); follow = false; }
    if (opened > 0) c.beginFade();
    c.clip(grid);
    if (!drag.inside) edges(grid, scroll);
    if (open < 0) scrollbar(c, grid, scroll, rows * CH);
    for (int i = 0; i < n; i++) {
      double x = (i % cols) * CW, y = (i / cols) * CH;
      if (!flat) { if (drag.moving && !drag.inside && int(drag.index) == i) continue; std::tie(x, y) = glide(cells[i].key(), x, y); }
      Rect r{grid.x + x, grid.y + y - scroll, CW, CH};
      if (r.y + CH < grid.y || r.y > grid.y + grid.h) continue;
      bool lit = !drag.moving && open < 0 && (hovering(r) || i == cursor);
      if (flat) icon(c, shown[i]->id, r.x, r.y, lit); else cell(c, cells[i], r.x, r.y, lit, drag.moving && drag.into == i);
      if (open >= 0) continue;
      if (flat) zone(c, r.inset(8, 4), [this, i](const Mouse& m) { if (m.button == 3) context(size_t(i), false, m); else run(shown[i]->id); });
      else zone(c, r.inset(8, 4), [this, i, r](const Mouse& m) { press(size_t(i), false, m, r.x, r.y); }, [this](const Mouse& m) { move(m); });
    }
    if (!n) c.text("No app matches “" + search.text + "”", {0, top + 20, w, 30}, white, {14, false, false, false, 0});
    c.unclip();
    if (opened > 0) c.endFade(1 - 0.85 * opened);
    if (open >= 0) folder(c);
    if (drag.moving) {  // under the pointer, a little larger
      double x = drag.x - drag.dx, y = drag.y - drag.dy;
      cairo_save(c.cr);
      cairo_translate(c.cr, x + CW / 2, y + 50); cairo_scale(c.cr, 1.08, 1.08); cairo_translate(c.cr, -x - CW / 2, -y - 50);
      if (drag.inside) icon(c, cells[open].ids[drag.index], x, y, false); else cell(c, cells[drag.index], x, y, false, false);
      cairo_restore(c.cr);
    }
  }
  void folder(Canvas& c) {
    auto& ids = cells[open].ids;
    int across = inCols(), n = int(ids.size()), rows = (n + across - 1) / across, seen = std::clamp(int((h - 260) / CH), 1, std::min(rows, 3));
    double pw = across * CW + 48, ph = seen * CH + 84;
    panel = {(w - pw) / 2, std::max(110.0, (h - ph) / 2 - 20), pw, ph};
    inner = {panel.x + 24, panel.y + 66, across * CW, seen * CH};
    c.beginFade();
    c.fill(panel, rgb(0xFFFFFF, 0.17), 30);
    c.stroke(panel, rgb(0xFFFFFF, 0.24), 30);
    zone(c, panel, [this](const Mouse&) { if (focus == &title) { focusField(&search); save(); } });
    // its name, to be changed with a click
    Rect tf{panel.x + 60, panel.y + 16, panel.w - 120, 36};
    bool on = focus == &title;
    if (on || hovering(tf)) c.fill(tf, rgb(0xFFFFFF, on ? 0.18 : 0.10), 10);
    string s = title.text.empty() && !on ? "Folder" : title.text;
    double tw = std::min(tf.w - 20, c.textWidth(s, {17, true})), tx = tf.x + (tf.w - tw) / 2;
    if (on && title.anchor != title.cursor) {
      size_t a = std::min(title.anchor, title.cursor), b = std::max(title.anchor, title.cursor);
      double x1 = c.textWidth(s.substr(0, a), {17, true}), x2 = c.textWidth(s.substr(0, b), {17, true});
      c.fill({tx + x1, tf.y + 7, std::min(tw, x2) - x1, 22}, Color{theme().accent.r, theme().accent.g, theme().accent.b, 0.7}, 4);
    }
    c.text(s, tf.inset(10, 0), rgb(0xFFFFFF), {17, true, false, false, 0});
    if (on) c.fill({tx + std::min(tw, c.textWidth(s.substr(0, title.cursor), {17, true})), tf.y + 8, 1.5, 20}, rgb(0xFFFFFF));
    zone(c, tf, [this](const Mouse&) { if (focus != &title) { title.set(title.text, true); focusField(&title); } else title.anchor = title.cursor = title.text.size(); });
    if (follow) { inScroll = std::min(inScroll, (cursor / across) * CH); inScroll = std::max(inScroll, (cursor / across + 1) * CH - inner.h); follow = false; }
    c.clip(inner);
    if (drag.inside) edges(inner, inScroll);
    scrollbar(c, inner, inScroll, rows * CH);
    for (int i = 0; i < n; i++) {
      if (drag.moving && drag.inside && int(drag.index) == i) continue;
      auto [x, y] = glide(">" + ids[i], (i % across) * CW, (i / across) * CH);
      Rect r{inner.x + x, inner.y + y - inScroll, CW, CH};
      icon(c, ids[i], r.x, r.y, !drag.moving && (hovering(r) || i == cursor));
      zone(c, r.inset(8, 4), [this, i, r](const Mouse& m) { press(size_t(i), true, m, r.x, r.y); }, [this](const Mouse& m) { move(m); });
    }
    c.unclip();
    c.endFade(opened);
  }
};
