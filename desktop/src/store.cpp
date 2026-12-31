// perch-store: programs from the Debian repository. The catalogue with its icons is what Debian publishes for this
// purpose (AppStream); it is fetched when the store is first opened. apt installs and checks the packages.
#include "dialog.h"
#include "packages.h"
#include "picture.h"
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sys/stat.h>
#include <unistd.h>

using namespace perch;
namespace fs = std::filesystem;

namespace {
App& app = App::get();
string cache() { const char* c = getenv("XDG_CACHE_HOME"); return (c && *c ? string(c) : home() + "/.cache") + "/perch/store"; }
constexpr const char* Media = "https://appstream.debian.org/media/trixie/";
#if defined(__aarch64__)
constexpr const char* Arch = "arm64";
#else
constexpr const char* Arch = "amd64";
#endif

// ---------------------------------------------------------------- the catalogue: YAML in, one line for each program out

string plain(const string& s) {  // HTML to paragraphs and points
  string o;
  bool gap = false;
  auto brk = [&](const string& t) { while (!o.empty() && o.back() == ' ') o.pop_back(); if (!o.empty()) o += t; gap = false; };
  for (size_t i = 0; i < s.size(); i++) {
    if (s[i] == '<') {
      size_t e = s.find('>', i);
      if (e == string::npos) break;
      string tag = s.substr(i + 1, e - i - 1);
      if (tag == "p" || tag == "ul" || tag == "ol") brk("\n\n"); else if (tag == "li") { brk(!o.empty() && o.back() == '\n' ? "" : "\n"); o += "•  "; }
      i = e;
    } else if (isspace((unsigned char)s[i])) gap = !o.empty() && o.back() != '\n' && o.back() != ' ';
    else {
      if (gap) o += ' ';
      gap = false;
      bool hit = false;
      for (auto& [k, v] : {std::pair{"&amp;", "&"}, {"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&apos;", "'"}}) if (s.compare(i, strlen(k), k) == 0) { o += v; i += strlen(k) - 1; hit = true; break; }
      if (!hit) o += s[i];
    }
  }
  string r;
  for (char c : trim(o)) if (!(c == '\n' && r.size() > 1 && r[r.size() - 1] == '\n' && r[r.size() - 2] == '\n')) r += c;
  return r;
}
int digest() {  // from standard input to standard output
  struct { string type, package, name, summary, about, cats, icon, page, licence, dev, shots, ids, words; } a;
  string line, key, sub;        // the key at the margin, and the one below it
  string* into = nullptr;       // a text that goes on over several lines
  size_t deep = 0;              // how far its lines are at least indented
  char quote = 0;
  int shots = 0;
  string shot; int shotW = 0;
  auto flat = [](string s) { for (char& c : s) if (c == '\t') c = ' '; else if (c == '\n') c = '\x01'; return trim(s); };
  auto closeShot = [&] { if (!shot.empty() && shots < 4) { a.shots += (a.shots.empty() ? "" : " ") + shot; shots++; } shot.clear(); shotW = 0; };
  auto unquote = [](string s) {
    if (s.size() > 1 && s[0] == '\'' && s.back() == '\'') { s = s.substr(1, s.size() - 2); for (size_t p; (p = s.find("''")) != string::npos;) s.erase(p, 1); return s; }
    if (s.size() < 2 || s[0] != '"' || s.back() != '"') return s;
    string o;
    for (size_t i = 1; i + 1 < s.size(); i++) {
      if (s[i] != '\\') { o += s[i]; continue; }
      char c = s[++i];
      if (c == 'n') o += '\n'; else if (c == 't') o += ' ';
      else if (c == 'x' && i + 2 < s.size()) { appendUtf8(o, unsigned(strtoul(s.substr(i + 1, 2).c_str(), nullptr, 16))); i += 2; }
      else if (c == 'u' && i + 4 < s.size()) { appendUtf8(o, unsigned(strtoul(s.substr(i + 1, 4).c_str(), nullptr, 16))); i += 4; }
      else o += c;
    }
    return o;
  };
  auto finish = [&] {
    closeShot();
    if (a.type == "desktop-application" && !a.package.empty() && !a.name.empty())
      std::cout << a.package << '\t' << flat(unquote(a.name)) << '\t' << flat(unquote(a.summary)) << '\t' << a.cats << '\t' << a.icon << '\t' << a.page << '\t' << flat(a.licence) << '\t' << flat(unquote(a.dev)) << '\t' << a.shots << '\t'
                << a.ids << '\t' << flat(a.words) << '\t' << flat(plain(unquote(a.about))) << "\t.\n";
    a = {}; into = nullptr; key = sub = ""; shots = 0;
  };
  while (std::getline(std::cin, line)) {
    if (line == "---") { finish(); continue; }
    size_t in = line.find_first_not_of(' ');
    if (into && (in == string::npos || in >= deep)) {
      *into += in == string::npos ? (quote ? "\\n" : "\n") : (into->empty() || into->back() == '\n' ? "" : " ") + line.substr(in);
      if (into->size() > 1 && quote && into->back() == '\\') into->pop_back();
      continue;
    }
    into = nullptr;
    if (in == string::npos) continue;
    string t = line.substr(in);
    size_t c = t.find(": ");
    string k = c != string::npos ? t.substr(0, c) : !t.empty() && t.back() == ':' ? t.substr(0, t.size() - 1) : "", v = c != string::npos ? trim(t.substr(c + 2)) : "";
    if (in == 0 && t[0] != '-') {
      if (key == "Screenshots") closeShot();
      key = k; sub = "";
      if (k == "Type") a.type = v; else if (k == "Package") a.package = v; else if (k == "ProjectLicense") a.licence = v;
      continue;
    }
    auto take = [&](string& to) {  // the text itself, which may go on
      bool block = v == ">-" || v == "|-" || v == ">" || v == "|";
      to = block ? "" : v;
      into = &to; deep = in + (block ? 1 : 2); quote = !block && !v.empty() && v[0] == '"' ? '"' : 0;
      if (block) quote = 0;
    };
    if (in == 2 && k == "C" && (key == "Name" || key == "Summary" || key == "Description")) { if (key == "Name") take(a.name); else if (key == "Summary") take(a.summary); else if (key == "Description") take(a.about); }
    else if (key == "Developer" && in == 4 && k == "C") take(a.dev);
    else if (key == "Categories" && t.rfind("- ", 0) == 0) a.cats += (a.cats.empty() ? "" : ",") + t.substr(2);
    else if (key == "Keywords") { if (in == 2 && t.back() == ':') sub = k; else if (sub == "C" && t.rfind("- ", 0) == 0 && a.words.size() < 300) a.words += t.substr(2) + " "; }
    else if (key == "Url" && k == "homepage") a.page = v;
    else if (key == "Icon" && k == "- name" && a.icon.empty()) a.icon = v;
    else if (key == "Launchable" && t.rfind("- ", 0) == 0) a.ids += (a.ids.empty() ? "" : " ") + t.substr(2);
    else if (key == "Screenshots") {
      static string url;
      if (in == 0) closeShot();
      if (k == "- url" || k == "url") url = v;
      else if (k == "width" && url.find("_orig") == string::npos) { int w = atoi(v.c_str()); if (w <= 1300 && w > shotW) { shotW = w; shot = url; } }
    }
  }
  finish();
  return 0;
}

struct Item {
  string package, name, summary, icon, page, licence, dev, words, about;
  vector<string> cats, shots, ids;
  int rank = 1000;
  bool has(const char* c) const { return std::find(cats.begin(), cats.end(), c) != cats.end(); }
};
struct Group { const char *title; vector<const char*> packages; };
const vector<Group>& picks() {
  static const vector<Group> v{
    {"Office and mail", {"libreoffice-writer", "libreoffice-calc", "libreoffice-impress", "thunderbird", "homebank", "xournalpp", "scribus", "calibre", "gnucash"}},
    {"Pictures and design", {"gimp", "inkscape", "krita", "darktable", "blender", "shotwell", "digikam", "rawtherapee", "freecad"}},
    {"Music and film", {"vlc", "audacity", "kdenlive", "obs-studio", "handbrake", "musescore3", "rhythmbox", "ardour", "strawberry"}},
    {"Games", {"supertuxkart", "0ad", "wesnoth-1.18-core", "gnome-chess", "luanti", "supertux", "openttd", "frozen-bubble", "aisleriot", "hedgewars", "warzone2100", "freeciv-client-gtk3"}},
    {"Learn and explore", {"stellarium", "gcompris-qt", "marble", "kalzium", "geogebra", "anki", "tuxpaint", "ktouch"}},
    {"Useful tools", {"keepassxc", "remmina", "filezilla", "qbittorrent", "virt-manager", "geany", "gparted", "deja-dup", "telegram-desktop", "transmission-gtk", "simple-scan"}}};
  return v;
}
struct Shelf { const char *id, *title, *icon; vector<const char*> cats; };
const vector<Shelf>& shelves() {
  static const vector<Shelf> v{{"home", "Discover", "star", {}}, {"net", "Internet", "globe", {"Network"}}, {"office", "Office", "file", {"Office"}}, {"art", "Pictures", "picture", {"Graphics"}}, {"media", "Music & Film", "music", {"AudioVideo", "Audio", "Video"}},
    {"games", "Games", "game", {"Game"}}, {"learn", "Learning", "book", {"Education", "Science"}}, {"code", "Development", "code", {"Development"}}, {"tools", "Tools", "sliders", {"Utility", "System", "Settings"}}, {"mine", "Installed", "check", {}}};
  return v;
}

class Store : public View {
 public:
  vector<Item> items;
  std::map<string, size_t> byPackage;
  std::set<string> installed;
  vector<DesktopApp> apps;
  string shelf = "home", note, trouble;
  const Item* open = nullptr;
  bool loading = false;
  double scroll = 0, detailScroll = 0;
  TextField search;
  Dialog dialog;

