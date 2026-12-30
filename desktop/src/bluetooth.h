// Bluetooth through BlueZ on the system bus: the adapter, its devices, and the agent that answers when pairing.
#pragma once
#include "perch.h"
#include <algorithm>
#include <cstring>
#include <systemd/sd-bus.h>

namespace perch {

class Blue {
 public:
  struct Device { string path, name, icon; bool paired = false, connected = false, trusted = false, busy = false, unnamed = false; int battery = -1, signal = -999; };
  struct Question {
    enum Kind { Confirm, Allow, ShowCode, EnterPin, EnterKey } kind;
    string device, code;
    std::function<void(bool, string)> answer;  // unused by ShowCode
  };
  std::function<void()> changed;
  std::function<void(Question)> ask;      // only when the agent is on
  std::function<void()> withdrawn;        // the question is no longer of interest
  std::function<void(string)> failed;
  bool ready = false, powered = false, scanning = false;
  string adapter;
  vector<Device> devices;

  static bool hardware() { return getenv("PERCH_TEST_BUS") || !readDir("/sys/class/bluetooth").empty(); }
  ~Blue() { if (bus) { if (scanning) call(adapter, "org.bluez.Adapter1", "StopDiscovery"); sd_bus_flush_close_unref(bus); } }

  bool open(bool agent) {
    if (bus) { load(); return true; }
    const char* test = getenv("PERCH_TEST_BUS");  // the tests bring their own BlueZ
    if ((test ? sd_bus_open_user(&bus) : sd_bus_open_system(&bus)) < 0) { bus = nullptr; return false; }
    App::get().watch(sd_bus_get_fd(bus), [this] { pump(); });
    for (const char* m : {"type='signal',sender='org.bluez',interface='org.freedesktop.DBus.Properties'", "type='signal',sender='org.bluez',interface='org.freedesktop.DBus.ObjectManager'"})
      sd_bus_add_match_async(bus, nullptr, m, [](sd_bus_message*, void* u, sd_bus_error*) { static_cast<Blue*>(u)->soon(); return 0; }, nullptr, this);
    sd_bus_add_match_async(bus, nullptr, "type='signal',sender='org.freedesktop.DBus',member='NameOwnerChanged',arg0='org.bluez'", [](sd_bus_message*, void* u, sd_bus_error*) { auto* b = static_cast<Blue*>(u); b->registered = false; b->soon(); return 0; }, nullptr, this);
    if (agent) {
      wantsAgent = true;
      sd_bus_add_object_vtable(bus, nullptr, Path, "org.bluez.Agent1", table(), this);
    }
    load();
    return true;
  }
  void power(bool on) {
    if (on) App::get().exec({"rfkill", "unblock", "bluetooth"}, [this](string, int) { set(adapter, "org.bluez.Adapter1", "Powered", true); });
    else set(adapter, "org.bluez.Adapter1", "Powered", false);
  }
  void scan(bool on) {  // others can see this computer for as long as it looks for them
    if (!bus || !powered || on == scanning) return;
    scanning = on;
    set(adapter, "org.bluez.Adapter1", "Discoverable", on);
    call(adapter, "org.bluez.Adapter1", on ? "StartDiscovery" : "StopDiscovery");
  }
  void connect(const string& path) {
    Device* d = find(path);
    if (!d) return;
    busy[path] = true;
    d->busy = true;
    if (d->paired) call(path, "org.bluez.Device1", "Connect", [this, path](string e) { done(path, e, "It did not connect. Is it switched on and near?"); });
    else call(path, "org.bluez.Device1", "Pair", [this, path](string e) {
      if (!e.empty() && e.find("AlreadyExists") == string::npos) { done(path, e, "Pairing did not work. Check that the device is ready to pair."); return; }
      set(path, "org.bluez.Device1", "Trusted", true);
      call(path, "org.bluez.Device1", "Connect", [this, path](string) { done(path, "", ""); });  // phones and the like may refuse, and are still paired
    });
    if (changed) changed();
  }
  void disconnect(const string& path) { call(path, "org.bluez.Device1", "Disconnect"); }
  void cancel(const string& path) { call(path, "org.bluez.Device1", "CancelPairing"); }
  void forget(const string& path) {
    sd_bus_call_method_async(bus, nullptr, "org.bluez", adapter.c_str(), "org.bluez.Adapter1", "RemoveDevice", nullptr, nullptr, "o", path.c_str());
    sd_bus_flush(bus);
  }
  static const char* iconFor(const Device& d) {
    auto has = [&](const char* s) { return d.icon.find(s) != string::npos; };
    return has("head") || has("audio") ? "headphones" : has("mouse") || has("tablet") ? "mouse" : has("keyboard") ? "keyboard" : has("phone") ? "phone" : has("computer") ? "display" : has("printer") ? "printer" : has("gaming") ? "bolt" : "bluetooth";
  }

