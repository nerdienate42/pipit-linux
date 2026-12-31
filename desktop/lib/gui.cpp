#include "perch.h"
#include <X11/Xatom.h>
#include <X11/cursorfont.h>
#include <X11/extensions/XShm.h>
#include <X11/extensions/shape.h>
#include <algorithm>
#include <cairo/cairo-xlib.h>
#include <cmath>
#include <cstring>
#include <ctime>
#include <pango/pangocairo.h>
#include <sys/ipc.h>
#include <sys/shm.h>

namespace perch {

// ---------------------------------------------------------------- canvas

static void roundPath(cairo_t* cr, Rect r, double rad) {
  rad = std::min(rad, std::min(r.w, r.h) / 2);
  if (rad <= 0) { cairo_rectangle(cr, r.x, r.y, r.w, r.h); return; }
  cairo_new_sub_path(cr);
  cairo_arc(cr, r.x + r.w - rad, r.y + rad, rad, -M_PI / 2, 0);
  cairo_arc(cr, r.x + r.w - rad, r.y + r.h - rad, rad, 0, M_PI / 2);
  cairo_arc(cr, r.x + rad, r.y + r.h - rad, rad, M_PI / 2, M_PI);
  cairo_arc(cr, r.x + rad, r.y + rad, rad, M_PI, 3 * M_PI / 2);
  cairo_close_path(cr);
}
void Canvas::fill(Rect r, Color c, double rad) { color(c); roundPath(cr, r, rad); cairo_fill(cr); }
void Canvas::stroke(Rect r, Color c, double rad, double width) {
  color(c);
  cairo_set_line_width(cr, width);
  roundPath(cr, r.inset(width / 2), rad);
  cairo_stroke(cr);
}
void Canvas::line(double x1, double y1, double x2, double y2, Color c, double width) {
  color(c);
  cairo_set_line_width(cr, width);
  cairo_move_to(cr, x1, y1);
  cairo_line_to(cr, x2, y2);
  cairo_stroke(cr);
}
void Canvas::gradient(Rect r, double rad, Color a, Color b) {
  cairo_pattern_t* p = cairo_pattern_create_linear(0, r.y, 0, r.y + r.h);
  cairo_pattern_add_color_stop_rgba(p, 0, a.r, a.g, a.b, a.a);
  cairo_pattern_add_color_stop_rgba(p, 1, b.r, b.g, b.b, b.a);
  cairo_set_source(cr, p);
  roundPath(cr, r, rad);
  cairo_fill(cr);
  cairo_pattern_destroy(p);
}
void Canvas::erase(Rect r) {
  cairo_save(cr);
  cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
  cairo_rectangle(cr, r.x, r.y, r.w, r.h);
  cairo_fill(cr);
  cairo_restore(cr);
}
void Canvas::glass(Rect r, double rad, Glass m, bool shadow) {
  App& a = App::get();
  if (view) {
    double k = a.scale;
    int x = int(std::lround(r.x * k)), y = int(std::lround(r.y * k));
    view->glassNow.push_back({x, y, int(std::lround((r.x + r.w) * k)) - x, int(std::lround((r.y + r.h) * k)) - y, int(std::lround(rad * k)), int(m), shadow});
  }
  if (a.composited) return;
  const Theme& t = theme();
  fill(r, m == Glass::Body ? rgb(0x17171B) : m == Glass::Sidebar ? t.raised : t.bg, 0);
  if (m != Glass::Sidebar && m != Glass::Body) stroke(r, t.line);
}
static PangoLayout* layoutFor(cairo_t* cr, const string& s, const TextStyle& st) {
  PangoLayout* l = pango_cairo_create_layout(cr);
  PangoFontDescription* f = pango_font_description_new();
  pango_font_description_set_family(f, st.mono ? "JetBrains Mono, DejaVu Sans Mono, monospace" : "Inter, DejaVu Sans, sans-serif");
  pango_font_description_set_absolute_size(f, st.size * PANGO_SCALE);
  if (st.bold) pango_font_description_set_weight(f, PANGO_WEIGHT_SEMIBOLD);
  pango_layout_set_font_description(l, f);
  pango_font_description_free(f);
  if (g_utf8_validate(s.data(), s.size(), nullptr)) pango_layout_set_text(l, s.data(), int(s.size()));
  else {
    char* v = g_utf8_make_valid(s.data(), s.size());
    pango_layout_set_text(l, v, -1);
    g_free(v);
  }
  if (!st.wrap) pango_layout_set_single_paragraph_mode(l, TRUE);
  return l;
}
double Canvas::text(const string& s, Rect r, Color c, TextStyle st) {
  if (s.empty() || r.w <= 0) return 0;
  PangoLayout* l = layoutFor(cr, s, st);
  int w, h;
  pango_layout_get_size(l, &w, &h);
  if (st.wrap || w > r.w * PANGO_SCALE) {
    pango_layout_set_width(l, int(r.w * PANGO_SCALE));
    if (st.wrap) pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
    else pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
    pango_layout_get_size(l, &w, &h);
  }
  if (st.wrap) {
    pango_layout_set_alignment(l, st.align < 0 ? PANGO_ALIGN_LEFT : st.align ? PANGO_ALIGN_RIGHT : PANGO_ALIGN_CENTER);
    w = int(r.w * PANGO_SCALE);
  }
  double tw = double(w) / PANGO_SCALE, th = double(h) / PANGO_SCALE;
  double x = st.align < 0 ? r.x : st.align ? r.x + r.w - tw : r.x + (r.w - tw) / 2;
  color(c);
  cairo_move_to(cr, x, st.wrap ? r.y : r.y + (r.h - th) / 2);
  pango_cairo_show_layout(cr, l);
  g_object_unref(l);
  return tw;
}
double Canvas::textWidth(const string& s, TextStyle st) {
  if (s.empty()) return 0;
  PangoLayout* l = layoutFor(cr, s, st);
  int w;
  pango_layout_get_size(l, &w, nullptr);
  g_object_unref(l);
  return double(w) / PANGO_SCALE;
}
double Canvas::textHeight(const string& s, double width, TextStyle st) {
  st.wrap = true;
  PangoLayout* l = layoutFor(cr, s, st);
  pango_layout_set_width(l, int(width * PANGO_SCALE));
  int h;
  pango_layout_get_size(l, nullptr, &h);
  g_object_unref(l);
  return double(h) / PANGO_SCALE;
}
int Canvas::textIndexAt(const string& s, double x, TextStyle st) {
  if (x <= 0 || s.empty()) return 0;
  PangoLayout* l = layoutFor(cr, s, st);
  int idx, trail;
  pango_layout_xy_to_index(l, int(x * PANGO_SCALE), 0, &idx, &trail);
  g_object_unref(l);
  size_t i = std::min(size_t(idx), s.size());
  while (trail-- > 0) i = nextChar(s, i);
  return int(i);
}
void Canvas::image(cairo_surface_t* s, Rect r) {
  double iw = cairo_image_surface_get_width(s), ih = cairo_image_surface_get_height(s);
  if (iw <= 0 || ih <= 0) return;
  double k = std::min(r.w / iw, r.h / ih);
  cairo_save(cr);
  cairo_translate(cr, r.x + (r.w - iw * k) / 2, r.y + (r.h - ih * k) / 2);
  cairo_scale(cr, k, k);
  cairo_set_source_surface(cr, s, 0, 0);
  cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
  cairo_paint(cr);
  cairo_restore(cr);
}
void Canvas::clip(Rect r) {
  Rect c = clipRect().meet(r);
  cairo_save(cr);
  cairo_rectangle(cr, c.x, c.y, c.w, c.h);
  cairo_clip(cr);
  clips.push_back(c);
}
void Canvas::unclip() { cairo_restore(cr); clips.pop_back(); }

// ---------------------------------------------------------------- window

// Windows are drawn in memory, and only the part that differs from the last time goes to the X server. That spares old
// graphics chips most of the work: hovering over a button costs a button, not a window.
struct View::Picture {
  int w, h;
  vector<unsigned> drawn;   // the new picture
  unsigned* sent = nullptr; // what the server has
  vector<unsigned> own;     // its memory, where none can be shared with the server
  cairo_surface_t* surface = nullptr;
  XImage* image = nullptr;
  XShmSegmentInfo shm{};
  bool shared = false, whole = true;
  static inline bool refused = false;

