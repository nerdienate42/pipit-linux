// perch-settings: how the desktop looks, screens, sound, networks, Bluetooth, keyboard, printers, security, updates, time.
#include "bluetooth.h"
#include "picture.h"
#include "dialog.h"
#include "layouts.h"
#include "netpage.h"
#include "screens.h"
#include <cairo/cairo-xlib.h>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <unistd.h>

using namespace perch;

namespace {
App& app = App::get();

class Settings : public View {
 public:
  enum Page { Appearance, Displays, SoundPage, Network, Bluetooth, Pointer, Keyboard, Printers, Security, Updates, Clock, About, Count } page = Appearance;
  struct Mode { string output, size; bool current; };
  struct Output { string name; vector<Mode> modes; string wants = ""; };  // wants: the size it prefers
  vector<Output> outputs;
  Sound sound;
  string zone_, note;
  vector<string> zones;
  TextField search, tryLayout, oldPass, newPass, again;
  bool hasPass = false, changing = false, noteBad = false;
  double scroll = 0;
  std::map<string, cairo_surface_t*> thumbs;
  string revertOutput, revertMode;
  int countdown = 0, countTimer = 0;
  Dialog dialog;
  NetPage network{this, &dialog};

  explicit Settings(const string& start) : View("Settings", 820, 600) {
    static const char* ids[] = {"appearance", "display", "sound", "network", "bluetooth", "pointer", "keyboard", "printers", "security", "updates", "time", "about"};
    for (int i = 0; i < Count; i++) if (start == ids[i]) page = Page(i);
    search.placeholder = "Search cities";
    search.onChange = [this] { scroll = 0; };
    tryLayout.placeholder = "Type here to try the layout";
    oldPass.placeholder = "Current password";
    newPass.placeholder = "New password";
    again.placeholder = "Repeat the new password";
    for (auto f : {&oldPass, &newPass, &again}) { f->secret = true; f->onEnter = [this] { changePassword(); }; }
    app.timer(2000, [this] { if (page == Network && visible) network.poll(); }, true);
    opened();
    show();
  }
  double pageIn = 1;
  void opened() {
    pageIn = 0;
    scroll = 0;
    note = "";
    noteBad = false;
    blue.scan(false);
    focusField(nullptr);
    if (page == Displays) readModes();
    if (page == Security) { checkPassword(); firewall = trim(readFile("/etc/ufw/ufw.conf")).find("ENABLED=yes") != string::npos; }
    if (page == Network) network.opened();
    if (page == Bluetooth) openBlue();
    if (page == Printers) findPrinters();
    if (page == Updates) { readUpdates(); if (access("/run/perch-update/status", F_OK) == 0) followUpdate(); }
    if (page == SoundPage) readSound([this](Sound s) { sound = s; redraw(); });
    if (page == Clock) {
      app.exec({"timedatectl", "show", "-p", "Timezone", "--value"}, [this](string o, int) { zone_ = trim(o); redraw(); });
      if (zones.empty()) app.exec({"timedatectl", "list-timezones"}, [this](string o, int st) { if (!st) zones = split(o, '\n'); redraw(); });
    }
  }
  // Runs one of the tasks of /usr/lib/perch/admin; sudo asks for the password in a window of its own
  void admin(vector<string> task, const string& reason, std::function<void(string, int)> f) {
    vector<string> v{"env", "PERCH_REASON=" + reason, "SUDO_ASKPASS=/usr/bin/perch-askpass", "sudo", "-A", "/usr/lib/perch/admin"};
    v.insert(v.end(), task.begin(), task.end());
    app.exec(v, [this, f](string o, int st) { f(o, st); redraw(); });
  }
  void say(const string& s, bool bad = false) { note = s; noteBad = bad; redraw(); }

  // ---- Bluetooth

  Blue blue;
  string pairing;
  bool shownCode = false;
  void openBlue() {
    blue.changed = [this] { if (page == Bluetooth && blue.powered) blue.scan(true); redraw(); };
    blue.failed = [this](string s) { say(s, true); };
    blue.withdrawn = [this] { if (shownCode) { dialog.open = false; shownCode = false; focusField(nullptr); } redraw(); };
    blue.ask = [this](Blue::Question q) {
      shownCode = true;
      auto yes = q.answer;
      auto end = [this, yes](bool ok, string s) { shownCode = false; yes(ok, s); };
      if (q.kind == Blue::Question::ShowCode)
        dialog.ask(this, "Type " + q.code + " on “" + q.device + "”", "Then press Enter on it.", {{"Cancel", [this] { shownCode = false; blue.cancel(pairing); }}});
      else if (q.kind == Blue::Question::Confirm)
        dialog.ask(this, "Does “" + q.device + "” show " + q.code + "?", "Only pair if both show the same number.", {{"No", [end] { end(false, ""); }}, {"Yes, Pair", [end] { end(true, ""); }, Primary}});
      else if (q.kind == Blue::Question::Allow)
        dialog.ask(this, "“" + q.device + "” wants to pair", "Only allow devices that you know.", {{"Refuse", [end] { end(false, ""); }}, {"Allow", [end] { end(true, ""); }, Primary}});
      else {
        dialog.prompt(this, "Type the code of “" + q.device + "”", q.kind == Blue::Question::EnterPin ? "0000" : "", "Pair", [end](string s) { end(!s.empty(), s); });
        dialog.buttons[0].action = [end] { end(false, ""); };
      }
      redraw();
    };
    blue.open(true);
  }
  void bluetooth(Canvas& c, Rect r) {
    const Theme& t = theme();
    if (blue.adapter.empty()) {
      c.icon("bluetooth", {r.x + r.w / 2 - 28, r.y + 90, 56, 56}, t.dim);
      c.text(blue.ready && !Blue::hardware() ? "This computer has no Bluetooth" : blue.ready ? "Bluetooth is not ready" : "Looking for Bluetooth…", {r.x, r.y + 160, r.w, 28}, t.dim, {14.5, false, false, false, 0});
      if (blue.ready) c.text("Virtual machines rarely pass it on.", {r.x, r.y + 188, r.w, 24}, t.dim, {12.5, false, false, false, 0});
      return;
    }
    card(c, {r.x, r.y, r.w, 48});
    c.text("Bluetooth", {r.x + 16, r.y, 200, 48}, t.ink, {13.5, true});
    toggle(c, {r.x + r.w - 58, r.y, 42, 48}, blue.powered, [this] { blue.power(!blue.powered); });
    if (!blue.powered) return;
    c.text(!note.empty() ? note : blue.scanning ? "Looking for devices. Others can see this computer while this page is open." : "", {r.x + 4, r.y + 54, r.w - 8, 24}, noteBad ? t.warn : t.dim, {12.5});
    Rect list{r.x, r.y + 84, r.w, r.h - 84};
    int mine = 0, others = 0;
    for (auto& d : blue.devices) (d.paired ? mine : others)++;
    double y = list.y - scroll, total = (mine ? 30 + mine * 50 + 18 : 0) + 30 + std::max(1, others) * 50;
    c.clip(list);
    for (int part = mine ? 0 : 1; part < 2; part++) {
      y = heading(c, r.x, y, part ? "Other devices" : "My devices");
      int n = part ? others : mine, i = 0;
      card(c, {r.x, y, r.w - 12, std::max(1, n) * 50.0});
      if (!n) c.text("Nothing found yet. Put the device into pairing mode.", {r.x + 16, y, r.w - 40, 50}, t.dim);
      for (auto& d : blue.devices) {
        if (d.paired == bool(part)) continue;
        c.icon(Blue::iconFor(d), {r.x + 16, y + 14, 22, 22}, d.connected ? t.accent : t.ink);
        string sub = d.busy ? "Connecting…" : d.connected ? "Connected" + (d.battery >= 0 ? ", battery " + std::to_string(d.battery) + "%" : string()) : d.paired ? "Not connected" : "";
        c.text(d.name, {r.x + 52, sub.empty() ? y : y + 6, r.w - 260, sub.empty() ? 50.0 : 20}, t.ink, {13.5, d.connected});
        c.text(sub, {r.x + 52, y + 25, r.w - 260, 18}, t.dim, {12});
        string p = d.path, name = d.name;
        double bx = r.x + r.w - 12 - 14 - 104;
        if (d.paired) {
          iconButton(c, {bx - 38, y + 10, 30, 30}, "close", [this, p, name] { dialog.ask(this, "Forget “" + name + "”?", "It has to be paired again before it can be used.", {{"Cancel", nullptr}, {"Forget", [this, p] { blue.forget(p); }, Danger}}); });
        }
        button(c, {bx, y + 9, 104, 32}, d.connected ? "Disconnect" : d.paired ? "Connect" : "Pair", [this, p, on = d.connected] { note = ""; pairing = p; if (on) blue.disconnect(p); else blue.connect(p); }, Plain, !d.busy);
        y += 50;
        if (++i < n) c.fill({r.x + 52, y - 1, r.w - 76, 1}, t.hair);
      }
      y += (n ? 0 : 50) + 18;
    }
    c.unclip();
    scrollbar(c, list, scroll, total);
  }

