// perch-desktop: wallpaper and the icons of ~/Desktop.
#include "dialog.h"
#include <X11/Xatom.h>
#include <algorithm>
#include <cairo/cairo-xlib.h>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace perch;

class Desk : public View {
 public:
  struct Item { string name, path, icon; int kind; };  // kind 0 folder or file, 1 application
  vector<Item> items;
  vector<DesktopApp> apps;
  int selected = -1;
  Pixmap wall = 0;
  cairo_surface_t* wallSurface = nullptr;
  string wallKey;

  Desk(int W, int H) : View("Desktop", W / App::get().scale, H / App::get().scale, Desktop) {
    moveResize(0, 0, W, H);
    scan();
    prepareWall();
    show();
  }
  string dir() const { return home() + "/Desktop"; }
  void scan() {
    items.clear();
    apps = installedApps();
    if (liveSession())  // running from the medium: offer to install
      for (auto& a : apps) if (a.id == "perch-install.desktop") items.push_back({a.name, a.id, a.icon, 1});
    vector<string> names;
    if (DIR* d = opendir(dir().c_str())) {
      while (dirent* e = readdir(d)) if (e->d_name[0] != '.') names.push_back(e->d_name);
      closedir(d);
    }
    std::sort(names.begin(), names.end(), [](auto& a, auto& b) { return lower(a) < lower(b); });
    for (auto& n : names) {
      struct stat st;
      if (stat((dir() + "/" + n).c_str(), &st)) continue;
      items.push_back({n, dir() + "/" + n, fileIcon(n, S_ISDIR(st.st_mode), st.st_mode & 0100), 0});
    }
    selected = -1;
    redraw();
  }
  void prepareWall() {
    App& a = App::get();
    string key = config::get("wallpaper", "tide") + std::to_string(pw) + "x" + std::to_string(ph);
    for (auto& s : a.screens()) key += " " + std::to_string(s.x) + "," + std::to_string(s.y) + "," + std::to_string(s.w);
    if (key == wallKey) return;
    wallKey = key;
    if (wallSurface) { cairo_surface_destroy(wallSurface); XFreePixmap(a.dpy, wall); }
    wall = XCreatePixmap(a.dpy, a.root, pw, ph, DefaultDepth(a.dpy, a.screen));
    wallSurface = cairo_xlib_surface_create(a.dpy, wall, a.visual, pw, ph);
    cairo_t* cr = cairo_create(wallSurface);
    for (auto& s : a.screens()) {
      cairo_save(cr);
      cairo_rectangle(cr, s.x, s.y, s.w, s.h);
      cairo_clip(cr);
      cairo_translate(cr, s.x, s.y);
      drawWallpaper(cr, s.w, s.h, config::get("wallpaper", "tide"));
      cairo_restore(cr);
    }
    cairo_destroy(cr);
    // Also behind everything else, so nothing flashes black while programs start
    XSetWindowBackgroundPixmap(a.dpy, a.root, wall);
    XClearWindow(a.dpy, a.root);
    redraw();
  }
  void open(int i) {
    if (i < 0 || i >= int(items.size())) return;
    if (items[i].kind == 1) { for (auto& a : apps) if (a.id == items[i].path) a.start(); }
    else openPath(items[i].path);
  }
  void paint(Canvas& c) override {
    cairo_save(c.cr);
    cairo_scale(c.cr, 1 / App::get().scale, 1 / App::get().scale);
    cairo_set_source_surface(c.cr, wallSurface, 0, 0);
    cairo_paint(c.cr);
    cairo_restore(c.cr);
    zone(c, {0, 0, w, h}, [this](const Mouse& m) { selected = -1; if (m.button == 3) menu(m); });
    double ox = 0, oy = 0, availH = h;
    for (auto& s : App::get().screens()) if (s.primary) { ox = s.x / App::get().scale; oy = s.y / App::get().scale; availH = s.h / App::get().scale; }
    double right = w;
    for (auto& s : App::get().screens()) if (s.primary) right = (s.x + s.w) / App::get().scale;
    (void)ox;
    const double cw = 104, ch = 108;
    int rows = std::max(1, int((availH - 40 - 90) / ch));
    for (size_t i = 0; i < items.size(); i++) {  // columns from the right edge, as papers on a desk
      Rect r{right - 10 - cw * double(i / rows + 1), oy + 42 + ch * double(i % rows), cw, ch};
      bool on = int(i) == selected;
      Rect ir{r.x + cw / 2 - 32, r.y + 7, 64, 64};
      if (on) { c.fill(ir.inset(-5), rgb(0x000000, 0.26), 12); c.stroke(ir.inset(-5), rgb(0xFFFFFF, 0.25), 12); }
      if (items[i].kind == 1) drawAppIcon(c, items[i].icon, items[i].name, ir); else c.icon(items[i].icon, ir, rgb(0xFFFFFF));
      double tw = std::min(cw - 4, c.textWidth(items[i].name, {12.5, true}) + 14);
      Rect tr{r.x + (cw - tw) / 2, r.y + 79, tw, 21};
      if (on) c.fill(tr, theme().accent, 7);
      else c.fill(tr, rgb(0x0A1428, 0.42), 7);  // readable on light and dark pictures
      c.text(items[i].name, tr.inset(6, 0), rgb(0xFFFFFF), {12.5, true, false, false, 0});
      zone(c, {r.x + 8, r.y + 2, cw - 16, ch - 6}, [this, i](const Mouse& m) {
        selected = int(i);
        if (m.button == 1 && m.clicks == 2) open(int(i));
        if (m.button == 3) App::get().menu(m.rootX, m.rootY, {{"Open", [this, i] { open(int(i)); }}});
      });
    }
  }
  void menu(const Mouse& m) {
    App::get().menu(m.rootX, m.rootY, {
      {"Open Terminal Here", [this] { launch({"perch-term"}, dir()); }},
      {"Show in Files", [this] { launch({"perch-files", dir()}); }},
      {"New Folder", [this] {
        string p = dir() + "/New folder";
        for (int i = 2; mkdir(p.c_str(), 0755) && errno == EEXIST && i < 100; i++) p = dir() + "/New folder " + std::to_string(i);
      }},
      {"", nullptr},
      {"Change Wallpaper…", [] { launch({"perch-settings", "wallpaper"}); }},
      {"Display Settings…", [] { launch({"perch-settings", "display"}); }},
    });
  }
  bool key(const Key& k) override {
    int n = int(items.size());
    if (k.sym == XK_Down) selected = std::min(n - 1, selected + 1);
    else if (k.sym == XK_Up) selected = std::max(0, selected - 1);
    else if (k.sym == XK_Return) open(selected);
    else if (k.sym == XK_Escape) selected = -1;
    else return false;
    return true;
  }
  void closeRequest() override {}
};

