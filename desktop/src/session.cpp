// perch-session: prepares the X session, starts and supervises the desktop, and locks the screen.
//   --lock, --saver, --restart, --logout, --reboot, --poweroff talk to the running session.
#include "agenda.h"
#include "input.h"
#include "power.h"
#include "screens.h"
#include <X11/Xatom.h>
#include <X11/cursorfont.h>
#include <X11/XF86keysym.h>
#include <X11/extensions/dpms.h>
#include <X11/extensions/scrnsaver.h>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <systemd/sd-bus.h>
#include <unistd.h>

using namespace perch;

namespace {
App& app = App::get();
struct Part { const char* program; pid_t pid = 0; time_t started = 0; int crashes = 0; bool failed = false; };
Part parts[] = {{"perch-wm"}, {"perch-desktop"}, {"perch-panel"}};
int wake[2];
char** self;

pid_t spawn(const char* program, const char* option = nullptr) {
  pid_t p = fork();
  if (!p) {
    for (int s : {SIGTERM, SIGINT, SIGHUP, SIGCHLD}) signal(s, SIG_DFL);
    execlp(program, program, option, nullptr);
    _exit(127);
  }
  return p;
}
void run(const string& cmd) { if (system(cmd.c_str())) {} }

// ---- lock

pid_t locker = 0;
bool leaving = false;
bool locked = false, saving = false, hasPassword = false, restartLater = false;
ScreenFit fit;
Pointers pointers;
ToolkitSettings toolkits;
XWindow cover = 0;
int inhibitor = -1;
sd_bus* bus = nullptr;

int inhibit(const char* what, const char* why, const char* how) {
  sd_bus_message* r = nullptr;
  int fd = -1, kept = -1;
  if (sd_bus_call_method(bus, "org.freedesktop.login1", "/org/freedesktop/login1", "org.freedesktop.login1.Manager", "Inhibit", nullptr, &r, "ssss", what, "Perch", why, how) >= 0 && sd_bus_message_read(r, "h", &fd) >= 0)
    kept = fcntl(fd, F_DUPFD_CLOEXEC, 3);
  sd_bus_message_unref(r);
  return kept;
}
bool arming = false, allowed = false;  // the clock is being set for the next alarm; the computer may sleep once it is
void allowSleep() {
  if (arming) { allowed = true; return; }
  if (inhibitor >= 0) close(inhibitor);
  inhibitor = -1;
}
void delaySleep() {  // logind waits for us before the computer sleeps, so the lock is up before the picture is gone
  if (!bus || inhibitor >= 0) return;
  inhibitor = inhibit("sleep", "Locks the screen", "delay");
}
void lock() {
  if (!hasPassword) return allowSleep();
  if (locked && locker) return;
  locked = true;
  if (locker) {  // the screensaver turns into the lock
    long one = 1;
    XChangeProperty(app.dpy, app.root, app.atom("_PERCH_LOCK_NOW"), XA_CARDINAL, 32, PropModeReplace, (unsigned char*)&one, 1);
    XFlush(app.dpy);
  } else locker = spawn("perch-lock");
}
void startSaver() {
  if (locker || leaving) return;
  XDeleteProperty(app.dpy, app.root, app.atom("_PERCH_LOCK_NOW"));
  XSync(app.dpy, False);
  saving = true;
  locker = spawn("perch-lock", "--saver");
}
void checkPassword(std::function<void()> then = nullptr) {
  perch::hasPassword([then](bool yes) { hasPassword = yes; if (then) then(); });
}

// ---- alarms and timers wake the computer: before it sleeps, the hardware clock is set to the next one

time_t wakeFor = 0;
int lastWait = 0, watching = 0, lidQuiet = -1;
void setWake() {
  time_t at = time(nullptr), t = config::get("wakealarm", "on") == "on" ? agenda::nextRing(at) : 0;
  wakeFor = 0;
  if (!t) return;
  arming = true; allowed = false;
  // A little early, as waking takes a moment. Not at once, or it would ring while the computer still falls asleep, and be lost
  long s = std::max<long>(20, long(t - at) - 8);
  app.exec({"sudo", "-n", "/usr/lib/perch/wakeat", std::to_string(s)}, [at](string out, int st) {
    long n = atol(out.c_str());
    if (!st && n > 0) wakeFor = at + n; else fprintf(stderr, "perch-session: this computer cannot wake for an alarm\n");
    if (!arming) return;
    arming = false;
    if (allowed) allowSleep();
  });
}
bool rings() {
  Atom t; int f; unsigned long n = 0, left; unsigned char* d = nullptr;
  XGetWindowProperty(app.dpy, app.root, app.atom("_PERCH_RINGING"), 0, 1, False, AnyPropertyType, &t, &f, &n, &left, &d);
  if (d) XFree(d);
  return n > 0;
}
void endWatch() {
  if (watching) app.cancel(watching);
  if (lidQuiet >= 0) close(lidQuiet);
  watching = 0; lidQuiet = -1;
}
void woken() {
  agenda::tellPanel();  // time has passed, which its timers do not know
  if (!wakeFor) return;
  time_t off = time(nullptr) - wakeFor;
  wakeFor = 0;
  app.exec({"sudo", "-n", "/usr/lib/perch/wakeat", "0"});
  if (off < -5 || off > 60) return;  // somebody was earlier
  XResetScreenSaver(app.dpy);
  DPMSForceLevel(app.dpy, DPMSModeOn);
  XFlush(app.dpy);
  // With a closed lid it would sleep again at once. When it has rung and nobody came, it goes back to sleep
  lidQuiet = inhibit("handle-lid-switch", "An alarm rings", "block");
  static time_t began, since, silent;
  static bool before;
  began = since = time(nullptr); silent = 0; before = false;
  watching = app.timer(3000, [] {
    time_t now = time(nullptr);
    if (rings()) { if (!before) since = now; before = true; silent = 0; return; }
    if (!before && !silent && now - began < 90) return;
    if (!silent) silent = now;
    before = false;
    if (lidQuiet >= 0) { close(lidQuiet); lidQuiet = -1; }
    if (now - silent < 120) return;
    time_t next = agenda::nextRing(now);
    if (next && next - now < 90) return;
    XScreenSaverInfo i{};
    bool known = XScreenSaverQueryInfo(app.dpy, app.root, &i);
    long rest = known ? long(i.idle / 1000) : 0;
    bool nobody = rest >= 115 && ((locked && locker) || rest >= long(now - since) - 2);
    app.later([nobody] { endWatch(); if (nobody) launch({"systemctl", "suspend"}); });
  }, true);
}
int onSleep(sd_bus_message* m, void*, sd_bus_error*) {
  int going = 0;
  sd_bus_message_read(m, "b", &going);
  if (lastWait) app.cancel(lastWait), lastWait = 0;  // it would let go of the next one
  if (!going) { arming = false; delaySleep(); woken(); return 0; }
  endWatch();
  setWake();
  checkPassword([] { lock(); });
  lastWait = app.timer(3000, [] { lastWait = 0; arming = false; allowSleep(); });
  return 0;
}
int onLock(sd_bus_message*, void*, sd_bus_error*) { checkPassword([] { lock(); }); return 0; }
void openBus() {
  if (sd_bus_open_system(&bus) < 0) { bus = nullptr; return; }
  sd_bus_match_signal(bus, nullptr, "org.freedesktop.login1", "/org/freedesktop/login1", "org.freedesktop.login1.Manager", "PrepareForSleep", onSleep, nullptr);
  sd_bus_message* r = nullptr;
  const char* path = nullptr;
  if (sd_bus_call_method(bus, "org.freedesktop.login1", "/org/freedesktop/login1", "org.freedesktop.login1.Manager", "GetSessionByPID", nullptr, &r, "u", 0) >= 0 &&
      sd_bus_message_read(r, "o", &path) >= 0)
    sd_bus_match_signal(bus, nullptr, "org.freedesktop.login1", path, "org.freedesktop.login1.Session", "Lock", onLock, nullptr);
  sd_bus_message_unref(r);
  delaySleep();
  app.watch(sd_bus_get_fd(bus), [] { while (sd_bus_process(bus, nullptr) > 0) {} });
}
// ---- when nobody is there: screensaver, lock, screen off, sleep

bool plugged = true;
int lockAfter() { return std::clamp(config::getInt("lockafter", 10), 0, 500); }
int saverAfter() { return std::clamp(config::getInt("saverafter", 5), 0, 500); }
int firstOf(std::initializer_list<int> v) { int m = 0; for (int x : v) if (x && (!m || x < m)) m = x; return m; }
int idleStart() { return firstOf({lockAfter(), saverAfter(), Power::canSleep() ? Power::sleepAfter(plugged) : 0}); }
void idleTime() {  // the X server's screen saver clock; players hold it back while a film runs
  XSetScreenSaver(app.dpy, idleStart() * 60, 0, DontPreferBlanking, DontAllowExposures);
  int off = Power::screenOff(plugged) * 60, a, b;
  if (!DPMSQueryExtension(app.dpy, &a, &b)) return;
  if (off) { DPMSSetTimeouts(app.dpy, 0, 0, CARD16(off)); DPMSEnable(app.dpy); } else DPMSSetTimeouts(app.dpy, 0, 0, 0);
}
vector<int> due;  // timers that run while nobody is there
void idle(bool on) {
  for (int t : due) app.cancel(t);
  due.clear();
  if (!on || leaving) return;
  int from = idleStart();
  auto at = [&](int minutes, std::function<void()> f) { if (!minutes) return; if (minutes <= from) f(); else due.push_back(app.timer((minutes - from) * 60000, f)); };
  int saver = saverAfter(), lock_ = lockAfter();
  if (!lock_ || saver <= lock_) at(saver, startSaver);  // a lock that comes first has the same picture
  at(lock_, [] { checkPassword([] { lock(); }); });
  if (Power::canSleep()) at(Power::sleepAfter(plugged), [] {
    XScreenSaverInfo i{};
    if (XScreenSaverQueryInfo(app.dpy, app.root, &i) && i.idle > 50000) launch({"systemctl", "suspend"});  // somebody may be at the lock screen
  });
}

// The lid and the power button are logind's affair, unless something else was chosen
int lidHold = -1, keyHold = -1;
string lidFile;
bool lidShut = false;
bool isShut() { return !lidFile.empty() && readFile(lidFile).find("closed") != string::npos; }
void holdButtons() {
  auto hold = [](int& fd, bool want, const char* what) {
    if (want && fd < 0 && bus) fd = inhibit(what, "Chosen in Settings, Power", "block");
    if (!want && fd >= 0) { close(fd); fd = -1; }
  };
  hold(lidHold, config::get("lid", "sleep") != "sleep", "handle-lid-switch");
  hold(keyHold, config::get("powerkey", "off") != "off", "handle-power-key");
}
void powerButton() {
  string k = config::get("powerkey", "off");
  if (k == "sleep") launch({"systemctl", "suspend"});
  else if (k == "lock") checkPassword([] { lock(); });
}
void watchPower() {
  bool now = Power::read().plugged;
  if (now != plugged) { plugged = now; idleTime(); }
  if (lidHold < 0) return;
  bool shut = isShut();
  if (shut && !lidShut && config::get("lid") == "lock") { checkPassword([] { lock(); }); app.timer(1500, [] { if (isShut()) { DPMSForceLevel(app.dpy, DPMSModeOff); XFlush(app.dpy); } }); }
  if (!shut && lidShut) { DPMSForceLevel(app.dpy, DPMSModeOn); XResetScreenSaver(app.dpy); XFlush(app.dpy); }
  lidShut = shut;
}

// ---- parts

void quit(int code) {
  for (auto& p : parts) if (p.pid) kill(p.pid, SIGTERM);
  app.quit(code);
}
void restart() {
  if (locked) { restartLater = true; return; }
  for (auto& p : parts) if (p.pid) { kill(p.pid, SIGTERM); waitpid(p.pid, nullptr, 0); }
  allowSleep();
  execvp(self[0], self);
  _exit(1);
}
// The picture fades out (the window manager does that), and only then the session or the computer stops
void fadeOut(bool on) {
  long one = 1;
  leaving = on;
  if (on) XChangeProperty(app.dpy, app.root, app.atom("_PERCH_ENDING"), XA_CARDINAL, 32, PropModeReplace, (unsigned char*)&one, 1);
  else XDeleteProperty(app.dpy, app.root, app.atom("_PERCH_ENDING"));
  if (!on && cover) { XUnmapWindow(app.dpy, cover); XSetCloseDownMode(app.dpy, DestroyAll); }
  XFlush(app.dpy);
}
void leave(const string& how) {
  if (leaving) return;
  fadeOut(true);
  app.timer(420, [how] {
    // Stays black when window manager and session are gone and the X server is not yet: this window outlives us
    XSetWindowAttributes at{};
    at.override_redirect = True;
    at.background_pixel = BlackPixel(app.dpy, app.screen);
    if (!cover) cover = XCreateWindow(app.dpy, app.root, 0, 0, 16384, 16384, 0, CopyFromParent, InputOutput, CopyFromParent, CWOverrideRedirect | CWBackPixel, &at);
    XMapRaised(app.dpy, cover);
    XSetCloseDownMode(app.dpy, RetainPermanent);
    XSync(app.dpy, False);
    if (how == "logout") return quit(0);
    app.exec({"systemctl", how}, [](string, int st) { if (st) fadeOut(false); });
    app.timer(20000, [] { fadeOut(false); });  // still here: something held it back
  });
}
void startParts() { for (auto& p : parts) if (!p.pid && !p.failed) { p.pid = spawn(p.program); p.started = time(nullptr); } }
void reap() {
  int st;
  for (auto& p : parts)
    if (p.pid && waitpid(p.pid, &st, WNOHANG) == p.pid) {
      p.pid = 0;
      p.crashes = time(nullptr) - p.started < 5 ? p.crashes + 1 : 0;
      if (p.crashes > 5) { p.failed = true; fprintf(stderr, "perch-session: %s keeps failing, giving up on it\n", p.program); }
    }
  if (parts[0].failed) return quit(1);
  if (locker && waitpid(locker, &st, WNOHANG) == locker) {
    locker = 0;
    bool saver = saving;
    saving = false;
    if (!locked && saver) idle(false);  // the screensaver ended, and nothing was locked
    else if (WIFEXITED(st) && !WEXITSTATUS(st)) { locked = false; idle(false); if (restartLater) restart(); }
    else { usleep(100000); locker = spawn("perch-lock"); }  // it died without a password: cover the screen again
  }
  startParts();
}
int tell(const char* what) {
  if (!app.open("perch-session")) return 1;
  // After an update the session of before may still run. One older than 0.1.4 does not know how to end the computer.
  string w = lower(what);
  if (w == "reboot" || w == "poweroff") {
    Atom t; int f; unsigned long n = 0, left; unsigned char* d = nullptr;
    XGetWindowProperty(app.dpy, app.root, app.atom("_PERCH_CAN_END"), 0, 1, False, XA_CARDINAL, &t, &f, &n, &left, &d);
    if (d) XFree(d);
    if (!n) { execlp("systemctl", "systemctl", w.c_str(), nullptr); return 1; }
  }
  XEvent e{};
  e.xclient.type = ClientMessage;
  e.xclient.window = app.root;
  e.xclient.message_type = app.atom("_PERCH_SESSION");
  e.xclient.format = 32;
  e.xclient.data.l[0] = long(app.atom(what));
  XSendEvent(app.dpy, app.root, False, StructureNotifyMask, &e);
  XSync(app.dpy, False);
  return 0;
}
}  // namespace

