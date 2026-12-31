// The Users page of Settings: accounts of this computer, and joining a domain (Active Directory).
#pragma once
#include "dialog.h"
#include <cstring>
#include <grp.h>
#include <pwd.h>
#include <unistd.h>

namespace perch {

class UserPage {
 public:
  using Admin = std::function<void(vector<string>, const string&, const string&, std::function<void(string, int)>)>;  // task, reason, input, then
  UserPage(View* v, Dialog* d, Admin a) : view(v), dialog(d), admin(std::move(a)) {
    for (auto f : {&full, &user, &oldPass, &pass, &again, &domain, &joiner, &joinPass}) { f->onChange = [this] { note = ""; }; f->onEnter = [this] { save(); }; }
    for (auto f : {&oldPass, &pass, &again, &joinPass}) f->secret = true;
    full.onChange = [this] { note = ""; if (mode == New && !typed) user.set(suggest(full.text)); };
    user.onChange = [this] { note = ""; typed = !user.text.empty(); };
    full.placeholder = "Such as Anna Berg";
    domain.placeholder = "Such as company.example";
    joiner.placeholder = "An account that may add computers";
  }
  bool hasPass = false;
  void opened() { mode = List; note = ""; scroll = 0; view->focusField(nullptr); read(); }
  void read() {
    people.clear();
    vector<string> admins;
    if (group* g = getgrnam("sudo")) for (char** m = g->gr_mem; *m; m++) admins.push_back(*m);
    uid_t me = getuid();
    auto take = [&](passwd* p) {
      string n = p->pw_name;
      people.push_back({n, string(p->pw_gecos).substr(0, string(p->pw_gecos).find(',')), p->pw_dir, std::find(admins.begin(), admins.end(), n) != admins.end(), p->pw_uid == me, true});
    };
    bool found = false;
    for (auto& l : split(readFile("/etc/passwd"), '\n')) {  // the accounts of this computer only, not a whole domain
      auto f = split(l, ':');
      if (f.size() < 7) continue;
      unsigned id = unsigned(atol(f[2].c_str()));
      if (id < 1000 || id >= 60000 || f[6].find("nologin") != string::npos || f[6].find("/false") != string::npos) continue;
      if (passwd* p = getpwnam(f[0].c_str())) { take(p); found |= p->pw_uid == me; }
    }
    if (!found) if (passwd* p = getpwuid(me)) { take(p); people.back().local = false; }
    std::stable_sort(people.begin(), people.end(), [](auto& a, auto& b) { return a.me != b.me ? a.me : lower(a.shown()) < lower(b.shown()); });
    joined = trim(readFile("/etc/pipit/domain"));
    hasPassword([this](bool yes) { hasPass = yes; view->redraw(); });
    view->redraw();
  }
  void paint(Canvas& c, Rect r) {
    Rect foot{r.x, r.y + r.h - 38, r.w, 38}, body = r;
    if (mode != List) body.h -= 48;
    c.clip(body);
    double y = body.y - scroll, end = mode == List ? list(c, {r.x, y, r.w - 12, 0}) : mode == Join ? joinForm(c, {r.x, y, r.w - 12, 0}) : form(c, {r.x, y, r.w - 12, 0});
    c.unclip();
    view->scrollbar(c, body, scroll, end - y + 6);
    if (mode == List) return;
    const Theme& t = theme();
    double x = r.x + r.w;
    view->button(c, {x -= 96, foot.y + 2, 96, 34}, busy ? "Working…" : mode == New ? "Add" : mode == Join ? "Join" : "Save", [this] { save(); }, View::Primary, !busy);
    view->button(c, {x -= 92, foot.y + 2, 84, 34}, "Cancel", [this] { opened(); }, View::Plain, !busy);
    if (mode == Edit && !who.me) view->button(c, {x -= 100, foot.y + 2, 92, 34}, "Delete…", [this] { remove(); }, View::Danger, !busy);
    c.text(note, {foot.x + 4, foot.y, x - foot.x - 14, 38}, bad ? t.warn : t.dim, {12.5, false, false, c.textWidth(note, {12.5}) > x - foot.x - 14});
  }
  bool key(const Key& k) {
    if (mode == List) return false;
    if (k.sym == XK_Tab || k.sym == XK_ISO_Left_Tab) {
      vector<TextField*> f = fieldsNow();
      auto i = std::find(f.begin(), f.end(), view->focus);
      int n = int(f.size()), at = i == f.end() ? -1 : int(i - f.begin());
      if (!n) return true;
      TextField* to = f[size_t(at < 0 ? 0 : (at + (k.sym == XK_Tab && !k.shift ? 1 : n - 1)) % n)];
      view->focusField(to);
      to->anchor = 0; to->cursor = to->text.size();
      return true;
    }
    if (k.sym == XK_Escape && !busy) { opened(); return true; }
    return false;
  }

