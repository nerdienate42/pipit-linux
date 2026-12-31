#include "compositor.h"
#include <X11/Xatom.h>
#include <X11/extensions/Xcomposite.h>
#include <X11/extensions/shape.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <ctime>
#include <epoxy/gl.h>
#include <epoxy/glx.h>

using namespace perch;

namespace {
App& app = App::get();
Display* dpy;
GLXContext ctx;
::Window out;
int resizing = 0;
GLXFBConfig pixmapConfig[2];  // [0] opaque, [1] with alpha
bool haveConfig[2], yInverted[2];
GLuint sceneTex, sceneFbo, beforeTex, beforeFbo, blurTex[4], blurFbo[4], wallTex, wallFbo;
GLuint content, shadow, glass, down, up, copy;

long long nowMs() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000LL + t.tv_nsec / 1000000; }

const char* vertexShader = R"(#version 120
attribute vec2 pos; uniform vec2 size; varying vec2 p;
void main() { p = pos; gl_Position = vec4(pos.x / size.x * 2.0 - 1.0, 1.0 - pos.y / size.y * 2.0, 0.0, 1.0); })";

// Distance to a rounded rectangle, negative inside
#define SDF "float sdf(vec2 q, vec4 r, float rad) { vec2 h = r.zw * 0.5; vec2 d = abs(q - r.xy - h) - h + rad; " \
            "return length(max(d, 0.0)) + min(max(d.x, d.y), 0.0) - rad; }\n"

const char* contentShader = "#version 120\n" R"(
varying vec2 p; uniform sampler2D tex; uniform vec4 rect; uniform vec4 border; uniform vec2 pic;
uniform float radius, opacity, opaque, flip, edge, only;
)" SDF R"(
void main() {
  vec2 uv = (p - rect.xy) / pic;
  if (only > 0.5 && (uv.x > 1.0 || uv.y > 1.0)) discard;
  uv = min(uv, 1.0 - 0.5 / pic);
  if (flip > 0.5) uv.y = 1.0 - uv.y;
  vec4 c = texture2D(tex, uv);
  if (opaque > 0.5) c.a = 1.0;
  float d = sdf(p, rect, radius);
  float m = radius > 0.0 ? clamp(0.5 - d, 0.0, 1.0) : 1.0;
  if (border.a > 0.0) { float b = border.a * clamp(d + edge + 0.5, 0.0, 1.0); c = c * (1.0 - b) + vec4(border.rgb * b, b); }
  gl_FragColor = c * m * opacity;
})";

const char* shadowShader = "#version 120\n" R"(
varying vec2 p; uniform vec4 rect; uniform float radius, sigma, strength, drop;
)" SDF R"(
float falloff(float d, float s) { return 1.0 / (1.0 + exp(clamp(d / s * 1.7, -30.0, 30.0))); }
void main() {
  float outside = clamp(sdf(p, rect, radius) + 0.5, 0.0, 1.0);
  float wide = falloff(sdf(p - vec2(0.0, drop), rect, radius + sigma * 0.6), sigma);
  float tight = falloff(sdf(p - vec2(0.0, drop * 0.08), rect, radius), sigma * 0.10);
  gl_FragColor = vec4(0.0, 0.0, 0.0, (wide * 0.72 + tight * 0.28) * strength * outside);
})";

// The glass itself: blurred backdrop, bent like a lens towards the rim, tinted, with light along the edge
const char* glassShader = "#version 120\n" R"(
varying vec2 p; uniform sampler2D back; uniform vec2 size; uniform vec4 rect, tint, clipRect;
uniform float radius, clipRadius, opacity, lens, bezel, rim, vivid, sheen, px;
uniform vec4 seen;  // the part of the screen that back shows
)" SDF R"(
vec3 look(vec2 q) { q = clamp(q, seen.xy + 1.0, seen.xy + seen.zw - 1.0) - seen.xy; return texture2D(back, vec2(q.x, seen.w - q.y) / seen.zw).rgb; }
void main() {
  float d = sdf(p, rect, radius);
  float m = clamp(0.5 - d, 0.0, 1.0);
  if (clipRadius > 0.0) m *= clamp(0.5 - sdf(p, clipRect, clipRadius), 0.0, 1.0);
  if (m <= 0.0) { gl_FragColor = vec4(0.0); return; }
  vec2 e = vec2(0.75, 0.0);
  vec2 n = vec2(sdf(p + e.xy, rect, radius) - sdf(p - e.xy, rect, radius), sdf(p + e.yx, rect, radius) - sdf(p - e.yx, rect, radius));
  n = length(n) > 0.0001 ? normalize(n) : vec2(0.0);
  vec3 c;
  if (lens > 0.0) {
    float t = clamp(1.0 + d / bezel, 0.0, 1.0);
    float bend = lens * (1.0 - sqrt(max(0.0, 1.0 - t * t)));
    c = vec3(look(p - n * bend * 0.92).r, look(p - n * bend).g, look(p - n * bend * 1.08).b);
  } else c = look(p);
  float l = dot(c, vec3(0.299, 0.587, 0.114));
  c = clamp(mix(vec3(l), c, vivid), 0.0, 1.0);
  c = mix(c, tint.rgb, tint.a);
  c += sheen * (1.0 - (p.y - rect.y) / rect.w);
  if (rim > 0.0) {
    float line = clamp(1.0 - abs(d + px) / px, 0.0, 1.0);
    float halo = exp(d / (px * 5.0)) * 0.22;
    float lit = dot(n, normalize(vec2(-0.55, -0.83)));
    c += rim * (line * (0.22 + 0.78 * pow(abs(lit), 1.6)) + halo * max(lit, 0.0));
  }
  gl_FragColor = vec4(c, 1.0) * m * opacity;
})";

// Dual-filter blur: cheap wide blur by going down and up through smaller copies
const char* downShader = R"(#version 120
varying vec2 p; uniform sampler2D tex; uniform vec2 size, texel, limit;
vec4 at(vec2 o) { return texture2D(tex, clamp(vec2(p.x, size.y - p.y) / size + o * texel, texel * 0.5, limit)); }
void main() { gl_FragColor = (at(vec2(0.0)) * 4.0 + at(vec2(-1.0, -1.0)) + at(vec2(1.0, -1.0)) + at(vec2(-1.0, 1.0)) + at(vec2(1.0, 1.0))) / 8.0; })";
const char* upShader = R"(#version 120
varying vec2 p; uniform sampler2D tex; uniform vec2 size, texel, limit;
vec4 at(vec2 o) { return texture2D(tex, clamp(vec2(p.x, size.y - p.y) / size + o * texel, texel * 0.5, limit)); }
void main() { gl_FragColor = (at(vec2(-1.0, 0.0)) + at(vec2(1.0, 0.0)) + at(vec2(0.0, -1.0)) + at(vec2(0.0, 1.0))
  + 2.0 * (at(vec2(-0.5, 0.5)) + at(vec2(0.5, 0.5)) + at(vec2(0.5, -0.5)) + at(vec2(-0.5, -0.5)))) / 12.0; })";
const char* copyShader = R"(#version 120
varying vec2 p; uniform sampler2D tex; uniform vec2 size; uniform float alpha, gain;
void main() { gl_FragColor = vec4(texture2D(tex, vec2(p.x, size.y - p.y) / size).rgb * gain, 1.0) * alpha; })";

