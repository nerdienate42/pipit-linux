// Keeps the picture filling the screen: follows the size a virtual machine's window asks for,
// turns on monitors that are plugged in and turns off those that are gone.
#pragma once
#include "perch.h"
#include <X11/extensions/Xrandr.h>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <unistd.h>

namespace perch {

// The size in the name of a mode: Pipit's own ones end in "_own"
inline string sizeOf(const string& mode) { return mode.substr(0, mode.find('_')); }

// The shell command that sets output to any size. One the screen does not offer is made, with VESA's reduced blanking at 60 Hz.
// It gets a name of its own: the X server keeps a size a virtual machine once asked for under its plain name, out of reach, and refuses a second one
inline string sizeCommand(const string& output, int w, int h) {
  double line = (1e6 / 60 - 460) / h;  // microseconds
  int blank = std::max(int(460 / line) + 1, 19), across = w + 160, down = h + blank;
  char size[32], timing[200];
  snprintf(size, sizeof size, "%dx%d", w, h);
  int khz = int(60.0 * across * down / 250000) * 250;  // whole numbers, whatever the language's decimal sign
  snprintf(timing, sizeof timing, "%d.%02d %d %d %d %d %d %d %d %d", khz / 1000, khz % 1000 / 10, w, w + 48, w + 80, across, h, h + 3, h + 13, down);
  string set = "xrandr --output " + output + " --mode " + size, own = string(size) + "_own";
  return set + " 2>/dev/null || { xrandr --newmode " + own + " " + timing + " +hsync -vsync 2>/dev/null; xrandr --addmode " + output + " " + own + " 2>/dev/null; " + set + "_own; }";
}

struct ScreenFit {
  std::function<void()> settled;  // after a change, and once at the start
  int base = -1000, timer = 0, tries = 0;

  static bool isVirtual(const string& output) { return output.rfind("Virtual", 0) == 0; }
  void start() {
    App& a = App::get();
    int err;
    if (!XRRQueryExtension(a.dpy, &base, &err)) return;
    XRRSelectInput(a.dpy, a.root, RRScreenChangeNotifyMask | RROutputChangeNotifyMask);
    // The SPICE agent (UTM, virt-manager) passes on the window's size and shares the clipboard
    if (!access("/dev/virtio-ports/com.redhat.spice.0", F_OK)) launch({"spice-vdagent"});
    look();
  }
  bool event(XEvent& e) {
    if (e.type != base + RRScreenChangeNotify && e.type != base + RRNotify) return false;
    if (e.type == base + RRScreenChangeNotify) XRRUpdateConfiguration(&e);
    App& a = App::get();
    if (timer) a.cancel(timer);  // dragging a window's corner sends many
    timer = a.timer(250, [this] { timer = 0; look(); });
    return true;
  }
  void look() {
    App::get().exec({"xrandr", "--query"}, [this](string o, int st) {
      if (st) return;
      struct Out { string name, size, best; bool here, on; };
      vector<Out> outs;
      for (auto& l : split(o, '\n')) {
        if (l.empty() || l[0] == '\t' || l.rfind("Screen ", 0) == 0) continue;
        if (l[0] != ' ') {
          auto f = split(l, ' ');
          if (f.size() < 2) continue;
          bool on = false;
          for (auto& w : f) on |= w.find('x') != string::npos && w.find('+') != string::npos && isdigit((unsigned char)w[0]);
          outs.push_back({f[0], "", "", f[1] == "connected", on});
        } else if (!outs.empty()) {
          string m = trim(l);
          size_t sp = m.find(' ');
          string rest = sp == string::npos ? "" : m.substr(sp);
          m = m.substr(0, sp);
          if (rest.find('*') != string::npos) outs.back().size = sizeOf(m);
          if (rest.find('+') != string::npos && outs.back().best.empty()) outs.back().best = m;
        }
      }
      vector<string> cmd{"xrandr"};
      string last;
      for (auto& x : outs) if (x.here && x.on) last = x.name;
      config::reload();
      string chosen = config::get("resolution"), trial = config::get("trial");  // a size being tried out counts until its time is up
      size_t end = trial.rfind('@');
      if (end != string::npos && atoll(trial.c_str() + end + 1) > (long long)time(nullptr)) chosen = trial.substr(0, end);
      string fix;
      for (auto& x : outs) {
        if (!x.here && x.on) cmd.insert(cmd.end(), {"--output", x.name, "--off"});
        else if (x.here && !x.on) {
          cmd.insert(cmd.end(), {"--output", x.name, "--auto"});
          if (!last.empty()) cmd.insert(cmd.end(), {"--right-of", last});
          last = x.name;
        } else if (x.here && isVirtual(x.name)) {
          if (chosen.rfind(x.name + ":", 0) == 0) {  // the user's own size wins over what the virtual machine asks for
            string own = chosen.substr(x.name.size() + 1);
            int w, h;
            if (own != x.size && sscanf(own.c_str(), "%dx%d", &w, &h) == 2 && w >= 320 && h >= 200) fix = sizeCommand(x.name, w, h);
          } else if (!x.best.empty() && x.size != x.best) cmd.insert(cmd.end(), {"--output", x.name, "--preferred"});
        }
      }
      if (!fix.empty() && cmd.size() == 1) cmd = {"sh", "-c", fix};
      if (cmd.size() == 1 || ++tries > 5) { if (cmd.size() == 1) tries = 0; if (settled) settled(); return; }
      App::get().exec(cmd, [this](string, int) { look(); });
    });
  }
};

}  // namespace perch