  Picture(int w_, int h_, Visual* v, int depth) : w(w_), h(h_), drawn(size_t(w_) * h_) {
    Display* d = App::get().dpy;
    surface = cairo_image_surface_create_for_data((unsigned char*)drawn.data(), CAIRO_FORMAT_ARGB32, w, h, w * 4);
    if (!refused && XShmQueryExtension(d) && (image = XShmCreateImage(d, v, unsigned(depth), ZPixmap, nullptr, &shm, unsigned(w), unsigned(h)))) {
      shm.shmid = shmget(IPC_PRIVATE, size_t(w) * h * 4, IPC_CREAT | 0600);
      void* at = shm.shmid < 0 ? (void*)-1 : shmat(shm.shmid, nullptr, 0);
      if (at != (void*)-1) {
        shm.shmaddr = image->data = (char*)at;
        shm.readOnly = True;
        static bool failed;
        failed = false;
        XSync(d, False);
        auto old = XSetErrorHandler([](Display*, XErrorEvent*) { failed = true; return 0; });
        XShmAttach(d, &shm);
        XSync(d, False);
        XSetErrorHandler(old);
        shared = !failed;
        if (!shared) { shmdt(at); refused = true; }
      } else refused = true;
      if (shm.shmid >= 0) shmctl(shm.shmid, IPC_RMID, nullptr);  // goes once both sides have let go
      if (shared) sent = (unsigned*)at;
      else { image->data = nullptr; XDestroyImage(image); }
    }
    if (!shared) {
      own.resize(size_t(w) * h);
      sent = own.data();
      image = XCreateImage(d, v, unsigned(depth), ZPixmap, 0, (char*)sent, unsigned(w), unsigned(h), 32, w * 4);
    }
  }
  ~Picture() {
    cairo_surface_destroy(surface);
    if (shared) { XShmDetach(App::get().dpy, &shm); XSync(App::get().dpy, False); shmdt(shm.shmaddr); }
    image->data = nullptr;
    XDestroyImage(image);
  }
  void send(XWindow win) {
    int x1 = 0, y1 = 0, x2 = w, y2 = h;
    if (!whole) {
      auto same = [&](int y) { return !memcmp(&drawn[size_t(y) * w], sent + size_t(y) * w, size_t(w) * 4); };
      while (y1 < h && same(y1)) y1++;
      if (y1 == h) return;
      while (same(y2 - 1)) y2--;
      x1 = w; x2 = 0;
      for (int y = y1; y < y2; y++) {
        const unsigned *a = &drawn[size_t(y) * w], *b = sent + size_t(y) * w;
        for (int x = 0; x < x1; x++) if (a[x] != b[x]) { x1 = x; break; }
        for (int x = w; x > x2; x--) if (a[x - 1] != b[x - 1]) { x2 = x; break; }
      }
    }
    whole = false;
    for (int y = y1; y < y2; y++) memcpy(sent + size_t(y) * w + x1, &drawn[size_t(y) * w + x1], size_t(x2 - x1) * 4);
    Display* d = App::get().dpy;
    static std::map<int, GC> gcs;  // one for each depth
    GC& gc = gcs[image->depth];
    if (!gc) gc = XCreateGC(d, win, 0, nullptr);
    if (shared) XShmPutImage(d, win, gc, image, x1, y1, x1, y1, unsigned(x2 - x1), unsigned(y2 - y1), False);
    else XPutImage(d, win, gc, image, x1, y1, x1, y1, unsigned(x2 - x1), unsigned(y2 - y1));
  }
};

View::View(const string& title, double lw, double lh, Kind k, int x, int y) : px(x), py(y), kind(k) {
  App& a = App::get();
  w = lw; h = lh;
  pw = std::max(1, a.px(lw)); ph = std::max(1, a.px(lh));
  if (k == Normal) {  // never larger than the screen
    for (auto& s : a.screens()) if (s.primary) {
      pw = std::min(pw, s.w - a.px(8)); ph = std::min(ph, s.h - a.px(80));
    }
    w = pw / a.scale; h = ph / a.scale;
  }
  XSetWindowAttributes at{};
  at.event_mask = ExposureMask | StructureNotifyMask | KeyPressMask | KeyReleaseMask | ButtonPressMask | ButtonReleaseMask |
                  PointerMotionMask | EnterWindowMask | LeaveWindowMask | FocusChangeMask | PropertyChangeMask;
  at.override_redirect = k == Popup;
  at.bit_gravity = NorthWestGravity;
  at.colormap = a.argb ? a.argbMap : DefaultColormap(a.dpy, a.screen);
  at.background_pixel = at.border_pixel = 0;
  Visual* vis = a.argb ? a.argb : a.visual;
  xid = XCreateWindow(a.dpy, a.root, x, y, pw, ph, 0, a.argb ? 32 : DefaultDepth(a.dpy, a.screen), InputOutput, vis,
                      CWEventMask | CWOverrideRedirect | CWBitGravity | CWColormap | CWBackPixel | CWBorderPixel, &at);
  if (k == Normal) {
    long one = 1;  // we draw our own title bar
    XChangeProperty(a.dpy, xid, a.atom("_PERCH_UNIFIED"), XA_CARDINAL, 32, PropModeReplace, (unsigned char*)&one, 1);
  }
  setTitle(title);
  XClassHint ch{a.name.data(), a.name.data()};
  XSetClassHint(a.dpy, xid, &ch);
  Atom proto = a.atom("WM_DELETE_WINDOW");
  XSetWMProtocols(a.dpy, xid, &proto, 1);
  Atom type = a.atom(k == Dock ? "_NET_WM_WINDOW_TYPE_DOCK" : k == Desktop ? "_NET_WM_WINDOW_TYPE_DESKTOP"
                     : k == Popup ? "_NET_WM_WINDOW_TYPE_POPUP_MENU" : "_NET_WM_WINDOW_TYPE_NORMAL");
  XChangeProperty(a.dpy, xid, a.atom("_NET_WM_WINDOW_TYPE"), XA_ATOM, 32, PropModeReplace, (unsigned char*)&type, 1);
  if (k == Normal) {
    XSizeHints sh{};
    sh.flags = PMinSize;
    sh.min_width = a.px(std::min(w, 320.0)); sh.min_height = a.px(std::min(h, 220.0));
    XSetWMNormalHints(a.dpy, xid, &sh);
  }
  XWMHints wh{};
  wh.flags = InputHint;
  wh.input = True;
  XSetWMHints(a.dpy, xid, &wh);
  static Cursor arrow = XCreateFontCursor(a.dpy, XC_left_ptr);
  XDefineCursor(a.dpy, xid, arrow);
  if (a.im) ic = XCreateIC(a.im, XNInputStyle, XIMPreeditNothing | XIMStatusNothing, XNClientWindow, xid, XNFocusWindow, xid, nullptr);
  surface = cairo_xlib_surface_create(a.dpy, xid, vis, pw, ph);
  a.windows[xid] = this;
}
View::~View() {
  App& a = App::get();
  if (a.pasteTarget == this) a.pasteTarget = nullptr;
  a.windows.erase(xid);
  if (ic) XDestroyIC(ic);
  cairo_surface_destroy(surface);
  XDestroyWindow(a.dpy, xid);
}
void View::setTitle(const string& t) {
  App& a = App::get();
  XChangeProperty(a.dpy, xid, a.atom("_NET_WM_NAME"), a.atom("UTF8_STRING"), 8, PropModeReplace, (const unsigned char*)t.data(), int(t.size()));
  XChangeProperty(a.dpy, xid, XA_WM_NAME, a.atom("UTF8_STRING"), 8, PropModeReplace, (const unsigned char*)t.data(), int(t.size()));
}
void View::show() {
  visible = dirty = true;
  unmapped = true;
}
void View::hide() {
  visible = unmapped = false;
  captured = false;
  dragging = nullptr;
  mouseIn = false;
  Display* d = App::get().dpy;
  if (kind == Popup && grabs) { XUngrabPointer(d, CurrentTime); XUngrabKeyboard(d, CurrentTime); }
  XUnmapWindow(d, xid);
  picture.reset();
}
void View::grabInput() {
  Display* d = App::get().dpy;
  if (unmapped) repaint();
  XSync(d, False);
  for (int i = 0; i < 50; i++) {
    int g = XGrabPointer(d, xid, False, ButtonPressMask | ButtonReleaseMask | PointerMotionMask, GrabModeAsync, GrabModeAsync, None, None, CurrentTime);
    int k = XGrabKeyboard(d, xid, False, GrabModeAsync, GrabModeAsync, CurrentTime);
    if (g == GrabSuccess && k == GrabSuccess) break;
    XSync(d, False);
    struct timespec ts{0, 10000000};
    nanosleep(&ts, nullptr);
  }
  focused = true;
}
void View::moveResize(int x, int y, int nw, int nh) {
  App& a = App::get();
  px = x; py = y;
  nw = std::max(1, nw); nh = std::max(1, nh);
  XMoveResizeWindow(a.dpy, xid, x, y, nw, nh);
  if (nw != pw || nh != ph) {
    pw = nw; ph = nh; w = pw / a.scale; h = ph / a.scale;
    cairo_xlib_surface_set_size(surface, pw, ph);
    resized();
  }
  dirty = true;
}
void View::closeRequest() { App::get().quit(); }
void View::pasted(const string& s) {
  if (focus) { focus->insert(s); dirty = true; }
}

void View::repaint() {
  dirty = false;
  paints++;
  timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  long long now = ts.tv_sec * 1000LL + ts.tv_nsec / 1000000;
  frameStep = now - lastPaint < 120 ? std::clamp((now - lastPaint) / 15.0, 0.1, 4.0) : 1;
  lastPaint = now;
  zones.clear();
  wheels.clear();
  glassNow.clear();
  App& a = App::get();
  Visual* vis = a.argb ? a.argb : a.visual;
  const int depth = a.argb ? 32 : DefaultDepth(a.dpy, a.screen);
  bool direct = depth < 24 || depth == 30 || vis->red_mask != 0xFF0000;  // an unusual screen: cairo converts
  if (direct) picture.reset();
  else if (!picture || picture->w != pw || picture->h != ph) { picture.reset(); picture = std::make_unique<Picture>(pw, ph, vis, depth); }
  cairo_t* cr = cairo_create(direct ? surface : picture->surface);
  if (direct) cairo_push_group_with_content(cr, CAIRO_CONTENT_COLOR_ALPHA);
  else { std::fill(picture->drawn.begin(), picture->drawn.end(), 0u); cairo_surface_mark_dirty(picture->surface); }
  cairo_scale(cr, a.scale, a.scale);
  Canvas c(cr, this);
  if (!a.composited && kind == Normal) c.fill({0, 0, w, h}, theme().bg);
  paint(c);
  if (direct) { cairo_pop_group_to_source(cr); cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE); }
  publish();
  if (unmapped) {  // only now, so that an animation never starts with an empty window
    unmapped = false;
    if (kind == Popup) XMapRaised(a.dpy, xid); else XMapWindow(a.dpy, xid);
    if (picture) picture->whole = true;
  }
  if (direct) cairo_paint(cr);
  cairo_destroy(cr);
  if (direct) cairo_surface_flush(surface);
  else { cairo_surface_flush(picture->surface); picture->send(xid); }
}
void View::publish() {
  App& a = App::get();
  auto same = [](const GlassRegion& p, const GlassRegion& q) { return !memcmp(&p, &q, sizeof p); };
  if (glassNow.size() != glassSent.size() || !std::equal(glassNow.begin(), glassNow.end(), glassSent.begin(), same)) {
    glassSent = glassNow;
    vector<long> v;
    vector<XRectangle> rects;
    for (auto& g : glassNow) {
      for (long n : {g.x, g.y, g.w, g.h, g.radius, g.material, g.shadow}) v.push_back(n);
      rects.push_back({short(g.x), short(g.y), (unsigned short)std::max(1, g.w), (unsigned short)std::max(1, g.h)});
    }
    XChangeProperty(a.dpy, xid, a.atom("_PERCH_GLASS"), XA_CARDINAL, 32, PropModeReplace, (unsigned char*)v.data(), int(v.size()));
    if (kind == Popup || kind == Dock) {  // without a compositor, cut the window to its glass
      if (a.composited || rects.empty()) XShapeCombineMask(a.dpy, xid, ShapeBounding, 0, 0, None, ShapeSet);
      else XShapeCombineRectangles(a.dpy, xid, ShapeBounding, 0, 0, rects.data(), int(rects.size()), ShapeSet, Unsorted);
    }
  }
  if (kind != Normal) return;
  string m;
  for (auto& menu : menus()) {
    m += "M\t" + menu.title + "\n";
    for (auto& i : menu.items) m += i.label.empty() ? "S\n" : "I\t" + i.label + "\t" + i.keys + "\t" + (i.enabled ? "1" : "0") + (i.checked ? "1" : "0") + "\n";
  }
  if (m != menusSent) {
    menusSent = m;
    XChangeProperty(a.dpy, xid, a.atom("_PERCH_MENUS"), a.atom("UTF8_STRING"), 8, PropModeReplace, (const unsigned char*)m.data(), int(m.size()));
  }
}
void View::animate() {
  if (ticking) return;
  ticking = true;
  XWindow id = xid;
  App::get().timer(10, [id] {
    auto& w = App::get().windows;
    auto i = w.find(id);
    if (i != w.end()) { i->second->ticking = false; i->second->dirty = true; }
  });
}
void View::tell(const char* type, long l0, long l1, long l2) {
  App& a = App::get();
  XEvent e{};
  e.xclient.type = ClientMessage;
  e.xclient.window = xid;
  e.xclient.message_type = a.atom(type);
  e.xclient.format = 32;
  e.xclient.data.l[0] = l0;
  e.xclient.data.l[1] = l1;
  e.xclient.data.l[2] = l2;
  XSendEvent(a.dpy, a.root, False, SubstructureRedirectMask | SubstructureNotifyMask, &e);
}

