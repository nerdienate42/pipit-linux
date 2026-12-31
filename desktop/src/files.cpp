// perch-files: file manager.
#include "dialog.h"
#include "netdrives.h"
#include "picture.h"
#include <cerrno>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <set>
#include <sys/inotify.h>
#include <sys/statvfs.h>
#include <unistd.h>

using namespace perch;

namespace {
App& app = App::get();

struct Entry { string name; bool dir = false, link = false, exec = false; double size = 0; time_t time = 0; };
struct Volume { string dev, label, mount, size; bool busy = false; };

string encodeUri(const string& s) {
  string o;
  char b[4];
  for (unsigned char c : s) { if (isalnum(c) || strchr("/-_.~", c)) o += char(c); else { snprintf(b, sizeof b, "%%%02X", c); o += b; } }
  return o;
}
string decodeUri(const string& s) {
  string o;
  for (size_t i = 0; i < s.size(); i++)
    if (s[i] == '%' && i + 2 < s.size()) { o += char(strtol(s.substr(i + 1, 2).c_str(), nullptr, 16)); i += 2; } else o += s[i];
  return o;
}

class Files : public View {
 public:
  string cwd;
  vector<string> back, fwd;
  vector<Entry> list;
  std::set<string> sel;
  int cursor = -1, anchorRow = -1;
  double scroll = 0, sideScroll = 0;
  bool hidden = false, follow = false;
  enum { ByName, BySize, ByTime } sortBy = ByName;
  bool descending = false;
  string error, status, typed;
  long long typedAt = 0;
  bool working = false;
  vector<Volume> vols;
  Dialog dialog;
  NetDrives net{this};
  TextField path;
  bool editingPath = false;
  int notify = -1, watchId = -1, refreshTimer = 0;
  Rect listRect;
  static constexpr double Row = 32, CellW = 118, CellH = 118;
  bool grid = config::get("filesview", "icons") == "icons";
  int cols = 1;
  TextField search;
  std::map<string, cairo_surface_t*> thumbs;  // small versions of pictures, by path and time

  explicit Files(const string& start) : View("Files", 920, 580) {
    search.placeholder = "Search";
    search.onChange = [this] { scroll = 0; load(); };
    notify = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    app.watch(notify, [this] {
      char b[8192];
      while (read(notify, b, sizeof b) > 0) {}
      if (!refreshTimer) refreshTimer = app.timer(250, [this] { refreshTimer = 0; load(); });
    });
    path.onEnter = [this] {
      string p = trim(path.text);
      if (p.rfind("\\\\", 0) == 0 || p.rfind("smb://", 0) == 0) { endPath(); return net.ask(p); }
      if (p.rfind("~", 0) == 0) p = home() + p.substr(1);
      endPath();
      struct stat st;
      if (!stat(p.c_str(), &st) && !S_ISDIR(st.st_mode)) openPath(p); else go(p);
    };
    go(start, false);
    volumes();
    net.go = [this](string p) { go(p); };
    net.changed = [this] { redraw(); };
    net.read(true);
    app.timer(4000, [this] { volumes(); net.read(); }, true);
    show();
  }
  string trashDir() const { return home() + "/.local/share/Trash"; }
  bool inTrash() const { return cwd == trashDir() + "/files"; }
  string join(const string& n) const { return cwd == "/" ? "/" + n : cwd + "/" + n; }
  void endPath() { editingPath = false; focusField(nullptr); }

