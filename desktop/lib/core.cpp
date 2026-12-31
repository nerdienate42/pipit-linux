#include "perch.h"
#include <X11/Xatom.h>
#include <X11/Xresource.h>
#include <X11/extensions/Xfixes.h>
#include <X11/extensions/Xrandr.h>
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <cstring>
#include <clocale>
#include <dirent.h>
#include <fcntl.h>
#include <fstream>
#include <poll.h>
#include <set>
#include <sstream>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

namespace perch {

// ---------------------------------------------------------------- helpers

size_t nextChar(const string& s, size_t i) {
  if (i >= s.size()) return s.size();
  for (i++; i < s.size() && (s[i] & 0xC0) == 0x80; i++) {}
  return i;
}
size_t prevChar(const string& s, size_t i) {
  if (!i) return 0;
  for (i--; i > 0 && (s[i] & 0xC0) == 0x80; i--) {}
  return i;
}
void appendUtf8(string& s, unsigned c) {
  if (c < 0x80) s += char(c);
  else if (c < 0x800) { s += char(0xC0 | c >> 6); s += char(0x80 | (c & 63)); }
  else if (c < 0x10000) { s += char(0xE0 | c >> 12); s += char(0x80 | (c >> 6 & 63)); s += char(0x80 | (c & 63)); }
  else { s += char(0xF0 | c >> 18); s += char(0x80 | (c >> 12 & 63)); s += char(0x80 | (c >> 6 & 63)); s += char(0x80 | (c & 63)); }
}
unsigned decodeUtf8(const string& s, size_t& i) {
  unsigned char c = s[i++];
  if (c < 0x80) return c;
  int n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : -1;
  if (n < 0) return 0xFFFD;
  unsigned v = c & (0x3F >> n);
  while (n--) {
    if (i >= s.size() || (s[i] & 0xC0) != 0x80) return 0xFFFD;
    v = v << 6 | (s[i++] & 63);
  }
  return v;
}
string readFile(const string& p) {
  std::ifstream f(p, std::ios::binary);
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}
bool writeFile(const string& p, const string& d) {
  // Write beside the target and rename, so a crash never leaves half a file.
  char real[4096];
  string target = realpath(p.c_str(), real) ? real : p;
  struct stat st;
  bool exists = stat(target.c_str(), &st) == 0;
  string tmp = target + ".perch-tmp";
  int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, exists ? st.st_mode & 07777 : 0666);
  if (fd < 0) return false;
  size_t off = 0;
  while (off < d.size()) {
    ssize_t n = ::write(fd, d.data() + off, d.size() - off);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) { ::close(fd); unlink(tmp.c_str()); return false; }
    off += n;
  }
  if (exists) { fchmod(fd, st.st_mode & 07777); }
  bool ok = fsync(fd) == 0 || errno == EINVAL;
  ok = ::close(fd) == 0 && ok;
  if (!ok || rename(tmp.c_str(), target.c_str()) != 0) { unlink(tmp.c_str()); return false; }
  return true;
}
string trim(string s) {
  while (!s.empty() && isspace((unsigned char)s.back())) s.pop_back();
  size_t i = 0;
  while (i < s.size() && isspace((unsigned char)s[i])) i++;
  return s.substr(i);
}
vector<string> split(const string& s, char sep) {
  vector<string> out;
  string cur;
  std::stringstream ss(s);
  while (std::getline(ss, cur, sep)) out.push_back(cur);
  return out;
}
string home() { const char* h = getenv("HOME"); return h && *h ? h : "/"; }
string lower(string s) { for (char& c : s) if (c >= 'A' && c <= 'Z') c += 32; return s; }
static string withUnit(double b, double step) {
  const char* u[] = {"B", "KB", "MB", "GB", "TB"};
  int i = 0;
  while (b >= step && i < 4) { b /= step; i++; }
  char buf[32];
  snprintf(buf, sizeof buf, i && b < 10 ? "%.1f %s" : "%.0f %s", b, u[i]);
  return buf;
}