void View::dispatch(XEvent& e) {
  App& a = App::get();
  double s = a.scale;
  switch (e.type) {
    case Expose: dirty = true; if (picture) picture->whole = true; break;
    case ConfigureNotify: {
      while (XCheckTypedWindowEvent(a.dpy, xid, ConfigureNotify, &e)) {}
      if (e.xconfigure.width != pw || e.xconfigure.height != ph) {
        pw = e.xconfigure.width; ph = e.xconfigure.height;
        w = pw / s; h = ph / s;
        cairo_xlib_surface_set_size(surface, pw, ph);
        resized();
        dirty = true;
      }
      break;
    }
    case ClientMessage:
      if (e.xclient.message_type == a.atom("WM_PROTOCOLS") && Atom(e.xclient.data.l[0]) == a.atom("WM_DELETE_WINDOW")) closeRequest();
      else if (e.xclient.message_type == a.atom("_PERCH_MENU_PICK")) {
        auto m = menus();
        size_t i = size_t(e.xclient.data.l[0]), j = size_t(e.xclient.data.l[1]);
        if (i < m.size() && j < m[i].items.size() && m[i].items[j].enabled && m[i].items[j].action) m[i].items[j].action();
        dirty = true;
      }
      break;
    case FocusIn: case FocusOut:
      if (e.xfocus.detail == NotifyPointer || e.xfocus.mode == NotifyGrab || e.xfocus.mode == NotifyUngrab) break;
      focused = e.type == FocusIn;
      if (ic) { if (focused) XSetICFocus(ic); else XUnsetICFocus(ic); }
      dirty = true;
      break;
    case EnterNotify: mouseIn = true; mx = e.xcrossing.x / s; my = e.xcrossing.y / s; dirty = true; break;
    case LeaveNotify: mouseIn = false; dirty = true; break;
    case KeyPress: {
      Key k;
      char buf[64];
      Status st = XLookupNone;
      int n = 0;
      if (ic) n = Xutf8LookupString(ic, &e.xkey, buf, sizeof buf, &k.sym, &st);
      else n = XLookupString(&e.xkey, buf, sizeof buf, &k.sym, nullptr);
      if (st == XBufferOverflow) n = 0;
      if (!ic || st == XLookupChars || st == XLookupBoth) k.text.assign(buf, std::max(0, n));
      k.ctrl = e.xkey.state & ControlMask;
      k.shift = e.xkey.state & ShiftMask;
      k.alt = e.xkey.state & Mod1Mask;
      k.super = e.xkey.state & Mod4Mask;
      dirty = true;
      if (focus) {
        bool c = k.ctrl && !k.alt;
        KeySym l = k.sym >= XK_A && k.sym <= XK_Z ? k.sym + 32 : k.sym;
        size_t lo = std::min(focus->cursor, focus->anchor), hi = std::max(focus->cursor, focus->anchor);
        if (c && l == XK_v) { a.requestPaste(this); break; }
        if (c && (l == XK_c || l == XK_x) && hi > lo && !focus->secret) {
          a.copy(focus->text.substr(lo, hi - lo));
          if (l == XK_x) focus->insert("");
          break;
        }
        if (focus->key(k)) break;
      }
      if (!key(k) && (k.ctrl || k.alt || k.super) && !IsModifierKey(k.sym) && k.sym) chime("error");
      break;
    }
    case ButtonPress: case ButtonRelease: case MotionNotify: {
      Mouse m;
      unsigned state;
      if (e.type == MotionNotify) {
        while (XCheckTypedWindowEvent(a.dpy, xid, MotionNotify, &e)) {}
        m.type = Mouse::Move;
        m.x = e.xmotion.x / s; m.y = e.xmotion.y / s; m.rootX = e.xmotion.x_root; m.rootY = e.xmotion.y_root;
        state = e.xmotion.state;
        m.button = lastButton;
      } else {
        m.type = e.type == ButtonPress ? Mouse::Press : Mouse::Release;
        m.x = e.xbutton.x / s; m.y = e.xbutton.y / s; m.rootX = e.xbutton.x_root; m.rootY = e.xbutton.y_root;
        state = e.xbutton.state;
        m.button = e.xbutton.button;
        if (m.button >= 4 && m.button <= 7) {
          if (m.type == Mouse::Release || m.button > 5) break;
          m.type = Mouse::Wheel;
          m.wheel = m.button == 4 ? -1 : 1;
        } else if (m.type == Mouse::Press) {
          bool again = e.xbutton.time - lastClick < 400 && lastButton == m.button && std::hypot(m.x - lastX, m.y - lastY) < 5;
          clicks = again ? clicks + 1 : 1;
          lastClick = e.xbutton.time;
          lastButton = m.button;
          lastX = m.x; lastY = m.y;
        }
        m.clicks = clicks;
      }
      m.ctrl = state & ControlMask;
      m.shift = state & ShiftMask;
      mx = m.x; my = m.y;
      if (kind == Popup) mouseIn = Rect{0, 0, w, h}.has(mx, my);
      dirty = true;
      if (m.type == Mouse::Wheel) {
        for (size_t i = wheels.size(); i--;) if (wheels[i].r.has(m.x, m.y)) { auto f = wheels[i].f; f(m.wheel); return; }
        mouse(m);
        break;
      }
      if (m.type == Mouse::Press && m.button <= 3) {  // side buttons go straight to mouse()
        for (size_t i = zones.size(); i--;)
          if (zones[i].r.has(m.x, m.y)) {
            Zone z = zones[i];
            if (m.button == 1) { captured = true; pressX = m.x; pressY = m.y; dragging = z.drag; }
            if (z.press) z.press(m);
            return;
          }
      } else if (m.type == Mouse::Move && dragging) {
        m.drag = true;
        auto f = dragging;
        f(m);
        return;
      } else if (m.type == Mouse::Release && m.button == 1 && captured) {
        captured = false;
        dragging = nullptr;
      }
      mouse(m);
      break;
    }
  }
}