  void go(const string& to, bool remember = true) {
    char r[PATH_MAX];
    string t = realpath(to.c_str(), r) ? r : to;
    struct stat st;
    if (stat(t.c_str(), &st) || !S_ISDIR(st.st_mode)) { dialog.ask(this, "Cannot open folder", to + " does not exist or is not a folder.", {{"OK", nullptr, Primary}}); return; }
    if (remember && t != cwd) { back.push_back(cwd); fwd.clear(); }
    cwd = t;
    search.set("");
    if (focus == &search) focusField(nullptr);
    sel.clear();
    cursor = -1;
    scroll = 0;
    if (watchId >= 0) inotify_rm_watch(notify, watchId);
    watchId = inotify_add_watch(notify, cwd.c_str(), IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_CLOSE_WRITE | IN_ATTRIB);
    load();
    setTitle(inTrash() ? "Trash" : cwd == "/" ? "File system" : cwd == home() ? "Home" : cwd.substr(cwd.rfind('/') + 1));
  }
  void load() {
    string keep = cursor >= 0 && cursor < int(list.size()) ? list[cursor].name : "";
    list.clear();
    error = "";
    DIR* d = opendir(cwd.c_str());
    if (!d) error = errno == EACCES ? "You do not have permission to see this folder" : "This folder cannot be read";
    else {
      while (dirent* e = readdir(d)) {
        string n = e->d_name;
        if (n == "." || n == ".." || (n[0] == '.' && !hidden)) continue;
        if (!search.text.empty() && lower(n).find(lower(search.text)) == string::npos) continue;
        struct stat st;
        Entry x;
        x.name = n;
        if (!lstat(join(n).c_str(), &st)) x.link = S_ISLNK(st.st_mode);
        if (!stat(join(n).c_str(), &st)) { x.dir = S_ISDIR(st.st_mode); x.size = double(st.st_size); x.time = st.st_mtime; x.exec = S_ISREG(st.st_mode) && st.st_mode & 0100; }
        list.push_back(x);
      }
      closedir(d);
    }
    resort();
    std::set<string> still;
    cursor = -1;
    for (size_t i = 0; i < list.size(); i++) { if (sel.count(list[i].name)) still.insert(list[i].name); if (list[i].name == keep) cursor = int(i); }
    sel = still;
    redraw();
  }
  void resort() {
    std::sort(list.begin(), list.end(), [&](const Entry& a, const Entry& b) {
      if (a.dir != b.dir) return a.dir;
      if (sortBy == BySize && a.size != b.size && !a.dir) return descending ? a.size > b.size : a.size < b.size;
      if (sortBy == ByTime && a.time != b.time) return descending ? a.time > b.time : a.time < b.time;
      int c = strcmp(lower(a.name).c_str(), lower(b.name).c_str());
      if (!c) c = strcmp(a.name.c_str(), b.name.c_str());
      return sortBy == ByName && descending ? c > 0 : c < 0;
    });
  }
  void volumes() {
    app.exec({"lsblk", "-Ppno", "NAME,LABEL,SIZE,FSTYPE,MOUNTPOINT,TYPE"}, [this](string o, int st) {
      if (st) return;
      vector<Volume> v;
      for (auto& l : split(o, '\n')) {
        std::map<string, string> f;
        for (size_t i = 0; i < l.size();) {
          size_t eq = l.find("=\"", i);
          if (eq == string::npos) break;
          size_t q = l.find('"', eq + 2);
          if (q == string::npos) break;
          string val = l.substr(eq + 2, q - eq - 2), out;
          for (size_t k = 0; k < val.size(); k++)  // lsblk writes odd characters as \xNN
            if (val[k] == '\\' && k + 3 < val.size() && val[k + 1] == 'x') { out += char(strtol(val.substr(k + 2, 2).c_str(), nullptr, 16)); k += 3; } else out += val[k];
          f[l.substr(i, eq - i)] = out;
          i = q + 2;
        }
        string fs = f["FSTYPE"], m = f["MOUNTPOINT"];
        if (fs.empty() || fs == "swap" || fs == "squashfs" || fs == "LVM2_member" || fs == "crypto_LUKS" || fs.find("raid") != string::npos || f["TYPE"] == "loop") continue;
        if (m == "/" || m == "[SWAP]" || m.rfind("/boot", 0) == 0 || m.rfind("/run/live", 0) == 0 || m.rfind("/usr/lib/live", 0) == 0) continue;
        if (f["LABEL"].rfind("PIPIT_", 0) == 0 || f["LABEL"] == "PIPITEFI") continue;  // the live medium itself
        bool busy = false;
        for (auto& x : vols) if (x.dev == f["NAME"]) busy = x.busy;
        v.push_back({f["NAME"], f["LABEL"].empty() ? f["SIZE"] + " volume" : f["LABEL"], m, f["SIZE"], busy});
      }
      vols = v;
      redraw();
    });
  }
  void mountVolume(const string& dev) {
    for (auto& v : vols) if (v.dev == dev) {
      if (!v.mount.empty()) { go(v.mount); return; }
      v.busy = true;
      app.exec({"udisksctl", "mount", "--no-user-interaction", "-b", dev}, [this, dev](string o, int st) {
        for (auto& x : vols) if (x.dev == dev) x.busy = false;
        volumes();
        size_t at = o.find(" at ");
        if (!st && at != string::npos) { string m = trim(o.substr(at + 4)); if (!m.empty() && m.back() == '.') m.pop_back(); go(m); }
        else dialog.ask(this, "Cannot open the volume", trim(o), {{"OK", nullptr, Primary}});
      });
    }
  }
  void unmountVolume(const Volume& v) {
    if (cwd.rfind(v.mount, 0) == 0) go(home());
    app.exec({"udisksctl", "unmount", "--no-user-interaction", "-b", v.dev}, [this](string o, int st) {
      if (st) dialog.ask(this, "The volume is still in use", trim(o), {{"OK", nullptr, Primary}});
      volumes();
    });
  }

  // ---- operations