  // ---- printers

  struct Printer { string name, uri, state; bool ours = false; };
  struct Found { string uri, name, id; };
  vector<Printer> queues;
  vector<Found> found;
  string usual;
  int waiting = 0;
  bool asking = false, seeking = false, sought = false, adding = false;
  TextField address;
  void findPrinters() {
    address.placeholder = "Name or address of a network printer";
    address.onEnter = [this] { addAddress(); };
    asking = true;
    app.exec({"sh", "-c", "export LC_ALL=C; lpstat -e 2>/dev/null; echo =; lpstat -v 2>/dev/null; echo =; lpstat -p 2>/dev/null; echo =; lpstat -d 2>/dev/null; echo =; lpstat -o 2>/dev/null"}, [this](string o, int) {
      asking = false;
      queues.clear();
      usual = "";
      waiting = 0;
      int part = 0;
      for (auto& l : split(o, '\n')) {
        if (l == "=") { part++; continue; }
        if (trim(l).empty()) continue;
        auto named = [&](const string& n) -> Printer* { for (auto& q : queues) if (q.name == n) return &q; return nullptr; };
        if (part == 0) queues.push_back({trim(l), "", "", false});
        else if (part == 1 && l.rfind("device for ", 0) == 0) { size_t k = l.find(": "); if (k == string::npos) continue; if (auto* q = named(l.substr(11, k - 11))) { q->uri = l.substr(k + 2); q->ours = q->uri.rfind("implicitclass", 0) != 0; } }
        else if (part == 2 && l.rfind("printer ", 0) == 0) { auto f = split(l, ' '); if (auto* q = f.size() > 1 ? named(f[1]) : nullptr) q->state = l.find("disabled") != string::npos ? "Paused" : l.find("now printing") != string::npos ? "Printing" : "Ready"; }
        else if (part == 3) { size_t k = l.find("destination: "); if (k != string::npos) usual = trim(l.substr(k + 13)); }
        else if (part == 4) waiting++;
      }
      redraw();
    });
  }
  void seek() {
    seeking = true;
    note = "";
    app.exec({"env", "LC_ALL=C", "lpinfo", "--timeout", "12", "-l", "-v"}, [this](string o, int st) {
      seeking = false; sought = true;
      found.clear();
      Found f;
      auto keep = [&] {
        if (f.uri.find("://") == string::npos || f.uri.rfind("cups-", 0) == 0) return;
        for (auto& q : queues) if (q.uri == f.uri) return;
        if (f.name.empty() || f.name == "Unknown") f.name = f.uri;
        found.push_back(f);
      };
      for (auto& l : split(o, '\n')) {
        size_t e = l.find(" = ");
        if (e == string::npos) continue;
        string k = trim(l.substr(0, e)), v = trim(l.substr(e + 3));
        if (k == "Device: uri") { keep(); f = {v, "", ""}; } else if (k == "info" || (k == "make-and-model" && f.name.empty())) f.name = v; else if (k == "device-id") f.id = v;
      }
      keep();
      if (st && found.empty()) say("The search did not work: " + trim(o).substr(0, 120), true);
      redraw();
    });
    redraw();
  }
  static string queueName(const string& s) {
    string n;
    for (char ch : s) if (isalnum((unsigned char)ch) && ch > 0) n += ch; else if (!n.empty() && n.back() != '_') n += '_';
    while (!n.empty() && n.back() == '_') n.pop_back();
    return n.empty() ? "Printer" : n.substr(0, 60);
  }
  void addPrinter(const Found& f) {
    adding = true;
    say("Adding " + f.name + "…");
    auto install = [this, f](const string& model) {
      app.exec({"env", "LC_ALL=C", "lpadmin", "-p", queueName(f.name), "-D", f.name, "-E", "-v", f.uri, "-m", model}, [this, f](string o, int st) {
        adding = false;
        if (st) say("The printer could not be added. " + trim(o).substr(0, 160), true);
        else { say(f.name + " is ready"); found.erase(std::remove_if(found.begin(), found.end(), [&](auto& x) { return x.uri == f.uri; }), found.end()); address.set(""); }
        findPrinters();
      });
    };
    bool modern = f.uri.rfind("ipp", 0) == 0 || (f.uri.rfind("dnssd", 0) == 0 && f.uri.find("_ipp") != string::npos);
    if (modern) install("everywhere");
    else app.exec({"env", "LC_ALL=C", "lpinfo", "--device-id", f.id, "-m"}, [this, install](string o, int st) {  // an older printer needs a driver
      string first = st || trim(o).empty() ? "" : split(trim(split(o, '\n')[0]), ' ')[0];
      if (first.empty()) { adding = false; say("There is no driver for this printer", true); return; }
      install(first);
    });
  }
  void addAddress() {
    string a = trim(address.text);
    if (a.empty() || adding) return;
    if (a.find_first_of(" '\"") != string::npos) { say("That address is not valid", true); return; }
    addPrinter({a.find("://") != string::npos ? a : "ipp://" + a + "/ipp/print", a, ""});
  }
  void printers(Canvas& c, Rect r) {
    const Theme& t = theme();
    int n = int(queues.size()), m = int(found.size());
    double top = r.y, total = 30 + std::max(1, n) * 50.0 + 18 + 30 + std::max(1, m) * 44.0 + 12 + 34;
    Rect list{r.x, top, r.w, r.h - 30};
    c.clip(list);
    double y = heading(c, r.x, list.y - scroll, "Printers"), W = r.w - 12;
    card(c, {r.x, y, W, std::max(1, n) * 50.0});
    if (!n) { c.text(asking ? "Looking…" : "No printer yet", {r.x + 16, y, W - 32, 50}, t.dim); y += 50; }
    for (int i = 0; i < n; i++, y += 50) {
      auto& q = queues[i];
      string name = q.name, shown = name;
      std::replace(shown.begin(), shown.end(), '_', ' ');
      c.icon("printer", {r.x + 16, y + 14, 22, 22}, t.ink);
      c.text(shown, {r.x + 52, y + 6, W - 300, 20}, t.ink, {13.5, name == usual});
      c.text(string(name == usual ? "Used by default. " : "") + (q.ours ? q.state : "Found on the network"), {r.x + 52, y + 25, W - 300, 18}, t.dim, {12});
      double bx = r.x + W - 14;
      if (q.ours) iconButton(c, {bx -= 30, y + 10, 30, 30}, "close", [this, name, shown] { dialog.ask(this, "Remove " + shown + "?", "", {{"Cancel", nullptr}, {"Remove", [this, name] { app.exec({"lpadmin", "-x", name}, [this](string o, int st) { if (st) say(trim(o), true); findPrinters(); }); }, Danger}}); });
      button(c, {bx -= 92, y + 9, 86, 32}, "Test Page", [this, name] { app.exec({"lp", "-d", name, "/usr/share/cups/data/default-testpage.pdf"}, [this](string o, int st) { say(st ? trim(o) : "A test page is on its way", st); findPrinters(); }); });
      if (name != usual) button(c, {bx -= 104, y + 9, 98, 32}, "Use This", [this, name] { app.exec({"lpoptions", "-d", name}, [this](string, int) { findPrinters(); }); });
      if (i + 1 < n) c.fill({r.x + 52, y + 49, W - 64, 1}, t.hair);
    }
    y += 18;
    button(c, {r.x + W - 120, y - 4, 120, 30}, seeking ? "Searching…" : "Search", [this] { seek(); }, Plain, !seeking);
    y = heading(c, r.x, y, "Add a printer") + 6;
    card(c, {r.x, y, W, std::max(1, m) * 44.0});
    if (!m) { c.text(seeking ? "Searching by cable and on the network…" : sought ? "Nothing else was found" : "Modern network printers appear above by themselves. Search for the others.", {r.x + 16, y, W - 32, 44}, t.dim); y += 44; }
    for (int i = 0; i < m; i++, y += 44) {
      Found f = found[i];
      c.text(f.name, {r.x + 16, y + (f.uri == f.name ? 0 : 4), W - 130, f.uri == f.name ? 44.0 : 20}, t.ink);
      if (f.uri != f.name) c.text(f.uri.rfind("usb", 0) == 0 ? "Connected by USB" : f.uri, {r.x + 16, y + 22, W - 130, 17}, t.dim, {11.5});
      button(c, {r.x + W - 94, y + 7, 80, 30}, "Add", [this, f] { addPrinter(f); }, Plain, !adding);
      if (i + 1 < m) c.fill({r.x + 16, y + 43, W - 32, 1}, t.hair);
    }
    y += 12;
    field(c, {r.x, y, W - 90, 34}, address);
    button(c, {r.x + W - 80, y, 80, 34}, "Add", [this] { addAddress(); }, Plain, !adding && !address.text.empty());
    c.unclip();
    scrollbar(c, list, scroll, total);
    double by = r.y + r.h - 26;
    if (waiting && note.empty()) {
      c.text(std::to_string(waiting) + (waiting == 1 ? " document is waiting" : " documents are waiting"), {r.x + 4, by, r.w - 160, 28}, t.dim, {12.5});
      button(c, {r.x + r.w - 122, by, 110, 28}, "Cancel All", [this] { app.exec({"cancel", "-a"}, [this](string, int) { findPrinters(); }); });
    } else c.text(note, {r.x + 4, by, r.w - 8, 28}, noteBad ? t.warn : t.dim, {12.5});
  }

