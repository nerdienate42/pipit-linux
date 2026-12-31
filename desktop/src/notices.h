// Notifications: takes them from every program through the standard interface (org.freedesktop.Notifications).
#pragma once
#include "perch.h"
#include <algorithm>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <systemd/sd-bus.h>

namespace perch {

struct Notice {
  unsigned id = 0;
  string app, icon, title, text, open;                 // app: the name of its .desktop file, or what the program calls itself
  vector<std::pair<string, string>> actions;           // key and label
  int urgency = 1;
  bool passing = false, ring = false, silent = false;  // passing: not kept. ring: an alarm, from the panel itself
  time_t when = 0;
  int stay = 0;                                        // milliseconds, 0: as usual
  std::shared_ptr<cairo_surface_t> picture;
};

class Notices {
 public:
  vector<Notice> list;                                 // the newest first
  std::function<void(const Notice&, bool)> arrived;    // whether it replaces one that is shown
  std::function<void(unsigned)> gone;
  std::function<void()> changed;

  bool start() {
    load();
    if (sd_bus_open_user(&bus) < 0) { bus = nullptr; return false; }
    static const sd_bus_vtable table[] = {
      SD_BUS_VTABLE_START(0),
      SD_BUS_METHOD("Notify", "susssasa{sv}i", "u", onNotify, SD_BUS_VTABLE_UNPRIVILEGED),
      SD_BUS_METHOD("CloseNotification", "u", "", onClose, SD_BUS_VTABLE_UNPRIVILEGED),
      SD_BUS_METHOD("GetCapabilities", "", "as", onCapabilities, SD_BUS_VTABLE_UNPRIVILEGED),
      SD_BUS_METHOD("GetServerInformation", "", "ssss", onInformation, SD_BUS_VTABLE_UNPRIVILEGED),
      SD_BUS_SIGNAL("NotificationClosed", "uu", 0),
      SD_BUS_SIGNAL("ActionInvoked", "us", 0),
      SD_BUS_VTABLE_END};
    sd_bus_add_object_vtable(bus, nullptr, Path, Name, table, this);
    if (sd_bus_request_name(bus, Name, SD_BUS_NAME_REPLACE_EXISTING | SD_BUS_NAME_ALLOW_REPLACEMENT) < 0) fprintf(stderr, "perch-panel: another program shows the notifications\n");
    App::get().watch(sd_bus_get_fd(bus), [this] { pump(); });
    pump();
    return true;
  }
  unsigned add(Notice n, unsigned replaces = 0) {
    n.when = time(nullptr);
    bool known = false;
    if (replaces) for (auto i = list.begin(); i != list.end(); ++i) if (i->id == replaces) { list.erase(i); known = true; break; }
    n.id = replaces ? replaces : ++last;
    list.insert(list.begin(), n);
    if (list.size() > 60) list.resize(60);
    if (arrived) arrived(n, known);
    store();
    return n.id;
  }
  // reason: 1 its time is over, 2 the user is done with it, 3 the program took it back
  void close(unsigned id, unsigned reason) {
    for (auto i = list.begin(); i != list.end(); ++i) if (i->id == id) { list.erase(i); break; }
    if (gone) gone(id);
    if (bus) { sd_bus_emit_signal(bus, Path, Name, "NotificationClosed", "uu", id, reason); sd_bus_flush(bus); }
    store();
  }
  void expired(unsigned id) {  // leaves the screen; the notification centre keeps it
    for (auto& n : list) if (n.id == id) { if (n.passing) return close(id, 1); break; }
    if (bus) { sd_bus_emit_signal(bus, Path, Name, "NotificationClosed", "uu", id, 1u); sd_bus_flush(bus); }
  }
  void act(unsigned id, const string& key) { if (bus) { sd_bus_emit_signal(bus, Path, Name, "ActionInvoked", "us", id, key.c_str()); sd_bus_flush(bus); } }
  void clear() { auto all = list; for (auto& n : all) if (!n.ring) close(n.id, 2); }

 private:
  static constexpr const char *Path = "/org/freedesktop/Notifications", *Name = "org.freedesktop.Notifications";
  sd_bus* bus = nullptr;
  unsigned last = 0;
  void pump() { while (bus && sd_bus_process(bus, nullptr) > 0) {} }

