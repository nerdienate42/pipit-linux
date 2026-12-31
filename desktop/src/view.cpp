// perch-view: shows pictures and PDF documents.
#include "picture.h"
#include "print.h"
#include <cairo/cairo-pdf.h>
#include <climits>
#include <cmath>
#include <cstring>
#include <poppler.h>

using namespace perch;

namespace {
App& app = App::get();
string uriOf(const string& path) { char* u = g_filename_to_uri(path.c_str(), nullptr, nullptr); string s = u ? u : ""; g_free(u); return s; }

class Viewer : public View {
 public:
  string file, error;
  double zoom = 1, sx = 0, sy = 0;   // zoom is logical units per picture pixel or PDF point
  bool fit = true, full = false;
  int turn = 0;                      // quarter turns
  Rect area;
  Dialog dialog;
  Chooser chooser;
  PrintSheet printer;
  string note;
  int noteTimer = 0;

  // a picture
  cairo_surface_t *pic = nullptr, *small = nullptr;
  int smallW = 0, smallH = 0, settle = 0, frameTimer = 0;
  GdkPixbufAnimation* film = nullptr;
  GdkPixbufAnimationIter* frame = nullptr;
  vector<string> album;

  // a document
  PopplerDocument* doc = nullptr;
  struct Page { double w, h, y; };
  vector<Page> pages;
  struct Shot { cairo_surface_t* s; double zoom; long used; };
  std::map<int, Shot> shots, thumbs;
  long uses = 0;
  bool side = false, finding = false;
  double sideScroll = 0;
  TextField find;
  struct Hit { int page; Rect r; };
  vector<Hit> hits;
  int hit = -1, searching = -1, searchTimer = 0;
  struct Spot { int page = -1; double x = 0, y = 0; } from, to;
  bool selecting = false;

  explicit Viewer(const string& path) : View("Viewer", 900, 660) {
    find.placeholder = "Search the document";
    find.onChange = [this] { startSearch(); };
    find.onEnter = [this] { nextHit(1); };
    if (!path.empty()) load(path);
    show();
  }
  ~Viewer() override { clear(); }

  void say(const string& s) {
    note = s;
    if (noteTimer) app.cancel(noteTimer);
    noteTimer = app.timer(4000, [this] { noteTimer = 0; note = ""; redraw(); });
    redraw();
  }
  void clear() {
    if (pic) cairo_surface_destroy(pic);
    if (small) cairo_surface_destroy(small);
    pic = small = nullptr;
    if (frameTimer) app.cancel(frameTimer);
    frameTimer = 0;
    if (frame) g_object_unref(frame);
    if (film) g_object_unref(film);
    frame = nullptr; film = nullptr;
    dropShots();
    for (auto& [n, s] : thumbs) if (s.s) cairo_surface_destroy(s.s);
    thumbs.clear();
    if (doc) g_object_unref(doc);
    doc = nullptr;
    pages.clear(); hits.clear();
    hit = searching = -1;
    from = to = {};
    finding = false;
    focusField(nullptr);
  }
  void dropShots() { for (auto& [n, s] : shots) if (s.s) cairo_surface_destroy(s.s); shots.clear(); }

  // ---- opening

  void load(const string& path, const string& password = "") {
    clear();
    char r[PATH_MAX];
    file = realpath(path.c_str(), r) ? r : path;
    error = "";
    fit = true; turn = 0; sx = sy = 0; side = false;
    setTitle(file.substr(file.rfind('/') + 1));
    char head[5] = {};
    if (FILE* f = fopen(file.c_str(), "rb")) { if (fread(head, 1, 4, f)) {} fclose(f); }
    else { error = strerror(errno); redraw(); return; }
    if (!strncmp(head, "%PDF", 4) || (file.size() > 4 && lower(file.substr(file.size() - 4)) == ".pdf")) openDocument(password); else openPicture();
    redraw();
  }
  void openPicture() {
    if (lower(file).size() > 4 && lower(file.substr(file.size() - 4)) == ".gif") {
      film = gdk_pixbuf_animation_new_from_file(file.c_str(), nullptr);
      if (film && !gdk_pixbuf_animation_is_static_image(film)) { frame = gdk_pixbuf_animation_get_iter(film, nullptr); step(); }
      else if (film) { g_object_unref(film); film = nullptr; }
    }
    if (!pic) pic = loadPicture(file, 9000, &error);
    if (album.empty() || std::find(album.begin(), album.end(), file) == album.end()) {
      album.clear();
      string dir = file.substr(0, file.rfind('/') + 1);
      if (DIR* d = opendir(dir.c_str())) {
        while (dirent* e = readdir(d)) if (e->d_name[0] != '.' && isPicture(e->d_name)) album.push_back(dir + e->d_name);
        closedir(d);
      }
      std::sort(album.begin(), album.end(), [](auto& a, auto& b) { return lower(a) < lower(b); });
    }
  }
  void step() {
    if (!frame) return;
    gdk_pixbuf_animation_iter_advance(frame, nullptr);
    if (pic) cairo_surface_destroy(pic);
    pic = toSurface(gdk_pixbuf_animation_iter_get_pixbuf(frame));
    if (small) { cairo_surface_destroy(small); small = nullptr; }
    int ms = gdk_pixbuf_animation_iter_get_delay_time(frame);
    frameTimer = ms < 0 ? 0 : app.timer(std::max(20, ms), [this] { frameTimer = 0; step(); });
    redraw();
  }
  void openDocument(const string& password) {
    GError* e = nullptr;
    doc = poppler_document_new_from_file(uriOf(file).c_str(), password.empty() ? nullptr : password.c_str(), &e);
    if (!doc) {
      if (e && g_error_matches(e, POPPLER_ERROR, POPPLER_ERROR_ENCRYPTED)) {
        error = "This document is locked with a password";
        string f = file;
        dialog.prompt(this, password.empty() ? "This document needs a password" : "That password is not right", "", "Open", [this, f](string p) { if (!p.empty()) load(f, p); });
        dialog.input.secret = true;
      } else error = e ? e->message : "The document cannot be read";
      g_clear_error(&e);
      return;
    }
    double y = 0;
    for (int i = 0; i < poppler_document_get_n_pages(doc); i++) {
      double pw = 595, ph = 842;
      if (PopplerPage* p = poppler_document_get_page(doc, i)) { poppler_page_get_size(p, &pw, &ph); g_object_unref(p); }
      pages.push_back({std::max(1.0, pw), std::max(1.0, ph), y});
      y += ph;
    }
    side = pages.size() > 1;
  }
  void go(int d) {
    auto i = std::find(album.begin(), album.end(), file);
    if (album.size() < 2 || i == album.end()) return;
    int n = int(album.size());
    load(album[(int(i - album.begin()) + d + n) % n]);
  }