// ---------------------------------------------------------------- widgets

void View::zone(const Canvas& c, Rect r, Action press, Action drag) {
  r = r.meet(c.clipRect());
  if (r.w > 0 && r.h > 0) zones.push_back({r, std::move(press), std::move(drag)});
}
void View::wheelZone(const Canvas& c, Rect r, std::function<void(double)> f) { wheels.push_back({r.meet(c.clipRect()), std::move(f)}); }

static void windowLight(Canvas& c, double cx, double cy, Color col, const char* glyph, bool show) {
  const double d = View::LightD, r = d / 2;
  c.gradient({cx - r, cy - r, d, d}, r, mix(col, rgb(0xFFFFFF), 0.12), col);
  c.stroke({cx - r, cy - r, d, d}, rgb(0x000000, 0.12), r, 0.6);
  if (show) c.icon(glyph, {cx - r * 0.84, cy - r * 0.84, d * 0.84, d * 0.84}, rgb(0x000000, 0.62));
}
void drawWindowLights(Canvas& c, double x, double cy, bool active, bool hover, bool canZoom) {
  const Theme& t = theme();
  Color off = mix(t.bg, t.ink, 0.20);
  bool lit = active || hover;
  windowLight(c, x + View::LightD / 2, cy, lit ? rgb(0xFB5B55) : off, "lightclose", hover);
  windowLight(c, x + View::LightD / 2 + View::LightStep, cy, lit ? rgb(0xF9B72E) : off, "lightmin", hover);
  windowLight(c, x + View::LightD / 2 + 2 * View::LightStep, cy, lit && canZoom ? rgb(0x2FC24A) : off, "lightzoom", hover && canZoom);
}
void View::lights(Canvas& c, double cy) {
  double gap = (LightStep - LightD) / 2;
  drawWindowLights(c, LightX, cy, focused, hovering({LightX - gap, cy - 15, 3 * LightStep, 30}), true);
}
void View::titlebar(Canvas& c, Rect r) {
  App& a = App::get();
  zone(c, r, [this, &a](const Mouse& m) {
    if (m.button == 3) return tell("_PERCH_WINDOW_MENU", m.rootX, m.rootY);
    if (m.button != 1) return;
    captured = false;
    dragging = nullptr;
    if (m.clicks == 2) return tell("_NET_WM_STATE", 2, a.atom("_NET_WM_STATE_MAXIMIZED_VERT"), a.atom("_NET_WM_STATE_MAXIMIZED_HORZ"));
    XUngrabPointer(a.dpy, CurrentTime);  // hand the drag over to the window manager
    tell("_NET_WM_MOVERESIZE", m.rootX, m.rootY, 8);
  });
  double cy = r.y + BarH / 2, gap = (LightStep - LightD) / 2;
  lights(c, cy);
  auto spot = [&](int i) { return Rect{LightX - gap + i * LightStep, cy - 15, LightStep, 30}; };
  zone(c, spot(0), [this](const Mouse&) { closeRequest(); });
  zone(c, spot(1), [this](const Mouse&) { captured = false; tell("WM_CHANGE_STATE", IconicState); });
  zone(c, spot(2), [this, &a](const Mouse&) { tell("_NET_WM_STATE", 2, a.atom("_NET_WM_STATE_MAXIMIZED_VERT"), a.atom("_NET_WM_STATE_MAXIMIZED_HORZ")); });
}
Color View::row(Canvas& c, Rect r, bool selected, bool strong) {
  const Theme& t = theme();
  if (selected && strong) { c.fill(r, focused ? t.accent : mix(t.surface, t.ink, 0.13), 8); return focused ? t.onAccent : t.ink; }
  if (selected) c.fill(r, t.wash, 8);
  else if (hovering(r.meet(c.clipRect()))) c.fill(r, Color{t.ink.r, t.ink.g, t.ink.b, 0.05}, 8);
  return t.ink;
}
void View::sidebarItem(Canvas& c, Rect r, const string& icon, const string& label, bool on, std::function<void()> f) {
  const Theme& t = theme();
  if (on) c.fill(r, Color{t.ink.r, t.ink.g, t.ink.b, t.dark ? 0.14 : 0.09}, 9);
  else if (hovering(r)) c.fill(r, Color{t.ink.r, t.ink.g, t.ink.b, 0.045}, 9);
  c.icon(icon, {r.x + 9, r.y + (r.h - 18) / 2, 18, 18}, t.accent);
  c.text(label, {r.x + 35, r.y, r.w - 42, r.h}, t.glassInk, {13, on});
  zone(c, r, [f](const Mouse& m) { if (m.button == 1) f(); });
}
void View::button(Canvas& c, Rect r, const string& label, std::function<void()> f, Style s, bool enabled) {
  const Theme& t = theme();
  bool hot = enabled && hovering(r), down = enabled && pressing(r);
  if (!enabled && s != Flat) s = Plain;
  double rad = std::min(r.h / 2, 17.0);
  Color ink = t.ink;
  if (s == Primary || s == Danger) {
    Color base = s == Primary ? t.accent : t.warn;
    if (down) base = mix(base, rgb(0x000000), 0.16); else if (hot) base = mix(base, rgb(0xFFFFFF), 0.10);
    c.gradient(r, rad, mix(base, rgb(0xFFFFFF), 0.14), base);
    c.stroke(r, rgb(0xFFFFFF, 0.20), rad, 1);
    ink = t.onAccent;
  } else if (s == Plain) {
    c.fill(r, Color{t.ink.r, t.ink.g, t.ink.b, down ? 0.16 : hot ? 0.11 : 0.07}, rad);
  } else if (hot) c.fill(r, Color{t.ink.r, t.ink.g, t.ink.b, down ? 0.13 : 0.08}, rad);
  if (!enabled) ink.a = 0.32;
  c.text(label, r.inset(8, 0), ink, {13, s != Flat, false, false, 0});
  zone(c, r, [f, enabled](const Mouse& m) { if (enabled && m.button == 1) f(); });
}
void View::iconButton(Canvas& c, Rect r, const string& icon, std::function<void()> f, bool enabled, bool on) {
  const Theme& t = theme();
  double rad = std::min(r.w, r.h) / 2;
  bool hot = enabled && hovering(r), down = enabled && pressing(r);
  if (on) c.fill(r, Color{t.accent.r, t.accent.g, t.accent.b, 0.18}, rad);
  else if (hot) c.fill(r, Color{t.ink.r, t.ink.g, t.ink.b, down ? 0.15 : 0.08}, rad);
  double k = std::min(18.0, std::min(r.w, r.h) - 6);
  Color ink = on ? t.accent : t.ink;
  ink.a = enabled ? 0.85 : 0.25;
  c.icon(icon, {r.x + (r.w - k) / 2, r.y + (r.h - k) / 2, k, k}, ink);
  zone(c, r, [f, enabled](const Mouse& m) { if (enabled && m.button == 1) f(); });
}

