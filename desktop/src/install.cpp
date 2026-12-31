// perch-install: asks what the installer needs to know, then runs install-system and shows its progress.
#include "dialog.h"
#include "layouts.h"
#include "network.h"
#include <X11/extensions/scrnsaver.h>
#include <cctype>
#include <cmath>
#include <cstring>
#include <map>
#include <unistd.h>

using namespace perch;

namespace {
App& app = App::get();
const char* Helper = "/usr/lib/perch/install-system";
const char* SetupHelper = "/usr/lib/perch/first-setup";
const char* StatusFile = "/run/perch-install/status";

class Install : public View {
 public:
  enum Step { Welcome, Region, Internet, Disk, Account, Encryption, Review, Working, Done, Failed } step = Welcome;
  struct Drive { string dev, model; double bytes = 0; bool usb = false; };
  struct Place { int drive; string mode, arg, holds, problem; double bytes; };  // somewhere Pipit can go
  // Everything on a disk in order, for the partition editor
  struct Part { int drive; bool gap; string start, dev, format, label, role; double bytes; };
  vector<Part> parts;
  bool editor = false, busy = false, edited = false;
  int drive = 0, picked = -1;
  string filesPart;          // editor: the partition for the user's files
  bool ownFiles = false;     // simple: divide the space
  TextField pipitSize;
  // The sheet for a new partition, a format or a size
  enum Kind { NoSheet, New, Format, Resize } sheet = NoSheet;
  TextField sheetSize, sheetName;
  string sheetFormat = "ext4", sheetTrouble;
  double least = 0, most = 0;
  Part subject;
  vector<Drive> drives;
  vector<Place> places;
  int place = -1;
  bool looking = true, sure = false;
  string layout = "us", zone_ = "Etc/UTC", trouble, what = "Starting";
  vector<string> zones;
  TextField citySearch, tryKeys, full, user, pass, again, host, phrase, phraseAgain;
  bool encrypt = false, samePhrase = true;
  bool userTyped = false;
  double scroll = 0, keyScroll = 0, percent = 0, shown = 0;
  int poll = 0;
  Dialog dialog;
  const bool setup = setupPending();  // Pipit is on the disk already: only the account and the settings are missing
  Networks nets;
  enum { Asking, Online, Unreachable } online = Asking;
  bool wantFirefox = true, wantUpdates = true, testing = false;
  int lookTimer = 0, looks = 0;

  Install() : View(setupPending() ? "Set Up Pipit" : "Install Pipit", 760, 560) {
    citySearch.placeholder = "Search cities";
    citySearch.onChange = [this] { scroll = 0; };
    tryKeys.placeholder = "Type here to try the keyboard";
    pass.secret = again.secret = phrase.secret = phraseAgain.secret = true;
    phrase.placeholder = "At least 8 characters";
    host.set("pipit");
    sheetSize.onEnter = sheetName.onEnter = [this] { finishSheet(); };
    pipitSize.onEnter = [this] { next(); };
    full.onChange = [this] { if (!userTyped) user.set(suggest(full.text)); };
    user.onChange = [this] { userTyped = !user.text.empty(); };
    for (auto f : {&full, &user, &pass, &again, &host, &phrase, &phraseAgain}) f->onEnter = [this] { next(); };
    layout = config::get("keyboard", "us");
    app.exec({"timedatectl", "list-timezones"}, [this](string o, int st) { if (!st) for (auto& z : split(o, '\n')) if (!z.empty()) zones.push_back(z); redraw(); });
    nets.pass.secret = true;
    nets.pass.placeholder = "Password";
    nets.pass.onEnter = [this] { nets.connect(nets.asking, nets.pass.text); };
    nets.updated = [this] { if (step == Internet) redraw(); };
    nets.wantPassword = [this] { focusField(&nets.pass); };
    nets.changed = [this] { if (nets.asking.empty()) focusField(nullptr); test(); };
    app.exec({"/usr/lib/pipit/wifi-firmware", "status"}, [this](string o, int) { missing = trim(o); redraw(); });
    if (!setup) findDrives();
    show();
  }
  static string suggest(const string& s) {
    string o;
    for (char ch : lower(split(trim(s) + " ", ' ')[0])) if (isalnum((unsigned char)ch) && ch < 127) o += ch;
    while (!o.empty() && isdigit((unsigned char)o[0])) o.erase(0, 1);
    return o.substr(0, 24);
  }
  void findDrives() {
    looking = true;
    app.exec({"sudo", "-n", Helper, "--places"}, [this](string o, int) {
      looking = false;
      Place keep = place >= 0 ? places[place] : Place{-1, "", "", "", "", 0};
      string on = place >= 0 ? drives[keep.drive].dev : "";
      string was = drive < int(drives.size()) ? drives[drive].dev : "";
      drives.clear(); places.clear(); parts.clear();
      picked = -1; drive = 0;
      place = -1;
      for (auto& l : split(o, '\n')) {
        auto f = split(l, '\t');
        f.resize(7);
        if (f[0] == "disk") drives.push_back({f[1], trim(f[4]).empty() ? f[3] == "usb" ? "USB disk" : "Disk" : trim(f[4]), atof(f[2].c_str()), f[3] == "usb"});
        if (f[0] == "disk" && f[1] == was) drive = int(drives.size()) - 1;
        if ((f[0] == "part" || f[0] == "gap") && !drives.empty()) parts.push_back({int(drives.size()) - 1, f[0] == "gap", f[1], f[2], f[4], f[5], f[6], atof(f[3].c_str())});
        if (f[0] != "place" || drives.empty()) continue;
        places.push_back({int(drives.size()) - 1, f[1], f[2], f[4], f[5], atof(f[3].c_str())});
        if (drives.back().dev == on && f[1] == keep.mode && f[2] == keep.arg && f[5].empty()) place = int(places.size()) - 1;
      }
      bool there = false;
      for (auto& q : parts) there |= q.dev == filesPart && q.format == "ext4";
      if (!there) filesPart = "";
      redraw();
    });
  }
  // Is Mozilla within reach? Looked at again every few seconds while the page is open
  void test() {
    if (testing) return;
    testing = true;
    app.exec({"curl", "-sfI", "-m", "8", "-o", "/dev/null", "https://packages.mozilla.org/apt/dists/mozilla/Release"}, [this](string, int st) {
      testing = false;
      online = st ? Unreachable : Online;
      if (step == Internet) redraw();
    });
  }
  void lookForNetworks() {
    nets.status = nets.asking = "";
    nets.refresh(true);
    test();
    if (!lookTimer) lookTimer = app.timer(4000, [this] {
      if (step != Internet) { app.cancel(lookTimer); lookTimer = 0; return; }
      if (nets.busy) return;
      if (++looks % 5 == 0 || !nets.net.hasWifi) nets.refresh(false);
      if (online != Online || looks % 5 == 0) test();
    }, true);
  }
  static string shortName(const string& dev) { return dev.substr(dev.rfind('/') + 1); }
  void useKeyboard(const string& v) {
    layout = v;
    config::set("keyboard", v);
    size_t p = v.find(':');
    app.exec({"setxkbmap", "-layout", v.substr(0, p), "-variant", p == string::npos ? "" : v.substr(p + 1)});
  }
  string accountProblem() const {
    if (trim(full.text).empty()) return "Enter your name";
    if (full.text.find_first_of(":,=\\") != string::npos) return "The name cannot contain : , = or \\";
    bool ok = !user.text.empty() && islower((unsigned char)user.text[0]) && user.text.size() <= 31;
    for (char c : user.text) ok &= islower((unsigned char)c) || isdigit((unsigned char)c) || c == '-' || c == '_';
    if (!ok) return "The user name must start with a letter and use only a–z, 0–9, - and _";
    static const char* taken[] = {"root", "daemon", "bin", "sys", "sync", "games", "man", "lp", "mail", "news", "uucp", "proxy", "backup", "list", "irc", "nobody", "sudo", "audio", "video",
                                  "users", "staff", "input", "render", "plugdev", "netdev", "disk", "tty", "adm", "shadow", "utmp", "kvm", "messagebus", "polkitd", "rtkit", "crontab"};
    if (setup && user.text == "setup") return "“setup” is used by the system. Choose another user name";
    for (auto t : taken) if (user.text == t) return "“" + user.text + "” is used by the system. Choose another user name";
    if (pass.text.empty()) return "Choose a password";
    if (pass.text.size() < 6) return "The password needs at least 6 characters";
    if (pass.text != again.text) return "The two passwords are different";
    ok = !host.text.empty() && host.text.size() <= 63 && host.text.front() != '-' && host.text.back() != '-';
    for (char c : host.text) ok &= (isalnum((unsigned char)c) && c > 0) || c == '-';
    return ok ? "" : "The computer name can only use letters, digits and -";
  }
  string phraseProblem() const {
    if (!encrypt) return "";
    const string& p = samePhrase ? pass.text : phrase.text;
    for (unsigned char ch : p) if (ch < 32 || ch > 126) return "Use only a–z, digits and plain signs, which every keyboard has at the start";
    if (p.size() < 8) return samePhrase ? "Your password is too short for this. Use another passphrase, or go back and choose one with 8 characters" : p.empty() ? "Choose a passphrase" : "The passphrase needs at least 8 characters";
    return samePhrase || phrase.text == phraseAgain.text ? "" : "The two passphrases are different";
  }
  bool ready() const {
    if (step == Disk) return place >= 0 && !busy && !looking && (editor ? places[place].mode == "part" : sizeProblem().empty());
    if (step == Account) return accountProblem().empty();
    if (step == Encryption) return phraseProblem().empty();
    if (step == Review) return sure;
    return true;
  }
  void next() {
    if (!ready()) return;
    if (step == (setup ? Account : Review)) return begin();
    if (step >= Working) return;
    step = Step(step + 1);
    if (setup && step == Disk) step = Account;
    focusField(step == Account ? &full : nullptr);
    if (step == Internet) lookForNetworks();
    if (step == Disk) findDrives();
    sure = false;
    scroll = 0;
  }
  // ---- how the space is divided

