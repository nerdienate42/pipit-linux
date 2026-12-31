// perch-wm: reparenting window manager with snapping, workspaces and a window switcher.
#include "compositor.h"
#include <X11/cursorfont.h>
#include <X11/Xatom.h>
#include <X11/XKBlib.h>
#include <X11/Xproto.h>
#include <X11/XF86keysym.h>
#include <X11/extensions/Xrandr.h>
#include <X11/extensions/shape.h>
#include <algorithm>
#include <cairo/cairo-xlib.h>
#include <climits>
#include <csignal>
#include <cstring>
#include <ctime>
#include <sys/stat.h>
#include <unistd.h>

using namespace perch;

namespace {
App& app = App::get();
Display* dpy;
XWindow root;
constexpr int Workspaces = 4;
int titleH, gripW, minW, minH;
Compositor comp;
int workspace = 0;

struct Box { int x = 0, y = 0, w = 0, h = 0; };
enum Snap { None_, Left, Right, TopLeft, TopRight, BottomLeft, BottomRight };

struct Client {
  XWindow win = 0, frame = 0, grip = 0, transient = 0;
  Box box, saved;  // outer frame geometry; saved is what to restore to
  bool deco = true, maximized = false, fullscreen = false, minimized = false, dialog = false, urgent = false;
  bool unified = false, fixedSize = false, takesInput = true, takeFocus = false, canDelete = false;
  Snap snap = None_;
  int ws = 0;
  bool hot = false;
  Visual* visual = nullptr;
  int depth = 24;
  XSizeHints hints{};
  string title;
  int bw() const { return deco && !fullscreen && !comp.on() ? 1 : 0; }  // the compositor draws its own edge
  int top() const { return deco && !unified && !fullscreen ? titleH : bw(); }
  int cw() const { return std::max(1, box.w - 2 * bw()); }
  int ch() const { return std::max(1, box.h - top() - bw()); }
  bool shown() const { return !minimized && ws == workspace; }
  bool tiled() const { return maximized || fullscreen || snap != None_; }
};
struct Fixed { XWindow win; bool dock; long strut[4]; };  // panels and the desktop

vector<Client*> stack;     // bottom to top, also the focus history
vector<Client*> ordered;   // oldest first, for the task bar
vector<Fixed> fixedWins;
Client* focused = nullptr;
bool desktopShown = false;

struct Drag {
  Client* c = nullptr;
  bool resize = false, moved = false;
  int startX = 0, startY = 0, edges = 0;  // edges: 1 left, 2 right, 4 top, 8 bottom
  Box from;
  int target = -1;  // Snap value, or 100 for maximize
} drag;

XWindow preview = 0;
Cursor cursors[16];
bool superDown = false, superUsed = false;
Time lastTitleClick = 0;
Client* lastTitleClient = nullptr;

Atom A(const char* n) { return app.atom(n); }
void setProp(XWindow w, const char* name, Atom type, const vector<long>& v) {
  XChangeProperty(dpy, w, A(name), type, 32, PropModeReplace, (const unsigned char*)v.data(), int(v.size()));
}
vector<long> getProp(XWindow w, const char* name) {
  Atom t; int f; unsigned long n, left; unsigned char* d = nullptr;
  vector<long> v;
  if (XGetWindowProperty(dpy, w, A(name), 0, 1024, False, AnyPropertyType, &t, &f, &n, &left, &d) == Success && d) {
    if (f == 32) v.assign((long*)d, (long*)d + n);
    XFree(d);
  }
  return v;
}
string getText(XWindow w, const char* name) {
  Atom t; int f; unsigned long n, left; unsigned char* d = nullptr;
  string s;
  if (XGetWindowProperty(dpy, w, A(name), 0, 1024, False, AnyPropertyType, &t, &f, &n, &left, &d) == Success && d) {
    if (f == 8) s.assign((char*)d, n);
    XFree(d);
  }
  return s;
}
bool contains(const vector<long>& v, const char* a) { return std::find(v.begin(), v.end(), long(A(a))) != v.end(); }

Client* byWin(XWindow w) { for (auto c : stack) if (c->win == w) return c; return nullptr; }
Client* byFrame(XWindow w) { for (auto c : stack) if (c->frame == w) return c; return nullptr; }
Client* byGrip(XWindow w) { for (auto c : stack) if (c->grip == w) return c; return nullptr; }

App::Screen screenAt(int x, int y) {
  auto all = app.screens();
  for (auto& s : all) if (x >= s.x && y >= s.y && x < s.x + s.w && y < s.y + s.h) return s;
  for (auto& s : all) if (s.primary) return s;
  return all[0];
}
Box workArea(const App::Screen& s) {
  Box b{s.x, s.y, s.w, s.h};
  int H = DisplayHeight(dpy, app.screen), W = DisplayWidth(dpy, app.screen);
  for (auto& f : fixedWins) {
    if (!f.dock) continue;
    ::Window unused; int wx, wy; unsigned ww, wh, bw, dp;
    if (!XGetGeometry(dpy, f.win, &unused, &wx, &wy, &ww, &wh, &bw, &dp)) continue;
    if (wx + int(ww) <= s.x || wx >= s.x + s.w || wy + int(wh) <= s.y || wy >= s.y + s.h) continue;  // it stands on another monitor
    if (f.strut[3]) b.h = std::min(b.h, std::max(100, H - int(f.strut[3]) - b.y));
    if (f.strut[2] && f.strut[2] > s.y) { int d = int(f.strut[2]) - b.y; b.y += d; b.h -= d; }
    if (f.strut[0] && f.strut[0] > s.x) { int d = int(f.strut[0]) - b.x; b.x += d; b.w -= d; }
    if (f.strut[1]) b.w = std::min(b.w, std::max(100, W - int(f.strut[1]) - b.x));
  }
  return b;
}
App::Screen screenOf(const Client* c) { return screenAt(c->box.x + c->box.w / 2, c->box.y + c->box.h / 2); }

// ---------------------------------------------------------------- published state

void publishLists() {
  vector<long> list, stacked;
  for (auto c : ordered) list.push_back(c->win);
  for (auto c : stack) stacked.push_back(c->win);
  setProp(root, "_NET_CLIENT_LIST", XA_WINDOW, list);
  setProp(root, "_NET_CLIENT_LIST_STACKING", XA_WINDOW, stacked);
}
void publishState(Client* c) {
  vector<long> v;
  if (c->maximized) { v.push_back(A("_NET_WM_STATE_MAXIMIZED_VERT")); v.push_back(A("_NET_WM_STATE_MAXIMIZED_HORZ")); }
  if (c->fullscreen) v.push_back(A("_NET_WM_STATE_FULLSCREEN"));
  if (c->minimized) v.push_back(A("_NET_WM_STATE_HIDDEN"));
  if (c->urgent) v.push_back(A("_NET_WM_STATE_DEMANDS_ATTENTION"));
  if (c == focused) v.push_back(A("_NET_WM_STATE_FOCUSED"));
  setProp(c->win, "_NET_WM_STATE", XA_ATOM, v);
  setProp(c->win, "WM_STATE", A("WM_STATE"), {c->minimized ? IconicState : NormalState, 0});
  setProp(c->win, "_NET_WM_DESKTOP", XA_CARDINAL, {c->ws});
  setProp(c->win, "_NET_FRAME_EXTENTS", XA_CARDINAL, {c->bw(), c->bw(), c->top(), c->bw()});
}
void publishWorkArea() {
  Box b = workArea(screenAt(0, 0));
  for (auto& s : app.screens()) if (s.primary) b = workArea(s);
  vector<long> v;
  for (int i = 0; i < Workspaces; i++) for (long n : {b.x, b.y, b.w, b.h}) v.push_back(n);
  setProp(root, "_NET_WORKAREA", XA_CARDINAL, v);
  setProp(root, "_NET_DESKTOP_GEOMETRY", XA_CARDINAL, {DisplayWidth(dpy, app.screen), DisplayHeight(dpy, app.screen)});
}

// ---------------------------------------------------------------- drawing

// Windows of other programs get a title bar like our own: buttons left, title centred
void drawFrame(Client* c) {
  if (!c->deco || c->fullscreen || !c->shown()) return;
  const Theme& t = theme();
  bool on = c == focused;
  cairo_surface_t* s = cairo_xlib_surface_create(dpy, c->frame, c->visual, c->box.w, c->box.h);
  cairo_t* cr = cairo_create(s);
  if (!c->unified) {
    double k = app.scale, W = c->box.w / k, T = titleH / k;
    cairo_save(cr);
    cairo_rectangle(cr, 0, 0, c->box.w, titleH);
    cairo_clip(cr);
    cairo_push_group(cr);
    cairo_scale(cr, k, k);
    Canvas v(cr);
    Color bg = on ? mix(t.bg, t.surface, 0.55) : t.bg;
    v.fill({0, 0, W, T}, bg);
    v.line(0, T - 0.5, W, T - 0.5, t.hair);
    drawWindowLights(v, View::LightX, T / 2, on, c->hot, !c->fixedSize);
    double side = View::LightsW, tw = std::min(W - 2 * side, v.textWidth(c->title, {13, true}) + 4);
    if (tw > 30) v.text(c->title, {(W - tw) / 2, 0, tw, T - 1}, on ? t.ink : t.dim, {13, true, false, false, 0});
    cairo_pop_group_to_source(cr);
    cairo_paint(cr);
    cairo_restore(cr);
  }
  if (c->bw()) {
    Color e = mix(t.line, t.ink, on ? 0.35 : 0.15);
    cairo_set_source_rgb(cr, e.r, e.g, e.b);
    cairo_set_line_width(cr, 1);
    cairo_rectangle(cr, 0.5, 0.5, c->box.w - 1, c->box.h - 1);
    cairo_stroke(cr);
  }
  cairo_destroy(cr);
  cairo_surface_destroy(s);
}

// ---------------------------------------------------------------- geometry and stacking

void notifyGeometry(Client* c) {
  XEvent e{};
  e.xconfigure.type = ConfigureNotify;
  e.xconfigure.event = e.xconfigure.window = c->win;
  e.xconfigure.x = c->box.x + c->bw();
  e.xconfigure.y = c->box.y + c->top();
  e.xconfigure.width = c->cw();
  e.xconfigure.height = c->ch();
  XSendEvent(dpy, c->win, False, StructureNotifyMask, &e);
}
void apply(Client* c) {
  XMoveResizeWindow(dpy, c->frame, c->box.x, c->box.y, std::max(1, c->box.w), std::max(1, c->box.h));
  XMoveResizeWindow(dpy, c->win, c->bw(), c->top(), c->cw(), c->ch());
  bool grips = c->deco && !c->fixedSize && !c->maximized && !c->fullscreen;
  if (grips) XMoveResizeWindow(dpy, c->grip, c->box.x - gripW, c->box.y - gripW, c->box.w + 2 * gripW, c->box.h + 2 * gripW);
  else XMoveResizeWindow(dpy, c->grip, -20, -20, 1, 1);
  notifyGeometry(c);
  drawFrame(c);
}
void constrain(Client* c, int& w, int& h) {  // outer sizes
  int ex = 2 * c->bw(), ey = c->top() + c->bw();
  int cw = std::max(1, w - ex), ch = std::max(1, h - ey);
  auto& s = c->hints;
  if (s.flags & PResizeInc && s.width_inc > 0 && s.height_inc > 0) {
    int bw = s.flags & PBaseSize ? s.base_width : 0, bh = s.flags & PBaseSize ? s.base_height : 0;
    if (cw > bw) cw = bw + (cw - bw) / s.width_inc * s.width_inc;
    if (ch > bh) ch = bh + (ch - bh) / s.height_inc * s.height_inc;
  }
  if (s.flags & PMaxSize) {
    if (s.max_width > 0) cw = std::min(cw, s.max_width);
    if (s.max_height > 0) ch = std::min(ch, s.max_height);
  }
  if (s.flags & PMinSize) { cw = std::max(cw, s.min_width); ch = std::max(ch, s.min_height); }
  w = std::max(cw + ex, c->deco ? minW : 1);
  h = std::max(ch + ey, c->deco ? minH : 1);
}
void restack() {
  vector<XWindow> top;
  if (focused && focused->fullscreen && focused->shown()) { top.push_back(focused->frame); top.push_back(focused->grip); }
  // Dialogs of a fullscreen window must stay reachable
  for (size_t i = stack.size(); i--;)
    if (focused && stack[i]->fullscreen && focused->transient == stack[i]->win && focused->shown())
      top = {focused->frame, focused->grip, stack[i]->frame, stack[i]->grip};
  auto add = [&](XWindow w) { if (std::find(top.begin(), top.end(), w) == top.end()) top.push_back(w); };
  for (auto& f : fixedWins) if (f.dock) add(f.win);
  for (size_t i = stack.size(); i--;) { add(stack[i]->frame); add(stack[i]->grip); }
  for (auto& f : fixedWins) if (!f.dock) add(f.win);
  if (top.size() > 1) XRestackWindows(dpy, top.data(), int(top.size()));
}
void raise(Client* c) {
  auto lift = [](Client* x) { stack.erase(std::find(stack.begin(), stack.end(), x)); stack.push_back(x); };
  Client* owner = c->transient ? byWin(c->transient) : nullptr;
  if (owner && owner != c) lift(owner);
  lift(c);
  auto copy = stack;
  for (auto d : copy) if (d->transient == c->win && d != c) lift(d);
  restack();
}

// ---------------------------------------------------------------- focus

void grabButtons(Client* c, bool isFocused) {
  XUngrabButton(dpy, AnyButton, AnyModifier, c->win);
  if (!isFocused) {
    for (unsigned b : {1u, 2u, 3u}) XGrabButton(dpy, b, AnyModifier, c->win, False, ButtonPressMask, GrabModeSync, GrabModeAsync, None, None);
    return;
  }
  for (unsigned m : {0u, unsigned(LockMask), unsigned(Mod2Mask), unsigned(LockMask | Mod2Mask)})
    for (unsigned b : {1u, 3u}) XGrabButton(dpy, b, Mod4Mask | m, c->win, False, ButtonPressMask, GrabModeSync, GrabModeAsync, None, None);
}
void focus(Client* c) {
  Client* old = focused;
  focused = c;
  if (old && old != c && byWin(old->win) == old) { grabButtons(old, false); publishState(old); drawFrame(old); }
  if (!c) {
    XWindow to = root;
    for (auto& f : fixedWins) if (!f.dock) to = f.win;
    XSetInputFocus(dpy, to, RevertToPointerRoot, CurrentTime);
    setProp(root, "_NET_ACTIVE_WINDOW", XA_WINDOW, {None});
    restack();
    comp.refresh();
    return;
  }
  c->urgent = false;
  grabButtons(c, true);
  if (c->takesInput) XSetInputFocus(dpy, c->win, RevertToPointerRoot, CurrentTime);
  if (c->takeFocus) {
    XEvent e{};
    e.xclient.type = ClientMessage;
    e.xclient.window = c->win;
    e.xclient.message_type = A("WM_PROTOCOLS");
    e.xclient.format = 32;
    e.xclient.data.l[0] = A("WM_TAKE_FOCUS");
    e.xclient.data.l[1] = CurrentTime;
    XSendEvent(dpy, c->win, False, NoEventMask, &e);
  }
  setProp(root, "_NET_ACTIVE_WINDOW", XA_WINDOW, {long(c->win)});
  publishState(c);
  drawFrame(c);
  comp.refresh();
}
void focusTop() {
  for (size_t i = stack.size(); i--;) if (stack[i]->shown()) { focus(stack[i]); restack(); return; }
  focus(nullptr);
}
perch::Rect dockSpot(Client* c) {  // where the dock shows it, or the middle of the lower edge
  auto g = getProp(c->win, "_NET_WM_ICON_GEOMETRY");
  if (g.size() >= 4 && g[2] > 0) return {double(g[0]), double(g[1]), double(g[2]), double(g[3])};
  App::Screen s = screenOf(c);
  return {s.x + s.w / 2.0 - 24, s.y + s.h - 60.0, 48, 48};
}
void syncMapped(Client* c, Leave how = Leave::Cut, int dir = 0) {
  if (c->shown() && how == Leave::Cut) comp.quiet(c->frame);
  if (c->shown() && how == Leave::Minimize) comp.arriving(c->frame, Arrive::Dock, 0, dockSpot(c));
  if (c->shown() && how == Leave::Slide) comp.arriving(c->frame, Arrive::Slide, dir);
  if (!c->shown()) comp.leaving(c->frame, how, dir, dockSpot(c));
  if (c->shown()) { XMapWindow(dpy, c->grip); XMapWindow(dpy, c->frame); }
  else { XUnmapWindow(dpy, c->frame); XUnmapWindow(dpy, c->grip); }
}
void switchTo(int ws) {
  ws = std::clamp(ws, 0, Workspaces - 1);
  if (ws == workspace) return;
  int dir = ws > workspace ? 1 : -1, old = workspace;
  workspace = ws;
  desktopShown = false;
  for (auto c : stack) if (c->shown() && c->ws == ws) syncMapped(c, Leave::Slide, dir);
  for (auto c : stack) if (!c->shown()) syncMapped(c, c->ws == old && !c->minimized ? Leave::Slide : Leave::Cut, dir);
  comp.nudge(dir);
  setProp(root, "_NET_CURRENT_DESKTOP", XA_CARDINAL, {ws});
  focusTop();
}
void activate(Client* c) {
  desktopShown = false;
  if (c->ws != workspace) switchTo(c->ws);
  if (c->minimized) { c->minimized = false; syncMapped(c, Leave::Minimize); }
  raise(c);
  focus(c);
  restack();
}
void minimize(Client* c) {
  c->minimized = true;
  syncMapped(c, Leave::Minimize);
  publishState(c);
  if (focused == c) focusTop();
}
void showDesktop() {
  static vector<XWindow> hidden;
  if (!desktopShown) {
    hidden.clear();
    for (auto c : stack) if (c->shown()) { hidden.push_back(c->win); c->minimized = true; syncMapped(c, Leave::Fade); publishState(c); }
    focus(nullptr);
    desktopShown = true;
  } else {
    for (auto w : hidden) if (Client* c = byWin(w)) if (c->minimized) { c->minimized = false; syncMapped(c, Leave::Fade); publishState(c); }
    desktopShown = false;
    focusTop();
  }
}
void sendToWorkspace(Client* c, int ws) {
  if (ws < 0 || ws >= Workspaces || ws == c->ws) return;
  c->ws = ws;
  syncMapped(c);
  publishState(c);
  if (focused == c) focusTop();
}
void closeClient(Client* c) {
  if (!c->canDelete) { XKillClient(dpy, c->win); return; }
  XEvent e{};
  e.xclient.type = ClientMessage;
  e.xclient.window = c->win;
  e.xclient.message_type = A("WM_PROTOCOLS");
  e.xclient.format = 32;
  e.xclient.data.l[0] = A("WM_DELETE_WINDOW");
  e.xclient.data.l[1] = CurrentTime;
  XSendEvent(dpy, c->win, False, NoEventMask, &e);
}

// ---------------------------------------------------------------- maximize, snap, fullscreen

Box snapBox(Box a, int s) {
  if (comp.on() && s != None_) {  // a little air around glass
    int g = app.px(6);
    Box b = a;
    int lw = (a.w - 3 * g) / 2, th = (a.h - 3 * g) / 2;
    bool right = s == Right || s == TopRight || s == BottomRight, low = s == BottomLeft || s == BottomRight, full = s == Left || s == Right;
    b.x = right ? a.x + 2 * g + lw : a.x + g;
    b.y = low ? a.y + 2 * g + th : a.y + g;
    b.w = right ? a.w - 3 * g - lw : lw;
    b.h = full ? a.h - 2 * g : low ? a.h - 3 * g - th : th;
    return b;
  }
  int lw = a.w / 2, th = a.h / 2;
  switch (s) {
    case Left: return {a.x, a.y, lw, a.h};
    case Right: return {a.x + lw, a.y, a.w - lw, a.h};
    case TopLeft: return {a.x, a.y, lw, th};
    case TopRight: return {a.x + lw, a.y, a.w - lw, th};
    case BottomLeft: return {a.x, a.y + th, lw, a.h - th};
    case BottomRight: return {a.x + lw, a.y + th, a.w - lw, a.h - th};
  }
  return a;
}
Box maxBox(Box a) {  // maximized windows keep their round corners, with the same air around them as snapped ones
  int g = comp.on() ? app.px(6) : 0;
  return {a.x + g, a.y + g, a.w - 2 * g, a.h - 2 * g};
}
void layoutTiled(Client* c, const App::Screen& s) {
  if (c->fullscreen) c->box = {s.x, s.y, s.w, s.h};
  else c->box = c->maximized ? maxBox(workArea(s)) : snapBox(workArea(s), c->snap);
  apply(c);
}
void setMode(Client* c, bool maxi, bool full, Snap snap, const App::Screen* on = nullptr) {
  if (c->fixedSize && !full) { maxi = false; snap = None_; }
  App::Screen s = on ? *on : screenOf(c);
  bool was = c->tiled();
  if (!was) c->saved = c->box;
  c->maximized = maxi; c->fullscreen = full; c->snap = snap;
  if (!drag.c && c->shown()) comp.morph(c->frame);
  if (c->tiled()) layoutTiled(c, s);
  else if (was) { c->box = c->saved; apply(c); }
  publishState(c);
  restack();
  drawFrame(c);
}
void toggleMax(Client* c) { setMode(c, !c->maximized, false, None_); }

// To the next monitor, at the same place and as large as it fits there
void toDisplay(Client* c, int dir) {
  auto all = app.screens();
  if (all.size() < 2) return;
  std::stable_sort(all.begin(), all.end(), [](auto& a, auto& b) { return a.x + a.w / 2 != b.x + b.w / 2 ? a.x + a.w / 2 < b.x + b.w / 2 : a.y < b.y; });
  App::Screen s = screenOf(c);
  size_t at = 0;
  for (size_t i = 0; i < all.size(); i++) if (all[i].x == s.x && all[i].y == s.y) at = i;
  App::Screen to = all[(at + all.size() + size_t(dir + int(all.size()))) % all.size()];
  Box a = workArea(s), b = workArea(to);
  auto move = [&](Box& k) {
    double fx = a.w > k.w ? std::clamp(double(k.x - a.x) / (a.w - k.w), 0.0, 1.0) : 0.5, fy = a.h > k.h ? std::clamp(double(k.y - a.y) / (a.h - k.h), 0.0, 1.0) : 0.5;
    if (!c->fixedSize) { k.w = std::min(k.w, b.w); k.h = std::min(k.h, b.h); }
    k.x = b.x + int(fx * std::max(0, b.w - k.w)); k.y = b.y + int(fy * std::max(0, b.h - k.h));
  };
  if (c->shown()) comp.morph(c->frame);
  if (c->tiled()) { move(c->saved); layoutTiled(c, to); } else { move(c->box); apply(c); notifyGeometry(c); }
  drawFrame(c);
}

void clampToScreen(Client* c) {
  Box a = workArea(screenOf(c));
  if (!c->fixedSize) { c->box.w = std::min(c->box.w, a.w); c->box.h = std::min(c->box.h, a.h); }
  c->box.x = std::clamp(c->box.x, a.x, std::max(a.x, a.x + a.w - c->box.w));
  c->box.y = std::clamp(c->box.y, a.y, std::max(a.y, a.y + a.h - c->box.h));
}
void relayoutAll() {
  publishWorkArea();
  for (auto c : stack) {
    if (c->tiled()) layoutTiled(c, screenOf(c));
    else { Box b = c->box; clampToScreen(c); if (memcmp(&b, &c->box, sizeof b)) apply(c); }
  }
}

// ---------------------------------------------------------------- managing windows

void readHints(Client* c) {
  long sup;
  c->hints = {};
  XGetWMNormalHints(dpy, c->win, &c->hints, &sup);
  auto& s = c->hints;
  c->fixedSize = (s.flags & PMinSize) && (s.flags & PMaxSize) && s.min_width > 0 && s.min_width == s.max_width && s.min_height == s.max_height;
  c->takesInput = true;
  if (XWMHints* h = XGetWMHints(dpy, c->win)) {
    if (h->flags & InputHint) c->takesInput = h->input;
    if (h->flags & XUrgencyHint && c != focused) c->urgent = true;
    XFree(h);
  }
}
void readTitle(Client* c) {
  c->title = getText(c->win, "_NET_WM_NAME");
  if (c->title.empty()) c->title = getText(c->win, "WM_NAME");
  if (c->title.empty()) c->title = "Untitled";
}
void readProtocols(Client* c) {
  Atom* p; int n;
  c->canDelete = c->takeFocus = false;
  c->unified = !getProp(c->win, "_PERCH_UNIFIED").empty();
  if (XGetWMProtocols(dpy, c->win, &p, &n)) {
    for (int i = 0; i < n; i++) { c->canDelete |= p[i] == A("WM_DELETE_WINDOW"); c->takeFocus |= p[i] == A("WM_TAKE_FOCUS"); }
    XFree(p);
  }
}
bool wantsDecoration(XWindow w) {
  auto m = getProp(w, "_MOTIF_WM_HINTS");
  return !(m.size() >= 3 && (m[0] & 2) && m[2] == 0);
}
bool isFixed(XWindow w) { for (auto& f : fixedWins) if (f.win == w) return true; return false; }

void readStrut(Fixed& f) {
  auto v = getProp(f.win, "_NET_WM_STRUT_PARTIAL");
  if (v.size() < 4) v = getProp(f.win, "_NET_WM_STRUT");
  for (int i = 0; i < 4; i++) f.strut[i] = i < int(v.size()) ? v[i] : 0;
}

void manage(XWindow w, bool existing) {
  if (byWin(w) || isFixed(w)) return;
  XWindowAttributes a;
  if (!XGetWindowAttributes(dpy, w, &a) || a.override_redirect) return;
  if (existing && a.map_state != IsViewable && getProp(w, "WM_STATE").empty()) return;
  if (a.c_class == InputOnly) return;
  auto type = getProp(w, "_NET_WM_WINDOW_TYPE");
  if (contains(type, "_NET_WM_WINDOW_TYPE_DOCK") || contains(type, "_NET_WM_WINDOW_TYPE_DESKTOP")) {
    Fixed f{w, contains(type, "_NET_WM_WINDOW_TYPE_DOCK"), {}};
    readStrut(f);
    fixedWins.push_back(f);
    XSelectInput(dpy, w, PropertyChangeMask | StructureNotifyMask);
    XMapWindow(dpy, w);
    restack();
    relayoutAll();
    if (!f.dock && !focused) focus(nullptr);
    return;
  }
  auto* c = new Client;
  c->win = w;
  c->ws = workspace;
  if (existing) { auto d = getProp(w, "_NET_WM_DESKTOP"); if (!d.empty() && d[0] >= 0 && d[0] < Workspaces) c->ws = int(d[0]); }
  XGetTransientForHint(dpy, w, &c->transient);
  c->dialog = c->transient || contains(type, "_NET_WM_WINDOW_TYPE_DIALOG");
  c->visual = a.visual;
  c->depth = a.depth;
  c->unified = !getProp(w, "_PERCH_UNIFIED").empty();
  c->deco = wantsDecoration(w) && !contains(type, "_NET_WM_WINDOW_TYPE_SPLASH");
  readHints(c);
  readTitle(c);
  readProtocols(c);
  c->box.w = a.width + 2 * c->bw();
  c->box.h = a.height + c->top() + c->bw();
  Client* owner = c->transient ? byWin(c->transient) : nullptr;
  if (owner) c->ws = owner->ws;
  ::Window r1, r2; int rx = 0, ry = 0, i1, i2; unsigned mk;
  XQueryPointer(dpy, root, &r1, &r2, &rx, &ry, &i1, &i2, &mk);
  if (existing || (c->hints.flags & USPosition)) {
    c->box.x = a.x - (existing ? c->bw() : 0);
    c->box.y = a.y - (existing ? c->top() : 0);
  } else if (owner) {
    c->box.x = owner->box.x + (owner->box.w - c->box.w) / 2;
    c->box.y = owner->box.y + (owner->box.h - c->box.h) / 3;
  } else {
    Box wa = workArea(screenAt(rx, ry));
    static int step = 0;
    bool others = false;
    for (auto o : stack) others |= o->shown();
    step = others ? (step + 1) % 7 : 0;
    int d = app.px(30) * step;
    c->box.x = wa.x + std::max(0, (wa.w - c->box.w) / 2 - app.px(60)) + d;
    c->box.y = wa.y + std::max(0, (wa.h - c->box.h) / 3 - app.px(20)) + d;
    if (setupPending()) { c->box.x = wa.x + (wa.w - c->box.w) / 2; c->box.y = wa.y + (wa.h - c->box.h) / 2; }  // it is alone on the screen
  }
  clampToScreen(c);
  c->saved = c->box;

  XSetWindowAttributes at{};
  at.override_redirect = True;
  at.event_mask = SubstructureRedirectMask | SubstructureNotifyMask | ExposureMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | LeaveWindowMask;
  at.bit_gravity = NorthWestGravity;
  at.background_pixmap = None;  // so that a closing window keeps its last picture while it fades
  at.border_pixel = 0;
  at.colormap = a.colormap;
  c->frame = XCreateWindow(dpy, root, c->box.x, c->box.y, c->box.w, c->box.h, 0, c->depth, InputOutput, c->visual,
                           CWOverrideRedirect | CWEventMask | CWBitGravity | CWBackPixmap | CWBorderPixel | CWColormap, &at);
  XSetWindowAttributes gt{};
  gt.override_redirect = True;
  gt.event_mask = ButtonPressMask | PointerMotionMask;
  c->grip = XCreateWindow(dpy, root, -20, -20, 1, 1, 0, 0, InputOnly, CopyFromParent, CWOverrideRedirect | CWEventMask, &gt);
  XAddToSaveSet(dpy, w);
  XSetWindowBorderWidth(dpy, w, 0);
  XSelectInput(dpy, w, PropertyChangeMask);
  XReparentWindow(dpy, w, c->frame, c->bw(), c->top());
  XMapWindow(dpy, w);
  stack.push_back(c);
  ordered.push_back(c);
  auto st = getProp(w, "_NET_WM_STATE");
  apply(c);
  if (contains(st, "_NET_WM_STATE_FULLSCREEN")) setMode(c, false, true, None_);
  else if (contains(st, "_NET_WM_STATE_MAXIMIZED_VERT") && contains(st, "_NET_WM_STATE_MAXIMIZED_HORZ")) setMode(c, true, false, None_);
  if (existing && contains(st, "_NET_WM_STATE_HIDDEN")) c->minimized = true;
  publishState(c);
  publishLists();
  syncMapped(c, Leave::Fade);
  if (c->shown()) { raise(c); focus(c); restack(); } else grabButtons(c, false);
}

void hidePreview() { if (comp.on()) comp.preview(false); else XUnmapWindow(dpy, preview); }
void unmanage(Client* c, bool gone) {
  if (c->shown()) comp.leaving(c->frame, Leave::Fade);
  if (drag.c == c) { drag.c = nullptr; XUngrabPointer(dpy, CurrentTime); hidePreview(); }
  if (lastTitleClient == c) lastTitleClient = nullptr;
  if (!gone) {
    XUngrabButton(dpy, AnyButton, AnyModifier, c->win);
    XSelectInput(dpy, c->win, NoEventMask);
    XReparentWindow(dpy, c->win, root, c->box.x + c->bw(), c->box.y + c->top());
    XRemoveFromSaveSet(dpy, c->win);
    XDeleteProperty(dpy, c->win, A("_NET_WM_STATE"));
    XDeleteProperty(dpy, c->win, A("_NET_WM_DESKTOP"));
    setProp(c->win, "WM_STATE", A("WM_STATE"), {WithdrawnState, 0});
  }
  XDestroyWindow(dpy, c->frame);
  XDestroyWindow(dpy, c->grip);
  stack.erase(std::find(stack.begin(), stack.end(), c));
  ordered.erase(std::find(ordered.begin(), ordered.end(), c));
  bool had = focused == c;
  if (had) focused = nullptr;
  delete c;
  publishLists();
  if (had) focusTop();
}

// ---------------------------------------------------------------- dragging

void beginDrag(Client* c, bool resize, int edges, int x, int y) {
  if (c->fullscreen || (resize && (c->fixedSize || c->maximized))) return;
  int cur = resize ? edges : 0;
  if (XGrabPointer(dpy, root, False, ButtonReleaseMask | PointerMotionMask, GrabModeAsync, GrabModeAsync, None, cursors[cur], CurrentTime) != GrabSuccess) return;
  drag = {c, resize, false, x, y, edges, c->box, -1};
  ::Window a, b; int i1, i2, i3, i4; unsigned m;  // the button may be up already: then nothing would end the drag
  XQueryPointer(dpy, root, &a, &b, &i1, &i2, &i3, &i4, &m);
  if (!(m & (Button1Mask | Button2Mask | Button3Mask))) { drag.c = nullptr; XUngrabPointer(dpy, CurrentTime); }
}
void showPreview(const Box& b) {
  if (comp.on()) return comp.preview(true, b.x, b.y, b.w, b.h);
  XMoveResizeWindow(dpy, preview, b.x, b.y, b.w, b.h);
  int t = app.px(4);
  XRectangle r[4] = {{0, 0, (unsigned short)b.w, (unsigned short)t}, {0, short(b.h - t), (unsigned short)b.w, (unsigned short)t},
                     {0, 0, (unsigned short)t, (unsigned short)b.h}, {short(b.w - t), 0, (unsigned short)t, (unsigned short)b.h}};
  XShapeCombineRectangles(dpy, preview, ShapeBounding, 0, 0, r, 4, ShapeSet, Unsorted);
  Color a = theme().accent;
  XSetWindowBackground(dpy, preview, (unsigned long)(int(a.r * 255) << 16 | int(a.g * 255) << 8 | int(a.b * 255)));
  XClearWindow(dpy, preview);
  XMapRaised(dpy, preview);
}
void dragTo(int x, int y) {
  Client* c = drag.c;
  int dx = x - drag.startX, dy = y - drag.startY;
  if (!drag.moved && std::abs(dx) < app.px(4) && std::abs(dy) < app.px(4)) return;
  if (drag.resize) {
    if (!drag.moved && c->snap != None_) { c->snap = None_; publishState(c); }
    drag.moved = true;
    int w = drag.from.w + (drag.edges & 2 ? dx : drag.edges & 1 ? -dx : 0);
    int h = drag.from.h + (drag.edges & 8 ? dy : drag.edges & 4 ? -dy : 0);
    constrain(c, w, h);
    if (drag.edges & 1) c->box.x = drag.from.x + drag.from.w - w;
    if (drag.edges & 4) c->box.y = drag.from.y + drag.from.h - h;
    c->box.w = w; c->box.h = h;
    apply(c);
    return;
  }
  if (!drag.moved && c->tiled()) {  // pull a tiled window loose under the pointer
    double k = double(drag.startX - c->box.x) / c->box.w;
    int offY = drag.startY - c->box.y;
    c->saved.x = int(drag.startX - k * c->saved.w);
    c->saved.y = drag.startY - std::min(offY, c->saved.h / 2);
    setMode(c, false, false, None_);
    drag.from = c->box;
  }
  drag.moved = true;
  c->box.x = drag.from.x + dx;
  auto s = screenAt(x, y);
  Box a = workArea(s);
  c->box.y = std::max(a.y, drag.from.y + dy);  // the title bar can never leave the top
  c->box.y = std::min(c->box.y, a.y + a.h - app.px(34));
  XMoveWindow(dpy, c->frame, c->box.x, c->box.y);
  XMoveWindow(dpy, c->grip, c->box.x - gripW, c->box.y - gripW);
  int target = -1, e = app.px(6);
  if (!c->fixedSize) {
    bool l = x <= s.x + e, r = x >= s.x + s.w - 1 - e;
    if (l || r) target = y < s.y + s.h / 5 ? (l ? TopLeft : TopRight) : y > s.y + s.h * 4 / 5 ? (l ? BottomLeft : BottomRight) : (l ? Left : Right);
    else if (y <= s.y + e) target = 100;
  }
  if (target != drag.target) {
    drag.target = target;
    if (target < 0) hidePreview(); else showPreview(target == 100 ? maxBox(a) : snapBox(a, target));
  }
}
void endDrag(int x, int y) {
  Client* c = drag.c;
  int t = drag.target;
  bool moved = drag.moved, resize = drag.resize;
  drag.c = nullptr;
  XUngrabPointer(dpy, CurrentTime);
  hidePreview();
  if (!moved) return;
  if (t >= 0 && !resize) {
    auto s = screenAt(x, y);
    Box back = drag.from;
    c->box = back;
    setMode(c, t == 100, false, t == 100 ? None_ : Snap(t), &s);
  } else notifyGeometry(c);
}

// ---------------------------------------------------------------- switcher and on-screen display

class Osd : public perch::View {
 public:
  vector<Client*> list;
  size_t index = 0;
  string icon;
  double level = 0;
  bool switching = false;
  int hideTimer = 0;
  Osd() : View("osd", 10, 10, Popup) {}
  void place(double lw, double lh, double fy) {
    int x, y, i1, i2; ::Window a, b; unsigned m;
    XQueryPointer(dpy, root, &a, &b, &x, &y, &i1, &i2, &m);
    auto s = screenAt(x, y);
    int W = app.px(lw), H = app.px(lh);
    moveResize(s.x + (s.w - W) / 2, s.y + int((s.h - H) * fy), W, H);
    show();
  }
  void startSwitch() {
    list.clear();
    for (size_t i = stack.size(); i--;) if (stack[i]->ws == workspace) list.push_back(stack[i]);
    if (list.empty()) return;
    // Visible windows first, minimized ones last
    std::stable_partition(list.begin(), list.end(), [](Client* c) { return !c->minimized; });
    index = 0;
    switching = true;
    if (hideTimer) { app.cancel(hideTimer); hideTimer = 0; }
    place(std::min<double>(double(list.size()), 8) * 88 + 24, 132, 0.42);
  }
  void step(int d) { index = (index + list.size() + d) % list.size(); redraw(); }
  void finish(bool commit) {
    switching = false;
    hide();
    XUngrabKeyboard(dpy, CurrentTime);
    if (commit && index < list.size() && byWin(list[index]->win)) activate(list[index]);
  }
  void forget(Client* c) {
    if (!switching) return;
    list.erase(std::remove(list.begin(), list.end(), c), list.end());
    if (list.empty()) finish(false); else index = std::min(index, list.size() - 1);
    redraw();
  }
  void level_(const string& i, double v) {
    if (switching) return;
    icon = i; level = v;
    if (hideTimer) app.cancel(hideTimer);
    place(264, 56, 0.86);
    hideTimer = app.timer(1300, [this] { hideTimer = 0; if (!switching) hide(); });
  }
  void paint(Canvas& c) override {
    const Theme& t = theme();
    c.glass({0, 0, w, h}, switching ? 26 : 28, Glass::Panel, true);
    if (!switching) {
      c.icon(icon, {20, 17, 22, 22}, t.glassInk);
      Rect bar{56, h / 2 - 3, w - 80, 6};
      c.fill(bar, t.glassLift, 3);
      if (level > 0) c.fill({bar.x, bar.y, std::max(6.0, bar.w * std::clamp(level, 0.0, 1.0)), 6}, t.glassInk, 3);
      return;
    }
    size_t show = std::min<size_t>(list.size(), 8), first = index >= show ? index - show + 1 : 0;
    for (size_t i = first; i < list.size() && i < first + show; i++) {
      Rect r{12 + 88.0 * double(i - first), 12, 88, 88};
      if (i == index) c.fill(r, t.glassLift, 18);
      string cls;
      XClassHint ch;
      if (XGetClassHint(dpy, list[i]->win, &ch)) { cls = ch.res_name; XFree(ch.res_name); XFree(ch.res_class); }
      cairo_push_group(c.cr);
      drawAppIcon(c, lower(cls), list[i]->title, r.inset(12));
      cairo_pop_group_to_source(c.cr);
      cairo_paint_with_alpha(c.cr, list[i]->minimized ? 0.5 : 1);
    }
    if (index < list.size()) c.text(list[index]->title, {16, 102, w - 32, 22}, t.glassInk, {13, true, false, false, 0});
  }
};
Osd* osd;

// ---------------------------------------------------------------- keys

void tellPanel(const char* what) {
  XEvent e{};
  e.xclient.type = ClientMessage;
  e.xclient.window = root;
  e.xclient.message_type = A("_PERCH_PANEL");
  e.xclient.format = 32;
  e.xclient.data.l[0] = A(what);
  XSendEvent(dpy, root, False, StructureNotifyMask, &e);
}
void screenshot() {
  string dir = home() + "/Pictures";
  mkdir(dir.c_str(), 0755);
  time_t t = time(nullptr);
  char b[64];
  strftime(b, sizeof b, "/Screenshot %Y-%m-%d %H.%M.%S.png", localtime(&t));
  int W = DisplayWidth(dpy, app.screen), H = DisplayHeight(dpy, app.screen);
  Pixmap pm = XCreatePixmap(dpy, root, W, H, DefaultDepth(dpy, app.screen));
  XGCValues gv{};
  gv.subwindow_mode = IncludeInferiors;
  GC gc = XCreateGC(dpy, root, GCSubwindowMode, &gv);
  XCopyArea(dpy, root, pm, gc, 0, 0, W, H, 0, 0);
  cairo_surface_t* s = cairo_xlib_surface_create(dpy, pm, app.visual, W, H);
  bool ok = cairo_surface_write_to_png(s, (dir + b).c_str()) == CAIRO_STATUS_SUCCESS;
  cairo_surface_destroy(s);
  XFreePixmap(dpy, pm);
  XFreeGC(dpy, gc);
  if (ok) { chime("camera"); notify("Screenshot saved", "It is in Pictures.", "picture", dir + b); } else chime("error");
}
void volumeKey(vector<string> argv) {
  app.exec(argv, [](string, int) {
    readSound([](Sound s) { if (s.ok) osd->level_(s.muted ? "mute" : "volume", s.muted ? 0 : s.volume); rememberSound(s); tellPanel("SOUND"); if (s.ok && !s.muted) chime("volume"); });
  });
}
void brightnessKey(const char* step) {
  app.exec({"brightnessctl", "-m", "-c", "backlight", "set", step}, [](string out, int st) {
    auto f = split(out, ',');
    if (!st && f.size() > 3) osd->level_("display", atof(f[3].c_str()) / 100);
  });
}

const unsigned lockCombos[] = {0, LockMask, Mod2Mask, LockMask | Mod2Mask};
void grabKeys() {
  XUngrabKey(dpy, AnyKey, AnyModifier, root);
  auto grab = [](KeySym s, unsigned mod) {
    if (KeyCode k = XKeysymToKeycode(dpy, s)) for (unsigned l : lockCombos) XGrabKey(dpy, k, mod | l, root, False, GrabModeAsync, GrabModeAsync);
  };
  // Holding Super hands us the whole keyboard, so its combinations need no grabs of their own.
  for (KeySym s : {XK_Super_L, XK_Super_R}) if (KeyCode k = XKeysymToKeycode(dpy, s)) XGrabKey(dpy, k, AnyModifier, root, False, GrabModeAsync, GrabModeAsync);
  grab(XK_Tab, Mod1Mask);
  grab(XK_Tab, Mod1Mask | ShiftMask);
  grab(XK_F4, Mod1Mask);
  grab(XK_t, ControlMask | Mod1Mask);
  grab(XK_Print, 0);
  for (KeySym s : {XF86XK_AudioRaiseVolume, XF86XK_AudioLowerVolume, XF86XK_AudioMute, XF86XK_MonBrightnessUp, XF86XK_MonBrightnessDown}) grab(s, 0);
}

void onKey(XKeyEvent& e, bool down) {
  KeySym s = XkbKeycodeToKeysym(dpy, e.keycode, 0, 0);
  if (s == XK_Super_L || s == XK_Super_R) {
    if (down) { superDown = true; superUsed = false; }
    else if (superDown) { superDown = false; if (!superUsed) tellPanel("MENU"); }
    return;
  }
  if (osd->switching) {
    if (!down && (s == XK_Alt_L || s == XK_Alt_R || s == XK_Meta_L)) osd->finish(true);
    else if (down && (s == XK_Tab || s == XK_ISO_Left_Tab)) osd->step(e.state & ShiftMask ? -1 : 1);
    else if (down && (s == XK_Down || s == XK_Right)) osd->step(1);
    else if (down && (s == XK_Up || s == XK_Left)) osd->step(-1);
    else if (down && s == XK_Escape) osd->finish(false);
    return;
  }
  if (!down) return;
  if (superDown || e.state & Mod4Mask) {
    superUsed = true;
    if (s >= XK_1 && s < XK_1 + Workspaces) {
      int n = int(s - XK_1);
      if (!(e.state & ShiftMask)) switchTo(n); else if (focused) sendToWorkspace(focused, n); else chime("error");
      return;
    }
    Client* c = focused;
    if (!c && (s == XK_Left || s == XK_Right || s == XK_Up || s == XK_Down || s == XK_q)) return chime("error");  // no window to do it to
    switch (s) {
      case XK_Left: case XK_Right: if (c && e.state & ShiftMask) toDisplay(c, s == XK_Left ? -1 : 1); else if (c) { Snap want = s == XK_Left ? Left : Right; setMode(c, false, false, c->snap == want ? None_ : want); } break;
      case XK_Up: if (c && !c->maximized) toggleMax(c); break;
      case XK_Down: if (c) { if (c->tiled()) setMode(c, false, false, None_); else minimize(c); } break;
      case XK_d: showDesktop(); break;
      case XK_e: launch({"perch-files"}); break;
      case XK_t: case XK_Return: launch({"perch-term"}); break;
      case XK_q: if (c) closeClient(c); break;
      case XK_i: launch({"perch-settings"}); break;
      case XK_l: superDown = false; launch({"perch-session", "--lock"}); break;
      case XK_space: tellPanel("MENU"); break;
      case XK_n: tellPanel("NEWS"); break;
      default: if (!IsModifierKey(s) && !(s >= XF86XK_MonBrightnessUp && s <= 0x1008FFFF)) chime("error");  // a shortcut that does nothing
    }
    return;
  }
  if (s == XK_Tab) {
    if (XGrabKeyboard(dpy, root, False, GrabModeAsync, GrabModeAsync, CurrentTime) != GrabSuccess) return;
    osd->startSwitch();
    if (!osd->switching) { XUngrabKeyboard(dpy, CurrentTime); return; }
    osd->step(e.state & ShiftMask ? -1 : focused ? 1 : 0);
    // Alt may already be up again if the user was quick
    ::Window a, b; int i1, i2, i3, i4; unsigned m;
    XQueryPointer(dpy, root, &a, &b, &i1, &i2, &i3, &i4, &m);
    if (!(m & Mod1Mask)) osd->finish(true);
  } else if (s == XK_F4) { if (focused) closeClient(focused); }
  else if (s == XK_t) launch({"perch-term"});
  else if (s == XK_Print) screenshot();
  else if (s == XF86XK_AudioRaiseVolume) volumeKey({"wpctl", "set-volume", "-l", "1.0", "@DEFAULT_AUDIO_SINK@", "5%+"});
  else if (s == XF86XK_AudioLowerVolume) volumeKey({"wpctl", "set-volume", "@DEFAULT_AUDIO_SINK@", "5%-"});
  else if (s == XF86XK_AudioMute) volumeKey({"wpctl", "set-mute", "@DEFAULT_AUDIO_SINK@", "toggle"});
  else if (s == XF86XK_MonBrightnessUp) brightnessKey("+10%");
  else if (s == XF86XK_MonBrightnessDown) brightnessKey("10%-");
}

// ---------------------------------------------------------------- events

int buttonAt(Client* c, int x, int y) {  // 0 close, 1 minimize, 2 zoom
  double at = (x / app.scale - View::LightX + (View::LightStep - View::LightD) / 2) / View::LightStep;
  if (c->unified || y >= titleH || y < 0 || at < 0 || at >= 3) return -1;
  int i = int(at);
  return i == 2 && c->fixedSize ? -1 : i;
}
int edgeAt(Client* c, int x, int y) {  // relative to the grip window
  int W = c->box.w + 2 * gripW, H = c->box.h + 2 * gripW, k = app.px(18), e = 0;
  if (x < k && (y < gripW || y >= H - gripW || x < gripW)) e |= 1;
  if (x >= W - k && (y < gripW || y >= H - gripW || x >= W - gripW)) e |= 2;
  if (y < k && (x < gripW || x >= W - gripW || y < gripW)) e |= 4;
  if (y >= H - k && (x < gripW || x >= W - gripW || y >= H - gripW)) e |= 8;
  return e;
}
void windowMenu(Client* c, int x, int y) {
  XWindow id = c->win;
  auto on = [id](std::function<void(Client*)> f) { return [id, f] { if (Client* k = byWin(id)) f(k); }; };
  vector<MenuItem> m{{"Minimize", on(minimize)}, {c->maximized ? "Restore" : "Maximize", on(toggleMax), !c->fixedSize}, {"", nullptr}};
  for (int i = 0; i < Workspaces; i++)
    m.push_back({"Move to workspace " + std::to_string(i + 1), on([i](Client* k) { sendToWorkspace(k, i); }), i != c->ws});
  m.push_back({"", nullptr});
  m.push_back({"Close", on(closeClient)});
  app.menu(x, y, m);
}

void onClientMessage(XClientMessageEvent& e) {
  Atom t = e.message_type;
  const long* l = e.data.l;
  if (t == A("_NET_CURRENT_DESKTOP")) return switchTo(int(l[0]));
  if (t == A("_NET_SHOWING_DESKTOP")) return showDesktop();
  Client* c = byWin(e.window);
  if (!c) return;
  if (t == A("_NET_ACTIVE_WINDOW")) activate(c);
  else if (t == A("_NET_CLOSE_WINDOW")) closeClient(c);
  else if (t == A("WM_CHANGE_STATE") && l[0] == IconicState) minimize(c);
  else if (t == A("_NET_WM_DESKTOP")) sendToWorkspace(c, int(l[0]));
  else if (t == A("_NET_WM_STATE")) {
    auto want = [&](bool now) { return l[0] == 2 ? !now : l[0] == 1; };
    for (int i = 1; i <= 2; i++) {
      Atom s = Atom(l[i]);
      if (!s) continue;
      if (s == A("_NET_WM_STATE_FULLSCREEN")) {
        bool f = want(c->fullscreen);
        if (f != c->fullscreen) setMode(c, c->maximized, f, c->snap);
      } else if (s == A("_NET_WM_STATE_MAXIMIZED_VERT")) {
        bool m = want(c->maximized);
        if (m != c->maximized) setMode(c, m, c->fullscreen, None_);
      } else if (s == A("_NET_WM_STATE_DEMANDS_ATTENTION")) {
        c->urgent = c != focused && want(c->urgent);
        publishState(c);
      } else if (s == A("_NET_WM_STATE_HIDDEN") && l[0] == 1) minimize(c);
    }
  } else if (t == A("_PERCH_NEXT_DISPLAY")) toDisplay(c, int(l[0]) < 0 ? -1 : 1);
  else if (t == A("_PERCH_WINDOW_MENU")) windowMenu(c, int(l[0]), int(l[1]));
  else if (t == A("_NET_WM_MOVERESIZE")) {
    static const int edges[] = {5, 4, 6, 2, 10, 8, 9, 1};
    XUngrabPointer(dpy, CurrentTime);
    if (l[2] >= 0 && l[2] < 8) beginDrag(c, true, edges[l[2]], int(l[0]), int(l[1]));
    else if (l[2] == 8) beginDrag(c, false, 0, int(l[0]), int(l[1]));
  }
}

int armed = -1;  // title bar button being pressed
bool onEvent(XEvent& e) {
  if (comp.event(e)) return true;
  if (e.type == PropertyNotify && e.xproperty.window == root && e.xproperty.atom == A("_PERCH_ENDING")) { comp.end(e.xproperty.state == PropertyNewValue); return true; }
  static int rrBase = [] { int b = 0, r; XRRQueryExtension(dpy, &b, &r); return b; }();
  if (e.type == rrBase + RRScreenChangeNotify) { XRRUpdateConfiguration(&e); app.timer(150, relayoutAll); return true; }
  switch (e.type) {
    case MapRequest: {
      Client* c = byWin(e.xmaprequest.window);
      if (!c) manage(e.xmaprequest.window, false);
      else { XMapWindow(dpy, c->win); if (c->minimized) activate(c); }
      return true;
    }
    case ConfigureRequest: {
      auto& r = e.xconfigurerequest;
      Client* c = byWin(r.window);
      if (!c) {
        XWindowChanges w{r.x, r.y, r.width, r.height, r.border_width, r.above, r.detail};
        XConfigureWindow(dpy, r.window, r.value_mask & ~(isFixed(r.window) ? CWSibling | CWStackMode : 0), &w);
        return true;
      }
      if (c->tiled() || drag.c == c) { notifyGeometry(c); return true; }
      if (r.value_mask & CWX) c->box.x = r.x;
      if (r.value_mask & CWY) c->box.y = r.y;
      if (r.value_mask & CWWidth) c->box.w = r.width + 2 * c->bw();
      if (r.value_mask & CWHeight) c->box.h = r.height + c->top() + c->bw();
      clampToScreen(c);
      apply(c);
      return true;
    }
    case UnmapNotify:
      if (Client* c = byWin(e.xunmap.window))
        if (e.xunmap.event == c->frame || (e.xunmap.send_event && e.xunmap.event == root)) { osd->forget(c); unmanage(c, false); }
      for (size_t i = 0; i < fixedWins.size(); i++)
        if (fixedWins[i].win == e.xunmap.window) { fixedWins.erase(fixedWins.begin() + i); relayoutAll(); break; }
      return false;
    case DestroyNotify:
      if (Client* c = byWin(e.xdestroywindow.window)) { osd->forget(c); unmanage(c, true); }
      for (size_t i = 0; i < fixedWins.size(); i++)
        if (fixedWins[i].win == e.xdestroywindow.window) { fixedWins.erase(fixedWins.begin() + i); relayoutAll(); break; }
      return false;
    case PropertyNotify: {
      Atom a = e.xproperty.atom;
      if (Client* c = byWin(e.xproperty.window)) {
        if (a == XA_WM_NAME || a == A("_NET_WM_NAME")) { readTitle(c); drawFrame(c); }
        else if (a == XA_WM_NORMAL_HINTS) readHints(c);
        else if (a == XA_WM_HINTS) { bool u = c->urgent; readHints(c); if (u != c->urgent) publishState(c); }
        else if (a == A("WM_PROTOCOLS")) readProtocols(c);
        else if (a == XA_WM_TRANSIENT_FOR) XGetTransientForHint(dpy, c->win, &c->transient);
        else if (a == A("_MOTIF_WM_HINTS")) {
          bool d = wantsDecoration(c->win);
          if (d != c->deco) {
            int cw = c->cw(), ch = c->ch();
            c->deco = d;
            if (!c->tiled()) { c->box.w = cw + 2 * c->bw(); c->box.h = ch + c->top() + c->bw(); }
            apply(c);
            publishState(c);
          }
        }
        return true;
      }
      for (auto& f : fixedWins) if (f.win == e.xproperty.window && f.dock && (a == A("_NET_WM_STRUT") || a == A("_NET_WM_STRUT_PARTIAL"))) { readStrut(f); relayoutAll(); }
      return false;
    }
    case ClientMessage: if (e.xclient.message_type == A("WM_PROTOCOLS")) return false; onClientMessage(e.xclient); return true;
    case Expose: if (Client* c = byFrame(e.xexpose.window)) { if (!e.xexpose.count) drawFrame(c); return true; } return false;
    case MappingNotify: if (e.xmapping.request != MappingPointer) grabKeys(); return false;
    case FocusIn:
      // Focus fell to the root because its owner vanished
      if (e.xfocus.window == root && (e.xfocus.detail == NotifyDetailNone || e.xfocus.detail == NotifyPointerRoot) && e.xfocus.mode == NotifyNormal) focusTop();
      return false;
    case KeyPress: case KeyRelease:
      if (e.xkey.window == root) { onKey(e.xkey, e.type == KeyPress); return true; }
      return false;
    case ButtonPress: {
      auto& b = e.xbutton;
      if (b.state & Mod4Mask) superUsed = true;
      if (Client* c = byWin(b.window)) {
        activate(c);
        if (b.state & Mod4Mask) {
          XAllowEvents(dpy, AsyncPointer, b.time);
          int ex = b.x_root < c->box.x + c->box.w / 2 ? 1 : 2, ey = b.y_root < c->box.y + c->box.h / 2 ? 4 : 8;
          if (b.button == 1) beginDrag(c, false, 0, b.x_root, b.y_root);
          else if (b.button == 3) beginDrag(c, true, ex | ey, b.x_root, b.y_root);
        } else XAllowEvents(dpy, ReplayPointer, b.time);
        return true;
      }
      if (Client* c = byGrip(b.window)) {
        activate(c);
        if (b.button == 1) beginDrag(c, true, edgeAt(c, b.x, b.y), b.x_root, b.y_root);
        return true;
      }
      if (Client* c = byFrame(b.window)) {
        int hit = buttonAt(c, b.x, b.y);
        if (hit >= 0 && b.button == 1) { armed = hit; return true; }
        activate(c);
        if (b.button == 3) { windowMenu(c, b.x_root, b.y_root); return true; }
        if (b.button != 1) return true;
        if (lastTitleClient == c && b.time - lastTitleClick < 400) { lastTitleClient = nullptr; toggleMax(c); return true; }
        lastTitleClient = c;
        lastTitleClick = b.time;
        beginDrag(c, false, 0, b.x_root, b.y_root);
        return true;
      }
      return false;
    }
    case MotionNotify: {
      if (drag.c) {
        while (XCheckTypedEvent(dpy, MotionNotify, &e)) {}
        dragTo(e.xmotion.x_root, e.xmotion.y_root);
        return true;
      }
      if (Client* c = byFrame(e.xmotion.window)) {
        bool h = buttonAt(c, e.xmotion.x, e.xmotion.y) >= 0;
        if (h != c->hot) { c->hot = h; drawFrame(c); }
        return true;
      }
      if (Client* c = byGrip(e.xmotion.window)) { XDefineCursor(dpy, c->grip, cursors[edgeAt(c, e.xmotion.x, e.xmotion.y)]); return true; }
      return false;
    }
    case LeaveNotify: if (Client* c = byFrame(e.xcrossing.window)) { if (c->hot) { c->hot = false; drawFrame(c); } return true; } return false;
    case ButtonRelease:
      if (drag.c) { endDrag(e.xbutton.x_root, e.xbutton.y_root); return true; }
      if (Client* c = byFrame(e.xbutton.window)) {
        int hit = buttonAt(c, e.xbutton.x, e.xbutton.y);
        if (e.xbutton.button == 1 && hit >= 0 && hit == armed) {
          if (hit == 0) closeClient(c);
          else if (hit == 1) minimize(c);
          else toggleMax(c);
        }
        armed = -1;
        return true;
      }
      return false;
  }
  return false;
}

bool otherWm = false;
int detectWm(Display*, XErrorEvent* e) { if (e->error_code == BadAccess) otherWm = true; return 0; }
}  // namespace

