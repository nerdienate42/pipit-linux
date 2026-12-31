// Networks through NetworkManager's nmcli: what is there, and joining one. Used by the menu bar and the installer.
#pragma once
#include "perch.h"
#include <algorithm>
#include <cstdlib>
#include <dirent.h>
#include <unistd.h>

namespace perch {

struct Net { bool wired = false, wifi = false, hasWifi = false, tunnel = false; bool operator==(const Net&) const = default; };
inline string tunDevice() {  // that of a running OpenVPN connection
  string found;
  if (DIR* d = opendir("/sys/class/net")) {
    while (dirent* e = readdir(d)) if (e->d_name[0] != '.' && strtol(readFile(string("/sys/class/net/") + e->d_name + "/tun_flags").c_str(), nullptr, 16) & 1) found = e->d_name;
    closedir(d);
  }
  return found;
}
inline Net readNet() {
  Net n;
  if (DIR* d = opendir("/sys/class/net")) {
    while (dirent* e = readdir(d)) {
      string i = e->d_name, base = "/sys/class/net/" + i;
      if (i[0] == '.' || i == "lo") continue;
      n.tunnel |= readFile(base + "/uevent").find("DEVTYPE=wireguard") != string::npos || i == tunDevice();
      bool wl = !access((base + "/wireless").c_str(), F_OK) || !access((base + "/phy80211").c_str(), F_OK);
      n.hasWifi |= wl;
      if (access((base + "/device").c_str(), F_OK) || trim(readFile(base + "/operstate")) != "up") continue;
      (wl ? n.wifi : n.wired) = true;
    }
    closedir(d);
  }
  return n;
}

struct Networks {
  struct Ap { string ssid, sec; int signal; bool active; };
  struct Conn { string uuid, name, type, device; bool active = false; bool tunnel() const { return type == "wireguard" || type == "openvpn"; } };  // what NetworkManager knows: type is wired, wifi, wireguard or openvpn
  vector<Ap> aps;
  vector<Conn> conns;
  Net net;
  string status, asking, wired;  // asking: the network that needs a password
  TextField pass;
  bool scanning = false, busy = false, radio = true, managed = true;
  std::function<void()> updated, wantPassword, changed;
  void tell() { if (updated) updated(); }
  static vector<string> fields(const string& l) {  // nmcli -t escapes ':' and '\'
    vector<string> f{""};
    for (size_t i = 0; i < l.size(); i++) {
      if (l[i] == '\\' && i + 1 < l.size()) f.back() += l[++i];
      else if (l[i] == ':') f.push_back("");
      else f.back() += l[i];
    }
    return f;
  }
  void readConnections(std::function<void()> then = nullptr) {
    App::get().exec({"nmcli", "-t", "-f", "UUID,TYPE,DEVICE,ACTIVE,NAME", "connection", "show"}, [this, then](string o, int) {
      conns.clear();
      for (auto& l : split(o, '\n')) {
        auto f = fields(l);
        if (f.size() < 5) continue;
        string kind = f[1] == "802-3-ethernet" ? "wired" : f[1] == "802-11-wireless" ? "wifi" : f[1] == "wireguard" ? "wireguard" : f[1] == "vpn" ? "openvpn" : "";
        if (!kind.empty()) conns.push_back({f[0], f[4], kind, f[2], f[3] == "yes"});
      }
      std::stable_sort(conns.begin(), conns.end(), [](auto& a, auto& b) { return a.active != b.active ? a.active : lower(a.name) < lower(b.name); });
      tell();
      if (then) then();
    });
  }
  void switchTunnel(const string& uuid, bool on) {
    for (auto& c : conns) if (c.uuid == uuid) c.active = on;  // at once; the truth follows
    status = "";
    string name;
    bool open = false;
    for (auto& c : conns) if (c.uuid == uuid) { name = c.name; open = c.type == "openvpn"; }
    vector<string> v{"env", "LC_ALL=C", "nmcli", "-w", "20", "connection", on ? "up" : "down", "uuid", uuid};
    // Passwords that are not kept are asked for in a window, and go on through a pipe
    if (on && open) v = {"env", "LC_ALL=C", "PERCH_REASON=" + name, "sh", "-c", R"(d=$(nmcli -g vpn.data connection show uuid "$1"); a=
      case "$d" in *"cert-pass-flags = 2"*) k=$(PERCH_ASK="Password of the key for $PERCH_REASON" perch-askpass) || exit 9; a="vpn.secrets.cert-pass:$k
" ;; esac
      case ", $d" in *", password-flags = 2"*) p=$(PERCH_ASK="Password for $PERCH_REASON" perch-askpass) || exit 9; a="${a}vpn.secrets.password:$p
" ;; esac
      [ -n "$a" ] || exec nmcli -w 60 connection up uuid "$1"
      printf %s "$a" | nmcli -w 60 connection up uuid "$1" passwd-file /dev/stdin)", "sh", uuid};
    App::get().exec(v, [this, on, name](string o, int st) {
      if (st && on && st != 9) status = o.find("ecrets") != string::npos || o.find("ogin") != string::npos ? name + " did not accept the user name or password" : name + " did not connect";
      if (changed) changed();
      readConnections();
    });
    tell();
  }
  void refresh(bool rescan) {
    net = readNet();
    readConnections();
    App::get().exec({"nmcli", "-t", "-f", "TYPE,STATE,CONNECTION", "device"}, [this](string o, int st) {
      wired = "";
      managed = st == 0;
      for (auto& l : split(o, '\n')) { auto f = fields(l); if (f.size() >= 3 && f[0] == "ethernet" && f[1] == "connected") wired = f[2]; }
      tell();
    });
    App::get().exec({"nmcli", "-t", "radio", "wifi"}, [this](string o, int) { radio = trim(o) != "disabled"; tell(); });
    if (!net.hasWifi) return;
    scanning = true;
    App::get().exec({"nmcli", "-t", "-f", "IN-USE,SIGNAL,SECURITY,SSID", "device", "wifi", "list", "--rescan", rescan ? "yes" : "no"}, [this](string o, int) {
      scanning = false;
      aps.clear();
      for (auto& l : split(o, '\n')) {
        auto f = fields(l);
        if (f.size() < 4 || f[3].empty()) continue;
        bool dup = false;
        for (auto& a : aps) if (a.ssid == f[3]) { dup = true; a.active |= f[0] == "*"; a.signal = std::max(a.signal, atoi(f[1].c_str())); }
        if (!dup) aps.push_back({f[3], f[2], atoi(f[1].c_str()), f[0] == "*"});
      }
      std::stable_sort(aps.begin(), aps.end(), [](auto& a, auto& b) { return a.active != b.active ? a.active : a.signal > b.signal; });
      tell();
    });
  }
  void connect(const string& ssid, const string& pw) {
    if (busy || ssid.empty()) return;
    busy = true;
    status = "Connecting to " + ssid + "…";
    vector<string> v{"nmcli", "-w", "40", "device", "wifi", "connect", ssid};
    if (!pw.empty()) { v.push_back("password"); v.push_back(pw); }
    App::get().exec(v, [this, ssid, pw](string o, int st) {
      busy = false;
      if (!st) { status = "Connected to " + ssid; asking = ""; }
      else {
        bool secret = o.find("ecrets") != string::npos || o.find("assword") != string::npos || o.find("key-mgmt") != string::npos;
        status = secret ? (pw.empty() ? "" : "That password was not accepted") : "Could not connect to " + ssid;
        if (secret) { asking = ssid; if (wantPassword) wantPassword(); }
        // A profile with a wrong password would be reused silently next time
        if (secret) App::get().exec({"nmcli", "connection", "delete", "id", ssid});
      }
      pass.set("");
      if (changed) changed();
      refresh(false);
    });
    tell();
  }
};

}  // namespace perch