int main(int argc, char** argv) {
  self = argv;
  if (argc > 1) {
    for (const char* w : {"LOCK", "SAVER", "RESTART", "LOGOUT", "REBOOT", "POWEROFF"}) if (lower(w) == string(argv[1]).substr(std::min<size_t>(2, strlen(argv[1])))) return tell(w);
    fprintf(stderr, "Usage: perch-session [--lock | --saver | --restart | --logout | --reboot | --poweroff]\n");
    return 1;
  }
  if (!app.open("perch-session")) return 1;
  XDefineCursor(app.dpy, app.root, XCreateFontCursor(app.dpy, XC_left_ptr));
  for (const char* d : {"Desktop", "Documents", "Downloads", "Pictures", "Music", "Videos"}) mkdir((home() + "/" + d).c_str(), 0755);

  // Toolkits read their font size and scale from here
  string px = std::to_string(int(24 * app.scale));
  string r = "Xft.dpi:\t" + std::to_string(int(96 * app.scale)) + "\nXft.antialias:\t1\nXft.hinting:\t1\nXft.hintstyle:\thintslight\nXft.rgba:\tnone\nXcursor.theme:\tAdwaita\nXcursor.size:\t" + px + "\n";
  XChangeProperty(app.dpy, app.root, XA_RESOURCE_MANAGER, XA_STRING, 8, PropModeReplace, (unsigned char*)r.data(), int(r.size()));
  XSync(app.dpy, False);
  setenv("XDG_CURRENT_DESKTOP", "Perch", 1);
  setenv("XDG_SESSION_TYPE", "x11", 1);
  run("dbus-update-activation-environment --systemd DISPLAY XAUTHORITY XDG_CURRENT_DESKTOP XDG_SESSION_TYPE XCURSOR_THEME XCURSOR_SIZE >/dev/null 2>&1");
  run("xset -b 2>/dev/null");
  ScreenFit::atOnce();
  string kb = config::get("keyboard");
  bool safe = !kb.empty();
  for (char c : kb) safe &= isalnum((unsigned char)c) || strchr("-_:", c);
  if (safe) {
    size_t v = kb.find(':');
    run("setxkbmap -layout " + kb.substr(0, v) + " -variant '" + (v == string::npos ? "" : kb.substr(v + 1)) + "' >/dev/null 2>&1");
  }

  if (pipe2(wake, O_CLOEXEC | O_NONBLOCK)) return 1;
  auto handler = [](int s) { char c = char(s); if (write(wake[1], &c, 1)) {} };
  for (int s : {SIGTERM, SIGINT, SIGHUP, SIGCHLD}) signal(s, handler);
  app.watch(wake[0], [] {
    char c;
    bool stop = false;
    while (read(wake[0], &c, 1) == 1) stop |= c != SIGCHLD;
    if (stop) quit(0); else reap();
  });

  XSelectInput(app.dpy, app.root, PropertyChangeMask | StructureNotifyMask);
  int saver = -1000, err;
  if (XScreenSaverQueryExtension(app.dpy, &saver, &err)) XScreenSaverSelectInput(app.dpy, app.root, ScreenSaverNotifyMask);
  app.filter = [&](XEvent& e) {
    if (pointers.event(e)) return true;
    if (e.type == KeyPress && e.xkey.window == app.root && XLookupKeysym(&e.xkey, 0) == XF86XK_PowerOff) { powerButton(); return true; }
    if (fit.event(e)) return true;
    if (e.type == saver + ScreenSaverNotify) {
      if (((XScreenSaverNotifyEvent&)e).state == ScreenSaverOn) idle(true); else if (!locker) idle(false);
      return true;
    }
    if (e.type == ClientMessage && e.xclient.message_type == app.atom("_PERCH_SESSION")) {
      Atom a = Atom(e.xclient.data.l[0]);
      if (a == app.atom("LOCK")) checkPassword([] { lock(); });
      else if (a == app.atom("SAVER")) app.timer(400, startSaver);  // once the pointer that asked for it has come to rest
      else if (a == app.atom("RESTART")) restart();
      else if (locked) return true;
      else if (a == app.atom("LOGOUT")) leave("logout");
      else if (a == app.atom("REBOOT")) leave("reboot");
      else if (a == app.atom("POWEROFF")) leave("poweroff");
      return true;
    }
    if (e.type == PropertyNotify && e.xproperty.atom == app.atom("_PERCH_LOCKED") && e.xproperty.state == PropertyNewValue && locked) {
      Atom t; int f; unsigned long n, left; unsigned char* d = nullptr;
      if (XGetWindowProperty(app.dpy, app.root, e.xproperty.atom, 0, 1, False, XA_CARDINAL, &t, &f, &n, &left, &d) == Success && d) {
        if (n && *(long*)d == 2) app.timer(500, allowSleep);  // the lock screen fades in, and nothing else may be left in the picture
        XFree(d);
      }
      return true;
    }
    return false;
  };
  app.onConfig = [] { idleTime(); holdButtons(); pointers.apply(); toolkits.apply(); };
  XDeleteProperty(app.dpy, app.root, app.atom("_PERCH_ENDING"));
  long yes = 1;
  XChangeProperty(app.dpy, app.root, app.atom("_PERCH_CAN_END"), XA_CARDINAL, 32, PropModeReplace, (unsigned char*)&yes, 1);
  pointers.start();
  toolkits.start();
  plugged = Power::read().plugged;
  idleTime();
  checkPassword();
  openBus();
  lidFile = Power::lidFile();
  lidShut = isShut();
  holdButtons();
  XGrabKey(app.dpy, XKeysymToKeycode(app.dpy, XF86XK_PowerOff), AnyModifier, app.root, True, GrabModeAsync, GrabModeAsync);
  app.timer(3000, watchPower, true);
  if (setupPending()) parts[2].program = "perch-install";  // nothing but the setup, until there is an account
  startParts();
  if (liveSession() && !getenv("PERCH_WELCOMED")) {  // what most people start the stick for. Closing it leaves the desktop to look around
    setenv("PERCH_WELCOMED", "1", 1);
    app.timer(2500, [] { launch({"perch-install"}); });
  }
  if (config::get("netdrives") == "on" && !getenv("PERCH_DRIVES")) {  // the ones that are to be there after a login
    setenv("PERCH_DRIVES", "1", 1);
    const char* k = getenv("KRB5CCNAME");
    app.exec({"sudo", "-n", "/usr/lib/perch/netdrive", "reconnect"}, nullptr, "\n\n\n" + string(k ? k : "") + "\n");
  }
  fit.settled = [] { if (app.wantedScale() != app.scale) restart(); };  // a Retina window became an ordinary one, or the other way
  fit.start();
  app.timer(10000, reap, true);  // in case a signal was missed
  int code = app.run();
  if (locker) kill(locker, SIGKILL);
  if (!access(("/run/netdrives/" + std::to_string(getuid())).c_str(), F_OK)) run("sudo -n /usr/lib/perch/netdrive leave >/dev/null 2>&1");
  return code;
}