  vector<string> selected() const { vector<string> v; for (auto& e : list) if (sel.count(e.name)) v.push_back(e.name); return v; }
  string freeName(const string& dir, const string& name) const {
    struct stat st;
    if (lstat((dir + "/" + name).c_str(), &st)) return dir + "/" + name;
    size_t d = name.rfind('.');
    string stem = d == string::npos || !d ? name : name.substr(0, d), ext = d == string::npos || !d ? "" : name.substr(d);
    for (int i = 2;; i++) { string p = dir + "/" + stem + " " + std::to_string(i) + ext; if (lstat(p.c_str(), &st)) return p; }
  }
  void fail(const string& what) { dialog.ask(this, what, strerror(errno), {{"OK", nullptr, Primary}}); }
  void openRow(int i) {
    if (i < 0 || i >= int(list.size())) return;
    if (list[i].dir) go(join(list[i].name)); else openPath(join(list[i].name));
  }
  void rename_() {
    auto s = selected();
    if (s.size() != 1) return;
    string old = s[0];
    dialog.prompt(this, "Rename", old, "Rename", [this, old](string n) {
      n = trim(n);
      if (n.empty() || n == old) return;
      struct stat st;
      if (n.find('/') != string::npos) { dialog.ask(this, "That name is not possible", "Names cannot contain a slash.", {{"OK", nullptr, Primary}}); return; }
      if (!lstat(join(n).c_str(), &st)) { dialog.ask(this, "That name is taken", "“" + n + "” already exists in this folder.", {{"OK", nullptr, Primary}}); return; }
      if (::rename(join(old).c_str(), join(n).c_str())) return fail("Cannot rename");
      sel = {n};
      load();
    });
  }
  void newItem(bool folder) {
    dialog.prompt(this, folder ? "New folder" : "New text file", folder ? "New folder" : "Untitled.txt", "Create", [this, folder](string n) {
      n = trim(n);
      if (n.empty() || n.find('/') != string::npos) return;
      bool bad;
      if (folder) bad = mkdir(join(n).c_str(), 0755);
      else { int f = ::open(join(n).c_str(), O_CREAT | O_EXCL | O_WRONLY, 0644); bad = f < 0; if (!bad) close(f); }
      if (bad) return fail("Cannot create “" + n + "”");
      sel = {n};
      load();
    });
  }
  void trashSel() {
    auto s = selected();
    if (s.empty()) return;
    if (inTrash()) {
      dialog.ask(this, "Delete for good?", s.size() == 1 ? "“" + s[0] + "” cannot be recovered afterwards." : std::to_string(s.size()) + " items cannot be recovered afterwards.",
                 {{"Cancel", nullptr}, {"Delete", [this, s] { remove(s); }, Danger}});
      return;
    }
    string t = trashDir();
    for (string p : {home() + "/.local", home() + "/.local/share", t, t + "/files", t + "/info"}) mkdir(p.c_str(), 0700);
    vector<string> stuck;
    for (auto& n : s) {
      string to = freeName(t + "/files", n), base = to.substr(to.rfind('/') + 1);
      char when[64];
      time_t now = time(nullptr);
      strftime(when, sizeof when, "%Y-%m-%dT%H:%M:%S", localtime(&now));
      writeFile(t + "/info/" + base + ".trashinfo", "[Trash Info]\nPath=" + encodeUri(join(n)) + "\nDeletionDate=" + when + "\n");
      if (::rename(join(n).c_str(), to.c_str())) { unlink((t + "/info/" + base + ".trashinfo").c_str()); stuck.push_back(n); }
    }
    sel.clear();
    load();
    if (!stuck.empty())
      dialog.ask(this, "Delete for good?", (stuck.size() == 1 ? "“" + stuck[0] + "”" : std::to_string(stuck.size()) + " items") + " cannot be moved to the trash from this place.",
                 {{"Cancel", nullptr}, {"Delete", [this, stuck] { remove(stuck); }, Danger}});
  }
  void remove(vector<string> names) {
    vector<string> a{"rm", "-rf", "--"};
    for (auto& n : names) { a.push_back(join(n)); if (inTrash()) a.push_back(trashDir() + "/info/" + n + ".trashinfo"); }
    runJob("Deleting…", a);
  }
  void restore() {
    for (auto& n : selected()) {
      string info = trashDir() + "/info/" + n + ".trashinfo", target;
      for (auto& l : split(readFile(info), '\n')) if (l.rfind("Path=", 0) == 0) target = decodeUri(l.substr(5));
      if (target.empty()) target = home() + "/" + n;
      size_t sl = target.rfind('/');
      string dir = target.substr(0, sl);
      struct stat st;
      if (stat(dir.c_str(), &st)) dir = home();
      if (::rename(join(n).c_str(), freeName(dir, target.substr(sl + 1)).c_str())) { fail("Cannot restore “" + n + "”"); break; }
      unlink(info.c_str());
    }
    load();
  }
  void emptyTrash() {
    dialog.ask(this, "Empty the trash?", "Everything in it will be deleted for good.", {{"Cancel", nullptr}, {"Empty", [this] {
      vector<string> n;
      bool h2 = hidden;
      hidden = true; load();
      for (auto& e : list) n.push_back(e.name);
      hidden = h2;
      if (!n.empty()) remove(n);
    }, Danger}});
  }
  void runJob(const string& label, vector<string> argv) {
    status = label;
    working = true;
    redraw();
    app.exec(argv, [this](string o, int st) {
      working = false;
      status = "";
      load();
      if (st) dialog.ask(this, "Something went wrong", trim(o).substr(0, 400), {{"OK", nullptr, Primary}});
    });
  }
  void copySel(bool cut) {
    string s = cut ? "x-perch-cut\n" : "";
    for (auto& n : selected()) s += "file://" + encodeUri(join(n)) + "\n";
    if (!sel.empty()) app.copy(s);
    status = std::to_string(sel.size()) + (sel.size() == 1 ? " item" : " items") + (cut ? " ready to move" : " copied");
    redraw();
  }
  void pasted(const string& s) override {
    if (focus) { View::pasted(s); return; }
    bool cut = false;
    vector<string> from;
    for (auto l : split(s, '\n')) {
      l = trim(l);
      if (l == "x-perch-cut" || l == "cut") cut = true;
      else if (l.rfind("file:///", 0) == 0) from.push_back(decodeUri(l.substr(7)));
    }
    if (from.empty()) return;
    // One job for all files; each target name is unique, so nothing is overwritten
    string script = "set -e; while [ $# -gt 1 ]; do ";
    script += cut ? "mv -n -- \"$1\" \"$2\"; " : "cp -a -- \"$1\" \"$2\"; ";
    script += "shift 2; done";
    vector<string> a{"sh", "-c", script, "sh"};
    for (auto& f : from) {
      size_t sl = f.rfind('/');
      string parent = sl ? f.substr(0, sl) : "/";
      if (cut && parent == cwd) continue;
      if (cwd == f || cwd.rfind(f + "/", 0) == 0) { dialog.ask(this, "Cannot paste here", "A folder cannot be placed inside itself.", {{"OK", nullptr, Primary}}); return; }
      a.push_back(f);
      a.push_back(freeName(cwd == "/" ? "" : cwd, f.substr(sl + 1)));
    }
    if (a.size() > 4) runJob(cut ? "Moving…" : "Copying…", a);
    if (cut) app.copy("");
  }
  void contextMenu(const Mouse& m, bool onItem) {
    vector<MenuItem> v;
    if (onItem) {
      bool one = sel.size() == 1;
      if (inTrash()) v = {{"Restore", [this] { restore(); }}, {"Delete for good", [this] { trashSel(); }}};
      else {
        v = {{"Open", [this] { openRow(cursor); }, one}};
        if (one && cursor >= 0 && !list[cursor].dir) v.push_back({"Open in text editor", [this] { launch({"perch-edit", join(list[cursor].name)}); }});
        if (one && cursor >= 0 && !list[cursor].dir && isPicture(list[cursor].name))
          v.push_back({"Use as wallpaper", [this] { if (!useAsWallpaper(join(list[cursor].name))) dialog.ask(this, "This picture cannot be used", "The file is damaged, or of a kind that is not supported.", {{"OK", nullptr, Primary}}); }});
        for (MenuItem i : vector<MenuItem>{{"", nullptr}, {"Cut", [this] { copySel(true); }}, {"Copy", [this] { copySel(false); }}, {"Rename", [this] { rename_(); }, one},
                                           {"", nullptr}, {"Move to trash", [this] { trashSel(); }}}) v.push_back(i);
      }
    } else if (inTrash()) v = {{"Empty trash", [this] { emptyTrash(); }, !list.empty()}};
    else v = {{"New folder", [this] { newItem(true); }}, {"New text file", [this] { newItem(false); }}, {"", nullptr}, {"Paste", [this] { app.requestPaste(this); }},
              {"Open terminal here", [this] { launch({"perch-term"}, cwd); }}, {"", nullptr}, {"Show hidden files", [this] { hidden = !hidden; load(); }, true, hidden}};
    app.menu(m.rootX, m.rootY, v);
  }

