// What happens at a certain time: alarms, timers and calendar events. The Clock and Calendar programs write them,
// the panel rings. Everything is kept in plain files in ~/.local/share/perch.
#pragma once
#include "perch.h"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <set>

namespace perch::agenda {

inline string file(const char* name) {
  std::error_code e;
  std::filesystem::create_directories(home() + "/.local/share/perch", e);
  return home() + "/.local/share/perch/" + name;
}
inline void tellPanel() {  // so that it looks at once
  App& a = App::get();
  if (!a.dpy) return;
  XEvent e{};
  e.xclient.type = ClientMessage; e.xclient.window = a.root; e.xclient.format = 32;
  e.xclient.message_type = a.atom("_PERCH_PANEL");
  e.xclient.data.l[0] = long(a.atom("AGENDA"));
  XSendEvent(a.dpy, a.root, False, StructureNotifyMask, &e);
  XFlush(a.dpy);
}
inline string clean(string s) { for (char& c : s) if ((unsigned char)c < 32) c = ' '; return s; }

struct Alarm { int id = 0, minute = 420; unsigned days = 0; bool on = true; string label; };  // days: bit 0 is Monday, none at all means once
struct Timer { int id = 0; time_t due = 0; int left = 0, length = 0; string label; };         // due is 0 while it is held; left is -1 for an alarm that snoozes

inline vector<Alarm> alarms() {
  vector<Alarm> v;
  for (auto& l : split(readFile(file("alarms")), '\n')) { auto f = split(l + "\t", '\t'); if (f.size() >= 4) v.push_back({atoi(f[0].c_str()), atoi(f[1].c_str()), unsigned(atoi(f[2].c_str())), f[3] == "1", f.size() > 4 ? f[4] : ""}); }
  return v;
}
inline void save(const vector<Alarm>& v) {
  string s;
  for (auto& a : v) s += std::to_string(a.id) + "\t" + std::to_string(a.minute) + "\t" + std::to_string(a.days) + "\t" + (a.on ? "1" : "0") + "\t" + clean(a.label) + "\n";
  writeFile(file("alarms"), s);
  tellPanel();
}
inline vector<Timer> timers() {
  vector<Timer> v;
  for (auto& l : split(readFile(file("timers")), '\n')) { auto f = split(l + "\t", '\t'); if (f.size() >= 4) v.push_back({atoi(f[0].c_str()), time_t(atoll(f[1].c_str())), atoi(f[2].c_str()), atoi(f[3].c_str()), f.size() > 4 ? f[4] : ""}); }
  return v;
}
inline void save(const vector<Timer>& v) {
  string s;
  for (auto& a : v) s += std::to_string(a.id) + "\t" + std::to_string((long long)a.due) + "\t" + std::to_string(a.left) + "\t" + std::to_string(a.length) + "\t" + clean(a.label) + "\n";
  writeFile(file("timers"), s);
  tellPanel();
}
template <class T> int freeId(const vector<T>& v) { int n = 1; for (auto& a : v) n = std::max(n, a.id + 1); return n; }

inline time_t make(int year, int month, int day, int hour = 0, int minute = 0, int second = 0) {  // month from 1
  tm t{};
  t.tm_year = year - 1900; t.tm_mon = month - 1; t.tm_mday = day; t.tm_hour = hour; t.tm_min = minute; t.tm_sec = second; t.tm_isdst = -1;
  return mktime(&t);
}
inline tm local(time_t t) { tm r{}; localtime_r(&t, &r); return r; }
inline time_t midnight(time_t t, int days = 0) { tm r = local(t); return make(r.tm_year + 1900, r.tm_mon + 1, r.tm_mday + days); }
inline time_t next(const Alarm& a, time_t after) {
  if (!a.on) return 0;
  for (int d = 0; d < 9; d++) {
    tm r = local(midnight(after, d));
    time_t t = make(r.tm_year + 1900, r.tm_mon + 1, r.tm_mday, a.minute / 60, a.minute % 60);
    if (t > after && (!a.days || a.days >> ((r.tm_wday + 6) % 7) & 1)) return t;
  }
  return 0;
}
inline time_t nextRing(time_t now) {  // the next alarm or timer, or 0
  time_t soon = 0;
  auto take = [&](time_t t) { if (t > now && (!soon || t < soon)) soon = t; };
  for (auto& a : alarms()) take(next(a, now));
  for (auto& t : timers()) take(t.due);
  return soon;
}
inline string clockText(time_t t) {
  char b[32];
  tm r = local(t);
  strftime(b, sizeof b, config::get("clock") == "12" ? "%-I:%M %p" : "%H:%M", &r);
  return b;
}

// "7", "7:30", "7.30 pm", "0730": the minute of the day, or -1
inline int parseClock(const string& text) {
  string d, s = lower(text);
  int part[2] = {-1, -1}, n = 0;
  for (size_t i = 0; i <= s.size(); i++) {
    if (i < s.size() && isdigit((unsigned char)s[i])) { d += s[i]; continue; }
    if (!d.empty()) { if (n > 1 || d.size() > 4) return -1; part[n++] = atoi(d.c_str()); if (d.size() > 2 && n == 1) { part[1] = part[0] % 100; part[0] /= 100; n = 2; } d.clear(); }
  }
  if (part[0] < 0) return -1;
  int h = part[0], m = std::max(0, part[1]);
  bool pm = s.find('p') != string::npos, am = s.find('a') != string::npos;
  if (pm && h < 12) h += 12; else if (am && h == 12) h = 0;
  return h > 23 || m > 59 ? -1 : h * 60 + m;
}
inline string clockText(int minute) { return clockText(make(2026, 1, 1, minute / 60, minute % 60)); }

// ---- calendar, kept as an iCalendar file that other programs can read too

struct Event {
  string uid, title, place, notes, freq;  // freq: empty, DAILY, WEEKLY, MONTHLY or YEARLY
  bool allDay = false;
  time_t start = 0, end = 0, until = 0;   // of an event for whole days, end is the midnight after the last one
  int interval = 1, count = 0, remind = -1;  // remind: minutes before (less than -1: after, as 9 o'clock on a whole day), -1 not at all
  unsigned days = 0;                      // of a weekly one: bit 0 is Monday
  std::set<string> without;               // days it does not take place, as YYYYMMDD
};
inline string dayName(time_t t) { char b[16]; tm r = local(t); strftime(b, sizeof b, "%Y%m%d", &r); return b; }

// Calls f with the start of everything that touches the time from a to b
inline void occurrences(const Event& e, time_t a, time_t b, const std::function<void(time_t)>& f) {
  const time_t length = std::max<time_t>(0, e.end - e.start);
  auto touches = [&](time_t s) { return s < b && (s + length > a || (s >= a)); };
  if (e.freq.empty()) { if (touches(e.start)) f(e.start); return; }
  tm s = local(e.start);
  int n = 0, step = std::max(1, e.interval);
  auto give = [&](time_t t) {  // false: it is over
    if (t < e.start) return true;
    if ((e.until && t > e.until) || (e.count && n >= e.count) || t >= b) return false;
    n++;
    if (touches(t) && !e.without.count(dayName(t))) f(t);
    return true;
  };
  auto at = [&](int y, int m, int d) { return make(s.tm_year + 1900 + y, s.tm_mon + 1 + m, d, s.tm_hour, s.tm_min, s.tm_sec); };
  int from = 0;
  if (!e.count && a > e.start) {  // no need to walk through all the years since
    double gone = double(a - e.start - length) / 86400 - 32;
    double unit = e.freq == "DAILY" ? 1 : e.freq == "WEEKLY" ? 7 : e.freq == "MONTHLY" ? 31 : 366;
    from = std::max(0, int(gone / unit / step) - 1);
  }
  for (int i = from; i < from + 12000; i++) {
    if (e.freq == "DAILY") { if (!give(at(0, 0, s.tm_mday + i * step))) return; }
    else if (e.freq == "WEEKLY") {
      int wd = (s.tm_wday + 6) % 7;
      unsigned days = e.days ? e.days : 1u << wd;
      for (int d = 0; d < 7; d++) if (days >> d & 1) if (!give(at(0, 0, s.tm_mday + i * step * 7 + d - wd))) return;
    } else {
      int y = e.freq == "YEARLY" ? i * step : 0, m = e.freq == "MONTHLY" ? i * step : 0;
      time_t t = at(y, m, s.tm_mday);
      if (local(t).tm_mday != s.tm_mday) { if (t >= b) return; continue; }  // no 31st this month
      if (!give(t)) return;
    }
  }
}

inline string unescape(const string& s) {
  string o;
  for (size_t i = 0; i < s.size(); i++) if (s[i] == '\\' && i + 1 < s.size()) { i++; o += s[i] == 'n' || s[i] == 'N' ? '\n' : s[i]; } else o += s[i];
  return o;
}
inline string escape(const string& s) {
  string o;
  for (char c : s) if (c == '\n') o += "\\n"; else if (c == '\r') continue; else { if (c == ',' || c == ';' || c == '\\') o += '\\'; o += c; }
  return o;
}
inline time_t parseTime(const string& v, const string& zone, bool* whole = nullptr) {
  int y = 0, m = 0, d = 0, H = 0, M = 0, S = 0;
  int n = sscanf(v.c_str(), "%4d%2d%2dT%2d%2d%2d", &y, &m, &d, &H, &M, &S);
  if (n < 3 || m < 1 || m > 12 || d < 1 || d > 31) return 0;
  if (whole) *whole = n == 3;
  if (!v.empty() && v.back() == 'Z') { tm t{}; t.tm_year = y - 1900; t.tm_mon = m - 1; t.tm_mday = d; t.tm_hour = H; t.tm_min = M; t.tm_sec = S; return timegm(&t); }
  if (!zone.empty() && n > 3) try {
    using namespace std::chrono;
    auto when = local_days{year{y} / m / d} + hours{H} + minutes{M} + seconds{S};
    return system_clock::to_time_t(locate_zone(zone)->to_sys(when, choose::earliest));
  } catch (...) {}
  return make(y, m, d, H, M, S);
}
inline int parseSpan(const string& s) {  // "-PT15M", "-P1DT2H": minutes
  int total = 0, n = 0;
  bool time = false;
  for (char c : s) {
    if (isdigit((unsigned char)c)) { n = std::min(100000, n * 10 + c - '0'); continue; }
    if (c == 'T') time = true;
    total += c == 'W' ? n * 10080 : c == 'D' ? n * 1440 : c == 'H' ? n * 60 : c == 'M' && time ? n : 0;
    if (c != 'P' && c != '-' && c != '+' && c != 'T') n = 0;
  }
  return !s.empty() && s[0] == '-' ? total : -total;
}
inline vector<Event> parse(const string& text) {
  static const char* names[] = {"MO", "TU", "WE", "TH", "FR", "SA", "SU"};
  vector<string> lines;
  for (auto l : split(text, '\n')) {
    if (!l.empty() && l.back() == '\r') l.pop_back();
    if (!l.empty() && (l[0] == ' ' || l[0] == '\t') && !lines.empty()) lines.back() += l.substr(1); else lines.push_back(l);
  }
  vector<Event> v;
  Event e;
  bool in = false, bell = false, hasEnd = false;
  int span = -1;
  for (auto& l : lines) {
    size_t c = 0;
    for (bool quote = false; c < l.size() && (quote || l[c] != ':'); c++) if (l[c] == '"') quote = !quote;
    if (c >= l.size()) continue;
    auto head = split(l.substr(0, c), ';');
    if (head.empty()) continue;
    string k = head[0], val = l.substr(c + 1), zone;
    for (size_t i = 1; i < head.size(); i++) if (head[i].rfind("TZID=", 0) == 0) { zone = head[i].substr(5); zone.erase(std::remove(zone.begin(), zone.end(), '"'), zone.end()); }
    if (k == "BEGIN") { if (val == "VEVENT") { in = true; e = {}; hasEnd = false; span = -1; } else if (val == "VALARM") bell = true; continue; }
    if (k == "END") {
      if (val == "VALARM") bell = false;
      else if (val == "VEVENT" && in) {
        in = false;
        if (!hasEnd) e.end = e.allDay ? midnight(e.start, span > 0 ? span / 1440 : 1) : e.start + std::max(0, span) * 60;
        if (e.uid.empty()) e.uid = "perch-" + std::to_string((long long)e.start) + "-" + std::to_string(v.size());
        if (e.start) v.push_back(e);
      }
      continue;
    }
    if (!in) continue;
    if (bell) { if (k == "TRIGGER") { e.remind = parseSpan(val); if (e.remind == -1) e.remind = 0; } continue; }
    if (k == "UID") e.uid = val;
    else if (k == "SUMMARY") e.title = unescape(val);
    else if (k == "LOCATION") e.place = unescape(val);
    else if (k == "DESCRIPTION") e.notes = unescape(val);
    else if (k == "DTSTART") e.start = parseTime(val, zone, &e.allDay);
    else if (k == "DTEND") { e.end = parseTime(val, zone); hasEnd = e.end > 0; }
    else if (k == "DURATION") span = -parseSpan(val);
    else if (k == "EXDATE") { for (auto& d : split(val, ',')) if (time_t t = parseTime(d, zone)) e.without.insert(dayName(t)); }
    else if (k == "RRULE") for (auto& r : split(val, ';')) {
      auto q = split(r, '=');
      if (q.size() < 2) continue;
      if (q[0] == "FREQ" && (q[1] == "DAILY" || q[1] == "WEEKLY" || q[1] == "MONTHLY" || q[1] == "YEARLY")) e.freq = q[1];
      else if (q[0] == "INTERVAL") e.interval = std::max(1, atoi(q[1].c_str()));
      else if (q[0] == "COUNT") e.count = atoi(q[1].c_str());
      else if (q[0] == "UNTIL") { bool whole; e.until = parseTime(q[1], "", &whole); if (whole) e.until += 86399; }
      else if (q[0] == "BYDAY") for (auto& d : split(q[1], ',')) for (int i = 0; i < 7; i++) if (d == names[i]) e.days |= 1u << i;
    }
  }
  return v;
}
inline string print(const vector<Event>& v) {
  static const char* names[] = {"MO", "TU", "WE", "TH", "FR", "SA", "SU"};
  auto when = [](time_t t, int kind) {  // 0 a day, 1 local time, 2 universal time
    char b[32];
    tm r{};
    if (kind == 2) gmtime_r(&t, &r); else r = local(t);
    strftime(b, sizeof b, kind == 0 ? "%Y%m%d" : kind == 1 ? "%Y%m%dT%H%M%S" : "%Y%m%dT%H%M%SZ", &r);
    return string(b);
  };
  string o;
  auto line = [&](string l) {
    while (l.size() > 72) { size_t n = 72; while ((l[n] & 0xC0) == 0x80) n--; o += l.substr(0, n) + "\r\n"; l = " " + l.substr(n); }
    o += l + "\r\n";
  };
  line("BEGIN:VCALENDAR"); line("VERSION:2.0"); line("PRODID:-//Pipit Linux//Calendar//EN");
  for (auto& e : v) {
    int kind = e.allDay ? 0 : e.freq.empty() ? 2 : 1;  // what repeats keeps its hour through summer time
    string sep = e.allDay ? ";VALUE=DATE:" : ":";
    line("BEGIN:VEVENT"); line("UID:" + e.uid); line("DTSTAMP:" + when(time(nullptr), 2));
    line("DTSTART" + sep + when(e.start, kind)); line("DTEND" + sep + when(e.end, kind)); line("SUMMARY:" + escape(e.title));
    if (!e.place.empty()) line("LOCATION:" + escape(e.place));
    if (!e.notes.empty()) line("DESCRIPTION:" + escape(e.notes));
    if (!e.freq.empty()) {
      string r = "RRULE:FREQ=" + e.freq, d;
      if (e.interval > 1) r += ";INTERVAL=" + std::to_string(e.interval);
      if (e.count) r += ";COUNT=" + std::to_string(e.count); else if (e.until) r += ";UNTIL=" + when(e.until, 2);
      for (int i = 0; i < 7; i++) if (e.days >> i & 1) d += (d.empty() ? "" : ",") + string(names[i]);
      if (e.freq == "WEEKLY" && !d.empty()) r += ";BYDAY=" + d;
      line(r);
    }
    for (auto& d : e.without) line("EXDATE;VALUE=DATE:" + d);
    if (e.remind != -1) { line("BEGIN:VALARM"); line("ACTION:DISPLAY"); line("DESCRIPTION:" + escape(e.title)); line(string("TRIGGER:") + (e.remind >= 0 ? "-" : "") + "PT" + std::to_string(std::abs(e.remind)) + "M"); line("END:VALARM"); }
    line("END:VEVENT");
  }
  line("END:VCALENDAR");
  return o;
}
inline vector<Event> events() { return parse(readFile(file("calendar.ics"))); }
inline void save(const vector<Event>& v) { writeFile(file("calendar.ics"), print(v)); tellPanel(); }

}  // namespace perch::agenda
