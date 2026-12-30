// perch-askpass: asks for the password when sudo needs it (SUDO_ASKPASS). Prints it for sudo and forgets it.
#include "perch.h"
#include <cstdio>
#include <unistd.h>

using namespace perch;

namespace {
App& app = App::get();

class Ask : public View {
 public:
  TextField pass;
  string why, warn;
  Ask(const string& reason, bool again) : View("Administrator Password", 400, 236), why(reason) {
    if (again) warn = "That password was not right. Try again.";
    pass.secret = true;
    pass.placeholder = "Your password";
    pass.onEnter = [this] { ok(); };
    focusField(&pass);
    show();
  }
  void ok() {
    if (pass.text.empty()) return;
    printf("%s\n", pass.text.c_str());
    fflush(stdout);
    app.quit(0);
  }
  void closeRequest() override { app.quit(1); }
  bool key(const Key& k) override { if (k.sym == XK_Escape) app.quit(1); return true; }
  void paint(Canvas& c) override {
    const Theme& t = theme();
    c.fill({0, 0, w, h}, t.surface);
    titlebar(c, {0, 0, w, BarH});
    c.gradient({24, 60, 44, 44}, 13, mix(rgb(0x1E9E57), rgb(0xFFFFFF), 0.2), rgb(0x1E9E57));
    c.icon("lock", {34, 70, 24, 24}, rgb(0xFFFFFF));
    c.text(why, {84, 56, w - 108, 30}, t.ink, {15, true});
    c.text(warn.empty() ? "Type your password to allow this." : warn, {84, 82, w - 108, 24}, warn.empty() ? t.dim : t.warn, {13});
    field(c, {24, 124, w - 48, 36}, pass, "lock");
    button(c, {w - 236, h - 54, 100, 34}, "Cancel", [] { app.quit(1); });
    button(c, {w - 128, h - 54, 104, 34}, "Allow", [this] { ok(); }, Primary, !pass.text.empty());
  }
};
}  // namespace

int main() {
  if (!app.open("perch-settings")) return 1;
  // sudo runs this again after a wrong password; the note that it did is kept under sudo's own process id
  const char* dir = getenv("XDG_RUNTIME_DIR");
  string mark = string(dir ? dir : "/tmp") + "/perch-ask-" + std::to_string(getppid());
  bool again = !access(mark.c_str(), F_OK);
  writeFile(mark, "");
  const char* r = getenv("PERCH_REASON");
  Ask a(r && *r ? r : "Change system settings", again);
  int code = app.run();
  if (code) unlink(mark.c_str());
  return code;
}
