// The Network page of Settings: every connection with its addresses, and WireGuard and OpenVPN tunnels.
#pragma once
#include "dialog.h"
#include "network.h"
#include "openvpn.h"
#include "tunnel.h"
#include <ifaddrs.h>
#include <net/if.h>

namespace perch {

// The addresses of a network device, without the ones that only work on the local cable
inline vector<string> addressesOf(const string& device) {
  vector<string> v;
  ifaddrs* all = nullptr;
  if (device.empty() || getifaddrs(&all)) return v;
  for (auto a = all; a; a = a->ifa_next) {
    if (!a->ifa_addr || device != a->ifa_name) continue;
    char b[64];
    int f = a->ifa_addr->sa_family;
    if (f == AF_INET && inet_ntop(f, &((sockaddr_in*)a->ifa_addr)->sin_addr, b, sizeof b)) v.insert(v.begin(), b);
    if (f == AF_INET6 && !IN6_IS_ADDR_LINKLOCAL(&((sockaddr_in6*)a->ifa_addr)->sin6_addr) && inet_ntop(f, &((sockaddr_in6*)a->ifa_addr)->sin6_addr, b, sizeof b)) v.push_back(b);
  }
  freeifaddrs(all);
  return v;
}

class NetPage {
 public:
  NetPage(View* v, Dialog* d) : view(v), dialog(d) {
    nets.updated = [this] { view->redraw(); };
    for (auto f : {&address, &mask, &router, &dns, &domains, &address6, &router6, &mtu, &tName, &tKey, &tAddress, &tDns, &tPort, &tMtu}) f->onChange = [this] { note = ""; };
    address.placeholder = "192.168.1.50";
    mask.placeholder = "255.255.255.0 or 24";
    router.placeholder = "192.168.1.1";
    dns.placeholder = "Automatic. Or addresses such as 1.1.1.1, 9.9.9.9";
    domains.placeholder = "Optional, such as home.lan";
    address6.placeholder = "2001:db8::50/64";
    router6.placeholder = "2001:db8::1";
    mtu.placeholder = "Automatic";
    tName.placeholder = "Such as home or office";
    tKey.placeholder = "Paste it, or make a new one";
    tKey.secret = true;
    tAddress.placeholder = "Such as 10.0.0.2/24";
    tDns.placeholder = "Optional, such as 10.0.0.1";
    tPort.placeholder = "Automatic";
    tMtu.placeholder = "Automatic";
    for (auto f : {&oName, &oServer, &oUser, &oPass, &oKeyPass}) f->onChange = [this] { note = ""; };
    oPass.secret = oKeyPass.secret = true;
    oServer.placeholder = "vpn.example.com:1194";
    oKeyPass.placeholder = "Only if the key has one";
  }
  double scroll = 0;
  void opened() {
    mode = List;
    scroll = 0;
    note = "";
    nets.refresh(false);
  }
  // Every two seconds while the page is open: tunnels count what goes through them
  void poll() { if (mode == List && !busy) nets.readConnections(); }
  void paint(Canvas& c, Rect r) {
    Rect foot{r.x, r.y + r.h - 38, r.w, 38}, body = r;
    if (mode != List) body.h -= 48;
    c.clip(body);
    double y = body.y - scroll, end = mode == List ? list(c, {r.x, y, r.w - 12, 0}) : mode == Edit ? edit(c, {r.x, y, r.w - 12, 0}) : mode == OpenForm ? openForm(c, {r.x, y, r.w - 12, 0}) : tunnelForm(c, {r.x, y, r.w - 12, 0});
    c.unclip();
    view->scrollbar(c, body, scroll, end - y + 6);
    if (mode == List) return;
    const Theme& t = theme();
    c.text(note, {foot.x + 4, foot.y, r.w - 330, 38}, bad ? t.warn : t.dim, {12.5, false, false, c.textWidth(note, {12.5}) > r.w - 330});
    double x = r.x + r.w;
    view->button(c, {x -= 96, foot.y + 2, 96, 34}, busy ? "Saving…" : "Save", [this] { if (mode == Edit) save(); else if (mode == OpenForm) saveOpen(); else saveTunnel(); }, View::Primary, !busy);
    view->button(c, {x -= 92, foot.y + 2, 84, 34}, "Cancel", [this] { opened(); }, View::Plain, !busy);
    if (!uuid.empty()) view->button(c, {x -= 100, foot.y + 2, 92, 34}, mode == Edit ? "Forget" : "Remove", [this] { forget(); }, View::Danger, !busy);
  }
  bool key(const Key& k) {
    if (chooser.open) return chooser.key(view, k);
    if (mode == List) return false;
    if (k.sym == XK_Tab || k.sym == XK_ISO_Left_Tab) {
      vector<TextField*> f = fieldsNow();
      auto i = std::find(f.begin(), f.end(), view->focus);
      int n = int(f.size()), at = i == f.end() ? -1 : int(i - f.begin());
      TextField* to = f[size_t(at < 0 ? 0 : (at + (k.sym == XK_Tab && !k.shift ? 1 : n - 1)) % n)];
      view->focusField(to);
      to->anchor = 0; to->cursor = to->text.size();
      return true;
    }
    if (k.sym == XK_Escape) { opened(); return true; }
    return false;
  }
  void over(Canvas& c) { chooser.paint(view, c); }
  bool sheet() const { return chooser.open; }

