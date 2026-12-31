// WireGuard tunnels: the .conf files everyone uses, and what NetworkManager keeps of them.
#pragma once
#include "perch.h"
#include <algorithm>
#include <arpa/inet.h>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>
#include <systemd/sd-bus.h>
#include <unistd.h>

namespace perch {

// Words between commas or spaces
inline vector<string> words(const string& s) {
  vector<string> v;
  string w;
  for (char c : s + ",") if (c == ',' || c == ' ' || c == ';' || c == '\t') { if (!w.empty()) v.push_back(w); w = ""; } else w += c;
  return v;
}
inline string joined(const vector<string>& v, const char* sep = ", ") { string s; for (auto& w : v) s += (s.empty() ? "" : sep) + w; return s; }
inline int family(const string& a) {  // 4, 6, or 0 if it is no address
  unsigned char b[16];
  return inet_pton(AF_INET, a.c_str(), b) == 1 ? 4 : inet_pton(AF_INET6, a.c_str(), b) == 1 ? 6 : 0;
}
inline bool digits(const string& s) { return !s.empty() && s.size() < 6 && s.find_first_not_of("0123456789") == string::npos; }
// "10.0.0.2/24"; the length may be missing
inline int network(const string& a) {
  size_t k = a.find('/');
  int f = family(a.substr(0, k));
  if (!f || k == string::npos) return f;
  string n = a.substr(k + 1);
  return digits(n) && atoi(n.c_str()) <= (f == 4 ? 32 : 128) ? f : 0;
}
// 24 or 255.255.255.0, as a length; -1 if it is neither
inline int maskLength(const string& s) {
  if (digits(s)) return atoi(s.c_str()) <= 32 ? atoi(s.c_str()) : -1;
  in_addr a;
  if (inet_pton(AF_INET, s.c_str(), &a) != 1) return -1;
  unsigned m = ntohl(a.s_addr);
  int n = __builtin_popcount(m);
  return n == 0 ? (m ? -1 : 0) : m == ~0u << (32 - n) ? n : -1;
}
inline string maskText(int n) {
  in_addr a{htonl(n <= 0 ? 0 : ~0u << (32 - std::min(n, 32)))};
  char b[32];
  return inet_ntop(AF_INET, &a, b, sizeof b) ? b : "";
}

struct Tunnel {
  struct Peer { string key, shared, endpoint, allowed, keepalive; };
  string name, key, address, dns, port, mtu;
  vector<Peer> peers;
  bool dropped = false;  // the file held commands or other things that Pipit leaves out

