// perch-play: plays films and music. libmpv decodes; the window and its controls are ours.
#include "dialog.h"
#include <X11/XF86keysym.h>
#include <X11/extensions/scrnsaver.h>
#include <clocale>
#include <cmath>
#include <cstring>
#include <epoxy/gl.h>
#include <epoxy/egl.h>
#include <fcntl.h>
#include <glib.h>
#include <mpv/client.h>
#include <mpv/render_gl.h>
#include <unistd.h>

using namespace perch;

namespace {
App& app = App::get();
string baseName(const string& p) { return p.substr(p.rfind('/') + 1); }
string clockText(double s) {
  if (!(s >= 0)) return "0:00";
  int t = int(s);
  char b[32];
  if (t >= 3600) snprintf(b, sizeof b, "%d:%02d:%02d", t / 3600, t / 60 % 60, t % 60); else snprintf(b, sizeof b, "%d:%02d", t / 60, t % 60);
  return b;
}
void* glProc(void*, const char* n) { return reinterpret_cast<void*>(eglGetProcAddress(n)); }
void poke(void* fd) { char c = 1; if (write(int(reinterpret_cast<intptr_t>(fd)), &c, 1) < 0) {} }

class Player;
class Overlay : public View {  // the controls floating over a full-screen film
 public:
  Player* p;
  explicit Overlay(Player* o) : View("controls", 640, 84, Popup), p(o) {}
  void paint(Canvas& c) override;
  bool key(const Key& k) override;
  void closeRequest() override {}
};

class Player : public View {
 public:
  static constexpr double Controls = 76;
  mpv_handle* mpv = nullptr;
  mpv_render_context* render = nullptr;
  XWindow screen = 0;  // the child window the film is drawn on
  EGLDisplay ed = EGL_NO_DISPLAY;
  EGLContext ec = EGL_NO_CONTEXT;
  EGLSurface es = EGL_NO_SURFACE;
  bool soft = false, shown = false;
  int wake[2], frames[2];

  vector<string> list;
  int at = -1;
  bool full = false, side = false, awake = false;
  double pos = 0, length = 0, volume = 100, speed = 1, sideScroll = 0, drawn = -1;
  bool paused = false, muted = false, idle = true, loop = false;
  string title, artist, album, error;
  struct Track { int id; string type, name; bool on; };
  vector<Track> tracks;
  bool video = false;
  int filmW = 0, filmH = 0;
  Rect area;
  Dialog dialog;
  Chooser chooser;
  std::unique_ptr<Overlay> over;
  int hider = 0;
  Cursor none = 0;
  bool resizedOnce = false;

  explicit Player(vector<string> files) : View("Media Player", 860, 560) {
    if (pipe2(wake, O_NONBLOCK | O_CLOEXEC) || pipe2(frames, O_NONBLOCK | O_CLOEXEC)) {}
    setlocale(LC_NUMERIC, "C");  // libmpv insists
    mpv = mpv_create();
    auto opt = [&](const char* k, const char* v) { mpv_set_option_string(mpv, k, v); };
    for (auto [k, v] : std::initializer_list<std::pair<const char*, const char*>>{{"config", "no"}, {"vo", "libmpv"}, {"hwdec", "auto-safe"}, {"ytdl", "no"}, {"load-scripts", "no"}, {"osc", "no"}, {"osd-level", "0"}, {"input-default-bindings", "no"}, {"input-vo-keyboard", "no"}, {"keep-open", "yes"}, {"idle", "yes"}, {"sub-auto", "fuzzy"}, {"audio-client-name", "Media Player"}, {"sub-font", "Inter"}, {"volume-max", "100"}, {"audio-display", "embedded-first"}, {"audio-fallback-to-null", "yes"}, {"cover-art-auto", "exact"}, {"demuxer-max-bytes", "48MiB"}, {"demuxer-max-back-bytes", "12MiB"}}) opt(k, v);
    volume = std::clamp(config::getInt("playvolume", 100), 0, 100);
    makeScreen();
    if (soft) opt("profile", "fast");
    if (mpv_initialize(mpv) < 0) error = "The player could not start";
    mpv_set_property(mpv, "volume", MPV_FORMAT_DOUBLE, &volume);
    startRender();
    mpv_observe_property(mpv, 0, "time-pos", MPV_FORMAT_DOUBLE);
    mpv_observe_property(mpv, 0, "duration", MPV_FORMAT_DOUBLE);
    mpv_observe_property(mpv, 0, "pause", MPV_FORMAT_FLAG);
    mpv_observe_property(mpv, 0, "eof-reached", MPV_FORMAT_FLAG);
    mpv_observe_property(mpv, 0, "idle-active", MPV_FORMAT_FLAG);
    mpv_observe_property(mpv, 0, "track-list", MPV_FORMAT_NODE);
    mpv_observe_property(mpv, 0, "metadata", MPV_FORMAT_NODE);
    mpv_observe_property(mpv, 0, "dwidth", MPV_FORMAT_INT64);
    mpv_set_wakeup_callback(mpv, poke, reinterpret_cast<void*>(intptr_t(wake[1])));
    app.watch(wake[0], [this] { drain(wake[0]); events(); });
    app.watch(frames[0], [this] { drain(frames[0]); if (render && (mpv_render_context_update(render) & MPV_RENDER_UPDATE_FRAME)) draw(); });
    over = std::make_unique<Overlay>(this);
    if (!files.empty()) openList(files);
    show();
  }
  ~Player() override {
    keepAwake(false);
    if (int(volume) != config::getInt("playvolume", 100)) config::set("playvolume", std::to_string(int(volume)));
    if (render) mpv_render_context_free(render);
    if (mpv) mpv_terminate_destroy(mpv);
  }
  static void drain(int fd) { char b[256]; while (read(fd, b, sizeof b) > 0) {} }
  template <class... A> void run(A... a) { const char* v[] = {a..., nullptr}; mpv_command_async(mpv, 0, v); }