GLuint compile(const char* fs) {
  GLuint prog = glCreateProgram();
  for (auto [type, src] : {std::pair{GL_VERTEX_SHADER, vertexShader}, std::pair{GL_FRAGMENT_SHADER, fs}}) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) { char log[1024]; glGetShaderInfoLog(s, sizeof log, nullptr, log); fprintf(stderr, "perch-wm: shader: %s\n", log); return 0; }
    glAttachShader(prog, s);
  }
  glBindAttribLocation(prog, 0, "pos");
  glLinkProgram(prog);
  GLint ok;
  glGetProgramiv(prog, GL_LINK_STATUS, &ok);
  return ok ? prog : 0;
}
int uni(GLuint prog, const char* n) {
  static std::map<std::pair<GLuint, string>, int> cache;
  auto k = std::make_pair(prog, string(n));
  auto i = cache.find(k);
  return i != cache.end() ? i->second : cache[k] = glGetUniformLocation(prog, n);
}
void set(GLuint p, const char* n, double v) { glUniform1f(uni(p, n), float(v)); }
void set(GLuint p, const char* n, double a, double b) { glUniform2f(uni(p, n), float(a), float(b)); }
void set(GLuint p, const char* n, double a, double b, double c, double d) { glUniform4f(uni(p, n), float(a), float(b), float(c), float(d)); }
void quad(double x, double y, double w, double h) {
  float v[] = {float(x), float(y), float(x + w), float(y), float(x), float(y + h), float(x + w), float(y + h)};
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, v);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}
void dropTarget(GLuint& tex, GLuint& fbo) {  // as large as the screen, so not kept for the next time
  if (tex) glDeleteTextures(1, &tex);
  if (fbo) glDeleteFramebuffers(1, &fbo);
  tex = fbo = 0;
}
void makeTarget(GLuint& tex, GLuint& fbo, int w, int h) {
  if (!tex) { glGenTextures(1, &tex); glGenFramebuffers(1, &fbo); }
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  for (auto f : {GL_TEXTURE_MIN_FILTER, GL_TEXTURE_MAG_FILTER}) glTexParameteri(GL_TEXTURE_2D, f, GL_LINEAR);
  for (auto f : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T}) glTexParameteri(GL_TEXTURE_2D, f, GL_CLAMP_TO_EDGE);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
}
constexpr double MorphTime = 340, NudgeTime = 520;
// Sets off gently and settles slowly: a Bezier curve through (0.26, 0) and (0.10, 1)
double ease(double t) {
  t = std::clamp(t, 0.0, 1.0);
  double lo = 0, hi = 1, u = t;
  for (int i = 0; i < 18; i++) {
    double v = 1 - u, x = 3 * v * v * u * 0.26 + 3 * v * u * u * 0.10 + u * u * u;
    (x < t ? lo : hi) = u;
    u = (lo + hi) / 2;
  }
  return 3 * (1 - u) * u * u + u * u * u;
}
double settle(double t) { t = std::clamp(t, 0.0, 1.0); return 1 - std::pow(1 - t, 3); }
double both(double t) { t = std::clamp(t, 0.0, 1.0); return t * t * (3 - 2 * t); }
}  // namespace

struct Compositor::Win {
  XWindow id = 0;
  int x = 0, y = 0, w = 0, h = 0, depth = 24;
  bool mapped = false, inputOnly = false, desktop = false, popup = false, lock = false;
  Damage damageId = 0;
  Pixmap pixmap = 0;
  GLXPixmap glx = 0;
  GLuint tex = 0;
  bool bound = false, stale = true, resized = false;
  Look look;
  vector<GlassRegion> glass;
  long long born = 0, dying = 0;
  Leave leave = Leave::Cut;
  Arrive arrive = Arrive::Open;
  int dir = 0;
  Rect spot{0, 0, 0, 0};
  bool veil() const { for (auto& g : glass) if (Glass(g.material) == Glass::Scrim) return true; return false; }  // the app launcher
  // Growing or shrinking to a new size: where it came from, and its last picture there
  long long morph = 0;
  Rect from{0, 0, 0, 0};
  double fromRadius = 0;
  Pixmap oldPixmap = 0;
  GLXPixmap oldGlx = 0;
  GLuint oldTex = 0;
  bool oldBound = false;
  int oldW = 0, oldH = 0;
  // The blurred picture of what is behind its glass. It stays good until something below changes
  GLuint blurTex = 0, blurFbo = 0;
  Box blurred;
  bool blurOk = false;
  long long glassAt = 0;  // when its glass last took another shape
  Region changed;
  bool animating() const { return born || dying || morph; }
};

Compositor::Box Compositor::join(Box a, Box b) {
  if (a.empty()) return b;
  if (b.empty()) return a;
  return {std::min(a.x1, b.x1), std::min(a.y1, b.y1), std::max(a.x2, b.x2), std::max(a.y2, b.y2)};
}
Compositor::Box Compositor::meet(Box a, Box b) { return {std::max(a.x1, b.x1), std::max(a.y1, b.y1), std::min(a.x2, b.x2), std::min(a.y2, b.y2)}; }

void Compositor::Region::add(Box b) {
  if (b.empty()) return;
  for (size_t i = 0; i < boxes.size(); i++) {
    Box& r = boxes[i];
    if (b.x1 >= r.x1 && b.y1 >= r.y1 && b.x2 <= r.x2 && b.y2 <= r.y2) return;
    if (!meet(r, b).empty() || boxes.size() >= 5) { b = join(b, r); boxes.erase(boxes.begin() + long(i)); i = size_t(-1); }
  }
  boxes.push_back(b);
}

Compositor::Compositor() = default;
Compositor::~Compositor() = default;