  // ---- geometry

  static constexpr double Gap = 14;
  double pw(int i) const { return turn % 2 ? pages[i].h : pages[i].w; }
  double ph(int i) const { return turn % 2 ? pages[i].w : pages[i].h; }
  double picW() const { return turn % 2 ? cairo_image_surface_get_height(pic) : cairo_image_surface_get_width(pic); }
  double picH() const { return turn % 2 ? cairo_image_surface_get_width(pic) : cairo_image_surface_get_height(pic); }
  double contentW() const { if (pic) return picW() * zoom; double m = 0; for (int i = 0; i < int(pages.size()); i++) m = std::max(m, pw(i)); return m * zoom + 2 * Gap; }
  double contentH() const { if (pic) return picH() * zoom; double t = Gap; for (int i = 0; i < int(pages.size()); i++) t += ph(i) * zoom + Gap; return t; }
  double top(int n) const { double t = Gap; for (int i = 0; i < n; i++) t += ph(i) * zoom + Gap; return t; }
  double fitting() const {
    if (pic) { double k = std::min((area.w - (full ? 0 : 24)) / picW(), (area.h - (full ? 0 : 24)) / picH()); return std::min(k, full ? 4.0 : 1 / app.scale); }
    double m = 1;
    for (int i = 0; i < int(pages.size()); i++) m = std::max(m, pw(i));
    return std::min((area.w - 2 * Gap - 12) / m, 1.7);
  }
  double goX = -1, goY = -1, wasX = 0, wasY = 0;  // where the wheel sent the page, and where it was then
  void wheelBy(double dx, double dy) {
    if (goY < 0 || wasX != sx || wasY != sy) { goX = sx; goY = sy; }
    goX = std::clamp(goX + dx, 0.0, std::max(0.0, contentW() - area.w));
    goY = std::clamp(goY + dy, 0.0, std::max(0.0, contentH() - area.h));
    wasX = sx; wasY = sy;
    redraw();
  }
  void glide() {
    if (goY < 0) return;
    if (wasX != sx || wasY != sy || std::abs(goX - sx) + std::abs(goY - sy) < 0.5) { if (wasX == sx && wasY == sy) { sx = goX; sy = goY; } goY = -1; return; }
    double k = 1 - std::pow(0.80, frameStep);
    sx += (goX - sx) * k; sy += (goY - sy) * k;
    wasX = sx; wasY = sy;
    animate();
  }
  void clampScroll() {
    sx = std::clamp(sx, 0.0, std::max(0.0, contentW() - area.w));
    sy = std::clamp(sy, 0.0, std::max(0.0, contentH() - area.h));
  }
  void setZoom(double z, double atX = -1, double atY = -1) {
    if (!pic && !doc) return;
    if (atX < 0) { atX = area.w / 2; atY = doc ? 0 : area.h / 2; }
    double lead = doc ? 0 : 1;  // pictures smaller than the window are centred
    double ox = lead * std::max(0.0, (area.w - contentW()) / 2), oy = lead * std::max(0.0, (area.h - contentH()) / 2);
    double cx = (sx + atX - ox) / contentW(), cy = (sy + atY - oy) / contentH();
    zoom = std::clamp(z, 0.05, doc ? 6.0 : 16.0);
    fit = false;
    sx = cx * contentW() - atX; sy = cy * contentH() - atY;
    clampScroll();
    redraw();
  }
  int current() const {
    double t = Gap;
    for (int i = 0; i < int(pages.size()); i++) { t += ph(i) * zoom + Gap; if (t > sy + area.h / 3) return i; }
    return std::max(0, int(pages.size()) - 1);
  }
  void toPage(int n) { if (n >= 0 && n < int(pages.size())) { sy = top(n) - Gap; clampScroll(); redraw(); } }
  void rotate(int d) { turn = (turn + d + 4) % 4; dropShots(); hits.clear(); from = to = {}; if (small) { cairo_surface_destroy(small); small = nullptr; } redraw(); }