  // ---- input

  void moveCursor(int to, bool extend) {
    if (list.empty()) return;
    to = std::clamp(to, 0, int(list.size()) - 1);
    if (!extend || anchorRow < 0) { anchorRow = to; }
    sel.clear();
    for (int i = std::min(anchorRow, to); i <= std::max(anchorRow, to) && i < int(list.size()); i++) sel.insert(list[i].name);
    cursor = to;
    follow = true;
  }
  void setView(bool icons) { grid = icons; config::set("filesview", icons ? "icons" : "list"); follow = true; redraw(); }
  vector<AppMenu> menus() override {
    if (dialog.open || net.open) return {};
    bool any = !sel.empty(), one = sel.size() == 1, trash = inTrash();
    auto to = [this](const char* n, const string& p) { return MenuItem{n, [this, p] { go(p); }}; };
    return {
      {"File", {{"New Window", [this] { launch({"perch-files", cwd}); }, true, false, "Ctrl N"}, {"New Folder", [this] { newItem(true); }, !trash, false, "Shift Ctrl N"},
                {"New Text File", [this] { newItem(false); }, !trash}, {"", nullptr}, {"Open", [this] { openRow(cursor); }, one, false, "Enter"}, {"Rename", [this] { rename_(); }, one && !trash, false, "F2"},
                {trash ? "Delete for Good" : "Move to Trash", [this] { trashSel(); }, any, false, "Delete"}, {"Empty Trash", [this] { emptyTrash(); }, trash && !list.empty()},
                {"", nullptr}, {"Close Window", [] { app.quit(); }, true, false, "Ctrl W"}}},
      {"Edit", {{"Cut", [this] { copySel(true); }, any && !trash, false, "Ctrl X"}, {"Copy", [this] { copySel(false); }, any, false, "Ctrl C"}, {"Paste", [this] { app.requestPaste(this); }, !trash, false, "Ctrl V"},
                {"Select All", [this] { for (auto& e : list) sel.insert(e.name); }, true, false, "Ctrl A"}}},
      {"View", {{"As Icons", [this] { setView(true); }, true, grid}, {"As List", [this] { setView(false); }, true, !grid}, {"", nullptr},
                {"Sort by Name", [this] { sortBy = ByName; descending = false; resort(); }, true, sortBy == ByName}, {"Sort by Size", [this] { sortBy = BySize; descending = true; resort(); }, true, sortBy == BySize},
                {"Sort by Date", [this] { sortBy = ByTime; descending = true; resort(); }, true, sortBy == ByTime}, {"", nullptr}, {"Show Hidden Files", [this] { hidden = !hidden; load(); }, true, hidden, "Ctrl H"}}},
      {"Go", {{"Back", [this] { goBack(); }, !back.empty(), false, "Alt Left"}, {"Forward", [this] { goForward(); }, !fwd.empty(), false, "Alt Right"}, {"Enclosing Folder", [this] { go(cwd + "/.."); }, cwd != "/", false, "Alt Up"}, {"", nullptr},
              to("Home", home()), to("Documents", home() + "/Documents"), to("Downloads", home() + "/Downloads"), to("Computer", "/"), {"", nullptr},
              {"Go to Folder…", [this] { editingPath = true; path.set(cwd, true); focusField(&path); }, true, false, "Ctrl L"}, {"Connect to Server…", [this] { net.ask(); }, true, false, "Ctrl K"}}},
    };
  }
  bool key(const Key& k) override {
    if (dialog.key(this, k) || net.key(k)) return true;
    if (focus == &search) { if (k.sym == XK_Escape) { search.set(""); focusField(nullptr); load(); } return true; }
    if (editingPath) { if (k.sym == XK_Escape) endPath(); return true; }
    int across = grid ? cols : 1, page = grid ? cols * std::max(1, int(listRect.h / CellH)) : std::max(1, int(listRect.h / Row) - 1);
    KeySym s = k.sym >= XK_A && k.sym <= XK_Z ? k.sym + 32 : k.sym;
    if (k.ctrl) {
      if (s == XK_c) copySel(false);
      else if (s == XK_x) copySel(true);
      else if (s == XK_v) app.requestPaste(this);
      else if (s == XK_a) { for (auto& e : list) sel.insert(e.name); }
      else if (s == XK_h) { hidden = !hidden; load(); }
      else if (s == XK_l) { editingPath = true; path.set(cwd, true); focusField(&path); }
      else if (s == XK_n) { if (k.shift) newItem(true); else launch({"perch-files", cwd}); }
      else if (s == XK_f) focusField(&search);
      else if (s == XK_k) net.ask();
      else if (s == XK_1 || s == XK_2) setView(s == XK_1);
      else if (s == XK_w) app.quit();
      else return false;
      return true;
    }
    if (k.alt) {
      if (s == XK_Left) goBack(); else if (s == XK_Right) goForward(); else if (s == XK_Up) go(cwd + "/.."); else return false;
      return true;
    }
    switch (s) {
      case XK_Down: moveCursor(cursor < 0 ? 0 : cursor + across, k.shift); return true;
      case XK_Right: if (grid) moveCursor(cursor + 1, k.shift); return true;
      case XK_Left: if (grid) moveCursor(cursor < 0 ? 0 : cursor - 1, k.shift); return true;
      case XK_Up: moveCursor(cursor < 0 ? 0 : cursor - across, k.shift); return true;
      case XK_Page_Down: moveCursor(cursor + page, k.shift); return true;
      case XK_Page_Up: moveCursor(cursor - page, k.shift); return true;
      case XK_Home: moveCursor(0, k.shift); return true;
      case XK_End: moveCursor(int(list.size()) - 1, k.shift); return true;
      case XK_Return: case XK_KP_Enter: openRow(cursor); return true;
      case XK_BackSpace: go(cwd + "/.."); return true;
      case XK_Delete: trashSel(); return true;
      case XK_F2: rename_(); return true;
      case XK_F5: load(); return true;
      case XK_Escape: sel.clear(); return true;
    }
    if (!k.text.empty() && (unsigned char)k.text[0] >= 32) {  // jump to the typed name
      timespec ts;
      clock_gettime(CLOCK_MONOTONIC, &ts);
      long long now = ts.tv_sec * 1000LL + ts.tv_nsec / 1000000;
      if (now - typedAt > 900) typed.clear();
      typedAt = now;
      typed += lower(k.text);
      for (size_t i = 0; i < list.size(); i++) if (lower(list[i].name).rfind(typed, 0) == 0) { moveCursor(int(i), false); break; }
    }
    return true;
  }
  void goBack() { if (back.empty()) return; string t = back.back(); back.pop_back(); string c = cwd; go(t, false); fwd.push_back(c); }
  void goForward() { if (fwd.empty()) return; string t = fwd.back(); fwd.pop_back(); string c = cwd; go(t, false); back.push_back(c); }
  void mouse(const Mouse& m) override {
    if (m.type == Mouse::Press && m.button == 8) goBack();
    if (m.type == Mouse::Press && m.button == 9) goForward();
  }