  static string plain(const string& s) {  // the text may carry a little HTML
    string o;
    for (size_t i = 0; i < s.size(); i++) {
      if (s[i] == '<') { size_t e = s.find('>', i); if (e != string::npos && i + 1 < s.size() && (isalpha((unsigned char)s[i + 1]) || s[i + 1] == '/')) { if (s.compare(i, 3, "<br") == 0) o += '\n'; i = e; continue; } }
      if (s[i] == '&') {
        bool hit = false;
        for (auto& [k, v] : {std::pair{"&amp;", "&"}, {"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&apos;", "'"}, {"&#39;", "'"}}) if (s.compare(i, strlen(k), k) == 0) { o += v; i += strlen(k) - 1; hit = true; break; }
        if (hit) continue;
      }
      o += s[i];
    }
    return trim(o);
  }
  static std::shared_ptr<cairo_surface_t> pixels(sd_bus_message* m) {
    int w = 0, h = 0, stride = 0, alpha = 0, bits = 0, channels = 0;
    const void* data = nullptr;
    size_t n = 0;
    if (sd_bus_message_enter_container(m, 'r', "iiibiiay") < 0) return nullptr;
    int ok = sd_bus_message_read(m, "iiibii", &w, &h, &stride, &alpha, &bits, &channels);
    if (ok >= 0) ok = sd_bus_message_read_array(m, 'y', &data, &n);
    sd_bus_message_exit_container(m);
    if (ok < 0 || w <= 0 || h <= 0 || w > 2048 || h > 2048 || bits != 8 || channels < 3 || channels > 4 || stride < w * channels || n < size_t(stride) * size_t(h - 1) + size_t(w * channels)) return nullptr;
    cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    unsigned char* to = cairo_image_surface_get_data(s);
    int row = cairo_image_surface_get_stride(s);
    for (int y = 0; y < h; y++) {
      const unsigned char* p = (const unsigned char*)data + size_t(y) * size_t(stride);
      unsigned* q = (unsigned*)(to + y * row);
      for (int x = 0; x < w; x++, p += channels) { unsigned a = channels == 4 ? p[3] : 255; q[x] = a << 24 | p[0] * a / 255 << 16 | p[1] * a / 255 << 8 | p[2] * a / 255; }
    }
    cairo_surface_mark_dirty(s);
    return {s, cairo_surface_destroy};
  }
  static int onNotify(sd_bus_message* m, void* self, sd_bus_error*) {
    const char *app, *icon, *title, *text;
    unsigned replaces;
    Notice n;
    int e = sd_bus_message_read(m, "susss", &app, &replaces, &icon, &title, &text);
    if (e < 0) return e;
    n.app = app; n.icon = icon; n.title = plain(title); n.text = plain(text);
    char** acts = nullptr;
    if (sd_bus_message_read_strv(m, &acts) >= 0 && acts) {
      for (char** a = acts; a[0] && a[1]; a += 2) n.actions.push_back({a[0], a[1]});
      for (char** a = acts; *a; a++) free(*a);
      free(acts);
    }
    if ((e = sd_bus_message_enter_container(m, 'a', "{sv}")) < 0) return e;
    while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
      const char *k, *type = nullptr;
      char kind;
      sd_bus_message_read(m, "s", &k);
      string key = k;
      sd_bus_message_peek_type(m, &kind, &type);
      string is = type ? type : "";
      sd_bus_message_enter_container(m, 'v', is.c_str());
      if (is == "s") {
        const char* s;
        sd_bus_message_read(m, "s", &s);
        if (key == "desktop-entry") n.app = s;
        else if (key == "image-path" || key == "image_path") n.icon = s;
        else if (key == "x-perch-open") n.open = s;
      } else if (is == "y") { unsigned char b; sd_bus_message_read(m, "y", &b); if (key == "urgency") n.urgency = std::min<int>(b, 2); }
      else if (is == "b") { int b; sd_bus_message_read(m, "b", &b); if (key == "transient") n.passing = b; else if (key == "suppress-sound") n.silent = b; }
      else if (is == "(iiibiiay)" && (key == "image-data" || key == "image_data" || (key == "icon_data" && !n.picture))) n.picture = pixels(m);
      else sd_bus_message_skip(m, is.c_str());
      sd_bus_message_exit_container(m);
      sd_bus_message_exit_container(m);
    }
    sd_bus_message_exit_container(m);
    int stay = -1;
    sd_bus_message_read(m, "i", &stay);
    if (stay > 0) n.stay = std::clamp(stay, 2000, 30000);
    if (stay == 0) n.urgency = 2;
    if (n.icon.rfind("file://", 0) == 0) n.icon = n.icon.substr(7);
    return sd_bus_reply_method_return(m, "u", static_cast<Notices*>(self)->add(n, replaces));
  }
  static int onClose(sd_bus_message* m, void* self, sd_bus_error*) {
    unsigned id;
    int e = sd_bus_message_read(m, "u", &id);
    if (e < 0) return e;
    static_cast<Notices*>(self)->close(id, 3);
    return sd_bus_reply_method_return(m, "");
  }
  static int onCapabilities(sd_bus_message* m, void*, sd_bus_error*) { return sd_bus_reply_method_return(m, "as", 5, "body", "actions", "icon-static", "persistence", "body-markup"); }
  static int onInformation(sd_bus_message* m, void*, sd_bus_error*) { return sd_bus_reply_method_return(m, "ssss", "Perch", "Pipit Linux", PERCH_VERSION, "1.2"); }

  // They outlive a restart of the desktop, but not a logout
  static string place() { const char* d = getenv("XDG_RUNTIME_DIR"); return d ? string(d) + "/perch-notices" : ""; }
  void store() {
    if (changed) changed();
    if (place().empty()) return;
    string s;
    auto flat = [](string t) { for (char& c : t) if (c == '\t') c = ' '; else if (c == '\n') c = '\x01'; return t; };
    for (auto& n : list) if (!n.ring && !n.passing) s += std::to_string((long long)n.when) + "\t" + flat(n.app) + "\t" + flat(n.icon) + "\t" + flat(n.title) + "\t" + flat(n.text) + "\t" + flat(n.open) + "\t.\n";
    if (s == kept) return;
    kept = s;
    std::error_code e;
    if (writeFile(place(), s)) std::filesystem::permissions(place(), std::filesystem::perms::owner_read | std::filesystem::perms::owner_write, e);
  }
  string kept;
  void load() {
    if (place().empty()) return;
    for (auto& l : split(readFile(place()), '\n')) {
      auto f = split(l, '\t');
      if (f.size() < 7) continue;
      for (auto& t : f) for (char& c : t) if (c == '\x01') c = '\n';
      Notice n;
      n.id = ++last; n.when = time_t(atoll(f[0].c_str())); n.app = f[1]; n.icon = f[2]; n.title = f[3]; n.text = f[4]; n.open = f[5];
      list.push_back(n);
    }
  }
};

}  // namespace perch