  // ---- software update

  vector<string> fresh;       // packages with a newer version
  bool counting = false, checking = false, autoOn = false, needsRestart = false, needsDesktop = false, updating = false;
  int updateTimer = 0, updateDone = 0;
  string updateText, freshDesktop;
  time_t lastCheck = 0;
  static bool live() { return liveSession(); }
  void readUpdates() {
    autoOn = readFile("/etc/apt/apt.conf.d/20auto-upgrades").find("Unattended-Upgrade \"1\"") != string::npos;
    needsRestart = !access("/run/reboot-required", F_OK);
    needsDesktop = oldDesktop();
    struct stat s;
    lastCheck = 0;
    for (auto p : {"/var/lib/apt/periodic/update-success-stamp", "/var/cache/apt/pkgcache.bin"}) if (!stat(p, &s)) lastCheck = std::max(lastCheck, s.st_mtime);
    counting = true;
    app.exec({"env", "LC_ALL=C", "apt-get", "-s", "-o", "Debug::NoLocking=true", "--with-new-pkgs", "upgrade"}, [this](string o, int) {
      counting = false;
      fresh.clear();
      freshDesktop = "";
      for (auto& l : split(o, '\n')) if (l.rfind("Inst ", 0) == 0) {
        auto f = split(l, ' ');
        if (f.size() < 3) continue;
        size_t a = l.find('('), b = l.find(' ', a);
        if (f[1] == "perch-desktop" && a != string::npos) freshDesktop = l.substr(a + 1, b - a - 1);
        else fresh.push_back(f[1]);
      }
      redraw();
    });
  }
  // The window manager still runs from a file that an update has replaced
  static bool oldDesktop() {
    bool old = false;
    if (DIR* d = opendir("/proc")) {
      while (dirent* e = readdir(d)) {
        char b[512];
        ssize_t n = isdigit((unsigned char)e->d_name[0]) ? readlink((string("/proc/") + e->d_name + "/exe").c_str(), b, sizeof b - 1) : -1;
        if (n > 0 && string(b, size_t(n)) == "/usr/bin/perch-wm (deleted)") old = true;
      }
      closedir(d);
    }
    return old;
  }
  void check() {
    checking = true;
    note = "";
    admin({"check"}, "Check for updates", [this](string o, int st) {
      checking = false;
      if (st) say(o.find("password") != string::npos || o.find("askpass") != string::npos ? "" : "The update servers could not be reached", true);
      readUpdates();
    });
  }
  void followUpdate() {
    if (updateTimer) return;
    updateTimer = app.timer(500, [this] {
      string s = trim(readFile("/run/perch-update/status"));
      int p = atoi(s.c_str());
      updating = !s.empty() && p >= 0 && p < 100;
      updateDone = std::max(0, p);
      updateText = s.find(' ') == string::npos ? "" : s.substr(s.find(' ') + 1);
      if (!updating) { app.cancel(updateTimer); updateTimer = 0; readUpdates(); }
      redraw();
    }, true);
  }
  void install() {
    note = "";
    admin({"upgrade"}, "Install updates", [this](string o, int st) {
      if (st && o.find("askpass") == string::npos && o.find("password") == string::npos) say("The updates could not be installed. Details are in /run/perch-update/log", true);
      if (!st) say("Everything is installed");
      readUpdates();
    });
    app.timer(1500, [this] { if (!access("/run/perch-update/status", F_OK)) followUpdate(); });
  }
  void updates(Canvas& c, Rect r) {
    const Theme& t = theme();
    int n = int(fresh.size()) + !freshDesktop.empty();
    bool restart = (needsRestart || needsDesktop) && !updating;
    card(c, {r.x, r.y, r.w, 92});
    bool good = lastCheck && !n && !restart && !updating && !checking && !counting;
    c.fill({r.x + 18, r.y + 24, 44, 44}, good ? rgb(0x1E9E57) : t.accent, 22);
    c.icon(good ? "check" : "refresh", {r.x + 28, r.y + 34, 24, 24}, rgb(0xFFFFFF));
    string head = updating ? updateText + "…" : checking ? "Checking…" : n ? std::to_string(n) + (n == 1 ? " update is ready" : " updates are ready") : counting ? "One moment…" : needsRestart ? "Restart to finish updating" : needsDesktop ? "The desktop was updated" : lastCheck ? "Everything is up to date" : "Look for updates";
    c.text(head, {r.x + 78, r.y + 18, r.w - 240, 28}, t.ink, {16, true});
    char b[80] = "This computer has not checked yet";
    if (lastCheck) strftime(b, sizeof b, "Last checked %-d %B, %H:%M", localtime(&lastCheck));
    if (updating) {
      Rect p{r.x + 78, r.y + 56, r.w - 100, 6};
      c.fill(p, Color{t.ink.r, t.ink.g, t.ink.b, 0.12}, 3);
      c.fill({p.x, p.y, std::max(6.0, p.w * updateDone / 100), 6}, t.accent, 3);
    } else {
      c.text(!note.empty() ? note : needsDesktop && !n && !needsRestart ? "Restart it to see the changes. Your programs stay open." : b, {r.x + 78, r.y + 46, r.w - (n ? 218 : 240), 24}, noteBad ? t.warn : t.dim, {12.5});
      if (n) button(c, {r.x + r.w - 130, r.y + 29, 114, 34}, "Install All", [this] { install(); }, Primary, !checking);
      else if (needsRestart) button(c, {r.x + r.w - 130, r.y + 29, 114, 34}, "Restart…", [this] { dialog.ask(this, "Restart the computer?", "Save your work first.", {{"Cancel", nullptr}, {"Restart", [] { launch({"perch-session", "--reboot"}); }, Primary}}); }, Primary);
      else if (needsDesktop) button(c, {r.x + r.w - 156, r.y + 29, 140, 34}, "Restart Desktop", [] {  // this window comes back too, as the new version
        launch({"perch-session", "--restart"});
        launch({"sh", "-c", "sleep 2; exec perch-settings updates"});
        app.quit(0);
      }, Primary);
      else button(c, {r.x + r.w - 130, r.y + 29, 114, 34}, "Check Now", [this] { check(); }, Plain, !checking && !counting);
    }
    double y = r.y + 110;
    card(c, {r.x, y, r.w, 62});
    c.text("Install security updates automatically", {r.x + 16, y + 9, r.w - 90, 22}, t.ink);
    c.text("Once a day, in the background. Firefox and the desktop are included.", {r.x + 16, y + 31, r.w - 90, 20}, t.dim, {12});
    toggle(c, {r.x + r.w - 58, y, 42, 62}, autoOn, [this] { bool on = !autoOn; admin({"auto", on ? "on" : "off"}, on ? "Turn on automatic updates" : "Turn off automatic updates", [this](string, int) { readUpdates(); }); });
    y += 80;
    if (n) {
      y = heading(c, r.x, y, "Ready to install");
      Rect l{r.x, y, r.w, r.y + r.h - y};
      card(c, l);
      l = l.inset(4);
      c.clip(l);
      double q = l.y - scroll;
      if (!freshDesktop.empty()) { c.text("Pipit desktop " + freshDesktop, {l.x + 12, q, l.w - 30, 30}, t.ink, {13.5, true}); q += 30; }
      for (auto& f : fresh) { if (q > l.y - 26 && q < l.y + l.h) c.text(f, {l.x + 12, q, l.w - 30, 26}, t.ink); q += 26; }
      c.unclip();
      scrollbar(c, l, scroll, q + scroll - l.y);
    } else if (live()) c.text("This is a live session: updates installed now are forgotten at shutdown.", {r.x + 4, y, r.w - 8, 44}, t.dim, {12.5, false, false, true});
  }
  bool firewall = false;