// The pictures of the boot menu and the start screen, made once when the packages are built
static int bootArt(const string& dir) {
  bool ok = true;
  auto draw = [&](const char* name, int w, int h, std::function<void(Canvas&)> f, bool clear = true) {
    cairo_surface_t* s = cairo_image_surface_create(clear ? CAIRO_FORMAT_ARGB32 : CAIRO_FORMAT_RGB24, w, h);
    Canvas c(cairo_create(s));
    f(c);
    ok &= cairo_surface_write_to_png(s, (dir + "/" + name + ".png").c_str()) == CAIRO_STATUS_SUCCESS;
    cairo_destroy(c.cr);
    cairo_surface_destroy(s);
  };
  draw("background", 1920, 1200, [](Canvas& c) {
    drawWallpaper(c.cr, 1920, 1200, "tide");
    cairo_pattern_t* p = cairo_pattern_create_linear(0, 0, 0, 1200);
    cairo_pattern_add_color_stop_rgba(p, 0, 0.045, 0.06, 0.14, 0.90);  // dark enough for white menu text
    cairo_pattern_add_color_stop_rgba(p, 1, 0.02, 0.03, 0.08, 0.70);
    cairo_set_source(c.cr, p);
    cairo_paint(c.cr);
    cairo_pattern_destroy(p);
  }, false);
  draw("logo", 128, 128, [](Canvas& c) { c.icon("bird", {4, 4, 120, 120}, rgb(0xFFFFFF)); });
  draw("bird", 360, 360, [](Canvas& c) { c.icon("bird", {4, 4, 352, 352}, rgb(0xFFFFFF)); });
  draw("dot", 48, 48, [](Canvas& c) { c.fill({1, 1, 46, 46}, rgb(0xFFFFFF), 23); });
  // The question for the passphrase of an encrypted disk. The start screen has no fonts, so its words are pictures too
  auto words = [&](const char* name, const char* text, double alpha) { draw(name, 1200, 60, [&](Canvas& c) { c.text(text, {0, 0, 1200, 60}, rgb(0xFFFFFF, alpha), {34, false, false, false, 0}); }); };
  words("ask", "Enter the passphrase of the disk", 0.92);
  words("again", "That was not right. Try again", 0.92);
  words("wait", "Opening the disk…", 0.65);
  draw("field", 720, 96, [](Canvas& c) { c.fill({2, 2, 716, 92}, rgb(0xFFFFFF, 0.13), 46); c.stroke({2, 2, 716, 92}, rgb(0xFFFFFF, 0.30), 46, 2); });
  Color lit = rgb(0xFFFFFF, 0.17);
  draw("select_w", 14, 48, [&](Canvas& c) { c.fill({0, 0, 60, 48}, lit, 14); });
  draw("select_c", 8, 48, [&](Canvas& c) { c.fill({0, 0, 8, 48}, lit); });
  draw("select_e", 14, 48, [&](Canvas& c) { c.fill({-46, 0, 60, 48}, lit, 14); });
  return ok ? 0 : 1;
}

int main(int argc, char** argv) {
  if (argc == 3 && !strcmp(argv[1], "--boot-art")) return bootArt(argv[2]);
  App& app = App::get();
  if (!app.open("perch-desktop")) return 1;
  XSelectInput(app.dpy, app.root, PropertyChangeMask | StructureNotifyMask);
  Desk d(DisplayWidth(app.dpy, app.screen), DisplayHeight(app.dpy, app.screen));
  int in = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
  inotify_add_watch(in, d.dir().c_str(), IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO);
  app.watch(in, [&] { char b[4096]; while (read(in, b, sizeof b) > 0) {} d.scan(); });
  app.onConfig = [&] { d.prepareWall(); };
  app.watchScreens([&] {
    d.moveResize(0, 0, DisplayWidth(app.dpy, app.screen), DisplayHeight(app.dpy, app.screen));
    d.wallKey.clear();
    d.prepareWall();
  });
  return app.run();
}