  // ---- drawing pages

  // Page coordinates (points, unturned) to the turned page, at zoom 1
  void turnMatrix(cairo_t* cr, int i) const {
    if (turn == 1) { cairo_translate(cr, pages[i].h, 0); cairo_rotate(cr, M_PI / 2); }
    else if (turn == 2) { cairo_translate(cr, pages[i].w, pages[i].h); cairo_rotate(cr, M_PI); }
    else if (turn == 3) { cairo_translate(cr, 0, pages[i].w); cairo_rotate(cr, -M_PI / 2); }
  }
  cairo_surface_t* render(int i, double k) {
    int W = std::max(1, int(std::lround(pw(i) * k))), H = std::max(1, int(std::lround(ph(i) * k)));
    cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, W, H);
    cairo_t* cr = cairo_create(s);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_paint(cr);
    cairo_scale(cr, W / pw(i), H / ph(i));
    turnMatrix(cr, i);
    if (PopplerPage* p = poppler_document_get_page(doc, i)) { poppler_page_render(p, cr); g_object_unref(p); }
    cairo_destroy(cr);
    return s;
  }
  // One page is drawn per frame; until then an older size of it is shown
  cairo_surface_t* shot(int i, bool& budget) {
    double k = zoom * app.scale;
    double most = 5000 / std::max(pw(i), ph(i));
    k = std::min(k, most);
    auto s = shots.find(i);
    if (s != shots.end() && std::abs(s->second.zoom - k) < 1e-9) { s->second.used = ++uses; return s->second.s; }
    if (!budget) { animate(); return s != shots.end() ? s->second.s : nullptr; }
    budget = false;
    cairo_surface_t* n = render(i, k);
    if (s != shots.end()) cairo_surface_destroy(s->second.s);
    shots[i] = {n, k, ++uses};
    while (shots.size() > 6) {
      auto old = shots.begin();
      for (auto j = shots.begin(); j != shots.end(); ++j) if (j->second.used < old->second.used) old = j;
      cairo_surface_destroy(old->second.s);
      shots.erase(old);
    }
    animate();
    return n;
  }
  Spot spotAt(double x, double y) const {  // window to page points
    double t = area.y + Gap - sy;
    int n = int(pages.size());
    for (int i = 0; i < n; i++) {
      double hh = ph(i) * zoom;
      if (y < t + hh + Gap / 2 || i == n - 1) {
        double px = (x - pageX(i)) / zoom, py = (y - t) / zoom, a = px, b = py;
        if (turn == 1) { a = py; b = pages[i].h - px; } else if (turn == 2) { a = pages[i].w - px; b = pages[i].h - py; } else if (turn == 3) { a = pages[i].w - py; b = px; }
        return {i, a, b};
      }
      t += hh + Gap;
    }
    return {};
  }
  double pageX(int i) const { return area.x + std::max(Gap, (area.w - pw(i) * zoom) / 2) - sx; }
  bool selectionOn(int i, PopplerRectangle& r) const {
    if (from.page < 0 || to.page < 0 || (from.page == to.page && std::hypot(from.x - to.x, from.y - to.y) < 2)) return false;
    Spot a = from, b = to;
    if (b.page < a.page) std::swap(a, b);
    if (i < a.page || i > b.page) return false;
    r = {i == a.page ? a.x : 0, i == a.page ? a.y : 0, i == b.page ? b.x : pages[i].w, i == b.page ? b.y : pages[i].h};
    return true;
  }
  string selectedText() const {
    string s;
    if (!doc) return s;
    for (int i = 0; i < int(pages.size()); i++) {
      PopplerRectangle r;
      if (!selectionOn(i, r)) continue;
      PopplerPage* p = poppler_document_get_page(doc, i);
      char* t = poppler_page_get_selected_text(p, POPPLER_SELECTION_GLYPH, &r);
      if (t) { if (!s.empty()) s += "\n"; s += t; }
      g_free(t);
      g_object_unref(p);
    }
    return s;
  }
  bool follow(const Mouse& m) {  // links
    Spot s = spotAt(m.x, m.y);
    if (s.page < 0) return false;
    PopplerPage* p = poppler_document_get_page(doc, s.page);
    GList* l = poppler_page_get_link_mapping(p);
    bool done = false;
    for (GList* i = l; i && !done; i = i->next) {
      auto* k = static_cast<PopplerLinkMapping*>(i->data);
      double y = pages[s.page].h - s.y;
      if (s.x < k->area.x1 || s.x > k->area.x2 || y < k->area.y1 || y > k->area.y2 || !k->action) continue;
      if (k->action->type == POPPLER_ACTION_URI && k->action->uri.uri) {
        string u = k->action->uri.uri;
        if (u.rfind("http://", 0) == 0 || u.rfind("https://", 0) == 0) { launch({"xdg-open", u}); done = true; }
      } else if (k->action->type == POPPLER_ACTION_GOTO_DEST && k->action->goto_dest.dest) {
        PopplerDest* d = k->action->goto_dest.dest;
        int page = d->page_num;
        if (d->type == POPPLER_DEST_NAMED && d->named_dest) if (PopplerDest* n = poppler_document_find_dest(doc, d->named_dest)) { page = n->page_num; poppler_dest_free(n); }
        if (page > 0) { toPage(page - 1); done = true; }
      }
    }
    poppler_page_free_link_mapping(l);
    g_object_unref(p);
    return done;
  }