  static constexpr double GB = 1e9, Least = 7.6e9, LeastFiles = 1.1e9, Overhead = 560e6;
  static double gigabytes(const TextField& f) {
    string v = trim(f.text);
    std::replace(v.begin(), v.end(), ',', '.');
    char* end;
    double n = strtod(v.c_str(), &end);
    return v.empty() || *end || !(n > 0) || n > 1e6 ? -1 : n * GB;
  }
  static string plain(double bytes) { char b[32]; snprintf(b, sizeof b, bytes >= 100 * GB ? "%.0f" : "%.1f", std::floor(bytes / GB * 10) / 10); string v = b; if (v.size() > 2 && v.substr(v.size() - 2) == ".0") v.resize(v.size() - 2); return v; }
  bool divisible() const { return !editor && place >= 0 && places[place].mode != "part"; }
  double roomFor() const { return place < 0 ? 0 : places[place].bytes - Overhead; }
  bool everything() const { return !divisible() || trim(pipitSize.text).empty(); }  // Pipit takes it all
  string sizeProblem() const {
    if (!divisible()) return "";
    double v = gigabytes(pipitSize);
    if (everything()) return ownFiles ? "Enter how large Pipit should be" : "";
    if (v < 0) return "Enter the size as a number, such as 40";
    if (v < Least) return "Pipit needs at least 8 GB";
    if (v > roomFor()) return "There are only " + humanSize(roomFor()) + " to divide";
    if (ownFiles && roomFor() - v < LeastFiles) return "That leaves too little for your files";
    return "";
  }
  void choosePlace(int p) {
    place = p;
    pipitSize.set(""); ownFiles = false;
  }
  void divide(bool on) {
    ownFiles = on;
    if (on && everything()) pipitSize.set(plain(std::max(8 * GB, std::min(40 * GB, roomFor() / 2))));
  }

  // ---- changing partitions: at once, one thing at a time