bool Compositor::start() {
  dpy = app.dpy;
  int ev, er, major = 0, minor = 0;
  if (getenv("PERCH_NO_COMPOSITOR") || !app.argb) return false;
  if (!XCompositeQueryExtension(dpy, &ev, &er) || !XDamageQueryExtension(dpy, &damageBase, &er) || !glXQueryExtension(dpy, &ev, &er)) return false;
  XCompositeQueryVersion(dpy, &major, &minor);
  if (!major && minor < 3) return false;
  XDamageQueryVersion(dpy, &major, &minor);
  if (epoxy_glx_version(dpy, app.screen) < 13 || !epoxy_has_glx_extension(dpy, app.screen, "GLX_EXT_texture_from_pixmap")) return false;
  Atom cm = app.atom("_NET_WM_CM_S0");
  if (XGetSelectionOwner(dpy, cm) != None) return false;

  // A double-buffered window config, and one config per window depth to use window contents as textures
  int n = 0;
  const int wa[] = {GLX_DRAWABLE_TYPE, GLX_WINDOW_BIT, GLX_RENDER_TYPE, GLX_RGBA_BIT, GLX_DOUBLEBUFFER, True, GLX_RED_SIZE, 8, GLX_GREEN_SIZE, 8,
                    GLX_BLUE_SIZE, 8, GLX_X_VISUAL_TYPE, GLX_TRUE_COLOR, None};
  GLXFBConfig* list = glXChooseFBConfig(dpy, app.screen, wa, &n);
  GLXFBConfig cfg = nullptr;
  XVisualInfo* vis = nullptr;
  for (int i = 0; i < n && !vis; i++) {
    XVisualInfo* v = glXGetVisualFromFBConfig(dpy, list[i]);
    if (v && v->depth == 24) { vis = v; cfg = list[i]; } else if (v) XFree(v);
  }
  if (list) XFree(list);
  if (!vis) return false;
  for (int alpha = 0; alpha < 2; alpha++) {
    const int pa[] = {GLX_DRAWABLE_TYPE, GLX_PIXMAP_BIT, alpha ? GLX_BIND_TO_TEXTURE_RGBA_EXT : GLX_BIND_TO_TEXTURE_RGB_EXT, True,
                      GLX_BIND_TO_TEXTURE_TARGETS_EXT, GLX_TEXTURE_2D_BIT_EXT, GLX_RED_SIZE, 8, GLX_GREEN_SIZE, 8, GLX_BLUE_SIZE, 8, GLX_ALPHA_SIZE, alpha ? 8 : 0, None};
    list = glXChooseFBConfig(dpy, app.screen, pa, &n);
    for (int i = 0; i < n && !haveConfig[alpha]; i++) {
      XVisualInfo* v = glXGetVisualFromFBConfig(dpy, list[i]);
      if (v && v->depth == (alpha ? 32 : 24)) {
        int inv = 0;
        glXGetFBConfigAttrib(dpy, list[i], GLX_Y_INVERTED_EXT, &inv);
        pixmapConfig[alpha] = list[i]; haveConfig[alpha] = true; yInverted[alpha] = inv != 0;
      }
      if (v) XFree(v);
    }
    if (list) XFree(list);
  }
  if (!haveConfig[0] || !haveConfig[1]) return false;
  ctx = glXCreateNewContext(dpy, cfg, GLX_RGBA_TYPE, nullptr, True);
  if (!ctx) return false;

  W = DisplayWidth(dpy, app.screen); H = DisplayHeight(dpy, app.screen);
  ::Window overlay = XCompositeGetOverlayWindow(dpy, app.root);
  XSetWindowAttributes at{};
  at.colormap = XCreateColormap(dpy, app.root, vis->visual, AllocNone);
  at.event_mask = ExposureMask;
  out = XCreateWindow(dpy, overlay, 0, 0, W, H, 0, 24, InputOutput, vis->visual, CWColormap | CWEventMask | CWBorderPixel, &at);
  XFree(vis);
  XserverRegion none = XFixesCreateRegion(dpy, nullptr, 0);  // all input falls through to the real windows
  XFixesSetWindowShapeRegion(dpy, overlay, ShapeInput, 0, 0, none);
  XFixesSetWindowShapeRegion(dpy, out, ShapeInput, 0, 0, none);
  XFixesDestroyRegion(dpy, none);
  auto giveUp = [&] {
    glXMakeCurrent(dpy, None, nullptr);
    glXDestroyContext(dpy, ctx);
    XDestroyWindow(dpy, out);
    XCompositeReleaseOverlayWindow(dpy, app.root);
    return false;
  };
  if (!glXMakeCurrent(dpy, out, ctx) || epoxy_gl_version() < 21 || !(epoxy_gl_version() >= 30 || epoxy_has_gl_extension("GL_ARB_framebuffer_object"))) return giveUp();
  string r = (const char*)glGetString(GL_RENDERER);
  software = r.find("llvmpipe") != string::npos || r.find("softpipe") != string::npos || r.find("Software") != string::npos;
  if (const char* f = getenv("PERCH_EFFECTS")) software = !strcmp(f, "light");
  content = compile(contentShader); shadow = compile(shadowShader); glass = compile(glassShader);
  down = compile(downShader); up = compile(upShader); copy = compile(copyShader);
  if (!content || !shadow || !glass || !down || !up || !copy) return giveUp();
  if (epoxy_has_glx_extension(dpy, app.screen, "GLX_EXT_swap_control")) glXSwapIntervalEXT(dpy, out, software ? 0 : 1);
  else if (epoxy_has_glx_extension(dpy, app.screen, "GLX_MESA_swap_control")) glXSwapIntervalMESA(software ? 0 : 1);
  if (!software && epoxy_has_glx_extension(dpy, app.screen, "GLX_INTEL_swap_event")) {
    int base = 0, err = 0;
    glXQueryExtension(dpy, &err, &base);
    swapEvent = base + GLX_BufferSwapComplete;
    glXSelectEvent(dpy, out, GLX_BUFFER_SWAP_COMPLETE_INTEL_MASK);
    paced = true;
  }
  glEnableVertexAttribArray(0);
  glEnable(GL_BLEND);
  glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

  XCompositeRedirectSubwindows(dpy, app.root, CompositeRedirectManual);
  ::Window owner = XCreateSimpleWindow(dpy, app.root, -9, -9, 1, 1, 0, 0, 0);
  XSetSelectionOwner(dpy, cm, owner, CurrentTime);
  app.composited = active = true;
  resize();
  captureRoot();
  XMapWindow(dpy, out);
  XMapWindow(dpy, overlay);
  fprintf(stderr, "perch-wm: compositing with %s%s%s\n", r.c_str(), software ? " (light effects)" : "", paced ? ", paced by the screen" : "");
  XChangeProperty(dpy, app.root, app.atom("_PERCH_GRAPHICS"), app.atom("UTF8_STRING"), 8, PropModeReplace, (const unsigned char*)r.data(), int(r.size()));
  return true;
}

void Compositor::resize() {
  W = DisplayWidth(dpy, app.screen); H = DisplayHeight(dpy, app.screen);
  XResizeWindow(dpy, out, W, H);
  fading = waking = false;
  resizing = 2;  // Mesa's software renderer learns the new size from a full swap, not from a partial copy
  makeTarget(sceneTex, sceneFbo, W, H);
  makeTarget(wallTex, wallFbo, std::max(1, W / 2), std::max(1, H / 2));
  for (int i = 0; i < 4; i++) makeTarget(blurTex[i], blurFbo[i], std::max(1, W >> (i + 1)), std::max(1, H >> (i + 1)));
  for (auto& w : wins) if (w->desktop) w->stale = true;
  damageAll();
}
void Compositor::damageAll() { damage.clear(); damage.add({0, 0, W, H}); changed = damage; }
void Compositor::hurt(Win& w) { w.changed.add(meet(extent(w), {0, 0, W, H})); }
bool Compositor::plainGlass() const {
  string g = config::get("glass", "auto");
  return software || g == "light" || (g != "full" && lean);
}

void Compositor::readGlass(Win& w) {
  w.glass.clear();
  w.glassAt = nowMs();
  XWindow src = w.look.content ? w.look.content : w.id;
  Atom t; int f; unsigned long n, left; unsigned char* d = nullptr;
  if (XGetWindowProperty(dpy, src, app.atom("_PERCH_GLASS"), 0, 512, False, XA_CARDINAL, &t, &f, &n, &left, &d) == Success && d) {
    long* l = (long*)d;
    if (f == 32) for (unsigned long i = 0; i + 6 < n; i += 7)
      w.glass.push_back({int(l[i]) + w.look.cx, int(l[i + 1]) + w.look.cy, int(l[i + 2]), int(l[i + 3]), int(l[i + 4]), int(l[i + 5]), int(l[i + 6])});
    XFree(d);
  }
}

void Compositor::release(Win& w) {
  if (w.bound) { glBindTexture(GL_TEXTURE_2D, w.tex); glXReleaseTexImageEXT(dpy, w.glx, GLX_FRONT_LEFT_EXT); w.bound = false; }
  if (w.glx) glXDestroyPixmap(dpy, w.glx);
  if (w.pixmap) XFreePixmap(dpy, w.pixmap);
  if (w.tex) glDeleteTextures(1, &w.tex);
  w.glx = 0; w.pixmap = 0; w.tex = 0; w.stale = true;
  dropTarget(w.blurTex, w.blurFbo);
  w.blurOk = false;
}
void Compositor::dropOld(Win& w) {
  if (w.oldBound) { glBindTexture(GL_TEXTURE_2D, w.oldTex); glXReleaseTexImageEXT(dpy, w.oldGlx, GLX_FRONT_LEFT_EXT); }
  if (w.oldGlx) glXDestroyPixmap(dpy, w.oldGlx);
  if (w.oldPixmap) XFreePixmap(dpy, w.oldPixmap);
  if (w.oldTex) glDeleteTextures(1, &w.oldTex);
  w.oldGlx = 0; w.oldPixmap = 0; w.oldTex = 0; w.oldBound = false; w.morph = 0;
}
void Compositor::morph(XWindow w) { if (active) morphs[w] = nowMs(); }
Rect Compositor::shownAt(const Win& w) const {
  if (!w.morph) return {double(w.x), double(w.y), double(w.w), double(w.h)};
  double p = ease((now - w.morph) / MorphTime);
  auto mid = [&](double a, double b) { return a + (b - a) * p; };
  return {mid(w.from.x, w.x), mid(w.from.y, w.y), mid(w.from.w, w.w), mid(w.from.h, w.h)};
}
void Compositor::bind(Win& w) {
  if (w.dying && w.tex) { glBindTexture(GL_TEXTURE_2D, w.tex); return; }
  int a = w.depth == 32;
  if (!w.pixmap) {
    w.pixmap = XCompositeNameWindowPixmap(dpy, w.id);
    if (!w.pixmap) return;
    const int pa[] = {GLX_TEXTURE_TARGET_EXT, GLX_TEXTURE_2D_EXT, GLX_TEXTURE_FORMAT_EXT, a ? GLX_TEXTURE_FORMAT_RGBA_EXT : GLX_TEXTURE_FORMAT_RGB_EXT, None};
    w.glx = glXCreatePixmap(dpy, pixmapConfig[a], w.pixmap, pa);
    glGenTextures(1, &w.tex);
    w.stale = true;
  }
  glBindTexture(GL_TEXTURE_2D, w.tex);
  if (w.stale && w.glx) {
    if (w.bound) glXReleaseTexImageEXT(dpy, w.glx, GLX_FRONT_LEFT_EXT);
    glXBindTexImageEXT(dpy, w.glx, GLX_FRONT_LEFT_EXT, nullptr);
    for (auto f : {GL_TEXTURE_MIN_FILTER, GL_TEXTURE_MAG_FILTER}) glTexParameteri(GL_TEXTURE_2D, f, GL_LINEAR);
    for (auto f : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T}) glTexParameteri(GL_TEXTURE_2D, f, GL_CLAMP_TO_EDGE);
    w.bound = true;
    w.stale = false;
  }
}