 private:
  View* view;
  Dialog* dialog;
  Chooser chooser;
  Networks nets;
  enum Mode { List, Edit, TunnelForm, OpenForm } mode = List;
  string note, uuid, title, kind;
  bool bad = false, busy = false, active = false, automatic = true;
  void say(const string& s, bool wrong = true) { note = s; bad = wrong; view->redraw(); }

  // ---- parts
  void card(Canvas& c, Rect r) { const Theme& t = theme(); c.fill(r, t.dark ? t.raised : t.surface, 14); c.stroke(r, t.hair, 14); }
  double heading(Canvas& c, double x, double y, const string& s) { c.text(s, {x + 4, y, 400, 24}, theme().ink, {13, true}); return y + 30; }
  static constexpr double R = 44;
  void line(Canvas& c, Rect r, double y) { c.fill({r.x + 16, y + R - 1, r.w - 32, 1}, theme().hair); }
  double row(Canvas& c, Rect r, double y, const char* label, TextField& f, bool last = false, double keep = 0) {
    c.text(label, {r.x + 16, y, 150, R}, theme().ink);
    view->field(c, {r.x + 170, y + 6, r.w - 184 - keep, 32}, f);
    if (!last) line(c, r, y);
    return y + R;
  }

  // ---- all connections
  double list(Canvas& c, Rect r) {
    const Theme& t = theme();
    double y = heading(c, r.x, r.y, "Networks");
    vector<Networks::Conn> plain, tunnels;
    for (auto& k : nets.conns) (k.tunnel() ? tunnels : plain).push_back(k);
    card(c, {r.x, y, r.w, std::max<size_t>(1, plain.size()) * 52.0});
    if (plain.empty()) { c.text(nets.managed ? "No connection yet" : "The network service is not running", {r.x + 16, y, r.w - 32, 52}, t.dim); y += 52; }
    for (size_t i = 0; i < plain.size(); i++, y += 52) {
      auto& k = plain[i];
      c.icon(k.type, {r.x + 16, y + 15, 22, 22}, k.active ? t.accent : t.dim);
      c.text(k.name, {r.x + 52, y + 7, r.w - 170, 20}, t.ink, {13.5, k.active});
      auto a = k.active ? addressesOf(k.device) : vector<string>{};
      c.text(k.active ? "Connected" + (a.empty() ? "" : ", " + a[0]) : "Not connected", {r.x + 52, y + 26, r.w - 170, 18}, t.dim, {12});
      view->button(c, {r.x + r.w - 98, y + 10, 84, 32}, "Details", [this, k] { open(k); });
      if (i + 1 < plain.size()) c.fill({r.x + 52, y + 51, r.w - 68, 1}, t.hair);
    }
    c.text("Join a Wi-Fi network with the network icon in the menu bar.", {r.x + 4, y + 4, r.w, 22}, t.dim, {12});
    y += 40;
    heading(c, r.x, y, "VPN tunnels");
    view->button(c, {r.x + r.w - 112, y - 4, 112, 30}, "New Tunnel…", [this] { startTunnel({}, ""); });
    view->button(c, {r.x + r.w - 232, y - 4, 112, 30}, "Import File…", [this] { import(); });
    y += 34;
    card(c, {r.x, y, r.w, std::max<size_t>(1, tunnels.size()) * 52.0});
    if (tunnels.empty()) { c.text("No tunnel yet. Import an OpenVPN (.ovpn) or WireGuard (.conf) file", {r.x + 16, y, r.w - 32, 52}, t.dim, {12.5}); y += 52; }
    for (size_t i = 0; i < tunnels.size(); i++, y += 52) {
      auto& k = tunnels[i];
      c.icon("shield", {r.x + 16, y + 15, 22, 22}, k.active ? t.accent : t.dim);
      c.text(k.name, {r.x + 52, y + 7, r.w - 230, 20}, t.ink, {13.5, k.active});
      string sub = "Off";
      if (k.active) {
        string dev = k.type == "openvpn" ? tunDevice() : k.device;
        auto count = [&](const char* f) { return atof(readFile("/sys/class/net/" + dev + "/statistics/" + f).c_str()); };
        double in = dev.empty() ? 0 : count("rx_bytes"), out = dev.empty() ? 0 : count("tx_bytes");
        sub = in > 0 ? "On. " + humanSize(in) + " received, " + humanSize(out) + " sent" : "On. No answer from the other side yet";
      }
      sub = (k.type == "openvpn" ? "OpenVPN. " : "WireGuard. ") + sub;
      c.text(sub, {r.x + 52, y + 26, r.w - 230, 18}, t.dim, {12});
      view->button(c, {r.x + r.w - 142, y + 10, 70, 32}, "Edit", [this, k] { if (k.type == "openvpn") openOpen(k, ""); else openTunnel(k); }, View::Plain, !busy);
      view->toggle(c, {r.x + r.w - 58, y, 42, 52}, k.active, [this, k] { nets.switchTunnel(k.uuid, !k.active); });
      if (i + 1 < tunnels.size()) c.fill({r.x + 52, y + 51, r.w - 68, 1}, t.hair);
    }
    if (!nets.status.empty() || !note.empty()) { c.text(note.empty() ? nets.status : note, {r.x + 4, y + 4, r.w, 22}, note.empty() || bad ? t.warn : t.dim, {12.5}); y += 26; }
    return y;
  }