static string shown(const TextField& f, size_t n) {
  if (!f.secret) return f.text.substr(0, n);
  string s;
  for (size_t i = 0; i < n; i = nextChar(f.text, i)) s += "•";
  return s;
}
void View::field(Canvas& c, Rect r, TextField& f, const string& icon) {
  const Theme& t = theme();
  bool on = focus == &f;
  double rad = icon.empty() ? 9 : r.h / 2;
  if (on) c.stroke({r.x - 3, r.y - 3, r.w + 6, r.h + 6}, Color{t.accent.r, t.accent.g, t.accent.b, 0.35}, rad + 3, 3);
  c.fill(r, t.dark ? rgb(0xFFFFFF, 0.08) : rgb(0xFFFFFF, on ? 0.95 : 0.70), rad);
  c.stroke(r, on ? t.accent : t.hair, rad);
  Rect in = r.inset(11, 0);
  if (!icon.empty()) {
    c.icon(icon, {r.x + 10, r.y + (r.h - 16) / 2, 16, 16}, t.dim);
    in = {r.x + 33, r.y, r.w - 44, r.h};
  }
  c.clip(in);
  string s = shown(f, f.text.size());
  if (s.empty()) c.text(f.placeholder, {in.x + 4, in.y, in.w - 4, in.h}, t.dim);
  double cx = c.textWidth(shown(f, f.cursor));
  f.scroll = std::max(std::min(f.scroll, cx), cx - in.w + 2);
  if (f.cursor != f.anchor && on) {
    double a = c.textWidth(shown(f, f.anchor));
    c.fill({in.x - f.scroll + std::min(a, cx), r.y + 5, std::abs(a - cx), r.h - 10}, mix(t.surface, t.accent, 0.35));
  }
  c.text(s, {in.x - f.scroll, r.y, 1e5, r.h}, t.ink);
  if (on) c.fill({in.x - f.scroll + cx, r.y + 6, 1.5, r.h - 12}, t.accent);
  c.unclip();
  TextField* fp = &f;
  auto at = [this, fp, in](double x) {
    cairo_surface_t* tmp = cairo_image_surface_create(CAIRO_FORMAT_A8, 1, 1);
    cairo_t* cr = cairo_create(tmp);
    Canvas cv(cr);
    int i = cv.textIndexAt(shown(*fp, fp->text.size()), x - in.x + fp->scroll);
    cairo_destroy(cr);
    cairo_surface_destroy(tmp);
    if (fp->secret) { size_t k = 0; for (int n = i / 3; n > 0; n--) k = nextChar(fp->text, k); return k; }
    return size_t(i);
  };
  zone(c, r, [this, fp, at](const Mouse& m) {
    focusField(fp);
    if (m.button == 2) { App::get().requestPaste(this, true); return; }
    fp->cursor = at(m.x);
    if (!m.shift) fp->anchor = fp->cursor;
    if (m.clicks > 1) { fp->anchor = 0; fp->cursor = fp->text.size(); }
  }, [fp, at](const Mouse& m) { if (m.clicks < 2) fp->cursor = at(m.x); });
}
void TextField::insert(const string& s) {
  size_t lo = std::min(cursor, anchor), hi = std::max(cursor, anchor);
  string clean;
  for (char ch : s) if ((unsigned char)ch >= 32 && ch != 127) clean += ch;
  text.replace(lo, hi - lo, clean);
  cursor = anchor = lo + clean.size();
  if (onChange) onChange();
}
bool TextField::key(const Key& k) {
  auto move = [&](size_t p) { cursor = p; if (!k.shift) anchor = p; return true; };
  auto word = [&](int d) {
    size_t p = cursor;
    if (d < 0) { while (p && text[p - 1] == ' ') p--; while (p && text[p - 1] != ' ') p--; }
    else { while (p < text.size() && text[p] == ' ') p++; while (p < text.size() && text[p] != ' ') p++; }
    return p;
  };
  switch (k.sym) {
    case XK_Left: case XK_KP_Left: return move(k.ctrl ? word(-1) : prevChar(text, cursor));
    case XK_Right: case XK_KP_Right: return move(k.ctrl ? word(1) : nextChar(text, cursor));
    case XK_Home: case XK_KP_Home: return move(0);
    case XK_End: case XK_KP_End: return move(text.size());
    case XK_BackSpace: if (cursor == anchor) anchor = k.ctrl ? word(-1) : prevChar(text, cursor); insert(""); return true;
    case XK_Delete: case XK_KP_Delete: if (cursor == anchor) anchor = nextChar(text, cursor); insert(""); return true;
    case XK_Return: case XK_KP_Enter: if (onEnter) { onEnter(); return true; } return false;
  }
  if (k.ctrl && (k.sym == XK_a || k.sym == XK_A)) { anchor = 0; cursor = text.size(); return true; }
  if (k.ctrl || k.alt || k.super || k.text.empty() || (unsigned char)k.text[0] < 32 || k.text[0] == 127) return false;
  insert(k.text);
  return true;
}
void View::slider(Canvas& c, Rect r, double v, std::function<void(double)> f) {
  const Theme& t = theme();
  v = std::clamp(v, 0.0, 1.0);
  double cy = r.y + r.h / 2, x0 = r.x + 10, span = r.w - 20;
  c.fill({x0 - 6, cy - 3, span + 12, 6}, Color{t.ink.r, t.ink.g, t.ink.b, 0.13}, 3);
  c.fill({x0 - 6, cy - 3, span * v + 6, 6}, t.accent, 3);
  Rect k{x0 + span * v - 12, cy - 8.5, 24, 17};
  c.fill({k.x - 0.5, k.y + 1, k.w + 1, k.h + 0.5}, rgb(0x000000, 0.16), 9);
  c.fill(k, rgb(0xFFFFFF), 8.5);
  auto act = [f, x0, span](const Mouse& m) { f(std::clamp((m.x - x0) / span, 0.0, 1.0)); };
  zone(c, r, act, act);
  wheelZone(c, r, [f, v](double d) { f(std::clamp(v - d * 0.05, 0.0, 1.0)); });
}
void View::toggle(Canvas& c, Rect r, bool on, std::function<void()> f) {
  const Theme& t = theme();
  Rect b{r.x, r.y + (r.h - 22) / 2, 42, 22};
  if (switches.size() > 200) switches.clear();
  auto& s = switches[{int(b.x), int(b.y)}];  // the knob slides to its new side
  s.first = s.second == paints - 1 ? approach(s.first, on, 0.26) : on;
  s.second = paints;
  if (s.first != on) animate();
  c.fill(b, mix(Color{t.ink.r, t.ink.g, t.ink.b, 0.18}, t.accent, s.first), 11);
  Rect k{b.x + 2 + 14 * s.first, b.y + 2, 24, 18};
  c.fill({k.x, k.y + 1, k.w, k.h}, rgb(0x000000, 0.14), 9);
  c.fill(k, rgb(0xFFFFFF), 9);
  zone(c, b, [f](const Mouse&) { f(); });
}
void View::scrollbar(Canvas& c, Rect v, double& off, double content) {
  const Theme& t = theme();
  double most = std::max(0.0, content - v.h);
  off = std::clamp(off, 0.0, most);
  double* o = &off;
  wheelZone(c, v, [this, o, most](double d) {
    Glide& g = glides[o];
    if (!g.on || g.last != *o) g.to = *o;
    g.to = std::clamp(g.to + d * 60, 0.0, most);
    g.last = *o;
    g.on = true;
  });
  auto i = glides.find(o);
  if (i != glides.end() && i->second.on) {
    Glide& g = i->second;
    g.to = std::clamp(g.to, 0.0, most);
    if (g.last != off) g.on = false;  // moved by something else in the meantime
    else if (std::abs(g.to - off) < 0.5) { off = g.to; g.on = false; }
    else { off += (g.to - off) * (1 - std::pow(1 - 0.20, frameStep)); g.last = off; animate(); }
  }
  if (most <= 0) return;
  Rect bar{v.x + v.w - 10, v.y + 2, 8, v.h - 4};
  double th = std::max(28.0, bar.h * v.h / content), ty = bar.y + (bar.h - th) * off / most;
  bool hot = hovering(bar) || pressing(bar);
  c.fill({bar.x + (hot ? 0 : 2), ty, hot ? 8.0 : 5.0, th}, Color{t.ink.r, t.ink.g, t.ink.b, hot ? 0.42 : 0.22}, 4);
  auto act = [o, most, bar, th](const Mouse& m) { *o = std::clamp((m.y - bar.y - th / 2) / (bar.h - th) * most, 0.0, most); };
  zone(c, bar, act, act);
}