double frameStep = 1;
bool liveSession() { return !access("/run/live/medium", F_OK); }
bool setupPending() { return !access("/etc/pipit/setup", F_OK); }
double approach(double now, double target, double rate) {
  double n = now + (target - now) * (1 - std::pow(1 - rate, frameStep));
  return std::abs(target - n) < 0.004 * std::max(1.0, std::abs(target)) ? target : n;
}
string humanSize(double b) { return withUnit(b, 1000); }
string humanMemory(double b) { return withUnit(b, 1024); }

// ---------------------------------------------------------------- theme and config

Color rgb(unsigned h, double a) { return {(h >> 16 & 255) / 255.0, (h >> 8 & 255) / 255.0, (h & 255) / 255.0, a}; }
Color mix(Color a, Color b, double t) {
  return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t};
}
Rect Rect::meet(const Rect& o) const {
  double x1 = std::max(x, o.x), y1 = std::max(y, o.y);
  double x2 = std::min(x + w, o.x + o.w), y2 = std::min(y + h, o.y + o.h);
  return {x1, y1, std::max(0.0, x2 - x1), std::max(0.0, y2 - y1)};
}

namespace {
std::map<string, string> conf;
Theme current;
string confPath() { return home() + "/.config/perch/perch.conf"; }

void buildTheme() {
  Theme t;
  t.dark = conf["mode"] == "dark";
  if (t.dark) {
    t.bg = rgb(0x1C1C1F); t.surface = rgb(0x202024); t.raised = rgb(0x2E2E33); t.line = rgb(0x3D3D44);
    t.ink = rgb(0xF4F4F6); t.dim = rgb(0x9C9CA6); t.hair = rgb(0xFFFFFF, 0.10);
    t.glassInk = rgb(0xFFFFFF); t.glassDim = rgb(0xFFFFFF, 0.62); t.glassLift = rgb(0xFFFFFF, 0.13);
  } else {
    t.bg = rgb(0xF5F5F8); t.surface = rgb(0xFFFFFF); t.raised = rgb(0xEFEFF3); t.line = rgb(0xD9D9E0);
    t.ink = rgb(0x1B1B20); t.dim = rgb(0x6C6C76); t.hair = rgb(0x000000, 0.09);
    t.glassInk = rgb(0x16161B); t.glassDim = rgb(0x16161B, 0.60); t.glassLift = rgb(0xFFFFFF, 0.42);
  }
  string a = conf["accent"];
  unsigned c = a == "teal" ? 0x0B8F87 : a == "violet" ? 0x7B4DE0 : a == "rose" ? 0xD93A74 : a == "red" ? 0xD0252F : a == "amber" ? 0xC96A06 : a == "graphite" ? 0x62626C : 0x1668E3;
  t.accent = rgb(c);
  if (t.dark) t.accent = mix(t.accent, rgb(0xFFFFFF), 0.14);
  t.onAccent = rgb(0xFFFFFF);
  t.wash = mix(t.surface, t.accent, t.dark ? 0.30 : 0.13);
  t.warn = t.dark ? rgb(0xFF5D55) : rgb(0xD92D27);
  current = t;
}
}  // namespace

const Theme& theme() { return current; }

void config::reload() {
  conf.clear();
  for (auto& l : split(readFile("/etc/perch/perch.conf") + "\n" + readFile("/etc/perch/edition.conf") + "\n" + readFile(confPath()), '\n')) {
    size_t eq = l.find('=');
    if (eq != string::npos && l[0] != '#') conf[trim(l.substr(0, eq))] = trim(l.substr(eq + 1));
  }
  buildTheme();
}
string config::get(const string& k, const string& d) { auto i = conf.find(k); return i == conf.end() || i->second.empty() ? d : i->second; }
int config::getInt(const string& k, int d) { string s = get(k); return s.empty() ? d : atoi(s.c_str()); }
void config::set(const string& k, const string& v) {
  reload();
  conf[k] = v;
  string out = "# Perch desktop settings\n";
  for (auto& [a, b] : conf) if (!b.empty()) out += a + "=" + b + "\n";
  mkdir((home() + "/.config").c_str(), 0755);
  mkdir((home() + "/.config/perch").c_str(), 0755);
  writeFile(confPath(), out);
  buildTheme();
  App& a = App::get();
  if (a.dpy) {
    long one = time(nullptr);
    XChangeProperty(a.dpy, a.root, a.atom("_PERCH_CONFIG"), XA_CARDINAL, 32, PropModeReplace, (unsigned char*)&one, 1);
    XFlush(a.dpy);
  }
}

