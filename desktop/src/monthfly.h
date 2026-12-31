// Part of panel.cpp: the month that drops from the clock, with what is planned.

class CalendarFly : public Flyout {
 public:
  int shift = 0;
  time_t chosen = 0;  // the midnight a day starts with
  CalendarFly() : Flyout("calendar", 296, 320) {}
  struct Item { time_t at; bool allDay; string title; };
  vector<Item> of(time_t day) {
    vector<Item> v;
    for (auto& e : ringer.events) agenda::occurrences(e, day, agenda::midnight(day, 1), [&](time_t s) { v.push_back({s, e.allDay, e.title}); });
    std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.allDay != b.allDay ? a.allDay : a.at < b.at; });
    return v;
  }
  double below() { return 34 + std::min<size_t>(4, std::max<size_t>(1, of(chosen).size())) * 24.0 + 50; }
  void opening() override { ringer.check(); shift = 0; chosen = agenda::midnight(time(nullptr)); tall = 306 + below(); }
  void refit() { tall = 306 + below(); if (app.px(tall) != ph) moveResize(px, py, pw, app.px(tall)); redraw(); }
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
    wheelZone(c, {0, 0, w, h}, [this](double d) { shift += d > 0 ? 1 : -1; });
    std::set<string> busy;
    time_t from = agenda::make(first.tm_year + 1900, first.tm_mon + 1, 1), to = agenda::make(first.tm_year + 1900, first.tm_mon + 2, 1);
    for (auto& e : ringer.events) agenda::occurrences(e, from, to, [&](time_t s) { for (time_t d = s; d < std::max(s + 1, s + e.end - e.start) && d < to; d = agenda::midnight(d, 1)) busy.insert(agenda::dayName(d)); });
    for (int d = 1; d <= last.tm_mday; d++) {
      int k = off + d - 1;
      Rect r{14 + (k % 7) * cw, 78 + (k / 7) * 37.0, cw, 37};
      time_t day = agenda::make(first.tm_year + 1900, first.tm_mon + 1, d);
      bool is = shift == 0 && d == today.tm_mday, on = day == chosen;
      Rect ring{r.x + cw / 2 - 16, r.y + 2.5, 32, 32};
      if (is) c.fill(ring, t.accent, 16); else if (on || hovering(r)) c.fill(ring, Color{t.glassInk.r, t.glassInk.g, t.glassInk.b, on ? 0.14 : 0.07}, 16);
      c.text(std::to_string(d), r, is ? t.onAccent : k % 7 > 4 ? t.glassDim : t.glassInk, {13, is, false, false, 0});
      if (busy.count(agenda::dayName(day))) c.fill({r.x + cw / 2 - 2, r.y + 27.5, 4, 4}, is ? t.onAccent : t.accent, 2);
      zone(c, r, [this, day](const Mouse& m) { chosen = day; if (m.clicks > 1) { closeRequest(); launch({"perch-calendar", agenda::dayName(day)}); } else refit(); });
    }
    double y = 306;
    c.fill({20, y - 4, w - 40, 1}, Color{t.glassInk.r, t.glassInk.g, t.glassInk.b, 0.12});
    tm r = agenda::local(chosen);
    strftime(b, sizeof b, "%A, %-d %B", &r);
    c.text(b, {20, y + 2, w - 40, 26}, t.glassDim, {12, true});
    y += 30;
    auto v = of(chosen);
    if (v.empty()) c.text("Nothing planned", {20, y, w - 40, 24}, t.glassDim, {13});
    for (size_t i = 0; i < v.size() && i < 4; i++, y += 24) {
      if (i == 3 && v.size() > 4) { c.text(std::to_string(v.size() - 3) + " more", {20, y, w - 40, 24}, t.glassDim, {12.5}); break; }
      c.fill({20, y + 5, 3, 14}, t.accent, 1.5);
      c.text(v[i].title, {32, y, w - 112, 24}, t.glassInk, {13});
      c.text(v[i].allDay ? "All day" : agenda::clockText(v[i].at), {w - 86, y, 66, 24}, t.glassDim, {12, false, false, false, 1});
    }
    button(c, {10, h - 42, w - 20, 32}, "Open Calendar", [this] { closeRequest(); launch({"perch-calendar", agenda::dayName(chosen)}); });
  }
};