// ---------------------------------------------------------------- popup menu

namespace {
class Menu : public View {
 public:
  vector<MenuItem> items;
  int cursor = -1;
  bool armed = false;
  std::function<bool(const Mouse&)> steer;
  std::function<void()> closed;
  static constexpr double Row = 27, Gap = 11, Pad = 6;
  static double heightOf(const vector<MenuItem>& v) {
    double t = 2 * Pad;
    for (auto& i : v) t += i.label.empty() ? Gap : Row;
    return t;
  }
  static double widthOf(const vector<MenuItem>& v) {
    cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_A8, 1, 1);
    cairo_t* cr = cairo_create(s);
    Canvas c(cr);
    double m = 130;
    for (auto& i : v) { m = std::max(m, c.textWidth(i.label) + (i.keys.empty() ? 0 : c.textWidth(i.keys) + 28)); }
    cairo_destroy(cr);
    cairo_surface_destroy(s);
    return std::min(460.0, m + 54);
  }
  Menu(int x, int y, vector<MenuItem> v) : View("menu", widthOf(v), heightOf(v), Popup, x, y), items(std::move(v)) {}
  void closeRequest() override { finish(nullptr); }
  void finish(std::function<void()> f) {
    hide();
    if (closed) closed();
    App::get().later([this, f] { delete this; if (f) f(); });
  }
  int at(double y) {
    double p = Pad;
    for (size_t i = 0; i < items.size(); i++) {
      double n = items[i].label.empty() ? Gap : Row;
      if (y >= p && y < p + n) return items[i].label.empty() || !items[i].enabled ? -1 : int(i);
      p += n;
    }
    return -1;
  }
  void paint(Canvas& c) override {
    const Theme& t = theme();
    c.glass({0, 0, w, h}, 13, Glass::Panel, true);
    double y = Pad;
    for (size_t i = 0; i < items.size(); i++) {
      if (items[i].label.empty()) { c.fill({16, y + Gap / 2, w - 32, 1}, t.hair); y += Gap; continue; }
      bool on = int(i) == cursor;
      if (on) c.fill({Pad, y, w - 2 * Pad, Row}, t.accent, 8);
      Color ink = on ? t.onAccent : t.glassInk, sub = on ? rgb(0xFFFFFF, 0.8) : t.glassDim;
      if (!items[i].enabled) ink.a = sub.a = 0.30;
      if (items[i].checked) c.icon("check", {13, y + 7, 13, 13}, ink);
      c.text(items[i].label, {32, y, w - 46, Row}, ink);
      c.text(items[i].keys, {32, y, w - 48, Row}, sub, {12.5, false, false, false, 1});
      y += Row;
    }
  }
  void mouse(const Mouse& m) override {
    bool in = Rect{0, 0, w, h}.has(m.x, m.y);
    if (!visible) return;
    if (!in && steer && m.type != Mouse::Wheel && steer(m)) return finish(nullptr);
    if (m.type == Mouse::Move) { cursor = in ? at(m.y) : -1; armed = true; }
    else if (m.type == Mouse::Press && !in) finish(nullptr);
    else if (m.type == Mouse::Press) armed = true;
    else if (m.type == Mouse::Release && in && armed && at(m.y) >= 0) finish(items[at(m.y)].action);
  }
  bool key(const Key& k) override {
    int n = int(items.size());
    if (k.sym == XK_Escape) finish(nullptr);
    else if (k.sym == XK_Return && cursor >= 0) finish(items[cursor].action);
    else if (k.sym == XK_Down || k.sym == XK_Up) {
      int d = k.sym == XK_Down ? 1 : -1;
      for (int i = 0; i < n; i++) {
        cursor = cursor < 0 ? (d > 0 ? 0 : n - 1) : (cursor + d + n) % n;
        if (!items[cursor].label.empty() && items[cursor].enabled) break;
      }
    }
    return true;
  }
};
}  // namespace

void App::closePopups() {
  vector<View*> open;
  for (auto& [id, v] : windows) if (v->kind == View::Popup && v->visible) open.push_back(v);
  for (auto v : open) v->closeRequest();
}
void App::menu(int x, int y, vector<MenuItem> items, std::function<bool(const Mouse&)> steer, std::function<void()> closed) {
  int mw = px(Menu::widthOf(items)), mh = px(Menu::heightOf(items));
  for (auto& s : screens())
    if (x >= s.x && x < s.x + s.w && y >= s.y && y < s.y + s.h) {
      if (x + mw > s.x + s.w) x = std::max(s.x, x - mw);
      if (y + mh > s.y + s.h) y = std::max(s.y, y - mh);
      break;
    }
  Menu* m = new Menu(x, y, std::move(items));
  m->steer = std::move(steer);
  m->closed = std::move(closed);
  m->show();
  m->grabInput();
}

}  // namespace perch
