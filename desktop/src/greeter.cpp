// perch-greeter: the login screen. greetd checks the password and starts the session; this only asks.
#include "login.h"
#include "screens.h"
#include <X11/cursorfont.h>
#include <cstring>
#include <pwd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

using namespace perch;

namespace {
App& app = App::get();
const char* Session = "/usr/lib/perch/start-session";

string quote(const string& s) {
  string o = "\"";
  char b[8];
  for (unsigned char ch : s) {
    if (ch == '"' || ch == '\\') { o += '\\'; o += char(ch); }
    else if (ch < 32) { snprintf(b, sizeof b, "\\u%04x", ch); o += b; }
    else o += char(ch);
  }
  return o + "\"";
}
// The value of a string member. greetd's replies are flat objects, so searching for the key is enough.
string member(const string& json, const string& key) {
  size_t p = json.find("\"" + key + "\"");
  if (p == string::npos || (p = json.find(':', p)) == string::npos || (p = json.find('"', p)) == string::npos) return "";
  string o;
  for (p++; p < json.size() && json[p] != '"'; p++) {
    if (json[p] == '\\' && p + 1 < json.size()) { p++; o += json[p] == 'n' ? '\n' : json[p]; } else o += json[p];
  }
  return o;
}

class Greeter : public LoginView {
 public:
  struct User { string name, full; bool other = false; };
  vector<User> users;
  size_t at = 0;
  int sock = -1;
  string in, pw, domain;
  static constexpr const char* People = "/var/lib/greetd/domain-users";
  enum { Idle, Asking, Starting, Cancelling } step = Idle;

