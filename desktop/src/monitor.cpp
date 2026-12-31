// perch-monitor: processor and memory history, and the process list.
#include "dialog.h"
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <dirent.h>
#include <pwd.h>
#include <set>
#include <unistd.h>

using namespace perch;

namespace {
App& app = App::get();
struct Proc { int pid = 0; string name, user; double cpu = 0, mem = 0; unsigned long long ticks = 0; };

class Monitor : public View {
 public:
  std::deque<double> cpuHist, memHist;
  std::map<int, unsigned long long> last;
  unsigned long long lastTotal = 0, lastIdle = 0;
  vector<Proc> procs;
  double memTotal = 1, memUsed = 0, cpu = 0, scroll = 0;
  enum { ByCpu, ByMem, ByName } sortBy = ByCpu;
  int selected = 0;
  Dialog dialog;

  Monitor() : View("System Monitor", 700, 580) { sample(); app.timer(1500, [this] { sample(); }, true); show(); }
  void sample() {
    unsigned long long v[8] = {}, total = 0;
    sscanf(readFile("/proc/stat").c_str(), "cpu %llu %llu %llu %llu %llu %llu %llu %llu", v, v + 1, v + 2, v + 3, v + 4, v + 5, v + 6, v + 7);
    for (auto x : v) total += x;
    unsigned long long idle = v[3] + v[4], dt = total - lastTotal;
    if (lastTotal && dt) { cpu = 1 - double(idle - lastIdle) / double(dt); cpuHist.push_back(cpu); }
    double avail = 0;
    for (auto& l : split(readFile("/proc/meminfo"), '\n')) {
      if (l.rfind("MemTotal:", 0) == 0) memTotal = atof(l.c_str() + 9) * 1024;
      if (l.rfind("MemAvailable:", 0) == 0) avail = atof(l.c_str() + 13) * 1024;
    }
    memUsed = memTotal - avail;
    memHist.push_back(memUsed / memTotal);
    while (cpuHist.size() > 80) cpuHist.pop_front();
    while (memHist.size() > 80) memHist.pop_front();
    procs.clear();
    std::map<int, unsigned long long> now;
    static std::map<unsigned, string> users;
    long pageSize = sysconf(_SC_PAGESIZE), cpus = sysconf(_SC_NPROCESSORS_ONLN);
    if (DIR* d = opendir("/proc")) {
      while (dirent* e = readdir(d)) {
        int pid = atoi(e->d_name);
        if (!pid) continue;
        string s = readFile("/proc/" + string(e->d_name) + "/stat");
        size_t a = s.find('('), b = s.rfind(')');
        if (a == string::npos || b == string::npos) continue;
        Proc p;
        p.pid = pid;
        p.name = s.substr(a + 1, b - a - 1);
        unsigned long long ut = 0, st = 0;
        long rss = 0;
        sscanf(s.c_str() + b + 2, "%*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %llu %llu %*d %*d %*d %*d %*d %*d %*u %*u %ld", &ut, &st, &rss);
        if (!rss) continue;  // kernel threads
        p.ticks = ut + st;
        now[pid] = p.ticks;
        auto old = last.find(pid);
        if (old != last.end() && dt) p.cpu = double(p.ticks - old->second) / double(dt) * double(cpus) * 100;
        p.mem = double(rss) * double(pageSize);
        struct stat sb;
        if (!stat(("/proc/" + string(e->d_name)).c_str(), &sb)) {
          auto u = users.find(sb.st_uid);
          if (u == users.end()) { passwd* pw = getpwuid(sb.st_uid); u = users.emplace(sb.st_uid, pw ? pw->pw_name : std::to_string(sb.st_uid)).first; }
          p.user = u->second;
        }
        procs.push_back(p);
      }
      closedir(d);
    }
    last = now;
    lastTotal = total; lastIdle = idle;
    resort();
    redraw();
  }
  void resort() {
    std::stable_sort(procs.begin(), procs.end(), [&](auto& a, auto& b) {
      if (sortBy == ByCpu && a.cpu != b.cpu) return a.cpu > b.cpu;
      if (sortBy == ByName) return lower(a.name) < lower(b.name);
      return a.mem > b.mem;
    });
  }
  void graph(Canvas& c, Rect r, const string& label, const string& value, const std::deque<double>& hist, Color ink) {
    const Theme& t = theme();
    c.fill(r, t.dark ? t.raised : t.surface, 16);
    c.stroke(r, t.hair, 16);
    c.text(label, {r.x + 16, r.y + 10, r.w / 2, 22}, t.dim, {12.5, true});
    c.text(value, {r.x + r.w / 2 - 20, r.y + 10, r.w / 2 + 4, 22}, t.ink, {13, true, false, false, 1});
    Rect g{r.x + 16, r.y + 42, r.w - 32, r.h - 58};
    for (int i = 0; i <= 2; i++) c.fill({g.x, g.y + g.h * i / 2, g.w, 1}, t.hair);
    if (hist.size() < 2) return;
    double step = g.w / 79, x = g.x + g.w - step * double(hist.size() - 1);
    double x0 = x;
    for (size_t i = 0; i < hist.size(); i++, x += step) {
      double y = g.y + g.h * (1 - std::clamp(hist[i], 0.0, 1.0));
      if (i) cairo_line_to(c.cr, x, y); else cairo_move_to(c.cr, x, y);
    }
    cairo_path_t* p = cairo_copy_path(c.cr);
    cairo_line_to(c.cr, g.x + g.w, g.y + g.h);
    cairo_line_to(c.cr, x0, g.y + g.h);
    cairo_pattern_t* fade = cairo_pattern_create_linear(0, g.y, 0, g.y + g.h);
    cairo_pattern_add_color_stop_rgba(fade, 0, ink.r, ink.g, ink.b, 0.34);
    cairo_pattern_add_color_stop_rgba(fade, 1, ink.r, ink.g, ink.b, 0.03);
    cairo_set_source(c.cr, fade);
    cairo_fill(c.cr);
    cairo_pattern_destroy(fade);
    cairo_append_path(c.cr, p);
    cairo_path_destroy(p);
    c.color(ink);
    cairo_set_line_width(c.cr, 1.8);
    cairo_set_line_join(c.cr, CAIRO_LINE_JOIN_ROUND);
    cairo_stroke(c.cr);
  }
  void end(bool force) {
    for (auto& p : procs) if (p.pid == selected) {
      if (kill(p.pid, force ? SIGKILL : SIGTERM)) dialog.ask(this, "Cannot end “" + p.name + "”", strerror(errno), {{"OK", nullptr, Primary}});
      app.timer(300, [this] { sample(); });
      return;
    }
  }
  bool alive0() const { for (auto& p : procs) if (p.pid == selected) return true; return false; }
  bool key(const Key& k) override { if (dialog.key(this, k)) return true; if (k.sym == XK_Delete) end(false); if (k.ctrl && k.sym == XK_w) app.quit(); else if (k.ctrl || k.alt) return false; return true; }
  vector<AppMenu> menus() override {
    if (dialog.open) return {};
    bool alive = false;
    for (auto& p : procs) alive |= p.pid == selected;
    return {{"Process", {{"End", [this] { end(false); }, alive, false, "Delete"}, {"Force End", [this] { end(true); }, alive}, {"", nullptr}, {"Close Window", [] { app.quit(); }, true, false, "Ctrl W"}}},
            {"View", {{"Sort by CPU", [this] { sortBy = ByCpu; resort(); }, true, sortBy == ByCpu}, {"Sort by Memory", [this] { sortBy = ByMem; resort(); }, true, sortBy == ByMem}, {"Sort by Name", [this] { sortBy = ByName; resort(); }, true, sortBy == ByName}}}};
  }
  void paint(Canvas& c) override {
    const Theme& t = theme();
    c.fill({0, 0, w, h}, t.bg);
    titlebar(c, {0, 0, w, BarH});
    c.text("System Monitor", {LightsW + 8, 0, 200, BarH}, t.ink, {15, true});
    button(c, {w - 86, 11, 72, 30}, "End", [this] { end(false); }, Danger, alive0());
    char b[64];
    double gw = (w - 40) / 2;
    snprintf(b, sizeof b, "%.0f%%", cpu * 100);
    graph(c, {14, BarH + 2, gw, 136}, "Processor", b, cpuHist, t.accent);
    graph(c, {26 + gw, BarH + 2, gw, 136}, "Memory", humanMemory(memUsed) + " of " + humanMemory(memTotal), memHist, t.dark ? rgb(0xB79BFF) : rgb(0x7B4DE0));
    Rect l{14, BarH + 150, w - 28, h - BarH - 150 - 38};
    c.fill(l, t.dark ? t.raised : t.surface, 16);
    double cName = l.x + 14, cUser = l.x + l.w - 350, cPid = l.x + l.w - 240, cCpu = l.x + l.w - 170, cMem = l.x + l.w - 95;
    auto head = [&](const char* s, double x, double wd, int by, int al) {
      Rect r{x, l.y, wd, 30};
      c.text(s, r, by == sortBy ? t.ink : t.dim, {12, by == sortBy, false, false, al});
      if (by >= 0) zone(c, r, [this, by](const Mouse&) { sortBy = decltype(sortBy)(by); resort(); });
    };
    head("Process", cName, cUser - cName - 10, ByName, -1);
    head("User", cUser, 100, -1, -1);
    head("ID", cPid, 60, -1, 1);
    head("CPU", cCpu, 60, ByCpu, 1);
    head("Memory", cMem, 78, ByMem, 1);
    c.fill({l.x + 12, l.y + 30, l.w - 24, 1}, t.hair);
    Rect v{l.x, l.y + 33, l.w, l.h - 38};
    scroll = std::clamp(scroll, 0.0, std::max(0.0, double(procs.size()) * 26 - v.h));
    c.clip(v);
    for (size_t i = 0; i < procs.size(); i++) {
      auto& p = procs[i];
      Rect r{v.x + 4, v.y + double(i) * 26 - scroll, v.w - 18, 26};
      if (r.y > v.y + v.h || r.y + 26 < v.y) continue;
      bool on = p.pid == selected;
      Color ink = row(c, r, on), sub = on && focused ? rgb(0xFFFFFF, 0.8) : t.dim;
      c.text(p.name, {cName, r.y, cUser - cName - 10, 26}, ink);
      c.text(p.user, {cUser, r.y, 100, 26}, sub);
      c.text(std::to_string(p.pid), {cPid, r.y, 60, 26}, sub, {13, false, false, false, 1});
      snprintf(b, sizeof b, "%.1f%%", p.cpu);
      c.text(b, {cCpu, r.y, 60, 26}, p.cpu < 0.05 ? sub : ink, {13, false, false, false, 1});
      c.text(humanMemory(p.mem), {cMem, r.y, 78, 26}, ink, {13, false, false, false, 1});
      int pid = p.pid;
      zone(c, r, [this, pid](const Mouse&) { selected = pid; });
    }
    c.unclip();
    c.stroke(l, t.hair, 16);
    scrollbar(c, v, scroll, double(procs.size()) * 26);
    c.text(std::to_string(procs.size()) + " processes", {18, h - 36, 200, 34}, t.dim, {12});
    dialog.paint(this, c);
  }
};
}  // namespace

int main() {
  if (!app.open("perch-monitor")) return 1;
  Monitor m;
  return app.run();
}
