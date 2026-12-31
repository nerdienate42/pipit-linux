// Part of panel.cpp: how notifications look, on the screen and in the notification centre, and what rings when.

Notices notices;
int unread = 0;
std::map<unsigned, std::function<void(const string&)>> ours;  // answers to notifications of the panel itself
bool quietNow() { return config::get("quiet") == "on"; }

int noticeApp(const Notice& n) { string s = lower(n.app); if (s.size() > 8 && s.substr(s.size() - 8) == ".desktop") s.resize(s.size() - 8); return appOf(s, ""); }
string noticeFrom(const Notice& n) {
  int a = noticeApp(n);
  if (a >= 0) return state.apps[a].name;
  if (n.app.empty() || n.app.rfind("perch-", 0) == 0) return "Pipit";
  string s = n.app;
  s[0] = char(toupper(s[0]));
  return s;
}
void noticeIcon(Canvas& c, const Notice& n, Rect r) {
  if (n.picture) return c.image(n.picture.get(), r);
  int a = noticeApp(n);
  bool line = !n.icon.empty() && n.icon[0] != '/' && n.icon.rfind("perch-", 0) != 0 && a < 0 && n.app.rfind("perch-", 0) == 0;
  if (line) {  // one of the small signs, on a tile of its own
    c.gradient(r, r.w * 0.24, rgb(0x6C8CFF), rgb(0x3D55D9));
    return c.icon(n.icon, r.inset(r.w * 0.2), rgb(0xFFFFFF));
  }
  bool own = !n.icon.empty() && (n.icon[0] == '/' || n.icon.rfind("perch-", 0) == 0);
  drawAppIcon(c, own || a < 0 ? n.icon : state.apps[a].icon, noticeFrom(n), r);
}
string ago(time_t t) {
  long d = long(time(nullptr) - t);
  if (d < 60) return "now";
  if (d < 3600) return std::to_string(d / 60) + " min ago";
  if (t >= agenda::midnight(time(nullptr))) return agenda::clockText(t);
  if (t >= agenda::midnight(time(nullptr), -1)) return "Yesterday";
  char b[32];
  tm r = agenda::local(t);
  strftime(b, sizeof b, "%-d %b", &r);
  return b;
}
void openNotice(const Notice& n) {
  bool plain = false;
  for (auto& [k, l] : n.actions) plain |= k == "default";
  if (plain) notices.act(n.id, "default");
  else if (n.open.rfind("app:", 0) == 0) { vector<string> v; for (auto& w : split(n.open.substr(4), ' ')) if (!w.empty()) v.push_back(w); if (!v.empty()) launch(v); }
  else if (!n.open.empty()) openPath(n.open);
  else if (int a = noticeApp(n); a >= 0) for (auto& t : state.tasks) if (t.app == a) { tellWm(t.win, "_NET_ACTIVE_WINDOW", 2); break; }
  notices.close(n.id, 2);
}
void answerNotice(const Notice& n, const string& key) {
  unsigned id = n.id;
  if (auto o = ours.find(id); o != ours.end()) { auto f = o->second; ours.erase(o); f(key); } else notices.act(id, key);
  notices.close(id, 2);
}

// Draws one notification and says how tall it is. Without a view it is only measured.
constexpr double NoticeW = 344;
double drawNotice(Canvas& c, View* v, const Notice& n, double x, double y, bool closer) {
  const Theme& t = theme();
  const double w = NoticeW, tx = 62, tw = w - tx - 16;
  double body = n.text.empty() ? 0 : std::min(c.textHeight(n.text, tw, {12.5, false, false, true}), 66.0);
  vector<std::pair<string, string>> acts;
  for (auto& a : n.actions) if (a.first != "default" && !a.second.empty() && acts.size() < 3) acts.push_back(a);
  double h = std::max(64.0, 30 + 20 + (body > 0 ? body + 2 : 0) + 12) + (acts.empty() ? 0 : 38);
  if (!v) return h;
  Rect all{x, y, w, h};
  v->zone(c, all, [n](const Mouse& m) { if (m.button == 1) app.later([n] { if (n.ring) return; openNotice(n); }); });
  noticeIcon(c, n, {x + 14, y + 14, 36, 36});
  bool hot = closer && v->hovering(all);
  c.text(noticeFrom(n), {x + tx, y + 10, tw - 76, 18}, t.glassDim, {11.5, true});
  if (!hot) c.text(ago(n.when), {x + w - 96, y + 10, 80, 18}, t.glassDim, {11.5, false, false, false, 1});
  c.text(n.title.empty() ? n.text : n.title, {x + tx, y + 28, tw, 20}, t.glassInk, {13.5, true});
  if (body > 0 && !n.title.empty()) { c.clip({x + tx, y + 49, tw, body}); c.text(n.text, {x + tx, y + 49, tw, body}, t.glassInk, {12.5, false, false, true}); c.unclip(); }
  if (!acts.empty()) {
    double bw = (tw - 8 * double(acts.size() - 1)) / double(acts.size()), bx = x + tx;
    for (size_t i = 0; i < acts.size(); i++, bx += bw + 8)
      v->button(c, {bx, y + h - 42, bw, 30}, acts[i].second, [n, k = acts[i].first] { app.later([n, k] { answerNotice(n, k); }); }, n.ring && i + 1 == acts.size() ? View::Primary : View::Plain);
  }
  if (hot && !n.ring) v->iconButton(c, {x + w - 36, y + 7, 24, 24}, "close", [id = n.id] { app.later([id] { notices.close(id, 2); }); });
  return h;
}