  Greeter() {
    while (passwd* p = getpwent())
      if (p->pw_uid >= 1000 && p->pw_uid < 60000 && !strstr(p->pw_shell, "nologin") && !strstr(p->pw_shell, "/false"))
        users.push_back({p->pw_name, string(p->pw_gecos).substr(0, string(p->pw_gecos).find(','))});
    endpwent();
    // A computer in a domain knows only the people who have logged in here before
    domain = trim(readFile("/etc/pipit/domain"));
    if (!domain.empty()) {
      for (auto& l : split(readFile(People), '\n')) if (!l.empty()) { size_t k = l.find('\t'); users.push_back({l.substr(0, k), k == string::npos ? "" : l.substr(k + 1)}); }
      users.push_back({"", "Other User…", true});
    }
    string last = trim(readFile("/var/lib/greetd/last-user"));
    for (size_t i = 0; i < users.size(); i++) if (users[i].name == last) at = i;
    pick(at);
    fadeIn();
    show();
    grabInput();
    eachMinute(this);
  }
  void pick(size_t i) {
    at = i;
    askName = at < users.size() && users[at].other;
    if (at < users.size()) { user = users[at].name; fullName = askName ? "" : users[at].full; }
    name.set("");
    focus = askName ? &name : &password;
    password.set("");
    note = "";
  }
  void send(const string& json) {
    uint32_t n = uint32_t(json.size());
    string m((const char*)&n, 4);
    m += json;
    for (size_t o = 0; o < m.size();) {
      ssize_t k = ::send(sock, m.data() + o, m.size() - o, MSG_NOSIGNAL);
      if (k <= 0) return broken();
      o += size_t(k);
    }
  }
  void broken() { hangUp(); rejected("The login service is not answering"); }
  void hangUp() { if (sock >= 0) { app.unwatch(sock); close(sock); } sock = -1; in.clear(); step = Idle; }
  void submit(const string& p) override {
    pw = p;
    if (askName) {
      user = trim(name.text);
      if (user.empty()) { busy = false; note = "Enter your user name"; focus = &name; return; }
    }
    hangUp();
    const char* path = getenv("GREETD_SOCK");
    sockaddr_un a{};
    a.sun_family = AF_UNIX;
    if (path) strncpy(a.sun_path, path, sizeof a.sun_path - 1);
    sock = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (!path || connect(sock, (sockaddr*)&a, sizeof a)) return broken();
    app.watch(sock, [this] { receive(); });
    step = Asking;
    send("{\"type\":\"create_session\",\"username\":" + quote(user) + "}");
  }
  void receive() {
    char b[4096];
    ssize_t n = read(sock, b, sizeof b);
    if (n <= 0) return broken();
    in.append(b, size_t(n));
    while (in.size() >= 4) {
      uint32_t len;
      memcpy(&len, in.data(), 4);
      if (len > 1 << 20) return broken();
      if (in.size() < 4 + len) return;
      string m = in.substr(4, len);
      in.erase(0, 4 + len);
      reply(m);
      if (sock < 0) return;
    }
  }
  void reply(const string& m) {
    string type = member(m, "type");
    if (step == Cancelling) return hangUp();
    if (type == "auth_message") {
      string kind = member(m, "auth_message_type");
      if (kind == "secret" || kind == "visible") send("{\"type\":\"post_auth_message_response\",\"response\":" + quote(pw) + "}");
      else { note = member(m, "auth_message"); send("{\"type\":\"post_auth_message_response\"}"); }
    } else if (type == "success" && step == Asking) {
      explicit_bzero(pw.data(), pw.size());
      step = Starting;
      writeFile("/var/lib/greetd/last-user", user);
      if (askName) remember();
      send(string("{\"type\":\"start_session\",\"cmd\":[\"") + Session + "\"],\"env\":[]}");
    } else if (type == "success") fadeOut([] { app.quit(0); });  // greetd starts the session once we are gone
    else {
      bool wrong = member(m, "error_type") == "auth_error";
      rejected(wrong ? askName ? "The user name or the password is not right" : "That password is not right" : "Login is not possible: " + member(m, "description"));
      step = Cancelling;
      send("{\"type\":\"cancel_session\"}");
    }
  }
  void remember() {  // the latest ones first
    string s = user, full;
    if (passwd* p = getpwnam(user.c_str())) { s = p->pw_name; full = string(p->pw_gecos).substr(0, string(p->pw_gecos).find(',')); }
    for (auto& ch : full) if (ch == '\t' || ch == '\n') ch = ' ';
    string all = s + "\t" + full + "\n";
    int n = 1;
    for (auto& l : split(readFile(People), '\n')) if (!l.empty() && l.substr(0, l.find('\t')) != s && ++n <= 4) all += l + "\n";
    writeFile(People, all);
    writeFile("/var/lib/greetd/last-user", s);
  }
  vector<Foot> feet() override {
    vector<Foot> v{{"moon", "Sleep", [] { launch({"systemctl", "suspend"}); }}, {"refresh", "Restart", [this] { fadeOut([] { launch({"systemctl", "reboot"}); }); }},
            {"power", "Shut Down", [this] { fadeOut([] { launch({"systemctl", "poweroff"}); }); }}};
    if (!Power::canSleep()) v.erase(v.begin());
    return v;
  }
  void extra(Canvas& c, double mid, double y) override {
    if (users.size() < 2) return;
    double x = mid;
    vector<double> ws;
    for (auto& u : users) { ws.push_back(c.textWidth(u.full.empty() ? u.name : u.full, {13}) + 28); x -= ws.back() / 2; }
    for (size_t i = 0; i < users.size(); i++) {
      Rect r{x, y, ws[i], 28};
      if (i == at || hovering(r)) c.fill(r.inset(2), rgb(0xFFFFFF, i == at ? 0.26 : 0.14), 12);
      c.text(users[i].full.empty() ? users[i].name : users[i].full, r, rgb(0xFFFFFF), {13, false, false, false, 0});
      zone(c, r, [this, i](const Mouse&) { if (!busy) pick(i); });
      x += ws[i];
    }
  }
};
}  // namespace

int main() {
  if (!app.open("perch-greeter")) return 1;
  XDefineCursor(app.dpy, app.root, XCreateFontCursor(app.dpy, XC_left_ptr));
  if (const char* d = getenv("XDG_RUNTIME_DIR")) writeFile(string(d) + "/greeter-shown", "1");
  XSelectInput(app.dpy, app.root, PropertyChangeMask | StructureNotifyMask);
  Greeter g;
  ScreenFit fit;
  fit.settled = [&] { double k = app.wantedScale(); if (k != app.scale) { app.scale = k; g.cover(); } };
  fit.start();
  app.filter = [&](XEvent& e) {
    if (fit.event(e)) return true;
    if (e.type == ConfigureNotify && e.xconfigure.window == app.root) { g.cover(); return true; }
    return false;
  };
  return app.run();
}