 private:
  static constexpr const char* Path = "/org/pipit/perch/agent";
  sd_bus* bus = nullptr;
  bool wantsAgent = false, registered = false;
  int timer = 0;
  std::map<string, bool> busy;
  sd_bus_message* pending = nullptr;  // the question being answered

  static vector<string> readDir(const char* p);
  Device* find(const string& path) { for (auto& d : devices) if (d.path == path) return &d; return nullptr; }
  void pump() { while (bus && sd_bus_process(bus, nullptr) > 0) {} }
  void soon() { if (!timer) timer = App::get().timer(120, [this] { timer = 0; load(); }); }
  void done(const string& path, const string& error, const string& say) {
    busy.erase(path);
    if (withdrawn) withdrawn();
    if (!error.empty() && error.find("Canceled") == string::npos && failed) failed(say);
    load();
  }
  void call(const string& path, const char* iface, const char* method, std::function<void(string)> f = nullptr) {
    if (!bus) return;
    auto* k = new std::function<void(string)>(std::move(f));
    sd_bus_message* m = nullptr;
    sd_bus_message_new_method_call(bus, &m, "org.bluez", path.c_str(), iface, method);
    int r = sd_bus_call_async(bus, nullptr, m, [](sd_bus_message* a, void* u, sd_bus_error*) {
      auto* k = static_cast<std::function<void(string)>*>(u);
      const sd_bus_error* e = sd_bus_message_get_error(a);
      if (*k) (*k)(e && e->name ? e->name : "");
      delete k;
      return 0;
    }, k, 90 * 1000000ull);
    sd_bus_message_unref(m);
    if (r < 0) delete k;
    sd_bus_flush(bus);
  }
  void set(const string& path, const char* iface, const char* name, bool v) {
    if (!bus) return;
    sd_bus_call_method_async(bus, nullptr, "org.bluez", path.c_str(), "org.freedesktop.DBus.Properties", "Set", [](sd_bus_message*, void* u, sd_bus_error*) { static_cast<Blue*>(u)->soon(); return 0; }, this, "ssv", iface, name, "b", int(v));
    sd_bus_flush(bus);
  }
  void load() {
    if (!bus) return;
    sd_bus_call_method_async(bus, nullptr, "org.bluez", "/", "org.freedesktop.DBus.ObjectManager", "GetManagedObjects", [](sd_bus_message* m, void* u, sd_bus_error*) { static_cast<Blue*>(u)->read(m); return 0; }, this, "");
    sd_bus_flush(bus);
  }
  void read(sd_bus_message* m) {
    ready = true;
    adapter = "";
    powered = false;
    vector<Device> found;
    if (!sd_bus_message_is_method_error(m, nullptr) && sd_bus_message_enter_container(m, 'a', "{oa{sa{sv}}}") >= 0) {
      while (sd_bus_message_enter_container(m, 'e', "oa{sa{sv}}") > 0) {
        const char* path = "";
        sd_bus_message_read(m, "o", &path);
        Device d;
        d.path = path;
        bool device = false, mine = false, on = false;
        sd_bus_message_enter_container(m, 'a', "{sa{sv}}");
        while (sd_bus_message_enter_container(m, 'e', "sa{sv}") > 0) {
          const char* iface = "";
          sd_bus_message_read(m, "s", &iface);
          bool dev = !strcmp(iface, "org.bluez.Device1"), ad = !strcmp(iface, "org.bluez.Adapter1"), bat = !strcmp(iface, "org.bluez.Battery1");
          device |= dev; mine |= ad;
          sd_bus_message_enter_container(m, 'a', "{sv}");
          bool named = false;
          while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
            const char *key = "", *type = nullptr;
            sd_bus_message_read(m, "s", &key);
            sd_bus_message_peek_type(m, nullptr, &type);
            string t = type ? type : "", k = key;
            if (t == "b") { int v = 0; sd_bus_message_read(m, "v", "b", &v); if (dev && k == "Paired") d.paired = v; if (dev && k == "Connected") d.connected = v; if (dev && k == "Trusted") d.trusted = v; if (ad && k == "Powered") on = v; }
            else if (t == "s") { const char* v = ""; sd_bus_message_read(m, "v", "s", &v); if (dev && k == "Alias") d.name = v; if (dev && k == "Name") named = true; if (dev && k == "Icon") d.icon = v; }
            else if (t == "n") { int16_t v = 0; sd_bus_message_read(m, "v", "n", &v); if (dev && k == "RSSI") d.signal = v; }
            else if (t == "y") { uint8_t v = 0; sd_bus_message_read(m, "v", "y", &v); if (bat && k == "Percentage") d.battery = v; }
            else sd_bus_message_skip(m, "v");
            sd_bus_message_exit_container(m);
          }
          if (dev) d.unnamed = !named;
          sd_bus_message_exit_container(m);
          sd_bus_message_exit_container(m);
        }
        sd_bus_message_exit_container(m);
        sd_bus_message_exit_container(m);
        if (mine && adapter.empty()) { adapter = path; powered = on; }
        if (device && (d.paired || !d.unnamed)) { d.busy = busy.count(d.path); found.push_back(d); }
      }
    }
    if (!powered) scanning = false;
    auto rank = [](const Device& d) { return d.connected ? 0 : d.paired ? 1 : 2; };
    std::stable_sort(found.begin(), found.end(), [&](auto& a, auto& b) { return rank(a) != rank(b) ? rank(a) < rank(b) : lower(a.name) < lower(b.name); });
    devices = std::move(found);
    if (wantsAgent && !registered && !adapter.empty()) {
      registered = true;
      sd_bus_call_method_async(bus, nullptr, "org.bluez", "/org/bluez", "org.bluez.AgentManager1", "RegisterAgent", nullptr, nullptr, "os", Path, "KeyboardDisplay");
      sd_bus_call_method_async(bus, nullptr, "org.bluez", "/org/bluez", "org.bluez.AgentManager1", "RequestDefaultAgent", nullptr, nullptr, "o", Path);
      sd_bus_flush(bus);
    }
    if (changed) changed();
  }

