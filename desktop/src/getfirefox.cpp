// perch-getfirefox: downloads Firefox from Mozilla when it is started for the first time, then opens it.
#include "perch.h"
#include <cstdlib>
#include <unistd.h>

using namespace perch;

namespace {
App& app = App::get();
const char* Program = "/usr/bin/firefox";
const char* StatusFile = "/run/perch-firefox/status";

class Get : public View {
 public:
  vector<string> args;
  enum { Working, Offline, Failed } state = Working;
  double percent = 0, shown = 0;
  string what = "Connecting to Mozilla";
  int poll = 0;
  explicit Get(vector<string> a) : View("Firefox", 440, 330), args(std::move(a)) { show(); start(); }
  void start() {
    state = Working; percent = shown = 0; what = "Connecting to Mozilla";
    app.cancel(poll);
    poll = app.timer(400, [this] {
      string s = trim(readFile(StatusFile));
      size_t sp = s.find(' ');
      if (sp != string::npos && atoi(s.c_str()) >= 0) { percent = atof(s.c_str()); what = s.substr(sp + 1, s.find('\t') - sp - 1); }
      redraw();
    }, true);
    // No password is asked: the helper can only fetch this one program, signed by Mozilla
    app.exec({"sudo", "-n", "/usr/lib/perch/admin", "firefox"}, [this](string o, int) {
      app.cancel(poll);
      if (!access(Program, X_OK)) {
        config::set("pinned", config::get("pinned"));  // the dock looks at the programs again
        vector<string> v{"firefox"};
        v.insert(v.end(), args.begin(), args.end());
        launch(v);
        app.quit(0);
        return;
      }
      state = o.find("OFFLINE") != string::npos ? Offline : Failed;
      redraw();
    });
    redraw();
  }
  void closeRequest() override { app.quit(0); }  // a download that has begun goes on
  bool key(const Key& k) override { if (k.sym == XK_Escape) closeRequest(); else if (k.sym == XK_Return && state != Working) start(); return true; }
  void paint(Canvas& c) override {
    const Theme& t = theme();
    c.fill({0, 0, w, h}, t.bg);
    titlebar(c, {0, 0, w, BarH});
    c.icon("perch-web", {w / 2 - 40, BarH + 14, 80, 80}, {});
    double y = BarH + 108;
    c.text(state == Working ? "Getting Firefox" : state == Offline ? "No internet connection" : "Firefox could not be installed", {20, y, w - 40, 30}, t.ink, {19, true, false, false, 0});
    c.text(state == Working ? "It comes straight from Mozilla and opens when ready." : state == Offline ? "Connect from the menu bar, then try again." : "Details are in /run/perch-firefox/log.",
           {30, y + 34, w - 60, 24}, t.dim, {13, false, false, false, 0});
    if (state == Working) {
      shown = approach(shown, percent, 0.08);
      if (shown != percent) animate();
      Rect bar{w / 2 - 150, y + 76, 300, 8};
      c.fill(bar, Color{t.ink.r, t.ink.g, t.ink.b, 0.10}, 4);
      c.fill({bar.x, bar.y, std::max(8.0, bar.w * shown / 100), 8}, t.accent, 4);
      c.text(what + "…", {20, bar.y + 16, w - 40, 24}, t.dim, {12.5, false, false, false, 0});
    } else {
      button(c, {w / 2 - 126, h - 58, 120, 34}, "Close", [this] { closeRequest(); });
      button(c, {w / 2 + 6, h - 58, 120, 34}, "Try Again", [this] { start(); }, Primary);
    }
  }
};
}  // namespace

int main(int argc, char** argv) {
  if (!app.open("firefox")) return 1;  // under this name the dock shows it as Firefox
  Get g(vector<string>(argv + 1, argv + argc));
  return app.run();
}