  void change(vector<string> a, bool closeSheet = false) {
    busy = true;
    a.insert(a.begin(), {"sudo", "-n", Helper, "--edit"});
    app.exec(a, [this, closeSheet](string o, int st) {
      busy = false;
      if (!st) { edited = true; if (closeSheet) sheet = NoSheet, focusField(nullptr); }
      else complain(o);
      findDrives();
    });
    redraw();
  }
  void complain(const string& o) {
    size_t e = o.rfind("ERROR: ");
    string m = e != string::npos ? trim(o.substr(e + 7)) : "The change was not made.";
    if (sheet) { sheet = NoSheet; focusField(nullptr); }
    dialog.ask(this, "That did not work", m, {{"OK", nullptr, Primary}});
  }
  string called(const Part& q) const { return shortName(q.dev) + (q.label.empty() ? "" : " “" + q.label + "”"); }
  void askDelete(const Part& q) {
    string dev = q.dev;
    dialog.ask(this, "Delete partition " + called(q) + "?", "Everything on it (" + humanSize(q.bytes) + ") is lost for good. This happens now, not at the end." + string(q.role == "efi" ? " Other systems on this disk start from this partition." : ""),
               {{"Cancel", nullptr}, {"Delete", [this, dev] { change({"delete", dev}); }, Danger}});
  }
  void askTable() {
    auto d = drives[drive];
    dialog.ask(this, "Erase the whole disk?", "All partitions on " + d.model + " (" + shortName(d.dev) + ", " + humanSize(d.bytes) + ") and everything on them are lost for good. This happens now, not at the end.",
               {{"Cancel", nullptr}, {"Erase Disk", [this, d] { change({"table", d.dev}); }, Danger}});
  }
  void openSheet(Kind k, const Part& q) {
    subject = q; sheetTrouble = "";
    sheetFormat = k == Format && (q.format == "ext4" || q.format == "ntfs" || q.format == "exfat") ? q.format : "ext4";
    sheetName.set(k == Format ? q.label : "");
    least = 1e6; most = q.bytes;
    if (k == Resize) {  // how small and large it can become takes a moment to find out
      busy = true;
      app.exec({"sudo", "-n", Helper, "--edit", "limits", q.dev}, [this, k](string o, int st) {
        busy = false;
        if (st) { complain(o); redraw(); return; }
        size_t at = trim(o).rfind('\n');
        o = at == string::npos ? trim(o) : trim(o).substr(at + 1);
        if (sscanf(o.c_str(), "%lf %lf", &least, &most) != 2) { complain(""); return; }
        if (most - least < 2e6) { dialog.ask(this, "Its size cannot change", "It is full, and there is no free space right after it.", {{"OK", nullptr, Primary}}); return; }
        sheet = k;
        sheetSize.set(plain(subject.bytes), true);
        focusField(&sheetSize);
        redraw();
      });
      return;
    }
    sheet = k;
    sheetSize.set(plain(q.bytes), true);
    focusField(k == New ? &sheetSize : &sheetName);
  }
  bool named() const { return sheetFormat != "efi" && sheetFormat != "bios"; }
  void finishSheet() {
    if (busy || !sheet) return;
    sheetTrouble = "";
    double v = gigabytes(sheetSize);
    if (sheet != Format) {
      if (v < 0) { sheetTrouble = "Enter the size as a number of GB"; return; }
      if (v > most + 0.1 * GB) { sheetTrouble = "It can be " + humanSize(most) + " at most"; return; }
      if (v > most - 0.06 * GB) v = most;  // the field rounds
      if (v < least) { sheetTrouble = sheet == Resize ? "The files on it need " + humanSize(least) : "That is too small"; return; }
    }
    for (char ch : sheetName.text) if (!isalnum((unsigned char)ch) && !strchr(" ._-", ch)) { sheetTrouble = "The name can only use letters, digits, spaces and . _ -"; return; }
    if (sheet == New && sheetFormat == "bios") v = 1048576;
    string mb = std::to_string((long long)(v / 1048576)), name = named() ? trim(sheetName.text) : "";
    if (sheet == New) change({"create", drives[subject.drive].dev, subject.start, mb, sheetFormat, name}, true);
    if (sheet == Format) change({"format", subject.dev, sheetFormat, name}, true);
    if (sheet == Resize) change({"resize", subject.dev, mb}, true);
  }
  void useForPipit(const Part& q) {
    for (size_t i = 0; i < places.size(); i++) if (places[i].mode == "part" && places[i].arg == q.dev) {
      if (!places[i].problem.empty()) { dialog.ask(this, "Pipit cannot go there", places[i].problem + ".", {{"OK", nullptr, Primary}}); return; }
      place = place == int(i) ? -1 : int(i);
      if (filesPart == q.dev) filesPart = "";
      return;
    }
    dialog.ask(this, "Pipit cannot go there", q.role == "efi" ? "Computers start from this partition. It is used for that by itself." : "It is too small. Pipit needs 8 GB.", {{"OK", nullptr, Primary}});
  }
  void useForFiles(const Part& q) {
    if (q.format != "ext4") { dialog.ask(this, "Not in this format", "The partition for your files must have the format ext4. Format it first, which erases it.", {{"OK", nullptr, Primary}}); return; }
    if (place >= 0 && places[place].arg == q.dev) { place = -1; }
    filesPart = filesPart == q.dev ? "" : q.dev;
  }
  void previous() { if (step > Welcome && step < Working) { step = Step(step - 1); if (setup && step == Disk) step = Internet; if (step == Internet) lookForNetworks(); } focusField(nullptr); scroll = 0; }
  string division() const {
    if (editor) return filesPart.empty() ? "" : "\nhome=" + filesPart;
    if (everything()) return "";
    return "\nsize=" + std::to_string((long long)(gigabytes(pipitSize) / 1048576)) + (ownFiles ? "\nhome=rest" : "");
  }
  void keepAwake(bool on) {  // no screensaver over the progress, and no sleep
    int a, b;
    if (XScreenSaverQueryExtension(app.dpy, &a, &b)) XScreenSaverSuspend(app.dpy, on);
    XFlush(app.dpy);
  }
  void begin() {
    step = Working;
    percent = shown = 0;
    keepAwake(true);
    size_t p = layout.find(':');
    string where = setup ? "" : "disk=" + drives[places[place].drive].dev + "\nmode=" + places[place].mode + "\nplace=" + places[place].arg + division() + "\n";
    string in = where + "fullname=" + trim(full.text) + "\nuser=" + user.text + "\npassword=" + pass.text + (encrypt ? "\nphrase=" + (samePhrase ? pass.text : phrase.text) : "") + "\nhost=" + host.text + "\nzone=" + zone_ + "\nupdates=" + (wantUpdates ? "1" : "0") + "\nfirefox=" + (wantFirefox ? "1" : "0") +
                "\nlayout=" + layout.substr(0, p) + "\nvariant=" + (p == string::npos ? "" : layout.substr(p + 1)) + "\n";
    app.exec({"sudo", "-n", setup ? SetupHelper : Helper}, [this](string o, int st) {
      app.cancel(poll);
      keepAwake(false);
      if (!st) { step = Done; percent = 100; }
      else {
        step = Failed;
        size_t e = o.rfind("ERROR: ");
        trouble = e != string::npos ? trim(o.substr(e + 7)) : trim(o.size() > 300 ? o.substr(o.size() - 300) : o);
        writeFile(home() + "/install.log", o);
      }
      for (auto f : {&pass, &again, &phrase, &phraseAgain}) { explicit_bzero(f->text.data(), f->text.size()); f->set(""); }
      redraw();
    }, in);
    poll = app.timer(500, [this] {
      string s = readFile(StatusFile);
      if (!s.empty()) { percent = atof(s.c_str()); size_t sp = s.find(' '); if (sp != string::npos) what = trim(s.substr(sp)); }
      redraw();
    }, true);
  }
  void closeRequest() override {
    if (setup && step == Working) return;
    if (setup) { dialog.ask(this, "Set up Pipit later?", "The computer shuts down, and this window is there again at the next start.", {{"Cancel", nullptr}, {"Shut Down", [] { launch({"perch-session", "--poweroff"}); }, Primary}}); return; }
    if (step == Working) { dialog.ask(this, "Pipit is being installed", "Stopping now would leave the installation unusable. This window closes when it is finished.", {{"Continue", nullptr, Primary}}); return; }
    app.quit();
  }
  bool key(const Key& k) override {
    if (dialog.key(this, k)) return true;
    if (sheet) {
      if (k.sym == XK_Escape && !busy) { sheet = NoSheet; focusField(nullptr); }
      else if (k.sym == XK_Tab && sheet == New && named()) focusField(focus == &sheetSize ? &sheetName : &sheetSize);
      return true;
    }
    if (k.sym == XK_Tab && step == Account) {
      TextField* order[] = {&full, &user, &pass, &again, &host};
      for (int i = 0; i < 5; i++) if (focus == order[i]) { focusField(order[(i + 1) % 5]); return true; }
      focusField(&full);
    } else if (k.sym == XK_Tab && step == Encryption && encrypt && !samePhrase) focusField(focus == &phrase ? &phraseAgain : &phrase);
    else if (k.sym == XK_Return) next();
    return true;
  }

  // ---- pages

