// perch-calendar: a month of days, what is planned on them, and reminders, which the panel shows.
#include "agenda.h"
#include "dialog.h"
#include <cmath>
#include <sys/stat.h>
#include <unistd.h>

using namespace perch;

namespace {
App& app = App::get();
string dateText(time_t t, const char* f = "%a, %-d %b %Y") { char b[64]; tm r = agenda::local(t); strftime(b, sizeof b, f, &r); return b; }
Color tint(const string& s) {  // the same title always gets the same colour
  static const unsigned k[] = {0x2F7CF6, 0x8B5CF6, 0xE0567A, 0xE38A1E, 0x23A55A, 0x1A9DB0, 0xC2554B, 0x5B6CE0};
  unsigned h = 7;
  for (unsigned char c : s) h = h * 31 + c;
  return rgb(k[h % 8]);
}

class Calendar : public View {
 public:
  vector<agenda::Event> events;
  time_t day = agenda::midnight(time(nullptr)), month = 0;  // chosen, and the first of the month that is shown
  Dialog dialog;
  Chooser chooser;
  double scroll = 0;
  struct Item { size_t event; time_t at; };
  std::map<string, vector<Item>> days;  // of the weeks that are shown
  string selected;                      // uid

  Calendar() : View("Calendar", 980, 690) {
    title.placeholder = "Title"; place.placeholder = "Place"; notes.placeholder = "Notes";
    toMonth(day);
    load();
    app.timer(1000, [this] { load(); }, true);
    show();
  }
  void toMonth(time_t t) { tm r = agenda::local(t); month = agenda::make(r.tm_year + 1900, r.tm_mon + 1, 1); gather(); }
  void step(int n) { tm r = agenda::local(month); month = agenda::make(r.tm_year + 1900, r.tm_mon + 1 + n, 1); gather(); }
  void pick(time_t t) { day = t; scroll = 0; if (agenda::local(t).tm_mon != agenda::local(month).tm_mon || agenda::local(t).tm_year != agenda::local(month).tm_year) toMonth(t); redraw(); }
  void load() {
    static long long seen = -1;
    struct stat s;
    long long k = stat(agenda::file("calendar.ics").c_str(), &s) ? 0 : s.st_mtim.tv_sec * 1000000000LL + s.st_mtim.tv_nsec;
    static string today;
    if (k == seen && today == agenda::dayName(time(nullptr))) return;
    today = agenda::dayName(time(nullptr));
    if (k != seen) events = agenda::events();
    seen = k;
    gather();
  }
  void save() { agenda::save(events); gather(); }
  time_t firstDay() const { return agenda::midnight(month, -((agenda::local(month).tm_wday + 6) % 7)); }
  void gather() {
    days.clear();
    time_t a = firstDay(), b = agenda::midnight(a, 42);
    for (size_t i = 0; i < events.size(); i++) {
      auto& e = events[i];
      agenda::occurrences(e, a, b, [&](time_t s) {
        time_t end = std::max(s + 1, s + e.end - e.start);
        for (time_t d = agenda::midnight(s); d < end && d < b; d = agenda::midnight(d, 1)) if (d >= a) days[agenda::dayName(d)].push_back({i, s});
      });
    }
    for (auto& [n, v] : days) std::stable_sort(v.begin(), v.end(), [&](auto& x, auto& y) { bool p = events[x.event].allDay, q = events[y.event].allDay; return p != q ? p : x.at < y.at; });
    redraw();
  }