// Everything a window can touch, shadow included
Compositor::Box Compositor::extent(const Win& w) const {
  int m = 0;
  if (w.look.shadow > 0 || w.animating()) m = app.px(64);
  for (auto& g : w.glass) if (g.shadow) m = std::max(m, app.px(44));
  Box b{w.x - m, w.y - m, w.x + w.w + m, w.y + w.h + m};
  if (w.morph) b = join(b, {int(w.from.x) - m, int(w.from.y) - m, int(w.from.x + w.from.w) + m + 1, int(w.from.y + w.from.h) + m + 1});
  if ((w.dying && w.leave == Leave::Minimize) || (w.born && w.arrive == Arrive::Dock)) b = join(b, {int(w.spot.x), int(w.spot.y), int(w.spot.x + w.spot.w) + 1, H});
  if ((w.dying && (w.leave == Leave::Slide || w.leave == Leave::Unlock)) || (w.born && (w.arrive == Arrive::Slide || w.lock)) || (w.animating() && w.veil())) b = {0, 0, W, H};
  return b;
}

// Follows creation, stacking, mapping and movement of top-level windows
void Compositor::syncTree() {
  treeDirty = false;
  ::Window a, b, *kids = nullptr;
  unsigned n = 0;
  if (!XQueryTree(dpy, app.root, &a, &b, &kids, &n)) return;
  std::vector<std::unique_ptr<Win>> next;
  for (unsigned i = 0; i < n; i++) {
    std::unique_ptr<Win> w;
    for (auto& o : wins) if (o && o->id == kids[i] && !o->dying) { w = std::move(o); break; }
    XWindowAttributes at;
    if (!XGetWindowAttributes(dpy, kids[i], &at)) continue;
    if (!w) {
      w = std::make_unique<Win>();
      w->id = kids[i];
      w->depth = at.depth;
      w->inputOnly = at.c_class == InputOnly;
      if (!w->inputOnly) XSelectInput(dpy, w->id, at.your_event_mask | PropertyChangeMask);
    }
    if (w->inputOnly) { next.push_back(std::move(w)); continue; }
    bool mapped = at.map_state == IsViewable;
    Look lk = look ? look(w->id) : Look{};
    if (mapped && !w->mapped) {
      w->mapped = true;
      if (w->damageId) XDamageDestroy(dpy, w->damageId);
      w->damageId = XDamageCreate(dpy, w->id, XDamageReportBoundingBox);
      release(*w);
      w->x = at.x; w->y = at.y; w->w = at.width; w->h = at.height;
      w->look = lk;
      XWindow kindOf = lk.content ? lk.content : w->id;
      Atom t; int f; unsigned long cnt, left; unsigned char* d = nullptr;
      if (XGetWindowProperty(dpy, kindOf, app.atom("_NET_WM_WINDOW_TYPE"), 0, 1, False, XA_ATOM, &t, &f, &cnt, &left, &d) == Success && d) {
        if (cnt) { w->desktop = Atom(*(long*)d) == app.atom("_NET_WM_WINDOW_TYPE_DESKTOP"); w->popup = at.override_redirect && !lk.content; }
        XFree(d);
      }
      d = nullptr;  // while the lock screen is up nothing else may be drawn
      if (XGetWindowProperty(dpy, w->id, app.atom("_PERCH_LOCK"), 0, 1, False, XA_CARDINAL, &t, &f, &cnt, &left, &d) == Success && d) { w->lock = cnt > 0; XFree(d); }
      readGlass(*w);
      if (!w->desktop && !silent.count(w->id) && primed) w->born = now;
      w->arrive = Arrive::Open;
      if (auto to = arrivals.find(w->id); to != arrivals.end()) { w->arrive = to->second.how; w->dir = to->second.dir; w->spot = to->second.spot; arrivals.erase(to); }
      silent.erase(w->id);
      morphs.erase(w->id);
      hurt(*w);
    } else if (!mapped && w->mapped) {
      w->mapped = false;
      changed.add(meet(extent(*w), {0, 0, W, H}));
      dropOld(*w);
      auto ex = exits.find(w->id);
      Leave how = w->lock ? Leave::Unlock : ex != exits.end() ? ex->second.how : lk.content || !w->popup ? Leave::Cut : Leave::Fade;
      if (ex != exits.end()) { w->dir = ex->second.dir; w->spot = ex->second.spot; exits.erase(ex); }
      if (w->damageId) { XDamageDestroy(dpy, w->damageId); w->damageId = 0; }
      if (how != Leave::Cut && w->tex) {  // keep the last picture and let it fade
        auto ghost = std::make_unique<Win>();
        *ghost = *w;
        ghost->dying = now;
        ghost->born = 0;
        ghost->leave = how;
        ghost->mapped = true;
        w->pixmap = 0; w->glx = 0; w->tex = 0; w->bound = false; w->stale = true;
        w->blurTex = w->blurFbo = 0; w->blurOk = false;
        hurt(*ghost);
        next.push_back(std::move(ghost));
      } else release(*w);
      w->born = 0;
    } else if (mapped) {
      bool size = at.width != w->w || at.height != w->h || w->resized, moved = at.x != w->x || at.y != w->y;
      bool looks = lk.radius != w->look.radius || lk.shadow != w->look.shadow || lk.content != w->look.content || lk.cy != w->look.cy;
      w->resized = false;
      if (size || moved || looks) {
        hurt(*w);
        auto go = morphs.find(w->id);
        if ((size || moved) && go != morphs.end()) {
          if (real - go->second < 600 && w->tex && !w->born) {
            Rect at0 = shownAt(*w);  // it may still be on its way from the last time
            dropOld(*w);
            w->from = at0; w->fromRadius = w->look.radius; w->morph = now;
            if (size) {
              w->oldPixmap = w->pixmap; w->oldGlx = w->glx; w->oldTex = w->tex; w->oldBound = w->bound; w->oldW = w->w; w->oldH = w->h;
              w->pixmap = 0; w->glx = 0; w->tex = 0; w->bound = false;
            }
          }
          morphs.erase(go);
        } else if (size) dropOld(*w);
        w->x = at.x; w->y = at.y; w->w = at.width; w->h = at.height;
        w->look = lk;
        if (size) release(*w);
        if (looks || size) readGlass(*w);
        hurt(*w);
      }
    }
    next.push_back(std::move(w));
  }
  if (kids) XFree(kids);
  // Windows that are gone: ghosts finish fading, the rest go
  for (size_t i = 0; i < wins.size(); i++) {
    auto& o = wins[i];
    if (!o) continue;
    if (o->dying) { next.push_back(std::move(o)); continue; }
    auto ex = exits.find(o->id);
    if (o->mapped && o->tex) {
      for (int i = 0; i < 2; i++) { changed.add(meet(extent(*o), {0, 0, W, H})); dropOld(*o); }
      if (ex != exits.end() || o->popup || o->lock) {
        o->dying = now; o->born = 0; o->leave = o->lock ? Leave::Unlock : ex != exits.end() ? ex->second.how : Leave::Fade;
        o->damageId = 0;
        if (o->leave != Leave::Cut) { next.push_back(std::move(o)); continue; }
      }
    }
    if (ex != exits.end()) exits.erase(ex);
    dropOld(*o);
    release(*o);
  }
  // Order changes show anywhere windows overlap; repainting everything is simplest and rare
  bool same = next.size() == wins.size();
  static vector<XWindow> order;
  vector<XWindow> now2;
  for (auto& w : next) if (w->mapped && !w->inputOnly) now2.push_back(w->id);
  if (!same || now2 != order) { order = now2; damageAll(); }
  wins = std::move(next);
  primed = true;
}

