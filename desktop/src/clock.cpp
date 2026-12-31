// perch-clock: the time elsewhere, alarms, a stopwatch and timers. The panel rings, so the window may be closed.
#include "agenda.h"
#include "dialog.h"
#include <cmath>
#include <sys/stat.h>
#include <unistd.h>

using namespace perch;

namespace {
App& app = App::get();
double nowExact() { timespec t; clock_gettime(CLOCK_REALTIME, &t); return double(t.tv_sec) + double(t.tv_nsec) / 1e9; }
double steady() { timespec t; clock_gettime(CLOCK_BOOTTIME, &t); return double(t.tv_sec) + double(t.tv_nsec) / 1e9; }

void dial(Canvas& c, double cx, double cy, double r, int seconds, bool night, bool hand) {  // seconds of the day
  const Theme& t = theme();
  Color face = night ? (t.dark ? rgb(0x14151B) : rgb(0x2A2C36)) : (t.dark ? rgb(0xDDE0E8) : rgb(0xFFFFFF)), ink = night ? rgb(0xFFFFFF) : rgb(0x1B1C22);
  c.fill({cx - r, cy - r, 2 * r, 2 * r}, face, r);
  c.stroke({cx - r, cy - r, 2 * r, 2 * r}, t.hair, r);
  for (int i = 0; i < (r > 40 ? 60 : 12); i++) {
    double a = i * M_PI / (r > 40 ? 30 : 6);
    bool big = r <= 40 || i % 5 == 0;
    double q = r * (big ? 0.82 : 0.88);
    c.line(cx + q * std::sin(a), cy - q * std::cos(a), cx + r * 0.92 * std::sin(a), cy - r * 0.92 * std::cos(a), Color{ink.r, ink.g, ink.b, big ? 0.75 : 0.3}, big ? std::max(1.0, r / 42) : 1);
  }
  cairo_set_line_cap(c.cr, CAIRO_LINE_CAP_ROUND);
  auto point = [&](double turn, double len, double wide, Color k) { double a = turn * 2 * M_PI; c.line(cx, cy, cx + len * std::sin(a), cy - len * std::cos(a), k, wide); };
  point(seconds / 43200.0, r * 0.5, std::max(1.8, r / 18), ink);
  point(seconds / 3600.0, r * 0.74, std::max(1.4, r / 26), ink);
  if (hand) point(seconds / 60.0, r * 0.8, std::max(1.0, r / 60), rgb(0xFF7A2E));
  cairo_set_line_cap(c.cr, CAIRO_LINE_CAP_BUTT);
  double k = std::max(1.6, r / 24);
  c.fill({cx - k, cy - k, 2 * k, 2 * k}, hand ? rgb(0xFF7A2E) : ink, k);
}

class Clock : public View {
 public:
  string page = "world";
  Dialog dialog;
  double scroll = 0;
  Clock() : View("Clock", 560, 620) {
    find.placeholder = "Search for a city";
    find.onChange = [this] { zoneScroll = 0; };
    label.placeholder = "Alarm";
    own.placeholder = "Minutes";
    own.onEnter = [this] { int m = atoi(own.text.c_str()); if (m > 0 && m <= 1440) begin(m * 60); else chime("error"); own.set(""); };
    watch();
    show();
  }
  void go(const string& p) { page = p; scroll = 0; focus = nullptr; redraw(); }

  // ---- redraws only as often as something moves
  int ticker = 0;
  double period = 0;
  void watch() {
    double want = page == "stop" && since > 0 ? 0.045 : 1;
    if (want == 1) want = 1.002 - std::fmod(nowExact(), 1.0);
    ticker = app.timer(int(want * 1000), [this] { if (page != "alarm") redraw(); look(); watch(); });
  }
  void look() {  // the panel takes what has rung out of the files
    static long long seen = 0;
    long long k = 0;
    for (auto f : {"alarms", "timers"}) { struct stat s; k = k * 31 + (stat(agenda::file(f).c_str(), &s) ? 0 : s.st_mtim.tv_sec * 1000000000LL + s.st_mtim.tv_nsec); }
    if (k == seen) return;
    seen = k;
    alarms = agenda::alarms(); timers = agenda::timers();
    redraw();
  }