  void readModes() {
    app.exec({"xrandr"}, [this](string o, int st) {
      outputs.clear();
      if (st) { redraw(); return; }
      bool on = false;
      for (auto& l : split(o, '\n')) {
        if (l.empty() || l[0] == '\t') continue;
        if (l[0] != ' ') {
          on = l.find(" connected") != string::npos;
          if (on) outputs.push_back({l.substr(0, l.find(' ')), {}});
        } else if (on) {
          string m = trim(l);
          m = sizeOf(m.substr(0, m.find(' ')));
          if (m.find('x') == string::npos) continue;
          if (l.find('+') != string::npos && outputs.back().wants.empty()) outputs.back().wants = m;
          auto& v = outputs.back().modes;
          if (v.empty() || v.back().size != m) v.push_back({outputs.back().name, m, l.find('*') != string::npos});
        }
      }
      redraw();
    });
  }
  void setMode(const string& out, const string& mode) {
    revertMode = "";
    for (auto& o : outputs) if (o.name == out) for (auto& m : o.modes) if (m.current) revertMode = m.size;
    if (revertMode == mode) return;
    revertOutput = out;
    int w = 0, h = 0;
    if (sscanf(mode.c_str(), "%dx%d", &w, &h) != 2) return;
    vector<string> cmd{"sh", "-c", sizeCommand(out, w, h)};
    config::set("trial", out + ":" + mode + "@" + std::to_string(time(nullptr) + 30));  // so nothing takes it back meanwhile
    app.exec(cmd, [this, out, mode](string o, int st) {
      readModes();
      if (st) { config::set("trial", ""); dialog.ask(this, "This resolution does not work", trim(o), {{"OK", nullptr, Primary}}); return; }
      countdown = 15;  // a mode the screen cannot show must undo itself
      askKeep(out, mode);
      countTimer = app.timer(1000, [this, out, mode] {
        if (--countdown <= 0) { dialog.open = false; revert(); } else if (dialog.open) askKeep(out, mode);
        else revert();
        redraw();
      }, true);
    });
  }
  static string pretty(const string& size) { size_t x = size.find('x'); return x == string::npos ? size : size.substr(0, x) + " × " + size.substr(x + 1); }
  void otherSize(const string& out, const string& now) {
    size_t x = now.find('x');
    dialog.promptPair(this, "Width and height in pixels", now.substr(0, x), x == string::npos ? "" : now.substr(x + 1), "Use This Size", [this, out](string a, string b) {
      int w = atoi(trim(a).substr(0, 6).c_str()), h = atoi(trim(b).substr(0, 6).c_str());
      if (w >= 640 && h >= 480 && w <= 8192 && h <= 8192) setMode(out, std::to_string(w) + "x" + std::to_string(h));
      else dialog.ask(this, "That is not a size", "The smallest is 640 × 480, the largest 8192 × 8192.", {{"OK", nullptr, Primary}});
    });
  }
  void automatic(const string& out) {
    config::set("resolution", "");
    app.exec({"xrandr", "--output", out, "--preferred"}, [this](string, int) { readModes(); });
  }
  vector<MenuItem> sizes(const Output& o, bool fixed) {
    string out = o.name, now;
    vector<std::pair<int, int>> v;
    int pw = 0, ph = 0;
    double shape = sscanf(o.wants.c_str(), "%dx%d", &pw, &ph) == 2 && ph > 0 ? double(pw) / ph : 0;
    for (auto& m : o.modes) {
      int w, h;
      if (m.current) now = m.size;
      if (sscanf(m.size.c_str(), "%dx%d", &w, &h) != 2) continue;
      bool fits = w >= 1280 && (w * 20 >= h * 31 || std::abs(double(w) / h - shape) < 0.03);  // wide ones, and those shaped like the screen; the rest is under Other Size
      if ((fits || m.current) && std::find(v.begin(), v.end(), std::make_pair(w, h)) == v.end()) v.push_back({w, h});
    }
    std::sort(v.begin(), v.end(), [](auto a, auto b) { return (long)a.first * a.second > (long)b.first * b.second; });
    vector<MenuItem> items{{"Automatic" + (o.wants.empty() ? "" : " (" + pretty(o.wants) + ")"), [this, out] { automatic(out); }, true, !fixed}, {"", nullptr}};
    for (auto [w, h] : v) {
      string size = std::to_string(w) + "x" + std::to_string(h);
      items.push_back({pretty(size), [this, out, size] { setMode(out, size); }, true, fixed && size == now});
    }
    items.push_back({"", nullptr});
    items.push_back({"Other Size…", [this, out, now] { otherSize(out, now); }});
    return items;
  }
  void askKeep(const string& out, const string& mode) {
    dialog.ask(this, "Keep this resolution?", "It changes back in " + std::to_string(countdown) + " seconds.",
               {{"Change Back", [this] { revert(); }}, {"Keep " + mode, [this, out, mode] { app.cancel(countTimer); config::set("resolution", out + ":" + mode); config::set("trial", "");
                  if (app.wantedScale() != app.scale) { launch({"perch-settings", "display"}); app.quit(); }  // a window keeps the scale it was opened with
                }, Primary}});
  }
  void revert() {
    app.cancel(countTimer);
    config::set("trial", "");
    int w, h;
    if (sscanf(revertMode.c_str(), "%dx%d", &w, &h) == 2) app.exec({"sh", "-c", sizeCommand(revertOutput, w, h)}, [this](string, int) { readModes(); });
  }
  cairo_surface_t* thumb(const string& n) {
    auto& s = thumbs[n];
    if (!s) {
      s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 320, 200);
      cairo_t* cr = cairo_create(s);
      drawWallpaper(cr, 320, 200, n);
      cairo_destroy(cr);
    }
    return s;
  }
  void checkPassword() {
    app.exec({"passwd", "-S"}, [this](string o, int st) { auto f = split(o, ' '); hasPass = !st && f.size() > 1 && f[1] == "P"; redraw(); });
  }
  // passwd does the work, and with it the system's own rules. The words travel over a pipe, never on a command line.
  void changePassword() {
    if (changing) return;
    auto bad = [this](const string& s) { note = s; noteBad = true; redraw(); };
    if (hasPass && oldPass.text.empty()) return bad("Enter your current password");
    if (newPass.text.size() < 6) return bad("Use at least 6 characters");
    if (newPass.text != again.text) return bad("The two new passwords are different");
    changing = true;
    note = "";
    string in = (hasPass ? oldPass.text + "\n" : "") + newPass.text + "\n" + again.text + "\n";
    app.exec({"env", "LC_ALL=C", "passwd"}, [this, bad](string o, int st) {
      changing = false;
      if (!st) {
        for (auto f : {&oldPass, &newPass, &again}) f->set("");
        focusField(nullptr);
        note = "Your password is changed"; noteBad = false;
        checkPassword();
        return;
      }
      string l = lower(o);
      bad(l.find("authentication") != string::npos ? "The current password is not right" : l.find("unchanged") != string::npos || l.find("same") != string::npos ? "The new password is the same as the old one"
          : l.find("simple") != string::npos || l.find("similar") != string::npos || l.find("palindrome") != string::npos ? "That password is too easy to guess" : "The password was not changed");
    }, in);
    redraw();
  }
  vector<AppMenu> menus() override {
    AppMenu v{"View", {}};
    static const char* names[] = {"Appearance", "Display", "Sound", "Network", "Bluetooth", "Mouse & Trackpad", "Keyboard", "Printers", "Security", "Software Update", "Date and Time", "About"};
    for (int i = 0; i < Count; i++) v.items.push_back({names[i], [this, i] { page = Page(i); opened(); }, true, i == page});
    if (dialog.open || network.sheet()) return {};
    return {{"File", {{"Close Window", [] { app.quit(); }, true, false, "Ctrl W"}}}, v};
  }
  bool key(const Key& k) override {
    if (dialog.key(this, k)) return true;
    if (page == Network && network.key(k)) return true;
    if (k.ctrl && k.sym == XK_w) app.quit();
    if (page == Security && k.sym == XK_Tab) focusField(focus == &oldPass ? &newPass : focus == &newPass ? &again : hasPass ? &oldPass : &newPass);
    return true;
  }
  // A group of rows on a rounded card
  void card(Canvas& c, Rect r) { const Theme& t = theme(); c.fill(r, t.dark ? t.raised : t.surface, 14); c.stroke(r, t.hair, 14); }
  void rowLine(Canvas& c, Rect r) { c.fill({r.x + 16, r.y + r.h - 1, r.w - 32, 1}, theme().hair); }
  // ---- pages

