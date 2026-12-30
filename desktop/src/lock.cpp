// perch-lock: covers the screen until the account's password is entered.
// Exits with 0 only after PAM accepted the password; perch-session starts it again otherwise.
#include "login.h"
#include <X11/Xatom.h>
#include <csignal>
#include <cstring>
#include <pwd.h>
#include <security/pam_appl.h>
#include <unistd.h>

using namespace perch;

namespace {
App& app = App::get();

// Runs as a separate process (perch-lock --check) because PAM pauses after a wrong password.
int check() {
  static string pw;
  char b[1024];
  ssize_t n;
  while ((n = read(0, b, sizeof b)) > 0 && pw.size() < 4096) pw.append(b, size_t(n));
  passwd* p = getpwuid(getuid());
  if (!p) return 1;
  pam_conv conv{[](int count, const pam_message** m, pam_response** r, void*) {
    auto* a = (pam_response*)calloc(size_t(count), sizeof(pam_response));
    if (!a) return PAM_BUF_ERR;
    for (int i = 0; i < count; i++) if (m[i]->msg_style == PAM_PROMPT_ECHO_OFF) a[i].resp = strdup(pw.c_str());
    *r = a;
    return PAM_SUCCESS;
  }, nullptr};
  pam_handle_t* h = nullptr;
  if (pam_start("perch-lock", p->pw_name, &conv, &h) != PAM_SUCCESS) return 1;
  int e = pam_authenticate(h, 0);
  if (e == PAM_SUCCESS) pam_setcred(h, PAM_REFRESH_CRED);
  pam_end(h, e);
  explicit_bzero(pw.data(), pw.size());
  return e == PAM_SUCCESS ? 0 : 1;
}

class Lock : public LoginView {
 public:
  bool grabbed = false;
  Lock() {
    if (passwd* p = getpwuid(getuid())) { user = p->pw_name; fullName = string(p->pw_gecos).substr(0, string(p->pw_gecos).find(',')); }
    long one = 1;
    XChangeProperty(app.dpy, xid, app.atom("_PERCH_LOCK"), XA_CARDINAL, 32, PropModeReplace, (unsigned char*)&one, 1);
    say(1);  // programs close their menus, which hold the keyboard
    show();
    hold();
    eachMinute(this);
  }
  void say(long v) { XChangeProperty(app.dpy, app.root, app.atom("_PERCH_LOCKED"), XA_CARDINAL, 32, PropModeReplace, (unsigned char*)&v, 1); }
  // Stays on top, and keeps trying until it owns both pointer and keyboard
  void hold() {
    XRaiseWindow(app.dpy, xid);
    bool k = XGrabKeyboard(app.dpy, xid, False, GrabModeAsync, GrabModeAsync, CurrentTime) == GrabSuccess;
    bool p = XGrabPointer(app.dpy, xid, False, ButtonPressMask | ButtonReleaseMask | PointerMotionMask, GrabModeAsync, GrabModeAsync, None, None, CurrentTime) == GrabSuccess;
    focused = true;
    if (k && !grabbed) { grabbed = true; say(2); }  // 2: the screen is covered and safe to put to sleep
    if (!k && !grabbed) say(1);
    app.timer(k && p ? 1000 : 100, [this] { hold(); });
  }
  void submit(const string& pw) override {
    app.exec({"/proc/self/exe", "--check"}, [this](string, int st) {
      if (st) { rejected("That password is not right"); return; }
      XDeleteProperty(app.dpy, app.root, app.atom("_PERCH_LOCKED"));
      XSync(app.dpy, False);
      app.quit(0);
    }, pw);
  }
  vector<Foot> feet() override { return {{"moon", "Sleep", [] { launch({"systemctl", "suspend"}); }}}; }
};
}  // namespace

int main(int argc, char** argv) {
  if (argc > 1 && !strcmp(argv[1], "--check")) return check();
  for (int s : {SIGHUP, SIGINT}) signal(s, SIG_IGN);
  if (!app.open("perch-lock")) return 1;
  XSelectInput(app.dpy, app.root, PropertyChangeMask | StructureNotifyMask | SubstructureNotifyMask);
  Lock l;
  app.filter = [&](XEvent& e) {
    if (e.type == ConfigureNotify && e.xconfigure.window == app.root) { l.cover(); return true; }
    if (e.type == MapNotify && e.xmap.window != l.xid) { XRaiseWindow(app.dpy, l.xid); return true; }
    return e.xany.window == app.root && e.type != PropertyNotify;
  };
  int r = app.run();
  return r;
}