  // ---- one connection
  string method, method6, mac, nowAddress, nowRouter, nowDns;
  TextField address, mask, router, dns, domains, address6, router6, mtu;
  static string at(const vector<string>& v, size_t i) { return i < v.size() ? trim(v[i]) : ""; }
  void open(const Networks::Conn& k) {
    uuid = k.uuid; title = k.name; kind = k.type; active = k.active;
    note = nowAddress = nowRouter = nowDns = "";
    App::get().exec({"nmcli", "-e", "no", "-g", "ipv4.method,ipv4.addresses,ipv4.gateway,ipv4.dns,ipv4.dns-search,ipv6.method,ipv6.addresses,ipv6.gateway,ipv6.dns,connection.autoconnect," + string(kind == "wifi" ? "802-11-wireless.mtu,802-11-wireless.cloned-mac-address" : "802-3-ethernet.mtu,802-3-ethernet.cloned-mac-address"), "connection", "show", "uuid", uuid}, [this](string o, int st) {
      if (st) { say(trim(o)); return; }
      auto v = split(o, '\n');
      method = at(v, 0) == "manual" ? "manual" : at(v, 0) == "disabled" ? "disabled" : "auto";
      auto first = words(at(v, 1));
      size_t s = first.empty() ? string::npos : first[0].find('/');
      address.set(first.empty() ? "" : first[0].substr(0, s));
      mask.set(s == string::npos ? "" : maskText(atoi(first[0].c_str() + s + 1)));
      extra = first.size() > 1 ? vector<string>(first.begin() + 1, first.end()) : vector<string>{};
      router.set(at(v, 2));
      auto servers = words(at(v, 3));
      for (auto& d : words(at(v, 8))) servers.push_back(d);
      dns.set(joined(servers));
      domains.set(joined(words(at(v, 4))));
      method6 = at(v, 5) == "manual" ? "manual" : at(v, 5) == "disabled" || at(v, 5) == "ignore" ? "disabled" : "auto";
      address6.set(joined(words(at(v, 6))));
      router6.set(at(v, 7));
      automatic = at(v, 9) == "yes";
      mtu.set(at(v, 10) == "auto" || at(v, 10) == "0" ? "" : at(v, 10));
      mac = at(v, 11);
      mode = Edit;
      scroll = 0;
      view->focusField(nullptr);
      view->redraw();
    });
    if (active && !k.device.empty()) App::get().exec({"nmcli", "-e", "no", "-g", "IP4.ADDRESS,IP4.GATEWAY,IP4.DNS", "device", "show", k.device}, [this](string o, int st) {
      auto v = split(o, '\n');
      if (st) return;
      nowAddress = at(v, 0); nowRouter = at(v, 1); nowDns = at(v, 2);
      for (string* s : {&nowAddress, &nowDns}) { string w; for (auto& p : split(*s, '|')) w += (w.empty() ? "" : ", ") + trim(p); *s = w; }
      view->redraw();
    });
  }
  vector<string> extra;  // more addresses than the page shows are kept as they are
  void manual() {  // begins with what the network gave this computer
    method = "manual";
    if (!address.text.empty() || nowAddress.empty()) return;
    string a = words(nowAddress)[0];
    size_t s = a.find('/');
    address.set(a.substr(0, s));
    mask.set(s == string::npos ? "" : maskText(atoi(a.c_str() + s + 1)));
    router.set(nowRouter);
    if (dns.text.empty()) dns.set(nowDns);
  }
  double edit(Canvas& c, Rect r) {
    const Theme& t = theme();
    double y = heading(c, r.x, r.y, title);
    if (active && !nowAddress.empty()) {
      card(c, {r.x, y, r.w, 3 * 30 + 12});
      y += 6;
      for (auto& [k, v] : std::initializer_list<std::pair<const char*, string>>{{"Address now", nowAddress}, {"Router now", nowRouter.empty() ? "None" : nowRouter}, {"DNS servers now", nowDns.empty() ? "None" : nowDns}}) {
        c.text(k, {r.x + 16, y, 150, 30}, t.dim);
        c.text(v, {r.x + 170, y, r.w - 184, 30}, t.ink);
        y += 30;
      }
      y += 6 + 16;
    }
    auto choice = [&](const char* label, const string& now, const vector<std::pair<string, string>>& all, std::function<void(string)> f) {
      c.text(label, {r.x + 16, y, 150, R}, t.ink, {13, true});
      drawChoice(view, c, {r.x + r.w - 14 - 290, y + 7, 290, 30}, all, now, [this, f](string v) { note = ""; view->focusField(nullptr); f(v); view->redraw(); });
      if (now == "manual") line(c, r, y);
      y += R;
    };
    card(c, {r.x, y, r.w, R * (method == "manual" ? 4 : 1)});
    choice("IPv4", method, {{"auto", "Automatic"}, {"manual", "Manual"}, {"disabled", "Off"}}, [this](string v) { if (v == "manual") manual(); else method = v; });
    if (method == "manual") { y = row(c, r, y, "Address", address); y = row(c, r, y, "Subnet mask", mask); y = row(c, r, y, "Router", router, true); }
    y += 16;
    card(c, {r.x, y, r.w, R * (method6 == "manual" ? 3 : 1)});
    choice("IPv6", method6, {{"auto", "Automatic"}, {"manual", "Manual"}, {"disabled", "Off"}}, [this](string v) { method6 = v; });
    if (method6 == "manual") { y = row(c, r, y, "Address / length", address6); y = row(c, r, y, "Router", router6, true); }
    y += 16;
    card(c, {r.x, y, r.w, R * 2});
    y = row(c, r, y, "DNS servers", dns);
    y = row(c, r, y, "Search domains", domains, true) + 16;
    card(c, {r.x, y, r.w, R * 3});
    c.text("Connect automatically", {r.x + 16, y, 200, R}, t.ink);
    view->toggle(c, {r.x + r.w - 58, y, 42, R}, automatic, [this] { automatic = !automatic; });
    line(c, r, y);
    y += R;
    c.text("Hardware (MAC) address", {r.x + 16, y, 200, R}, t.ink);
    string kindOfMac = mac.empty() || mac == "preserve" || mac == "permanent" ? "" : mac == "random" || mac == "stable" ? mac : "own";
    vector<std::pair<string, string>> macs{{"", "Its Own"}, {"stable", "Per Network"}, {"random", "Random"}};
    if (kindOfMac == "own") macs[0] = {"own", mac};
    drawChoice(view, c, {r.x + r.w - 14 - 290, y + 7, 290, 30}, macs, kindOfMac, [this](string v) { if (v != "own") mac = v; view->redraw(); });
    line(c, r, y);
    y += R;
    return row(c, r, y, "MTU", mtu, true);
  }
  void save() {
    vector<string> v{"env", "LC_ALL=C", "nmcli", "connection", "modify", "uuid", uuid};
    auto put = [&](const char* k, const string& s) { v.push_back(k); v.push_back(s); };
    string dns4, dns6;
    for (auto& d : words(dns.text)) { int f = family(d); if (!f) return say(d + " is not the address of a DNS server"); (f == 4 ? dns4 : dns6) += (f == 4 ? dns4 : dns6).empty() ? d : "," + d; }
    if (method == "manual") {
      string a = trim(address.text), g = trim(router.text);
      int n = maskLength(trim(mask.text));
      if (family(a) != 4) return say(a.empty() ? "The address is missing" : a + " is not an IPv4 address");
      if (n < 1) return say(trim(mask.text).empty() ? "The subnet mask is missing" : "The subnet mask is not valid");
      if (!g.empty() && family(g) != 4) return say(g + " is not the address of a router");
      vector<string> all{a + "/" + std::to_string(n)};
      all.insert(all.end(), extra.begin(), extra.end());
      put("ipv4.addresses", joined(all, ",")); put("ipv4.gateway", g);
    } else { put("ipv4.gateway", ""); put("ipv4.addresses", ""); }
    put("ipv4.method", method);
    if (method6 == "manual") {
      string g = trim(router6.text);
      auto all = words(address6.text);
      if (all.empty()) return say("The IPv6 address is missing");
      for (auto& a : all) if (network(a) != 6 || a.find('/') == string::npos) return say(a + " is not an IPv6 address with its length, such as 2001:db8::50/64");
      if (!g.empty() && family(g) != 6) return say(g + " is not the IPv6 address of a router");
      put("ipv6.addresses", joined(all, ",")); put("ipv6.gateway", g);
    } else { put("ipv6.gateway", ""); put("ipv6.addresses", ""); }
    put("ipv6.method", method6);
    // Servers named here take the place of those the network offers
    put("ipv4.dns", method == "disabled" ? "" : dns4); put("ipv6.dns", method6 == "disabled" ? "" : dns6);
    if ((!dns4.empty() && method == "disabled") || (!dns6.empty() && method6 == "disabled")) return say("A DNS server cannot use " + string(method == "disabled" && !dns4.empty() ? "IPv4" : "IPv6") + " while that is off");
    bool own = !dns4.empty() || !dns6.empty();
    put("ipv4.ignore-auto-dns", own ? "yes" : "no"); put("ipv6.ignore-auto-dns", own ? "yes" : "no");
    string search = joined(words(domains.text), ",");
    put("ipv4.dns-search", method == "disabled" ? "" : search); put("ipv6.dns-search", method6 == "disabled" ? "" : search);
    string m = trim(mtu.text);
    if (!m.empty() && (!digits(m) || atoi(m.c_str()) < 576 || atoi(m.c_str()) > 65535)) return say("The MTU is not valid. It is usually 1500");
    string hw = kind == "wifi" ? "802-11-wireless." : "802-3-ethernet.";
    put((hw + "mtu").c_str(), m.empty() ? "0" : m); put((hw + "cloned-mac-address").c_str(), mac);
    put("connection.autoconnect", automatic ? "yes" : "no");
    busy = true;
    say("", false);
    App::get().exec(v, [this](string o, int st) {
      if (st) { busy = false; say(plain(o)); return; }
      if (!active) { busy = false; opened(); return; }
      say("Connecting again…", false);
      App::get().exec({"env", "LC_ALL=C", "nmcli", "-w", "30", "connection", "up", "uuid", uuid}, [this](string o, int st) {
        busy = false;
        if (st) say("Saved, but it did not connect. " + plain(o)); else opened();
      });
    });
  }
  static string plain(string o) { o = trim(split(trim(o) + "\n", '\n')[0]); return o.rfind("Error: ", 0) == 0 ? o.substr(7) : o; }
  void forget() {
    dialog->ask(view, (mode == Edit ? "Forget “" : "Remove “") + title + "”?", mode == Edit ? kind == "wifi" ? "Its password and settings are deleted." : "Its settings are deleted. A cable gets new, automatic ones." : "Its keys are deleted too.", {{"Cancel", nullptr}, {mode == Edit ? "Forget" : "Remove", [this] {
      // The certificates and keys that the import took out of an .ovpn file go too
      if (mode == OpenForm) for (auto& [k, f] : open_.data) if (f.rfind(home() + "/.cert/nm-openvpn/", 0) == 0 && f.find("..") == string::npos) unlink(f.c_str());
      App::get().exec({"nmcli", "connection", "delete", "uuid", uuid}, [this](string o, int st) { opened(); if (st) say(trim(o)); });
    }, View::Danger}});
  }