// Animations run by their own clock: when a frame takes long, they wait for it instead of jumping ahead
void Compositor::tick() {
  long long t = nowMs();
  bool covering = false;  // the lock screen has to be there in time, however slow the machine
  for (auto& w : wins) covering |= w->lock && w->born;
  double step = double(t - real);
  if (paced && period > 0) if (double n = std::round(step / period); n >= 1 && n <= 3 && std::abs(step - n * period) < 5) step = n * period;  // whole refreshes, so that motion is even
  if (real) now += std::min(step, covering ? 1000.0 : software ? 90.0 : 50.0); else now = double(t);
  real = t;
}
double Compositor::span(const Win& w) const {
  if (w.dying) switch (w.leave) {
    case Leave::Minimize: return 380;
    case Leave::Slide: return 420;
    case Leave::Unlock: return 560;
    default: return w.veil() ? 280 : w.popup ? 150 : 210;
  }
  if (w.arrive != Arrive::Open) return w.arrive == Arrive::Dock ? 380 : 420;
  return w.lock ? 340 : w.veil() ? 380 : w.popup ? 180 : 300;
}
void Compositor::captureRoot() {  // what the screen shows before the desktop does, to fade over from it
  XWindowAttributes at;
  if (!XGetWindowAttributes(dpy, app.root, &at) || at.depth != 24) return;
  XImage* im = XGetImage(dpy, app.root, 0, 0, W, H, AllPlanes, ZPixmap);
  if (!im) return;
  if (im->bits_per_pixel == 32) {
    std::vector<unsigned> px(size_t(W) * H);
    for (int y = 0; y < H; y++) memcpy(&px[size_t(H - 1 - y) * W], im->data + size_t(y) * im->bytes_per_line, size_t(W) * 4);
    makeTarget(beforeTex, beforeFbo, W, H);
    glBindTexture(GL_TEXTURE_2D, beforeTex);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, W, H, GL_BGRA, GL_UNSIGNED_BYTE, px.data());
    waking = fading = true;
    started = nowMs();
  }
  XDestroyImage(im);
}
void Compositor::crossfade(bool newWallpaper) {
  if (!active || waking || !primed) return;
  tick();
  makeTarget(beforeTex, beforeFbo, W, H);
  glDisable(GL_SCISSOR_TEST);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, sceneFbo);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, beforeFbo);
  glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
  glBindFramebuffer(GL_FRAMEBUFFER, sceneFbo);
  fading = true;
  fadeFrom = now;
  holdUntil = real + (newWallpaper ? 900 : 130);  // time for the programs to draw themselves anew
  damageAll();
}
void Compositor::end(bool on) { tick(); ending = on; endFrom = now; damageAll(); }

bool Compositor::event(XEvent& e) {
  if (!active) return false;
  if (paced && e.type == swapEvent) {
    auto& d = (GLXBufferSwapComplete&)e;
    if (d.drawable != out) return true;
    awaiting = false;
    missed = 0;
    if (long long ust = d.ust; ust > 0) {
      double gap = double(ust - lastUst) / 1000;
      if (gap > 3 && gap < 45 && (!period || gap < period * 1.3)) period = period ? period * 0.95 + gap * 0.05 : gap;
      lastUst = ust;
    }
    return true;
  }
  if (e.type == damageBase + XDamageNotify) {
    auto& d = (XDamageNotifyEvent&)e;
    for (auto& w : wins)
      if (w->damageId == d.damage) {
        w->stale = true;
        if (w->desktop && fading) holdUntil = std::min(holdUntil, nowMs() + 80);
        w->changed.add(meet({w->x + d.area.x, w->y + d.area.y, w->x + d.area.x + d.area.width, w->y + d.area.y + d.area.height}, {0, 0, W, H}));
      }
    return true;
  }
  if (e.xany.window == out) { if (e.type == Expose) damageAll(); return true; }
  switch (e.type) {
    case CreateNotify: case DestroyNotify: case MapNotify: case UnmapNotify: case ReparentNotify: case CirculateNotify: treeDirty = true; break;
    case ConfigureNotify:
      if (e.xconfigure.window == app.root) { if (e.xconfigure.width != W || e.xconfigure.height != H) { XSync(dpy, False); resize(); app.timer(300, [this] { damageAll(); }); } }  // and once more, as the first frame may still have had the old size
      // Changed and back again before the next frame looks like no change, but the window has a new picture all the same
      for (auto& w : wins) if (w->id == e.xconfigure.window && (e.xconfigure.width != w->w || e.xconfigure.height != w->h)) w->resized = true;
      treeDirty = true;
      break;
    case PropertyNotify:
      if (e.xproperty.atom == app.atom("_PERCH_GLASS"))
        for (auto& w : wins) if ((w->id == e.xproperty.window || w->look.content == e.xproperty.window) && !w->dying) {
          vector<GlassRegion> old = w->glass;
          readGlass(*w);
          int m = app.px(44);  // the panes that changed, with their shadows
          for (auto* v : {&old, &w->glass}) for (size_t i = 0; i < v->size(); i++) {
            auto& g = (*v)[i];
            if (old.size() == w->glass.size() && !memcmp(&old[i], &w->glass[i], sizeof g)) continue;
            w->changed.add(meet({w->x + g.x - m, w->y + g.y - m, w->x + g.x + g.w + m, w->y + g.y + g.h + m}, {0, 0, W, H}));
          }
        }
      break;
  }
  return false;
}

void Compositor::scissor(Box b) {
  b = meet(b, {0, 0, W, H});
  glScissor(b.x1, H - b.y2, std::max(0, b.x2 - b.x1), std::max(0, b.y2 - b.y1));
}

// Leaves a blurred copy of area in blurTex[0] (half size)
void Compositor::blur(Box a, unsigned source) {
  glDisable(GL_BLEND);
  int levels = 4;
  auto pass = [&](GLuint prog, GLuint src, int sw, int sh, int level) {
    int lw = std::max(1, W >> (level + 1)), lh = std::max(1, H >> (level + 1));
    glBindFramebuffer(GL_FRAMEBUFFER, blurFbo[level]);
    glViewport(0, 0, lw, lh);
    int k = 2 << level, m = 4;
    glScissor(std::max(0, a.x1 / k - m), std::max(0, (H - a.y2) / k - m), (a.x2 - a.x1) / k + 2 * m + 1, (a.y2 - a.y1) / k + 2 * m + 1);
    glUseProgram(prog);
    glBindTexture(GL_TEXTURE_2D, src);
    set(prog, "size", W, H);
    set(prog, "texel", 1.0 / sw, 1.0 / sh);
    set(prog, "limit", 1 - 0.5 / sw, 1 - 0.5 / sh);
    quad(0, 0, W, H);
  };
  for (int i = 0; i < levels; i++) pass(down, i ? blurTex[i - 1] : source, i ? W >> i : W, i ? H >> i : H, i);
  for (int i = levels - 1; i > 0; i--) pass(up, blurTex[i], std::max(1, W >> (i + 1)), std::max(1, H >> (i + 1)), i - 1);
  glEnable(GL_BLEND);
  glBindFramebuffer(GL_FRAMEBUFFER, sceneFbo);
  glViewport(0, 0, W, H);
}

