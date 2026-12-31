// perch-scan: scans pages with SANE and saves them as one PDF or as pictures.
#include "picture.h"
#include "print.h"
#include <cairo/cairo-pdf.h>
#include <cmath>
#include <unistd.h>

using namespace perch;

namespace {
App& app = App::get();

class Scanner : public View {
 public:
  struct Device { string id, name; };
  struct Page { string file; cairo_surface_t* view; int dpi; };
  vector<Device> devices;
  int chosen = -1, dpi = 300, current = -1;
  bool looking = false, scanning = false, asking = false;
  string mode, source, error, note;
  vector<string> modes, sources;
  vector<int> sizes;
  string width, height;  // the largest page, in mm
  vector<Page> pages;
  Dialog dialog;
  Chooser chooser;
  PrintSheet printer;
  double scroll = 0;
  int count = 0;

  Scanner() : View("Scanner", 860, 600) { find(); show(); }
  ~Scanner() override { for (auto& p : pages) drop(p); }
  static void drop(Page& p) { if (p.view) cairo_surface_destroy(p.view); unlink(p.file.c_str()); }
  static string folder() { const char* d = getenv("XDG_RUNTIME_DIR"); return d ? d : "/tmp"; }

  void find() {
    looking = true;
    error = "";
    app.exec({"scanimage", "-f", "%d\t%v %m%n"}, [this](string o, int) {
      looking = false;
      devices.clear();
      for (auto& l : split(o, '\n')) {
        size_t t = l.find('\t');
        if (t != string::npos) { string n = l.substr(t + 1); std::replace(n.begin(), n.end(), '_', ' '); devices.push_back({l.substr(0, t), trim(n)}); }
      }
      chosen = devices.empty() ? -1 : 0;
      if (chosen == 0) options();
      redraw();
    });
    redraw();
  }
  // Every scanner calls things by its own names, so ask it
  void options() {
    asking = true;
    modes.clear(); sources.clear(); sizes.clear();
    width = height = "";
    app.exec({"scanimage", "-d", devices[chosen].id, "-A"}, [this](string o, int) {
      asking = false;
      auto list = [&](const string& l, const string& key) {
        vector<string> v;
        size_t a = l.find(key + " ");
        if (a == string::npos) return v;
        size_t b = l.find(" [", a);
        for (auto& s : split(l.substr(a + key.size() + 1, b == string::npos ? b : b - a - key.size() - 1), '|')) v.push_back(trim(s));
        return v;
      };
      for (auto& l : split(o, '\n')) {
        string s = trim(l);
        if (s.rfind("--mode ", 0) == 0) modes = list(s, "--mode");
        else if (s.rfind("--source ", 0) == 0) sources = list(s, "--source");
        else if (s.rfind("--resolution ", 0) == 0) {
          string r = s.substr(13, s.find(" [") - 13);
          size_t dots = r.find("..");
          for (int d : {75, 100, 150, 200, 300, 600, 1200}) {
            bool ok = false;
            if (dots != string::npos) ok = d >= atof(r.c_str()) && d <= atof(r.c_str() + dots + 2); else for (auto& k : split(r, '|')) ok |= atoi(k.c_str()) == d;
            if (ok) sizes.push_back(d);
          }
        } else if (s.rfind("-x ", 0) == 0 || s.rfind("-y ", 0) == 0) { size_t d = s.find(".."); if (d != string::npos) (s[1] == 'x' ? width : height) = std::to_string(atof(s.c_str() + d + 2)); }
      }
      auto pick = [](vector<string>& v, std::initializer_list<const char*> words) { for (auto w : words) for (auto& m : v) if (lower(m).find(w) != string::npos) return m; return v.empty() ? string() : v[0]; };
      mode = pick(modes, {"color", "colour"});
      source = pick(sources, {"flatbed"});
      if (sizes.empty()) dpi = 0; else if (std::find(sizes.begin(), sizes.end(), dpi) == sizes.end()) dpi = sizes[sizes.size() / 2];
      redraw();
    });
  }
  static string plain(const string& m) {
    string l = lower(m);
    return l.find("colo") != string::npos ? "Colour" : l.find("gr") != string::npos ? "Grey" : l.find("line") != string::npos || l.find("bin") != string::npos || l.find("black") != string::npos ? "Black and white"
         : l.find("flatbed") != string::npos ? "Glass" : l.find("adf") != string::npos || l.find("feeder") != string::npos ? "Paper feeder" + string(l.find("duplex") != string::npos ? ", both sides" : "") : m;
  }
  bool feeder() const { return plain(source).rfind("Paper feeder", 0) == 0; }
  void scan() {
    if (scanning || chosen < 0) return;
    scanning = true;
    error = note = "";
    int n = count;
    count += 1000;
    string base = folder() + "/perch-scan-" + std::to_string(getpid()) + "-";
    vector<string> v{"scanimage", "-d", devices[chosen].id, "--format=png"};
    if (!source.empty()) { v.push_back("--source"); v.push_back(source); }
    if (!mode.empty()) { v.push_back("--mode"); v.push_back(mode); }
    if (dpi) { v.push_back("--resolution"); v.push_back(std::to_string(dpi)); }
    if (!width.empty()) { v.push_back("-x"); v.push_back(width); }
    if (!height.empty()) { v.push_back("-y"); v.push_back(height); }
    v.push_back("--batch=" + base + "%d.png");
    v.push_back("--batch-start=" + std::to_string(n));
    if (!feeder()) v.push_back("--batch-count=1");
    app.exec(v, [this, base, n](string o, int st) {
      scanning = false;
      int got = 0;
      for (int i = n; i < n + 1000; i++) {
        string f = base + std::to_string(i) + ".png";
        if (access(f.c_str(), F_OK)) break;
        if (cairo_surface_t* s = loadPicture(f, 1600)) { pages.push_back({f, s, dpi ? dpi : 300}); got++; current = int(pages.size()) - 1; } else unlink(f.c_str());
      }
      if (!got) {
        string l = lower(o);
        error = l.find("busy") != string::npos ? "The scanner is busy" : l.find("feeder") != string::npos || l.find("documents") != string::npos ? "There is no paper in the feeder" : l.find("cover") != string::npos ? "The scanner is open"
              : l.find("jam") != string::npos ? "Paper is stuck in the scanner" : st ? "The scan did not work. Is the scanner on?" : "The scanner sent nothing";
      }
      redraw();
    });
    redraw();
  }
  bool writePdf(const string& out) {
    cairo_surface_t* s = cairo_pdf_surface_create(out.c_str(), 595, 842);
    cairo_t* cr = cairo_create(s);
    for (auto& p : pages) {
      GdkPixbuf* b = gdk_pixbuf_new_from_file(p.file.c_str(), nullptr);
      if (!b) continue;
      cairo_surface_t* i = toSurface(b);
      char* jpeg = nullptr;
      gsize n = 0;
      if (gdk_pixbuf_save_to_buffer(b, &jpeg, &n, "jpeg", nullptr, "quality", "85", nullptr)) cairo_surface_set_mime_data(i, CAIRO_MIME_TYPE_JPEG, reinterpret_cast<unsigned char*>(jpeg), n, g_free, jpeg);
      double k = 72.0 / p.dpi;
      cairo_pdf_surface_set_size(s, gdk_pixbuf_get_width(b) * k, gdk_pixbuf_get_height(b) * k);
      cairo_scale(cr, k, k);
      cairo_set_source_surface(cr, i, 0, 0);
      cairo_paint(cr);
      cairo_identity_matrix(cr);
      cairo_show_page(cr);
      cairo_surface_destroy(i);
      g_object_unref(b);
    }
    cairo_destroy(cr);
    cairo_surface_finish(s);
    bool ok = cairo_surface_status(s) == CAIRO_STATUS_SUCCESS;
    cairo_surface_destroy(s);
    return ok;
  }
  void save() {
    if (pages.empty()) return;
    char b[64];
    time_t t = time(nullptr);
    strftime(b, sizeof b, "Scan %Y-%m-%d %H.%M.pdf", localtime(&t));
    chooser.start(this, true, home() + "/Documents", b, [this](string p) {
      string x = lower(p.size() > 4 ? p.substr(p.size() - 4) : "");
      if (x != ".pdf" && x != ".png") { p += ".pdf"; x = ".pdf"; }
      if (!access(p.c_str(), F_OK)) dialog.ask(this, "Replace the file?", p.substr(p.rfind('/') + 1) + " already exists.", {{"Cancel", nullptr}, {"Replace", [this, p, x] { store(p, x); }, Danger}});
      else store(p, x);
    });
  }
  void store(const string& p, const string& x) {
    bool ok = true;
    if (x == ".pdf") ok = writePdf(p);
    else for (size_t i = 0; i < pages.size(); i++) ok &= writeFile(pages.size() == 1 ? p : p.substr(0, p.size() - 4) + "-" + std::to_string(i + 1) + ".png", readFile(pages[i].file));
    note = ok ? "Saved as " + p.substr(p.rfind('/') + 1) : "";
    error = ok ? "" : "The file could not be written";
    redraw();
  }
  void print() {
    if (pages.empty()) return;
    printer.start(this, "Scan", pages.size() > 1, [this](PrintSheet::Job) { string f = PrintSheet::scratchFile(); return writePdf(f) ? f : string(); }, [this](string s) { note = s; redraw(); });
  }
  void removePage() {
    if (current < 0) return;
    drop(pages[current]);
    pages.erase(pages.begin() + current);
    current = std::min(current, int(pages.size()) - 1);
    note = "";
    redraw();
  }
  vector<AppMenu> menus() override {
    if (dialog.open || chooser.open || printer.open) return {};
    bool any = !pages.empty();
    return {{"File", {{"Save…", [this] { save(); }, any, false, "Ctrl S"}, {"Print…", [this] { print(); }, any, false, "Ctrl P"}, {"", nullptr}, {"Close Window", [this] { closeRequest(); }, true, false, "Ctrl W"}}},
            {"Scan", {{"Scan", [this] { scan(); }, chosen >= 0 && !scanning, false, "Enter"}, {"Remove Page", [this] { removePage(); }, any, false, "Delete"}, {"", nullptr}, {"Look for Scanners", [this] { find(); }, !looking}}}};
  }
  bool key(const Key& k) override {
    if (dialog.key(this, k) || chooser.key(this, k) || printer.key(this, k)) return true;
    KeySym s = k.sym >= XK_A && k.sym <= XK_Z ? k.sym + 32 : k.sym;
    if (k.ctrl) { if (s == XK_s) save(); else if (s == XK_p) print(); else if (s == XK_w || s == XK_q) closeRequest(); else return false; return true; }
    if (s == XK_Return) scan(); else if (s == XK_Delete) removePage();
    else if (s == XK_Left || s == XK_Up) current = std::max(pages.empty() ? -1 : 0, current - 1); else if (s == XK_Right || s == XK_Down) current = std::min(int(pages.size()) - 1, current + 1);
    return true;
  }
  void closeRequest() override {
    if (!pages.empty() && note.empty()) dialog.ask(this, "Close without saving?", "The scanned pages will be lost.", {{"Cancel", nullptr}, {"Close", [] { app.quit(); }, Danger}});
    else app.quit();
  }
  void paint(Canvas& c) override {
    const Theme& t = theme();
    double pw = 270;
    c.fill({0, 0, w, h}, mix(t.bg, t.ink, 0.06));
    c.fill({0, 0, w, BarH}, t.surface);
    c.fill({0, BarH - 1, w, 1}, t.hair);
    titlebar(c, {0, 0, w, BarH});
    c.text("Scanner", {LightsW + 8, 0, 200, BarH}, t.ink, {14.5, true});
    c.text(!error.empty() ? error : note, {LightsW + 90, 0, w - LightsW - 90 - 240, BarH}, error.empty() ? t.dim : t.warn, {12.5});
    bool any = !pages.empty();
    iconButton(c, {w - 44, 11, 30, 30}, "printer", [this] { print(); }, any);
    iconButton(c, {w - 78, 11, 30, 30}, "trash", [this] { removePage(); }, any);
    button(c, {w - 168, 11, 80, 30}, "Save…", [this] { save(); }, Plain, any);
    Rect v{0, BarH, w - pw, h - BarH};
    double strip = pages.size() > 1 ? 104 : 0;
    Rect big{v.x + 24, v.y + 24, v.w - 48, v.h - 48 - strip};
    if (current >= 0) {
      auto* s = pages[current].view;
      double iw = cairo_image_surface_get_width(s), ih = cairo_image_surface_get_height(s), k = std::min(big.w / iw, big.h / ih);
      Rect r{big.x + (big.w - iw * k) / 2, big.y + (big.h - ih * k) / 2, iw * k, ih * k};
      for (int i = 5; i > 0; i--) c.fill({r.x - i, r.y - i + 2, r.w + 2 * i, r.h + 2 * i}, rgb(0, 0.02), 4 + i);
      c.image(s, r);
    } else if (!scanning) {
      c.icon("scanner", {big.x + big.w / 2 - 34, big.y + big.h / 2 - 70, 68, 68}, t.dim);
      c.text(chosen >= 0 ? "Put a page in the scanner and press Scan" : looking ? "Looking for scanners…" : "No scanner was found", {big.x, big.y + big.h / 2 + 8, big.w, 26}, t.dim, {14, false, false, false, 0});
      if (chosen < 0 && !looking) c.text("Turn the scanner on and connect it by USB or to the same network.", {big.x, big.y + big.h / 2 + 34, big.w, 24}, t.dim, {12.5, false, false, false, 0});
    }
    if (scanning) {
      Rect r{big.x + big.w / 2 - 80, big.y + big.h / 2 - 24, 160, 48};
      c.fill(r, rgb(0x16161B, 0.82), 24);
      c.text("Scanning…", r, rgb(0xFFFFFF), {14, true, false, false, 0});
    }
    if (strip > 0) {
      Rect s{v.x + 12, v.y + v.h - strip - 6, v.w - 24, strip};
      double x = s.x + 6, tw = 66;
      int fits = std::max(1, int((s.w - 12) / (tw + 10))), first = std::clamp(current - fits / 2, 0, std::max(0, int(pages.size()) - fits));
      for (int i = first; i < int(pages.size()) && i < first + fits; i++, x += tw + 10) {
        auto* q = pages[i].view;
        double iw = cairo_image_surface_get_width(q), ih = cairo_image_surface_get_height(q), k = std::min(tw / iw, 84 / ih);
        Rect r{x + (tw - iw * k) / 2, s.y + 4 + (84 - ih * k) / 2, iw * k, ih * k};
        c.image(q, r);
        if (i == current) c.stroke(r.inset(-3), t.accent, 5, 2.5);
        zone(c, {x, s.y, tw, strip}, [this, i](const Mouse&) { current = i; });
      }
    }
    // the controls
    Rect p{w - pw, BarH, pw, h - BarH};
    c.fill(p, t.surface);
    c.fill({p.x, p.y, 1, p.h}, t.hair);
    double x = p.x + 18, W = pw - 36, y = p.y + 14;
    auto head = [&](const char* s) { c.text(s, {x, y, W, 22}, t.dim, {12, true}); y += 26; };
    head("Scanner");
    if (devices.empty()) { c.text(looking ? "Looking…" : "None found", {x, y, W, 30}, t.ink); y += 36; }
    for (size_t i = 0; i < devices.size() && i < 4; i++) {
      Rect r{x - 6, y, W + 12, 32};
      Color ink = row(c, r, int(i) == chosen);
      c.text(devices[i].name, {r.x + 12, y, r.w - 20, 32}, ink, {12.5});
      zone(c, r, [this, i](const Mouse&) { if (int(i) != chosen && !scanning) { chosen = int(i); options(); } });
      y += 34;
    }
    y += 10;
    auto options = [&](const char* title, vector<string> v, string now, std::function<void(string)> f) {
      if (v.size() < 2) return;
      head(title);
      for (size_t i = 0; i < v.size() && i < 4; i++) {
        Rect b{x, y, W, 28};
        bool on = v[i] == now;
        c.stroke({x + 1, y + 6, 16, 16}, on ? t.accent : t.dim, 8, on ? 5 : 1.2);
        c.text(plain(v[i]), {x + 28, y, W - 30, 28}, t.ink);
        string s = v[i];
        zone(c, b, [f, s](const Mouse&) { f(s); });
        y += 28;
      }
      y += 10;
    };
    options("Take the page from", sources, source, [this](string s) { source = s; });
    options("Scan in", modes, mode, [this](string s) { mode = s; });
    if (dpi) {
      head("Quality");
      button(c, {x, y, W, 32}, std::to_string(dpi) + " dpi" + (dpi <= 150 ? ", small file" : dpi >= 600 ? ", fine detail" : ", for text"), [this] { auto i = std::find(sizes.begin(), sizes.end(), dpi); dpi = i == sizes.end() || i + 1 == sizes.end() ? sizes[0] : *(i + 1); });
      y += 42;
    }
    button(c, {x, p.y + p.h - 100, W, 32}, "Look Again", [this] { find(); }, Flat, !looking && !scanning);
    button(c, {x, p.y + p.h - 58, W, 40}, scanning ? "Scanning…" : pages.empty() ? "Scan" : "Scan Another Page", [this] { scan(); }, Primary, chosen >= 0 && !scanning && !asking);
    printer.paint(this, c);
    chooser.paint(this, c);
    dialog.paint(this, c);
  }
};
}  // namespace

int main() {
  if (!app.open("perch-scan")) return 1;
  Scanner v;
  return app.run();
}