  void card(Canvas& c, Rect r) { const Theme& t = theme(); c.fill(r, t.dark ? t.raised : t.surface, 14); c.stroke(r, t.hair, 14); }
  void title(Canvas& c, const string& big, const string& small) {
    const Theme& t = theme();
    c.text(big, {40, BarH + 6, w - 80, 36}, t.ink, {24, true, false, false, 0});
    c.text(small, {60, BarH + 44, w - 120, 24}, t.dim, {13.5, false, false, false, 0});
  }
  void region(Canvas& c, Rect r) {
    const Theme& t = theme();
    double half = (r.w - 24) / 2;
    c.text("Keyboard", {r.x + 4, r.y, half, 24}, t.ink, {13, true});
    c.text("Time zone", {r.x + half + 28, r.y, half, 24}, t.ink, {13, true});
    string now = zone_;
    std::replace(now.begin(), now.end(), '_', ' ');
    double lead = c.textWidth("Time zone", {13, true}) + 40;
    c.text(now, {r.x + half + lead, r.y, r.w - half - lead - 4, 24}, t.dim, {13, false});
    Rect k{r.x, r.y + 28, half, r.h - 28 - 44};
    card(c, k);
    k = k.inset(5);
    c.clip(k);
    double y = k.y - keyScroll;
    int n = 0;
    for (auto& [id, label] : keyboardLayouts) {
      Rect b{k.x, y, k.w - 12, 30};
      string v = id;
      Color ink = row(c, b, v == layout);
      c.text(label, b.inset(12, 0), ink);
      zone(c, b, [this, v](const Mouse&) { useKeyboard(v); });
      y += 30; n++;
    }
    c.unclip();
    scrollbar(c, k, keyScroll, n * 30.0);
    field(c, {r.x, r.y + r.h - 34, half, 34}, tryKeys);
    double zx = r.x + half + 24;
    field(c, {zx, r.y + 28, half, 34}, citySearch, "search");
    Rect z{zx, r.y + 70, half, r.h - 70};
    card(c, z);
    z = z.inset(5);
    vector<const string*> m;
    string q = lower(trim(citySearch.text));
    std::replace(q.begin(), q.end(), ' ', '_');
    for (auto& s : zones) if (q.empty() || lower(s).find(q) != string::npos) m.push_back(&s);
    scroll = std::clamp(scroll, 0.0, std::max(0.0, double(m.size()) * 30 - z.h));
    c.clip(z);
    for (size_t i = size_t(scroll / 30); i < m.size(); i++) {
      Rect b{z.x, z.y + double(i) * 30 - scroll, z.w - 12, 30};
      if (b.y > z.y + z.h) break;
      string v = *m[i], s = v;
      std::replace(s.begin(), s.end(), '_', ' ');
      Color ink = row(c, b, v == zone_);
      c.text(s, b.inset(12, 0), ink);
      zone(c, b, [this, v](const Mouse&) { zone_ = v; });
    }
    c.unclip();
    scrollbar(c, z, scroll, double(m.size()) * 30);
  }
  void internet(Canvas& c, Rect r) {
    const Theme& t = theme();
    Rect a{r.x, r.y, r.w, 56};
    card(c, a);
    bool up = online == Online;
    c.fill({a.x + 12, a.y + 12, 32, 32}, up ? rgb(0x1E9E57) : Color{t.ink.r, t.ink.g, t.ink.b, 0.10}, 16);
    c.icon(up ? "check" : "wired", {a.x + 20, a.y + 20, 16, 16}, up ? rgb(0xFFFFFF) : t.ink);
    bool cable = !nets.wired.empty();
    c.text(up ? "Connected to the internet" : online == Asking ? "Looking for a connection…" : "No internet connection", {a.x + 56, a.y + 8, a.w - 70, 22}, t.ink, {13.5, true});
    c.text(!nets.managed ? "The network service is not running" : cable ? "By cable" : nets.net.wifi ? "By Wi-Fi" : up ? "Ready" : nets.net.hasWifi ? "Connect a cable or choose a Wi-Fi network" : missing == "b43" || missing == "b43legacy" ? "This Wi-Fi chip needs firmware from Broadcom. Connect a cable, or a phone by USB, and it is fetched" : missing == "wl" ? "This Wi-Fi chip needs a driver from Broadcom. Connect a cable, or a phone by USB, and it is fetched" : missing == "secureboot" ? "The driver of this Wi-Fi chip does not work with Secure Boot. Turn that off, or connect a cable" : missing == "closed" ? "Connect a cable, or a phone by USB. There is no driver for this Wi-Fi chip" : "Connect a cable. There is no Wi-Fi adapter Pipit can use",
           {a.x + 56, a.y + 28, a.w - 70, 20}, t.dim, {12.5});
    Rect f{r.x, nets.net.hasWifi ? r.y + r.h - 108 : a.y + a.h + 10, r.w, 108};
    card(c, f);
    auto option = [&](double y, const char* name, const char* about, bool& on) {
      c.text(name, {f.x + 16, y + 7, f.w - 90, 22}, t.ink, {13.5, true});
      c.text(about, {f.x + 16, y + 27, f.w - 90, 20}, t.dim, {12.5});
      toggle(c, {f.x + f.w - 58, y, 42, 54}, on, [&on] { on = !on; });
    };
    option(f.y, "Install updates now", setup ? "Everything newer than this image. Otherwise Pipit fetches them by itself later." : "Everything newer than this installer. Otherwise Pipit fetches them by itself later.", wantUpdates);
    c.fill({f.x + 16, f.y + 54, f.w - 32, 1}, t.hair);
    option(f.y + 54, "Install Firefox now", "Downloaded from Mozilla. Otherwise that happens when you first open it.", wantFirefox);
    if (!nets.net.hasWifi) return;
    Rect l{r.x, a.y + a.h + 10, r.w, f.y - a.y - a.h - 20};
    card(c, l);
    l = l.inset(5);
    if (!nets.status.empty()) { c.text(nets.status, {l.x + 12, l.y + l.h - 26, l.w - 24, 24}, t.dim, {12.5}); l.h -= 28; }
    double total = 0;
    for (auto& n : nets.aps) total += n.ssid == nets.asking ? 78 : 34;
    scroll = std::clamp(scroll, 0.0, std::max(0.0, total - l.h));
    c.clip(l);
    if (nets.aps.empty()) c.text(!nets.radio ? "Wi-Fi is off" : nets.scanning ? "Looking for networks…" : "No networks in range", {l.x + 12, l.y, l.w - 24, 34}, t.dim);
    double y = l.y - scroll;
    for (auto& n : nets.aps) {
      Rect b{l.x, y, l.w - 10, 34};
      Color ink = row(c, b, false), sig = n.active ? t.accent : ink;
      if (!n.active) sig.a = 0.35 + 0.65 * n.signal / 100;
      c.icon("wifi", {b.x + 12, b.y + 8, 18, 18}, sig);
      c.text(n.ssid, {b.x + 42, b.y, b.w - 90, 34}, ink, {13, n.active});
      if (n.active) c.icon("check", {b.x + b.w - 30, b.y + 9, 16, 16}, t.accent);
      else if (!n.sec.empty()) c.icon("lock", {b.x + b.w - 30, b.y + 9, 15, 15}, t.dim);
      string id = n.ssid;
      bool act = n.active;
      zone(c, b, [this, id, act](const Mouse&) { if (act) return; nets.status = nets.asking = ""; nets.connect(id, ""); });
      y += 34;
      if (n.ssid == nets.asking) {
        field(c, {b.x + 42, y + 4, b.w - 150, 34}, nets.pass);
        button(c, {b.x + b.w - 98, y + 4, 90, 34}, "Connect", [this] { nets.connect(nets.asking, nets.pass.text); }, Primary, !nets.busy && !nets.pass.text.empty());
        y += 44;
      }
    }
    c.unclip();
    scrollbar(c, l, scroll, total);
  }
  static Color tone(const Part& q) {
    if (q.format == "ntfs" || q.format == "BitLocker") return rgb(0x3B82F6);
    if (q.role == "efi" || q.role == "bios") return rgb(0xF59E0B);
    if (q.format == "exfat" || q.format == "vfat") return rgb(0x14B8A6);
    if (q.format.rfind("ext", 0) == 0 || q.format == "btrfs" || q.format == "xfs") return rgb(0x8B5CF6);
    return rgb(0x8E8E98);
  }
  static string about(const Part& q) {
    if (q.gap) return "Free space";
    if (q.role == "efi") return "Start files (EFI)";
    if (q.role == "bios") return "Start code (BIOS)";
    if (q.role == "extended") return "Holds other partitions";
    if (q.role == "busy") return "In use by a volume group or encryption";
    static const std::pair<const char*, const char*> names[] = {{"crypto_LUKS", "Linux (encrypted)"}, {"ntfs", "NTFS"}, {"vfat", "FAT32"}, {"exfat", "exFAT"}, {"ext4", "Linux (ext4)"}, {"swap", "Linux swap"}, {"BitLocker", "Encrypted"}, {"", "Not formatted"}};
    for (auto& [k, v] : names) if (q.format == k) return v;
    return q.format;
  }
  void editDisk(Canvas& c, Rect r) {
    const Theme& t = theme();
    double y = r.y;
    drive = std::clamp(drive, 0, int(drives.size()) - 1);
    auto& d = drives[drive];
    vector<int> mine;
    double all = 0;
    for (size_t i = 0; i < parts.size(); i++) if (parts[i].drive == drive) { mine.push_back(int(i)); if (parts[i].role != "extended") all += parts[i].bytes; }
    // Which disk
    c.icon("disk", {r.x + 4, y + 5, 20, 20}, t.dim);
    c.text(d.model + ", " + humanSize(d.bytes) + " (" + shortName(d.dev) + ")", {r.x + 34, y, r.w - 300, 30}, t.ink, {14, true});
    button(c, {r.x + r.w - 122, y, 122, 30}, "Erase Disk…", [this] { askTable(); }, Plain, !busy);
    if (drives.size() > 1) button(c, {r.x + r.w - 252, y, 122, 30}, "Next Disk", [this] { drive = (drive + 1) % int(drives.size()); picked = -1; scroll = 0; }, Plain, !busy);
    y += 38;
    // The disk as a bar
    Rect bar{r.x, y, r.w, 34};
    c.fill(bar, Color{t.ink.r, t.ink.g, t.ink.b, 0.06}, 9);
    double x = bar.x, few = 14, n = 0;
    for (int i : mine) if (parts[i].role != "extended") n++;
    for (int i : mine) {
      auto& q = parts[i];
      if (q.role == "extended") continue;
      double pw = few + (bar.w - few * n) * q.bytes / std::max(1.0, all);
      Rect b{x + 1, bar.y + 1, pw - 2, bar.h - 2};
      Color k = tone(q);
      if (!q.gap) c.fill(b, Color{k.r, k.g, k.b, i == picked ? 0.95 : 0.6}, 7); else c.stroke(b, t.line, 7);
      if (i == picked) c.stroke(b.inset(-1), t.accent, 8, 2);
      if (pw > 64) c.text(q.gap ? "Free" : q.label.empty() ? shortName(q.dev) : q.label, b.inset(8, 0), q.gap ? t.dim : rgb(0xFFFFFF), {12, true, false, false, 0});
      zone(c, b, [this, i](const Mouse&) { picked = i; });
      x += pw;
    }
    y += 44;
    // The same as a list
    Rect list{r.x, y, r.w, r.y + r.h - 44 - y};
    card(c, list);
    Rect in = list.inset(5);
    if (mine.empty()) c.text("This disk has no partitions yet. “Erase Disk” prepares it for new ones.", in, t.dim, {13, false, false, false, 0});
    scroll = std::clamp(scroll, 0.0, std::max(0.0, double(mine.size()) * 32 - in.h));
    c.clip(in);
    double q0 = in.y - scroll;
    for (int i : mine) {
      auto& q = parts[i];
      Rect b{in.x, q0, in.w - 10, 32};
      q0 += 32;
      if (b.y > in.y + in.h || b.y + 32 < in.y) continue;
      Color ink = row(c, b, i == picked);
      if (q.gap) c.stroke({b.x + 12, b.y + 11, 10, 10}, ink, 3); else { if (i == picked) c.fill({b.x + 10.5, b.y + 9.5, 13, 13}, ink, 4.5); c.fill({b.x + 12, b.y + 11, 10, 10}, tone(q), 3); }
      c.text(q.gap ? "Free space" : shortName(q.dev), {b.x + 32, b.y, 90, 32}, ink, {13, true});
      c.text(q.gap ? "" : q.label, {b.x + 124, b.y, 130, 32}, ink);
      c.text(q.gap ? "" : about(q), {b.x + 260, b.y, 190, 32}, i == picked ? ink : t.dim);
      string use = place >= 0 && places[place].mode == "part" && places[place].arg == q.dev && !q.gap ? "Pipit" : !q.gap && q.dev == filesPart ? "Your files" : "";
      if (!use.empty()) { Rect tag{b.x + b.w - 186, b.y + 6, 80, 20}; c.fill(tag, t.accent, 10); c.text(use, tag, t.onAccent, {11.5, true, false, false, 0}); }
      c.text(humanSize(q.bytes), {b.x + b.w - 100, b.y, 90, 32}, ink, {13, false, false, false, 1});
      zone(c, b, [this, i](const Mouse&) { picked = i; });
    }
    c.unclip();
    scrollbar(c, in, scroll, double(mine.size()) * 32);
    // What can be done with the chosen one
    y = r.y + r.h - 34;
    if (busy || looking) { c.text(busy ? "Working on the disk. Do not switch the computer off…" : "Looking…", {r.x + 4, y, r.w, 32}, t.dim); return; }
    if (picked < 0 || picked >= int(parts.size())) { c.text("Choose a partition or free space. Changes are made at once.", {r.x + 4, y, r.w, 32}, t.dim); return; }
    Part q = parts[picked];
    x = r.x;
    auto act = [&](const char* label, double bw, std::function<void()> f, bool can = true) { button(c, {x, y, bw, 32}, label, f, Plain, can); x += bw + 8; };
    if (q.gap) { act("New Partition…", 140, [this, q] { openSheet(New, q); }); return; }
    bool ordinary = q.role.empty();
    act("Use for Pipit", 122, [this, q] { useForPipit(q); }, ordinary);
    act("Use for My Files", 142, [this, q] { useForFiles(q); }, ordinary);
    act("Resize…", 90, [this, q] { openSheet(Resize, q); }, ordinary);
    act("Format…", 90, [this, q] { openSheet(Format, q); }, ordinary);
    act("Delete…", 90, [this, q] { askDelete(q); }, q.role != "busy");
  }
  void paintSheet(Canvas& c) {
    if (!sheet) return;
    const Theme& t = theme();
    bool size = sheet != Format, format = sheet != Resize, name = format && named();
    vector<std::pair<string, string>> kinds{{"ext4", "Linux"}, {"ntfs", "NTFS"}, {"exfat", "exFAT"}, {"fat32", "FAT32"}};
    if (sheet == New) kinds.push_back(access("/sys/firmware/efi", F_OK) ? std::make_pair("bios", "BIOS start") : std::make_pair("efi", "EFI start"));
    double dw = 480, dh = 66 + (format ? 82 : 0) + (size ? 66 : 0) + (name ? 46 : 0) + 30 + 56;
    Rect d{(w - dw) / 2, (h - dh) / 2.4, dw, dh};
    drawSheet(this, c, d);
    c.text(sheet == New ? "New partition" : (sheet == Format ? "Format " : "Resize ") + called(subject), {d.x + 24, d.y + 18, d.w - 48, 26}, t.ink, {15, true, false, false, 0});
    double y = d.y + 58;
    if (format) {
      drawChoice(this, c, {d.x + 24, y, d.w - 48, 32}, kinds, sheetFormat, [this](string v) { sheetFormat = v; if (v == "efi") sheetSize.set("0.5"); if (!named()) focusField(sheet == New ? &sheetSize : nullptr); });
      static const std::map<string, string> why{{"ext4", "For Pipit and for your files in Pipit"}, {"ntfs", "For sharing big files with other systems"}, {"exfat", "Understood by nearly every system. Good for USB sticks"}, {"fat32", "Understood everywhere, files up to 4 GB"}, {"efi", "Computers start from it. One per disk is enough"}, {"bios", "Lets older computers start from this disk. 1 MB is enough"}};
      c.text(why.at(sheetFormat), {d.x + 24, y + 36, d.w - 48, 22}, t.dim, {12.5, false, false, false, 0});
      y += 82 - 12;
    }
    if (size && sheetFormat != "bios") {
      c.text("Size in GB", {d.x + 28, y, 110, 34}, t.ink);
      field(c, {d.x + 140, y, d.w - 164, 34}, sheetSize);
      c.text(sheet == Resize ? "From " + humanSize(least) + " to " + humanSize(most) + ". Now " + humanSize(subject.bytes) : "Up to " + humanSize(most), {d.x + 144, y + 36, d.w - 168, 20}, t.dim, {12});
    }
    if (size) y += 66;
    if (name) { c.text("Name", {d.x + 28, y, 110, 34}, t.ink); field(c, {d.x + 140, y, d.w - 164, 34}, sheetName); y += 46; }
    string say = busy ? "Working on the disk. Do not switch the computer off…" : !sheetTrouble.empty() ? sheetTrouble
                 : sheet == Format ? "This erases everything on it, at once." : sheet == Resize ? "Make a backup first. This can take a while." : "";
    c.text(say, {d.x + 20, d.y + d.h - 88, d.w - 40, 24}, !busy && (!sheetTrouble.empty() || sheet == Format) ? t.warn : t.dim, {12.5, false, false, false, 0});
    double bw = (d.w - 56) / 2, by = d.y + d.h - 54;
    button(c, {d.x + 24, by, bw, 34}, "Cancel", [this] { sheet = NoSheet; focusField(nullptr); }, Plain, !busy);
    button(c, {d.x + 32 + bw, by, bw, 34}, sheet == New ? "Make Partition" : sheet == Format ? "Erase and Format" : "Resize", [this] { finishSheet(); }, sheet == Format ? Danger : Primary, !busy);
  }
  void disks(Canvas& c, Rect r) {
    const Theme& t = theme();
    if (drives.empty()) {
      c.text(looking ? "Looking for disks…" : "No disk was found that Pipit can be installed on.", {r.x, r.y + 40, r.w, 30}, t.dim, {14, false, false, false, 0});
      button(c, {r.x + r.w / 2 - 70, r.y + 84, 140, 32}, "Look Again", [this] { findDrives(); }, Flat);
      return;
    }
    drawChoice(this, c, {r.x + r.w / 2 - 150, r.y - 8, 300, 30}, {{"simple", "Simple"}, {"editor", "Partition Editor"}}, editor ? "editor" : "simple", [this](string v) {
      if (busy || editor == (v == "editor")) return;
      editor = !editor; scroll = 0; place = -1; filesPart = ""; ownFiles = false; pipitSize.set(""); focusField(nullptr);
    });
    r.y += 34; r.h -= 34;
    if (editor) { editDisk(c, r); return; }
    bool options = divisible();
    Rect list{r.x, r.y, r.w, r.h - (options ? 88 : 40)};
    double total = 0;
    for (size_t i = 0; i < drives.size(); i++) total += 34 + 14;
    total += double(places.size()) * 52;
    c.clip(list);
    double y = list.y - scroll, W = r.w - 12;
    size_t p = 0;
    for (size_t i = 0; i < drives.size(); i++) {
      auto& d = drives[i];
      c.icon("disk", {r.x + 4, y + 5, 20, 20}, t.dim);
      c.text(d.model + ", " + humanSize(d.bytes), {r.x + 34, y, W - 200, 30}, t.ink, {14, true});
      c.text(shortName(d.dev) + (d.usb ? ", USB" : ""), {r.x + W - 160, y, 156, 30}, t.dim, {12.5, false, false, false, 1});
      y += 34;
      size_t n = 0;
      while (p + n < places.size() && places[p + n].drive == int(i)) n++;
      card(c, {r.x, y, W, double(n) * 52});
      for (size_t k = 0; k < n; k++, p++, y += 52) {
        auto& q = places[p];
        bool ok = q.problem.empty(), on = int(p) == place;
        Rect b{r.x, y, W, 52};
        if (on) { c.fill(b.inset(1.5), Color{t.accent.r, t.accent.g, t.accent.b, 0.09}, 13); c.stroke(b.inset(0.5), t.accent, 14, 2); }
        c.stroke({b.x + 18, b.y + 18, 16, 16}, on ? t.accent : t.dim, 8, on ? 5 : 1.2);
        string head = q.mode == "disk" ? "Use the whole disk" : q.mode == "free" ? "Use the free space" : "Replace the partition " + shortName(q.arg);
        string sub = !ok ? q.problem : q.mode == "free" ? "Nothing is erased. What is on the disk stays as it is." : q.mode == "disk" ? q.holds.empty() ? "The disk is empty" : "Erases everything on it: " + q.holds
                     : q.holds.empty() ? "Erases this partition. The others stay." : "Erases “" + q.holds + "”. The other partitions stay.";
        c.text(head, {b.x + 50, b.y + 7, W - 170, 20}, ok ? t.ink : t.dim, {13.5, true});
        c.text(sub, {b.x + 50, b.y + 27, W - 170, 18}, t.dim, {12});
        c.text(humanSize(q.bytes), {b.x + W - 116, b.y, 100, 52}, ok ? t.ink : t.dim, {13.5, false, false, false, 1});
        if (k + 1 < n && !on && int(p) + 1 != place) c.fill({b.x + 50, b.y + 51, W - 66, 1}, t.hair);
        if (ok) zone(c, b, [this, p](const Mouse& m) { if (int(p) != place) choosePlace(int(p)); else if (m.clicks == 2) next(); });
        if (q.mode == "part") for (auto& one : parts) if (one.dev == q.arg) iconButton(c, {b.x + W - 156, b.y + 11, 30, 30}, "trash", [this, one] { askDelete(one); }, !busy && one.role != "busy");
      }
      y += 14;
    }
    c.unclip();
    scrollbar(c, list, scroll, total);
    if (options) {
      double y0 = r.y + r.h - 80;
      c.text("Size of Pipit", {r.x + 4, y0, 100, 34}, t.ink, {13, true});
      pipitSize.placeholder = "All";
      field(c, {r.x + 106, y0, 90, 34}, pipitSize);
      c.text("GB of " + humanSize(roomFor()), {r.x + 206, y0, 130, 34}, t.dim);
      c.text("Separate partition for my files", {r.x + r.w - 290, y0, 230, 34}, t.ink, {13, false, false, false, 1});
      toggle(c, {r.x + r.w - 54, y0, 42, 34}, ownFiles, [this] { divide(!ownFiles); });
      string p = sizeProblem();
      double left = everything() ? 0 : roomFor() - gigabytes(pipitSize);
      c.text(busy ? "Working on the disk. Do not switch the computer off…" : !p.empty() ? p : left < 0.1 * GB ? "Pipit uses all of it." : humanSize(left) + (ownFiles ? " become a partition for your files, which outlives a new installation." : " stay free."), {r.x + 4, r.y + r.h - 32, r.w - 140, 32}, p.empty() ? t.dim : t.warn, {12.5});
    } else c.text(busy ? "Working on the disk. Do not switch the computer off…" : "To make room, delete a partition here, or make one smaller in the Partition Editor.", {r.x + 4, r.y + r.h - 32, r.w - 140, 32}, t.dim, {12.5});
    button(c, {r.x + r.w - 122, r.y + r.h - 32, 110, 32}, "Look Again", [this] { findDrives(); }, Flat);
  }
  void account(Canvas& c, Rect r) {
    const Theme& t = theme();
    card(c, {r.x + 40, r.y, r.w - 80, 5 * 48 + 14});
    double y = r.y + 14;
    struct L { const char* label; TextField* f; };
    for (auto [label, f] : {L{"Your name", &full}, L{"User name", &user}, L{"Password", &pass}, L{"Repeat password", &again}, L{"Computer name", &host}}) {
      c.text(label, {r.x + 62, y, 150, 34}, t.ink);
      field(c, {r.x + 214, y, r.w - 80 - 196, 34}, *f);
      y += 48;
    }
    string p = accountProblem();
    bool begun = !full.text.empty() && (!pass.text.empty() || !again.text.empty());
    c.text(begun && !p.empty() ? p : "You need the password to log in, to unlock the screen and to change the system.", {r.x + 40, y + 10, r.w - 80, 24}, begun && !p.empty() ? t.warn : t.dim, {12.5, false, false, false, 0});
  }
  void encryption(Canvas& c, Rect r) {
    const Theme& t = theme();
    double x = r.x + 40, W = r.w - 80, y = r.y;
    auto option = [&](const char* name, const char* about, bool on, std::function<void()> f) {
      c.text(name, {x + 22, y + 10, W - 100, 22}, t.ink, {13.5, true});
      c.text(about, {x + 22, y + 31, W - 100, 20}, t.dim, {12.5});
      toggle(c, {x + W - 62, y, 42, 62}, on, f);
      y += 62;
    };
    card(c, {x, y, W, !encrypt ? 62.0 : samePhrase ? 124.0 : 218.0});
    option("Encrypt the disk", "Whoever takes the computer or its disk cannot read your files.", encrypt, [this] { encrypt = !encrypt; focusField(nullptr); });
    if (encrypt) {
      c.fill({x + 22, y, W - 44, 1}, t.hair);
      option("Use my password for the disk too", "Otherwise you choose a passphrase of its own.", samePhrase, [this] { samePhrase = !samePhrase; focusField(samePhrase ? nullptr : &phrase); });
      if (!samePhrase) for (auto [label, f] : {std::pair<const char*, TextField*>{"Passphrase", &phrase}, {"Repeat it", &phraseAgain}}) {
        c.text(label, {x + 22, y + 4, 150, 34}, t.ink);
        field(c, {x + 174, y + 4, W - 196, 34}, *f);
        y += 44;
      }
      y = r.y + (samePhrase ? 124 : 218) + 10;
      bool files = divisible() && ownFiles, kept = editor && !filesPart.empty();
      Rect b{x, y, W, 74};
      c.fill(b, Color{t.warn.r, t.warn.g, t.warn.b, 0.10}, 14);
      c.stroke(b, Color{t.warn.r, t.warn.g, t.warn.b, 0.35}, 14);
      c.text("Forget the passphrase, and everything on the disk is lost", {b.x + 22, b.y + 13, b.w - 44, 24}, t.ink, {13.5, true});
      c.text("Nobody can recover it, not even the makers of Pipit. The computer asks for it at each start.", {b.x + 22, b.y + 36, b.w - 44, 22}, t.dim, {12.5});
      y += 74;
      if (files || kept) { c.text(files ? "Your files are encrypted too. A new installation cannot reuse their partition, so copy them first." : "The partition you chose for your files stays as it is, not encrypted.", {x + 4, y + 4, W - 8, 24}, t.dim, {12.5}); y += 24; }
    }
    string p = phraseProblem();
    bool begun = samePhrase || !phrase.text.empty();
    c.text(!encrypt ? "This can only be chosen now. Without encryption the computer starts without a question." : begun ? p : "", {x, y + 10, W, 24}, encrypt ? t.warn : t.dim, {12.5, false, false, false, 0});
  }
  void review(Canvas& c, Rect r) {
    const Theme& t = theme();
    auto& at = places[place];
    auto& d = drives[at.drive];
    string where = at.mode == "disk" ? "the whole disk" : at.mode == "free" ? humanSize(at.bytes) + " of free space" : "partition " + shortName(at.arg) + ", " + humanSize(at.bytes);
    if (!everything()) where = humanSize(gigabytes(pipitSize)) + (at.mode == "disk" ? " of the disk" : " of free space") + (ownFiles ? ", and " + humanSize(roomFor() - gigabytes(pipitSize)) + " for your files" : "");
    if (editor && !filesPart.empty()) where += ", and " + shortName(filesPart) + " for your files";
    string z = zone_, kb = layout;
    std::replace(z.begin(), z.end(), '_', ' ');
    for (auto& [id, label] : keyboardLayouts) if (layout == id) kb = label;
    vector<std::pair<string, string>> rows{{"Disk", d.model + ", " + humanSize(d.bytes) + " (" + shortName(d.dev) + ")"}, {"Uses", where + (encrypt ? ", encrypted" : "")}, {"Account", trim(full.text) + " (" + user.text + ")"}, {"Computer name", host.text}, {"Keyboard", kb}, {"Time zone", z}};
    card(c, {r.x + 40, r.y, r.w - 80, 6 * 38});
    double y = r.y;
    for (auto& [k, v] : rows) {
      c.text(k, {r.x + 60, y, 140, 38}, t.dim);
      c.text(v, {r.x + 200, y, r.w - 260, 38}, t.ink, {13, false, false, false, 1});
      y += 38;
      if (&k != &rows.back().first) c.fill({r.x + 56, y - 1, r.w - 112, 1}, t.hair);
    }
    Rect b{r.x + 40, y + 16, r.w - 80, 74};
    bool harmless = at.mode == "free";
    Color k2 = harmless ? t.accent : t.warn;
    c.fill(b, Color{k2.r, k2.g, k2.b, 0.10}, 14);
    c.stroke(b, Color{k2.r, k2.g, k2.b, 0.35}, 14);
    Rect box{b.x + 20, b.y + 26, 22, 22};
    c.fill(box, sure ? k2 : t.surface, 6);
    c.stroke(box, sure ? k2 : t.dim, 6);
    if (sure) c.icon("check", box.inset(3), t.onAccent);
    c.text(harmless ? "Install beside what is already there" : at.mode == "disk" ? "Erase everything on this disk" : "Erase partition " + shortName(at.arg), {b.x + 58, b.y + 14, b.w - 74, 24}, t.ink, {14, true});
    c.text(harmless ? "The other partitions stay. A backup is still a good idea." : at.holds.empty() ? "It looks empty. Whatever is on it cannot be recovered." : "It holds " + at.holds + ". That cannot be recovered.", {b.x + 58, b.y + 37, b.w - 74, 22}, t.dim, {12.5});
    zone(c, b, [this](const Mouse&) { sure = !sure; });
  }
  int seen = -1;
  string missing;  // Wi-Fi firmware that cannot be part of Pipit
  double pageIn = 1;
  void paint(Canvas& c) override {
    const Theme& t = theme();
    c.fill({0, 0, w, h}, t.bg);
    titlebar(c, {0, 0, w, BarH});
    if (seen != int(step)) { seen = int(step); pageIn = 0; }
    pageIn = approach(pageIn, 1, 0.16);
    if (pageIn < 1) animate();
    c.beginFade();
    Rect r{40, BarH + 84, w - 80, h - BarH - 84 - 76};
    Rect mid{w / 2 - 64, BarH + 20, 128, 128};
    switch (step) {
      case Welcome:
        c.icon("perch-logo", mid, {});
        c.text(setup ? "Welcome to Pipit" : "Install Pipit", {40, mid.y + 144, w - 80, 44}, t.ink, {30, true, false, false, 0});
        if (setup) c.text("A few questions, and this computer is yours: keyboard, time zone, internet, and the account you log in with.", {w / 2 - 230, mid.y + 196, 460, 120}, t.dim, {14, false, false, true, 0});
        else c.text("This puts Pipit Linux on a disk of this computer. It takes a few minutes, and works without internet too. You can give it a whole disk, free space, or one partition beside another system.\n\nSave anything important first.",
               {w / 2 - 230, mid.y + 196, 460, 120}, t.dim, {14, false, false, true, 0});
        break;
      case Region: title(c, "Keyboard and time", "Set the keyboard before you choose a password."); region(c, r); break;
      case Internet: title(c, "Internet", setup ? "Optional. With a connection, Pipit starts up to date and with Firefox." : "Optional. With a connection, Pipit is installed up to date and with Firefox."); internet(c, r); break;
      case Disk: title(c, "Where to install", editor ? place < 0 ? "Choose the partition for Pipit. Changes are made at once and cannot be undone." : "Changes to partitions are made at once and cannot be undone." : "A whole disk, free space, or one partition. The stick you started from is not listed."); disks(c, r); break;
      case Account: title(c, "Your account", "Pipit is locked with your password."); account(c, r); break;
      case Encryption: title(c, "Encryption", "Optional. Good for laptops, and for computers that others can reach."); encryption(c, r); break;
      case Review: title(c, "Ready to install", edited ? "The partitions are already changed. Pipit itself is not on the disk yet." : "Nothing has been changed yet."); review(c, r); break;
      case Working: {
        shown = approach(shown, percent, 0.08);
        if (shown != percent) animate();
        c.icon("perch-logo", mid, {});
        c.text(setup ? "Setting up Pipit" : "Installing Pipit", {40, mid.y + 144, w - 80, 40}, t.ink, {24, true, false, false, 0});
        Rect bar{w / 2 - 200, mid.y + 210, 400, 8};
        c.fill(bar, Color{t.ink.r, t.ink.g, t.ink.b, 0.10}, 4);
        c.fill({bar.x, bar.y, std::max(8.0, bar.w * shown / 100), 8}, t.accent, 4);
        c.text(what + "…", {40, bar.y + 20, w - 80, 26}, t.dim, {13.5, false, false, false, 0});
        break;
      }
      case Done:
        c.fill({mid.x + 20, mid.y + 20, 88, 88}, rgb(0x2FB457), 44);
        c.icon("check", {mid.x + 42, mid.y + 42, 44, 44}, rgb(0xFFFFFF));
        c.text(setup ? "Pipit is ready" : "Pipit is installed", {40, mid.y + 144, w - 80, 44}, t.ink, {28, true, false, false, 0});
        c.text((setup ? string("Restart once. ") : "Restart, and take out the USB stick or disc when the screen goes dark. ") + string(encrypt ? "Enter the passphrase of the disk, then log in with your password." : "Then log in with your password.") + string(access("/run/perch-install/firefox", F_OK) ? string("\n\nFirefox is downloaded when you first open it.") : ""), {w / 2 - 220, mid.y + 196, 440, 90}, t.dim, {14, false, false, true, 0});
        break;
      case Failed:
        c.icon("info", {mid.x + 32, mid.y + 32, 64, 64}, t.warn);
        c.text(setup ? "Pipit could not be set up" : "Pipit could not be installed", {40, mid.y + 120, w - 80, 44}, t.ink, {24, true, false, false, 0});
        c.text(trouble, {w / 2 - 260, mid.y + 172, 520, 100}, t.dim, {13.5, false, false, true, 0});
        break;
    }
    c.endFade(pageIn);
    double y = h - 56;
    if (step > Welcome && step < Working) {
      button(c, {40, y, 110, 36}, "Back", [this] { previous(); });
      int pages = setup ? 3 : 6, page = setup && step == Account ? 3 : step;
      for (int i = 0; i < pages; i++) c.fill({w / 2 + 5 - pages * 9 + i * 18.0, y + 14, 8, 8}, i + 1 == page ? t.accent : Color{t.ink.r, t.ink.g, t.ink.b, 0.18}, 4);
    }
    if (step < Working) button(c, {w - 150, y, 110, 36}, step == Welcome ? "Start" : step == Review ? "Install" : setup && step == Account ? "Set Up" : step == Internet && online == Unreachable ? "Skip" : "Continue", [this] { next(); }, step == Review ? Danger : Primary, ready());
    if (step == Done && setup) button(c, {w / 2 - 70, y - 10, 140, 36}, "Restart", [] { launch({"perch-session", "--reboot"}); }, Primary);
    else if (step == Done) { button(c, {w / 2 - 130, y - 10, 124, 36}, "Later", [] { app.quit(); }); button(c, {w / 2 + 6, y - 10, 124, 36}, "Restart", [] { launch({"perch-session", "--reboot"}); }, Primary); }
    if (step == Failed) button(c, {w / 2 - 70, y - 10, 140, 36}, "Start Again", [this] { step = setup ? Account : Disk; if (!setup) findDrives(); }, Primary);
    paintSheet(c);
    dialog.paint(this, c);
  }
};
}  // namespace

int main() {
  if (!app.open("perch-install")) return 1;
  Install i;
  return app.run();
}