// ---------------------------------------------------------------- application

static long long nowMs() {
  timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

App& App::get() { static App a; return a; }

Atom App::atom(const char* n) {
  auto i = atoms.find(n);
  return i != atoms.end() ? i->second : atoms[n] = XInternAtom(dpy, n, False);
}

static int quietErrors(Display*, XErrorEvent* e) {
  // Windows of other programs may vanish at any time; that is not fatal.
  if (getenv("PERCH_DEBUG")) fprintf(stderr, "X error %d, request %d\n", e->error_code, e->request_code);
  return 0;
}

vector<App::Screen> App::screens() {
  vector<Screen> out;
  int n = 0;
  if (XRRMonitorInfo* m = XRRGetMonitors(dpy, root, True, &n)) {
    for (int i = 0; i < n; i++) {
      char* nm = XGetAtomName(dpy, m[i].name);
      out.push_back({m[i].x, m[i].y, m[i].width, m[i].height, m[i].primary != 0, nm ? nm : ""});
      if (nm) XFree(nm);
    }
    XRRFreeMonitors(m);
  }
  if (out.empty()) {
    XWindowAttributes a;
    XGetWindowAttributes(dpy, root, &a);
    out.push_back({0, 0, a.width, a.height, true, ""});
  }
  bool any = false;
  for (auto& s : out) any |= s.primary;
  if (!any) out[0].primary = true;
  return out;
}

void App::watchScreens(std::function<void()> f) {
  int err;
  screensChanged = std::move(f);
  if (XRRQueryExtension(dpy, &rrBase, &err)) XRRSelectInput(dpy, root, RRScreenChangeNotifyMask | RRCrtcChangeNotifyMask | RROutputChangeNotifyMask);
}

static double autoScale(Display* d, XWindow root) {
  int n = 0;
  double best = 1;
  if (XRRMonitorInfo* m = XRRGetMonitors(d, root, True, &n)) {
    for (int i = 0; i < n; i++) {
      if (!m[i].primary && i) continue;
      double dpi = m[i].mwidth > 60 ? m[i].width * 25.4 / m[i].mwidth : 96;
      best = dpi >= 200 ? 2 : dpi >= 160 ? 1.5 : dpi >= 135 ? 1.25 : 1;
      // Virtual screens claim about 100 dpi whatever they are shown on. This many lines means a Retina display.
      char* nm = XGetAtomName(d, m[i].name);
      if (nm && !strncmp(nm, "Virtual", 7) && m[i].height >= 1600) best = 2;
      if (nm) XFree(nm);
      best = std::max(1.0, std::min(best, std::floor(m[i].height / 700.0 * 4) / 4));
    }
    XRRFreeMonitors(m);
  }
  return best;
}

double App::wantedScale() const {
  double s = atof(config::get("scale").c_str());
  return s >= 1 && s <= 3 ? s : autoScale(dpy, root);
}

bool App::open(const string& nm) {
  name = nm;
  setlocale(LC_ALL, "");
  if (!setlocale(LC_CTYPE, nullptr) || !strstr(setlocale(LC_CTYPE, nullptr), "UTF")) setlocale(LC_CTYPE, "C.UTF-8");
  signal(SIGPIPE, SIG_IGN);
  config::reload();
  dpy = XOpenDisplay(nullptr);
  if (!dpy) { fprintf(stderr, "%s: cannot open display\n", nm.c_str()); return false; }
  fcntl(ConnectionNumber(dpy), F_SETFD, FD_CLOEXEC);
  XSetErrorHandler(quietErrors);
  screen = DefaultScreen(dpy);
  root = RootWindow(dpy, screen);
  visual = DefaultVisual(dpy, screen);
  scale = wantedScale();
  // The pointer: every program asks for the same one, also those that start before a session has set these
  setenv("XCURSOR_THEME", "Adwaita", 1);
  setenv("XCURSOR_SIZE", std::to_string(int(24 * scale)).c_str(), 1);
  XSetLocaleModifiers("");
  im = XOpenIM(dpy, nullptr, nullptr, nullptr);
  XVisualInfo vi;
  if (XMatchVisualInfo(dpy, screen, 32, TrueColor, &vi)) { argb = vi.visual; argbMap = XCreateColormap(dpy, root, argb, AllocNone); }
  Atom cm = atom("_NET_WM_CM_S0");
  composited = argb && XGetSelectionOwner(dpy, cm) != None;
  int fe;
  if (XFixesQueryExtension(dpy, &fixesBase, &fe)) XFixesSelectSelectionInput(dpy, root, cm, XFixesSetSelectionOwnerNotifyMask | XFixesSelectionWindowDestroyNotifyMask);
  helper = XCreateSimpleWindow(dpy, root, -10, -10, 1, 1, 0, 0, 0);
  XSelectInput(dpy, helper, PropertyChangeMask);
  XSelectInput(dpy, root, PropertyChangeMask);
  return true;
}

int App::timer(int ms, std::function<void()> f, bool repeat) {
  timers.push_back({nextTimer, nowMs() + ms, repeat ? ms : 0, std::move(f)});
  return nextTimer++;
}
void App::cancel(int id) {
  timers.erase(std::remove_if(timers.begin(), timers.end(), [&](Timer& t) { return t.id == id; }), timers.end());
}

int App::run() {
  running = true;
  while (running) {
    while (XPending(dpy)) {
      XEvent e;
      XNextEvent(dpy, &e);
      if (XFilterEvent(&e, None)) continue;
      handle(e);
    }
    while (!deferred.empty()) {
      auto d = std::move(deferred);
      deferred.clear();
      for (auto& f : d) f();
    }
    long long t = nowMs();
    vector<int> due;
    for (auto& tm : timers) if (tm.due <= t) due.push_back(tm.id);
    for (int id : due) {
      auto it = std::find_if(timers.begin(), timers.end(), [&](Timer& x) { return x.id == id; });
      if (it == timers.end()) continue;
      auto f = it->f;
      if (it->every) it->due = t + it->every; else timers.erase(it);
      f();
    }
    for (auto& [id, w] : windows) if (w->dirty && w->visible) w->repaint();
    if (!running) break;
    if (beforeWait) beforeWait();
    XFlush(dpy);
    if (XEventsQueued(dpy, QueuedAfterFlush) || !deferred.empty()) continue;

    vector<pollfd> p{{ConnectionNumber(dpy), POLLIN, 0}};
    for (auto& [fd, f] : fds) p.push_back({fd, POLLIN, 0});
    int wait = -1;
    t = nowMs();
    for (auto& tm : timers) { int d = int(std::max(0LL, tm.due - t)); if (wait < 0 || d < wait) wait = d; }
    if (poll(p.data(), p.size(), wait) > 0) {
      if (p[0].revents & (POLLHUP | POLLERR)) return 1;
      for (size_t i = 1; i < p.size(); i++)
        if (p[i].revents) { auto f = fds.find(p[i].fd); if (f != fds.end()) { auto fn = f->second; fn(); } }
    }
  }
  XSync(dpy, False);
  return exitCode;
}

void App::handle(XEvent& e) {
  if (e.type == MappingNotify) XRefreshKeyboardMapping(&e.xmapping);
  // Xlib keeps its own idea of the screen's size and has to be told
  if (e.type == ConfigureNotify && e.xconfigure.window == root) XRRUpdateConfiguration(&e);
  if (screensChanged && (e.type == rrBase + RRScreenChangeNotify || e.type == rrBase + RRNotify || (e.type == ConfigureNotify && e.xconfigure.window == root))) {
    if (e.type == rrBase + RRScreenChangeNotify) XRRUpdateConfiguration(&e);
    if (screenTimer) cancel(screenTimer);  // the size, the monitors and their places change one after the other
    screenTimer = timer(180, [this] { screenTimer = 0; screensChanged(); });
  }
  if (filter && filter(e)) return;
  if (e.type == fixesBase + XFixesSelectionNotify) {
    composited = argb && ((XFixesSelectionNotifyEvent&)e).owner != None;
    for (auto& [id, w] : windows) { w->glassSent.clear(); w->dirty = true; }
    return;
  }
  if (e.type == PropertyNotify && e.xproperty.window == root && e.xproperty.atom == atom("_PERCH_CONFIG")) {
    config::reload();
    for (auto& [id, w] : windows) w->dirty = true;
    if (onConfig) onConfig();
    return;
  }
  if (e.type == PropertyNotify && e.xproperty.window == root && e.xproperty.atom == atom("_PERCH_LOCKED") && e.xproperty.state == PropertyNewValue) {
    closePopups();  // their grabs would keep the lock screen from the keyboard
    return;
  }
  if (e.type == SelectionRequest) return serveSelection(e.xselectionrequest);
  if (e.type == SelectionClear) { owned.erase(e.xselectionclear.selection); return; }
  if (e.type == SelectionNotify) return receiveSelection(e.xselection);
  auto i = windows.find(e.xany.window);
  if (i != windows.end()) i->second->dispatch(e);
}

void App::copy(const string& t, bool primary) {
  Atom sel = primary ? XA_PRIMARY : atom("CLIPBOARD");
  owned[sel] = t;
  XSetSelectionOwner(dpy, sel, helper, CurrentTime);
}
void App::requestPaste(View* w, bool primary) {
  Atom sel = primary ? XA_PRIMARY : atom("CLIPBOARD");
  auto i = owned.find(sel);
  if (i != owned.end()) { string s = i->second; w->pasted(s); return; }
  pasteTarget = w;
  XConvertSelection(dpy, sel, atom("UTF8_STRING"), atom("_PERCH_PASTE"), helper, CurrentTime);
}
void App::serveSelection(XSelectionRequestEvent& r) {
  XEvent n{};
  n.xselection.type = SelectionNotify;
  n.xselection.requestor = r.requestor;
  n.xselection.selection = r.selection;
  n.xselection.target = r.target;
  n.xselection.time = r.time;
  n.xselection.property = None;
  Atom prop = r.property ? r.property : r.target;
  auto i = owned.find(r.selection);
  if (i != owned.end()) {
    Atom utf8 = atom("UTF8_STRING"), targets = atom("TARGETS"), plain = atom("text/plain;charset=utf-8");
    if (r.target == targets) {
      Atom list[] = {targets, utf8, plain, XA_STRING};
      XChangeProperty(dpy, r.requestor, prop, XA_ATOM, 32, PropModeReplace, (unsigned char*)list, 4);
      n.xselection.property = prop;
    } else if (r.target == utf8 || r.target == plain || r.target == XA_STRING) {
      long most = XExtendedMaxRequestSize(dpy);
      if (!most) most = XMaxRequestSize(dpy);
      size_t len = std::min(i->second.size(), size_t(most * 4 - 256));
      XChangeProperty(dpy, r.requestor, prop, r.target, 8, PropModeReplace, (const unsigned char*)i->second.data(), int(len));
      n.xselection.property = prop;
    }
  }
  XSendEvent(dpy, r.requestor, False, 0, &n);
}
static string takeProperty(Display* d, XWindow w, Atom p, Atom* type) {
  string out;
  int fmt;
  unsigned long n, left = 1;
  long off = 0;
  while (left) {
    unsigned char* data = nullptr;
    if (XGetWindowProperty(d, w, p, off, 65536, False, AnyPropertyType, type, &fmt, &n, &left, &data) != Success || !data) break;
    if (fmt == 8) out.append((char*)data, n);
    XFree(data);
    if (fmt != 8 || !n) break;
    off += n / 4;
  }
  XDeleteProperty(d, w, p);
  return out;
}
static Bool isPasteChunk(Display*, XEvent* e, XPointer a) {
  return e->type == PropertyNotify && e->xproperty.atom == *(Atom*)a && e->xproperty.state == PropertyNewValue;
}
void App::receiveSelection(XSelectionEvent& e) {
  View* w = pasteTarget;
  pasteTarget = nullptr;
  if (!w || e.property == None) return;
  bool alive = false;
  for (auto& [id, x] : windows) alive |= x == w;
  if (!alive) return;
  Atom type = 0, prop = e.property;
  XEvent junk;
  while (XCheckIfEvent(dpy, &junk, isPasteChunk, (XPointer)&prop)) {}
  string s = takeProperty(dpy, helper, prop, &type);
  if (type == atom("INCR")) {  // large transfers arrive in chunks
    s.clear();
    XFlush(dpy);
    long long until = nowMs() + 3000;
    while (nowMs() < until) {
      XEvent pe;
      if (!XCheckIfEvent(dpy, &pe, isPasteChunk, (XPointer)&prop)) {
        pollfd p{ConnectionNumber(dpy), POLLIN, 0};
        poll(&p, 1, 50);
        continue;
      }
      string part = takeProperty(dpy, helper, prop, &type);
      if (part.empty()) break;
      s += part;
      until = nowMs() + 3000;
    }
  }
  if (!s.empty()) w->pasted(s);
}

// ---------------------------------------------------------------- processes

static void childSetup() {
  signal(SIGPIPE, SIG_DFL);
  sigset_t none;
  sigemptyset(&none);
  sigprocmask(SIG_SETMASK, &none, nullptr);
}
static vector<char*> cargs(vector<string>& a) {
  vector<char*> v;
  for (auto& s : a) v.push_back(s.data());
  v.push_back(nullptr);
  return v;
}

void App::exec(vector<string> argv, std::function<void(string, int)> done, const string& input) {
  int p[2], in[2] = {-1, -1};
  if (pipe2(p, O_CLOEXEC)) return;
  if (!input.empty()) {  // small inputs only: they must fit the pipe
    if (input.size() > 60000 || pipe2(in, O_CLOEXEC)) return;
    if (::write(in[1], input.data(), input.size()) < 0) {}
    ::close(in[1]);
  }
  auto av = cargs(argv);
  pid_t pid = fork();
  if (!pid) {
    childSetup();
    setenv("LC_ALL", "C.UTF-8", 1);
    int nul = in[0] >= 0 ? in[0] : ::open("/dev/null", O_RDONLY);
    dup2(nul, 0); dup2(p[1], 1); dup2(p[1], 2);
    execvp(av[0], av.data());
    _exit(127);
  }
  ::close(p[1]);
  if (in[0] >= 0) ::close(in[0]);
  if (pid < 0) { ::close(p[0]); return; }
  auto buf = std::make_shared<string>();
  int fd = p[0];
  watch(fd, [this, fd, pid, buf, done] {
    char b[8192];
    ssize_t n = ::read(fd, b, sizeof b);
    if (n > 0) { buf->append(b, n); return; }
    if (n < 0 && errno == EINTR) return;
    unwatch(fd);
    ::close(fd);
    int st = 0;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    if (done) done(*buf, WIFEXITED(st) ? WEXITSTATUS(st) : 128);
  });
}

void launch(vector<string> argv, const string& cwd) {
  if (argv.empty()) return;
  auto av = cargs(argv);
  pid_t pid = fork();
  if (!pid) {
    childSetup();
    setsid();
    if (fork()) _exit(0);  // orphan it, so nobody has to reap
    if (chdir(cwd.empty() ? home().c_str() : cwd.c_str())) {}
    int nul = ::open("/dev/null", O_RDWR);
    dup2(nul, 0);
    execvp(av[0], av.data());
    _exit(127);
  }
  if (pid > 0) waitpid(pid, nullptr, 0);
  // The dock shows that something is on its way, whoever started it
  App& a = App::get();
  if (!a.dpy) return;
  XEvent e{};
  e.xclient.type = ClientMessage;
  e.xclient.window = a.root;
  e.xclient.message_type = a.atom("_PERCH_LAUNCH");
  e.xclient.format = 32;
  size_t i = 0;
  while (i + 1 < argv.size() && argv[i] == "env") i++;
  e.xclient.data.l[0] = long(a.atom(argv[i].substr(argv[i].rfind('/') + 1).c_str()));
  XSendEvent(a.dpy, a.root, False, StructureNotifyMask, &e);
  XFlush(a.dpy);
}

// ---------------------------------------------------------------- installed applications

void DesktopApp::start(const string& file) const {
  vector<string> a = argv;
  if (!file.empty()) a.push_back(file);
  if (terminal) a.insert(a.begin(), {"perch-term", "-e"});
  launch(a);
}

vector<DesktopApp> installedApps() {
  vector<DesktopApp> out;
  std::set<string> seen;
  for (string dir : {home() + "/.local/share/applications", string("/usr/local/share/applications"), string("/usr/share/applications"), string("/usr/share/perch/applications")}) {
    DIR* d = opendir(dir.c_str());
    if (!d) continue;
    while (dirent* e = readdir(d)) {
      string f = e->d_name;
      if (f.size() < 9 || f.substr(f.size() - 8) != ".desktop" || !seen.insert(f).second) continue;
      DesktopApp a;
      a.id = f;
      a.file = dir + "/" + f;
      bool in = false, hidden = false, isApp = false;
      string ex, cats;
      for (auto& l : split(readFile(dir + "/" + f), '\n')) {
        if (!l.empty() && l[0] == '[') { in = l.rfind("[Desktop Entry]", 0) == 0; continue; }
        size_t eq = l.find('=');
        if (!in || eq == string::npos) continue;
        string k = trim(l.substr(0, eq)), v = trim(l.substr(eq + 1));
        if (k == "Name") a.name = v;
        else if (k == "Comment") a.comment = v;
        else if (k == "Icon") a.icon = v;
        else if (k == "Exec") ex = v;
        else if (k == "Categories") cats = v;
        else if (k == "Terminal") a.terminal = v == "true";
        else if (k == "Type") isApp = v == "Application";
        else if ((k == "NoDisplay" || k == "Hidden") && v == "true") hidden = true;
        else if (k == "OnlyShowIn" && v.find("Perch") == string::npos) hidden = true;
      }
      if (f == "perch-install.desktop" && !liveSession()) hidden = true;  // every update of the desktop brings the file back
      if (hidden || !isApp || a.name.empty() || ex.empty()) continue;
      string cur;
      bool quote = false, have = false;
      auto push = [&] { if (have && !(cur.size() == 2 && cur[0] == '%')) a.argv.push_back(cur); cur.clear(); have = false; };
      for (size_t i = 0; i < ex.size(); i++) {
        if (ex[i] == '"') { quote = !quote; have = true; }
        else if (ex[i] == '\\' && quote && i + 1 < ex.size()) cur += ex[++i];
        else if (ex[i] == ' ' && !quote) push();
        else { cur += ex[i]; have = true; }
      }
      push();
      auto hasCat = [&](const char* c) { return cats.find(c) != string::npos; };
      a.category = hasCat("Settings") || hasCat("System") ? "System" : hasCat("Network") ? "Internet"
                 : hasCat("Audio") || hasCat("Video") || hasCat("Graphics") ? "Media" : hasCat("Office") ? "Office"
                 : hasCat("Game") ? "Games" : hasCat("Development") ? "Development" : "Accessories";
      if (!a.argv.empty()) out.push_back(a);
    }
    closedir(d);
  }
  std::sort(out.begin(), out.end(), [](auto& x, auto& y) { return lower(x.name) < lower(y.name); });
  return out;
}

static bool looksLikeText(const string& path) {
  std::ifstream f(path, std::ios::binary);
  char b[2048];
  f.read(b, sizeof b);
  for (int i = 0; i < f.gcount(); i++) if (!b[i]) return false;
  return true;
}

void openPath(const string& path) {
  struct stat st;
  if (stat(path.c_str(), &st)) return;
  if (S_ISDIR(st.st_mode)) return launch({"perch-files", path});
  if (!S_ISREG(st.st_mode)) return;
  size_t slash = path.rfind('/'), dot = path.rfind('.');
  string ext = dot != string::npos && (slash == string::npos || dot > slash) ? lower(path.substr(dot + 1)) : "";
  static const std::set<string> web{"html", "htm", "xhtml"};
  static const std::set<string> look{"pdf", "png", "jpg", "jpeg", "gif", "webp", "avif", "heic", "heif", "svg", "bmp", "ico", "tif", "tiff"};
  static const std::set<string> play{"mp4", "m4v", "mkv", "webm", "mov", "avi", "ogv", "mpg", "mpeg", "ts", "mts", "wmv", "flv", "3gp",
                                     "mp3", "ogg", "oga", "opus", "flac", "wav", "m4a", "aac", "wma", "aif", "aiff", "m3u", "m3u8"};
  if (look.count(ext)) return launch({"perch-view", path});
  if (ext == "ics") return launch({"perch-calendar", path});
  if (play.count(ext)) return launch({"perch-play", path});
  if (web.count(ext)) return launch({"firefox", "file://" + [&] {
    string o; char b[4];
    for (unsigned char c : path) {
      if (isalnum(c) || strchr("/-_.~", c)) o += char(c);
      else { snprintf(b, sizeof b, "%%%02X", c); o += b; }
    }
    return o; }()});
  if (looksLikeText(path)) return launch({"perch-edit", path});
  launch({"xdg-open", path});
}

void chime(const string& sound, bool always) {
  static long long last = 0;
  if (!always && (config::get("chimes", "on") == "off" || nowMs() - last < 150)) return;
  last = nowMs();
  const char* dir = getenv("PERCH_SOUNDS");
  App::get().exec({"pw-play", "--media-role=Notification", (dir ? string(dir) : "/usr/share/perch/sounds") + "/" + sound + ".wav"});
}
void notify(const string& title, const string& text, const string& icon, const string& open) {
  vector<string> v{"notify-send", "-a", App::get().name, "-i", icon};
  if (!open.empty()) v.insert(v.end(), {"-h", "string:x-perch-open:" + open});
  v.insert(v.end(), {"--", title, text});
  App::get().exec(v);
}

void hasPassword(std::function<void(bool)> f) {
  // Someone from a domain is not in this file, and passwd knows nothing about them. They logged in with a password
  bool here = false;
  string id = ":" + std::to_string(getuid()) + ":";
  for (auto& l : split(readFile("/etc/passwd"), '\n')) { auto v = split(l, ':'); here |= v.size() > 2 && ":" + v[2] + ":" == id; }
  if (!here) return f(true);
  App::get().exec({"passwd", "-S"}, [f](string o, int st) { auto v = split(o, ' '); f(!st && v.size() > 1 && v[1] == "P"); });
}
void readSound(std::function<void(Sound)> f) {
  App::get().exec({"wpctl", "get-volume", "@DEFAULT_AUDIO_SINK@"}, [f](string s, int st) {
    Sound r;
    size_t c = s.find("Volume:");
    r.ok = st == 0 && c != string::npos;
    if (r.ok) { r.volume = atof(s.c_str() + c + 7); r.muted = s.find("MUTED") != string::npos; }
    f(r);
  });
}
// The sound system keeps volumes too, but on some hardware it comes up silent all the same. So the desktop keeps what the user chose.
static string soundFile() { return home() + "/.local/state/perch/volume"; }
static long soundChanges = 0;
static void setSoundNow(double v, bool muted) {
  char b[16];
  snprintf(b, sizeof b, "%.2f", std::clamp(v, 0.0, 1.0));
  App::get().exec({"wpctl", "set-volume", "@DEFAULT_AUDIO_SINK@", b});
  App::get().exec({"wpctl", "set-mute", "@DEFAULT_AUDIO_SINK@", muted ? "1" : "0"});
}
void rememberSound(const Sound& s) {
  soundChanges++;
  if (!s.ok) return;
  std::error_code e;
  std::filesystem::create_directories(home() + "/.local/state/perch", e);
  writeFile(soundFile(), std::to_string(int(std::lround(s.volume * 100))) + (s.muted ? " muted\n" : "\n"));
}
void applySound(double v, bool muted) { setSoundNow(v, muted); rememberSound({v, muted, true}); }
void restoreSound() {
  static int tries = 0;
  static bool found = false;
  if (tries++ > 80) return;  // no sound device
  App::get().exec({"wpctl", "inspect", "@DEFAULT_AUDIO_SINK@"}, [](string o, int st) {
    if (st || o.find("node.name") == string::npos || o.find("auto_null") != string::npos) { App::get().timer(750, restoreSound); return; }
    if (found) return;
    found = true;
    // The device's own settings may still arrive after it; look again twice
    for (int ms : {1, 1500, 5000}) App::get().timer(ms, [] {
      if (soundChanges) return;
      readSound([](Sound now) {
        if (!now.ok || soundChanges) return;
        string kept = readFile(soundFile());
        double v = kept.empty() ? (now.volume < 0.05 ? 0.5 : now.volume) : atoi(kept.c_str()) / 100.0;
        bool muted = kept.find("muted") != string::npos;
        if (std::abs(v - now.volume) > 0.015 || muted != now.muted) setSoundNow(v, muted);
      });
    });
  });
}

}  // namespace perch
