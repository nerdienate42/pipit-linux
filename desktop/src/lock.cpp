// perch-lock: covers the screen until the account's password is entered.
// Exits with 0 only after PAM accepted the password; perch-session starts it again otherwise.
// It also shows the screensaver, over the password field when nobody has touched anything for a while.
//   --saver   only the screensaver. Any input ends it (exit code 3), unless _PERCH_LOCK_NOW has turned it into the lock meanwhile.
#include "login.h"
#include "saver.h"
#include <X11/Xatom.h>
#include <X11/extensions/Xfixes.h>
#include <X11/extensions/dpms.h>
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
  bool grabbed = false, secure, saving;
  double over = 0;  // how much of the screensaver covers the login picture
  std::unique_ptr<Scene> scenery;
  cairo_surface_t* stage = nullptr;
  long long touched = now(), began = now();
  int fromX = -1, fromY = -1;
  explicit Lock(bool saverOnly) : secure(!saverOnly), saving(saverOnly) {
    if (saving) { over = 1; settle(); }
    if (passwd* p = getpwuid(getuid())) { user = p->pw_name; fullName = string(p->pw_gecos).substr(0, string(p->pw_gecos).find(',')); }
    long one = 1;
    XChangeProperty(app.dpy, xid, app.atom("_PERCH_LOCK"), XA_CARDINAL, 32, PropModeReplace, (unsigned char*)&one, 1);
    if (secure) say(1);  // programs close their menus, which hold the keyboard
    show();
    hold();
    eachMinute(this);
    play();
  }
  static bool screenOff() {
    CARD16 level = 0;
    BOOL on = False;
    int a, b;
    return DPMSQueryExtension(app.dpy, &a, &b) && DPMSInfo(app.dpy, &level, &on) && on && level != DPMSModeOn;
  }
  void play() {  // about 25 pictures a second, none while the monitor sleeps
    bool active = saving || over > 0;
    if (active && !screenOff()) redraw();
    app.timer(!active ? 1000 : screenOff() ? 2000 : saving && over == 1 ? 40 : 15, [this] { play(); });
    if (time_t m = time(nullptr) / 60; m != minute) { minute = m; redraw(); }  // also when the computer has slept
    int minutes = config::getInt("saverafter", 5);
    if (!saving && ringTitle.empty() && secure && !busy && minutes > 0 && now() - touched > minutes * 60000LL) {
      saving = true; began = now();
      password.set("");
      settle();
    }
  }
  void settle() {  // where the pointer rests; moving away from there wakes the screen
    XWindow r, c;
    int x, y;
    unsigned m;
    XQueryPointer(app.dpy, app.root, &r, &c, &fromX, &fromY, &x, &y, &m);
    XFixesHideCursor(app.dpy, app.root);
  }
  // An alarm: the panel says what rings. It can be stopped without the password
  long ringId = 0;
  bool ringLater = false;
  time_t minute = 0;
  string ringTitle, ringText;
  void readRing() {
    Atom t; int f; unsigned long n = 0, left; unsigned char* d = nullptr;
    string s;
    if (XGetWindowProperty(app.dpy, app.root, app.atom("_PERCH_RINGING"), 0, 1024, False, AnyPropertyType, &t, &f, &n, &left, &d) == Success && d) { if (f == 8) s.assign((char*)d, n); XFree(d); }
    auto l = split(s + "\n\n\n\n", '\n');
    ringId = atol(l[0].c_str()); ringLater = l[1] == "1"; ringTitle = !s.empty() && l[2].empty() ? "Alarm" : l[2]; ringText = l[3];
    if (!ringTitle.empty()) {
      touched = now();
      if (saving) { saving = false; XFixesShowCursor(app.dpy, app.root); if (!secure) return app.quit(3); }
    }
    redraw();
  }
  void answerRing(const char* how) {
    XEvent e{};
    e.xclient.type = ClientMessage; e.xclient.window = app.root; e.xclient.format = 32;
    e.xclient.message_type = app.atom("_PERCH_PANEL");
    e.xclient.data.l[0] = long(app.atom(how)); e.xclient.data.l[1] = ringId;
    XSendEvent(app.dpy, app.root, False, StructureNotifyMask, &e);
    XFlush(app.dpy);
  }
  void between(Canvas& c, double mid, double top, double bottom) override {
    if (ringTitle.empty()) return;
    Color white = rgb(0xFFFFFF);
    Rect r{mid - 170, (top + bottom) / 2 - 56, 340, 112};
    c.fill(r, rgb(0xFFFFFF, 0.20), 20);
    c.stroke(r, rgb(0xFFFFFF, 0.40), 20);
    c.icon("bell", {r.x + 20, r.y + 18, 28, 28}, white);
    c.text(ringTitle, {r.x + 62, r.y + 12, r.w - 78, 22}, white, {15, true});
    c.text(ringText, {r.x + 62, r.y + 33, r.w - 78, 20}, rgb(0xFFFFFF, 0.85), {12.5});
    double bw = ringLater ? (r.w - 42) / 2 : r.w - 32, x = r.x + 16;
    auto one = [&](const char* label, const char* how, double strong) {
      Rect b{x, r.y + r.h - 48, bw, 34};
      c.fill(b, rgb(0xFFFFFF, hovering(b) ? strong + 0.12 : strong), 17);
      c.text(label, b, strong > 0.5 ? rgb(0x1C2340) : white, {13.5, true, false, false, 0});
      zone(c, b, [this, how](const Mouse& m) { if (m.button == 1) answerRing(how); });
      x += bw + 10;
    };
    if (ringLater) one("Snooze", "RING_SNOOZE", 0.22);
    one("Stop", "RING_STOP", 0.84);
  }
  // Whether an event only wakes the screen and is not meant for the password field
  bool wakes(XEvent& e) {
    if (e.type != KeyPress && e.type != ButtonPress && e.type != MotionNotify) return false;
    touched = now();
    if (!saving) return false;
    if (e.type == MotionNotify) {
      if (now() - began < 400) { fromX = e.xmotion.x_root; fromY = e.xmotion.y_root; }
      if (std::abs(e.xmotion.x_root - fromX) + std::abs(e.xmotion.y_root - fromY) < 8) return true;
    }
    saving = false;
    XFixesShowCursor(app.dpy, app.root);
    if (!secure) app.quit(3); else redraw();
    return true;
  }
  void lockNow() {
    if (secure) return;
    secure = true;
    grabbed = false;
    say(1);
    hold();
  }
  void paint(Canvas& c) override {
    if (saving) over = std::min(1.0, over + 0.045 * frameStep); else if (secure) over = std::max(0.0, over - 0.05 * frameStep);
    if (over < 1) LoginView::paint(c);
    if (over <= 0) { scenery.reset(); return; }  // the next time may bring another one
    if (over < 1) animate();
    // Soft shapes on a screen seen from afar: 1400 pixels across are enough, and keep the processor cool
    double k = std::min(1.0, 1400.0 * double(std::max<size_t>(1, app.screens().size())) / pw);
    int W = std::max(1, int(pw * k)), H = std::max(1, int(ph * k));
    if (!stage || cairo_image_surface_get_width(stage) != W || cairo_image_surface_get_height(stage) != H) {
      if (stage) cairo_surface_destroy(stage);
      stage = cairo_image_surface_create(CAIRO_FORMAT_RGB24, W, H);
    }
    cairo_t* cr = cairo_create(stage);
    if (!scenery) scenery = makeScene(config::get("saver", "hills"));
    scenery->paint(cr, W, H, double(now() - began) / 1000);
    cairo_destroy(cr);
    cairo_save(c.cr);
    cairo_scale(c.cr, w / W, h / H);
    cairo_set_source_surface(c.cr, stage, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(c.cr), CAIRO_FILTER_BILINEAR);
    cairo_paint_with_alpha(c.cr, over * over * (3 - 2 * over));
    cairo_restore(c.cr);
    time_t t = time(nullptr);
    char b[64];
    tm lt = *localtime(&t);
    strftime(b, sizeof b, config::get("clock") == "12" ? "%-I:%M" : "%H:%M", &lt);
    double size = std::clamp(h * 0.075, 36.0, 80.0);
    double sx = 0, bottom = h;
    for (auto& s : app.screens()) if (s.primary) { sx = s.x / app.scale; bottom = (s.y + s.h) / app.scale; }
    c.text(b, {sx + h * 0.06, bottom - h * 0.06 - size * 1.2, w / 2, size * 1.2}, rgb(0xFFFFFF, 0.85 * over), {size, true});
  }
  int holder = 0;
  void say(long v) { XChangeProperty(app.dpy, app.root, app.atom("_PERCH_LOCKED"), XA_CARDINAL, 32, PropModeReplace, (unsigned char*)&v, 1); }
  // Stays on top, and keeps trying until it owns both pointer and keyboard
  void hold() {
    XRaiseWindow(app.dpy, xid);
    bool k = XGrabKeyboard(app.dpy, xid, False, GrabModeAsync, GrabModeAsync, CurrentTime) == GrabSuccess;
    bool p = XGrabPointer(app.dpy, xid, False, ButtonPressMask | ButtonReleaseMask | PointerMotionMask, GrabModeAsync, GrabModeAsync, None, None, CurrentTime) == GrabSuccess;
    focused = true;
    if (secure && k && !grabbed) { grabbed = true; say(2); }  // 2: the screen is covered and safe to put to sleep
    if (secure && !k && !grabbed) say(1);
    if (holder) app.cancel(holder);
    holder = app.timer(k && p ? 1000 : 100, [this] { holder = 0; hold(); });
  }
  void submit(const string& pw) override {
    app.exec({"/proc/self/exe", "--check"}, [this](string, int st) {
      if (st) { rejected("That password is not right"); return; }
      XDeleteProperty(app.dpy, app.root, app.atom("_PERCH_LOCKED"));
      XSync(app.dpy, False);
      app.quit(0);
    }, pw);
  }
  vector<Foot> feet() override { return !Power::canSleep() ? vector<Foot>{} : vector<Foot>{{"moon", "Sleep", [] { launch({"systemctl", "suspend"}); }}}; }
};
}  // namespace