  Store() : View("App Store", 1040, 720) {
    search.placeholder = "Search";
    search.onChange = [this] { scroll = 0; open = nullptr; };
    std::error_code e;
    fs::create_directories(cache() + "/icons", e);
    fs::create_directories(cache() + "/shots", e);
    look();
    load();
    if (items.empty() || age() > 14 * 86400) fetch();
    app.timer(2500, [this] { static struct timespec last{}; struct stat s; if (!stat("/var/lib/dpkg/status", &s) && (s.st_mtim.tv_sec != last.tv_sec || s.st_mtim.tv_nsec != last.tv_nsec) && jobs.empty()) { last = s.st_mtim; look(); redraw(); } }, true);
    show();
  }
  void look() { installed = installedPackages(); apps = installedApps(); }
  static double age() { struct stat s; return stat((cache() + "/apps").c_str(), &s) ? 1e12 : double(time(nullptr) - s.st_mtime); }
  void load() {
    string keep = open ? open->package : "";
    open = nullptr;
    items.clear(); byPackage.clear();
    std::map<string, int> rank;
    int n = 0;
    for (auto& g : picks()) for (auto p : g.packages) rank[p] = n++;
    for (auto& l : split(readFile(cache() + "/apps"), '\n')) {
      auto f = split(l, '\t');
      if (f.size() < 13) continue;
      Item i;
      i.package = f[0]; i.name = f[1]; i.summary = f[2]; i.cats = split(f[3], ','); i.icon = f[4]; i.page = f[5]; i.licence = f[6]; i.dev = f[7];
      for (auto& s : split(f[8], ' ')) if (!s.empty()) i.shots.push_back(s);
      for (auto& s : split(f[9], ' ')) if (!s.empty()) i.ids.push_back(s);
      i.words = lower(f[10]); i.about = f[11];
      for (char& c : i.about) if (c == '\x01') c = '\n';
      if (i.package == "gimp") i.name = "GIMP";
      if (rank.count(i.package)) i.rank = rank[i.package];
      items.push_back(i);
    }
    std::sort(items.begin(), items.end(), [](auto& a, auto& b) { return a.rank != b.rank ? a.rank < b.rank : lower(a.name) < lower(b.name); });
    for (size_t i = 0; i < items.size(); i++) byPackage.emplace(items[i].package, i);
    if (byPackage.count(keep)) open = &items[byPackage[keep]];
    redraw();
  }
  void fetch() {
    loading = true; trouble = "";
    string script = R"(set -o pipefail
cd "$1" || exit 1
base=https://deb.debian.org/debian/dists/trixie/main/dep11
get() { curl -sfL --connect-timeout 20 --retry 2 -z "$2" -o "$2.new" "$base/$1" || { rm -f "$2.new"; return 1; }; [ ! -s "$2.new" ] || mv "$2.new" "$2"; rm -f "$2.new"; }
get Components-$2.yml.gz list.gz || exit 1
gzip -dc list.gz | "$3" --digest > apps.new && [ -s apps.new ] || exit 1
[ -e icons/64 ] || mkdir -p icons/64 icons/128
echo list
mv apps.new apps
get icons-64x64.tar.gz icons64.gz && tar xzf icons64.gz --no-same-owner -C icons/64 && : > icons64.gz.done
echo icons
[ "$4" = 0 ] || { get icons-128x128.tar.gz icons128.gz && tar xzf icons128.gz --no-same-owner -C icons/128; }
exit 0)";
    char self[512];
    ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
    self[n > 0 ? n : 0] = 0;
    std::error_code e;
    fs::remove(cache() + "/apps.new", e);
    int watch = app.timer(700, [this] { static long long seen = 0; struct stat s; if (!stat((cache() + "/apps").c_str(), &s) && s.st_mtim.tv_sec * 1000000000LL + s.st_mtim.tv_nsec != seen) { seen = s.st_mtim.tv_sec * 1000000000LL + s.st_mtim.tv_nsec; load(); } }, true);
    app.exec({"bash", "-c", script, "store", cache(), Arch, self, app.scale > 1.2 ? "1" : "0"}, [this, watch](string, int st) {
      app.cancel(watch);
      loading = false;
      for (auto& [k, s] : icons) if (s) cairo_surface_destroy(s);
      icons.clear();
      load();
      if (st && items.empty()) trouble = "The catalogue could not be fetched. Is the computer connected to the internet?";
      redraw();
    });
  }