  // ---- searching, a few pages at a time

  void startSearch() {
    hits.clear();
    hit = -1;
    if (searchTimer) app.cancel(searchTimer);
    searchTimer = 0;
    searching = find.text.empty() ? -1 : 0;
    if (searching == 0) searchTimer = app.timer(120, [this] { searchSome(); });
    redraw();
  }
  void searchSome() {
    searchTimer = 0;
    timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    int now = current();
    while (searching >= 0 && searching < int(pages.size())) {
      PopplerPage* p = poppler_document_get_page(doc, searching);
      GList* l = poppler_page_find_text(p, find.text.c_str());
      for (GList* i = l; i; i = i->next) {
        auto* r = static_cast<PopplerRectangle*>(i->data);
        double H = pages[searching].h;
        hits.push_back({searching, {r->x1, H - std::max(r->y1, r->y2), r->x2 - r->x1, std::abs(r->y2 - r->y1)}});
        if (hit < 0 && searching >= now) { hit = int(hits.size()) - 1; showHit(); }
        poppler_rectangle_free(r);
      }
      g_list_free(l);
      g_object_unref(p);
      if (++searching >= int(pages.size())) { searching = -1; if (hit < 0 && !hits.empty()) { hit = 0; showHit(); } break; }
      clock_gettime(CLOCK_MONOTONIC, &b);
      if ((b.tv_sec - a.tv_sec) * 1000 + (b.tv_nsec - a.tv_nsec) / 1000000 > 25) { searchTimer = app.timer(1, [this] { searchSome(); }); break; }
    }
    redraw();
  }
  void nextHit(int d) { if (hits.empty()) return; hit = (hit + d + int(hits.size())) % int(hits.size()); showHit(); redraw(); }
  void showHit() {
    auto& h = hits[hit];
    double y = top(h.page) + (turn ? 0 : h.r.y * zoom);
    if (y < sy + 40 || y > sy + area.h - 80) sy = y - area.h / 3;
    clampScroll();
  }

  // ---- actions

  void print() {
    if (!pic && !doc) return;
    string name = file.substr(file.rfind('/') + 1);
    printer.start(this, name, bool(doc), [this](PrintSheet::Job) {
      if (doc) return file;
      string out = PrintSheet::scratchFile();
      bool wide = picW() > picH();
      double W = wide ? 842 : 595, H = wide ? 595 : 842, m = 28;
      cairo_surface_t* s = cairo_pdf_surface_create(out.c_str(), W, H);
      cairo_t* cr = cairo_create(s);
      double k = std::min((W - 2 * m) / picW(), (H - 2 * m) / picH());
      cairo_translate(cr, (W - picW() * k) / 2, (H - picH() * k) / 2);
      cairo_scale(cr, k, k);
      placePicture(cr);
      cairo_paint(cr);
      cairo_destroy(cr);
      cairo_surface_finish(s);
      bool ok = cairo_surface_status(s) == CAIRO_STATUS_SUCCESS;
      cairo_surface_destroy(s);
      return ok ? out : string();
    }, [this](string s) { say(s); });
  }
  void placePicture(cairo_t* cr) const {  // sets the turned picture as the source
    int w0 = cairo_image_surface_get_width(pic), h0 = cairo_image_surface_get_height(pic);
    if (turn == 1) { cairo_translate(cr, h0, 0); cairo_rotate(cr, M_PI / 2); }
    else if (turn == 2) { cairo_translate(cr, w0, h0); cairo_rotate(cr, M_PI); }
    else if (turn == 3) { cairo_translate(cr, 0, w0); cairo_rotate(cr, -M_PI / 2); }
    cairo_set_source_surface(cr, pic, 0, 0);
  }
  void trash() {
    if (!pic || file.empty()) return;
    GFile* f = g_file_new_for_path(file.c_str());
    GError* e = nullptr;
    bool ok = g_file_trash(f, nullptr, &e);
    g_object_unref(f);
    if (!ok) { dialog.ask(this, "Cannot move to the trash", e ? e->message : "", {{"OK", nullptr, Primary}}); g_clear_error(&e); return; }
    auto i = std::find(album.begin(), album.end(), file);
    size_t at = i == album.end() ? 0 : size_t(i - album.begin());
    if (i != album.end()) album.erase(i);
    if (album.empty()) app.quit(); else load(album[at % album.size()]);
    say("Moved to the trash");
  }
  void openFile() {
    chooser.start(this, false, file.empty() ? home() + "/Pictures" : file.substr(0, file.rfind('/')), "", [this](string p) { load(p); });
  }
  void fullscreen() { full = !full; tell("_NET_WM_STATE", full, long(app.atom("_NET_WM_STATE_FULLSCREEN"))); fit = fit || pic; redraw(); }
  void showFind() { if (doc) { finding = true; find.set(find.text, true); focusField(&find); } }
  void endFind() { finding = false; hits.clear(); hit = searching = -1; focusField(nullptr); }