  // ---- the sheet for one event
  bool editing = false, fresh = false;
  agenda::Event edit;
  time_t shownAt = 0;       // which of the repeated ones was opened
  int picking = 0;          // 1 the first day, 2 the last one
  time_t pickMonth = 0;
  double sheetShown = 0;
  TextField title, place, notes, from, to;
  void create(time_t d) {
    tm n = agenda::local(time(nullptr)), r = agenda::local(d);
    agenda::Event e;
    int hour = agenda::dayName(d) == agenda::dayName(time(nullptr)) ? std::min(22, n.tm_hour + 1) : 9;
    e.start = agenda::make(r.tm_year + 1900, r.tm_mon + 1, r.tm_mday, hour);
    e.end = e.start + 3600;
    e.remind = 15;
    fresh = true;
    openSheet(e, e.start);
  }
  void openSheet(const agenda::Event& e, time_t at) {
    edit = e; shownAt = at; editing = true; picking = 0; sheetShown = 0;
    title.set(e.title); place.set(e.place); notes.set(split(e.notes + "\n", '\n')[0]);
    auto hm = [](time_t t) { return agenda::clockText(t); };
    from.set(e.allDay ? hm(e.start + 9 * 3600) : hm(e.start)); to.set(e.allDay ? hm(e.start + 10 * 3600) : hm(e.end));
    for (auto f : {&title, &place, &notes, &from, &to}) f->onEnter = [this] { keep(); };
    focusField(&title);
  }
  time_t lastDay() const { return edit.allDay ? agenda::midnight(edit.end, -1) : agenda::midnight(edit.end); }
  static time_t onDay(time_t d, int minute) { tm r = agenda::local(d); return agenda::make(r.tm_year + 1900, r.tm_mon + 1, r.tm_mday, minute / 60, minute % 60); }
  void setDays(time_t a, time_t b) {  // keeps the hours
    int m = std::max(0, agenda::parseClock(from.text)), n = std::max(0, agenda::parseClock(to.text));
    if (edit.allDay) { edit.start = a; edit.end = agenda::midnight(b, 1); } else { edit.start = onDay(a, m); edit.end = onDay(b, n); }
  }
  void keep() {
    if (trim(title.text).empty()) { focusField(&title); chime("error"); return; }
    if (!edit.allDay) {
      int m = agenda::parseClock(from.text), n = agenda::parseClock(to.text);
      if (m < 0 || n < 0) { focusField(m < 0 ? &from : &to); chime("error"); return; }
      edit.start = onDay(edit.start, m); edit.end = onDay(lastDay(), n);
      if (edit.end < edit.start) edit.end = agenda::dayName(edit.end) == agenda::dayName(edit.start) ? onDay(agenda::midnight(edit.start, 1), n) : edit.start;  // past midnight
    }
    edit.title = trim(title.text); edit.place = trim(place.text);
    size_t nl = edit.notes.find('\n');
    edit.notes = trim(notes.text) + (nl == string::npos ? "" : edit.notes.substr(nl));
    if (edit.freq == "WEEKLY" && (edit.days & (edit.days - 1)) == 0) edit.days = 0;  // just the day it starts on
    if (edit.uid.empty()) { char b[64]; snprintf(b, sizeof b, "%lld-%d@pipit", (long long)time(nullptr), rand() % 100000); edit.uid = b; events.push_back(edit); }
    else for (auto& e : events) if (e.uid == edit.uid) e = edit;
    editing = false; focus = nullptr;
    selected = edit.uid;
    day = agenda::midnight(edit.freq.empty() || fresh ? edit.start : shownAt);
    toMonth(day);
    save();
  }
  void erase(const string& uid, time_t at) {
    auto gone = [this, uid] { events.erase(std::remove_if(events.begin(), events.end(), [&](auto& e) { return e.uid == uid; }), events.end()); editing = false; save(); };
    for (auto& e : events) if (e.uid == uid) {
      if (e.freq.empty()) dialog.ask(this, "Delete “" + e.title + "”?", "", {{"Cancel", nullptr}, {"Delete", gone, Danger}});
      else dialog.ask(this, "Delete “" + e.title + "”?", "This event repeats.", {{"Cancel", nullptr}, {"Only This One", [this, uid, at] { for (auto& e : events) if (e.uid == uid) e.without.insert(agenda::dayName(at)); editing = false; save(); }}, {"All", gone, Danger}});
      return;
    }
  }
  void bring(const string& path) {
    auto v = agenda::parse(readFile(path));
    if (v.empty()) return dialog.ask(this, "No events found", "This file holds no events that the calendar can read.", {{"OK", nullptr, Primary}});
    dialog.ask(this, v.size() == 1 ? "Add “" + v[0].title + "”?" : "Add " + std::to_string(v.size()) + " events?", v.size() == 1 ? dateText(v[0].start) + (v[0].allDay ? "" : ", " + agenda::clockText(v[0].start)) : "They go into your calendar.", {{"Cancel", nullptr}, {"Add", [this, v] {
      for (auto& n : v) { bool here = false; for (auto& e : events) if (e.uid == n.uid) { e = n; here = true; } if (!here) events.push_back(n); }
      pick(agenda::midnight(v[0].start));
      save();
    }, Primary}});
  }
  void dropdown(Canvas& c, Rect r, const string& now, vector<std::pair<string, std::function<void()>>> v) {
    const Theme& t = theme();
    c.fill(r, Color{t.ink.r, t.ink.g, t.ink.b, hovering(r) ? 0.10 : 0.06}, 9);
    c.text(now, {r.x + 12, r.y, r.w - 36, r.h}, t.ink);
    double cx = r.x + r.w - 17, cy = r.y + r.h / 2;
    c.line(cx - 4, cy - 2, cx, cy + 2, t.dim, 1.6); c.line(cx, cy + 2, cx + 4, cy - 2, t.dim, 1.6);
    zone(c, r, [this, r, v, now](const Mouse& m) {
      vector<MenuItem> items;
      for (auto& [n, f] : v) items.push_back({n, [this, f = f] { f(); redraw(); }, true, n == now});
      app.menu(m.rootX - app.px(m.x - r.x), m.rootY + app.px(r.y + r.h + 4 - m.y), items);
    });
  }
  static string remindText(int m, bool whole) {
    if (whole && m == -540) return "On the day, " + agenda::clockText(540);
    if (whole && m > 0 && m < 1440) return "The day before, " + agenda::clockText(1440 - m);
    return m == -1 ? "None" : m < 0 ? std::to_string(-m) + " minutes after" : m == 0 ? "When it starts" : m < 60 ? std::to_string(m) + " minutes before" : m < 1440 ? std::to_string(m / 60) + (m == 60 ? " hour before" : " hours before") : std::to_string(m / 1440) + (m == 1440 ? " day before" : " days before");
  }
  void sheet(Canvas& c) {
    const Theme& t = theme();
    sheetShown = approach(sheetShown, 1, 0.2);
    if (sheetShown < 1) animate();
    c.beginFade();
    Rect d{(w - 470) / 2, std::max(10.0, (h - 480) / 2) + 16 * (1 - sheetShown), 470, 480};
    drawSheet(this, c, d);
    const double lx = d.x + 24, fx = d.x + 116, fw = d.w - 140;
    double y = d.y + 20;
    c.text(edit.uid.empty() ? "New Event" : "Edit Event", {lx, y, 260, 26}, t.ink, {15, true});
    y += 40;
    field(c, {lx, y, d.w - 48, 36}, title); y += 48;
    c.text("All day", {lx, y, 90, 32}, t.dim);
    toggle(c, {fx, y, 42, 32}, edit.allDay, [this] { time_t a = agenda::midnight(edit.start), b = lastDay(); edit.allDay = !edit.allDay; setDays(a, b); if (edit.remind != -1) edit.remind = edit.allDay ? -540 : 15; });
    y += 40;
    auto line = [&](const char* name, int which, TextField& f, time_t when) {
      c.text(name, {lx, y, 90, 34}, t.dim);
      Rect r{fx, y, edit.allDay ? fw : fw - 104, 34};
      c.fill(r, picking == which ? t.wash : Color{t.ink.r, t.ink.g, t.ink.b, hovering(r) ? 0.10 : 0.06}, 9);
      c.text(dateText(when), {r.x + 12, y, r.w - 20, 34}, t.ink);
      zone(c, r, [this, which, when](const Mouse&) { picking = picking == which ? 0 : which; tm q = agenda::local(when); pickMonth = agenda::make(q.tm_year + 1900, q.tm_mon + 1, 1); });
      if (!edit.allDay) field(c, {fx + fw - 96, y, 96, 34}, f);
      y += 42;
    };
    line("Starts", 1, from, edit.start);
    line("Ends", 2, to, lastDay());
    double py = y;
    c.text("Repeat", {lx, y, 90, 34}, t.dim);
    const vector<std::pair<string, string>> how{{"", "Never"}, {"DAILY", "Every day"}, {"WEEKLY", "Every week"}, {"MONTHLY", "Every month"}, {"YEARLY", "Every year"}};
    string now = "Never";
    vector<std::pair<string, std::function<void()>>> v;
    for (auto& [k, n] : how) { if (k == edit.freq) now = n; v.push_back({n, [this, k = k] { if (edit.freq != k) { edit.freq = k; edit.days = 0; edit.interval = 1; edit.count = 0; edit.until = 0; } }}); }
    if (edit.interval > 1 || edit.count || edit.until) now += edit.interval > 1 ? " × " + std::to_string(edit.interval) : ", with an end";
    dropdown(c, {fx, y, fw, 34}, now, v);
    y += 42;
    c.text("Reminder", {lx, y, 90, 34}, t.dim);
    v.clear();
    for (int m : edit.allDay ? vector<int>{-1, -540, 360, 900} : vector<int>{-1, 0, 5, 15, 30, 60, 120, 1440}) v.push_back({remindText(m, edit.allDay), [this, m] { edit.remind = m; }});
    dropdown(c, {fx, y, fw, 34}, remindText(edit.remind, edit.allDay), v);
    y += 42;
    c.text("Place", {lx, y, 90, 34}, t.dim); field(c, {fx, y, fw, 34}, place); y += 42;
    c.text("Notes", {lx, y, 90, 34}, t.dim); field(c, {fx, y, fw, 34}, notes);
    double by = d.y + d.h - 54;
    if (!edit.uid.empty()) button(c, {lx, by, 96, 34}, "Delete", [this] { erase(edit.uid, shownAt); }, Danger);
    button(c, {d.x + d.w - 216, by, 92, 34}, "Cancel", [this] { editing = false; focus = nullptr; });
    button(c, {d.x + d.w - 116, by, 92, 34}, "Save", [this] { keep(); }, Primary);
    if (picking) {
      Rect m{fx, py - (picking == 1 ? 42 : 0) - 2, 262, 250};
      for (int i = 8; i > 0; i--) c.fill({m.x - i, m.y - i + 4, m.w + 2 * i, m.h + 2 * i}, rgb(0, 0.012), 14 + i);
      c.fill(m, t.dark ? rgb(0x34343A) : rgb(0xFFFFFF), 14);
      c.stroke(m, t.hair, 14);
      zone(c, m, [](const Mouse&) {});
      c.text(dateText(pickMonth, "%B %Y"), {m.x + 14, m.y + 8, 150, 28}, t.ink, {13.5, true});
      auto turn = [this](int n) { tm r = agenda::local(pickMonth); pickMonth = agenda::make(r.tm_year + 1900, r.tm_mon + 1 + n, 1); };
      iconButton(c, {m.x + m.w - 70, m.y + 8, 28, 28}, "back", [turn] { turn(-1); });
      iconButton(c, {m.x + m.w - 38, m.y + 8, 28, 28}, "forward", [turn] { turn(1); });
      time_t first = agenda::midnight(pickMonth, -((agenda::local(pickMonth).tm_wday + 6) % 7)), chosen = agenda::midnight(picking == 1 ? edit.start : lastDay());
      for (int i = 0; i < 42; i++) {
        time_t k = agenda::midnight(first, i);
        Rect r{m.x + 12 + (i % 7) * 34.0, m.y + 42 + (i / 7) * 33.0, 34, 33};
        bool in = agenda::local(k).tm_mon == agenda::local(pickMonth).tm_mon, on = k == chosen;
        if (on || hovering(r)) c.fill(r.inset(2, 1.5), on ? t.accent : Color{t.ink.r, t.ink.g, t.ink.b, 0.08}, 15);
        c.text(std::to_string(agenda::local(k).tm_mday), r, on ? t.onAccent : in ? t.ink : t.dim, {12.5, on, false, false, 0});
        zone(c, r, [this, k](const Mouse&) {
          time_t a = agenda::midnight(edit.start), b = lastDay();
          if (picking == 1) { int len = int(std::lround(double(b - a) / 86400)); setDays(k, agenda::midnight(k, len)); } else setDays(std::min(a, k), k);
          picking = 0;
        });
      }
    }
    c.endFade(sheetShown);
  }