  // ---- drawing

  string placeName() const {
    if (inTrash()) return "Trash";
    if (cwd == "/") return "Computer";
    if (cwd == home()) return "Home";
    return cwd.substr(cwd.rfind('/') + 1);
  }
  void sidebar(Canvas& c, Rect r) {
    const Theme& t = theme();
    c.glass(r, 0, Glass::Sidebar);
    c.fill({r.x + r.w - 1, r.y, 1, r.h}, t.hair);
    Rect in{r.x, BarH, r.w, r.h - BarH};
    c.clip(in);
    double y = in.y + 2 - sideScroll;
    auto head = [&](const char* s) { c.text(s, {r.x + 19, y, r.w - 30, 24}, t.glassDim, {11.5, true}); y += 25; };
    auto place = [&](const string& label, const string& icon, const string& to) {
      sidebarItem(c, {r.x + 10, y, r.w - 21, 30}, icon, label, cwd == to, [this, to] {
        if (to == trashDir() + "/files") { for (string p : {home() + "/.local", home() + "/.local/share", trashDir(), to}) mkdir(p.c_str(), 0700); }
        go(to);
      });
      y += 31;
    };
    head("Favourites");
    place("Home", "home", home());
    place("Desktop", "display", home() + "/Desktop");
    place("Documents", "text", home() + "/Documents");
    place("Downloads", "download", home() + "/Downloads");
    place("Pictures", "picture", home() + "/Pictures");
    place("Music", "music", home() + "/Music");
    place("Videos", "video", home() + "/Videos");
    place("Trash", "trash", trashDir() + "/files");
    y += 10;
    head("Locations");
    place("Computer", "disk", "/");
    for (auto& v : vols) {
      Rect b{r.x + 10, y, r.w - 21, 30};
      bool in = !v.mount.empty() && (cwd == v.mount || cwd.rfind(v.mount + "/", 0) == 0);
      string dev = v.dev;
      sidebarItem(c, b, "disk", v.busy ? "Opening…" : v.label, in, [this, dev] { mountVolume(dev); });
      if (!v.mount.empty()) { Volume copy = v; iconButton(c, {b.x + b.w - 28, b.y + 2, 26, 26}, "eject", [this, copy] { unmountVolume(copy); }); }
      y += 31;
    }
    y += 10;
    head("Network");
    for (size_t i = 0; i < net.list.size(); i++) {
      auto& d = net.list[i];
      Rect b{r.x + 10, y, r.w - 21, 30};
      bool on = !d.mount.empty();
      sidebarItem(c, b, "server", d.busy ? "Connecting…" : d.share, on && (cwd == d.mount || cwd.rfind(d.mount + "/", 0) == 0), [this, i] { net.openDrive(i); });
      if (on) iconButton(c, {b.x + b.w - 28, b.y + 2, 26, 26}, "eject", [this, d] {
        if (cwd.rfind(d.mount, 0) == 0) go(home());
        app.timer(100, [this, d] { net.disconnect(d, [this](string why) { dialog.ask(this, "The drive is still in use", why, {{"OK", nullptr, Primary}}); }); });
      });
      else if (d.kept && !d.busy) iconButton(c, {b.x + b.w - 28, b.y + 2, 26, 26}, "close", [this, d] {
        dialog.ask(this, "Forget “" + d.label() + "”?", "It is not connected again after a login. Nothing on the server changes.", {{"Cancel", nullptr}, {"Forget", [this, d] { net.forget(d); }, Primary}});
      });
      y += 31;
    }
    sidebarItem(c, {r.x + 10, y, r.w - 21, 30}, "plus", "Connect to Server…", false, [this] { net.ask(); });
    y += 31;
    double total = y + sideScroll - in.y + 8;
    c.unclip();
    scrollbar(c, in, sideScroll, total);
  }
  void crumbs(Canvas& c, Rect r) {
    const Theme& t = theme();
    vector<std::pair<string, string>> parts;
    string rest = cwd, at;
    if (inTrash()) parts.push_back({"Trash", cwd});
    else {
      if (cwd == home() || cwd.rfind(home() + "/", 0) == 0) { parts.push_back({"Home", home()}); at = home(); rest = cwd.substr(home().size()); }
      else if (cwd.rfind(NetDrives::base() + "/", 0) == 0) { size_t e = cwd.find('/', NetDrives::base().size() + 1); at = cwd.substr(0, e); rest = e == string::npos ? "" : cwd.substr(e); parts.push_back({at.substr(at.rfind('/') + 1), at}); }
      else parts.push_back({"Computer", "/"});
      for (auto& p : split(rest, '/')) if (!p.empty()) { at += "/" + p; parts.push_back({p, at}); }
    }
    double total = 0;
    vector<double> ws;
    for (auto& p : parts) { ws.push_back(std::min(160.0, c.textWidth(p.first, {12}) + 14)); total += ws.back() + 11; }
    size_t first = 0;
    while (total > r.w && first + 1 < parts.size()) total -= ws[first++] + 11;
    double x = r.x;
    for (size_t i = first; i < parts.size(); i++) {
      Rect b{x, r.y + 3, ws[i], r.h - 6};
      bool hot = hovering(b);
      if (hot) c.fill(b, Color{t.ink.r, t.ink.g, t.ink.b, 0.07}, 6);
      bool last = i + 1 == parts.size();
      c.text(parts[i].first, b.inset(7, 0), last || hot ? t.ink : t.dim, {12});
      string to = parts[i].second;
      zone(c, b, [this, to](const Mouse&) { go(to); });
      x += ws[i];
      if (!last) c.icon("forward", {x, r.y + r.h / 2 - 5, 10, 10}, t.dim);
      x += 11;
    }
  }
  // Decodes at most one picture per frame, so that large folders open at once
  cairo_surface_t* thumb(const Entry& e, bool& budget) {
    if (e.dir || e.size > 25e6 || !isPicture(e.name)) return nullptr;
    string k = join(e.name) + "\n" + std::to_string(e.time);
    auto i = thumbs.find(k);
    if (i != thumbs.end()) return i->second;
    if (!budget) { animate(); return nullptr; }
    budget = false;
    cairo_surface_t* out = loadPicture(join(e.name), 160);
    if (thumbs.size() > 400) { for (auto& [n, s] : thumbs) if (s) cairo_surface_destroy(s); thumbs.clear(); }
    animate();
    return thumbs[k] = out;
  }
  void picture(Canvas& c, const Entry& e, Rect r, bool& budget) {
    cairo_surface_t* s = thumb(e, budget);
    if (!s) { c.icon(fileIcon(e.name, e.dir, e.exec), r, theme().dim); return; }
    double iw = cairo_image_surface_get_width(s), ih = cairo_image_surface_get_height(s), k = std::min(r.w / iw, r.h / ih);
    Rect p{r.x + (r.w - iw * k) / 2, r.y + (r.h - ih * k) / 2, iw * k, ih * k};
    c.image(s, p);
    c.stroke(p, theme().hair, 2);
  }
  void clickItem(int i, const Mouse& m) {
    if (i >= int(list.size())) return;
    if (focus == &search) focusField(nullptr);
    string n = list[i].name;
    if (m.button == 3) { if (!sel.count(n)) { sel = {n}; anchorRow = i; } cursor = i; contextMenu(m, true); return; }
    if (m.button != 1) return;
    if (m.clicks == 2 && !m.ctrl && !m.shift) { openRow(i); return; }
    if (m.ctrl) { if (!sel.erase(n)) sel.insert(n); cursor = anchorRow = i; }
    else moveCursor(i, m.shift);
  }
  void paint(Canvas& c) override {
    const Theme& t = theme();
    double side = w > 560 ? 200 : 0;
    titlebar(c, {0, 0, w, BarH});
    c.fill({side, 0, w - side, h}, t.surface);
    if (side > 0) sidebar(c, {0, 0, side, h});
    else titlebar(c, {0, 0, w, BarH});
    if (side > 0) lights(c, BarH / 2);
    double x = side > 0 ? side + 12 : LightsW + 4, right = w - 12;
    iconButton(c, {x, 11, 30, 30}, "back", [this] { goBack(); }, !back.empty());
    iconButton(c, {x + 32, 11, 30, 30}, "forward", [this] { goForward(); }, !fwd.empty());
    double sw = std::clamp(w * 0.2, 110.0, 200.0);
    field(c, {right - sw, 11, sw, 30}, search, "search");
    Rect seg{right - sw - 86, 11, 74, 30};
    c.fill(seg, Color{t.ink.r, t.ink.g, t.ink.b, 0.07}, 15);
    Rect on{seg.x + (grid ? 2 : 37), seg.y + 2, 35, 26};
    c.fill(on, t.dark ? rgb(0xFFFFFF, 0.20) : rgb(0xFFFFFF), 13);
    for (int i = 0; i < 2; i++) {
      Rect b{seg.x + 2 + i * 35.0, seg.y, 35, 30};
      Color ink = (i == 0) == grid ? t.ink : t.dim;
      Rect ic{b.x + 11, b.y + 8.5, 13, 13};
      if (!i) for (int k = 0; k < 4; k++) c.stroke({ic.x + (k % 2) * 7.5, ic.y + (k / 2) * 7.5, 5.5, 5.5}, ink, 1.5, 1.4);
      else for (int k = 0; k < 3; k++) c.fill({ic.x, ic.y + 1 + k * 5.0, 13, 1.5}, ink, 0.7);
      zone(c, b, [this, i](const Mouse&) { setView(i == 0); });
    }
    if (editingPath) field(c, {x + 72, 11, seg.x - x - 84, 30}, path);
    else c.text(placeName(), {x + 74, 0, seg.x - x - 84, BarH}, t.ink, {15, true});

    listRect = {side, BarH, w - side, h - BarH - 28};
    double content = 0;
    bool budget = true;
    if (grid) {
      cols = std::max(1, int((listRect.w - 24) / CellW));
      double cw = (listRect.w - 24) / cols;
      content = double((list.size() + cols - 1) / cols) * CellH + 12;
      if (follow && cursor >= 0) { double y = cursor / cols * CellH; scroll = std::min(scroll, y); scroll = std::max(scroll, y + CellH + 12 - listRect.h); }
      follow = false;
      scroll = std::clamp(scroll, 0.0, std::max(0.0, content - listRect.h));
      c.clip(listRect);
      zone(c, listRect, [this](const Mouse& m) { if (focus) focusField(nullptr); sel.clear(); cursor = -1; if (m.button == 3) contextMenu(m, false); });
      for (int i = int(scroll / CellH) * cols; i < int(list.size()) && i / cols * CellH - scroll < listRect.h; i++) {
        const Entry& e = list[i];
        Rect r{side + 12 + (i % cols) * cw, listRect.y + 4 + (i / cols) * CellH - scroll, cw, CellH};
        bool on = sel.count(e.name);
        Rect pic{r.x + cw / 2 - 33, r.y + 9, 66, 66};
        if (on) c.fill(pic.inset(-5), Color{t.ink.r, t.ink.g, t.ink.b, 0.09}, 12);
        picture(c, e, pic, budget);
        double tw = std::min(cw - 10, c.textWidth(e.name, {12.5}) + 14);
        Rect tr{r.x + (cw - tw) / 2, r.y + 84, tw, 22};
        if (on) c.fill(tr, focused ? t.accent : mix(t.surface, t.ink, 0.13), 7);
        c.text(e.name, tr.inset(6, 0), on && focused ? t.onAccent : e.name[0] == '.' ? t.dim : t.ink, {12.5, false, false, false, 0});
        zone(c, {r.x + cw / 2 - 45, r.y + 4, 90, CellH - 8}, [this, i](const Mouse& m) { clickItem(i, m); });
      }
    } else {
      double sizeW = 84, timeW = w - side > 520 ? 140 : 0, x0 = side + 20, nameW = w - side - 52 - sizeW - timeW;
      auto head = [&](const char* label, double hx, double wd, decltype(sortBy) by, int align) {
        Rect r{hx, BarH, wd, 26};
        c.text(string(label) + (sortBy == by ? (descending ? "  ↓" : "  ↑") : ""), r, hovering(r) ? t.ink : t.dim, {11.5, sortBy == by, false, false, align});
        zone(c, r, [this, by](const Mouse&) { if (sortBy == by) descending = !descending; else { sortBy = by; descending = by != ByName; } resort(); });
      };
      head("Name", x0 + 32, nameW - 32, ByName, -1);
      head("Size", x0 + nameW, sizeW, BySize, 1);
      if (timeW > 0) head("Modified", x0 + nameW + sizeW + 20, timeW - 20, ByTime, -1);
      c.fill({side + 12, BarH + 26, w - side - 24, 1}, t.hair);
      listRect = {side, BarH + 28, w - side, h - BarH - 28 - 28};
      if (follow && cursor >= 0) { scroll = std::min(scroll, cursor * Row); scroll = std::max(scroll, (cursor + 1) * Row - listRect.h); }
      follow = false;
      content = double(list.size()) * Row + 6;
      scroll = std::clamp(scroll, 0.0, std::max(0.0, content - listRect.h));
      c.clip(listRect);
      zone(c, listRect, [this](const Mouse& m) { if (focus) focusField(nullptr); sel.clear(); cursor = -1; if (m.button == 3) contextMenu(m, false); });
      time_t now = time(nullptr);
      for (int i = int(scroll / Row); i < int(list.size()) && i * Row - scroll < listRect.h; i++) {
        const Entry& e = list[i];
        Rect r{side + 10, listRect.y + 2 + i * Row - scroll, w - side - 24, Row};
        bool on = sel.count(e.name);
        if (!on && i % 2) c.fill(r, Color{t.ink.r, t.ink.g, t.ink.b, 0.028}, 8);
        Color ink = row(c, r, on), sub = on && focused ? rgb(0xFFFFFF, 0.8) : t.dim;
        picture(c, e, {x0, r.y + 4, 24, 24}, budget);
        c.text(e.name, {x0 + 34, r.y, nameW - 44, Row}, !on && e.name[0] == '.' ? t.dim : ink);
        if (!e.dir) c.text(humanSize(e.size), {x0 + nameW, r.y, sizeW, Row}, sub, {12.5, false, false, false, 1});
        if (timeW > 0 && e.time) {
          char b[64];
          tm lt = *localtime(&e.time), nt = *localtime(&now);
          strftime(b, sizeof b, lt.tm_year == nt.tm_year && lt.tm_yday == nt.tm_yday ? "Today %H:%M" : lt.tm_year == nt.tm_year ? "%-d %b %H:%M" : "%-d %b %Y", &lt);
          c.text(b, {x0 + nameW + sizeW + 20, r.y, timeW - 20, Row}, sub, {12.5});
        }
        zone(c, r, [this, i](const Mouse& m) { clickItem(i, m); });
      }
    }
    if (list.empty()) c.text(!error.empty() ? error : !search.text.empty() ? "Nothing here matches “" + search.text + "”" : inTrash() ? "The trash is empty" : "This folder is empty",
                             {listRect.x, listRect.y + listRect.h * 0.4, listRect.w, 30}, t.dim, {14, false, false, false, 0});
    c.unclip();
    scrollbar(c, listRect, scroll, content);
    Rect foot{side, h - 28, w - side, 28};
    c.fill({foot.x, foot.y, foot.w, 1}, t.hair);
    string left = !status.empty() ? status : std::to_string(list.size()) + (list.size() == 1 ? " item" : " items");
    if (status.empty() && !sel.empty()) { double z = 0; for (auto& e : list) if (sel.count(e.name) && !e.dir) z += e.size; left = std::to_string(sel.size()) + " selected" + (z > 0 ? ", " + humanSize(z) : ""); }
    struct statvfs fs;
    if (status.empty() && sel.empty() && !statvfs(cwd.c_str(), &fs) && fs.f_blocks) left += ", " + humanSize(double(fs.f_bavail) * fs.f_frsize) + " free";
    double lw = c.textWidth(left, {12});
    c.text(left, {w - lw - 16, foot.y, lw + 4, 28}, t.dim, {12});
    crumbs(c, {side + 10, foot.y, foot.w - lw - 44, 28});
    net.paint(c);
    dialog.paint(this, c);
  }
};
}  // namespace

int main(int argc, char** argv) {
  if (!app.open("perch-files")) return 1;
  string p = argc > 1 ? argv[1] : home();
  bool away = p.rfind("smb://", 0) == 0;
  if (p.rfind("file://", 0) == 0) p = decodeUri(p.substr(7));
  Files f(home());
  if (away) f.net.ask(p); else if (argc > 1) f.go(p, false);
  return app.run();
}