  // ---- the surface the film appears on

  void makeScreen() {
    XSetWindowAttributes at{};
    at.colormap = app.argbMap;
    at.background_pixel = 0xFF000000;
    at.border_pixel = 0;
    screen = XCreateWindow(app.dpy, xid, 0, 0, 16, 16, 0, 32, InputOutput, app.argb, CWColormap | CWBackPixel | CWBorderPixel, &at);
    soft = true;
    const char* no = getenv("PERCH_NO_GL");
    if (no && *no) return;
    ed = eglGetPlatformDisplayEXT(EGL_PLATFORM_X11_EXT, app.dpy, nullptr);
    EGLint a, b, n = 0;
    if (!ed || !eglInitialize(ed, &a, &b)) return;
    EGLConfig all[200], use = nullptr;
    const EGLint want[] = {EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_RED_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    eglChooseConfig(ed, want, all, 200, &n);
    for (int i = 0; i < n && !use; i++) { EGLint id = 0; eglGetConfigAttrib(ed, all[i], EGL_NATIVE_VISUAL_ID, &id); if (VisualID(id) == XVisualIDFromVisual(app.argb)) use = all[i]; }
    if (!use) return;
    eglBindAPI(EGL_OPENGL_ES_API);
    for (EGLint v : {3, 2}) { const EGLint ca[] = {EGL_CONTEXT_CLIENT_VERSION, v, EGL_NONE}; ec = eglCreateContext(ed, use, EGL_NO_CONTEXT, ca); if (ec) break; }
    es = ec ? eglCreateWindowSurface(ed, use, screen, nullptr) : EGL_NO_SURFACE;
    if (!es || !eglMakeCurrent(ed, es, es, ec)) return;
    eglSwapInterval(ed, 0);  // the compositor keeps the pace
    const char* r = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
    soft = !r || (!getenv("PERCH_FORCE_GL") && strstr(r, "llvmpipe")) || strstr(r, "softpipe");  // without a graphics chip plain copying is quicker
    if (soft) { eglMakeCurrent(ed, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT); eglDestroySurface(ed, es); eglDestroyContext(ed, ec); }
  }
  void startRender() {
    if (!mpv) return;
    mpv_opengl_init_params gl{glProc, nullptr};
    if (!soft) {
      mpv_render_param p[] = {{MPV_RENDER_PARAM_API_TYPE, const_cast<char*>(MPV_RENDER_API_TYPE_OPENGL)}, {MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &gl}, {MPV_RENDER_PARAM_X11_DISPLAY, app.dpy}, {MPV_RENDER_PARAM_INVALID, nullptr}};
      if (mpv_render_context_create(&render, mpv, p) < 0) { render = nullptr; soft = true; eglMakeCurrent(ed, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT); eglDestroySurface(ed, es); }
    }
    if (soft) {
      mpv_render_param p[] = {{MPV_RENDER_PARAM_API_TYPE, const_cast<char*>(MPV_RENDER_API_TYPE_SW)}, {MPV_RENDER_PARAM_INVALID, nullptr}};
      if (mpv_render_context_create(&render, mpv, p) < 0) { render = nullptr; error = "Films cannot be shown on this computer"; }
    }
    if (render) mpv_render_context_set_update_callback(render, poke, reinterpret_cast<void*>(intptr_t(frames[1])));
  }
  vector<unsigned> pixels;
  int sw = 0, sh = 0;
  void draw() {
    if (!render || !shown || sw < 1 || sh < 1) return;
    int nowait = 0;
    if (soft) {
      pixels.resize(size_t(sw) * sh);
      int size[] = {sw, sh};
      size_t stride = size_t(sw) * 4;
      mpv_render_param p[] = {{MPV_RENDER_PARAM_SW_SIZE, size}, {MPV_RENDER_PARAM_SW_FORMAT, const_cast<char*>("bgr0")}, {MPV_RENDER_PARAM_SW_STRIDE, &stride}, {MPV_RENDER_PARAM_SW_POINTER, pixels.data()}, {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &nowait}, {MPV_RENDER_PARAM_INVALID, nullptr}};
      if (mpv_render_context_render(render, p) < 0) return;
      for (auto& x : pixels) x |= 0xFF000000u;
      XImage* i = XCreateImage(app.dpy, app.argb, 32, ZPixmap, 0, reinterpret_cast<char*>(pixels.data()), unsigned(sw), unsigned(sh), 32, int(stride));
      GC gc = XCreateGC(app.dpy, screen, 0, nullptr);
      XPutImage(app.dpy, screen, gc, i, 0, 0, 0, 0, unsigned(sw), unsigned(sh));
      XFreeGC(app.dpy, gc);
      i->data = nullptr;
      XDestroyImage(i);
      XFlush(app.dpy);
    } else {
      mpv_opengl_fbo fbo{0, sw, sh, 0};
      int flip = 1;
      mpv_render_param p[] = {{MPV_RENDER_PARAM_OPENGL_FBO, &fbo}, {MPV_RENDER_PARAM_FLIP_Y, &flip}, {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &nowait}, {MPV_RENDER_PARAM_INVALID, nullptr}};
      mpv_render_context_render(render, p);
      glBindFramebuffer(GL_FRAMEBUFFER, 0);  // the window itself must stay opaque
      glDisable(GL_SCISSOR_TEST);
      glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_TRUE);
      glClearColor(0, 0, 0, 1);
      glClear(GL_COLOR_BUFFER_BIT);
      glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
      eglSwapBuffers(ed, es);
      if (getenv("PERCH_FORCE_GL")) XSync(app.dpy, False);  // software swaps race with the next frame
      mpv_render_context_report_swap(render);
    }
  }
  void place() {  // the child window follows the area kept for it
    int x = app.px(area.x), y = app.px(area.y), W = std::max(1, app.px(area.x + area.w) - x), H = std::max(1, app.px(area.y + area.h) - y);
    bool want = video && !dialog.open && !chooser.open;
    bool moved = W != sw || H != sh;
    XMoveResizeWindow(app.dpy, screen, x, y, unsigned(W), unsigned(H));
    sw = W; sh = H;
    if (want && !shown) { XMapWindow(app.dpy, screen); XFlush(app.dpy); }
    if (!want && shown) XUnmapWindow(app.dpy, screen);
    bool first = want && !shown;
    shown = want;
    if (first || moved) draw();
  }