int main(int argc, char** argv) {
  if (argc > 1 && !strcmp(argv[1], "--check")) return check();
  for (int s : {SIGHUP, SIGINT}) signal(s, SIG_IGN);
  if (!app.open("perch-lock")) return 1;
  XSelectInput(app.dpy, app.root, PropertyChangeMask | StructureNotifyMask | SubstructureNotifyMask);
  bool saver = argc > 1 && !strcmp(argv[1], "--saver");
  Atom order = app.atom("_PERCH_LOCK_NOW");
  if (!saver) XDeleteProperty(app.dpy, app.root, order);
  Lock l(saver);
  auto obey = [&] {  // the order may be older than this program
    Atom t; int f; unsigned long n, left; unsigned char* d = nullptr;
    if (XGetWindowProperty(app.dpy, app.root, order, 0, 1, False, XA_CARDINAL, &t, &f, &n, &left, &d) == Success && d) { if (n) l.lockNow(); XFree(d); }
  };
  obey();
  l.readRing();
  app.filter = [&](XEvent& e) {
    if (l.wakes(e)) return true;
    if (e.type == PropertyNotify && e.xproperty.atom == app.atom("_PERCH_RINGING")) { l.readRing(); return true; }
    if (e.type == PropertyNotify && e.xproperty.atom == order) { obey(); return true; }
    if (e.type == ConfigureNotify && e.xconfigure.window == app.root) { l.cover(); return true; }
    if (e.type == MapNotify && e.xmap.window != l.xid) { XRaiseWindow(app.dpy, l.xid); return true; }
    return e.xany.window == app.root && e.type != PropertyNotify;
  };
  int r = app.run();
  return r;
}