 private:
  struct Person { string name, full, home; bool admin = false, me = false, local = true; string shown() const { return full.empty() ? name : full; } };
  View* view;
  Dialog* dialog;
  Admin admin;
  vector<Person> people;
  Person who;
  string joined, note;
  enum Mode { List, New, Edit, Join } mode = List;
  bool bad = false, busy = false, typed = false, makeAdmin = false, domainAdmins = true;
  double scroll = 0;
  int follow = 0;
  TextField full, user, oldPass, pass, again, domain, joiner, joinPass;
  static constexpr double R = 46;

  void say(const string& s, bool wrong = true) { note = s; bad = wrong; view->redraw(); }
  static string suggest(const string& s) {
    string o;
    for (char ch : lower(split(trim(s) + " ", ' ')[0])) if (isalnum((unsigned char)ch) && ch > 0) o += ch;
    while (!o.empty() && isdigit((unsigned char)o[0])) o.erase(0, 1);
    return o.substr(0, 24);
  }
  int adminCount() const { int n = 0; for (auto& p : people) n += p.admin; return n; }
  vector<TextField*> fieldsNow() {
    if (mode == Join) return {&domain, &joiner, &joinPass};
    if (mode == New) return {&full, &user, &pass, &again};
    vector<TextField*> f;
    if (who.local) f.push_back(&full);
    if (who.me && hasPass) f.push_back(&oldPass);
    f.push_back(&pass); f.push_back(&again);
    return f;
  }
  void go(Mode m) {
    mode = m; note = ""; scroll = 0; typed = false;
    for (auto f : {&full, &user, &oldPass, &pass, &again, &domain, &joiner, &joinPass}) f->set("");
    pass.placeholder = m == New ? "At least 6 characters" : "Leave empty to keep the present one";
    again.placeholder = "";
    makeAdmin = m == Edit && who.admin;
    if (m == Edit) full.set(who.full);
    view->focusField(m == New ? &full : m == Join ? &domain : nullptr);
    view->redraw();
  }