  // ---- what plays

  void openList(vector<string> files) {
    list.clear();
    for (auto& f : files) { char r[4096]; list.push_back(f.find("://") == string::npos && realpath(f.c_str(), r) ? r : f); }
    at = 0;
    if (list.size() == 1 && list[0][0] == '/') {  // the rest of the folder follows
      string dir = list[0].substr(0, list[0].rfind('/') + 1), kind = fileIcon(list[0], false), me = list[0];
      vector<string> all;
      if (kind == "doc:music" || kind == "doc:video") if (DIR* d = opendir(dir.c_str())) {
        while (dirent* e = readdir(d)) if (e->d_name[0] != '.' && fileIcon(e->d_name, false) == kind) all.push_back(dir + e->d_name);
        closedir(d);
      }
      std::sort(all.begin(), all.end(), [](auto& a, auto& b) { return lower(a) < lower(b); });
      auto i = std::find(all.begin(), all.end(), me);
      if (i != all.end()) { at = int(i - all.begin()); list = all; }
    }
    start();
  }
  void start() {
    if (at < 0 || at >= int(list.size())) return;
    error = title = artist = album = "";
    pos = length = 0;
    tracks.clear();
    title = baseName(list[at]);
    int on = 0;
    mpv_set_property_async(mpv, 0, "pause", MPV_FORMAT_FLAG, &on);
    run("loadfile", list[at].c_str());
    setTitle(title);
    redraw();
  }
  void skip(int d) {
    if (d < 0 && pos > 4) { seek(0); return; }
    if (at + d < 0 || at + d >= int(list.size())) return;
    at += d;
    start();
  }
  void playPause() {
    if (idle) { if (at >= 0) start(); else openFile(); return; }
    if (ended) { seek(0); if (!paused) return; }
    run("cycle", "pause");
  }
  bool ended = false;
  void seek(double to, bool exact = true) {
    pos = std::clamp(to, 0.0, std::max(0.0, length));
    char b[32];
    snprintf(b, sizeof b, "%.3f", pos);
    run("seek", b, exact ? "absolute+exact" : "absolute+keyframes");
    redraw();
  }
  void setVolume(double v) {
    volume = std::clamp(v, 0.0, 100.0);
    mpv_set_property_async(mpv, 0, "volume", MPV_FORMAT_DOUBLE, &volume);
    if (muted) mute();
    redraw();
  }
  void mute() { muted = !muted; int f = muted; mpv_set_property_async(mpv, 0, "mute", MPV_FORMAT_FLAG, &f); redraw(); }
  void setSpeed(double s) { speed = s; mpv_set_property_async(mpv, 0, "speed", MPV_FORMAT_DOUBLE, &speed); }
  void choose(const char* what, int id) { string n = id < 0 ? "no" : std::to_string(id); mpv_set_property_string(mpv, what, n.c_str()); }