  // ---- elsewhere
  bool adding = false;
  double zoneScroll = 0;
  TextField find;
  vector<string> zones;
  static vector<string> places() { vector<string> v; for (auto& s : split(config::get("clocks", "America/New_York,Europe/London,Asia/Tokyo"), ',')) if (!s.empty() && s != "-") v.push_back(s); return v; }
  static void setPlaces(const vector<string>& v) { string s; for (auto& p : v) s += (s.empty() ? "" : ",") + p; config::set("clocks", s.empty() ? "-" : s); }
  static string city(string z) { z = z.substr(z.rfind('/') + 1); for (char& c : z) if (c == '_') c = ' '; return z; }
  static bool offset(const string& zone, long& out) {
    try { out = long(std::chrono::locate_zone(zone)->get_info(std::chrono::system_clock::now()).offset.count()); return true; } catch (...) { return false; }
  }
  static string dayPart(int seconds) {
    if (config::get("clock") == "12") { char b[16]; int h = seconds / 3600; snprintf(b, sizeof b, "%d:%02d", (h + 11) % 12 + 1, seconds / 60 % 60); return b; }
    char b[16]; snprintf(b, sizeof b, "%02d:%02d", seconds / 3600, seconds / 60 % 60); return b;
  }
  void world(Canvas& c) {
    const Theme& t = theme();
    time_t now = time(nullptr);
    tm l = agenda::local(now);
    int secs = l.tm_hour * 3600 + l.tm_min * 60 + l.tm_sec;
    double y = BarH + 14;
    dial(c, 120, y + 82, 78, secs, l.tm_hour < 6 || l.tm_hour >= 19, true);
    string big = dayPart(secs);
    double bw = c.text(big, {232, y + 24, w - 250, 66}, t.ink, {54, true});
    if (config::get("clock") == "12") c.text(l.tm_hour < 12 ? "AM" : "PM", {238 + bw, y + 52, 60, 30}, t.dim, {18, true});
    char b[64];
    strftime(b, sizeof b, "%A, %-d %B %Y", &l);
    c.text(b, {234, y + 90, w - 250, 24}, t.dim, {14});
    Rect list{14, y + 182, w - 28, h - y - 182 - 14};
    auto v = places();
    c.clip(list);
    scrollbar(c, list, scroll, double(v.size()) * 72);
    if (v.empty()) c.text("Add a city with the plus above", {list.x, list.y + 30, list.w, 30}, t.dim, {13.5, false, false, false, 0});
    for (size_t i = 0; i < v.size(); i++) {
      Rect r{list.x, list.y + double(i) * 72 - scroll, list.w - 2, 64};
      long off;
      if (!offset(v[i], off)) continue;
      c.fill(r, t.dark ? t.raised : t.surface, 14);
      c.stroke(r, t.hair, 14);
      time_t there = now + off;
      tm g{};
      gmtime_r(&there, &g);
      int s = g.tm_hour * 3600 + g.tm_min * 60 + g.tm_sec;
      dial(c, r.x + 36, r.y + 32, 22, s, g.tm_hour < 6 || g.tm_hour >= 19, false);
      c.text(city(v[i]), {r.x + 74, r.y + 11, r.w - 230, 22}, t.ink, {14.5, true});
      long d = off - l.tm_gmtoff;
      string diff = d == 0 ? "The same time" : (d > 0 ? "+" : "−") + std::to_string(std::labs(d) / 3600) + (d % 3600 ? ":" + string(std::labs(d) % 3600 / 60 < 10 ? "0" : "") + std::to_string(std::labs(d) % 3600 / 60) : "") + (std::labs(d) == 3600 ? " hour" : " hours");
      string day = g.tm_yday == l.tm_yday ? "Today" : (g.tm_year * 366 + g.tm_yday > l.tm_year * 366 + l.tm_yday) ? "Tomorrow" : "Yesterday";
      c.text(day + ", " + diff, {r.x + 74, r.y + 33, r.w - 230, 20}, t.dim, {12.5});
      bool hot = hovering(r);
      c.text(dayPart(s) + (config::get("clock") == "12" ? (g.tm_hour < 12 ? " AM" : " PM") : ""), {r.x + r.w - 176 - (hot ? 32 : 0), r.y, 160, r.h}, t.ink, {24, true, false, false, 1});
      if (hot) iconButton(c, {r.x + r.w - 40, r.y + 18, 28, 28}, "close", [i] { auto v = places(); v.erase(v.begin() + long(i)); setPlaces(v); });
    }
    c.unclip();
  }
  void addPlace() {
    if (zones.empty()) {
      for (auto& l : split(readFile("/usr/share/zoneinfo/tzdata.zi"), '\n')) { auto f = split(l, ' '); string z = f.size() > 2 && f[0] == "Z" ? f[1] : f.size() > 2 && f[0] == "L" ? f[2] : ""; if (z.find('/') != string::npos && z.rfind("Etc/", 0) && z.rfind("US/", 0)) zones.push_back(z); }
      std::sort(zones.begin(), zones.end(), [](auto& a, auto& b) { return city(a) < city(b); });
    }
    adding = true; find.set(""); zoneScroll = 0; focusField(&find);
  }
  void adder(Canvas& c) {
    const Theme& t = theme();
    Rect d{(w - 400) / 2, 70, 400, h - 120};
    drawSheet(this, c, d);
    c.text("Add a City", {d.x + 20, d.y + 14, 200, 28}, t.ink, {15, true});
    button(c, {d.x + d.w - 96, d.y + 14, 80, 30}, "Cancel", [this] { adding = false; focus = nullptr; });
    field(c, {d.x + 16, d.y + 54, d.w - 32, 34}, find, "search");
    Rect l{d.x + 16, d.y + 98, d.w - 32, d.h - 112};
    string q = lower(trim(find.text));
    vector<const string*> v;
    for (auto& z : zones) if (q.empty() || lower(city(z)).find(q) != string::npos || lower(z).find(q) != string::npos) v.push_back(&z);
    c.clip(l);
    scrollbar(c, l, zoneScroll, double(v.size()) * 32);
    for (size_t i = 0; i < v.size(); i++) {
      Rect r{l.x, l.y + double(i) * 32 - zoneScroll, l.w - 12, 32};
      if (r.y + 32 < l.y || r.y > l.y + l.h) continue;
      Color ink = row(c, r, false);
      c.text(city(*v[i]), {r.x + 12, r.y, r.w * 0.6, 32}, ink, {13.5});
      c.text(v[i]->substr(0, v[i]->find('/')), {r.x + r.w - 140, r.y, 128, 32}, t.dim, {12, false, false, false, 1});
      zone(c, r, [this, z = *v[i]](const Mouse&) { auto p = places(); if (std::find(p.begin(), p.end(), z) == p.end()) p.push_back(z); setPlaces(p); adding = false; focus = nullptr; });
    }
    c.unclip();
  }