Compositor::Box Compositor::glassNeed(const Win& w) const {
  Box a;
  if (plainGlass()) return a;
  for (auto& g : w.glass) if (Glass(g.material) != Glass::Sidebar) a = join(a, {w.x + g.x, w.y + g.y, w.x + g.x + g.w, w.y + g.y + g.h});
  if (a.empty()) return a;
  if (w.animating() || real - w.glassAt < 700) a = join(a, {w.x, w.y, w.x + w.w, w.y + w.h});  // it moves: once for every place it will come to
  int m = app.px(40);
  a = meet({a.x1 - m, a.y1 - m, a.x2 + m, a.y2 + m}, {0, 0, W, H});
  return {a.x1 & ~1, a.y1 & ~1, a.x2, a.y2};
}
void Compositor::keepBlur(Win& w, Box a) {
  blur(a, sceneTex);
  int tw = (a.x2 - a.x1 + 1) / 2, th = (a.y2 - a.y1 + 1) / 2;
  Box had = w.blurred;
  if (!w.blurTex || (had.x2 - had.x1 + 1) / 2 != tw || (had.y2 - had.y1 + 1) / 2 != th) makeTarget(w.blurTex, w.blurFbo, tw, th);
  glDisable(GL_SCISSOR_TEST);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, blurFbo[0]);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, w.blurFbo);
  int x = a.x1 / 2, y = H / 2 - a.y1 / 2 - th;
  glBlitFramebuffer(x, y, x + tw, y + th, 0, 0, tw, th, GL_COLOR_BUFFER_BIT, GL_NEAREST);
  glEnable(GL_SCISSOR_TEST);
  glBindFramebuffer(GL_FRAMEBUFFER, sceneFbo);
  w.blurred = {a.x1, a.y1, a.x1 + 2 * tw, a.y1 + 2 * th};
  w.blurOk = true;
}

// The desktop picture, blurred once. Sidebars use it always; everything does when drawing in software.
void Compositor::updateWallpaperBlur(Win& w) {
  glBindFramebuffer(GL_FRAMEBUFFER, sceneFbo);
  glViewport(0, 0, W, H);
  glScissor(0, 0, W, H);
  bind(w);
  glUseProgram(content);
  set(content, "size", W, H); set(content, "rect", w.x, w.y, w.w, w.h); set(content, "radius", 0); set(content, "opacity", 1); set(content, "pic", w.w, w.h); set(content, "only", 0);
  set(content, "opaque", 1); set(content, "flip", yInverted[w.depth == 32] ? 0 : 1); set(content, "border", 0, 0, 0, 0);
  quad(w.x, w.y, w.w, w.h);
  Box all{0, 0, W, H};
  blur(all, sceneTex);
  glDisable(GL_BLEND);
  for (int pass = 0; pass < 2; pass++) {  // once more, for a softer base
    glBindFramebuffer(GL_FRAMEBUFFER, wallFbo);
    glViewport(0, 0, std::max(1, W / 2), std::max(1, H / 2));
    glScissor(0, 0, W, H);
    glUseProgram(copy);
    glBindTexture(GL_TEXTURE_2D, blurTex[0]);
    set(copy, "size", W, H); set(copy, "alpha", 1); set(copy, "gain", 1);
    quad(0, 0, W, H);
    if (!pass) { blur(all, wallTex); glDisable(GL_BLEND); }
  }
  glEnable(GL_BLEND);
  glBindFramebuffer(GL_FRAMEBUFFER, sceneFbo);
  glViewport(0, 0, W, H);
  damageAll();
}