  static string mapText(const mpv_node& n, const char* key) {
    if (n.format == MPV_FORMAT_NODE_MAP) for (int i = 0; i < n.u.list->num; i++)
      if (!strcasecmp(n.u.list->keys[i], key)) { auto& v = n.u.list->values[i]; if (v.format == MPV_FORMAT_STRING) return v.u.string; if (v.format == MPV_FORMAT_INT64) return std::to_string(v.u.int64); if (v.format == MPV_FORMAT_FLAG) return v.u.flag ? "yes" : "no"; }
    return "";
  }
  void events() {
    while (mpv) {
      mpv_event* e = mpv_wait_event(mpv, 0);
      if (e->event_id == MPV_EVENT_NONE) break;
      if (e->event_id == MPV_EVENT_END_FILE) {
        auto* f = static_cast<mpv_event_end_file*>(e->data);
        if (f->reason == MPV_END_FILE_REASON_ERROR) { error = f->error == MPV_ERROR_UNKNOWN_FORMAT || f->error == MPV_ERROR_NOTHING_TO_PLAY ? "This file has nothing that can be played" : "This file cannot be opened"; video = false; redraw(); }
      }
      if (e->event_id == MPV_EVENT_PROPERTY_CHANGE) property(*static_cast<mpv_event_property*>(e->data));
    }
  }
  void property(mpv_event_property& p) {
    string n = p.name;
    bool has = p.format != MPV_FORMAT_NONE;
    if (n == "time-pos") {  // drawn only when the text or the line would move
      if (!has) return;
      pos = *static_cast<double*>(p.data);
      double step = length > 0 ? std::min(1.0, length / 600) : 1;
      if (std::abs(pos - drawn) < std::max(0.25, step) && int(pos) == int(drawn)) return;
      drawn = pos;
      if (full) { if (over->visible) over->redraw(); return; }
    } else if (n == "duration") length = has ? *static_cast<double*>(p.data) : 0;
    else if (n == "pause") paused = has && *static_cast<int*>(p.data);
    else if (n == "idle-active") idle = has && *static_cast<int*>(p.data);
    else if (n == "eof-reached") {
      ended = has && *static_cast<int*>(p.data);
      if (ended) { if (loop) { seek(0); int f = 0; mpv_set_property_async(mpv, 0, "pause", MPV_FORMAT_FLAG, &f); } else if (at + 1 < int(list.size())) { at++; start(); } }
    } else if (n == "dwidth") { if (has) sizeToFilm(); }
    else if (n == "metadata" && has) {
      auto& m = *static_cast<mpv_node*>(p.data);
      string t = mapText(m, "title");
      artist = mapText(m, "artist"); album = mapText(m, "album");
      if (t.empty()) t = mapText(m, "icy-title");
      if (!t.empty()) { title = t; setTitle(t); }
    } else if (n == "track-list" && has) {
      tracks.clear();
      video = false;
      auto& l = *static_cast<mpv_node*>(p.data);
      if (l.format == MPV_FORMAT_NODE_ARRAY) for (int i = 0; i < l.u.list->num; i++) {
        auto& t = l.u.list->values[i];
        Track k{atoi(mapText(t, "id").c_str()), mapText(t, "type"), mapText(t, "title"), mapText(t, "selected") == "yes"};
        string lang = mapText(t, "lang");
        if (k.name.empty()) k.name = lang.empty() ? "Track " + std::to_string(k.id) : lang; else if (!lang.empty()) k.name += " (" + lang + ")";
        if (k.type == "video") video = true;
        tracks.push_back(k);
      }
    }
    keepAwake(video && !paused && !idle && !ended && !cover());
    if (full && over->visible) over->redraw();
    redraw();
  }
  bool cover() const { return at >= 0 && fileIcon(list[at], false) == "doc:music"; }
  void sizeToFilm() {
    int64_t W = 0, H = 0;
    mpv_get_property(mpv, "dwidth", MPV_FORMAT_INT64, &W);
    mpv_get_property(mpv, "dheight", MPV_FORMAT_INT64, &H);
    filmW = int(W); filmH = int(H);
    if (resizedOnce || W < 1 || H < 1 || cover()) return;
    resizedOnce = true;
    auto s = app.screens()[0];
    double most = std::min(s.w * 0.8 / W, (s.h * 0.8 - app.px(BarH + Controls)) / H), k = std::min(app.scale, most);
    int nw = std::max(app.px(520), int(W * k)), nh = std::max(app.px(160), int(H * k * nw / std::max(1.0, W * k)));
    if (nw > W * k) nh = int(std::max<double>(app.px(200), H * k));
    XResizeWindow(app.dpy, xid, unsigned(nw), unsigned(nh + app.px(BarH + Controls)));
  }
  int waker = 0;
  void keepAwake(bool on) {
    int a, b;
    if (on == awake || !XScreenSaverQueryExtension(app.dpy, &a, &b)) return;
    awake = on;
    XScreenSaverSuspend(app.dpy, on);
    XFlush(app.dpy);
  }