  // ---- alarms
  vector<agenda::Alarm> alarms;
  bool editing = false;
  agenda::Alarm edit;
  TextField when, label;
  static string daysText(unsigned d) {
    if (!d) return "Once";
    if (d == 127) return "Every day";
    if (d == 31) return "Weekdays";
    if (d == 96) return "Weekends";
    static const char* n[] = {"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};
    string s;
    for (int i = 0; i < 7; i++) if (d >> i & 1) s += (s.empty() ? "" : ", ") + string(n[i]);
    return s;
  }
  void editAlarm(agenda::Alarm a) { edit = a; editing = true; when.set(agenda::clockText(a.minute), true); label.set(a.label); when.onEnter = label.onEnter = [this] { keepAlarm(); }; focusField(&when); }
  void keepAlarm() {
    int m = agenda::parseClock(when.text);
    if (m < 0) { chime("error"); focusField(&when); when.anchor = 0; return; }
    edit.minute = m; edit.label = trim(label.text); edit.on = true;
    if (!edit.id) { edit.id = agenda::freeId(alarms); alarms.push_back(edit); } else for (auto& a : alarms) if (a.id == edit.id) a = edit;
    keepAlarms();
    editing = false; focus = nullptr;
  }
  void keepAlarms() { std::sort(alarms.begin(), alarms.end(), [](auto& a, auto& b) { return a.minute < b.minute; }); agenda::save(alarms); }
  static string until(time_t t) {
    long m = long(t - time(nullptr) + 59) / 60;
    string s = m >= 1440 ? std::to_string(m / 1440) + (m / 1440 == 1 ? " day " : " days ") : "";
    if (m % 1440 / 60) s += std::to_string(m % 1440 / 60) + " h ";
    return "in " + s + (m < 1440 ? std::to_string(m % 60) + " min" : "");
  }
  void alarmPage(Canvas& c) {
    const Theme& t = theme();
    Rect list{14, BarH + 8, w - 28, h - BarH - 60};
    c.clip(list);
    scrollbar(c, list, scroll, double(alarms.size()) * 84);
    if (alarms.empty()) {
      c.icon("alarm", {w / 2 - 22, list.y + 120, 44, 44}, t.dim);
      c.text("No alarms", {0, list.y + 176, w, 28}, t.dim, {15, false, false, false, 0});
    }
    for (size_t i = 0; i < alarms.size(); i++) {
      auto& a = alarms[i];
      Rect r{list.x, list.y + double(i) * 84 - scroll, list.w - 2, 76};
      c.fill(r, t.dark ? t.raised : t.surface, 14);
      c.stroke(r, t.hair, 14);
      c.text(agenda::clockText(a.minute), {r.x + 18, r.y + 8, 220, 40}, a.on ? t.ink : t.dim, {30, true});
      string s = (a.label.empty() ? "" : a.label + ", ") + (a.label.empty() ? daysText(a.days) : lower(daysText(a.days).substr(0, 1)) + daysText(a.days).substr(1));
      if (time_t n = agenda::next(a, time(nullptr))) s += ", " + until(n);
      c.text(s, {r.x + 18, r.y + 47, r.w - 100, 20}, t.dim, {12.5});
      zone(c, r, [this, a](const Mouse&) { editAlarm(a); });
      toggle(c, {r.x + r.w - 60, r.y, 42, r.h}, a.on, [this, i] { alarms[i].on = !alarms[i].on; agenda::save(alarms); });
    }
    c.unclip();
    c.text("Alarms ring while you are logged in and the computer is awake.", {14, h - 40, w - 28, 28}, t.dim, {12, false, false, false, 0});
  }
  void alarmSheet(Canvas& c) {
    const Theme& t = theme();
    Rect d{(w - 400) / 2, 110, 400, 330};
    drawSheet(this, c, d);
    c.text(edit.id ? "Edit Alarm" : "New Alarm", {d.x + 24, d.y + 18, 260, 26}, t.ink, {15, true});
    c.text("Time", {d.x + 24, d.y + 62, 90, 34}, t.dim);
    field(c, {d.x + 110, d.y + 62, 120, 34}, when);
    wheelZone(c, {d.x + 110, d.y + 62, 120, 34}, [this](double v) { int m = agenda::parseClock(when.text); if (m >= 0) when.set(agenda::clockText((m + (v > 0 ? -5 : 5) + 1440) % 1440)); });
    c.text("Name", {d.x + 24, d.y + 108, 90, 34}, t.dim);
    field(c, {d.x + 110, d.y + 108, d.w - 134, 34}, label);
    c.text("Repeat", {d.x + 24, d.y + 160, 90, 34}, t.dim);
    const char* n[] = {"M", "T", "W", "T", "F", "S", "S"};
    double step = (d.w - 134 - 36) / 6;
    for (int i = 0; i < 7; i++) {
      Rect b{d.x + 110 + i * step, d.y + 159, 36, 36};
      bool on = edit.days >> i & 1;
      c.fill(b, on ? t.accent : Color{t.ink.r, t.ink.g, t.ink.b, 0.08}, 18);
      c.text(n[i], b, on ? t.onAccent : t.ink, {13, true, false, false, 0});
      zone(c, b, [this, i](const Mouse&) { edit.days ^= 1u << i; });
    }
    c.text(edit.days ? daysText(edit.days) : "Once, the next time it is that late", {d.x + 110, d.y + 204, d.w - 130, 22}, t.dim, {12.5});
    double y = d.y + d.h - 54;
    if (edit.id) button(c, {d.x + 24, y, 96, 34}, "Delete", [this] { alarms.erase(std::remove_if(alarms.begin(), alarms.end(), [this](auto& a) { return a.id == edit.id; }), alarms.end()); agenda::save(alarms); editing = false; focus = nullptr; }, Danger);
    button(c, {d.x + d.w - 216, y, 92, 34}, "Cancel", [this] { editing = false; focus = nullptr; });
    button(c, {d.x + d.w - 116, y, 92, 34}, "Save", [this] { keepAlarm(); }, Primary);
  }

  // ---- stopwatch
  double since = 0, before = 0;  // when it was started, and what ran until then
  vector<double> laps;
  double passed() const { return before + (since > 0 ? steady() - since : 0); }
  static string exact(double s) {
    char b[32];
    int n = int(s);
    if (n >= 3600) snprintf(b, sizeof b, "%d:%02d:%02d.%02d", n / 3600, n / 60 % 60, n % 60, int(s * 100) % 100); else snprintf(b, sizeof b, "%02d:%02d.%02d", n / 60, n % 60, int(s * 100) % 100);
    return b;
  }
  void startStop() { if (since > 0) { before = passed(); since = 0; } else { since = steady(); app.cancel(ticker); watch(); } redraw(); }
  void lapReset() { if (since > 0) laps.push_back(passed()); else { before = 0; laps.clear(); } redraw(); }
  void stopPage(Canvas& c) {
    const Theme& t = theme();
    c.text(exact(passed()), {0, BarH + 40, w, 90}, t.ink, {66, true, true, false, 0});
    bool on = since > 0;
    button(c, {w / 2 - 146, BarH + 160, 138, 40}, on ? "Lap" : "Reset", [this] { lapReset(); }, Plain, on || passed() > 0);
    button(c, {w / 2 + 8, BarH + 160, 138, 40}, on ? "Stop" : passed() > 0 ? "Continue" : "Start", [this] { startStop(); }, on ? Danger : Primary);
    Rect list{60, BarH + 224, w - 120, h - BarH - 240};
    c.clip(list);
    scrollbar(c, list, scroll, double(laps.size()) * 34);
    double best = 1e18, worst = 0;
    for (size_t i = 0; i < laps.size(); i++) { double k = laps[i] - (i ? laps[i - 1] : 0); best = std::min(best, k); worst = std::max(worst, k); }
    for (size_t i = laps.size(), n = 0; i--; n++) {
      double y = list.y + double(n) * 34 - scroll, k = laps[i] - (i ? laps[i - 1] : 0);
      Color ink = laps.size() > 2 && k == best ? rgb(0x2FB457) : laps.size() > 2 && k == worst ? rgb(0xE0483E) : t.ink;
      c.text("Lap " + std::to_string(i + 1), {list.x + 8, y, 120, 34}, t.dim);
      c.text(exact(k), {list.x, y, list.w * 0.62, 34}, ink, {13.5, true, true, false, 1});
      c.text(exact(laps[i]), {list.x, y, list.w - 14, 34}, t.dim, {13, false, true, false, 1});
      c.fill({list.x, y + 33, list.w - 8, 1}, t.hair);
    }
    c.unclip();
  }

  // ---- timers
  vector<agenda::Timer> timers;
  TextField own;
  void begin(int seconds) { timers = agenda::timers(); timers.insert(timers.begin(), {agenda::freeId(timers), time(nullptr) + seconds, seconds, seconds, ""}); agenda::save(timers); scroll = 0; }
  void timerPage(Canvas& c) {
    const Theme& t = theme();
    double y = BarH + 12;
    const int mins[] = {1, 3, 5, 10, 15, 20, 30, 45, 60, 90};
    double bw = (w - 28 - 4 * 10) / 5;
    for (int i = 0; i < 10; i++) {
      Rect r{14 + (i % 5) * (bw + 10), y + (i / 5) * 58.0, bw, 48};
      c.fill(r, hovering(r) ? t.wash : t.dark ? t.raised : t.surface, 14);
      c.stroke(r, t.hair, 14);
      c.text(std::to_string(mins[i]) + " min", r, t.ink, {15, true, false, false, 0});
      zone(c, r, [this, m = mins[i]](const Mouse&) { begin(m * 60); });
    }
    y += 124;
    c.text("Another length", {18, y, 120, 34}, t.dim);
    field(c, {136, y, 120, 34}, own);
    button(c, {266, y, 80, 34}, "Start", [this] { own.onEnter(); }, Primary, atoi(own.text.c_str()) > 0);
    y += 50;
    Rect list{14, y, w - 28, h - y - 14};
    c.clip(list);
    scrollbar(c, list, scroll, double(timers.size()) * 92);
    double now = nowExact();
    for (size_t i = 0; i < timers.size(); i++) {
      auto& k = timers[i];
      Rect r{list.x, list.y + double(i) * 92 - scroll, list.w - 2, 84};
      c.fill(r, t.dark ? t.raised : t.surface, 14);
      c.stroke(r, t.hair, 14);
      int left = k.due ? std::max(0, int(std::ceil(double(k.due) - now))) : k.left;
      double part = k.length > 0 ? std::clamp((k.due ? double(k.due) - now : double(k.left)) / k.length, 0.0, 1.0) : 0, cx = r.x + 42, cy = r.y + 42;
      cairo_set_line_width(c.cr, 5);
      c.color(Color{t.ink.r, t.ink.g, t.ink.b, 0.10});
      cairo_arc(c.cr, cx, cy, 24, 0, 2 * M_PI); cairo_stroke(c.cr);
      c.color(k.due ? t.accent : t.dim);
      cairo_set_line_cap(c.cr, CAIRO_LINE_CAP_ROUND);
      if (part > 0.002) { cairo_arc(c.cr, cx, cy, 24, -M_PI / 2, -M_PI / 2 + 2 * M_PI * part); cairo_stroke(c.cr); }
      cairo_set_line_cap(c.cr, CAIRO_LINE_CAP_BUTT);
      char b[32];
      if (left >= 3600) snprintf(b, sizeof b, "%d:%02d:%02d", left / 3600, left / 60 % 60, left % 60); else snprintf(b, sizeof b, "%02d:%02d", left / 60, left % 60);
      c.text(b, {r.x + 88, r.y + 12, 200, 38}, t.ink, {29, true, true});
      string len = std::to_string(k.length / 60) + (k.length == 60 ? " minute" : " minutes");
      c.text((k.label.empty() ? len : k.label) + (k.due ? ", ends at " + agenda::clockText(k.due) : ", held"), {r.x + 88, r.y + 50, r.w - 260, 20}, t.dim, {12.5});
      button(c, {r.x + r.w - 146, r.y + 26, 94, 32}, k.due ? "Pause" : "Continue", [this, i] {
        auto& k = timers[i];
        if (k.due) { k.left = std::max(1, int(k.due - time(nullptr))); k.due = 0; } else k.due = time(nullptr) + k.left;
        agenda::save(timers);
      });
      iconButton(c, {r.x + r.w - 44, r.y + 26, 32, 32}, "close", [this, i] { timers.erase(timers.begin() + long(i)); agenda::save(timers); });
    }
    c.unclip();
  }

  void add() { if (page == "world") addPlace(); else if (page == "alarm") editAlarm({0, 420, 0, true, ""}); }
  bool key(const Key& k) override {
    if (dialog.key(this, k)) return true;
    if (adding || editing) {
      if (k.sym == XK_Escape) { adding = editing = false; focus = nullptr; redraw(); }
      else if (editing && k.sym == XK_Tab) { focusField(focus == &when ? &label : &when); focus->anchor = 0; focus->cursor = focus->text.size(); }
      return !k.ctrl && !k.alt;
    }
    if (k.ctrl && k.sym == XK_w) app.quit();
    else if (k.ctrl && k.sym == XK_n && (page == "world" || page == "alarm")) add();
    else if (k.ctrl && k.sym >= XK_1 && k.sym <= XK_4) go(vector<string>{"world", "alarm", "stop", "timer"}[k.sym - XK_1]);
    else if (page == "stop" && k.sym == XK_space) startStop();
    else if (page == "stop" && !k.ctrl && (k.sym == XK_l || k.sym == XK_r)) lapReset();
    else return !k.ctrl && !k.alt;
    return true;
  }
  vector<AppMenu> menus() override {
    if (dialog.open || adding || editing) return {};
    auto see = [this](const char* n, const char* id, const char* k) { return MenuItem{n, [this, id] { go(id); }, true, page == id, k}; };
    return {{"File", {{page == "alarm" ? "New Alarm…" : "Add City…", [this] { add(); }, page == "world" || page == "alarm", false, "Ctrl N"}, {"", nullptr}, {"Close Window", [] { app.quit(); }, true, false, "Ctrl W"}}},
            {"View", {see("World Clock", "world", "Ctrl 1"), see("Alarms", "alarm", "Ctrl 2"), see("Stopwatch", "stop", "Ctrl 3"), see("Timers", "timer", "Ctrl 4")}}};
  }
  void paint(Canvas& c) override {
    const Theme& t = theme();
    c.fill({0, 0, w, h}, t.bg);
    titlebar(c, {0, 0, w, BarH});
    drawChoice(this, c, {(w - 340) / 2 + 14, 10, 340, 32}, {{"world", "World"}, {"alarm", "Alarms"}, {"stop", "Stopwatch"}, {"timer", "Timers"}}, page, [this](string p) { go(p); });
    if (page == "world" || page == "alarm") iconButton(c, {w - 46, 10, 32, 32}, "plus", [this] { add(); });
    if (page == "world") world(c); else if (page == "alarm") alarmPage(c); else if (page == "stop") stopPage(c); else timerPage(c);
    if (adding) adder(c);
    if (editing) alarmSheet(c);
    dialog.paint(this, c);
  }
};
}  // namespace

int main(int argc, char** argv) {
  if (!app.open("perch-clock")) return 1;
  Clock k;
  for (int i = 1; i < argc; i++) for (string p : {"world", "alarm", "stop", "timer"}) if (p == argv[i]) k.go(p);
  k.look();
  return app.run();
}
