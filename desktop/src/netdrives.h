// Folders on file servers, for the file manager. /usr/lib/perch/netdrive connects them.
#pragma once
#include "dialog.h"
#include <pwd.h>
#include <unistd.h>

namespace perch {

struct NetDrive {
  string server, share, mount;  // mount: empty while it is not connected
  bool kept = false, busy = false;
  string label() const { return share + " on " + server; }
};

class NetDrives {
 public:
  explicit NetDrives(View* v) : view(v) {
    address.placeholder = "\\\\server\\share";
    user.placeholder = "User or DOMAIN\\user";
    pass.placeholder = "Password"; pass.secret = true;
    for (auto f : {&address, &user, &pass}) f->onEnter = [this] { connect(); };
  }
  vector<NetDrive> list;
  std::function<void(string)> go;
  std::function<void()> changed;
  bool open = false;

  static string base() { return "/run/netdrives/" + std::to_string(getuid()); }
  static string tickets() { const char* k = getenv("KRB5CCNAME"); return k ? k : ""; }
  static vector<string> tool(vector<string> a) { a.insert(a.begin(), {"sudo", "-n", "/usr/lib/perch/netdrive"}); return a; }
  // What is connected is in the table of mounts; what is remembered only the tool knows
  void read(bool all = false) {
    if (all && config::get("netdrives") == "on") return App::get().exec(tool({"saved"}), [this](string o, int st) {
      if (!st) { saved.clear(); for (auto& l : split(o, '\n')) { auto f = split(l, '\t'); if (f.size() > 1) saved.push_back({f[0], f[1], "", true, false}); } }
      read();
    });
    vector<NetDrive> v = saved;
    for (auto& l : split(readFile("/proc/self/mounts"), '\n')) {
      auto f = split(l, ' ');
      if (f.size() < 3 || f[2] != "cifs") continue;
      string at = octal(f[1]), from = octal(f[0]);
      if (at.rfind(base() + "/", 0) != 0 || from.size() < 4) continue;
      size_t s = from.find('/', 2);
      if (s == string::npos) continue;
      NetDrive d{from.substr(2, s - 2), from.substr(s + 1), at, false, false};
      bool here = false;
      for (auto& k : v) if (lower(k.server) == lower(d.server) && k.share == d.share) { k.mount = at; here = true; }
      if (!here) v.push_back(d);
    }
    for (auto& d : v) for (auto& k : list) if (k.server == d.server && k.share == d.share) d.busy = k.busy && d.mount.empty();
    bool same = v.size() == list.size();
    for (size_t i = 0; same && i < v.size(); i++) same = v[i].mount == list[i].mount && v[i].share == list[i].share && v[i].server == list[i].server && v[i].kept == list[i].kept;
    list = v;
    if (!same && changed) changed();
  }
  void openDrive(size_t i) {
    if (i >= list.size()) return;
    if (!list[i].mount.empty()) return go(list[i].mount);
    list[i].busy = true;
    App::get().exec(tool({"reconnect", "once"}), [this, d = list[i]](string, int) {
      for (auto& k : list) k.busy = false;
      read();
      for (auto& k : list) if (k.server == d.server && k.share == d.share && !k.mount.empty()) return go(k.mount);
      ask("\\\\" + d.server + "\\" + d.share, "It could not be connected with what is remembered.");
    }, "\n\n\n" + tickets() + "\n");
  }
  void disconnect(const NetDrive& d, std::function<void(string)> failed) {
    App::get().exec(tool({"unmount", d.server, d.share}), [this, failed](string o, int st) { if (st) failed(trim(o)); read(); });
  }
  void forget(const NetDrive& d) { App::get().exec(tool({"forget", d.server, d.share}), [this](string, int) { read(true); }); }
  void ask(const string& a = "", const string& why = "") {
    open = true; shown = 0; note = why; shares.clear(); busy = false;
    address.set(a, true); pass.set("");
    if (user.text.empty() && !domainUser()) { if (passwd* p = getpwuid(getuid())) user.set(p->pw_name); }
    own = domainUser();
    view->focusField(&address);
  }
  bool key(const Key& k) {
    if (!open) return false;
    if (k.sym == XK_Escape) { open = false; view->focusField(nullptr); }
    else if (k.sym == XK_Tab || k.sym == XK_ISO_Left_Tab) {
      vector<TextField*> v{&address};
      if (!own) { v.push_back(&user); v.push_back(&pass); }
      size_t i = size_t(std::find(v.begin(), v.end(), view->focus) - v.begin());
      view->focusField(v[i >= v.size() ? 0 : (i + (k.sym == XK_Tab ? 1 : v.size() - 1)) % v.size()]);
    }
    return true;
  }
  void paint(Canvas& c) {
    if (!open) return;
    const Theme& t = theme();
    shown = approach(shown, 1, 0.2);
    if (shown < 1) view->animate();
    c.beginFade();
    bool choose = domainUser();
    double noteH = note.empty() ? 0 : std::max(24.0, c.textHeight(note, 392, {12.5, false, false, true}) + 8), listH = shares.empty() ? 0 : std::min(4.0, double(shares.size())) * 32 + 34;
    double dh = 64 + 44 + (choose ? 46 : 0) + (own ? 0 : 88) + 42 + listH + noteH + 62;
    Rect d{(view->w - 440) / 2, std::max(8.0, (view->h - dh) / 2.4) + 16 * (1 - shown), 440, dh};
    drawSheet(view, c, d);
    c.text("Connect to Server", {d.x + 24, d.y + 18, 300, 26}, t.ink, {15, true});
    double y = d.y + 60, lx = d.x + 24, fx = d.x + 112, fw = d.w - 136;
    c.text("Address", {lx, y, 86, 34}, t.dim); view->field(c, {fx, y, fw, 34}, address); y += 44;
    if (choose) { c.text("Log in", {lx, y, 86, 32}, t.dim); drawChoice(view, c, {fx, y, fw, 32}, {{"own", "As I am now"}, {"other", "Another account"}}, own ? "own" : "other", [this](string v) { own = v == "own"; }); y += 46; }
    if (!own) {
      c.text("User", {lx, y, 86, 34}, t.dim); view->field(c, {fx, y, fw, 34}, user); y += 44;
      c.text("Password", {lx, y, 86, 34}, t.dim); view->field(c, {fx, y, fw, 34}, pass); y += 44;
    }
    c.text("Connect again after a login", {lx, y, 300, 32}, t.ink);
    view->toggle(c, {d.x + d.w - 66, y, 42, 32}, keep, [this] { keep = !keep; });
    y += 42;
    if (!shares.empty()) {
      c.text("Choose what to open", {lx, y, 300, 26}, t.dim, {12, true});
      Rect l{d.x + 18, y + 28, d.w - 36, listH - 34};
      c.clip(l);
      view->scrollbar(c, l, scroll, double(shares.size()) * 32);
      for (size_t i = 0; i < shares.size(); i++) {
        Rect r{l.x, l.y + double(i) * 32 - scroll, l.w - 10, 32};
        Color ink = view->row(c, r, false);
        c.icon("folder", {r.x + 8, r.y + 7, 18, 18}, t.accent);
        c.text(shares[i].first, {r.x + 34, r.y, r.w * 0.5, 32}, ink, {13, true});
        c.text(shares[i].second, {r.x + r.w * 0.5, r.y, r.w * 0.5 - 8, 32}, t.dim, {12, false, false, false, 1});
        view->zone(c, r, [this, n = shares[i].first](const Mouse&) { address.set("\\\\" + server + "\\" + n); connect(); });
      }
      c.unclip();
      y += listH;
    }
    if (!note.empty()) c.text(note, {lx, y, d.w - 48, noteH}, busy ? t.dim : t.warn, {12.5, false, false, true});
    double by = d.y + d.h - 52;
    view->button(c, {d.x + d.w - 236, by, 100, 34}, "Cancel", [this] { open = false; view->focusField(nullptr); });
    view->button(c, {d.x + d.w - 128, by, 104, 34}, "Connect", [this] { connect(); }, View::Primary, !busy && !trim(address.text).empty());
    c.endFade(shown);
  }