  // ---- the agent

  void reply(bool yes, const string& text) {
    sd_bus_message* m = pending;
    pending = nullptr;
    if (!m) return;
    string method = sd_bus_message_get_member(m);
    if (!yes) sd_bus_reply_method_errorf(m, "org.bluez.Error.Rejected", "Refused");
    else if (method == "RequestPinCode") sd_bus_reply_method_return(m, "s", text.c_str());
    else if (method == "RequestPasskey") sd_bus_reply_method_return(m, "u", unsigned(atoi(text.c_str())));
    else sd_bus_reply_method_return(m, "");
    sd_bus_message_unref(m);
    sd_bus_flush(bus);
  }
  int asked(sd_bus_message* m) {
    string method = sd_bus_message_get_member(m), code;
    if (method == "Release") { registered = false; return sd_bus_reply_method_return(m, ""); }
    if (method == "Cancel") { if (pending) { sd_bus_message_unref(pending); pending = nullptr; } if (withdrawn) withdrawn(); return sd_bus_reply_method_return(m, ""); }
    const char* path = "";
    sd_bus_message_read(m, "o", &path);
    Device* d = find(path);
    string name = d ? d->name : "A device";
    if (method == "DisplayPinCode") { const char* s = ""; sd_bus_message_read(m, "s", &s); code = s; }
    if (method == "DisplayPasskey" || method == "RequestConfirmation") { unsigned n = 0; sd_bus_message_read(m, "u", &n); char b[16]; snprintf(b, sizeof b, "%06u", n); code = b; }
    if (method == "AuthorizeService" && d && d->paired) return sd_bus_reply_method_return(m, "");
    if (!ask) return sd_bus_reply_method_errorf(m, "org.bluez.Error.Rejected", "Refused");
    if (method == "DisplayPinCode" || method == "DisplayPasskey") { ask({Question::ShowCode, name, code, nullptr}); return sd_bus_reply_method_return(m, ""); }
    if (pending) sd_bus_message_unref(pending);
    pending = sd_bus_message_ref(m);
    ask({method == "RequestConfirmation" ? Question::Confirm : method == "RequestPinCode" ? Question::EnterPin : method == "RequestPasskey" ? Question::EnterKey : Question::Allow, name, code, [this](bool y, string t) { reply(y, t); }});
    return 1;
  }
  static const sd_bus_vtable* table() {
    static auto f = [](sd_bus_message* m, void* u, sd_bus_error*) -> int { return static_cast<Blue*>(u)->asked(m); };
    static const sd_bus_message_handler_t h = f;
#define PERCH_METHOD(n, in, out) SD_BUS_METHOD(n, in, out, h, SD_BUS_VTABLE_UNPRIVILEGED)
    static const sd_bus_vtable t[] = {SD_BUS_VTABLE_START(0), PERCH_METHOD("Release", "", ""), PERCH_METHOD("Cancel", "", ""), PERCH_METHOD("RequestPinCode", "o", "s"), PERCH_METHOD("DisplayPinCode", "os", ""),
      PERCH_METHOD("RequestPasskey", "o", "u"), PERCH_METHOD("DisplayPasskey", "ouq", ""), PERCH_METHOD("RequestConfirmation", "ou", ""), PERCH_METHOD("RequestAuthorization", "o", ""), PERCH_METHOD("AuthorizeService", "os", ""), SD_BUS_VTABLE_END};
#undef PERCH_METHOD
    return t;
  }
};

}  // namespace perch

#include <dirent.h>
inline perch::vector<perch::string> perch::Blue::readDir(const char* p) {
  vector<string> v;
  if (DIR* d = opendir(p)) { while (dirent* e = readdir(d)) if (e->d_name[0] != '.') v.push_back(e->d_name); closedir(d); }
  return v;
}
