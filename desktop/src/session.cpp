// perch-session: prepares the X session, starts and supervises the desktop, and locks the screen.
//   --lock, --restart, --logout talk to the running session.
#include "screens.h"
#include <X11/Xatom.h>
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

pid_t spawn(const char* program) {
  pid_t p = fork();
  if (!p) {
    for (int s : {SIGTERM, SIGINT, SIGHUP, SIGCHLD}) signal(s, SIG_DFL);
    execlp(program, program, nullptr);
    _exit(127);
  }
  return p;
}
void run(const string& cmd) { if (system(cmd.c_str())) {} }

// ---- lock

pid_t locker = 0;
bool locked = false, hasPassword = false, restartLater = false;
ScreenFit fit;
int inhibitor = -1;
sd_bus* bus = nullptr;

void allowSleep() { if (inhibitor >= 0) close(inhibitor); inhibitor = -1; }
void delaySleep() {  // logind waits for us before the computer sleeps, so the lock is up before the picture is gone
  if (!bus || inhibitor >= 0) return;
  sd_bus_message* r = nullptr;
  int fd = -1;
  if (sd_bus_call_method(bus, "org.freedesktop.login1", "/org/freedesktop/login1", "org.freedesktop.login1.Manager", "Inhibit", nullptr, &r, "ssss",
                         "sleep", "Perch", "Locks the screen", "delay") >= 0 && sd_bus_message_read(r, "h", &fd) >= 0)
    inhibitor = fcntl(fd, F_DUPFD_CLOEXEC, 3);
  sd_bus_message_unref(r);
}
void lock() {
  if (!hasPassword) return allowSleep();
  locked = true;
  if (!locker) locker = spawn("perch-lock");
}
void checkPassword(std::function<void()> then = nullptr) {
  app.exec({"passwd", "-S"}, [then](string o, int st) {
    auto f = split(o, ' ');
    hasPassword = !st && f.size() > 1 && f[1] == "P";
    if (then) then();
  });
}
int onSleep(sd_bus_message* m, void*, sd_bus_error*) {
  int going = 0;
  sd_bus_message_read(m, "b", &going);
  if (!going) { delaySleep(); return 0; }
  checkPassword([] { lock(); });
  app.timer(3000, allowSleep);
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
void idleTime() {  // the X server's screen saver clock; players hold it back while a film runs
  int minutes = config::getInt("lockafter", 10);
  XSetScreenSaver(app.dpy, minutes > 0 ? std::min(minutes, 500) * 60 : 0, 0, PreferBlanking, DontAllowExposures);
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
    if (WIFEXITED(st) && !WEXITSTATUS(st)) { locked = false; if (restartLater) restart(); }
    else { usleep(100000); locker = spawn("perch-lock"); }  // it died without a password: cover the screen again
  }
  startParts();
}
int tell(const char* what) {
  if (!app.open("perch-session")) return 1;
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
    for (const char* w : {"LOCK", "RESTART", "LOGOUT"}) if (lower(w) == string(argv[1]).substr(std::min<size_t>(2, strlen(argv[1])))) return tell(w);
    fprintf(stderr, "Usage: perch-session [--lock | --restart | --logout]\n");
    return 1;
  }
  if (!app.open("perch-session")) return 1;
  for (const char* d : {"Desktop", "Documents", "Downloads", "Pictures", "Music", "Videos"}) mkdir((home() + "/" + d).c_str(), 0755);

  // Toolkits read their font size and scale from here
  string px = std::to_string(int(24 * app.scale));
  string r = "Xft.dpi:\t" + std::to_string(int(96 * app.scale)) + "\nXft.antialias:\t1\nXft.hinting:\t1\nXft.hintstyle:\thintslight\nXft.rgba:\tnone\nXcursor.theme:\tAdwaita\nXcursor.size:\t" + px + "\n";
  XChangeProperty(app.dpy, app.root, XA_RESOURCE_MANAGER, XA_STRING, 8, PropModeReplace, (unsigned char*)r.data(), int(r.size()));
  XSync(app.dpy, False);
  setenv("XDG_CURRENT_DESKTOP", "Perch", 1);
  setenv("XDG_SESSION_TYPE", "x11", 1);
  setenv("XCURSOR_THEME", "Adwaita", 1);
  setenv("XCURSOR_SIZE", px.c_str(), 1);
  run("dbus-update-activation-environment --systemd DISPLAY XAUTHORITY XDG_CURRENT_DESKTOP XDG_SESSION_TYPE XCURSOR_THEME XCURSOR_SIZE >/dev/null 2>&1");
  run("xset -b dpms 0 0 900 2>/dev/null");
  string res = config::get("resolution");
  bool safe = !res.empty();
  for (char c : res) safe &= isalnum((unsigned char)c) || strchr("-x:.", c);
  size_t colon = res.find(':');
  int rw = 0, rh = 0;
  if (safe && colon != string::npos && sscanf(res.c_str() + colon + 1, "%dx%d", &rw, &rh) == 2 && rw >= 320 && rh >= 200)
    run("{ " + sizeCommand(res.substr(0, colon), rw, rh) + "; } >/dev/null 2>&1");
  string kb = config::get("keyboard");
  safe = !kb.empty();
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
    if (fit.event(e)) return true;
    if (e.type == saver + ScreenSaverNotify) {
      if (((XScreenSaverNotifyEvent&)e).state == ScreenSaverOn && config::getInt("lockafter", 10) > 0) checkPassword([] { lock(); });
      return true;
    }
    if (e.type == ClientMessage && e.xclient.message_type == app.atom("_PERCH_SESSION")) {
      Atom a = Atom(e.xclient.data.l[0]);
      if (a == app.atom("LOCK")) checkPassword([] { lock(); });
      else if (a == app.atom("RESTART")) restart();
      else if (a == app.atom("LOGOUT") && !locked) quit(0);
      return true;
    }
    if (e.type == PropertyNotify && e.xproperty.atom == app.atom("_PERCH_LOCKED") && e.xproperty.state == PropertyNewValue && locked) {
      Atom t; int f; unsigned long n, left; unsigned char* d = nullptr;
      if (XGetWindowProperty(app.dpy, app.root, e.xproperty.atom, 0, 1, False, XA_CARDINAL, &t, &f, &n, &left, &d) == Success && d) {
        if (n && *(long*)d == 2) app.timer(150, allowSleep);  // a moment for the picture to reach the screen
        XFree(d);
      }
      return true;
    }
    return false;
  };
  app.onConfig = idleTime;
  idleTime();
  checkPassword();
  openBus();
  startParts();
  fit.settled = [] { if (app.wantedScale() != app.scale) restart(); };  // a Retina window became an ordinary one, or the other way
  fit.start();
  app.timer(2000, reap, true);  // in case a signal was missed
  int code = app.run();
  if (locker) kill(locker, SIGKILL);
  return code;
}