  bool key(const Key& k) override {
    if (dialog.key(this, k) || chooser.key(this, k)) return true;
    if (editing) {
      if (k.sym == XK_Escape) { if (picking) picking = 0; else { editing = false; focus = nullptr; } redraw(); }
      else if (k.sym == XK_Tab || k.sym == XK_ISO_Left_Tab) {
        vector<TextField*> v{&title};
        if (!edit.allDay) v.insert(v.end(), {&from, &to});
        v.insert(v.end(), {&place, &notes});
        size_t i = size_t(std::find(v.begin(), v.end(), focus) - v.begin());
        i = i >= v.size() ? 0 : (i + (k.sym == XK_Tab ? 1 : v.size() - 1)) % v.size();
        focusField(v[i]); focus->anchor = 0; focus->cursor = focus->text.size();
      } else return !k.ctrl && !k.alt;
      return true;
    }
    if (k.ctrl && k.sym == XK_w) app.quit();
    else if (k.ctrl && k.sym == XK_n) create(day);
    else if (k.ctrl && k.sym == XK_t) pick(agenda::midnight(time(nullptr)));
    else if (k.ctrl && k.sym == XK_o) chooser.start(this, false, "", "", [this](string p) { bring(p); });
    else if (k.ctrl || k.alt) return false;
    else if (k.sym == XK_Left) pick(agenda::midnight(day, -1));
    else if (k.sym == XK_Right) pick(agenda::midnight(day, 1));
    else if (k.sym == XK_Up) pick(agenda::midnight(day, -7));
    else if (k.sym == XK_Down) pick(agenda::midnight(day, 7));
    else if (k.sym == XK_Page_Up) step(-1);
    else if (k.sym == XK_Page_Down) step(1);
    else if (k.sym == XK_Return) create(day);
    else if (k.sym == XK_Delete && !selected.empty()) { for (auto& i : days[agenda::dayName(day)]) if (events[i.event].uid == selected) { erase(selected, i.at); break; } }
    return true;
  }
  vector<AppMenu> menus() override {
    if (dialog.open || chooser.open || editing) return {};
    return {{"File", {{"New Event…", [this] { create(day); }, true, false, "Ctrl N"}, {"", nullptr}, {"Import…", [this] { chooser.start(this, false, "", "", [this](string p) { bring(p); }); }, true, false, "Ctrl O"},
                      {"Export…", [this] { chooser.start(this, true, home() + "/Documents", "Calendar.ics", [this](string p) { if (!writeFile(p, agenda::print(events))) dialog.ask(this, "The file could not be saved", p, {{"OK", nullptr, Primary}}); }); }, !events.empty()},
                      {"", nullptr}, {"Close Window", [] { app.quit(); }, true, false, "Ctrl W"}}},
            {"View", {{"Today", [this] { pick(agenda::midnight(time(nullptr))); }, true, false, "Ctrl T"}, {"Previous Month", [this] { step(-1); }, true, false, "Page Up"}, {"Next Month", [this] { step(1); }, true, false, "Page Down"}}}};
  }
  void paint(Canvas& c) override {
    const Theme& t = theme();
    c.fill({0, 0, w, h}, t.bg);
    titlebar(c, {0, 0, w, BarH});
    c.text(dateText(month, "%B"), {LightsW + 8, 0, 200, BarH}, t.ink, {19, true});
    c.text(dateText(month, "%Y"), {LightsW + 18 + c.textWidth(dateText(month, "%B"), {19, true}), 0, 100, BarH}, t.dim, {19});
    iconButton(c, {w - 214, 10, 32, 32}, "back", [this] { step(-1); });
    button(c, {w - 178, 11, 76, 30}, "Today", [this] { pick(agenda::midnight(time(nullptr))); });
    iconButton(c, {w - 98, 10, 32, 32}, "forward", [this] { step(1); });
    iconButton(c, {w - 48, 10, 32, 32}, "plus", [this] { create(day); });
    const double side = std::clamp(w * 0.28, 200.0, 290.0);
    Rect g{14, BarH + 30, w - side - 34, h - BarH - 44};
    const char* names[] = {"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};
    double cw = g.w / 7;
    for (int i = 0; i < 7; i++) c.text(names[i], {g.x + i * cw + 8, BarH + 2, cw, 24}, t.dim, {12, true});
    time_t first = firstDay(), today = agenda::midnight(time(nullptr));
    int rows = agenda::local(agenda::midnight(first, 35)).tm_mon == agenda::local(month).tm_mon ? 6 : 5;
    double ch = g.h / rows;
    c.fill(g, t.dark ? t.raised : t.surface, 14);
    wheelZone(c, g, [this](double d) { step(d > 0 ? 1 : -1); });
    for (int i = 0; i < rows * 7; i++) {
      time_t d = agenda::midnight(first, i);
      tm r = agenda::local(d);
      Rect cell{g.x + (i % 7) * cw, g.y + (i / 7) * ch, cw, ch};
      bool in = r.tm_mon == agenda::local(month).tm_mon, on = d == day;
      if (on) c.fill(cell.inset(3), t.wash, 10); else if (hovering(cell)) c.fill(cell.inset(3), Color{t.ink.r, t.ink.g, t.ink.b, 0.04}, 10);
      if (i % 7) c.fill({cell.x, cell.y, 1, ch}, t.hair);
      if (i > 6) c.fill({cell.x, cell.y, cw, 1}, t.hair);
      Rect n{cell.x + 6, cell.y + 6, 26, 26};
      if (d == today) c.fill(n, t.accent, 13);
      c.text(std::to_string(r.tm_mday), n, d == today ? t.onAccent : !in ? Color{t.dim.r, t.dim.g, t.dim.b, 0.5} : i % 7 > 4 ? t.dim : t.ink, {13.5, d == today || on, false, false, 0});
      zone(c, cell, [this, d](const Mouse& m) { if (m.clicks > 1) create(d); else { pick(d); selected = ""; } });
      auto it = days.find(agenda::dayName(d));
      if (it == days.end()) continue;
      int room = std::max(1, int((ch - 40) / 21)), n2 = int(it->second.size());
      for (int k = 0; k < n2; k++) {
        double y = cell.y + 35 + k * 21;
        if (k == room - 1 && n2 > room) { c.text(std::to_string(n2 - k) + " more", {cell.x + 10, y, cw - 16, 19}, t.dim, {11.5}); break; }
        auto& e = events[it->second[size_t(k)].event];
        Color ink = tint(e.title);
        Rect p{cell.x + 5, y, cw - 9, 19};
        double fade = in ? 1 : 0.45;
        if (e.allDay) { c.fill(p, Color{ink.r, ink.g, ink.b, fade}, 5); c.text(e.title, p.inset(6, 0), rgb(0xFFFFFF), {11.5, true}); }
        else { c.fill(p, Color{ink.r, ink.g, ink.b, 0.16 * fade}, 5); c.fill({p.x, p.y + 3, 3, 13}, Color{ink.r, ink.g, ink.b, fade}, 1.5); c.text(e.title, {p.x + 7, p.y, p.w - 10, p.h}, in ? t.ink : t.dim, {11.5}); }
        zone(c, p, [this, d, e, at = it->second[size_t(k)].at](const Mouse& m) { pick(d); selected = e.uid; if (m.clicks > 1) { fresh = false; openSheet(e, at); } });
      }
    }
    c.stroke(g, t.hair, 14);
    // the chosen day
    double x = w - side - 6, sw = side - 8;
    c.text(dateText(day, "%A"), {x, BarH, sw, 26}, t.dim, {13, true});
    c.text(dateText(day, "%-d %B"), {x, BarH + 24, sw, 34}, t.ink, {22, true});
    Rect list{x, BarH + 72, sw, h - BarH - 72 - 14};
    auto v = days.count(agenda::dayName(day)) ? days[agenda::dayName(day)] : vector<Item>{};
    c.clip(list);
    double y = list.y - scroll;
    if (v.empty()) c.text("Nothing planned", {x, y, sw, 26}, t.dim);
    for (auto& i : v) {
      auto& e = events[i.event];
      string place = e.place, note = split(e.notes + "\n", '\n')[0];
      double tall = 54 + (place.empty() ? 0 : 19) + (note.empty() ? 0 : 19);
      Rect r{x, y, sw - 2, tall};
      Color ink = tint(e.title);
      c.fill(r, t.dark ? t.raised : t.surface, 12);
      c.stroke(r, e.uid == selected ? t.accent : t.hair, 12, e.uid == selected ? 1.6 : 1);
      c.fill({r.x + 9, r.y + 10, 4, tall - 20}, ink, 2);
      c.text(e.title, {r.x + 22, r.y + 7, r.w - 32, 21}, t.ink, {13.5, true});
      string when = e.allDay ? "All day" : agenda::clockText(i.at) + " to " + agenda::clockText(i.at + e.end - e.start);
      if (!e.freq.empty()) when += e.freq == "DAILY" ? ", every day" : e.freq == "WEEKLY" ? ", every week" : e.freq == "MONTHLY" ? ", every month" : ", every year";
      double ly = r.y + 28;
      for (auto& s : {when, place, note}) if (!s.empty()) { c.text(s, {r.x + 22, ly, r.w - 32, 18}, t.dim, {12}); ly += 19; }
      zone(c, r, [this, e, at = i.at](const Mouse& m) { selected = e.uid; if (m.clicks > 1) { fresh = false; openSheet(e, at); } });
      y += tall + 8;
    }
    c.unclip();
    scrollbar(c, list, scroll, y + scroll - list.y);
    if (editing) sheet(c);
    chooser.paint(this, c);
    dialog.paint(this, c);
  }
};
}  // namespace

int main(int argc, char** argv) {
  if (!app.open("perch-calendar")) return 1;
  srand(unsigned(time(nullptr) ^ getpid()));
  Calendar k;
  if (argc > 1) {
    int y, m, d;
    string a = argv[1];
    if (a.size() == 8 && sscanf(a.c_str(), "%4d%2d%2d", &y, &m, &d) == 3) k.pick(agenda::make(y, m, d)); else k.bring(a);
  }
  return app.run();
}
