// perch-settings: how the desktop looks, screens, sound, networks, Bluetooth, keyboard, printers, users, security, updates, time.
#include "bluetooth.h"
#include "picture.h"
#include "power.h"
#include "dialog.h"
#include "layouts.h"
#include "netpage.h"
#include "displaypage.h"
#include "saver.h"
#include "sounds.h"
#include "userpage.h"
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
  enum Page { Network, Bluetooth, SoundPage, Displays, Appearance, Wallpapers, Saver, PowerPage, Users, Security, Keyboard, Pointer, Printers, About, Updates, Clock, Count } page = Network;
  // Pages that belong together share one line of the sidebar. The names are what perch-settings takes as its argument
  struct Tab { const char *id, *name; };
  static constexpr Tab tabs[] = {{"network", "Network"}, {"bluetooth", "Bluetooth"}, {"sound", "Sound"}, {"display", "Display"}, {"appearance", "Style"}, {"wallpaper", "Wallpaper"}, {"screensaver", "Screensaver"}, {"power", "Power"},
                                 {"users", "Users"}, {"security", "Security"}, {"keyboard", "Keyboard"}, {"pointer", "Mouse & Trackpad"}, {"printers", "Printers"}, {"about", "About"}, {"updates", "Software Update"}, {"time", "Date & Time"}};
  struct Group { const char *name, *icon; unsigned tint; Page first, last; };
  static constexpr Group groups[] = {{"Network", "wired", 0x1E9E57, Network, Network}, {"Bluetooth", "bluetooth", 0x1668E3, Bluetooth, Bluetooth}, {"Sound", "volume", 0xD93A74, SoundPage, SoundPage}, {"Display", "display", 0x1668E3, Displays, Displays},
                                     {"Appearance", "paint", 0x7B4DE0, Appearance, Saver}, {"Power", "battery", 0x1E9E57, PowerPage, PowerPage}, {"Users & Security", "users", 0xC96A06, Users, Security},
                                     {"Keyboard & Mouse", "keyboard", 0x62626C, Keyboard, Pointer}, {"Printers", "printer", 0x0B8F87, Printers, Printers}, {"General", "info", 0x62626C, About, Clock}};
  static const Group& groupOf(Page p) { for (auto& g : groups) if (p >= g.first && p <= g.last) return g; return groups[0]; }
  Sound sound;
  string zone_, note;
  vector<string> zones;
  TextField search, tryLayout, oldPhrase, newPhrase, again;
  bool changing = false, noteBad = false, phrase = false;
  double scroll = 0;
  std::map<string, cairo_surface_t*> thumbs;
  Dialog dialog;
  NetPage network{this, &dialog};
  DisplayPage display{this, &dialog};
  SoundDevices devices;
  Meter meter;
  UserPage users{this, &dialog, [this](vector<string> t, const string& why, const string& in, std::function<void(string, int)> f) { admin(t, why, f, in); }};

  explicit Settings(const string& start) : View("Settings", 820, 624) {
    for (int i = 0; i < Count; i++) if (start == tabs[i].id) page = Page(i);
    search.placeholder = "Search cities";
    search.onChange = [this] { scroll = 0; };
    tryLayout.placeholder = "Type here to try the layout";
    for (auto f : {&oldPhrase, &newPhrase, &again}) { f->secret = true; f->onEnter = [this] { changePhrase(); }; }
    newPhrase.placeholder = "At least 8 characters";
    devices.changed = [this] { redraw(); };
    meter.changed = [this] { redraw(); };
    app.timer(2000, [this] {
      if (!visible) return;
      if (page == Network) network.poll();
      if (page == Displays) display.read(false);
      if (page == PowerPage) if (Power p = Power::read(); !(p == power)) { power = p; redraw(); }
      if (page == SoundPage && !captured) readDevices();
    }, true);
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
    phrase = false;
    if (page == Displays) display.opened();
    if (page == Users || page == Security || page == Saver) users.opened();
    if (page == Saver) sceneFrom = seconds(); else { scene.reset(); for (auto& [n, s] : small) if (s) cairo_surface_destroy(s); small.clear(); }
    if (page == Security) { encrypted = readCrypt(); firewall = trim(readFile("/etc/ufw/ufw.conf")).find("ENABLED=yes") != string::npos; }
    if (page == Network) network.opened();
    if (page == Bluetooth) openBlue();
    if (page == Printers) findPrinters();
    if (page == Updates) { readUpdates(); readLog(); if (access(UpdateStatus, F_OK) == 0) followUpdate(); }
    if (page == SoundPage) readDevices(); else meter.stop();
    if (page == Clock) {
      app.exec({"timedatectl", "show", "-p", "Timezone", "--value"}, [this](string o, int) { zone_ = trim(o); redraw(); });
      if (zones.empty()) app.exec({"timedatectl", "list-timezones"}, [this](string o, int st) { if (!st) zones = split(o, '\n'); redraw(); });
    }
  }
  // Runs one of the tasks of /usr/lib/perch/admin; sudo asks for the password in a window of its own
  void admin(vector<string> task, const string& reason, std::function<void(string, int)> f, const string& input = "") {
    vector<string> v{"env", "PERCH_REASON=" + reason, "SUDO_ASKPASS=/usr/bin/perch-askpass", "sudo", "-A", "/usr/lib/perch/admin"};
    v.insert(v.end(), task.begin(), task.end());
    app.exec(v, [this, f](string o, int st) { f(o, st); redraw(); }, input);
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
    for (auto p : {"/var/lib/apt/periodic/update-success-stamp", "/var/lib/apt/periodic/update-stamp", "/var/cache/apt/pkgcache.bin"}) if (!stat(p, &s)) lastCheck = std::max(lastCheck, s.st_mtime);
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
  // Follows the update from the click on: what it is doing, how far it is, and what apt says
  static constexpr const char *UpdateStatus = "/run/perch-update/status", *UpdateLog = "/run/perch-update/log";
  static long long changed(const char* f) { struct stat s; return stat(f, &s) ? 0 : s.st_mtim.tv_sec * 1000000000LL + s.st_mtim.tv_nsec + (long long)s.st_ino; }
  string updateDetail;
  vector<string> logLines;
  long long logSeen = 0, statusBefore = 0;
  bool showLog = false, waitingForUpdate = false, logStuck = true;
  double updateShown = 0, logScroll = 0;
  void readLog() {
    long long now = changed(UpdateLog);
    if (now == logSeen) return;
    logSeen = now;
    logLines.clear();
    for (auto l : split(readFile(UpdateLog), '\n')) {
      size_t cr = l.rfind('\r', l.size() < 2 ? 0 : l.size() - 2);  // a line that was written over
      if (cr != string::npos && cr + 1 < l.size()) l = l.substr(cr + 1);
      while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
      logLines.push_back(l);
    }
    while (!logLines.empty() && logLines.back().empty()) logLines.pop_back();
    if (logStuck) logScroll = 1e9;
  }
  void followUpdate() {
    if (updateTimer) return;
    auto look = [this] {
      readLog();
      if (waitingForUpdate && changed(UpdateStatus) == statusBefore) { redraw(); return; }  // the password is still being asked for
      waitingForUpdate = false;
      string s = readFile(UpdateStatus);
      while (!s.empty() && s.back() == '\n') s.pop_back();
      int p = atoi(s.c_str());
      updating = !s.empty() && p >= 0 && p < 100;
      updateDone = std::max(0, p);
      size_t sp = s.find(' '), tab = s.find('\t');
      updateText = sp == string::npos ? "" : s.substr(sp + 1, tab == string::npos ? tab : tab - sp - 1);
      updateDetail = tab == string::npos ? "" : s.substr(tab + 1);
      if (!updating) { app.cancel(updateTimer); updateTimer = 0; updateShown = 0; readUpdates(); }
      redraw();
    };
    updateTimer = app.timer(250, look, true);
    look();
  }
  void install() {
    note = "";
    waitingForUpdate = true;
    updateShown = 0;
    statusBefore = changed(UpdateStatus);
    followUpdate();
    admin({"upgrade"}, "Install updates", [this](string o, int st) {
      waitingForUpdate = updating = false;
      if (updateTimer) { app.cancel(updateTimer); updateTimer = 0; }
      readLog();
      if (st && o.find("askpass") == string::npos && o.find("password") == string::npos) { say("The updates could not be installed", true); showLog = true; }
      if (!st) { fresh.clear(); freshDesktop = ""; say("Everything is installed"); }
      readUpdates();
    });
  }
  void updateLog(Canvas& c, Rect l) {  // like a terminal
    c.fill(l, rgb(0x14161C), 14);
    c.stroke(l, theme().hair, 14);
    Rect in = l.inset(14, 10);
    const double lh = 17, all = double(logLines.size()) * lh;
    double most = std::max(0.0, all - in.h);
    logScroll = std::min(logScroll, most);
    logStuck = logScroll > most - lh;
    c.clip(in);
    if (logLines.empty()) c.text("Nothing yet", {in.x, in.y, in.w, lh}, rgb(0x8A8F9C), {12, false, true});
    for (size_t i = size_t(std::max(0.0, logScroll) / lh); i < logLines.size(); i++) {
      double y = in.y + double(i) * lh - logScroll;
      if (y > in.y + in.h) break;
      auto& s = logLines[i];
      bool bad = s.rfind("E:", 0) == 0 || s.rfind("dpkg: error", 0) == 0;
      c.text(s, {in.x, y, in.w - 8, lh}, bad ? rgb(0xFF8A80) : s.rfind("# ", 0) == 0 ? rgb(0x7FD1FF) : rgb(0xD6DAE3), {12, false, true});
    }
    c.unclip();
    wheelZone(c, l, [this, most](double d) { logScroll = std::clamp(logScroll + d * 60, 0.0, most); logStuck = logScroll > most - 17; });
    if (all > in.h) { double k = in.h / all, h = std::max(24.0, in.h * k); c.fill({l.x + l.w - 9, in.y + (in.h - h) * (most > 0 ? logScroll / most : 0), 4, h}, rgb(0xFFFFFF, 0.28), 2); }
  }
  void updates(Canvas& c, Rect r) {
    const Theme& t = theme();
    int n = int(fresh.size()) + !freshDesktop.empty();
    bool active = updating || waitingForUpdate, restart = (needsRestart || needsDesktop) && !active;
    double top = active ? 124 : 92;
    card(c, {r.x, r.y, r.w, top});
    bool good = lastCheck && !n && !restart && !active && !checking && !counting;
    c.fill({r.x + 18, r.y + 24, 44, 44}, good ? rgb(0x1E9E57) : t.accent, 22);
    c.icon(good ? "check" : "refresh", {r.x + 28, r.y + 34, 24, 24}, rgb(0xFFFFFF));
    string head = waitingForUpdate ? "Waiting for your password…" : updating ? updateText + "…" : checking ? "Checking…" : n ? std::to_string(n) + (n == 1 ? " update is ready" : " updates are ready") : counting ? "One moment…" : needsRestart ? "Restart to finish updating" : needsDesktop ? "The desktop was updated" : lastCheck ? "Everything is up to date" : "Look for updates";
    c.text(head, {r.x + 78, r.y + 18, r.w - 240, 28}, t.ink, {16, true});
    char b[80] = "This computer has not checked yet";
    if (lastCheck) strftime(b, sizeof b, "Last checked %-d %B, %H:%M", localtime(&lastCheck));
    if (active) {
      updateShown = updateShown > updateDone ? updateDone : approach(updateShown, updateDone, 0.06);
      if (std::abs(updateShown - updateDone) > 0.05) animate();
      c.text(waitingForUpdate ? "Installing starts right after it." : updateDetail, {r.x + 78, r.y + 46, r.w - 100, 24}, t.dim, {12.5});
      Rect p{r.x + 78, r.y + 86, r.w - 78 - 74, 8};
      c.fill(p, Color{t.ink.r, t.ink.g, t.ink.b, 0.12}, 4);
      if (updating) c.fill({p.x, p.y, std::max(8.0, p.w * updateShown / 100), 8}, t.accent, 4);
      if (updating) c.text(std::to_string(int(updateShown + 0.5)) + "%", {r.x + r.w - 70, r.y + 78, 54, 24}, t.ink, {13, true, false, false, 1});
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
    double y = r.y + top + 14;
    if (active || logSeen) {
      if (!active) readLog();
      if (showLog) button(c, {r.x + 138, y, 76, 30}, "Copy", [this] { string s; for (auto& l : logLines) s += l + "\n"; app.copy(s); });
      button(c, {r.x, y, 130, 30}, showLog ? "Hide Details" : "Show Details", [this] { showLog = !showLog; logStuck = true; logScroll = 1e9; redraw(); });
      y += 42;
      if (showLog) { updateLog(c, {r.x, y, r.w, r.y + r.h - y}); return; }
    }
    card(c, {r.x, y, r.w, 62});
    c.text("Install security updates automatically", {r.x + 16, y + 9, r.w - 90, 22}, t.ink);
    c.text("Once a day, in the background. Firefox and the desktop are included.", {r.x + 16, y + 31, r.w - 90, 20}, t.dim, {12});
    toggle(c, {r.x + r.w - 58, y, 42, 62}, autoOn, [this] { bool on = !autoOn; admin({"auto", on ? "on" : "off"}, on ? "Turn on automatic updates" : "Turn off automatic updates", [this](string, int) { readUpdates(); }); });
    y += 80;
    if (n) {
      y = heading(c, r.x, y, active ? "Being installed" : "Ready to install");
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
  // The passphrase that opens the disk at the start
  bool encrypted = false;
  static bool readCrypt() {
    for (auto& l : split(readFile("/etc/crypttab"), '\n')) if (!trim(l).empty() && trim(l)[0] != '#') return true;
    return false;
  }
  void changePhrase() {
    if (changing) return;
    if (oldPhrase.text.empty()) return say("Enter the present passphrase", true);
    if (newPhrase.text.size() < 8) return say("Use at least 8 characters", true);
    if (newPhrase.text != again.text) return say("The two new passphrases are different", true);
    changing = true;
    note = "";
    admin({"disk-key"}, "Change the passphrase of the disk", [this](string o, int st) {
      changing = false;
      if (st) { auto v = split(trim(o), '\n'); return say(v.back().find("askpass") != string::npos || v.back().find("password") != string::npos ? "" : v.back().empty() ? "The passphrase was not changed" : v.back(), true); }
      phrase = false;
      focusField(nullptr);
      say("The passphrase is changed");
    }, oldPhrase.text + "\n" + newPhrase.text + "\n");
  }
  vector<AppMenu> menus() override {
    AppMenu v{"View", {}};
    for (auto& g : groups) {
      if (g.first != g.last && !v.items.back().label.empty()) v.items.push_back({"", nullptr});
      for (int i = g.first; i <= g.last; i++) v.items.push_back({i == Appearance ? "Appearance" : tabs[i].name, [this, i] { page = Page(i); opened(); }, true, i == page});
      if (g.first != g.last && &g != &groups[std::size(groups) - 1]) v.items.push_back({"", nullptr});
    }
    if (dialog.open || chooser.open || network.sheet()) return {};
    return {{"File", {{"Close Window", [] { app.quit(); }, true, false, "Ctrl W"}}}, v};
  }
  bool key(const Key& k) override {
    if (dialog.key(this, k)) return true;
    if (chooser.open) return chooser.key(this, k);
    if (page == Network && network.key(k)) return true;
    if (k.ctrl && k.sym == XK_w) app.quit(); else if (k.ctrl || k.alt) return false;
    if (page == Users && users.key(k)) return true;
    if (page == Security && phrase && k.sym == XK_Tab) focusField(focus == &oldPhrase ? &newPhrase : focus == &newPhrase ? &again : &oldPhrase);
    return true;
  }
  void mouse(const Mouse& m) override { if (page == Displays) display.mouse(m); }
  // A group of rows on a rounded card
  void card(Canvas& c, Rect r) { const Theme& t = theme(); c.fill(r, t.dark ? t.raised : t.surface, 14); c.stroke(r, t.hair, 14); }
  void rowLine(Canvas& c, Rect r) { c.fill({r.x + 16, r.y + r.h - 1, r.w - 32, 1}, theme().hair); }
  // ---- pages

  double heading(Canvas& c, double x, double y, const string& s) { c.text(s, {x + 4, y, 460, 24}, theme().ink, {13, true}); return y + 30; }

  // ---- wallpaper

  Chooser chooser;
  void ownWallpaper() {
    chooser.start(this, false, home() + "/Pictures", "", [this](string path) { if (!useAsWallpaper(path)) dialog.ask(this, "This picture cannot be used", "The file is damaged, or not a picture.", {{"OK", nullptr, Primary}}); else thumbs.erase(config::get("wallpaper")); redraw(); });
  }
  static void rounded(Canvas& c, Rect b, double q) {  // ends with cairo_restore
    cairo_save(c.cr);
    cairo_new_sub_path(c.cr);
    cairo_arc(c.cr, b.x + b.w - q, b.y + q, q, -M_PI / 2, 0); cairo_arc(c.cr, b.x + b.w - q, b.y + b.h - q, q, 0, M_PI / 2);
    cairo_arc(c.cr, b.x + q, b.y + b.h - q, q, M_PI / 2, M_PI); cairo_arc(c.cr, b.x + q, b.y + q, q, M_PI, 1.5 * M_PI);
    cairo_clip(c.cr);
  }
  void picture(Canvas& c, Rect b, const string& n, double q) {
    rounded(c, b, q);
    double k = std::max(b.w / 320, b.h / 200);
    cairo_translate(c.cr, b.x + (b.w - 320 * k) / 2, b.y + (b.h - 200 * k) / 2);
    cairo_scale(c.cr, k, k);
    cairo_set_source_surface(c.cr, thumb(n), 0, 0);
    cairo_paint(c.cr);
    cairo_restore(c.cr);
  }
  void wallpaper(Canvas& c, Rect r) {
    const Theme& t = theme();
    string now = config::get("wallpaper", "tide");
    vector<string> names = wallpaperNames();
    if (now[0] == '/') names.insert(names.begin(), now);
    double y = heading(c, r.x, r.y, "Pictures");
    button(c, {r.x + r.w - 150, r.y - 4, 150, 30}, "Choose Picture…", [this] { ownWallpaper(); });
    Rect list{r.x, y, r.w, r.y + r.h - y};
    c.clip(list);
    const int per = 3;
    const double gap = 16, W = r.w - 14, tw = (W - 8 - gap * (per - 1)) / per, th = tw * 0.60;
    double rows = std::ceil(double(names.size()) / per);
    for (size_t i = 0; i < names.size(); i++) {
      auto& n = names[i];
      Rect b{r.x + 4 + double(i % per) * (tw + gap), y + 4 + double(i / per) * (th + gap) - scroll, tw, th};
      if (b.y > list.y + list.h || b.y + th < list.y) continue;
      picture(c, b, n, 12);
      if (n == now) c.stroke(b.inset(-3), t.accent, 15, 2.5); else c.stroke(b, hovering(b) ? t.dim : t.hair, 12);
      zone(c, b, [n](const Mouse&) { config::set("wallpaper", n); });
    }
    c.unclip();
    scrollbar(c, list, scroll, rows * (th + gap) + 8);
  }

  // ---- power

  Power power = Power::read();
  bool hasLid = !Power::lidFile().empty();
  void powerPage(Canvas& c, Rect r) {
    const Theme& t = theme();
    const double R = 50;
    c.clip(r);
    double y = r.y - scroll, W = r.w - 12;
    if (power.battery()) {
      y = heading(c, r.x, y, "Battery");
      card(c, {r.x, y, W, power.health > 0 ? 96.0 : 76.0});
      c.text(power.state(), {r.x + 16, y + 10, W - 110, 24}, t.ink, {13.5, true});
      c.text(std::to_string(power.percent) + "%", {r.x + W - 96, y + 10, 80, 24}, t.ink, {13.5, true, false, false, 1});
      Rect bar{r.x + 16, y + 42, W - 32, 14};
      c.fill(bar, Color{t.ink.r, t.ink.g, t.ink.b, 0.10}, 7);
      c.fill({bar.x, bar.y, std::max(14.0, bar.w * power.percent / 100), 14}, power.percent <= 10 && !power.plugged ? rgb(0xE0483E) : rgb(0x2FB457), 7);
      if (power.health > 0) c.text("It holds " + std::to_string(power.health) + "% of what it held when it was new.", {r.x + 16, y + 64, W - 32, 22}, t.dim, {12});
      y += power.health > 0 ? 114 : 94;
    }
    using Choice = vector<std::pair<string, string>>;
    auto part = [&](bool plugged) {
      bool sleep = Power::canSleep();
      y = heading(c, r.x, y, !power.battery() ? "When nobody uses it" : plugged ? "Plugged in" : "On battery");
      card(c, {r.x, y, W, R * (1 + sleep)});
      auto line = [&](const char* label, const char* key, int now, Choice v) {
        c.text(label, {r.x + 16, y, 200, R}, t.ink);
        string is = std::to_string(now);
        bool there = false;
        for (auto& o : v) there |= o.first == is;
        if (!there) v[0] = {is, is + " min"};
        drawChoice(this, c, {r.x + W - 16 - 330, y + 9, 330, 32}, v, is, [key](string s) { config::set(key, s); });
      };
      line("Turn the screen off after", plugged ? "screenoff" : "screenoffbattery", Power::screenOff(plugged), {{"5", "5 min"}, {"10", "10 min"}, {"15", "15 min"}, {"30", "30 min"}, {"0", "Never"}});
      if (sleep) {
        rowLine(c, {r.x, y, W, R});
        y += R;
        line("Sleep after", plugged ? "sleepafter" : "sleepbattery", Power::sleepAfter(plugged), {{"15", "15 min"}, {"30", "30 min"}, {"60", "1 hour"}, {"120", "2 hours"}, {"0", "Never"}});
      }
      y += R + 16;
    };
    if (power.battery()) part(false);
    part(true);
    y = heading(c, r.x, y, hasLid ? "Lid and power button" : "Power button");
    card(c, {r.x, y, W, R * (1 + hasLid)});
    auto act = [&](const char* label, const char* key, const string& usual, Choice v) {
      if (!Power::canSleep()) v.erase(v.begin());
      c.text(label, {r.x + 16, y, 250, R}, t.ink);
      drawChoice(this, c, {r.x + W - 16 - 290, y + 9, 290, 32}, v, config::get(key, usual), [key](string s) { config::set(key, s); });
    };
    if (hasLid) { act("Closing the lid", "lid", "sleep", {{"sleep", "Sleep"}, {"lock", "Lock"}, {"none", "Nothing"}}); rowLine(c, {r.x, y, W, R}); y += R; }
    act("The power button", "powerkey", "off", {{"sleep", "Sleep"}, {"lock", "Lock"}, {"off", "Shut Down"}, {"none", "Nothing"}});
    if (Power::canSleep()) {
      y = heading(c, r.x, y + R + 16, "Alarms");
      card(c, {r.x, y, W, R});
      bool on = config::get("wakealarm", "on") == "on";
      c.text("Alarms and timers wake the computer from sleep", {r.x + 16, y, W - 90, R}, t.ink);
      toggle(c, {r.x + W - 58, y, 42, R}, on, [on] { config::set("wakealarm", on ? "off" : "on"); });
    }
    y += R + 4;
    c.text(Power::canSleep() ? "The screensaver is under Appearance." : "This computer, or virtual machine, cannot sleep. The screensaver is under Appearance.", {r.x + 4, y, W, 24}, t.dim, {12});
    y += 34;
    c.unclip();
    scrollbar(c, r, scroll, y + scroll - r.y);
  }

  void appearance(Canvas& c, Rect r) {
    const Theme& t = theme();
    double y = r.y;
    const double R = 46;
    Rect b{r.x, y, r.w, R * 6};
    card(c, b);
    auto label = [&](const char* s) { c.text(s, {b.x + 16, y, 200, R}, t.ink); };
    auto line = [&] { rowLine(c, {b.x, y, b.w, R}); y += R; };
    double rx = b.x + b.w - 16, x;
    label("Appearance");
    drawChoice(this, c, {rx - 170, y + 8, 170, 30}, {{"light", "Light"}, {"dark", "Dark"}}, t.dark ? "dark" : "light", [](string v) { config::set("mode", v); });
    line();
    label("Accent Color");
    static const std::pair<const char*, unsigned> accents[] = {{"blue", 0x1668E3}, {"teal", 0x0B8F87}, {"violet", 0x7B4DE0}, {"rose", 0xD93A74}, {"red", 0xD0252F}, {"amber", 0xC96A06}, {"graphite", 0x62626C}};
    string a = config::get("accent", "blue");
    x = rx - int(std::size(accents)) * 32 + 8;
    for (auto& [n, col] : accents) {
      Rect d{x, y + 11, 24, 24};
      c.gradient(d, 12, mix(rgb(col), rgb(0xFFFFFF), 0.18), rgb(col));
      if (a == n) c.fill(d.inset(8), rgb(0xFFFFFF), 4);
      string id = n;
      zone(c, d, [id](const Mouse&) { config::set("accent", id); });
      x += 32;
    }
    line();
    label("Glass effects");
    drawChoice(this, c, {rx - 270, y + 8, 270, 30}, {{"auto", "Automatic"}, {"full", "Full"}, {"light", "Light"}}, config::get("glass", "auto"), [](string v) { config::set("glass", v); });
    line();
    label("Transparency");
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
    c.text("Light glass shows the wallpaper only and spares an older graphics chip. Automatic uses it where movements would stutter.", {r.x + 4, y + R + 10, r.w - 8, 40}, t.dim, {12, false, false, true});
  }

  // ---- screensaver, each playing in small

  std::map<string, cairo_surface_t*> small;
  std::unique_ptr<Scene> scene;
  string sceneName;
  double sceneFrom = 0;
  static double seconds() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return double(t.tv_sec) + double(t.tv_nsec) / 1e9; }
  void lockRow(Canvas& c, Rect r) {
    const Theme& t = theme();
    c.text("Lock after", {r.x + 16, r.y, 200, 52}, users.hasPass ? t.ink : t.dim);
    drawChoice(this, c, {r.x + r.w - 16 - 330, r.y + 10, 330, 32}, {{"1", "1 min"}, {"5", "5 min"}, {"10", "10 min"}, {"30", "30 min"}, {"0", "Never"}}, config::get("lockafter", "10"), [](string v) { config::set("lockafter", v); });
  }
  void saver(Canvas& c, Rect r) {
    const Theme& t = theme();
    string now = config::get("saver", "hills");
    auto all = sceneNames();
    all.push_back({"random", "Surprise Me"});
    const int per = 4;
    const double gap = 12, tw = (r.w - gap * (per - 1)) / per, th = tw * 0.62;
    double y = r.y;
    string over;
    for (size_t i = 0; i < all.size(); i++) {
      auto& [id, name] = all[i];
      Rect b{r.x + double(i % per) * (tw + gap), y + double(i / per) * (th + 34), tw, th};
      if (hovering(b)) over = id;
      auto& s = small[id];
      auto draw = [&](Scene& sc, double at) {
        if (!s) s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 320, 200);
        cairo_t* cr = cairo_create(s);
        sc.paint(cr, 320, 200, at);
        cairo_destroy(cr);
      };
      if (id != "random") {
        if (!s) { auto first = makeScene(id); for (double q = 0; q < 6; q += 0.08) if (id == "murmuration" || q > 5.9) draw(*first, q); }
        if (over == id) { if (!scene || sceneName != id) { scene = makeScene(id); sceneName = id; sceneFrom = seconds() - 6; } draw(*scene, seconds() - sceneFrom); }
        rounded(c, b, 12);
        cairo_translate(c.cr, b.x, b.y); cairo_scale(c.cr, b.w / 320, b.h / 200);
        cairo_set_source_surface(c.cr, s, 0, 0);
        cairo_paint(c.cr);
        cairo_restore(c.cr);
      } else { c.gradient(b, 12, rgb(0x7B4DE0), rgb(0x1668E3)); c.icon("refresh", {b.x + b.w / 2 - 14, b.y + b.h / 2 - 14, 28, 28}, rgb(0xFFFFFF)); }
      if (id == now) c.stroke(b.inset(-3), t.accent, 15, 2.5); else c.stroke(b, hovering(b) ? t.dim : t.hair, 12);
      c.text(name, {b.x, b.y + th + 5, b.w, 22}, id == now ? t.ink : t.dim, {12, id == now, false, false, 0});
      zone(c, b, [id = id](const Mouse&) { config::set("saver", id); });
    }
    if (!over.empty() && over != "random") app.timer(35, [this] { redraw(); });
    y += 2 * (th + 34) + 14;
    card(c, {r.x, y, r.w, 156});
    c.text("Start after", {r.x + 16, y, 200, 52}, t.ink);
    drawChoice(this, c, {r.x + r.w - 16 - 330, y + 10, 330, 32}, {{"2", "2 min"}, {"5", "5 min"}, {"10", "10 min"}, {"30", "30 min"}, {"0", "Never"}}, config::get("saverafter", "5"), [](string v) { config::set("saverafter", v); });
    rowLine(c, {r.x, y, r.w, 52});
    y += 52;
    lockRow(c, {r.x, y, r.w, 52});
    rowLine(c, {r.x, y, r.w, 52});
    y += 52;
    c.text(users.hasPass ? "Move the mouse or press a key to end it." : "Without a password the screen cannot be locked.", {r.x + 16, y, r.w - 170, 52}, t.dim, {12.5});
    button(c, {r.x + r.w - 126, y + 10, 110, 32}, "Try It Now", [] { launch({"perch-session", "--saver"}); });
  }
  // ---- sound

  void readDevices() {
    readSound([this](Sound s) { if (!captured) sound = s; redraw(); });
    devices.read([this] { if (page == SoundPage && !devices.inputs.empty() && !devices.muted) meter.start(); else meter.stop(); });
  }
  double places(Canvas& c, Rect r, const vector<SoundDevices::Place>& v, bool in) {
    const Theme& t = theme();
    double y = r.y;
    for (size_t i = 0; i < v.size(); i++, y += 48) {
      auto& p = v[i];
      if (i) c.fill({r.x + 56, y, r.w - 72, 1}, t.hair);
      c.icon(p.icon, {r.x + 18, y + 13, 22, 22}, p.current ? t.accent : t.dim);
      bool two = !p.detail.empty() && p.detail != p.label;
      c.text(p.label, {r.x + 56, y + (two ? 6 : 0), r.w - 110, two ? 20.0 : 48.0}, t.ink, {13, p.current});
      if (two) c.text(p.detail, {r.x + 56, y + 25, r.w - 110, 17}, t.dim, {11.5});
      if (p.current) c.icon("check", {r.x + r.w - 38, y + 14, 20, 20}, t.accent);
      zone(c, {r.x, y, r.w, 48}, [this, p, in](const Mouse&) { if (!p.current) { if (in) meter.stop(); devices.use(p, in); readDevices(); } });
    }
    return y;
  }
  void soundPage(Canvas& c, Rect r) {
    const Theme& t = theme();
    c.clip(r);
    double y = r.y - scroll, W = r.w - 12;
    auto level = [&](double v, bool off, const char* on, const char* none, std::function<void(double, bool)> set) {
      iconButton(c, {r.x + 10, y + 10, 34, 34}, off ? none : on, [set, v, off] { set(v, !off); });
      slider(c, {r.x + 48, y + 10, W - 124, 34}, off ? 0 : v, [set](double k) { set(k, false); });
      c.text(off ? "Muted" : std::to_string(int(std::round(v * 100))) + "%", {r.x + W - 76, y + 10, 60, 34}, t.ink, {13, true, false, false, 1});
      y += 54;
    };
    y = heading(c, r.x, y, "Output");
    if (!sound.ok) { c.text("No sound device was found.", {r.x + 4, y, W, 30}, t.dim); y += 44; }
    else {
      double n = double(devices.outputs.size());
      card(c, {r.x, y, W, 54 + n * 48});
      level(sound.volume, sound.muted, "volume", "mute", [this](double v, bool off) { sound.volume = v; sound.muted = off; applySound(v, off); });
      if (n) c.fill({r.x + 16, y, W - 32, 1}, t.hair);
      y = places(c, {r.x, y, W, 0}, devices.outputs, false) + 18;
    }
    y = heading(c, r.x, y, "Input");
    if (devices.inputs.empty()) { c.text("No microphone was found.", {r.x + 4, y, W, 30}, t.dim); y += 44; }
    else {
      card(c, {r.x, y, W, 54 + 34 + double(devices.inputs.size()) * 48});
      level(devices.level, devices.muted, "microphone", "mute", [this](double v, bool off) { devices.setLevel(v, off); if (off) meter.stop(); });
      c.text("Heard now", {r.x + 16, y - 6, 100, 30}, t.dim, {12});
      double bw = (W - 140) / 24;
      for (int i = 0; i < 24; i++) c.fill({r.x + 116 + i * bw, y + 4, bw - 3, 9}, i < meter.now * 24 - 0.5 ? i > 20 ? rgb(0xE0483E) : rgb(0x2FB457) : Color{t.ink.r, t.ink.g, t.ink.b, 0.10}, 3);
      y += 34;
      c.fill({r.x + 16, y, W - 32, 1}, t.hair);
      y = places(c, {r.x, y, W, 0}, devices.inputs, true) + 18;
    }
    y = heading(c, r.x, y, "Sound effects");
    card(c, {r.x, y, W, 58});
    c.text("Play sounds", {r.x + 16, y + 8, W - 90, 22}, t.ink);
    c.text("For notifications, wrong shortcuts and the volume keys. Alarms always sound.", {r.x + 16, y + 29, W - 90, 20}, t.dim, {12});
    bool chimes = config::get("chimes", "on") != "off";
    toggle(c, {r.x + W - 58, y, 42, 58}, chimes, [chimes] { config::set("chimes", chimes ? "off" : "on"); if (!chimes) chime("notify"); });
    y += 64;
    c.unclip();
    scrollbar(c, r, scroll, y + scroll - r.y);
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
    double y = heading(c, r.x, r.y, "Screen lock");
    card(c, {r.x, y, r.w, 104});
    lockRow(c, {r.x, y, r.w, 52});
    rowLine(c, {r.x, y, r.w, 52});
    y += 52;
    c.text(users.hasPass ? "It also locks when the computer sleeps." : "Set a password under Users to use the screen lock.", {r.x + 16, y, r.w - 150, 52}, t.dim, {12.5});
    button(c, {r.x + r.w - 116, y + 10, 100, 32}, "Lock Now", [] { launch({"perch-session", "--lock"}); }, Plain, users.hasPass);
    y = heading(c, r.x, y + 76, "Protection");
    card(c, {r.x, y, r.w, 62});
    c.text("Firewall", {r.x + 16, y + 9, r.w - 90, 22}, t.ink);
    c.text("Keeps other computers on the network from connecting to this one.", {r.x + 16, y + 31, r.w - 90, 20}, t.dim, {12});
    toggle(c, {r.x + r.w - 58, y, 42, 62}, firewall, [this] { bool on = !firewall; admin({"firewall", on ? "on" : "off"}, on ? "Turn on the firewall" : "Turn off the firewall", [this](string, int) { firewall = readFile("/etc/ufw/ufw.conf").find("ENABLED=yes") != string::npos; }); });
    y += 72;
    double fh = 34;
    card(c, {r.x, y, r.w, phrase ? 246.0 : 62.0});
    c.text("Disk encryption", {r.x + 16, y + 9, r.w - 200, 22}, t.ink);
    c.text(encrypted ? "On. The passphrase is asked at every start" : "Off. It is chosen while installing and cannot be added later.", {r.x + 16, y + 31, r.w - 200, 20}, t.dim, {12});
    if (encrypted && !phrase) button(c, {r.x + r.w - 176, y + 15, 160, 32}, "Change Passphrase…", [this] { phrase = true; note = ""; for (auto f : {&oldPhrase, &newPhrase, &again}) f->set(""); focusField(&oldPhrase); });
    y += 62;
    if (phrase) {
      auto line = [&](const char* label, TextField& f) { c.text(label, {r.x + 16, y, 190, fh}, t.ink); field(c, {r.x + 210, y, r.w - 226, fh}, f); y += 44; };
      line("Present passphrase", oldPhrase);
      line("New passphrase", newPhrase);
      line("Repeat it", again);
      button(c, {r.x + r.w - 126, y, 110, fh}, changing ? "Changing…" : "Change", [this] { changePhrase(); }, Primary, !changing && !newPhrase.text.empty());
      button(c, {r.x + r.w - 214, y, 80, fh}, "Cancel", [this] { phrase = false; note = ""; focusField(nullptr); }, Plain, !changing);
      c.text(note, {r.x + 16, y, r.w - 240, fh}, noteBad ? t.warn : t.dim, {12.5});
    } else c.text(note, {r.x + 4, y + 4, r.w - 8, fh}, noteBad ? t.warn : t.dim, {12.5});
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
  static string graphics() {  // the window manager writes down what it draws with
    Atom t; int f; unsigned long n, left; unsigned char* d = nullptr;
    string s = "Without OpenGL";
    if (XGetWindowProperty(app.dpy, app.root, app.atom("_PERCH_GRAPHICS"), 0, 64, False, AnyPropertyType, &t, &f, &n, &left, &d) == Success && d) { if (n) s.assign((char*)d, n); XFree(d); }
    if (s.rfind("Mesa ", 0) == 0) s = s.substr(5);
    return s.rfind("llvmpipe", 0) == 0 ? "None. The processor draws everything" : s;
  }
  void about(Canvas& c, Rect r) {
    const Theme& t = theme();
    c.icon("perch-logo", {r.x + r.w / 2 - 44, r.y, 88, 88}, {});
    string os = "Linux", debian = trim(readFile("/etc/debian_version")), cpu = "Unknown", mem;
    for (auto& l : split(readFile("/etc/os-release"), '\n')) if (l.rfind("PRETTY_NAME=", 0) == 0) { os = l.substr(12); os.erase(std::remove(os.begin(), os.end(), '"'), os.end()); }
    for (auto& l : split(readFile("/proc/cpuinfo"), '\n')) if (l.rfind("model name", 0) == 0) { cpu = trim(l.substr(l.find(':') + 1)); break; }
    const char* what = "Processor";
    if (cpu == "Unknown") if (string m = readFile("/proc/device-tree/model").c_str(); !m.empty()) { cpu = m; what = "Model"; }  // boards such as the Raspberry Pi. The file ends with a zero byte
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
    vector<std::pair<string, string>> rows{{"Based on", "Debian " + debian}, {"Kernel", u.release}, {"Architecture", !strcmp(u.machine, "x86_64") ? "AMD64" : !strcmp(u.machine, "aarch64") ? "ARM64" : u.machine}, {what, cpu}, {"Graphics", graphics()},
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
    const Group& here = groupOf(page);
    double sy = BarH + 2;
    for (auto& g : groups) {
      Rect b{10, sy, side - 21, 38};
      bool on = &g == &here;
      if (on) c.fill(b, Color{t.ink.r, t.ink.g, t.ink.b, t.dark ? 0.14 : 0.09}, 10); else if (hovering(b)) c.fill(b, Color{t.ink.r, t.ink.g, t.ink.b, 0.045}, 10);
      Rect k{b.x + 8, b.y + 6, 26, 26};
      c.gradient(k, 7.5, mix(rgb(g.tint), rgb(0xFFFFFF), 0.2), rgb(g.tint));
      c.icon(g.icon, k.inset(5), rgb(0xFFFFFF));
      c.text(g.name, {b.x + 44, b.y, b.w - 48, 38}, t.glassInk, {13, on});
      zone(c, b, [this, to = g.first](const Mouse&) { page = to; opened(); });
      sy += 41;
    }
    if (here.first != here.last) {  // the pages of this group
      vector<std::pair<string, string>> v;
      for (int i = here.first; i <= here.last; i++) v.push_back({tabs[i].id, tabs[i].name});
      double cw = 0;
      for (auto& [id, n] : v) cw = std::max(cw, c.textWidth(n, {12.5, true}) + 28);
      cw *= double(v.size());
      drawChoice(this, c, {w - 26 - cw, BarH / 2 - 15, cw, 30}, v, tabs[page].id, [this](string id) { for (int i = 0; i < Count; i++) if (id == tabs[i].id) page = Page(i); opened(); });
    }
    pageIn = approach(pageIn, 1, 0.20);
    if (pageIn < 1) animate();
    c.beginFade();
    c.text(here.name, {side + 26, 0, 300, BarH}, t.ink, {16, true});
    Rect r{side + 26, BarH + 10 + 10 * (1 - pageIn), w - side - 52, h - BarH - 28};
    switch (page) {
      case Wallpapers: wallpaper(c, r); break;
      case Saver: saver(c, r); break;
      case PowerPage: powerPage(c, r); break;
      case Appearance: appearance(c, r); break;
      case Displays: display.paint(c, r, scroll); break;
      case SoundPage: soundPage(c, r); break;
      case Network: network.paint(c, r); break;
      case Bluetooth: bluetooth(c, r); break;
      case Pointer: pointer(c, r); break;
      case Keyboard: keyboard(c, r); break;
      case Printers: printers(c, r); break;
      case Updates: updates(c, r); break;
      case Users: users.paint(c, r); break;
      case Security: security(c, r); break;
      case Clock: clock(c, r); break;
      default: about(c, r);
    }
    c.endFade(pageIn);
    network.over(c);
    chooser.paint(this, c);
    dialog.paint(this, c);
  }
};
}  // namespace

int main(int argc, char** argv) {
  if (!app.open("perch-settings")) return 1;
  Settings s(argc > 1 ? argv[1] : "");
  return app.run();
}