  static bool goodKey(const string& k) {
    if (k.size() != 44 || k[43] != '=') return false;
    for (size_t i = 0; i < 43; i++) if (!isalnum((unsigned char)k[i]) && k[i] != '+' && k[i] != '/') return false;
    return true;
  }
  // The name is also the name of the network device
  static string goodName(const string& s) {
    string n;
    for (char c : trim(s)) if (n.size() < 15) n += isalnum((unsigned char)c) || c == '-' || c == '_' ? c : '-';
    return n;
  }
  static Tunnel parse(const string& text) {
    Tunnel t;
    int part = 0;
    auto more = [](string& to, const string& v) { to += (to.empty() ? "" : ", ") + v; };
    for (auto line : split(text, '\n')) {
      line = trim(line.substr(0, line.find('#')));
      if (line.empty()) continue;
      string l = lower(line);
      if (l[0] == '[') { part = l == "[interface]" ? 1 : l == "[peer]" ? 2 : 0; if (part == 2) t.peers.emplace_back(); continue; }
      size_t e = line.find('=');
      if (e == string::npos || !part) continue;
      string k = trim(l.substr(0, e)), v = trim(line.substr(e + 1));
      if (part == 1) {
        if (k == "privatekey") t.key = v; else if (k == "address") more(t.address, v); else if (k == "dns") more(t.dns, v);
        else if (k == "listenport") t.port = v; else if (k == "mtu") t.mtu = v; else t.dropped = true;
      } else {
        auto& p = t.peers.back();
        if (k == "publickey") p.key = v; else if (k == "presharedkey") p.shared = v; else if (k == "endpoint") p.endpoint = v;
        else if (k == "allowedips") more(p.allowed, v); else if (k == "persistentkeepalive") p.keepalive = v == "off" ? "" : v; else t.dropped = true;
      }
    }
    return t;
  }
  // What is wrong with it, in words; empty if nothing is
  string problem() const {
    if (goodName(name).empty()) return "Give the tunnel a name";
    if (!goodKey(key)) return key.empty() ? "The private key is missing" : "The private key is not valid";
    if (words(address).empty()) return "The address is missing";
    for (auto& a : words(address)) if (!network(a)) return a + " is not an address";
    for (auto& a : words(dns)) if (!family(a) && a.find('.') == string::npos && a.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-") != string::npos) return a + " is not a DNS server";
    if (!port.empty() && (!digits(port) || atoi(port.c_str()) > 65535)) return "The listening port is not valid";
    if (!mtu.empty() && (!digits(mtu) || atoi(mtu.c_str()) < 576 || atoi(mtu.c_str()) > 65535)) return "The MTU is not valid";
    if (peers.empty()) return "Add a peer: the server to connect to";
    for (auto& p : peers) {
      if (!goodKey(p.key)) return p.key.empty() ? "The peer's public key is missing" : "The peer's public key is not valid";
      if (!p.shared.empty() && !goodKey(p.shared)) return "The preshared key is not valid";
      size_t c = p.endpoint.rfind(':');
      if (!p.endpoint.empty() && (c == string::npos || c == 0 || !digits(p.endpoint.substr(c + 1)) || p.endpoint.find_first_of(" \t") != string::npos)) return "The endpoint needs a port, such as vpn.example.com:51820";
      if (words(p.allowed).empty()) return "Say which addresses go through the tunnel. 0.0.0.0/0, ::/0 means everything";
      for (auto& a : words(p.allowed)) if (!network(a)) return a + " is not a network";
      if (!p.keepalive.empty() && (!digits(p.keepalive) || atoi(p.keepalive.c_str()) > 65535)) return "The keepalive is not a number of seconds";
    }
    return "";
  }
  bool everything() const { for (auto& p : peers) for (auto& a : words(p.allowed)) if (a.size() > 2 && a.substr(a.size() - 2) == "/0") return true; return false; }
  string conf() const {
    string s = "[Interface]\nPrivateKey = " + key + "\nAddress = " + joined(words(address)) + "\n";
    if (!words(dns).empty()) s += "DNS = " + joined(words(dns)) + "\n";
    if (!port.empty()) s += "ListenPort = " + port + "\n";
    if (!mtu.empty()) s += "MTU = " + mtu + "\n";
    for (auto& p : peers) {
      s += "\n[Peer]\nPublicKey = " + p.key + "\n";
      if (!p.shared.empty()) s += "PresharedKey = " + p.shared + "\n";
      s += "AllowedIPs = " + joined(words(p.allowed)) + "\n";
      if (!p.endpoint.empty()) s += "Endpoint = " + p.endpoint + "\n";
      if (!p.keepalive.empty()) s += "PersistentKeepalive = " + p.keepalive + "\n";
    }
    return s;
  }

  // nmcli shows neither the peers nor their keys, so these come from NetworkManager over the system bus
  bool readPeers(const string& uuid) {
    sd_bus* bus = nullptr;
    if (sd_bus_open_system(&bus) < 0) return false;
    sd_bus_set_method_call_timeout(bus, 5000000);
    const char *nm = "org.freedesktop.NetworkManager", *path = nullptr;
    sd_bus_message *found = nullptr, *open = nullptr, *secret = nullptr;
    bool ok = sd_bus_call_method(bus, nm, "/org/freedesktop/NetworkManager/Settings", "org.freedesktop.NetworkManager.Settings", "GetConnectionByUuid", nullptr, &found, "s", uuid.c_str()) >= 0 && sd_bus_message_read(found, "o", &path) >= 0
      && sd_bus_call_method(bus, nm, path, "org.freedesktop.NetworkManager.Settings.Connection", "GetSettings", nullptr, &open, "") >= 0
      && sd_bus_call_method(bus, nm, path, "org.freedesktop.NetworkManager.Settings.Connection", "GetSecrets", nullptr, &secret, "s", "wireguard") >= 0;
    if (ok) { peers.clear(); take(open, false); take(secret, true); }
    for (auto m : {found, open, secret}) sd_bus_message_unref(m);
    sd_bus_flush_close_unref(bus);
    return ok;
  }

 private:
  static bool isType(sd_bus_message* m, const char* sig) { const char* c = nullptr; char t = 0; return sd_bus_message_peek_type(m, &t, &c) > 0 && t == 'v' && c && !strcmp(c, sig); }
  static string text(sd_bus_message* m) { const char* s = ""; sd_bus_message_read(m, "v", "s", &s); return s; }
  static string number(sd_bus_message* m) { unsigned n = 0; sd_bus_message_read(m, "v", "u", &n); return n ? std::to_string(n) : ""; }
  void take(sd_bus_message* m, bool secret) {  // a{sa{sv}}
    if (sd_bus_message_enter_container(m, 'a', "{sa{sv}}") < 0) return;
    while (sd_bus_message_enter_container(m, 'e', "sa{sv}") > 0) {
      const char* group = "";
      sd_bus_message_read(m, "s", &group);
      if (strcmp(group, "wireguard")) sd_bus_message_skip(m, "a{sv}");
      else {
        sd_bus_message_enter_container(m, 'a', "{sv}");
        while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
          const char* k = "";
          sd_bus_message_read(m, "s", &k);
          if (!strcmp(k, "private-key") && isType(m, "s")) { if (secret) key = text(m); else sd_bus_message_skip(m, "v"); }
          else if (!strcmp(k, "peers") && isType(m, "aa{sv}")) takePeers(m, secret);
          else sd_bus_message_skip(m, "v");
          sd_bus_message_exit_container(m);
        }
        sd_bus_message_exit_container(m);
      }
      sd_bus_message_exit_container(m);
    }
    sd_bus_message_exit_container(m);
  }
  void takePeers(sd_bus_message* m, bool secret) {
    sd_bus_message_enter_container(m, 'v', "aa{sv}");
    sd_bus_message_enter_container(m, 'a', "a{sv}");
    while (sd_bus_message_enter_container(m, 'a', "{sv}") > 0) {
      Peer p;
      while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
        const char* k = "";
        sd_bus_message_read(m, "s", &k);
        if (!strcmp(k, "public-key") && isType(m, "s")) p.key = text(m);
        else if (!strcmp(k, "preshared-key") && isType(m, "s")) p.shared = text(m);
        else if (!strcmp(k, "endpoint") && isType(m, "s")) p.endpoint = text(m);
        else if (!strcmp(k, "persistent-keepalive") && isType(m, "u")) p.keepalive = number(m);
        else if (!strcmp(k, "allowed-ips") && isType(m, "as")) {
          char** l = nullptr;
          sd_bus_message_enter_container(m, 'v', "as");
          sd_bus_message_read_strv(m, &l);
          sd_bus_message_exit_container(m);
          vector<string> v;
          for (char** i = l; i && *i; i++) { v.push_back(*i); free(*i); }
          free(l);
          p.allowed = joined(v);
        } else sd_bus_message_skip(m, "v");
        sd_bus_message_exit_container(m);
      }
      sd_bus_message_exit_container(m);
      if (!secret) peers.push_back(p);
      else for (auto& q : peers) if (q.key == p.key) q.shared = p.shared;
    }
    sd_bus_message_exit_container(m);
    sd_bus_message_exit_container(m);
  }
};