int main() {
  if (!app.open("perch-wm")) return 1;
  dpy = app.dpy;
  root = app.root;
  auto keep = XSetErrorHandler(detectWm);
  XDefineCursor(dpy, root, XCreateFontCursor(dpy, XC_left_ptr));  // else the X server's own tiny one shows wherever a program sets none
  XSelectInput(dpy, root, SubstructureRedirectMask | SubstructureNotifyMask | StructureNotifyMask | PropertyChangeMask | FocusChangeMask);
  XSync(dpy, False);
  XSetErrorHandler(keep);
  if (otherWm) { fprintf(stderr, "perch-wm: another window manager is running\n"); return 1; }
  XRRSelectInput(dpy, root, RRScreenChangeNotifyMask);

  titleH = app.px(36); gripW = app.px(6); minW = app.px(160); minH = app.px(60);
  for (int i = 0; i < 16; i++) {
    unsigned shape = XC_left_ptr;
    switch (i) {
      case 1: shape = XC_left_side; break; case 2: shape = XC_right_side; break;
      case 4: shape = XC_top_side; break; case 8: shape = XC_bottom_side; break;
      case 5: shape = XC_top_left_corner; break; case 6: shape = XC_top_right_corner; break;
      case 9: shape = XC_bottom_left_corner; break; case 10: shape = XC_bottom_right_corner; break;
    }
    cursors[i] = XCreateFontCursor(dpy, shape);
  }
  XDefineCursor(dpy, root, cursors[0]);
  XSetWindowAttributes at{};
  at.override_redirect = True;
  preview = XCreateWindow(dpy, root, 0, 0, 1, 1, 0, CopyFromParent, InputOutput, CopyFromParent, CWOverrideRedirect, &at);
  osd = new Osd;

  XWindow check = XCreateSimpleWindow(dpy, root, -5, -5, 1, 1, 0, 0, 0);
  for (XWindow w : {root, check}) setProp(w, "_NET_SUPPORTING_WM_CHECK", XA_WINDOW, {long(check)});
  XChangeProperty(dpy, check, A("_NET_WM_NAME"), A("UTF8_STRING"), 8, PropModeReplace, (const unsigned char*)"Perch", 5);
  vector<long> sup;
  for (const char* n : {"_NET_SUPPORTED", "_NET_SUPPORTING_WM_CHECK", "_NET_CLIENT_LIST", "_NET_CLIENT_LIST_STACKING", "_NET_ACTIVE_WINDOW",
       "_NET_CLOSE_WINDOW", "_NET_CURRENT_DESKTOP", "_NET_NUMBER_OF_DESKTOPS", "_NET_DESKTOP_GEOMETRY", "_NET_WORKAREA", "_NET_SHOWING_DESKTOP",
       "_NET_WM_NAME", "_NET_WM_DESKTOP", "_NET_WM_STATE", "_NET_WM_STATE_FULLSCREEN", "_NET_WM_STATE_MAXIMIZED_VERT",
       "_NET_WM_STATE_MAXIMIZED_HORZ", "_NET_WM_STATE_HIDDEN", "_NET_WM_STATE_DEMANDS_ATTENTION", "_NET_WM_STATE_FOCUSED", "_NET_WM_WINDOW_TYPE",
       "_NET_WM_WINDOW_TYPE_DOCK", "_NET_WM_WINDOW_TYPE_DESKTOP", "_NET_WM_WINDOW_TYPE_DIALOG", "_NET_WM_WINDOW_TYPE_NORMAL",
       "_NET_WM_STRUT", "_NET_WM_STRUT_PARTIAL", "_NET_WM_MOVERESIZE", "_NET_FRAME_EXTENTS"}) sup.push_back(long(A(n)));
  setProp(root, "_NET_SUPPORTED", XA_ATOM, sup);
  setProp(root, "_NET_NUMBER_OF_DESKTOPS", XA_CARDINAL, {Workspaces});
  auto cur = getProp(root, "_NET_CURRENT_DESKTOP");
  if (!cur.empty() && cur[0] >= 0 && cur[0] < Workspaces) workspace = int(cur[0]);
  setProp(root, "_NET_CURRENT_DESKTOP", XA_CARDINAL, {workspace});
  publishLists();
  publishWorkArea();
  grabKeys();

  app.filter = onEvent;
  comp.look = [](XWindow w) {
    Look l;
    Client* c = byFrame(w);
    if (!c) {  // menus and tooltips of programs that draw no shadow themselves
      XWindowAttributes a;
      bool plain = !isFixed(w) && XGetWindowAttributes(dpy, w, &a) && a.override_redirect && a.depth == 24 && a.width < DisplayWidth(dpy, app.screen);
      if (plain) l.shadow = 0.05;
      return l;
    }
    l.content = c->win;
    l.cx = c->bw();
    l.cy = c->top();
    if (c->deco && !c->fullscreen) { l.radius = app.px(14); l.shadow = c == focused ? 1 : 0.25; l.border = true; }
    return l;
  };
  if (comp.start()) app.beforeWait = [] { comp.frame(); };
  else fprintf(stderr, "perch-wm: no usable OpenGL, drawing without glass\n");
  app.onConfig = [] {
    static string looks, wall;
    string l, p = config::get("wallpaper");
    for (const char* k : {"mode", "accent", "transparency"}) l += config::get(k) + "|";
    if (!looks.empty() && (l != looks || p != wall)) comp.crossfade(p != wall);
    looks = l; wall = p;
    comp.damageAll();
    for (auto c : stack) drawFrame(c);
  };
  app.onConfig();
  ::Window a, b, *kids = nullptr;
  unsigned n = 0;
  if (XQueryTree(dpy, root, &a, &b, &kids, &n)) {
    for (unsigned i = 0; i < n; i++) manage(kids[i], true);
    if (kids) XFree(kids);
  }
  focusTop();
  signal(SIGTERM, [](int) { _exit(0); });
  return app.run();
}