  // ---- actions

  void openFile() {
    string dir = at >= 0 && list[at][0] == '/' ? list[at].substr(0, list[at].rfind('/')) : home() + "/Videos";
    if (full) fullscreen();
    chooser.start(this, false, dir, "", [this](string p) { openList({p}); });
    redraw();
  }
  void openAddress() {
    if (full) fullscreen();
    dialog.prompt(this, "Play an address from the internet", "https://", "Play", [this](string u) { u = trim(u); if (u.rfind("http://", 0) == 0 || u.rfind("https://", 0) == 0 || u.rfind("rtsp://", 0) == 0) openList({u}); });
    dialog.input.set("https://");
  }
  void fullscreen() {
    full = !full;
    tell("_NET_WM_STATE", full, long(app.atom("_NET_WM_STATE_FULLSCREEN")));
    if (full) wakeOverlay(); else { over->hide(); pointer(true); if (hider) app.cancel(hider); hider = 0; }
    redraw();
  }
  void pointer(bool on) {
    if (!none) { Pixmap p = XCreateBitmapFromData(app.dpy, xid, "\0", 1, 1); XColor k{}; none = XCreatePixmapCursor(app.dpy, p, p, &k, &k, 0, 0); XFreePixmap(app.dpy, p); }
    if (on) XUndefineCursor(app.dpy, screen); else XDefineCursor(app.dpy, screen, none);
  }
  int restX = -1, restY = -1;
  void placeOverlay() {
    double W = std::min(680.0, pw / app.scale - 40);
    XWindow ch;
    int x = px, y = py;
    XTranslateCoordinates(app.dpy, xid, app.root, 0, 0, &x, &y, &ch);
    over->moveResize(x + (pw - app.px(W)) / 2, y + ph - app.px(84 + 34), app.px(W), app.px(84));
  }
  void resized() override { if (full && over->visible) placeOverlay(); }
  void wakeOverlay() {
    if (!full) return;
    pointer(true);
    if (!over->visible) { placeOverlay(); over->show(); }
    if (hider) app.cancel(hider);
    hider = app.timer(2600, [this] {
      hider = 0;
      if (over->mouseIn || paused || !video) { if (full) hider = app.timer(1000, [this] { hider = 0; wakeOverlay(); }); return; }
      over->hide();
      pointer(false);
    });
  }
  vector<AppMenu> menus() override {
    if (dialog.open || chooser.open) return {};
    bool any = !idle;
    AppMenu a{"Audio", {{"Mute", [this] { mute(); }, true, muted, "M"}, {"Louder", [this] { setVolume(volume + 5); }, true, false, "Up"}, {"Quieter", [this] { setVolume(volume - 5); }, true, false, "Down"}}};
    AppMenu s{"Subtitles", {}};
    bool none = true;
    for (auto& t : tracks) if (t.type == "sub" && t.on) none = false;
    s.items.push_back({"Off", [this] { choose("sid", -1); }, any, none});
    int voices = 0;
    for (auto& t : tracks) voices += t.type == "audio";
    if (voices > 1) a.items.push_back({"", nullptr});
    for (auto& t : tracks) {
      if (t.type == "audio" && voices > 1) a.items.push_back({t.name, [this, id = t.id] { choose("aid", id); }, true, t.on});
      if (t.type == "sub") s.items.push_back({t.name, [this, id = t.id] { choose("sid", id); }, true, t.on});
    }
    s.items.push_back({"", nullptr});
    s.items.push_back({"Add From File…", [this] { chooser.start(this, false, at >= 0 ? list[at].substr(0, list[at].rfind('/')) : home(), "", [this](string p) { run("sub-add", p.c_str()); }); }, any});
    AppMenu p{"Playback", {{paused || idle ? "Play" : "Pause", [this] { playPause(); }, true, false, "Space"}, {"Next", [this] { skip(1); }, at + 1 < int(list.size()), false, "N"}, {"Previous", [this] { skip(-1); }, at > 0, false, "P"}, {"Repeat This One", [this] { loop = !loop; }, true, loop}, {"", nullptr}}};
    for (double v : {0.5, 0.75, 1.0, 1.25, 1.5, 2.0}) { char b[24]; snprintf(b, sizeof b, v == 1 ? "Normal Speed" : "%g × Speed", v); p.items.push_back({b, [this, v] { setSpeed(v); redraw(); }, true, speed == v}); }
    return {{"File", {{"Open…", [this] { openFile(); }, true, false, "Ctrl O"}, {"Open Address…", [this] { openAddress(); }}, {"", nullptr}, {"Close Window", [] { app.quit(); }, true, false, "Ctrl W"}}}, p, a, s,
            {"View", {{"Full Screen", [this] { fullscreen(); }, video, full, "F"}, {"Up Next", [this] { side = !side; }, true, side}}}};
  }
  bool key(const Key& k) override {
    if (dialog.key(this, k) || chooser.key(this, k)) return true;
    KeySym s = k.sym >= XK_A && k.sym <= XK_Z ? k.sym + 32 : k.sym;
    if (k.ctrl) { if (s == XK_o) openFile(); else if (s == XK_w || s == XK_q) app.quit(); else return false; return true; }
    switch (s) {
      case XK_space: case XK_k: case XF86XK_AudioPlay: case XF86XK_AudioPause: playPause(); break;
      case XK_Left: seek(pos - (k.shift ? 60 : 5)); break;
      case XK_Right: seek(pos + (k.shift ? 60 : 5)); break;
      case XK_Up: setVolume(volume + 5); break;
      case XK_Down: setVolume(volume - 5); break;
      case XK_m: mute(); break;
      case XK_n: case XF86XK_AudioNext: skip(1); break;
      case XK_p: case XF86XK_AudioPrev: skip(-1); break;
      case XK_f: case XK_F11: if (video || full) fullscreen(); break;
      case XK_Escape: if (full) fullscreen(); break;
      case XK_period: run("frame-step"); break;
      case XK_s: run("cycle", "sid"); break;
      default: return false;
    }
    wakeOverlay();
    return true;
  }
  void mouse(const Mouse& m) override {
    if (m.type == Mouse::Move && full && (m.rootX != restX || m.rootY != restY)) { restX = m.rootX; restY = m.rootY; wakeOverlay(); }
    if (m.type == Mouse::Wheel && !chooser.open && (!side || m.x < area.x + area.w)) { setVolume(volume - m.wheel * 5); wakeOverlay(); }
  }