// The cards that slide in at the top right
class Banner : public View {
 public:
  struct Card { unsigned id; double in = 0, y = -1; long long until = 0; bool leaving = false; double tall = 0; Notice what; };
  vector<Card> cards;
  int watcher = 0;
  Banner() : View("notifications", NoticeW + 44, 100, Popup) { grabs = false; }
  void closeRequest() override { cards.clear(); hide(); }
  static double measure(const Notice& n) {
    static cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_A8, 1, 1);
    static cairo_t* cr = cairo_create(s);
    Canvas c(cr);
    return drawNotice(c, nullptr, n, 0, 0, false);
  }
  void show_(const Notice& n) {
    long long until = n.urgency == 2 || n.ring ? 0 : Dock::now() + (n.stay ? n.stay : 6500);
    bool here = false;
    for (auto& k : cards) if (k.id == n.id) { k.what = n; k.until = until; k.leaving = false; k.tall = measure(n); here = true; }
    if (!here) cards.insert(cards.begin(), {n.id, 0, -1, until, false, measure(n), n});
    int more = 0;
    for (auto& k : cards) if (!k.what.ring && !k.leaving && ++more > 3) k.leaving = true;
    arrange();
    if (!visible) show();
    if (!watcher) watcher = app.timer(300, [this] { look(); }, true);
    redraw();
  }
  void leave(unsigned id) { for (auto& k : cards) if (k.id == id) k.leaving = true; redraw(); }
  void look() {
    if (mouseIn && !cards.empty()) { for (auto& k : cards) if (k.until) k.until = std::max(k.until, Dock::now() + 2500); return; }
    for (auto& k : cards) if (k.until && !k.leaving && Dock::now() > k.until) { k.leaving = true; unsigned id = k.id; app.later([id] { notices.expired(id); }); redraw(); }
  }
  void arrange() {
    double tall = 16;
    for (auto& k : cards) tall += k.tall + 10;
    auto s = primary();
    int W = app.px(NoticeW + 44), H = std::min(app.px(tall + 16), s.h - app.px(MenuH));
    if (pw != W || ph != H || px != s.x + s.w - W || py != s.y + app.px(MenuH)) moveResize(s.x + s.w - W, s.y + app.px(MenuH), W, H);
  }
  void paint(Canvas& c) override {
    double y = 10;
    for (size_t i = 0; i < cards.size(); i++) {
      auto& k = cards[i];
      double to = k.leaving ? 0 : 1;
      k.in = approach(k.in, to, 0.17);
      if (std::abs(k.in - to) < 0.004) k.in = to; else animate();
      if (k.leaving && k.in <= 0) { cards.erase(cards.begin() + long(i--)); app.later([this] { if (cards.empty()) { if (visible) hide(); app.cancel(watcher); watcher = 0; } else arrange(); }); continue; }
      if (k.y < 0) k.y = y;
      k.y = approach(k.y, y, 0.17);
      if (k.y != y) animate();
      double x = w - NoticeW - 14 + (1 - k.in) * (NoticeW + 20);
      c.glass({x, k.y, NoticeW, k.tall}, 18, Glass::Panel, true);
      drawNotice(c, this, k.what, x, k.y, true);
      y += (k.tall + 10) * (k.leaving ? k.in : 1);
    }
  }
};

class NewsFly : public Flyout {
 public:
  double scroll = 0;
  std::function<void()> opens;
  NewsFly() : Flyout("news", NoticeW + 24, 300) {}
  double content() const { double t = 0; for (auto& n : notices.list) t += Banner::measure(n) + 8; return t; }
  void fit() { auto s = primary(); tall = std::min(std::max(content(), 96.0) + 104, s.h / app.scale - 130); }
  void opening() override { if (opens) opens(); unread = 0; scroll = 0; fit(); }
  void refit() { unread = 0; fit(); if (app.px(tall) != ph) moveResize(px, py, pw, app.px(tall)); redraw(); }
  void paint(Canvas& c) override {
    const Theme& t = theme();
    frame(c);
    c.text("Notifications", {20, 12, 180, 28}, t.glassInk, {15, true});
    if (!notices.list.empty()) button(c, {w - 98, 12, 84, 28}, "Clear All", [] { app.later([] { notices.clear(); }); }, Flat);
    Rect list{0, 50, w, h - 50 - 54};
    if (notices.list.empty()) {
      c.icon("bell", {w / 2 - 14, list.y + 12, 28, 28}, t.glassDim);
      c.text("Nothing new", {0, list.y + 46, w, 24}, t.glassDim, {13, false, false, false, 0});
    }
    c.clip(list);
    scrollbar(c, list, scroll, content());
    double y = list.y - scroll;
    for (auto& n : notices.list) {
      double k = Banner::measure(n);
      if (y + k > list.y && y < list.y + list.h) { card(c, {12, y, NoticeW, k}, 16); drawNotice(c, this, n, 12, y, true); }
      y += k + 8;
    }
    c.unclip();
    bool q = quietNow();
    c.icon(q ? "belloff" : "bell", {20, h - 38, 20, 20}, q ? t.accent : t.glassInk);
    c.text("Do not disturb", {50, h - 44, 160, 32}, t.glassInk, {13});
    toggle(c, {w - 62, h - 44, 42, 32}, q, [q] { config::set("quiet", q ? "off" : "on"); });
  }
};