 private:
  View* view;
  TextField address, user, pass;
  vector<NetDrive> saved;
  vector<std::pair<string, string>> shares;
  string server, note;
  bool own = false, keep = true, busy = false;
  double shown = 0, scroll = 0;
  static string octal(const string& s) { string o; for (size_t i = 0; i < s.size(); i++) if (s[i] == '\\' && i + 3 < s.size()) { o += char(strtol(s.substr(i + 1, 3).c_str(), nullptr, 8)); i += 3; } else o += s[i]; return o; }
  // Somebody who logged in with an account of the domain has a ticket that opens its servers
  static bool domainUser() { return !tickets().empty(); }
  void connect() {
    if (busy) return;
    string a = trim(address.text);
    for (string p : {"smb://", "cifs://", "file://"}) if (lower(a).rfind(p, 0) == 0) a = a.substr(p.size());
    for (char& c : a) if (c == '\\') c = '/';
    vector<string> parts;
    for (auto& p : split(a, '/')) if (!p.empty()) parts.push_back(p);
    if (parts.empty()) return;
    server = parts[0];
    string deeper;
    for (size_t i = 2; i < parts.size(); i++) if (parts[i] != "..") deeper += "/" + parts[i];
    string u = own ? "" : trim(user.text), domain;
    if (size_t b = u.find('\\'); b != string::npos) { domain = u.substr(0, b); u = u.substr(b + 1); }
    else if (size_t at = u.find('@'); at != string::npos) { domain = u.substr(at + 1); u = u.substr(0, at); }
    string in = u + "\n" + domain + "\n" + (own || u.empty() ? "" : pass.text) + "\n" + (own ? tickets() : "") + "\n";
    busy = true;
    if (parts.size() < 2) {
      note = access("/usr/bin/smbclient", X_OK) ? "Fetching what is needed for this, about 10 MB…" : "Asking " + server + "…";
      App::get().exec(tool({"shares", server}), [this](string o, int st) {
        busy = false; shares.clear(); scroll = 0;
        note = st ? why(o) : "";
        if (!st) for (auto& l : split(o, '\n')) { auto f = split(l + "|", '|'); if (!f[0].empty()) shares.push_back({f[0], f[1]}); }
        if (!st && shares.empty()) note = "There is nothing on " + server + " for this account.";
        view->redraw();
      }, in);
    } else {
      note = "Connecting…";
      auto v = tool({"mount", server, parts[1]});
      if (keep) v.push_back("keep");
      App::get().exec(v, [this, deeper, keep = keep](string o, int st) {
        busy = false;
        note = st ? why(o) : "";
        if (!st) {
          open = false; pass.set(""); view->focusField(nullptr);
          if (keep) config::set("netdrives", "on");
          read(true);
          go(trim(o) + deeper);
        }
        view->redraw();
      }, in);
    }
    view->redraw();
  }
  static string why(const string& o) { return o.find("sudo:") != string::npos ? "Network drives are not set up on this computer." : trim(o).empty() ? "That did not work." : trim(o); }
};

}  // namespace perch