  double heading(Canvas& c, double x, double y, const string& s) { c.text(s, {x + 4, y, 460, 24}, theme().ink, {13, true}); return y + 30; }

  void appearance(Canvas& c, Rect r) {
    const Theme& t = theme();
    double y = heading(c, r.x, r.y, "Wallpaper");
    string now = config::get("wallpaper", "tide");
    vector<string> names = wallpaperNames();
    if (now[0] == '/') names.push_back(now);
    int per = 6, i = 0;
    const double gap = 11;
    double tw = (r.w - gap * (per - 1)) / per, th = tw * 0.60, x = r.x;
    for (auto& n : names) {
      Rect b{x, y, tw, th};
      cairo_save(c.cr);
      cairo_new_sub_path(c.cr);
      double q = 12;
      cairo_arc(c.cr, b.x + b.w - q, b.y + q, q, -M_PI / 2, 0); cairo_arc(c.cr, b.x + b.w - q, b.y + b.h - q, q, 0, M_PI / 2);
      cairo_arc(c.cr, b.x + q, b.y + b.h - q, q, M_PI / 2, M_PI); cairo_arc(c.cr, b.x + q, b.y + q, q, M_PI, 1.5 * M_PI);
      cairo_clip(c.cr);
      double k = std::max(b.w / 320, b.h / 200);
      cairo_translate(c.cr, b.x + (b.w - 320 * k) / 2, b.y + (b.h - 200 * k) / 2);
      cairo_scale(c.cr, k, k);
      cairo_set_source_surface(c.cr, thumb(n), 0, 0);
      cairo_paint(c.cr);
      cairo_restore(c.cr);
      if (n == now) c.stroke(b.inset(-3.5), t.accent, 15.5, 2.5); else c.stroke(b, t.hair, 12);
      zone(c, b, [n](const Mouse&) { config::set("wallpaper", n); });
      if (++i % per == 0) { x = r.x; y += th + gap; } else x += tw + gap;
    }
    if (i % per) y += th + gap;
    c.text("Right-click a picture in Files to use your own.", {r.x + 4, y - 6, r.w, 22}, t.dim, {12});
    y += 26;
    const double R = 46;
    Rect b{r.x, y, r.w, R * 5};
    card(c, b);
    auto label = [&](const char* s) { c.text(s, {b.x + 16, y, 200, R}, t.ink); };
    auto line = [&] { rowLine(c, {b.x, y, b.w, R}); y += R; };
    double rx = b.x + b.w - 16;
    label("Appearance");
    drawChoice(this, c, {rx - 170, y + 8, 170, 30}, {{"light", "Light"}, {"dark", "Dark"}}, t.dark ? "dark" : "light", [](string v) { config::set("mode", v); });
    line();
    label("Accent colour");
    static const std::pair<const char*, unsigned> accents[] = {{"blue", 0x1668E3}, {"teal", 0x0B8F87}, {"violet", 0x7B4DE0}, {"rose", 0xD93A74}, {"amber", 0xC96A06}, {"graphite", 0x62626C}};
    string a = config::get("accent", "blue");
    x = rx - 6 * 32 + 8;
    for (auto& [n, col] : accents) {
      Rect d{x, y + 11, 24, 24};
      c.gradient(d, 12, mix(rgb(col), rgb(0xFFFFFF), 0.18), rgb(col));
      if (a == n) c.fill(d.inset(8), rgb(0xFFFFFF), 4);
      string id = n;
      zone(c, d, [id](const Mouse&) { config::set("accent", id); });
      x += 32;
    }
    line();
    label("Glass transparency");
    bool glass = config::get("transparency", "on") != "off";
    toggle(c, {rx - 42, y, 42, R}, glass, [glass] { config::set("transparency", glass ? "off" : "on"); });
    line();
    label("Hide the dock when not in use");
    bool hide = config::get("dock") == "hide";
    toggle(c, {rx - 42, y, 42, R}, hide, [hide] { config::set("dock", hide ? "show" : "hide"); });
    line();
    label("Magnify icons in the dock");
    bool mag = config::get("magnify", "on") != "off";
    toggle(c, {rx - 42, y, 42, R}, mag, [mag] { config::set("magnify", mag ? "off" : "on"); });
  }
  void displays(Canvas& c, Rect r) {
    const Theme& t = theme();
    double y = r.y;
    if (outputs.empty()) { c.text("No display information available", {r.x + 4, y, r.w, 30}, t.dim); return; }
    for (auto& o : outputs) {
      if (outputs.size() > 1) y = heading(c, r.x, y, o.name);
      card(c, {r.x, y, r.w, 54});
      c.text("Resolution", {r.x + 16, y, 200, 54}, t.ink);
      bool fixed = config::get("resolution").rfind(o.name + ":", 0) == 0;
      string now;
      for (auto& m : o.modes) if (m.current) now = m.size;
      Rect b{r.x + r.w - 256, y + 11, 240, 32};
      c.fill(b, Color{t.ink.r, t.ink.g, t.ink.b, 0.07}, 9);
      c.text(fixed ? pretty(now) : "Automatic (" + pretty(now) + ")", {b.x + 14, b.y, b.w - 44, b.h}, t.ink);
      double cx = b.x + b.w - 18, cy = b.y + b.h / 2;
      for (double s : {-1.0, 1.0}) { c.line(cx - 4, cy + s * 3, cx, cy + s * 7, t.dim, 1.6); c.line(cx, cy + s * 7, cx + 4, cy + s * 3, t.dim, 1.6); }
      zone(c, b, [this, b, o, fixed](const Mouse& m) { app.menu(m.rootX - app.px(m.x - b.x), m.rootY - app.px(m.y - b.y - b.h - 4), sizes(o, fixed)); });
      y += 60;
      if (ScreenFit::isVirtual(o.name)) { c.text("Automatic follows the size of the virtual machine's window.", {r.x + 4, y, r.w - 8, 20}, t.dim, {12.5}); y += 26; }
      y += 10;
    }
    y = heading(c, r.x, y, "Size of text and windows");
    string s = config::get("scale", "auto");
    drawChoice(this, c, {r.x, y, r.w, 34}, {{"auto", "Automatic"}, {"1", "100%"}, {"1.25", "125%"}, {"1.5", "150%"}, {"2", "200%"}}, s, [this, s](string id) {
      if (s == id) return;
      dialog.ask(this, "Restart the desktop?", "Your programs stay open. Windows that are already open keep their size until you reopen them.", {{"Cancel", nullptr}, {"Restart Desktop", [id] {
        config::set("scale", id);
        launch({"perch-session", "--restart"});
      }, Primary}});
    });
  }
  void soundPage(Canvas& c, Rect r) {
    const Theme& t = theme();
    double y = heading(c, r.x, r.y, "Output volume");
    if (!sound.ok) { c.text("No sound device was found.", {r.x + 4, y, r.w, 30}, t.dim); return; }
    card(c, {r.x, y, r.w, 54});
    y += 10;
    iconButton(c, {r.x + 10, y, 34, 34}, sound.muted ? "mute" : "volume", [this] { sound.muted = !sound.muted; applySound(sound.volume, sound.muted); });
    slider(c, {r.x + 48, y, r.w - 124, 34}, sound.muted ? 0 : sound.volume, [this](double v) {
      sound.volume = v; sound.muted = false;
      applySound(v, false);
    });
    c.text(sound.muted ? "Muted" : std::to_string(int(std::round(sound.volume * 100))) + "%", {r.x + r.w - 76, y, 60, 34}, t.ink, {13, true, false, false, 1});
  }
  void pointer(Canvas& c, Rect r) {
    const Theme& t = theme();
    double y = heading(c, r.x, r.y, "Scrolling");
    auto line = [&](const char* name, const char* about, const char* key, const char* normal) {
      c.text(name, {r.x + 16, y + 8, r.w - 90, 22}, t.ink);
      c.text(about, {r.x + 16, y + 29, r.w - 90, 20}, t.dim, {12});
      bool on = config::get(key, normal) == "on";
      string k = key;
      toggle(c, {r.x + r.w - 58, y, 42, 58}, on, [k, on] { config::set(k, on ? "off" : "on"); });
    };
    card(c, {r.x, y, r.w, 58});
    line("Natural scrolling", "The page follows your fingers, as on a phone or a Mac.", "naturalscroll", "on");
    y = heading(c, r.x, y + 82, "Pointer");
    card(c, {r.x, y, r.w, 110});
    c.text("Speed", {r.x + 16, y, 120, 52}, t.ink);
    double v = (std::clamp(atof(config::get("pointerspeed", "0").c_str()), -1.0, 1.0) + 1) / 2;
    c.text("Slow", {r.x + r.w - 330, y, 44, 52}, t.dim, {12});
    slider(c, {r.x + r.w - 290, y, 220, 52}, v, [](double k) { char b[16]; k = k * 2 - 1; snprintf(b, sizeof b, "%d", int(std::lround((std::abs(k) < 0.08 ? 0 : k) * 100))); config::set("pointerspeed", string(b[0] == '-' ? "-" : "") + (std::abs(atoi(b)) >= 100 ? "1" : "0." + string(std::abs(atoi(b)) < 10 ? "0" : "") + std::to_string(std::abs(atoi(b))))); });
    c.text("Fast", {r.x + r.w - 60, y, 44, 52}, t.dim, {12, false, false, false, 1});
    rowLine(c, {r.x, y, r.w, 52});
    y += 52;
    line("Tap to click", "A tap on the trackpad counts as a press.", "tapclick", "on");
  }
  void keyboard(Canvas& c, Rect r) {
    double y = heading(c, r.x, r.y, "Keyboard layout");
    string now = config::get("keyboard", "us");
    double bw = (r.w - 14 - 24) / 4;
    Rect list{r.x, y, r.w, r.h - 32 - 54};
    c.clip(list);
    int i = 0;
    for (auto& [id, label] : keyboardLayouts) {
      string v = id;
      button(c, {r.x + (i % 4) * (bw + 8), y - scroll + (i / 4) * 40.0, bw, 32}, label, [v] {
        config::set("keyboard", v);
        size_t p = v.find(':');
        app.exec({"setxkbmap", "-layout", v.substr(0, p), "-variant", p == string::npos ? "" : v.substr(p + 1)});
      }, now == v ? Primary : Plain);
      i++;
    }
    c.unclip();
    scrollbar(c, list, scroll, std::ceil(i / 4.0) * 40);
    field(c, {r.x, r.y + r.h - 38, r.w, 36}, tryLayout);
  }
  void security(Canvas& c, Rect r) {
    const Theme& t = theme();
    double y = heading(c, r.x, r.y, "Screensaver and lock");
    card(c, {r.x, y, r.w, 156});
    c.text("Screensaver after", {r.x + 16, y, 200, 52}, t.ink);
    drawChoice(this, c, {r.x + r.w - 16 - 330, y + 10, 330, 32}, {{"2", "2 min"}, {"5", "5 min"}, {"10", "10 min"}, {"30", "30 min"}, {"0", "Never"}}, config::get("saverafter", "5"), [](string v) { config::set("saverafter", v); });
    rowLine(c, {r.x, y, r.w, 52});
    y += 52;
    c.text("Lock after", {r.x + 16, y, 200, 52}, hasPass ? t.ink : t.dim);
    drawChoice(this, c, {r.x + r.w - 16 - 330, y + 10, 330, 32}, {{"1", "1 min"}, {"5", "5 min"}, {"10", "10 min"}, {"30", "30 min"}, {"0", "Never"}}, config::get("lockafter", "10"), [](string v) { config::set("lockafter", v); });
    rowLine(c, {r.x, y, r.w, 52});
    c.text(hasPass ? "It also locks when the computer sleeps." : "Set a password below to use the screen lock.", {r.x + 16, y + 52, r.w - 260, 52}, t.dim, {12.5});
    button(c, {r.x + r.w - 224, y + 62, 100, 32}, "Preview", [] { launch({"perch-session", "--saver"}); });
    button(c, {r.x + r.w - 116, y + 62, 100, 32}, "Lock Now", [] { launch({"perch-session", "--lock"}); }, Plain, hasPass);
    y = heading(c, r.x, y + 128, hasPass ? "Change password" : "Set a password");
    double fh = 34, rows = hasPass ? 3 : 2;
    card(c, {r.x, y, r.w, rows * 44 + 66});
    y += 14;
    auto line = [&](const char* label, TextField& f) {
      c.text(label, {r.x + 16, y, 190, fh}, t.ink);
      field(c, {r.x + 210, y, r.w - 226, fh}, f);
      y += 44;
    };
    if (hasPass) line("Current password", oldPass);
    line("New password", newPass);
    line("Repeat", again);
    c.text(note, {r.x + 16, y, r.w - 180, fh}, noteBad ? t.warn : t.dim, {12.5});
    button(c, {r.x + r.w - 146, y, 130, fh}, changing ? "Changing…" : hasPass ? "Change" : "Set Password", [this] { changePassword(); }, Primary, !changing && !newPass.text.empty());
    y += 66 - 14 + 16;
    card(c, {r.x, y, r.w, 62});
    c.text("Firewall", {r.x + 16, y + 9, r.w - 90, 22}, t.ink);
    c.text("Keeps other computers on the network from connecting to this one.", {r.x + 16, y + 31, r.w - 90, 20}, t.dim, {12});
    toggle(c, {r.x + r.w - 58, y, 42, 62}, firewall, [this] { bool on = !firewall; admin({"firewall", on ? "on" : "off"}, on ? "Turn on the firewall" : "Turn off the firewall", [this](string, int) { firewall = readFile("/etc/ufw/ufw.conf").find("ENABLED=yes") != string::npos; }); });
    y += 70;
    if (live())
      c.text("This is a live session: a password set here is forgotten at shutdown. Install Pipit to keep one.", {r.x + 4, y, r.w - 8, 44}, t.dim, {12.5, false, false, true});
  }
  void clock(Canvas& c, Rect r) {
    const Theme& t = theme();
    time_t now = time(nullptr);
    char b[64];
    strftime(b, sizeof b, "%A %-d %B %Y, %H:%M", localtime(&now));
    card(c, {r.x, r.y, r.w, 92});
    c.text(b, {r.x + 16, r.y, r.w - 32, 46}, t.ink, {15, true});
    rowLine(c, {r.x, r.y, r.w, 46});
    c.text("12-hour clock", {r.x + 16, r.y + 46, 260, 46}, t.ink);
    bool twelve = config::get("clock") == "12";
    toggle(c, {r.x + r.w - 58, r.y + 46, 42, 46}, twelve, [twelve] { config::set("clock", twelve ? "24" : "12"); });
    double y = heading(c, r.x, r.y + 110, "Time zone: " + (zone_.empty() ? string("unknown") : zone_));
    field(c, {r.x, y, r.w, 34}, search, "search");
    y += 42;
    Rect list{r.x, y, r.w, r.y + r.h - y - (note.empty() ? 0 : 28)};
    card(c, list);
    list = list.inset(5);
    vector<const string*> m;
    string q = lower(trim(search.text));
    std::replace(q.begin(), q.end(), ' ', '_');
    for (auto& z : zones) if (q.empty() || lower(z).find(q) != string::npos) m.push_back(&z);
    scroll = std::clamp(scroll, 0.0, std::max(0.0, double(m.size()) * 28 - list.h));
    c.clip(list);
    for (size_t i = size_t(scroll / 28); i < m.size(); i++) {
      Rect row{list.x, list.y + double(i) * 28 - scroll, list.w - 12, 28};
      if (row.y > list.y + list.h) break;
      string z = *m[i], shown = z;
      std::replace(shown.begin(), shown.end(), '_', ' ');
      Color ink = this->row(c, row, z == zone_);
      c.text(shown, row.inset(12, 0), ink, {13, z == zone_});
      zone(c, row, [this, z](const Mouse&) {
        app.exec({"timedatectl", "--no-ask-password", "set-timezone", z}, [this, z](string o, int st) {
          if (!st) { zone_ = z; tzset(); note = "The time zone is set"; config::set("zone", z); }
          else note = trim(o).empty() ? "The time zone could not be changed" : trim(o);
          redraw();
        });
      });
    }
    c.unclip();
    scrollbar(c, list, scroll, double(m.size()) * 28);
    if (!note.empty()) c.text(note, {r.x, r.y + r.h - 24, r.w, 24}, t.dim, {12.5});
  }
  void about(Canvas& c, Rect r) {
    const Theme& t = theme();
    c.icon("perch-logo", {r.x + r.w / 2 - 44, r.y, 88, 88}, {});
    string os = "Linux", debian = trim(readFile("/etc/debian_version")), cpu = "Unknown", mem;
    for (auto& l : split(readFile("/etc/os-release"), '\n')) if (l.rfind("PRETTY_NAME=", 0) == 0) { os = l.substr(12); os.erase(std::remove(os.begin(), os.end(), '"'), os.end()); }
    for (auto& l : split(readFile("/proc/cpuinfo"), '\n')) if (l.rfind("model name", 0) == 0) { cpu = trim(l.substr(l.find(':') + 1)); break; }
    for (auto& l : split(readFile("/proc/meminfo"), '\n')) if (l.rfind("MemTotal:", 0) == 0) mem = humanMemory(atof(l.c_str() + 9) * 1024);
    c.text(os, {r.x, r.y + 96, r.w, 32}, t.ink, {21, true, false, false, 0});
    c.text(string("Perch desktop ") + PERCH_VERSION, {r.x, r.y + 126, r.w, 22}, t.dim, {13, false, false, false, 0});
    utsname u;
    uname(&u);
    double up = atof(readFile("/proc/uptime").c_str());
    char b[64];
    snprintf(b, sizeof b, "%d h %d min", int(up / 3600), int(up / 60) % 60);
    struct statvfs fs;
    string disk = statvfs("/", &fs) ? "" : humanSize(double(fs.f_bavail) * fs.f_frsize) + " free";
    vector<std::pair<string, string>> rows{{"Based on", "Debian " + debian}, {"Kernel", u.release}, {"Architecture", !strcmp(u.machine, "x86_64") ? "AMD64" : !strcmp(u.machine, "aarch64") ? "ARM64" : u.machine}, {"Processor", cpu},
      {"Memory", mem}, {liveSession() ? "Room for changes" : "Storage", disk}, {"Computer name", u.nodename}, {"Running for", b}};
    double y = r.y + 164;
    card(c, {r.x, y, r.w, double(rows.size()) * 34});
    for (auto& [k, v] : rows) {
      c.text(k, {r.x + 16, y, 150, 34}, t.dim);
      c.text(v, {r.x + 176, y, r.w - 192, 34}, t.ink, {13, false, false, false, 1});
      if (&k != &rows.back().first) rowLine(c, {r.x, y, r.w, 34});
      y += 34;
    }
    if (liveSession())
      c.text("This is a live session. Files and settings are kept in memory and disappear at shutdown. Use Install Pipit on the desktop to keep them.",
             {r.x + 4, y + 12, r.w - 8, 50}, t.dim, {12.5, false, false, true});
  }
  void paint(Canvas& c) override {
    const Theme& t = theme();
    double side = 214;
    titlebar(c, {0, 0, w, BarH});
    c.fill({side, 0, w - side, h}, t.bg);
    c.glass({0, 0, side, h}, 0, Glass::Sidebar);
    c.fill({side - 1, 0, 1, h}, t.hair);
    lights(c, BarH / 2);
    struct Tab { const char *name, *icon; unsigned tint; };
    static const Tab tabs[] = {{"Appearance", "paint", 0x7B4DE0}, {"Display", "display", 0x1668E3}, {"Sound", "volume", 0xD93A74}, {"Network", "wired", 0x1E9E57}, {"Bluetooth", "bluetooth", 0x1668E3}, {"Mouse & Trackpad", "mouse", 0x0B8F87}, {"Keyboard", "keyboard", 0x62626C},
                               {"Printers", "printer", 0x0B8F87}, {"Security", "lock", 0x1E9E57}, {"Software Update", "refresh", 0x62626C}, {"Date and Time", "clock", 0xC96A06}, {"About", "info", 0x62626C}};
    for (int i = 0; i < Count; i++) {
      Rect b{10, BarH + 6 + i * 38.0, side - 21, 36};
      if (i == page) c.fill(b, Color{t.ink.r, t.ink.g, t.ink.b, t.dark ? 0.14 : 0.09}, 10); else if (hovering(b)) c.fill(b, Color{t.ink.r, t.ink.g, t.ink.b, 0.045}, 10);
      Rect k{b.x + 8, b.y + 6, 24, 24};
      c.gradient(k, 7, mix(rgb(tabs[i].tint), rgb(0xFFFFFF), 0.2), rgb(tabs[i].tint));
      c.icon(tabs[i].icon, k.inset(4.5), rgb(0xFFFFFF));
      c.text(tabs[i].name, {b.x + 41, b.y, b.w - 44, 36}, t.glassInk, {13, i == page});
      zone(c, b, [this, i](const Mouse&) { page = Page(i); opened(); });
    }
    pageIn = approach(pageIn, 1, 0.20);
    if (pageIn < 1) animate();
    c.beginFade();
    c.text(tabs[page].name, {side + 26, 0, 300, BarH}, t.ink, {16, true});
    Rect r{side + 26, BarH + 10 + 10 * (1 - pageIn), w - side - 52, h - BarH - 28};
    switch (page) {
      case Appearance: appearance(c, r); break;
      case Displays: displays(c, r); break;
      case SoundPage: soundPage(c, r); break;
      case Network: network.paint(c, r); break;
      case Bluetooth: bluetooth(c, r); break;
      case Pointer: pointer(c, r); break;
      case Keyboard: keyboard(c, r); break;
      case Printers: printers(c, r); break;
      case Updates: updates(c, r); break;
      case Security: security(c, r); break;
      case Clock: clock(c, r); break;
      default: about(c, r);
    }
    c.endFade(pageIn);
    network.over(c);
    dialog.paint(this, c);
  }
};
}  // namespace

int main(int argc, char** argv) {
  if (!app.open("perch-settings")) return 1;
  Settings s(argc > 1 ? argv[1] : "");
  return app.run();
}
