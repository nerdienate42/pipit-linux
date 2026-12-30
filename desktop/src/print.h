// The sheet that asks how to print. It works with every printer CUPS knows or finds on the network.
#pragma once
#include "dialog.h"
#include <cstdlib>
#include <cstring>
#include <unistd.h>

namespace perch {

struct PrintSheet {
  struct Job { string printer, pages, sides, media; int copies = 1; bool colour = true; };
  bool open = false, looking = false, colour = true;
  int copies = 1, sides = 0, chosen = -1;
  string title, note;
  vector<string> printers;
  TextField pages;
  bool ranged = false;
  std::function<string(Job)> make;  // writes a PDF and returns its name, or "" after a failure
  std::function<void(string)> say;

  void start(View* w, const string& name, bool hasPages, std::function<string(Job)> f, std::function<void(string)> tell) {
    open = true; title = name; ranged = hasPages; make = std::move(f); say = std::move(tell);
    copies = 1; note = "";
    pages.set("");
    pages.placeholder = "All, or 1-3, 5";
    pages.onEnter = [this, w] { print(w); };
    w->focusField(nullptr);
    find(w);
  }
  void find(View* w) {
    looking = true;
    App::get().exec({"sh", "-c", "lpstat -e 2>/dev/null; echo =; lpstat -d 2>/dev/null"}, [this, w](string o, int) {
      looking = false;
      string keep = chosen >= 0 && chosen < int(printers.size()) ? printers[chosen] : "", fallback;
      printers.clear();
      bool names = true;
      for (auto& l : split(o, '\n')) {
        if (l == "=") names = false;
        else if (names && !trim(l).empty()) printers.push_back(trim(l));
        else if (l.find("destination: ") != string::npos) fallback = trim(l.substr(l.find(": ") + 2));
      }
      chosen = printers.empty() ? -1 : 0;
      for (size_t i = 0; i < printers.size(); i++) if (printers[i] == (keep.empty() ? fallback : keep)) chosen = int(i);
      w->redraw();
    });
  }
  static bool goodRange(const string& s) { for (char c : s) if (!isdigit((unsigned char)c) && !strchr("-, ", c)) return false; return true; }
  void print(View* w) {
    if (chosen < 0) return;
    string range;
    for (char c : pages.text) if (c != ' ') range += c;
    if (lower(range) == "all") range = "";
    if (!goodRange(range)) { note = "Write pages like 1-3, 5"; w->redraw(); return; }
    Job j{printers[chosen], range, sides == 0 ? "one-sided" : sides == 1 ? "two-sided-long-edge" : "two-sided-short-edge", "", copies, colour};
    string file = make(j);
    if (file.empty()) { note = "The document could not be prepared"; w->redraw(); return; }
    vector<string> v{"lp", "-d", j.printer, "-n", std::to_string(copies), "-t", title, "-o", "sides=" + j.sides, "-o", string("print-color-mode=") + (colour ? "auto" : "monochrome"), "-o", "fit-to-page"};
    if (!range.empty()) { v.push_back("-P"); v.push_back(range); }
    v.push_back("--");
    v.push_back(file);
    auto tell = say;
    bool ours = file.rfind(scratch(), 0) == 0;
    App::get().exec(v, [tell, file, ours](string o, int st) {
      if (ours) unlink(file.c_str());
      tell(st ? "Printing failed: " + trim(o).substr(0, 200) : "Sent to the printer");
    });
    close(w);
  }
  static string scratch() { const char* d = getenv("XDG_RUNTIME_DIR"); return string(d ? d : "/tmp") + "/perch-print-"; }
  static string scratchFile() { static int n = 0; return scratch() + std::to_string(getpid()) + "-" + std::to_string(n++) + ".pdf"; }
  void close(View* w) { open = false; w->focusField(nullptr); w->redraw(); }
  bool key(View* w, const Key& k) {
    if (!open) return false;
    if (k.sym == XK_Escape) close(w); else if (k.sym == XK_Return) print(w);
    return true;
  }
  void paint(View* w, Canvas& c) {
    if (!open) return;
    const Theme& t = theme();
    double lines = std::clamp<double>(double(printers.size()), 1, 4), dw = std::min(430.0, w->w - 20), dh = 60 + lines * 34 + 16 + (ranged ? 44 : 0) + 3 * 44 + 72;
    Rect d{(w->w - dw) / 2, std::max(8.0, (w->h - dh) / 2.4), dw, dh};
    drawSheet(w, c, d);
    c.text("Print", {d.x + 24, d.y + 14, 200, 30}, t.ink, {16, true});
    w->button(c, {d.x + d.w - 154, d.y + 14, 130, 30}, "Add Printer…", [] { launch({"perch-settings", "printers"}); }, View::Flat);
    double y = d.y + 52, rx = d.x + d.w - 24;
    c.fill({d.x + 18, y, d.w - 36, lines * 34 + 6}, Color{t.ink.r, t.ink.g, t.ink.b, 0.05}, 12);
    if (printers.empty()) c.text(looking ? "Looking for printers…" : "No printer was found", {d.x + 34, y + 3, d.w - 68, 34}, t.dim);
    for (size_t i = 0; i < printers.size() && i < 4; i++) {
      Rect r{d.x + 21, y + 3 + i * 34.0, d.w - 42, 34};
      Color ink = w->row(c, r, int(i) == chosen);
      c.icon("printer", {r.x + 10, r.y + 8, 18, 18}, ink);
      string n = printers[i];
      std::replace(n.begin(), n.end(), '_', ' ');
      c.text(n, {r.x + 38, r.y, r.w - 48, 34}, ink);
      w->zone(c, r, [this, i](const Mouse&) { chosen = int(i); });
    }
    y += lines * 34 + 18;
    auto label = [&](const char* s) { c.text(s, {d.x + 24, y, 160, 34}, t.ink); };
    if (ranged) { label("Pages"); w->field(c, {rx - 210, y, 210, 34}, pages); y += 44; }
    label("Copies");
    w->button(c, {rx - 110, y + 1, 34, 32}, "–", [this] { copies = std::max(1, copies - 1); }, View::Plain, copies > 1);
    c.text(std::to_string(copies), {rx - 76, y, 42, 34}, t.ink, {13.5, true, false, false, 0});
    w->button(c, {rx - 34, y + 1, 34, 32}, "+", [this] { copies = std::min(99, copies + 1); });
    y += 44;
    label("Both sides of the paper");
    w->button(c, {rx - 150, y + 1, 150, 32}, sides == 0 ? "No" : sides == 1 ? "Turn long edge" : "Turn short edge", [this] { sides = (sides + 1) % 3; });
    y += 44;
    label("Colour");
    w->toggle(c, {rx - 42, y, 42, 34}, colour, [this] { colour = !colour; });
    y = d.y + d.h - 52;
    if (!note.empty()) c.text(note, {d.x + 24, y, d.w - 240, 34}, t.warn, {12.5});
    w->button(c, {rx - 206, y, 98, 34}, "Cancel", [this, w] { close(w); });
    w->button(c, {rx - 98, y, 98, 34}, "Print", [this, w] { print(w); }, View::Primary, chosen >= 0);
  }
};

}  // namespace perch