  // ---- installing
  struct Job { bool remove = false; };
  std::map<string, Job> jobs;
  string running, step;
  double part = 0, partShown = 0;
  int follower = 0;
  void follow() {
    if (follower) return;
    follower = app.timer(250, [this] {
      if (jobs.empty()) { app.cancel(follower); follower = 0; return; }
      auto what = split(trim(readFile("/run/perch-app/what")), ' ');
      running = what.size() > 1 ? what[1] : "";
      string s = trim(readFile("/run/perch-app/status"));
      part = std::max(0, atoi(s.c_str())) / 100.0;
      size_t sp = s.find(' '), tab = s.find('\t');
      step = sp == string::npos ? "" : s.substr(sp + 1, tab == string::npos ? tab : tab - sp - 1);
      redraw();
    }, true);
  }
  void run(const Item& i, bool remove) {
    if (jobs.count(i.package)) return;
    jobs[i.package] = {remove};
    follow();
    app.exec(appTask((remove ? "Uninstall " : "Install ") + i.name, remove ? "app-remove" : "app-install", i.package), [this, p = i.package, n = i.name, icon = iconPath(i), remove](string o, int st) {
      jobs.erase(p);
      look();
      if (st) { string why = taskTrouble(o); if (!why.empty()) dialog.ask(this, n + (remove ? " could not be uninstalled" : " could not be installed"), why, {{"OK", nullptr, Primary}}); }
      else if (!focused && !remove) notify(n + " is installed", "It is among your apps now.", icon);
      redraw();
    });
    redraw();
  }
  void uninstall(const Item& i) {
    whatGoes(i.package, [this, i](vector<string> others, string why) {
      if (!why.empty()) return dialog.ask(this, i.name + " stays", why, {{"OK", nullptr, Primary}});
      dialog.ask(this, "Uninstall " + i.name + "?", goingToo(others), {{"Cancel", nullptr}, {"Uninstall", [this, i] { run(i, true); }, Danger}});
    });
  }
  const DesktopApp* appOf(const Item& i) const { for (auto& id : i.ids) for (auto& a : apps) if (a.id == id) return &a; return nullptr; }
  void action(Canvas& c, Rect r, const Item& i) {
    const Theme& t = theme();
    if (auto j = jobs.find(i.package); j != jobs.end()) {
      bool now = running == i.package;
      c.fill(r, Color{t.ink.r, t.ink.g, t.ink.b, 0.08}, r.h / 2);
      if (now) {
        partShown = approach(std::min(partShown, part), part, 0.1);
        if (partShown != part) animate();
        c.fill({r.x, r.y, std::max(r.h, r.w * partShown), r.h}, Color{t.accent.r, t.accent.g, t.accent.b, 0.35}, r.h / 2);
      }
      c.text(now ? std::to_string(int(part * 100)) + "%" : "Waiting", r, t.ink, {12.5, true, false, false, 0});
      return;
    }
    if (!installed.count(i.package)) return button(c, r, "Install", [this, i] { partShown = 0; run(i, false); }, Primary);
    if (auto a = appOf(i)) return button(c, r, "Open", [a = *a] { a.start(); });
    c.text("Installed", r, t.dim, {12.5, true, false, false, 0});
  }