  void card(Canvas& c, Rect r) { const Theme& t = theme(); c.fill(r, t.dark ? t.raised : t.surface, 14); c.stroke(r, t.hair, 14); }
  double heading(Canvas& c, double x, double y, const string& s) { c.text(s, {x + 4, y, 400, 24}, theme().ink, {13, true}); return y + 30; }
  void face(Canvas& c, Rect a, const Person& p) {
    static const unsigned tones[] = {0x1668E3, 0x0B8F87, 0x7B4DE0, 0xD93A74, 0xC96A06, 0x1E9E57};
    unsigned h = 7;
    for (unsigned char ch : p.name) h = h * 31 + ch;
    Color k = rgb(tones[h % 6]);
    c.gradient(a, a.w / 2, mix(k, rgb(0xFFFFFF), 0.3), k);
    string s = p.shown(), first = s.substr(0, nextChar(s, 0));
    if (first.size() == 1) first[0] = char(toupper(first[0]));
    c.text(first, a, rgb(0xFFFFFF), {a.w * 0.46, true, false, false, 0});
  }
  double list(Canvas& c, Rect r) {
    const Theme& t = theme();
    heading(c, r.x, r.y, "People on this computer");
    view->button(c, {r.x + r.w - 124, r.y, 124, 27}, "Add Person…", [this] { go(New); });
    double y = r.y + 34;
    card(c, {r.x, y, r.w, double(people.size()) * 60});
    for (size_t i = 0; i < people.size(); i++, y += 60) {
      auto& p = people[i];
      face(c, {r.x + 14, y + 11, 38, 38}, p);
      c.text(p.shown() + (p.me ? " (you)" : ""), {r.x + 66, y + 11, r.w - 180, 20}, t.ink, {13.5, true});
      c.text(p.name + ", " + (p.admin ? "administrator" : p.local ? "standard account" : "from the domain"), {r.x + 66, y + 31, r.w - 180, 18}, t.dim, {12});
      view->button(c, {r.x + r.w - 92, y + 14, 78, 32}, "Edit", [this, p] { who = p; go(Edit); });
      if (i + 1 < people.size()) c.fill({r.x + 66, y + 59, r.w - 82, 1}, t.hair);
    }
    c.text("Administrators can install software and change the system, with their password.", {r.x + 4, y + 4, r.w, 22}, t.dim, {12});
    y = heading(c, r.x, y + 42, "Domain");
    card(c, {r.x, y, r.w, 64});
    c.icon("wired", {r.x + 18, y + 20, 24, 24}, joined.empty() ? t.dim : t.accent);
    c.text(joined.empty() ? "Not part of a domain" : "Member of " + joined, {r.x + 60, y + 12, r.w - 180, 20}, t.ink, {13.5, true});
    c.text(joined.empty() ? "Log in with an account of a company or school (Active Directory)" : "To log in, choose “Other User” on the login screen", {r.x + 60, y + 33, r.w - 170, 18}, t.dim, {12});
    if (joined.empty()) view->button(c, {r.x + r.w - 92, y + 16, 78, 32}, "Join…", [this] { go(Join); });
    else view->button(c, {r.x + r.w - 92, y + 16, 78, 32}, "Leave…", [this] {
      dialog->ask(view, "Leave " + joined + "?", "Nobody can log in with a domain account any more. Their files stay on this computer.", {{"Cancel", nullptr}, {"Leave", [this] {
        admin({"domain-leave"}, "Leave the domain", "", [this](string o, int st) { read(); say(st ? last(o) : "This computer has left the domain", st); });
      }, View::Danger}});
    });
    y += 72;
    if (!note.empty()) { c.text(note, {r.x + 4, y, r.w - 8, 40}, bad ? t.warn : t.dim, {12.5, false, false, true}); y += 40; }
    return y;
  }
  double row(Canvas& c, Rect r, double y, const char* label, TextField& f, bool end = false) {
    c.text(label, {r.x + 16, y, 160, R}, theme().ink);
    view->field(c, {r.x + 180, y + 7, r.w - 196, 32}, f);
    if (!end) c.fill({r.x + 16, y + R - 1, r.w - 32, 1}, theme().hair);
    return y + R;
  }
  double form(Canvas& c, Rect r) {
    const Theme& t = theme();
    double y = r.y;
    if (mode == Edit) {
      face(c, {r.x + 4, y, 56, 56}, who);
      c.text(who.shown(), {r.x + 76, y + 6, r.w - 80, 26}, t.ink, {17, true});
      c.text(who.name + ", files in " + who.home, {r.x + 76, y + 31, r.w - 80, 20}, t.dim, {12.5});
      y += 72;
    } else y = heading(c, r.x, y, "New person");
    if (mode == New || who.local) {
      card(c, {r.x, y, r.w, R * (mode == New ? 2 : 1)});
      y = row(c, r, y, "Name", full, mode == Edit);
      if (mode == New) y = row(c, r, y, "User name", user, true);
      y += 16;
    }
    bool ask = mode == Edit && who.me && hasPass;
    if (mode == Edit) y = heading(c, r.x, y, who.me && !hasPass ? "Set a password" : "Change the password");
    card(c, {r.x, y, r.w, R * (ask ? 3 : 2)});
    if (ask) y = row(c, r, y, "Current password", oldPass);
    y = row(c, r, y, mode == New ? "Password" : "New password", pass);
    y = row(c, r, y, "Repeat it", again, true) + 16;
    if (mode == New || who.local) {
      bool only = mode == Edit && who.admin && adminCount() < 2;
      card(c, {r.x, y, r.w, 62});
      c.text("Administrator", {r.x + 16, y + 9, r.w - 90, 22}, t.ink);
      c.text(only ? "The only one, so this has to stay on." : "May install software and change the system.", {r.x + 16, y + 31, r.w - 90, 20}, t.dim, {12});
      view->toggle(c, {r.x + r.w - 58, y, 42, 62}, makeAdmin, [this, only] { if (!only) makeAdmin = !makeAdmin; });
      y += 72;
    }
    if (liveSession()) { c.text("This is a live session: accounts and passwords are forgotten at shutdown. Install Pipit to keep them.", {r.x + 4, y, r.w - 8, 40}, t.dim, {12.5, false, false, true}); y += 40; }
    return y;
  }
  double joinForm(Canvas& c, Rect r) {
    const Theme& t = theme();
    double y = heading(c, r.x, r.y, "Join a domain");
    card(c, {r.x, y, r.w, R * 3});
    y = row(c, r, y, "Domain", domain);
    y = row(c, r, y, "Account", joiner);
    y = row(c, r, y, "Password", joinPass, true) + 16;
    card(c, {r.x, y, r.w, 62});
    c.text("Domain administrators may change this computer", {r.x + 16, y + 9, r.w - 90, 22}, t.ink);
    c.text("Members of “Domain Admins” become administrators here.", {r.x + 16, y + 31, r.w - 90, 20}, t.dim, {12});
    view->toggle(c, {r.x + r.w - 58, y, 42, 62}, domainAdmins, [this] { domainAdmins = !domainAdmins; });
    y += 74;
    c.text("The first time, this downloads the programs for it (about 20 MB). The computer has to use the DNS server of the domain, see Network. Its clock must be right.", {r.x + 4, y, r.w - 8, 56}, t.dim, {12.5, false, false, true});
    return y + 56;
  }

