// Speakers and microphones: which there are, and which one is used. Settings and the control centre share this.
#pragma once
#include "perch.h"
#include <algorithm>
#include <cmath>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

namespace perch {

struct SoundDevices {
  // A place where sound comes out or goes in. Several can belong to one sound card, such as its speakers and its HDMI socket.
  struct Place { string label, detail, icon, device, port, card, profile; bool current = false; };
  vector<Place> outputs, inputs;
  double level = 0;       // of the microphone in use
  bool muted = false, ready = false;
  string card, port;      // the output in use, for its delay
  double delay = 0;       // in milliseconds
  std::function<void()> changed;

  static bool starts(const string& s, const char* p) { return s.rfind(p, 0) == 0; }
  static string after(const string& l, const char* k) { size_t a = l.find(k); return a == string::npos ? "" : trim(l.substr(a + strlen(k))); }
  static string iconFor(const string& what, bool in) {
    string l = lower(what);
    auto has = [&](std::initializer_list<const char*> w) { for (auto x : w) if (l.find(x) != string::npos) return true; return false; };
    if (has({"headphone", "headset", "earpiece"})) return "headphones";
    if (has({"hdmi", "displayport", "tv"})) return "display";
    if (has({"bluez", "bluetooth"})) return in ? "microphone" : "bluetooth";
    return in ? "microphone" : "speaker";
  }