// Keeps a tunnel with NetworkManager, in place of the one called old if there is one. done("") means it worked.
// The keys travel in a file that only this user can read, never on a command line.
inline void keepTunnel(const Tunnel& t, const string& old, bool automatic, bool on, std::function<void(string)> done) {
  const char* run = getenv("XDG_RUNTIME_DIR");
  string dir = string(run && *run ? run : "/tmp") + "/perch-tunnel-XXXXXX", name = Tunnel::goodName(t.name), file;
  if (!mkdtemp(dir.data())) return done("The tunnel could not be saved");
  file = dir + "/" + name + ".conf";
  mode_t was = umask(077);
  bool ok = writeFile(file, t.conf());
  umask(was);
  if (!ok) { rmdir(dir.c_str()); return done("The tunnel could not be saved"); }
  App::get().exec({"env", "LC_ALL=C", "nmcli", "connection", "import", "type", "wireguard", "file", file}, [=](string o, int st) {
    unlink(file.c_str());
    rmdir(dir.c_str());
    size_t a = o.rfind('('), b = o.find(')', a);
    if (st || a == string::npos || b == string::npos) return done(trim(o).empty() ? "NetworkManager did not accept the tunnel" : trim(o));
    string uuid = o.substr(a + 1, b - a - 1);
    // If everything goes through the tunnel, names are asked nowhere else. An import is switched on at once; it should be only if that was asked for
    string script = "nmcli connection modify \"$1\" connection.autoconnect \"$2\" ipv4.dns-priority \"$5\" ipv6.dns-priority \"$5\" || exit 1; [ -z \"$3\" ] || nmcli connection delete uuid \"$3\"; "
                    "if [ \"$4\" = on ]; then nmcli -w 20 connection up uuid \"$1\"; else nmcli connection down uuid \"$1\"; fi; exit 0";
    App::get().exec({"env", "LC_ALL=C", "sh", "-c", script, "sh", uuid, automatic ? "yes" : "no", old, on ? "on" : "off", t.everything() && !words(t.dns).empty() ? "-50" : "0"}, [done](string o, int st) { done(st ? trim(o) : ""); });
  });
}

}  // namespace perch