  // ---- pictures
  std::map<string, cairo_surface_t*> icons, pictures;
  std::set<string> asked, gone;  // gone: pictures that cannot be had
  static string iconPath(const Item& i) { string big = cache() + "/icons/128/" + i.icon; return !access(big.c_str(), R_OK) ? big : cache() + "/icons/64/" + i.icon; }
  void icon(Canvas& c, const Item& i, Rect r) {
    auto k = icons.find(i.icon);
    if (k == icons.end()) k = icons.emplace(i.icon, i.icon.empty() ? nullptr : loadPicture(iconPath(i), app.px(128))).first;
    if (k->second) c.image(k->second, r); else drawAppIcon(c, "", i.name, r.inset(r.w * 0.06));
  }
  cairo_surface_t* picture(const string& url) {
    auto k = pictures.find(url);
    if (k != pictures.end()) return k->second;
    string file = url;
    for (char& c : file) if (c == '/') c = '_';
    file = cache() + "/shots/" + file;
    if (!access(file.c_str(), R_OK)) return pictures[url] = loadPicture(file, app.px(900));
    // Debian sorts its pictures anew at times, and then the catalogue names a folder that is gone. The new one is next to it
    static const char* get = R"(c() { curl -sfL -m 40 --max-filesize 12000000 "$@"; }
[[ $2 =~ ^(.*)/[0-9a-f]{32}/(.*)$ ]] || exit 1
c -o "$1.part" "$3$2" && exec mv "$1.part" "$1"
h=$(c "$3${BASH_REMATCH[1]}/" | grep -oE '[0-9a-f]{32}' | head -1)
[ -n "$h" ] || exit 1
at="$3${BASH_REMATCH[1]}/$h/" want=${BASH_REMATCH[2]}
if ! c -o "$1.part" "$at$want"; then  # the same picture in another size
  n=${want##*/} there=$(c "$at${want%/*}/" | grep -oE 'image-[0-9]+_[0-9]+x[0-9]+@1\.png' | sort -uV)
  p=$(grep "^${n%%x*}x" <<< "$there" | head -1); [ -n "$p" ] || p=$(grep "^${n%%_*}_" <<< "$there" | tail -1)
  [ -n "$p" ] && c -o "$1.part" "$at${want%/*}/$p" || exit 1
fi
mv "$1.part" "$1")";
    if (asked.insert(url).second) app.exec({"bash", "-c", get, "get", file, url, Media}, [this, file, url](string, int st) { if (st) { remove(file.c_str()); gone.insert(url); } redraw(); });
    return nullptr;
  }
  static void sweep() {  // pictures of the last weeks are enough
    std::error_code e;
    for (auto& f : fs::directory_iterator(cache() + "/shots", e)) { struct stat s; if (!stat(f.path().c_str(), &s) && time(nullptr) - s.st_mtime > 30 * 86400) fs::remove(f.path(), e); }
  }