  void read(std::function<void()> then = nullptr) {
    App::get().exec({"sh", "-c", "export LC_ALL=C; pactl info; echo =; pactl list sinks; echo =; pactl list sources; echo =; pactl list cards"}, [this, then](string o, int st) {
      take(o, st == 0);
      if (changed) changed();
      if (then) then();
    });
  }
  void take(const string& o, bool ok) {
    struct Port { string id, label; bool gone = false; double delay = 0; vector<string> profiles; };
    struct Device { string name, label, active, card; bool monitor = false, muted = false; double level = 0; vector<Port> ports; };
    struct Card { string name, label, active; vector<Port> ports; struct Profile { string id; int sinks, sources, rank; bool usable; }; vector<Profile> profiles; };
    vector<Device> dev[2];
    vector<Card> cards;
    string usual[2];
    int part = 0;
    string list;
    for (auto& l : split(o, '\n')) {
      if (l == "=") { part++; list = ""; continue; }
      if (part == 0) {
        if (starts(l, "Default Sink: ")) usual[0] = trim(l.substr(14));
        if (starts(l, "Default Source: ")) usual[1] = trim(l.substr(16));
        continue;
      }
      size_t tabs = l.find_first_not_of('\t');
      if (tabs == string::npos) continue;
      string s = trim(l);
      if (part == 3) {
        if (!tabs) { if (starts(l, "Card #")) { cards.emplace_back(); list = ""; } continue; }
        if (cards.empty()) continue;
        auto& c = cards.back();
        if (tabs == 1) {
          list = s;
          if (starts(s, "Name: ")) c.name = s.substr(6); else if (starts(s, "Active Profile: ")) c.active = s.substr(16);
        } else if (list == "Properties:" && starts(s, "device.description = ")) { c.label = s.substr(21); c.label.erase(std::remove(c.label.begin(), c.label.end(), '"'), c.label.end()); }
        else if (list == "Profiles:" && tabs == 2) {
          size_t k = s.rfind(" (sinks: ");
          if (k == string::npos) continue;
          Card::Profile p{"", 0, 0, 0, true};
          sscanf(s.c_str() + k, " (sinks: %d, sources: %d, priority: %d", &p.sinks, &p.sources, &p.rank);
          p.usable = s.find("available: no", k) == string::npos;
          size_t e = s.find(": ");
          p.id = s.substr(0, e);
          c.profiles.push_back(p);
        } else if (list == "Ports:" && tabs == 2) c.ports.push_back(portOf(s, Port{}));
        else if (list == "Ports:" && starts(s, "Part of profile(s): ") && !c.ports.empty()) for (auto& p : split(s.substr(20), ',')) c.ports.back().profiles.push_back(trim(p));
        continue;
      }
      auto& v = dev[part - 1];
      if (!tabs) { if (l.find(" #") != string::npos) { v.emplace_back(); list = ""; } continue; }
      if (v.empty()) continue;
      auto& d = v.back();
      if (tabs == 1) {
        list = s;
        if (starts(s, "Name: ")) d.name = s.substr(6);
        else if (starts(s, "Description: ")) d.label = s.substr(13);
        else if (starts(s, "Mute: ")) d.muted = s == "Mute: yes";
        else if (starts(s, "Active Port: ")) d.active = s.substr(13);
        else if (starts(s, "Monitor of Sink: ")) d.monitor = part == 2 && s != "Monitor of Sink: n/a";
        else if (starts(s, "Volume: ")) { size_t p = s.find('%'); if (p != string::npos) { size_t b = s.rfind(' ', p); if (b != string::npos) d.level = atof(s.c_str() + b) / 100; } }
      } else if (list == "Ports:" && tabs == 2) d.ports.push_back(portOf(s, Port{}));
      else if (list == "Properties:" && starts(s, "device.name = ")) { d.card = s.substr(14); d.card.erase(std::remove(d.card.begin(), d.card.end(), '"'), d.card.end()); }
    }
    ready = ok;
    outputs.clear(); inputs.clear();
    card = port = ""; delay = 0;
    for (int in = 0; in < 2; in++) {
      auto& to = in ? inputs : outputs;
      std::map<string, bool> shown;  // card and port together
      for (auto& d : dev[in]) {
        if (d.monitor || d.name == "auto_null") continue;
        bool now = d.name == usual[in];
        if (in && now) { level = d.level; muted = d.muted; }
        if (d.ports.empty()) { to.push_back({d.label, "", iconFor(d.name + d.label, in), d.name, "", d.card, "", now}); continue; }
        for (auto& p : d.ports) {
          bool active = p.id == d.active;
          shown[d.card + "\n" + p.id] = true;
          if (p.gone && !(now && active)) continue;  // nothing is plugged in there
          to.push_back({p.label, d.label, iconFor(p.label + p.id + d.name, in), d.name, p.id, d.card, "", now && active});
          if (!in && now && active) { card = d.card; port = p.id; }
        }
      }
      for (auto& c : cards) for (auto& p : c.ports) {  // sockets another profile of the card would open, such as HDMI
        bool isIn = starts(p.id, "[In]") || p.id.find("input") != string::npos || (p.id.find("output") == string::npos && lower(p.label).find("mic") != string::npos && !starts(p.id, "[Out]"));
        if (!in && p.id == port && c.name == card) delay = p.delay;
        if (isIn != bool(in) || p.gone || shown[c.name + "\n" + p.id]) continue;
        const Card::Profile* best = nullptr;
        auto worth = [&](const Card::Profile& q) { return (q.sinks && q.sources ? 100000 : 0) + q.rank; };
        for (auto& q : c.profiles) if (q.usable && (in ? q.sources : q.sinks) && std::find(p.profiles.begin(), p.profiles.end(), q.id) != p.profiles.end() && (!best || worth(q) > worth(*best))) best = &q;
        if (best) to.push_back({p.label, c.label, iconFor(p.label + p.id + c.name, in), "", p.id, c.name, best->id, false});
      }
    }
  }
  void use(const Place& p, bool in) {
    for (auto& q : in ? inputs : outputs) q.current = &q == &p || (q.device == p.device && q.port == p.port && q.card == p.card && q.profile == p.profile);
    const string kind = in ? "source" : "sink";
    vector<string> v;
    if (p.profile.empty()) {
      v = {"sh", "-c", "[ -z \"$2\" ] || pactl set-" + kind + "-port \"$1\" \"$2\"; pactl set-default-" + kind + " \"$1\"", "sh", p.device, p.port};
    } else {  // its device appears a moment after the card was told
      string key = p.card.substr(p.card.find('.') + 1);
      v = {"sh", "-c", "pactl set-card-profile \"$1\" \"$2\" || exit 1; for i in 1 2 3 4 5 6 7 8 9 10; do sleep 0.2; d=$(pactl list short " + kind + "s | cut -f2 | grep -F \"$3\" | grep -v '\\.monitor$' | head -1); [ -z \"$d\" ] || break; done; "
           "[ -n \"$d\" ] || exit 1; pactl set-" + kind + "-port \"$d\" \"$4\" 2>/dev/null; pactl set-default-" + kind + " \"$d\"", "sh", p.card, p.profile, key, p.port};
    }
    App::get().exec(v, [this](string, int) { read(); });
  }
  void setLevel(double v, bool off) {
    level = v; muted = off;
    App::get().exec({"pactl", "set-source-volume", "@DEFAULT_SOURCE@", std::to_string(int(std::lround(std::clamp(v, 0.0, 1.0) * 100))) + "%"});
    App::get().exec({"pactl", "set-source-mute", "@DEFAULT_SOURCE@", off ? "1" : "0"});
  }
  // Players hold the picture back by what the sound system says the sound still takes. Some hardware takes longer than it admits.
  void setDelay(double ms) {
    delay = ms;
    if (!port.empty()) App::get().exec({"pactl", "set-port-latency-offset", card, port, std::to_string(long(ms * 1000))});
  }