  vector<AppMenu> menus() override {
    if (dialog.open || chooser.open || printer.open) return {};
    bool any = pic || doc;
    AppMenu f{"File", {{"Open…", [this] { openFile(); }, true, false, "Ctrl O"}, {"Show in Files", [this] { launch({"perch-files", file.substr(0, file.rfind('/'))}); }, any}, {"", nullptr}, {"Print…", [this] { print(); }, any, false, "Ctrl P"}}};
    if (pic) { f.items.push_back({"Use as Wallpaper", [this] { say(useAsWallpaper(file) ? "This is your wallpaper now" : "This picture cannot be used"); }}); f.items.push_back({"Move to Trash", [this] { trash(); }, true, false, "Delete"}); }
    f.items.push_back({"", nullptr});
    f.items.push_back({"Close Window", [] { app.quit(); }, true, false, "Ctrl W"});
    AppMenu v{"View", {{"Fit to Window", [this] { fit = true; }, any, fit, "Ctrl 0"}, {"Actual Size", [this] { setZoom(doc ? 96 / 72.0 : 1 / app.scale); }, any, false, "Ctrl 1"}, {"Zoom In", [this] { setZoom(zoom * 1.25); }, any, false, "Ctrl +"}, {"Zoom Out", [this] { setZoom(zoom / 1.25); }, any, false, "Ctrl -"}, {"", nullptr},
                       {"Turn Left", [this] { rotate(-1); }, any, false, "Shift Ctrl R"}, {"Turn Right", [this] { rotate(1); }, any, false, "Ctrl R"}, {"", nullptr}, {"Page Previews", [this] { side = !side; }, bool(doc), side && doc}, {"Full Screen", [this] { fullscreen(); }, true, full, "F11"}}};
    if (doc) return {f, {"Edit", {{"Copy", [this] { app.copy(selectedText()); }, !selectedText().empty(), false, "Ctrl C"}, {"Find…", [this] { showFind(); }, true, false, "Ctrl F"}, {"Find Next", [this] { nextHit(1); }, !hits.empty(), false, "F3"}}}, v};
    return {f, v};
  }
  bool key(const Key& k) override {
    if (dialog.key(this, k) || chooser.key(this, k) || printer.key(this, k)) return true;
    KeySym s = k.sym >= XK_A && k.sym <= XK_Z ? k.sym + 32 : k.sym;
    if (k.sym == XK_Escape) { if (finding) endFind(); else if (full) fullscreen(); return true; }
    if (k.ctrl) {
      if (s == XK_o) openFile(); else if (s == XK_p) print(); else if (s == XK_w || s == XK_q) app.quit(); else if (s == XK_f) showFind();
      else if (s == XK_c) { string t = selectedText(); if (!t.empty()) app.copy(t); }
      else if (s == XK_plus || s == XK_equal || s == XK_KP_Add) setZoom(zoom * 1.25); else if (s == XK_minus || s == XK_KP_Subtract) setZoom(zoom / 1.25);
      else if (s == XK_0) { fit = true; } else if (s == XK_1) setZoom(doc ? 96 / 72.0 : 1 / app.scale);
      else if (s == XK_r) rotate(k.shift ? -1 : 1);
      else if (s == XK_Home) toPage(0); else if (s == XK_End) sy = 1e12;
      else return false;
      return true;
    }
    if (focus) return true;
    switch (s) {
      case XK_F11: case XK_f: fullscreen(); break;
      case XK_F3: nextHit(k.shift ? -1 : 1); break;
      case XK_Left: if (pic && contentW() <= area.w + 1) go(-1); else if (contentW() > area.w + 1) sx -= 60; else toPage(current() - 1); break;
      case XK_Right: if (pic && contentW() <= area.w + 1) go(1); else if (contentW() > area.w + 1) sx += 60; else toPage(current() + 1); break;
      case XK_Up: sy -= 60; break;
      case XK_Down: sy += 60; break;
      case XK_Page_Up: if (pic) go(-1); else sy -= area.h - 40; break;
      case XK_Page_Down: case XK_space: if (pic) go(1); else sy += (k.shift ? -1 : 1) * (area.h - 40); break;
      case XK_Home: sy = 0; break;
      case XK_End: sy = 1e12; break;
      case XK_Delete: trash(); break;
      case XK_plus: case XK_equal: setZoom(zoom * 1.25); break;
      case XK_minus: setZoom(zoom / 1.25); break;
    }
    if (pic || doc) clampScroll();
    return true;
  }
  void mouse(const Mouse& m) override {
    if (m.type == Mouse::Wheel && (pic || doc) && area.has(m.x, m.y)) {
      if (m.ctrl) setZoom(zoom * (m.wheel < 0 ? 1.15 : 1 / 1.15), m.x - area.x, m.y - area.y);
      else wheelBy(m.shift ? m.wheel * 70 : 0, m.shift ? 0 : m.wheel * 80);
    }
    if (m.type == Mouse::Release && selecting) { selecting = false; string t = selectedText(); if (!t.empty()) app.copy(t, true); }
    if (m.type == Mouse::Press && (m.button == 8 || m.button == 9) && pic) go(m.button == 8 ? -1 : 1);
  }
  double grabX = 0, grabY = 0;
  void press(const Mouse& m) {
    if (focus) focusField(nullptr);
    if (m.button == 3) {
      vector<MenuItem> v;
      if (doc) v = {{"Copy", [this] { app.copy(selectedText()); }, !selectedText().empty()}, {"Find…", [this] { showFind(); }}, {"", nullptr}};
      else if (pic) v = {{"Use as Wallpaper", [this] { say(useAsWallpaper(file) ? "This is your wallpaper now" : "This picture cannot be used"); }}, {"Move to Trash", [this] { trash(); }}, {"", nullptr}};
      if (pic || doc) v.push_back({"Print…", [this] { print(); }});
      v.push_back({"Full Screen", [this] { fullscreen(); }, true, full});
      app.menu(m.rootX, m.rootY, v);
      return;
    }
    if (m.clicks == 2 && pic) { if (fit) setZoom(std::max(zoom * 2, 1 / app.scale), m.x - area.x, m.y - area.y); else fit = true; return; }
    if (doc && m.button == 1) { if (follow(m)) return; selecting = true; from = to = spotAt(m.x, m.y); if (m.clicks == 2) selectWord(); return; }
    grabX = m.x + sx; grabY = m.y + sy;
  }
  void selectWord() {
    PopplerPage* p = poppler_document_get_page(doc, from.page);
    PopplerRectangle r{from.x, from.y, from.x + 0.1, from.y + 0.1};
    if (cairo_region_t* g = poppler_page_get_selected_region(p, 1, POPPLER_SELECTION_WORD, &r)) {
      cairo_rectangle_int_t b;
      cairo_region_get_extents(g, &b);
      if (b.width > 0) { from.x = b.x + 0.5; to.x = b.x + b.width - 0.5; from.y = to.y = b.y + b.height / 2.0; }
      cairo_region_destroy(g);
    }
    g_object_unref(p);
  }
  void drag(const Mouse& m) {
    if (selecting) {
      if (m.y < area.y) sy -= 20; else if (m.y > area.y + area.h) sy += 20;
      clampScroll();
      to = spotAt(m.x, m.y);
    } else if (pic) { sx = grabX - m.x; sy = grabY - m.y; clampScroll(); }
  }