  // ---- one tunnel
  struct PeerFields { TextField key, shared, endpoint, allowed, keepalive; };
  TextField tName, tKey, tAddress, tDns, tPort, tMtu;
  vector<std::unique_ptr<PeerFields>> peers;
  string publicKey, publicOf;
  void addPeer(const Tunnel::Peer& p) {
    auto f = std::make_unique<PeerFields>();
    f->key.set(p.key); f->shared.set(p.shared); f->endpoint.set(p.endpoint); f->allowed.set(p.allowed); f->keepalive.set(p.keepalive);
    f->key.placeholder = "Of the server";
    f->shared.placeholder = "Optional"; f->shared.secret = true;
    f->endpoint.placeholder = "vpn.example.com:51820";
    f->allowed.placeholder = "0.0.0.0/0, ::/0 for everything";
    f->keepalive.placeholder = "Off. 25 seconds keeps a connection open";
    f->key.cursor = f->key.anchor = f->allowed.cursor = f->allowed.anchor = 0;  // shows its beginning
    for (auto x : {&f->key, &f->shared, &f->endpoint, &f->allowed, &f->keepalive}) x->onChange = [this] { note = ""; };
    peers.push_back(std::move(f));
  }
  void startTunnel(const Tunnel& t, const string& id) {
    uuid = id; title = t.name;
    if (id.empty()) { active = false; automatic = false; }
    note = t.dropped ? "Commands and other extras in the file are left out." : "";
    bad = false;
    tName.set(t.name); tKey.set(t.key); tAddress.set(t.address); tDns.set(t.dns); tPort.set(t.port); tMtu.set(t.mtu);
    view->focusField(nullptr);
    peers.clear();
    for (auto& p : t.peers) addPeer(p);
    if (peers.empty()) addPeer({});
    publicKey = publicOf = "";
    mode = TunnelForm;
    scroll = 0;
    if (tName.text.empty()) view->focusField(&tName);
    view->redraw();
  }
  void openTunnel(const Networks::Conn& k) {
    App::get().exec({"nmcli", "-e", "no", "-g", "ipv4.addresses,ipv6.addresses,ipv4.dns,ipv6.dns,ipv4.dns-search,wireguard.listen-port,wireguard.mtu,connection.autoconnect", "connection", "show", "uuid", k.uuid}, [this, k](string o, int st) {
      auto v = split(o, '\n');
      Tunnel t;
      t.name = k.name;
      auto two = [&](size_t a, size_t b) { auto l = words(at(v, a)); for (auto& x : words(at(v, b))) l.push_back(x); return l; };
      t.address = joined(two(0, 1));
      auto servers = two(2, 3);
      for (auto& d : words(at(v, 4))) if (d != "~" && d != "~.") servers.push_back(d);
      t.dns = joined(servers);
      t.port = at(v, 5) == "0" ? "" : at(v, 5);
      t.mtu = at(v, 6) == "0" || at(v, 6) == "auto" ? "" : at(v, 6);
      if (st || !t.readPeers(k.uuid)) { say("The tunnel could not be read"); return; }
      active = k.active;
      automatic = at(v, 7) == "yes";
      startTunnel(t, k.uuid);
    });
  }
  void import() {
    chooser.start(view, false, home(), "", [this](string path) {
      struct stat s;
      if (stat(path.c_str(), &s) || s.st_size > 200000) { say("That file could not be read"); return; }
      string text = readFile(path);
      if (OpenVpn::looksLike(text)) return importOpen(path);
      Tunnel t = Tunnel::parse(text);
      if (t.key.empty() && t.peers.empty()) { say("That is not a file of OpenVPN or WireGuard"); return; }
      t.name = path.substr(path.rfind('/') + 1);
      t.name = Tunnel::goodName(t.name.substr(0, t.name.rfind('.')));
      startTunnel(t, "");
      string wrong = t.problem();
      if (!wrong.empty()) say(wrong);
    });
    view->redraw();
  }
  void readPublic() {  // the other side needs it
    string k = trim(tKey.text);
    if (k == publicOf) return;
    publicOf = k; publicKey = "";
    if (Tunnel::goodKey(k)) App::get().exec({"wg", "pubkey"}, [this, k](string o, int st) { if (!st && k == publicOf) publicKey = trim(o); view->redraw(); }, k + "\n");
  }
  double tunnelForm(Canvas& c, Rect r) {
    const Theme& t = theme();
    readPublic();
    double y = heading(c, r.x, r.y, uuid.empty() ? "New WireGuard tunnel" : "WireGuard tunnel");
    card(c, {r.x, y, r.w, R * 8});
    y = row(c, r, y, "Name", tName);
    y = row(c, r, y, "Private key", tKey, false, 92);
    view->button(c, {r.x + r.w - 98, y - R + 6, 84, 32}, "New Key", [this] {
      auto make = [this] { App::get().exec({"wg", "genkey"}, [this](string o, int st) { if (st) say("The key could not be made"); else tKey.set(trim(o)); view->redraw(); }); };
      if (trim(tKey.text).empty()) make();
      else dialog->ask(view, "Replace the private key?", "The server only accepts the new one after it was given the new public key.", {{"Cancel", nullptr}, {"Replace", make, View::Danger}});
    });
    c.text("Public key", {r.x + 16, y, 150, R}, t.ink);
    c.text(publicKey.empty() ? "Appears with the private key" : publicKey, {r.x + 174, y, r.w - 188 - (publicKey.empty() ? 0 : 80), R}, publicKey.empty() ? t.dim : t.ink, {12.5, false, !publicKey.empty()});
    if (!publicKey.empty()) view->button(c, {r.x + r.w - 84, y + 6, 70, 32}, "Copy", [this] { App::get().copy(publicKey); say("Give this key to the server's owner. It is not a secret.", false); });
    line(c, r, y);
    y += R;
    y = row(c, r, y, "Addresses", tAddress);
    y = row(c, r, y, "DNS servers", tDns);
    y = row(c, r, y, "Listening port", tPort);
    y = row(c, r, y, "MTU", tMtu);
    c.text("Connect automatically", {r.x + 16, y, 200, R}, t.ink);
    view->toggle(c, {r.x + r.w - 58, y, 42, R}, automatic, [this] { automatic = !automatic; });
    y += R + 16;
    for (size_t i = 0; i < peers.size(); i++) {
      auto& p = *peers[i];
      heading(c, r.x, y, peers.size() > 1 ? "Peer " + std::to_string(i + 1) : "Peer");
      if (peers.size() > 1) view->iconButton(c, {r.x + r.w - 30, y - 4, 30, 30}, "close", [this, i] { view->focusField(nullptr); App::get().later([this, i] { if (i < peers.size()) peers.erase(peers.begin() + long(i)); view->redraw(); }); });
      y += 30;
      card(c, {r.x, y, r.w, R * 5});
      y = row(c, r, y, "Public key", p.key);
      y = row(c, r, y, "Endpoint", p.endpoint);
      y = row(c, r, y, "Allowed addresses", p.allowed);
      y = row(c, r, y, "Preshared key", p.shared);
      y = row(c, r, y, "Keepalive", p.keepalive, true) + 16;
    }
    view->button(c, {r.x, y, 110, 32}, "Add Peer", [this] { addPeer({}); });
    return y + 32;
  }
  vector<TextField*> fieldsNow() {
    vector<TextField*> f;
    if (mode == OpenForm) {
      f = {&oName, &oServer};
      if (open_.wantsUser()) { f.push_back(&oUser); if (!ask) f.push_back(&oPass); }
      if (!open_.get("key").empty() && !(ask && !open_.wantsUser())) f.push_back(&oKeyPass);
      return f;
    }
    if (mode == TunnelForm) {
      f = {&tName, &tKey, &tAddress, &tDns, &tPort, &tMtu};
      for (auto& p : peers) for (auto x : {&p->key, &p->endpoint, &p->allowed, &p->shared, &p->keepalive}) f.push_back(x);
      return f;
    }
    if (method == "manual") f = {&address, &mask, &router};
    if (method6 == "manual") for (auto x : {&address6, &router6}) f.push_back(x);
    for (auto x : {&dns, &domains, &mtu}) f.push_back(x);
    return f;
  }
  // ---- OpenVPN
  OpenVpn open_;
  TextField oName, oServer, oUser, oPass, oKeyPass;
  bool ask = false, all = true;
  void importOpen(const string& path) {
    busy = true;
    App::get().exec({"env", "LC_ALL=C", "nmcli", "connection", "import", "type", "openvpn", "file", path}, [this](string o, int st) {
      busy = false;
      size_t a = o.rfind('('), b = o.find(')', a);
      if (st || a == string::npos || b == string::npos) { string e = plain(o); return say("The file was not accepted. " + (e.find("failed to import") == 0 ? e.substr(e.find(':') == string::npos ? 0 : e.find(':') + 1) : e)); }
      Networks::Conn k{o.substr(a + 1, b - a - 1), "", "openvpn", "", false};
      // An import is never switched on by itself before its passwords are there
      App::get().exec({"nmcli", "connection", "modify", "uuid", k.uuid, "connection.autoconnect", "no"}, [this, k](string, int) { nets.readConnections([this, k] { for (auto& c : nets.conns) if (c.uuid == k.uuid) return openOpen(c, "The file is imported. Fill in what is missing, then save."); }); });
    });
  }
  void openOpen(const Networks::Conn& k, const string& hint) {
    App::get().exec({"nmcli", "-e", "no", "-g", "connection.autoconnect,ipv4.never-default", "connection", "show", "uuid", k.uuid}, [this, k, hint](string o, int st) {
      auto v = split(o, '\n');
      open_ = {};
      if (st || !open_.read(k.uuid)) return say("The tunnel could not be read");
      uuid = k.uuid; title = k.name; active = k.active;
      automatic = at(v, 0) == "yes"; all = at(v, 1) != "yes";
      ask = open_.asks();
      oName.set(k.name); oServer.set(open_.get("remote")); oUser.set(open_.get("username"));
      oPass.set(open_.secrets["password"]); oKeyPass.set(open_.secrets["cert-pass"]);
      mode = OpenForm; scroll = 0;
      view->focusField(open_.wantsUser() && oUser.text.empty() ? &oUser : nullptr);
      say(hint, false);
    });
  }
  double openForm(Canvas& c, Rect r) {
    const Theme& t = theme();
    double y = heading(c, r.x, r.y, "OpenVPN tunnel");
    card(c, {r.x, y, r.w, R * 2});
    y = row(c, r, y, "Name", oName);
    y = row(c, r, y, "Server", oServer, true) + 16;
    bool user = open_.wantsUser(), key = !open_.get("key").empty();
    int n = (user ? 1 : 0) + (user || key ? 1 : 0) + (user && !ask) + (key && !(ask && !user));
    if (n) {
      card(c, {r.x, y, r.w, R * n});
      if (user) y = row(c, r, y, "User name", oUser);
      if (user && !ask) y = row(c, r, y, "Password", oPass);
      if (key && !(ask && !user)) y = row(c, r, y, "Password of the key", oKeyPass);
      c.text("Ask for the password each time", {r.x + 16, y, 300, R}, t.ink);
      view->toggle(c, {r.x + r.w - 58, y, 42, R}, ask, [this] { ask = !ask; if (ask) automatic = false; view->focusField(nullptr); });
      y += R + 16;
    }
    card(c, {r.x, y, r.w, R * 2});
    c.text("Send everything through the tunnel", {r.x + 16, y, 300, R}, t.ink);
    view->toggle(c, {r.x + r.w - 58, y, 42, R}, all, [this] { all = !all; });
    line(c, r, y);
    y += R;
    c.text("Connect automatically", {r.x + 16, y, 200, R}, ask ? t.dim : t.ink);
    view->toggle(c, {r.x + r.w - 58, y, 42, R}, automatic, [this] { if (!ask) automatic = !automatic; });
    y += R;
    c.text(all ? "If web pages stop loading while the tunnel is on, do not send everything through it." : "Only the networks that the server names are reached through it.", {r.x + 4, y + 4, r.w, 22}, t.dim, {12});
    return y + 26;
  }
  void saveOpen() {
    string name = trim(oName.text), server = trim(oServer.text), user = trim(oUser.text);
    if (name.empty()) return say("Give the tunnel a name");
    for (auto& k : nets.conns) if (k.uuid != uuid && k.name == name) return say("There is already a connection called " + name);
    if (server.empty() || server.find_first_of("\"'") != string::npos) return say("The server is missing");
    if (open_.wantsUser() && user.empty()) return say("The user name is missing");
    if (open_.wantsUser() && !ask && oPass.text.empty()) return say("The password is missing. It can also be asked for each time");
    OpenVpn v = open_;
    v.data["remote"] = server;
    v.secrets.erase("password"); v.secrets.erase("cert-pass");
    if (v.wantsUser()) { v.data["username"] = user; v.data["password-flags"] = ask ? "2" : "0"; if (!ask) v.secrets["password"] = oPass.text; }
    if (!v.get("key").empty()) {  // 2: asked for, 4: the key needs none
      v.data["cert-pass-flags"] = ask && !v.wantsUser() ? "2" : oKeyPass.text.empty() ? "4" : "0";
      if (v.data["cert-pass-flags"] == "0") v.secrets["cert-pass"] = oKeyPass.text;
    }
    busy = true;
    say("", false);
    // With everything in the tunnel, names are asked nowhere else
    string split = all ? "no" : "yes", rank = all ? "-50" : "0";
    App::get().exec({"env", "LC_ALL=C", "nmcli", "connection", "modify", "uuid", uuid, "connection.id", name, "connection.autoconnect", automatic ? "yes" : "no", "ipv4.never-default", split, "ipv6.never-default", split, "ipv4.dns-priority", rank, "ipv6.dns-priority", rank}, [this, v](string o, int st) {
      busy = false;
      if (st) return say(plain(o));
      if (!v.write(uuid)) return say("The settings could not be saved");
      bool on = active;
      string id = uuid;
      opened();
      if (on) nets.switchTunnel(id, true);
    });
  }
  void saveTunnel() {
    Tunnel t;
    t.name = Tunnel::goodName(tName.text); t.key = trim(tKey.text); t.address = tAddress.text; t.dns = tDns.text; t.port = trim(tPort.text); t.mtu = trim(tMtu.text);
    for (auto& p : peers) t.peers.push_back({trim(p->key.text), trim(p->shared.text), trim(p->endpoint.text), p->allowed.text, trim(p->keepalive.text)});
    string wrong = t.problem();
    for (auto& k : nets.conns) if (k.uuid != uuid && k.name == t.name) wrong = "There is already a connection called " + t.name;
    if (!wrong.empty()) return say(wrong);
    busy = true;
    say("", false);
    keepTunnel(t, uuid, automatic, active, [this](string error) {
      busy = false;
      if (!error.empty()) say(plain(error)); else opened();
    });
  }
};

}  // namespace perch