  static string last(const string& o) {  // the last thing the helper said
    string s;
    for (auto& l : split(o, '\n')) if (!trim(l).empty()) s = trim(l);
    if (s.find("askpass") != string::npos || s.find("password is required") != string::npos || s.find("no password was provided") != string::npos || s.find("incorrect password") != string::npos) return "";
    if (s.find("sudoers") != string::npos || s.find("may not run sudo") != string::npos) return "Only an administrator can do this";
    return s.empty() ? "That did not work" : s;
  }
  bool good(bool needed) {
    if (pass.text.empty() && again.text.empty() && !needed) return true;
    if (pass.text.size() < 6) { say("Use at least 6 characters for the password"); return false; }
    if (pass.text != again.text) { say("The two passwords are different"); return false; }
    return true;
  }
  void save() {
    if (busy) return;
    note = "";
    if (mode == Join) return join();
    string name = trim(full.text);
    if (name.find_first_of(":,=\\") != string::npos) return say("The name cannot contain : , = or \\");
    if (mode == New) {
      if (name.empty()) return say("Enter a name");
      string u = trim(user.text);
      bool ok = !u.empty() && u.size() <= 31 && islower((unsigned char)u[0]);
      for (char ch : u) ok &= islower((unsigned char)ch) || isdigit((unsigned char)ch) || ch == '-' || ch == '_';
      if (!ok) return say("The user name starts with a letter and uses only a–z, 0–9, - and _");
      if (getpwnam(u.c_str()) || getgrnam(u.c_str())) return say("“" + u + "” is already used. Choose another user name");
      if (!good(true)) return;
      busy = true;
      admin({"user-add", u, makeAdmin ? "admin" : "standard"}, "Add " + name, name + "\n" + pass.text + "\n", [this, name](string o, int st) {
        busy = false;
        if (st) return say(last(o));
        opened();
        say(name + " can log in now", false);
      });
      view->redraw();
      return;
    }
    // One after the other: the own password needs no administrator, the rest does
    if (!good(false)) return;
    bool other = who.local && (name != who.full || makeAdmin != who.admin || (!who.me && !pass.text.empty()));
    if (who.me && !pass.text.empty()) return own([this, other, name] { if (other) rest(name, false); else { opened(); say("Your password is changed", false); } });
    if (!other) return opened();
    rest(name, !pass.text.empty());
  }
  void rest(const string& name, bool password) {
    busy = true;
    string in = name + "\n" + (password ? pass.text : "") + "\n";
    admin({"user-set", who.name, makeAdmin ? "admin" : "standard"}, "Change " + who.shown(), in, [this](string o, int st) {
      busy = false;
      if (st) return say(last(o));
      opened();
      say("Saved", false);
    });
    view->redraw();
  }
  // passwd does the work, and with it the system's own rules. The words travel over a pipe, never on a command line.
  void own(std::function<void()> then) {
    if (hasPass && oldPass.text.empty()) return say("Enter your current password");
    busy = true;
    string in = (hasPass ? oldPass.text + "\n" : "") + pass.text + "\n" + again.text + "\n";
    App::get().exec({"env", "LC_ALL=C", "passwd"}, [this, then](string o, int st) {
      busy = false;
      if (!st) { hasPass = true; then(); return; }
      string l = lower(o);
      say(l.find("authentication") != string::npos ? "The current password is not right" : l.find("unchanged") != string::npos || l.find("same") != string::npos ? "The new password is the same as the old one"
          : l.find("simple") != string::npos || l.find("similar") != string::npos || l.find("palindrome") != string::npos || l.find("bad password") != string::npos ? "That password is too easy to guess" : "The password was not changed");
    }, in);
    view->redraw();
  }
  void remove() {
    if (who.admin && adminCount() < 2) return say("This is the only administrator");
    auto go = [this](const string& how) {
      busy = true;
      admin({"user-delete", who.name, how}, "Delete " + who.shown(), "", [this](string o, int st) { busy = false; if (st) return say(last(o)); opened(); say("The account is deleted", false); });
    };
    dialog->ask(view, "Delete the account of " + who.shown() + "?", "Keep the files in " + who.home + ", or delete them too? Deleted files cannot be brought back.",
                {{"Cancel", nullptr}, {"Keep Files", [go] { go("keep"); }}, {"Delete All", [go] { go("erase"); }, View::Danger}});
  }
  void join() {
    string d = lower(trim(domain.text)), u = trim(joiner.text);
    bool ok = d.find('.') != string::npos;
    for (char ch : d) ok &= isalnum((unsigned char)ch) || ch == '.' || ch == '-';
    if (!ok) return say("Enter the full name of the domain, such as company.example");
    if (u.empty() || joinPass.text.empty()) return say("Enter an account of the domain and its password");
    if (u.find_first_of(" \t/:'\"") != string::npos || u[0] == '-') return say("That account name is not valid");
    busy = true;
    say("Looking for " + d + "…", false);
    follow = App::get().timer(400, [this] { string s = trim(readFile("/run/perch-domain/status")); if (busy && s.find(' ') != string::npos) say(s.substr(s.find(' ') + 1, s.find('\t') - s.find(' ') - 1) + "…", false); }, true);
    admin({"domain-join", d, u, domainAdmins ? "admins" : "none"}, "Join " + d, joinPass.text + "\n", [this, d](string o, int st) {
      App::get().cancel(follow);
      busy = false;
      if (st) return say(last(o));
      opened();
      say("This computer is a member of " + d + " now", false);
    });
  }
};

}  // namespace perch