 private:
  template <class Port> static Port portOf(const string& s, Port p) {  // "analog-output: Speakers (type: Speaker, priority: 100, latency offset: 0 usec, availability unknown)"
    size_t k = s.rfind(" (type: ");
    if (k == string::npos) k = s.rfind(" (priority: ");
    size_t e = s.find(": ");
    if (starts(s, "[")) { size_t b = s.find("] "); if (b != string::npos) e = s.find(": ", b); }
    if (e == string::npos) return p;
    p.id = s.substr(0, e);
    p.label = s.substr(e + 2, k == string::npos ? k : k - e - 2);
    if (k != string::npos) {
      p.gone = s.find("not available", k) != string::npos;
      size_t d = s.find("latency offset: ", k);
      if (d != string::npos) p.delay = atof(s.c_str() + d + 16) / 1000;
    }
    return p;
  }
};

// How loud the microphone hears it at the moment, while somebody looks
struct Meter {
  double now = 0;
  std::function<void()> changed;
  void start() {
    if (pid) return;
    int p[2];
    if (pipe2(p, O_CLOEXEC | O_NONBLOCK)) return;
    pid = fork();
    if (!pid) {
      int nul = open("/dev/null", O_RDWR);
      dup2(nul, 0); dup2(p[1], 1); dup2(nul, 2);
      execlp("parec", "parec", "-d", "@DEFAULT_SOURCE@", "--raw", "--format=s16le", "--rate=8000", "--channels=1", "--latency-msec=60", "--client-name=Settings", nullptr);
      _exit(127);
    }
    close(p[1]);
    fd = p[0];
    App::get().watch(fd, [this] {
      short b[2048];
      ssize_t n = read(fd, b, sizeof b);
      if (n <= 0) { stop(); return; }
      double most = 0;
      for (ssize_t i = 0; i < n / 2; i++) most = std::max(most, std::abs(b[i] / 32768.0));
      now = std::max(most > 0 ? std::clamp(1 + std::log10(most) / 2.5, 0.0, 1.0) : 0.0, now - 0.08);
      if (changed) changed();
    });
  }
  void stop() {
    if (fd >= 0) { App::get().unwatch(fd); close(fd); }
    if (pid > 0) { kill(pid, SIGTERM); waitpid(pid, nullptr, 0); }
    fd = -1; pid = 0; now = 0;
  }
  ~Meter() { stop(); }
 private:
  int fd = -1;
  pid_t pid = 0;
};

}  // namespace perch