void Compositor::draw(Win& w, Box clip) {
  const Theme& t = theme();
  double k = app.scale, a = 1, z = 1, dx = 0, dy = 0;
  double cx = w.x + w.w / 2.0, cy = w.y + w.h / 2.0, small = w.w > 0 ? std::clamp(w.spot.w / w.w, 0.03, 0.4) : 1;
  bool veil = w.animating() && w.veil();
  if (w.desktop && nudging) {  // enlarged a little, so that no edge shows
    double lean = std::sin(M_PI * ease((now - nudgeFrom) / NudgeTime));
    z = 1 + 0.05 * lean; dx = -nudgeDir * W * 0.022 * lean;
  }
  if (w.born) {
    double t = (now - w.born) / span(w), q = ease(t);
    if (w.arrive == Arrive::Dock) { a = std::min(1.0, t * 3.5); z = small + (1 - small) * q; dx = (w.spot.x + w.spot.w / 2 - cx) * (1 - q); dy = (w.spot.y + w.spot.h / 2 - cy) * (1 - q); }
    else if (w.arrive == Arrive::Slide) dx = w.dir * (W + 40 * k) * (1 - q);
    else if (w.lock) a = both(t);
    else if (veil) { a = both(t * 1.15); z = 1.10 - 0.10 * q; }
    else if (w.popup) { a = settle(t); dy = (a - 1) * 7 * k; }
    else { a = both(t * 1.8); z = 0.92 + 0.08 * q; }
  }
  if (w.dying) {
    double t = (now - w.dying) / span(w), q = ease(t);
    if (w.leave == Leave::Minimize) { q = both(t); a = t > 0.65 ? std::max(0.0, 1 - (t - 0.65) / 0.35) : 1; z = 1 + (small - 1) * q; dx = (w.spot.x + w.spot.w / 2 - cx) * q; dy = (w.spot.y + w.spot.h / 2 - cy) * q; }
    else if (w.leave == Leave::Slide) dx = -w.dir * (W + 40 * k) * q;
    else if (w.leave == Leave::Unlock) { a = 1 - both(t); z = 1 + 0.07 * both(t); }
    else if (veil) { a = 1 - both(t); z = 1 + 0.06 * q; }
    else { a = 1 - both(t); z = w.popup ? 1 : 1 - 0.06 * q; }
  }
  Rect now0 = shownAt(w);
  double mx = now0.x + now0.w / 2, my = now0.y + now0.h / 2;
  auto place = [&](double x, double y, double ww, double hh) {
    if (w.morph) {
      // Contents keep their size and place; what reaches the right or lower edge goes along with it
      bool toRight = x + ww >= w.x + w.w - 1, toFoot = y + hh >= w.y + w.h - 1;
      x += now0.x - w.x; y += now0.y - w.y;
      if (toRight) ww = now0.x + now0.w - x;
      if (toFoot) hh = now0.y + now0.h - y;
    }
    if (z == 1) return Rect{x + dx, y + dy, ww, hh};
    return Rect{mx + (x - mx) * z + dx, my + (y - my) * z + dy, ww * z, hh * z};
  };
  Rect r = place(w.x, w.y, w.w, w.h);
  double mp = w.morph ? ease((now - w.morph) / MorphTime) : 1;
  double rad = (w.look.radius + (w.fromRadius - w.look.radius) * (1 - mp)) * z;
  bool opaqueGlass = config::get("transparency") == "off";

  auto castShadow = [&](Rect s, double sr, double strength, double sigma, double drop) {
    glUseProgram(shadow);
    set(shadow, "size", W, H); set(shadow, "rect", s.x, s.y, s.w, s.h); set(shadow, "radius", sr);
    set(shadow, "sigma", sigma); set(shadow, "drop", drop); set(shadow, "strength", strength * a);
    double m = sigma * 3.2 + drop;
    // Only around the window: there is nothing to see beneath it
    double in = std::ceil(sr) + 1, y1 = s.y + in, y2 = s.y + s.h - in;
    if (y2 <= y1 || s.w <= 2 * in) return quad(s.x - m, s.y - m, s.w + 2 * m, s.h + 2 * m);
    quad(s.x - m, s.y - m, s.w + 2 * m, m + in); quad(s.x - m, y2, s.w + 2 * m, m + in);
    quad(s.x - m, y1, m + in, y2 - y1); quad(s.x + s.w - in, y1, m + in, y2 - y1);
  };
  if (w.look.shadow > 0) castShadow(r, rad, (t.dark ? 0.62 : 0.40) * (0.55 + 0.45 * w.look.shadow), (10 + 7 * w.look.shadow) * k, (7 + 9 * w.look.shadow) * k);
  for (auto& g : w.glass) if (g.shadow) castShadow(place(w.x + g.x, w.y + g.y, g.w, g.h), g.radius * z, t.dark ? 0.45 : 0.24, 12 * k, 7 * k);

  if (!w.glass.empty()) {
    bool live = !plainGlass();
    if (live && !w.blurOk) { if (Box need = glassNeed(w); !need.empty()) { keepBlur(w, need); scissor(clip); } }
    glUseProgram(glass);
    set(glass, "size", W, H); set(glass, "opacity", a); set(glass, "px", std::max(1.0, std::round(k)));
    set(glass, "clipRect", r.x, r.y, r.w, r.h); set(glass, "clipRadius", veil ? 0 : rad);
    for (auto& g : w.glass) {
      Glass m = Glass(g.material);
      Rect q = m == Glass::Scrim ? Rect{double(w.x + g.x), double(w.y + g.y), double(g.w), double(g.h)} : place(w.x + g.x, w.y + g.y, g.w, g.h);
      bool own = live && m != Glass::Sidebar && w.blurTex;
      glBindTexture(GL_TEXTURE_2D, own ? w.blurTex : wallTex);
      if (own) set(glass, "seen", w.blurred.x1, w.blurred.y1, w.blurred.x2 - w.blurred.x1, w.blurred.y2 - w.blurred.y1); else set(glass, "seen", 0, 0, W, H);
      Color tint = t.dark ? rgb(0x1A1A20, 0.52) : rgb(0xFFFFFF, 0.50);
      double lens = 0, rim = 0, vivid = 1.5, sheen = 0;
      switch (m) {
        case Glass::Bar: tint = t.dark ? rgb(0x101014, 0.22) : rgb(0xFFFFFF, 0.16); vivid = 1.25; break;
        case Glass::Dock: tint = t.dark ? rgb(0x1A1A20, 0.34) : rgb(0xFFFFFF, 0.26); lens = 26; rim = t.dark ? 0.42 : 0.75; sheen = 0.05; break;
        case Glass::Panel: tint.a = t.dark ? 0.60 : 0.62; lens = 20; rim = t.dark ? 0.32 : 0.65; sheen = 0.03; vivid = 1.7; break;
        case Glass::Sidebar: tint = t.dark ? rgb(0x26262C, 0.72) : rgb(0xF6F6FA, 0.68); vivid = 1.6; break;
        case Glass::Body: tint = rgb(0x111116, 0.80); vivid = 1.6; break;
        case Glass::Scrim: tint = t.dark ? rgb(0x08080C, 0.38) : rgb(0x14162A, 0.32); vivid = 1.3; break;
      }
      if (opaqueGlass && m != Glass::Scrim) { tint.a = 1; lens = 0; }
      set(glass, "rect", q.x, q.y, q.w, q.h); set(glass, "radius", std::min(g.radius * z, std::min(q.w, q.h) / 2));
      set(glass, "tint", tint.r, tint.g, tint.b, tint.a); set(glass, "vivid", vivid); set(glass, "sheen", sheen);
      set(glass, "lens", lens * k); set(glass, "bezel", 18 * k); set(glass, "rim", rim);
      quad(q.x - 1, q.y - 1, q.w + 2, q.h + 2);
    }
  }
  bind(w);
  if (!w.tex) return;
  glUseProgram(content);
  set(content, "size", W, H); set(content, "rect", r.x, r.y, r.w, r.h); set(content, "radius", rad); set(content, "opacity", a);
  set(content, "only", 0); if (w.morph) set(content, "pic", w.w, w.h); else set(content, "pic", r.w, r.h);
  set(content, "opaque", w.depth != 32 || w.lock || w.desktop); set(content, "flip", yInverted[w.depth == 32] ? 0 : 1); set(content, "edge", std::max(1.0, std::round(k * 0.75)));
  Color b = t.dark ? rgb(0xFFFFFF, 0.17) : rgb(0x000000, 0.13);
  if (w.look.border) set(content, "border", b.r, b.g, b.b, b.a); else set(content, "border", 0, 0, 0, 0);
  quad(r.x, r.y, r.w, r.h);
  if (w.oldTex) {  // the picture from before lies on top until the program has drawn itself in the new size
    double left = std::clamp((0.9 - (now - w.morph) / MorphTime) / 0.6, 0.0, 1.0);
    glBindTexture(GL_TEXTURE_2D, w.oldTex);
    set(content, "opacity", a * left); set(content, "only", 1); set(content, "pic", w.oldW, w.oldH);
    if (left > 0) quad(r.x, r.y, r.w, r.h);
  }
}

void Compositor::preview(bool show, int x, int y, int w, int h) {
  if (show && !pre.on && pre.a < 0.02) { pre.x = x + w * 0.06; pre.y = y + h * 0.06; pre.w = w * 0.88; pre.h = h * 0.88; }
  pre.on = show;
  if (show) { pre.tx = x; pre.ty = y; pre.tw = w; pre.th = h; }
  damageAll();
}

// Old graphics chips cannot blur what is behind the glass sixty times a second. Then the glass shows the blurred wallpaper alone
void Compositor::judge(bool moving, double took) {
  if (software || lean || config::get("glass", "auto") != "auto") return;
  if (!moving || took > 200) { frameRun = 0; tookSum = 0; return; }
  if (frameRun++ < 2) return;  // the first ones wait for programs that draw themselves
  tookSum += took;
  if (frameRun < 14) return;
  double mean = tookSum / (frameRun - 2);
  frameRun = 0; tookSum = 0;
  slowRun = mean > (period > 0 ? period * 1.55 : 26) ? slowRun + 1 : std::max(0, slowRun - 1);
  if (slowRun < 4) return;
  fprintf(stderr, "perch-wm: %.0f ms a frame, going on with light glass\n", mean);
  lean = true;
  app.later([this] { crossfade(false); });
}