  // ---- painting

  // The same controls sit under the film and float over it in full screen
  void controls(View* v, Canvas& c, Rect r, bool glass) {
    const Theme& t = theme();
    Color ink = glass ? t.glassInk : t.ink, dim = glass ? t.glassDim : t.dim;
    double x = r.x + 18, W = r.w - 36, y = r.y + 10;
    c.text(clockText(pos), {x, y, 56, 18}, dim, {11.5});
    c.text(length > 0 ? "-" + clockText(length - pos) : "", {x + W - 56, y, 56, 18}, dim, {11.5, false, false, false, 1});
    Rect bar{x + 58, y, W - 116, 18};
    double f = length > 0 ? std::clamp(pos / length, 0.0, 1.0) : 0;
    bool hot = v->hovering(bar) || v->pressing(bar);
    double th = hot ? 7 : 5;
    c.fill({bar.x, bar.y + 9 - th / 2, bar.w, th}, Color{ink.r, ink.g, ink.b, 0.16}, th / 2);
    if (f > 0) c.fill({bar.x, bar.y + 9 - th / 2, std::max(th, bar.w * f), th}, t.accent, th / 2);
    if (hot && length > 0) c.fill({bar.x + bar.w * f - 6, bar.y + 3, 12, 12}, rgb(0xFFFFFF), 6);
    auto go = [this, bar, v](const Mouse& m) { if (length > 0) { seek((m.x - bar.x) / bar.w * length, !m.drag); v->redraw(); } };
    v->zone(c, bar, go, go);
    double cy = y + 22, mid = r.x + r.w / 2;
    auto big = [&](Rect b, const char* icon, std::function<void()> act, bool ok) {
      if (ok && v->hovering(b)) c.fill(b, Color{ink.r, ink.g, ink.b, 0.10}, b.h / 2);
      c.icon(icon, b.inset(b.w * 0.22), ok ? ink : Color{ink.r, ink.g, ink.b, 0.3});
      if (ok) v->zone(c, b, [act](const Mouse&) { act(); });
    };
    big({mid - 19, cy, 38, 38}, paused || idle || ended ? "play" : "pause", [this] { playPause(); }, true);
    big({mid - 64, cy + 3, 32, 32}, "previous", [this] { skip(-1); }, at > 0 || pos > 4);
    big({mid + 32, cy + 3, 32, 32}, "next", [this] { skip(1); }, at + 1 < int(list.size()));
    big({x - 6, cy + 4, 30, 30}, muted || volume < 1 ? "mute" : "volume", [this] { mute(); }, true);
    if (W > 380) v->slider(c, {x + 28, cy + 4, 96, 30}, muted ? 0 : volume / 100, [this, v](double k) { setVolume(k * 100); v->redraw(); });
    double rx = x + W + 6;
    if (video) { rx -= 30; big({rx, cy + 4, 30, 30}, "expand", [this] { fullscreen(); }, true); }
    if (!full) { rx -= 34; big({rx, cy + 4, 30, 30}, "list", [this] { side = !side; }, true); }
    bool subs = false;
    for (auto& k : tracks) subs |= k.type == "sub";
    if (subs) { rx -= 34; big({rx, cy + 4, 30, 30}, "captions", [this] { run("cycle", "sid"); }, true); }
  }
  void paint(Canvas& c) override {
    const Theme& t = theme();
    drawn = pos;
    if (full) { area = {0, 0, w, h}; c.fill(area, rgb(0x000000)); place(); clicks(c); return; }
    double sidew = side ? std::min(250.0, w * 0.4) : 0;
    area = {0, BarH, w - sidew, std::max(1.0, h - BarH - Controls)};
    c.fill({0, 0, w, h}, t.surface);
    titlebar(c, {0, 0, w, BarH});
    string sub = artist.empty() ? album : album.empty() ? artist : artist + " – " + album;
    double used = c.text(title.empty() ? "Media Player" : title, {LightsW + 8, 0, w - LightsW - 60, BarH}, t.ink, {14.5, true});
    if (!sub.empty() && video) c.text(sub, {LightsW + 20 + used, 0, std::max(1.0, w - LightsW - used - 80), BarH}, t.dim, {12.5});
    iconButton(c, {w - 44, 11, 30, 30}, "folder", [this] { openFile(); });
    place();
    if (!video) {
      c.gradient(area, 0, mix(t.surface, t.accent, 0.10), mix(t.surface, t.accent, 0.02));
      double s = std::clamp(area.h * 0.42, 60.0, 190.0), y = area.y + (area.h - s - 74) / 2;
      Rect b{area.x + (area.w - s) / 2, y, s, s};
      drawAppIcon(c, "perch-play", "Media Player", b);
      string line = !error.empty() ? error : title.empty() ? "Open a film or a song" : title;
      c.text(line, {area.x + 24, y + s + 12, area.w - 48, 28}, !error.empty() ? t.warn : t.ink, {17, true, false, false, 0});
      c.text(sub, {area.x + 24, y + s + 40, area.w - 48, 22}, t.dim, {13.5, false, false, false, 0});
      if (list.empty()) button(c, {area.x + area.w / 2 - 60, y + s + 46, 120, 32}, "Open…", [this] { openFile(); }, Primary);
    } else c.fill(area, rgb(0x000000));
    clicks(c);
    if (side) {
      Rect r{w - sidew, BarH, sidew, area.h};
      c.fill(r, mix(t.bg, t.ink, 0.03));
      c.fill({r.x, r.y, 1, r.h}, t.hair);
      c.text("Up Next", {r.x + 16, r.y + 8, sidew - 30, 26}, t.dim, {12, true});
      Rect l{r.x + 8, r.y + 38, sidew - 10, r.h - 42};
      c.clip(l);
      for (size_t i = 0; i < list.size(); i++) {
        Rect q{l.x, l.y + i * 32.0 - sideScroll, l.w - 10, 32};
        if (q.y + 32 < l.y || q.y > l.y + l.h) continue;
        Color ink = row(c, q, int(i) == at);
        c.text(baseName(list[i]), {q.x + 12, q.y, q.w - 20, 32}, ink, {12.5});
        zone(c, q, [this, i](const Mouse& m) { if (m.clicks > 1 || int(i) != at) { at = int(i); start(); } });
      }
      c.unclip();
      scrollbar(c, l, sideScroll, list.size() * 32.0);
    }
    c.fill({0, h - Controls, w, 1}, t.hair);
    controls(this, c, {0, h - Controls, w, Controls}, false);
    chooser.paint(this, c);
    dialog.paint(this, c);
  }
  void clicks(Canvas& c) {
    zone(c, area, [this](const Mouse& m) {
      if (m.button == 3) { auto v = menus(); vector<MenuItem> all; for (size_t i = 1; i < v.size() && i < 4; i++) { if (i > 1) all.push_back({"", nullptr}); for (auto& k : v[i].items) if (i != 1 || all.size() < 4) all.push_back(k); } all.push_back({"", nullptr}); all.push_back({"Full Screen", [this] { fullscreen(); }, video, full}); app.menu(m.rootX, m.rootY, all); return; }
      if (m.button != 1 || !video) return;
      if (m.clicks == 2) fullscreen();
      else if (full) wakeOverlay();
    });
  }

};
void Overlay::paint(Canvas& c) {
  c.glass({0, 0, w, h}, 24, Glass::Panel, true);
  p->controls(this, c, {4, 2, w - 8, h - 6}, true);
}
bool Overlay::key(const Key& k) { return p->key(k); }
}  // namespace

int main(int argc, char** argv) {
  if (!app.open("perch-play")) return 1;
  vector<string> files;
  for (int i = 1; i < argc; i++) {
    string p = argv[i];
    if (p.rfind("file://", 0) == 0) if (char* f = g_filename_from_uri(p.c_str(), nullptr, nullptr)) { p = f; g_free(f); }
    files.push_back(p);
  }
  Player v(files);
  return app.run();
}