// Alarms, timers and calendar events
class Ringer {
 public:
  std::function<void(const Notice&)> tell;
  void check() {
    time_t now = time(nullptr);
    read();
    if (now < last - 5) last = now;  // the clock was set back
    vector<Notice> due;
    bool changedTimers = false, changedAlarms = false;
    for (size_t i = 0; i < timers.size(); i++) if (timers[i].due && timers[i].due <= now) {
      Notice n;
      n.app = "perch-clock"; n.title = timers[i].label.empty() ? "Time is up" : timers[i].label; n.text = "The timer for " + span(timers[i].length) + " has ended"; n.ring = now - timers[i].due < 900;
      if (timers[i].left < 0) n.text = "Snoozed until " + agenda::clockText(timers[i].due);
      if (n.ring) n.actions = {{"stop", "Stop"}}; else if (timers[i].left >= 0) n.text += " at " + agenda::clockText(timers[i].due);
      if (n.ring && timers[i].left < 0) n.actions.insert(n.actions.begin(), {"snooze", "Snooze"});
      due.push_back(n);
      timers.erase(timers.begin() + long(i--));
      changedTimers = true;
    }
    for (auto& a : alarms) if (time_t t = agenda::next(a, last); t && t <= now) {
      Notice n;
      n.app = "perch-clock"; n.title = a.label.empty() ? "Alarm" : a.label; n.text = agenda::clockText(t); n.ring = now - t < 900;
      if (n.ring) n.actions = {{"snooze", "Snooze"}, {"stop", "Stop"}}; else { n.title = "Missed: " + n.title; }
      due.push_back(n);
      if (!a.days) a.on = false, changedAlarms = true;
    }
    for (auto& e : events) if (e.remind != -1) agenda::occurrences(e, last + e.remind * 60 - 60, now + e.remind * 60 + 1, [&](time_t s) {
      time_t at = s - e.remind * 60;
      if (at <= last || at > now) return;
      Notice n;
      n.app = "perch-calendar"; n.title = e.title; n.open = "app:perch-calendar";
      n.text = e.allDay ? "All day" : agenda::clockText(s);
      if (s >= agenda::midnight(now, 1)) { char b[32]; tm r = agenda::local(s); strftime(b, sizeof b, "%A", &r); n.text = string(s < agenda::midnight(now, 2) ? "Tomorrow" : b) + (e.allDay ? "" : " at " + n.text); }
      if (!e.place.empty()) n.text += "\n" + e.place;
      n.stay = 20000;
      due.push_back(n);
    });
    last = now;
    if (changedTimers) agenda::save(timers);
    if (changedAlarms) agenda::save(alarms);
    for (auto& n : due) tell(n);
    // The minute is looked at anyway; anything in between gets a timer of its own
    time_t soon = 0;
    for (auto& t : timers) if (t.due && (!soon || t.due < soon)) soon = t.due;
    for (auto& a : alarms) if (time_t t = agenda::next(a, now); t && (!soon || t < soon)) soon = t;
    if (extra) app.cancel(extra), extra = 0;
    if (soon && soon - now < 62) extra = app.timer(int(std::max<time_t>(0, soon - now)) * 1000 + 20, [this] { extra = 0; check(); });
  }
  static string span(int s) {
    string o;
    auto add = [&](int n, const char* one) { if (n) o += (o.empty() ? "" : " ") + std::to_string(n) + " " + one + (n == 1 ? "" : "s"); };
    add(s / 3600, "hour"); add(s / 60 % 60, "minute"); add(s % 60, "second");
    return o;
  }
  void snooze(const string& label) { auto v = agenda::timers(); v.push_back({agenda::freeId(v), time(nullptr) + 540, -1, 540, label}); agenda::save(v); }
  vector<agenda::Event> events;
 private:
  time_t last = time(nullptr);
  int extra = 0;
  vector<agenda::Alarm> alarms;
  vector<agenda::Timer> timers;
  long long seen = -1;
  void read() {
    long long k = 0;
    for (auto f : {"alarms", "timers", "calendar.ics"}) { struct stat s; k = k * 31 + (stat(agenda::file(f).c_str(), &s) ? 0 : s.st_mtim.tv_sec * 1000000000LL + s.st_mtim.tv_nsec + (long long)s.st_ino); }
    if (k == seen) return;
    seen = k;
    alarms = agenda::alarms(); timers = agenda::timers(); events = agenda::events();
  }
};
Ringer ringer;