void Compositor::frame() {
  if (!active) return;
  if (paced && awaiting) {
    long long wait = nowMs() - swapped;
    if (wait < 100) {
      if (!scheduled) { scheduled = true; app.timer(int(101 - wait), [this] { scheduled = false; }); }
      return;
    }
    awaiting = false;  // the screen may be asleep, or nobody tells us after all
    if (++missed > 20) paced = false;
  }
  tick();
  if (treeDirty) syncTree();
  bool moving = false;
  if (nudging) {
    if (!nudgeFrom) nudgeFrom = now;
    if (now - nudgeFrom >= NudgeTime) nudging = false;
    damageAll();
    moving = true;
  }
  for (size_t i = 0; i < wins.size(); i++) {
    Win& w = *wins[i];
    if (w.animating()) hurt(w), moving = true;
  }
  if (pre.on || pre.a > 0) {
    frameStep = std::clamp((real - lastFrame) / 15.0, 0.1, 3.0);
    double want = pre.on ? 1 : 0;
    double before = pre.a + pre.x + pre.y + pre.w + pre.h;
    pre.a = approach(pre.a, want, 0.25);
    if (pre.on) { pre.x = approach(pre.x, pre.tx, 0.3); pre.y = approach(pre.y, pre.ty, 0.3); pre.w = approach(pre.w, pre.tw, 0.3); pre.h = approach(pre.h, pre.th, 0.3); }
    if (before != pre.a + pre.x + pre.y + pre.w + pre.h || (!pre.on && pre.a > 0)) { damageAll(); moving = true; }
  }
  bool any = !damage.empty() || !changed.empty() || fading || ending;
  for (auto& w : wins) any |= !w->changed.empty();
  if (!any) { frameRun = 0; return; }
  const int least = software ? 11 : paced ? 3 : 6;
  if (real - lastFrame < least) {  // at most one frame per refresh, however fast programs draw
    if (!scheduled) { scheduled = true; app.timer(int(least + 1 - (real - lastFrame)), [this] { scheduled = false; }); }
    return;
  }
  judge(moving, double(real - lastFrame));
  lastFrame = real;
  for (auto& w : wins) {
    if (!w->mapped || w->inputOnly) continue;
    if (w->stale && w->damageId) XDamageSubtract(dpy, w->damageId, None, None);
  }
  XSync(dpy, False);
  glEnable(GL_SCISSOR_TEST);
  for (auto& w : wins) if (w->mapped && w->desktop && w->stale) updateWallpaperBlur(*w);

  // From the bottom up: what changed, and which glass has to look at it again. Only then is what lies behind it blurred anew
  for (auto& w : wins) {
    if (!w->mapped || w->inputOnly) { w->changed.clear(); continue; }
    if (Box need = glassNeed(*w); !need.empty()) {
      Box g = {need.x1 - app.px(12), need.y1 - app.px(12), need.x2 + app.px(12), need.y2 + app.px(12)}, has = w->blurred;
      bool holds = need.x1 >= has.x1 && need.y1 >= has.y1 && need.x2 <= has.x2 && need.y2 <= has.y2;
      if (!w->blurOk || !holds || changed.touches(g)) {
        w->blurOk = false;
        int m = app.px(40);
        damage.add(meet({need.x1 - m, need.y1 - m, need.x2 + m, need.y2 + m}, {0, 0, W, H}));
        changed.add(need);
      }
    }
    changed.add(w->changed);
    w->changed.clear();
  }
  damage.add(changed);
  Region drawn = damage;
  damage.clear(); changed.clear();
  const Win* lock = nullptr;
  for (auto& w : wins) if (w->mapped && w->lock && !w->animating()) lock = w.get();  // alone, except while it comes and goes
  if (lock && !waking) fading = false;
  for (Box d : drawn.boxes) {  // while only colours fade, the scene itself stays as it is
    // Start at the topmost window that hides everything below
    size_t first = 0;
    if (!lock) for (size_t i = wins.size(); i--;) {
      Win& w = *wins[i];
      if (w.mapped && !w.inputOnly && (w.depth == 24 || w.desktop) && !w.animating() && !(w.desktop && nudging) && w.look.radius == 0 && w.x <= d.x1 && w.y <= d.y1 && w.x + w.w >= d.x2 && w.y + w.h >= d.y2) { first = i; break; }
    }
    glBindFramebuffer(GL_FRAMEBUFFER, sceneFbo);
    glViewport(0, 0, W, H);
    scissor(d);
    if (!first) { Color c = rgb(0x1B2030); glClearColor(float(c.r), float(c.g), float(c.b), 1); glClear(GL_COLOR_BUFFER_BIT); }
    for (size_t i = first; i < wins.size(); i++) {
      Win& w = *wins[i];
      if (!w.mapped || w.inputOnly || (lock && &w != lock) || meet(extent(w), d).empty()) continue;
      draw(w, d);
    }
    if (pre.a > 0.01 && !lock) {
      Color ac = theme().accent;
      glUseProgram(glass);
      glBindTexture(GL_TEXTURE_2D, wallTex);
      set(glass, "seen", 0, 0, W, H);
      set(glass, "size", W, H); set(glass, "opacity", pre.a * 0.42); set(glass, "px", 2 * app.scale); set(glass, "clipRadius", 0);
      double g = 5 * app.scale;
      set(glass, "rect", pre.x + g, pre.y + g, pre.w - 2 * g, pre.h - 2 * g); set(glass, "radius", 14 * app.scale); set(glass, "tint", ac.r, ac.g, ac.b, 0.45);
      set(glass, "vivid", 1.4); set(glass, "sheen", 0.1); set(glass, "lens", 0); set(glass, "bezel", 18); set(glass, "rim", 1.4);
      quad(pre.x, pre.y, pre.w, pre.h);
    }
  }
  // Show it
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glViewport(0, 0, W, H);
  static bool sub = epoxy_has_glx_extension(dpy, app.screen, "GLX_MESA_copy_sub_buffer");
  double left = 0, gain = ending ? 1 - both((now - endFrom) / 340.0) : 1;
  if (fading) {
    if (waking) {  // the first picture of the desktop is complete once wallpaper, dock and menu bar are there
      int there = 0;
      bool wall = false;
      for (auto& w : wins) if (w->mapped && !w->inputOnly) { there++; wall |= w->desktop; }
      if ((wall && there >= 3) || lock || real - started > 4000) { waking = false; holdUntil = real + 60; }
      fadeFrom = now;
    }
    if (real < holdUntil) fadeFrom = now;
    left = 1 - both((now - fadeFrom) / 420.0);
    if (left <= 0) { fading = false; dropTarget(beforeTex, beforeFbo); resizing = std::max(resizing, 1); }
    moving = true;
  }
  if (gain > 0 && gain < 1) moving = true;
  static bool ages = !software && epoxy_has_glx_extension(dpy, app.screen, "GLX_EXT_buffer_age");
  bool still = !resizing && !fading && !ending, part = software && sub && still;
  Region show;
  if (part) show = drawn;
  else if (unsigned age = 0; ages && still && (glXQueryDrawable(dpy, out, GLX_BACK_BUFFER_AGE_EXT, &age), age > 0 && age <= 4)) {
    show = drawn;  // this buffer still holds the picture of some frames ago
    for (unsigned i = 0; i + 1 < age; i++) show.add(past[i]);
  } else show.add({0, 0, W, H});
  for (int i = 3; i > 0; i--) past[i] = std::move(past[i - 1]);
  past[0] = still ? drawn : Region{{{0, 0, W, H}}};
  glDisable(GL_BLEND);
  glUseProgram(copy);
  glBindTexture(GL_TEXTURE_2D, sceneTex);
  set(copy, "size", W, H); set(copy, "alpha", 1); set(copy, "gain", gain);
  for (Box d : show.boxes) { scissor(d); quad(0, 0, W, H); }
  glEnable(GL_BLEND);
  if (left > 0) { glBindTexture(GL_TEXTURE_2D, beforeTex); set(copy, "alpha", left); quad(0, 0, W, H); }
  if (part) { for (Box d : show.boxes) glXCopySubBufferMESA(dpy, out, d.x1, H - d.y2, d.x2 - d.x1, d.y2 - d.y1); glFlush(); }
  else {
    glXSwapBuffers(dpy, out);
    if (paced) { awaiting = true; swapped = nowMs(); }
  }
  if (resizing) { resizing--; damageAll(); }

  for (size_t i = 0; i < wins.size(); i++) {
    Win& w = *wins[i];
    if (w.born && now - w.born > span(w)) { hurt(w); w.born = 0; w.arrive = Arrive::Open; moving = true; }
    if (w.morph && now - w.morph > MorphTime) { hurt(w); dropOld(w); moving = true; }
    if (w.dying && now - w.dying > span(w)) { changed.add(meet(extent(w), {0, 0, W, H})); release(w); wins.erase(wins.begin() + i--); moving = true; }
  }
  if ((moving || !damage.empty() || !changed.empty()) && !scheduled) { scheduled = true; app.timer(software ? 12 : paced ? 100 : 2, [this] { scheduled = false; }); }
}
