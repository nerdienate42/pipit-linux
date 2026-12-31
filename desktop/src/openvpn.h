// OpenVPN connections: NetworkManager reads the .ovpn file, this changes the few things a person has to fill in.
#pragma once
#include "tunnel.h"
#include <map>

namespace perch {

struct OpenVpn {
  std::map<string, string> data, secrets;

  static bool looksLike(const string& text) {
    bool remote = false, other = false;
    for (auto& l : split(text, '\n')) { string s = lower(trim(l)); remote |= s.rfind("remote ", 0) == 0; other |= s == "client" || s.rfind("dev ", 0) == 0 || s.rfind("proto ", 0) == 0 || s.rfind("<ca>", 0) == 0; }
    return remote && other;
  }
  string get(const char* k) const { auto i = data.find(k); return i == data.end() ? "" : i->second; }
  bool wantsUser() const { return get("connection-type").rfind("password", 0) == 0; }
  bool asks() const { return get("password-flags") == "2" || get("cert-pass-flags") == "2"; }

  bool read(const string& uuid) {
    return with(uuid, [&](sd_bus* bus, const char* path, sd_bus_message* open) {
      each(open, [&](const string& k, sd_bus_message* m) { if (k == "data") data = pairs(m); else sd_bus_message_skip(m, "v"); });
      sd_bus_message* s = nullptr;
      if (sd_bus_call_method(bus, NM, path, Conn, "GetSecrets", nullptr, &s, "s", "vpn") >= 0) each(s, [&](const string& k, sd_bus_message* m) { if (k == "secrets") secrets = pairs(m); else sd_bus_message_skip(m, "v"); });
      sd_bus_message_unref(s);
      return !data.empty();
    });
  }
  // Hands NetworkManager its own settings back with these in place of the old ones. Passwords go over the bus, never on a command line.
  bool write(const string& uuid) const {
    return with(uuid, [&](sd_bus* bus, const char* path, sd_bus_message* open) {
      sd_bus_message *to = nullptr, *reply = nullptr;
      bool ok = sd_bus_message_new_method_call(bus, &to, NM, path, Conn, "Update") >= 0 && sd_bus_message_open_container(to, 'a', "{sa{sv}}") >= 0 && sd_bus_message_enter_container(open, 'a', "{sa{sv}}") >= 0;
      while (ok && sd_bus_message_enter_container(open, 'e', "sa{sv}") > 0) {
        const char* group = "";
        ok = sd_bus_message_read(open, "s", &group) >= 0 && sd_bus_message_open_container(to, 'e', "sa{sv}") >= 0 && sd_bus_message_append(to, "s", group) >= 0;
        if (ok && strcmp(group, "vpn")) ok = sd_bus_message_copy(to, open, false) >= 0;
        else if (ok) {
          ok = sd_bus_message_open_container(to, 'a', "{sv}") >= 0 && sd_bus_message_enter_container(open, 'a', "{sv}") >= 0;
          while (ok && sd_bus_message_enter_container(open, 'e', "sv") > 0) {
            const char* k = "";
            sd_bus_message_read(open, "s", &k);
            if (!strcmp(k, "data") || !strcmp(k, "secrets")) sd_bus_message_skip(open, "v");
            else ok = sd_bus_message_open_container(to, 'e', "sv") >= 0 && sd_bus_message_append(to, "s", k) >= 0 && sd_bus_message_copy(to, open, false) >= 0 && sd_bus_message_close_container(to) >= 0;
            sd_bus_message_exit_container(open);
          }
          sd_bus_message_exit_container(open);
          put(to, "data", data);
          if (!secrets.empty()) put(to, "secrets", secrets);
          sd_bus_message_close_container(to);
        }
        sd_bus_message_close_container(to);
        sd_bus_message_exit_container(open);
      }
      ok = ok && sd_bus_message_close_container(to) >= 0 && sd_bus_call(bus, to, 10000000, nullptr, &reply) >= 0;
      sd_bus_message_unref(to); sd_bus_message_unref(reply);
      return ok;
    });
  }

 private:
  static constexpr const char *NM = "org.freedesktop.NetworkManager", *Conn = "org.freedesktop.NetworkManager.Settings.Connection";
  static bool with(const string& uuid, std::function<bool(sd_bus*, const char*, sd_bus_message*)> f) {
    sd_bus* bus = nullptr;
    if (sd_bus_open_system(&bus) < 0) return false;
    sd_bus_set_method_call_timeout(bus, 5000000);
    const char* path = nullptr;
    sd_bus_message *found = nullptr, *open = nullptr;
    bool ok = sd_bus_call_method(bus, NM, "/org/freedesktop/NetworkManager/Settings", "org.freedesktop.NetworkManager.Settings", "GetConnectionByUuid", nullptr, &found, "s", uuid.c_str()) >= 0 && sd_bus_message_read(found, "o", &path) >= 0
      && sd_bus_call_method(bus, NM, path, Conn, "GetSettings", nullptr, &open, "") >= 0 && f(bus, path, open);
    sd_bus_message_unref(found); sd_bus_message_unref(open);
    sd_bus_flush_close_unref(bus);
    return ok;
  }
  static void each(sd_bus_message* m, std::function<void(const string&, sd_bus_message*)> f) {  // the entries of the group "vpn"
    if (sd_bus_message_enter_container(m, 'a', "{sa{sv}}") < 0) return;
    while (sd_bus_message_enter_container(m, 'e', "sa{sv}") > 0) {
      const char* group = "";
      sd_bus_message_read(m, "s", &group);
      if (strcmp(group, "vpn")) sd_bus_message_skip(m, "a{sv}");
      else {
        sd_bus_message_enter_container(m, 'a', "{sv}");
        while (sd_bus_message_enter_container(m, 'e', "sv") > 0) { const char* k = ""; sd_bus_message_read(m, "s", &k); f(k, m); sd_bus_message_exit_container(m); }
        sd_bus_message_exit_container(m);
      }
      sd_bus_message_exit_container(m);
    }
  }
  static std::map<string, string> pairs(sd_bus_message* m) {
    std::map<string, string> v;
    if (sd_bus_message_enter_container(m, 'v', "a{ss}") < 0) { sd_bus_message_skip(m, "v"); return v; }
    sd_bus_message_enter_container(m, 'a', "{ss}");
    const char *k, *s;
    while (sd_bus_message_read(m, "{ss}", &k, &s) > 0) v[k] = s;
    sd_bus_message_exit_container(m);
    sd_bus_message_exit_container(m);
    return v;
  }
  static void put(sd_bus_message* m, const char* name, const std::map<string, string>& v) {
    sd_bus_message_open_container(m, 'e', "sv");
    sd_bus_message_append(m, "s", name);
    sd_bus_message_open_container(m, 'v', "a{ss}");
    sd_bus_message_open_container(m, 'a', "{ss}");
    for (auto& [k, s] : v) sd_bus_message_append(m, "{ss}", k.c_str(), s.c_str());
    for (int i = 0; i < 3; i++) sd_bus_message_close_container(m);
  }
};

}  // namespace perch