  // ---- painting

  void paintPicture(Canvas& c) {
    double W = contentW(), H = contentH(), x = area.x + std::max(0.0, (area.w - W) / 2) - sx, y = area.y + std::max(0.0, (area.h - H) / 2) - sy;
    if (cairo_image_surface_get_format(pic) == CAIRO_FORMAT_ARGB32) {  // a checkerboard shows through
      Rect r = Rect{x, y, W, H}.meet(area);
      c.fill(r, rgb(0xFFFFFF));
      c.color(rgb(0x000000, 0.07));
      for (int j = 0; j * 12 < r.h; j++) for (int i = j % 2; i * 12 < r.w; i += 2) cairo_rectangle(c.cr, r.x + i * 12, r.y + j * 12, std::min(12.0, r.w - i * 12), std::min(12.0, r.h - j * 12));
      cairo_fill(c.cr);
    }
    int tw = int(std::lround(W * app.scale)), th = int(std::lround(H * app.scale));
    bool shrink = tw < picW() && tw > 0 && th > 0;
    if (shrink && small && smallW == tw && smallH == th) {
      cairo_save(c.cr);
      cairo_translate(c.cr, x, y);
      cairo_scale(c.cr, 1 / app.scale, 1 / app.scale);
      cairo_set_source_surface(c.cr, small, 0, 0);
      cairo_paint(c.cr);
      cairo_restore(c.cr);
      return;
    }
    cairo_save(c.cr);
    cairo_translate(c.cr, x, y);
    cairo_scale(c.cr, zoom, zoom);
    placePicture(c.cr);
    cairo_pattern_set_filter(cairo_get_source(c.cr), zoom * app.scale > 3 ? CAIRO_FILTER_NEAREST : shrink && film ? CAIRO_FILTER_GOOD : CAIRO_FILTER_BILINEAR);
    cairo_paint(c.cr);
    cairo_restore(c.cr);
    if (!shrink || film) return;
    if (settle) app.cancel(settle);  // the slow, fine scaling comes once the size rests
    settle = app.timer(60, [this, tw, th] {
      settle = 0;
      if (!pic) return;
      if (small) cairo_surface_destroy(small);
      small = cairo_image_surface_create(cairo_image_surface_get_format(pic), tw, th);
      cairo_t* cr = cairo_create(small);
      cairo_scale(cr, tw / picW(), th / picH());
      placePicture(cr);
      cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
      cairo_paint(cr);
      cairo_destroy(cr);
      smallW = tw; smallH = th;
      redraw();
    });
  }
  void paintPages(Canvas& c) {
    bool budget = true;
    double t = area.y + Gap - sy;
    for (int i = 0; i < int(pages.size()); i++) {
      double W = pw(i) * zoom, H = ph(i) * zoom, x = pageX(i);
      if (t + H > area.y && t < area.y + area.h) {
        for (int k = 5; k > 0; k--) c.fill({x - k, t - k + 2, W + 2 * k, H + 2 * k}, rgb(0x000000, 0.018), 4 + k);
        c.fill({x, t, W, H}, rgb(0xFFFFFF));
        if (cairo_surface_t* s = shot(i, budget)) {
          cairo_save(c.cr);
          cairo_translate(c.cr, x, t);
          cairo_scale(c.cr, W / cairo_image_surface_get_width(s), H / cairo_image_surface_get_height(s));
          cairo_set_source_surface(c.cr, s, 0, 0);
          cairo_paint(c.cr);
          cairo_restore(c.cr);
        }
        cairo_save(c.cr);
        cairo_rectangle(c.cr, x, t, W, H);
        cairo_clip(c.cr);
        cairo_translate(c.cr, x, t);
        cairo_scale(c.cr, zoom, zoom);
        turnMatrix(c.cr, i);
        for (size_t n = 0; n < hits.size(); n++) if (hits[n].page == i) c.fill(hits[n].r.inset(-1), int(n) == hit ? rgb(0xFF9500, 0.55) : rgb(0xFFD60A, 0.40), 2);
        PopplerRectangle r;
        if (selectionOn(i, r)) {
          PopplerPage* p = poppler_document_get_page(doc, i);
          if (cairo_region_t* g = poppler_page_get_selected_region(p, 1, POPPLER_SELECTION_GLYPH, &r)) {
            Color a = theme().accent;
            a.a = 0.32;
            c.color(a);
            for (int n = 0; n < cairo_region_num_rectangles(g); n++) { cairo_rectangle_int_t b; cairo_region_get_rectangle(g, n, &b); cairo_rectangle(c.cr, b.x, b.y, b.width, b.height); }
            cairo_fill(c.cr);
            cairo_region_destroy(g);
          }
          g_object_unref(p);
        }
        cairo_restore(c.cr);
      }
      t += H + Gap;
    }
  }
  void paintSide(Canvas& c, Rect r) {
    const Theme& t = theme();
    c.glass({r.x, 0, r.w, h}, 0, Glass::Sidebar);
    c.fill({r.x + r.w - 1, 0, 1, h}, t.hair);
    double tw = 104, y = r.y + 4 - sideScroll, total = 8;
    int now = current();
    bool budget = true;
    c.clip(r);
    for (int i = 0; i < int(pages.size()); i++) {
      double th = std::min(190.0, tw * pages[i].h / pages[i].w), step = th + 32;
      total += step;
      if (y + step > r.y && y < r.y + r.h) {
        Rect b{r.x + (r.w - tw) / 2, y + 6, tw, th};
        if (i == now) c.fill({b.x - 10, y, tw + 20, step - 2}, Color{t.ink.r, t.ink.g, t.ink.b, 0.10}, 10);
        c.fill(b, rgb(0xFFFFFF));
        auto s = thumbs.find(i);
        if (s == thumbs.end() && budget) {
          budget = false;
          int keep = turn;
          turn = 0;
          s = thumbs.insert({i, {render(i, tw * app.scale / pages[i].w), 0, 0}}).first;
          turn = keep;
          animate();
        } else if (s == thumbs.end()) animate();
        if (s != thumbs.end()) c.image(s->second.s, b);
        c.stroke(b, t.hair, 1);
        c.text(std::to_string(i + 1), {b.x, b.y + th + 2, tw, 20}, i == now ? t.glassInk : t.glassDim, {11.5, i == now, false, false, 0});
        zone(c, {b.x - 10, y, tw + 20, step - 2}, [this, i](const Mouse&) { toPage(i); });
      }
      y += step;
    }
    c.unclip();
    scrollbar(c, r, sideScroll, total);
  }
  void paint(Canvas& c) override {
    const Theme& t = theme();
    double sw = doc && side && !full && w > 480 ? 168 : 0, bar = full ? 0 : BarH;
    area = {sw, bar, w - sw, h - bar};
    if (fit && (pic || doc)) { double z = fitting(); if (z != zoom && doc) { double k = contentH() > 0 ? sy / contentH() : 0; zoom = z; sy = k * contentH(); } zoom = z; }
    if (pic || doc) { glide(); double x = sx, y = sy; clampScroll(); if (goY >= 0 && (x != sx || y != sy)) goY = -1; }
    c.fill({sw, 0, w - sw, h}, full ? rgb(0x000000) : pic ? mix(t.bg, t.ink, 0.035) : mix(t.bg, t.ink, 0.07));
    c.clip(area);
    zone(c, area, [this](const Mouse& m) { press(m); }, [this](const Mouse& m) { drag(m); });
    if (pic) paintPicture(c); else if (doc) paintPages(c);
    c.unclip();
    if (!pic && !doc) {
      c.icon("picture", {w / 2 - 32, h * 0.36, 64, 64}, t.dim);
      c.text(error.empty() ? "Open a picture or a PDF document" : error, {30, h * 0.36 + 76, w - 60, 30}, t.dim, {14, false, false, false, 0});
      button(c, {w / 2 - 60, h * 0.36 + 116, 120, 34}, "Open…", [this] { openFile(); }, Primary);
    }
    if (pic || doc) {  // the bars do not swallow the wheel, so scrolling is handled in mouse()
      double total = contentH(), most = total - area.h;
      if (most > 1) {
        double th = std::max(30.0, (area.h - 6) * area.h / total), ty = area.y + 3 + (area.h - 6 - th) * sy / most;
        Rect track{w - 11, area.y, 11, area.h};
        bool hot = hovering(track) || pressing(track);
        c.fill({w - (hot ? 10.0 : 8.0), ty, hot ? 8.0 : 5.0, th}, full ? rgb(0xFFFFFF, 0.4) : Color{t.ink.r, t.ink.g, t.ink.b, hot ? 0.42 : 0.24}, 4);
        auto act = [this, most, th](const Mouse& m) { sy = std::clamp((m.y - area.y - 3 - th / 2) / (area.h - 6 - th), 0.0, 1.0) * most; };
        zone(c, track, act, act);
      }
    }
    if (!full) {
      c.fill({sw, 0, w - sw, BarH}, t.surface);
      c.fill({sw, BarH - 1, w - sw, 1}, t.hair);
      titlebar(c, {0, 0, w, BarH});
      if (sw > 0) { paintSide(c, {0, BarH, sw, h - BarH}); lights(c, BarH / 2); }
      double x = w - 12;
      auto tool = [&](const char* icon, std::function<void()> f, bool ok = true, bool on = false) { x -= 32; iconButton(c, {x, 11, 30, 30}, icon, std::move(f), ok, on); };
      bool any = pic || doc;
      tool("printer", [this] { print(); }, any);
      tool("rotate", [this] { rotate(1); }, any);
      x -= 6;
      tool("plus", [this] { setZoom(zoom * 1.25); }, any);
      x -= 50;
      c.text(any ? std::to_string(int(std::lround(zoom * (doc ? 72 / 96.0 : app.scale) * 100))) + "%" : "", {x, 0, 48, BarH}, t.dim, {12.5, false, false, false, 0});
      zone(c, {x, 11, 48, 30}, [this](const Mouse&) { fit = true; });
      tool("minus", [this] { setZoom(zoom / 1.25); }, any);
      if (doc) { x -= 6; tool("search", [this] { if (finding) endFind(); else showFind(); }, true, finding); tool("sidebar", [this] { side = !side; }, true, side); }
      if (pic && album.size() > 1) { x -= 6; tool("forward", [this] { go(1); }); tool("back", [this] { go(-1); }); }
      double left = sw > 0 ? sw + 18 : LightsW + 8;
      string name = file.empty() ? "Viewer" : file.substr(file.rfind('/') + 1);
      double used = c.text(name, {left, 0, std::max(10.0, x - left - 12), BarH}, t.ink, {14.5, true});
      string sub = doc ? "Page " + std::to_string(current() + 1) + " of " + std::to_string(pages.size()) : pic ? std::to_string(int(picW())) + " × " + std::to_string(int(picH())) : "";
      if (x - left - used > 130) c.text(sub, {left + used + 12, 0, x - left - used - 20, BarH}, t.dim, {12.5});
    }
    if (finding) {
      Rect b{w - 372, area.y + 12, 350, 48};
      for (int i = 8; i > 0; i--) c.fill(b.inset(-i), rgb(0x000000, 0.012), 24 + i);
      c.fill(b, t.dark ? t.raised : t.surface, 24);
      c.stroke(b, t.hair, 24);
      field(c, {b.x + 8, b.y + 8, 178, 32}, find, "search");
      c.text(find.text.empty() ? "" : hits.empty() ? (searching >= 0 ? "…" : "Not found") : std::to_string(hit + 1) + " of " + std::to_string(hits.size()) + (searching >= 0 ? "+" : ""), {b.x + 190, b.y, 66, 48}, t.dim, {12, false, false, false, 0});
      iconButton(c, {b.x + 256, b.y + 9, 30, 30}, "up", [this] { nextHit(-1); }, !hits.empty());
      iconButton(c, {b.x + 286, b.y + 9, 30, 30}, "down", [this] { nextHit(1); }, !hits.empty());
      iconButton(c, {b.x + 316, b.y + 9, 30, 30}, "close", [this] { endFind(); });
    }
    if (!note.empty()) {
      double nw = std::min(w - 40, c.textWidth(note, {13, true}) + 36);
      Rect b{area.x + (area.w - nw) / 2, h - 58, nw, 36};
      c.fill(b, rgb(0x16161B, 0.82), 18);
      c.text(note, b.inset(14, 0), rgb(0xFFFFFF), {13, true, false, false, 0});
    }
    printer.paint(this, c);
    chooser.paint(this, c);
    dialog.paint(this, c);
  }
};
}  // namespace

int main(int argc, char** argv) {
  if (!app.open("perch-view")) return 1;
  string p = argc > 1 ? argv[1] : "";
  if (p.rfind("file://", 0) == 0) if (char* f = g_filename_from_uri(p.c_str(), nullptr, nullptr)) { p = f; g_free(f); }
  Viewer v(p);
  return app.run();
}