  // ---- pages
  void show_(const Item& i) { open = &i; detailScroll = 0; size = ""; app.exec({"env", "LC_ALL=C", "apt-get", "--print-uris", "-qq", "-y", "-o", "Debug::NoLocking=1", "-o", "APT::Install-Recommends=false", "install", i.package}, [this, p = i.package](string o, int st) {
      if (st || !open || open->package != p) return;
      double sum = 0;
      for (auto& l : split(o, '\n')) { auto f = split(l, ' '); if (f.size() > 2 && l[0] == '\'') sum += atof(f[2].c_str()); }
      if (sum > 0) size = humanSize(sum) + " to download";
      redraw();
    });
  }
  string size;
  void card(Canvas& c, Rect r, const Item& i) {
    const Theme& t = theme();
    c.fill(r, t.dark ? t.raised : t.surface, 14);
    if (hovering(r)) c.fill(r, Color{t.ink.r, t.ink.g, t.ink.b, 0.03}, 14);
    c.stroke(r, t.hair, 14);
    icon(c, i, {r.x + 14, r.y + 15, 54, 54});
    c.text(i.name, {r.x + 80, r.y + 11, r.w - 92, 20}, t.ink, {13.5, true});
    c.clip({r.x + 80, r.y + 31, r.w - 92, 31});
    c.text(i.summary, {r.x + 80, r.y + 31, r.w - 92, 34}, t.dim, {12, false, false, true});
    c.unclip();
    zone(c, r, [this, p = &i](const Mouse&) { show_(*p); });
    action(c, {r.x + r.w - 96, r.y + r.h - 38, 84, 27}, i);
  }
  double grid(Canvas& c, Rect v, double y, const vector<const Item*>& l) {  // returns where it ends
    int cols = std::max(1, int(v.w / 262));
    double cw = (v.w - 12 * (cols - 1)) / cols, ch = 112;
    for (size_t k = 0; k < l.size(); k++) {
      Rect r{v.x + double(int(k) % cols) * (cw + 12), y + double(int(k) / cols) * (ch + 12), cw, ch};
      if (r.y + ch > v.y && r.y < v.y + v.h) card(c, r, *l[k]);
    }
    return y + double((int(l.size()) + cols - 1) / cols) * (ch + 12);
  }
  void hero(Canvas& c, Rect r, const Item& i) {
    static const unsigned from[] = {0x5B7CFF, 0x14A98B, 0xE8663D, 0x9A5BE8}, to[] = {0x2B3FC4, 0x0A5E72, 0xB32A55, 0x4A2AA8};
    size_t k = size_t(time(nullptr) / 86400) % 4;
    c.gradient(r, 18, rgb(from[k]), rgb(to[k]));
    c.text("PICK OF THE DAY", {r.x + 26, r.y + 22, 300, 18}, rgb(0xFFFFFF, 0.75), {11, true});
    c.text(i.name, {r.x + 26, r.y + 42, r.w - 220, 36}, rgb(0xFFFFFF), {25, true});
    c.clip({r.x + 26, r.y + 82, r.w - 230, 44});
    c.text(i.summary, {r.x + 26, r.y + 82, r.w - 230, 44}, rgb(0xFFFFFF, 0.88), {14, false, false, true});
    c.unclip();
    icon(c, i, {r.x + r.w - 160, r.y + (r.h - 116) / 2, 116, 116});
    zone(c, r, [this, p = &i](const Mouse&) { show_(*p); });
  }
  void detail(Canvas& c, Rect v) {
    const Theme& t = theme();
    const Item& i = *open;
    c.clip(v);
    double y = v.y + 6 - detailScroll;
    icon(c, i, {v.x + 6, y + 4, 96, 96});
    c.text(i.name, {v.x + 122, y + 6, v.w - 290, 34}, t.ink, {23, true});
    c.text(i.summary, {v.x + 122, y + 40, v.w - 290, 22}, t.dim, {13.5});
    bool have = installed.count(i.package);
    string s = i.dev;
    if (!have && !size.empty()) s += (s.empty() ? "" : ", ") + size;
    c.text(s, {v.x + 122, y + 62, v.w - 290, 20}, t.dim, {12.5});
    action(c, {v.x + v.w - 136, y + 12, 124, 34}, i);
    if (have && !jobs.count(i.package)) button(c, {v.x + v.w - 136, y + 54, 124, 32}, "Uninstall", [this, i] { uninstall(i); });
    if (jobs.count(i.package) && running == i.package) c.text(step, {v.x + v.w - 156, y + 50, 144, 20}, t.dim, {12, false, false, false, 1});
    y += 122;
    vector<string> shots;
    for (auto& u : i.shots) if (!gone.count(u)) shots.push_back(u);
    if (!shots.empty()) {
      double sh = shots.size() > 1 ? std::clamp((v.w - 34) / 2 * 9 / 16, 200.0, 420.0) : 320, sx = v.x + 6;
      for (auto& u : shots) {
        cairo_surface_t* p = picture(u);
        double sw = p ? cairo_image_surface_get_width(p) * sh / cairo_image_surface_get_height(p) : sh * 16 / 9;
        if (sx > v.x + 6 && sx + sw > v.x + v.w - 8) break;
        double q = sh;
        if (sw > v.w - 20) { q = sh * (v.w - 20) / sw; sw = v.w - 20; }
        Rect r{sx, y + (sh - q) / 2, sw, q};
        c.fill(r, Color{t.ink.r, t.ink.g, t.ink.b, 0.05}, 10);
        if (p) c.image(p, r);
        c.stroke(r, t.hair, p ? 0 : 10);
        sx += sw + 14;
      }
      y += sh + 22;
    }
    double th = c.textHeight(i.about, std::min(v.w - 24, 720.0), {13.5, false, false, true});
    c.text(i.about, {v.x + 6, y, std::min(v.w - 24, 720.0), th}, t.ink, {13.5, false, false, true});
    y += th + 24;
    auto fact = [&](const char* k, const string& s) { if (s.empty()) return; c.text(k, {v.x + 6, y, 110, 26}, t.dim, {13}); c.text(s, {v.x + 120, y, v.w - 140, 26}, t.ink, {13}); y += 26; };
    fact("Licence", i.licence);
    fact("Package", i.package + ", from Debian");
    if (!i.page.empty()) { button(c, {v.x + 6, y + 8, 130, 32}, "Website", [u = i.page] { launch({"firefox", u}); }); y += 48; }
    c.unclip();
    scrollbar(c, v, detailScroll, y + detailScroll - v.y + 16);
  }
  vector<const Item*> matches() const {
    vector<const Item*> l;
    string q = lower(trim(search.text));
    if (!q.empty()) {
      vector<std::pair<int, const Item*>> found;
      for (auto& i : items) {
        string n = lower(i.name);
        int score = n == q || i.package == q ? 0 : n.rfind(q, 0) == 0 ? 1 : n.find(q) != string::npos || i.package.find(q) != string::npos ? 2 : lower(i.summary).find(q) != string::npos ? 3 : i.words.find(q) != string::npos ? 4 : -1;
        if (score >= 0) found.push_back({score, &i});
      }
      std::stable_sort(found.begin(), found.end(), [](auto& a, auto& b) { return a.first < b.first; });
      for (auto& f : found) l.push_back(f.second);
      return l;
    }
    for (auto& s : shelves()) if (shelf == s.id) for (auto& i : items) {
      bool in = shelf == "mine" && installed.count(i.package);
      for (auto k : s.cats) in |= i.has(k);
      if (in) l.push_back(&i);
    }
    return l;
  }
  bool key(const Key& k) override {
    if (dialog.key(this, k)) return true;
    if (k.sym == XK_Escape) { if (open) open = nullptr; else if (!search.text.empty()) { search.set(""); scroll = 0; } focus = nullptr; redraw(); }
    else if (k.ctrl && k.sym == XK_f) focusField(&search);
    else if (k.ctrl && k.sym == XK_w) app.quit();
    else if (k.ctrl || k.alt) return false;
    return true;
  }
  vector<AppMenu> menus() override {
    if (dialog.open) return {};
    vector<MenuItem> v;
    for (auto& s : shelves()) v.push_back({s.title, [this, id = s.id] { go(id); }, true, shelf == s.id && search.text.empty()});
    return {{"Store", {{"Search", [this] { focusField(&search); }, true, false, "Ctrl F"}, {"Fetch the Catalogue Again", [this] { fetch(); }, !loading}, {"Software Update…", [] { launch({"perch-settings", "updates"}); }}, {"", nullptr}, {"Close Window", [] { app.quit(); }, true, false, "Ctrl W"}}}, {"View", v}};
  }
  void go(const string& id) { shelf = id; open = nullptr; search.set(""); scroll = 0; redraw(); }
  void paint(Canvas& c) override {
    const Theme& t = theme();
    const double side = 200;
    c.fill({side, 0, w - side, h}, t.bg);
    titlebar(c, {0, 0, w, BarH});
    c.glass({0, 0, side, h}, 0, Glass::Sidebar);
    c.fill({side - 1, 0, 1, h}, t.hair);
    lights(c, BarH / 2);
    field(c, {12, BarH + 4, side - 24, 32}, search, "search");
    double y = BarH + 48;
    for (auto& s : shelves()) {
      if (!strcmp(s.id, "mine")) y += 14;
      sidebarItem(c, {8, y, side - 16, 32}, s.icon, s.title, shelf == s.id && trim(search.text).empty(), [this, id = s.id] { go(id); });
      y += 34;
    }
    c.text("Debian " + string(Arch), {20, h - 34, side - 30, 20}, t.dim, {11.5});
    Rect v{side + 20, BarH, w - side - 32, h - BarH};
    if (open) {
      iconButton(c, {side + 12, 10, 32, 32}, "back", [this] { open = nullptr; });
      detail(c, v);
      return dialog.paint(this, c);
    }
    string title = "Discover";
    for (auto& s : shelves()) if (shelf == s.id) title = s.title;
    bool searching = !trim(search.text).empty();
    c.text(searching ? "Results" : title, {side + 20, 0, 300, BarH}, t.ink, {18, true});
    if (loading && !items.empty()) c.text("Refreshing…", {w - 140, 0, 122, BarH}, t.dim, {12.5, false, false, false, 1});
    if (items.empty()) {
      c.icon(loading ? "bag" : "offline", {v.x + v.w / 2 - 28, v.y + v.h / 2 - 90, 56, 56}, t.dim);
      c.text(loading ? "Fetching the catalogue from Debian…" : trouble, {v.x, v.y + v.h / 2 - 20, v.w, 26}, t.ink, {14.5, false, false, false, 0});
      if (loading) {
        double q = std::fmod(double(clock_()) / 1400, 2.0), at = q < 1 ? q : 2 - q;
        Rect b{v.x + v.w / 2 - 110, v.y + v.h / 2 + 22, 220, 6};
        c.fill(b, Color{t.ink.r, t.ink.g, t.ink.b, 0.10}, 3);
        c.fill({b.x + at * 160, b.y, 60, 6}, t.accent, 3);
        c.text("About 15 MB, only this once", {v.x, v.y + v.h / 2 + 38, v.w, 24}, t.dim, {12.5, false, false, false, 0});
        animate();
      } else button(c, {v.x + v.w / 2 - 60, v.y + v.h / 2 + 24, 120, 34}, "Try Again", [this] { fetch(); }, Primary);
      return dialog.paint(this, c);
    }
    c.clip(v);
    double top = v.y + 6 - scroll;
    y = top;
    Rect g{v.x, v.y, v.w - 14, v.h};
    if (!searching && shelf == "home") {
      vector<const Item*> all;
      for (auto& p : picks()) for (auto n : p.packages) if (auto k = byPackage.find(n); k != byPackage.end()) all.push_back(&items[k->second]);
      if (!all.empty()) { hero(c, {g.x, y, g.w, 160}, *all[size_t(time(nullptr) / 86400) * 7 % all.size()]); y += 182; }
      int cols = std::max(1, int(g.w / 262));
      for (auto& p : picks()) {
        vector<const Item*> l;
        for (auto n : p.packages) if (auto k = byPackage.find(n); k != byPackage.end() && int(l.size()) < std::max(6, cols * 2)) l.push_back(&items[k->second]);
        if (l.empty()) continue;
        c.text(p.title, {g.x + 2, y, 400, 28}, t.ink, {15.5, true});
        y = grid(c, g, y + 36, l) + 14;
      }
    } else {
      auto l = matches();
      y = grid(c, g, y, l);
      if (l.empty()) c.text(searching ? "No app matches “" + trim(search.text) + "”" : "Nothing here yet", {v.x, v.y + 60, v.w, 30}, t.dim, {14, false, false, false, 0});
    }
    c.unclip();
    scrollbar(c, v, scroll, y - top + 16);
    dialog.paint(this, c);
  }
  static long long clock_() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000LL + t.tv_nsec / 1000000; }
};
}  // namespace

int main(int argc, char** argv) {
  if (argc > 1 && !strcmp(argv[1], "--digest")) return digest();
  if (!app.open("perch-store")) return 1;
  Store s;
  s.sweep();
  if (argc > 1) { s.search.set(argv[1]); s.focus = &s.search; }
  return app.run();
}
