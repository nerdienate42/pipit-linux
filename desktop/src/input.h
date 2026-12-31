// Mouse and trackpad settings, given to the X server's libinput driver: now, and to every device that is plugged in later.
#pragma once
#include "perch.h"
#include <X11/Xatom.h>
#include <X11/extensions/XInput2.h>
#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace perch {

struct Pointers {
  int opcode = -1;

  void start() {
    App& a = App::get();
    int ev, err, major = 2, minor = 2;
    if (!XQueryExtension(a.dpy, "XInputExtension", &opcode, &ev, &err) || XIQueryVersion(a.dpy, &major, &minor) != Success) { opcode = -1; return; }
    unsigned char bits[XIMaskLen(XI_HierarchyChanged)] = {};
    XISetMask(bits, XI_HierarchyChanged);
    XIEventMask m{XIAllDevices, sizeof bits, bits};
    XISelectEvents(a.dpy, a.root, &m, 1);
    apply();
  }
  bool event(XEvent& e) {
    if (opcode < 0 || e.type != GenericEvent || e.xcookie.extension != opcode) return false;
    if (XGetEventData(e.xcookie.display, &e.xcookie)) {
      if (e.xcookie.evtype == XI_HierarchyChanged && static_cast<XIHierarchyEvent*>(e.xcookie.data)->flags & XIDeviceEnabled) App::get().later([this] { apply(); });
      XFreeEventData(e.xcookie.display, &e.xcookie);
    }
    return true;
  }
  // Changes a property only where the device has it, in the form it has there
  static void give(int device, const char* name, int format, const void* value) {
    App& a = App::get();
    Atom t = None, prop = a.atom(name);
    int f = 0;
    unsigned long n = 0, left = 0;
    unsigned char* d = nullptr;
    if (XIGetProperty(a.dpy, device, prop, 0, 1, False, AnyPropertyType, &t, &f, &n, &left, &d) != Success) return;
    if (d && f == format && n == 1 && memcmp(d, value, size_t(format / 8))) XIChangeProperty(a.dpy, device, prop, t, f, PropModeReplace, (unsigned char*)value, 1);
    if (d) XFree(d);
  }
  void apply() {
    if (opcode < 0) return;
    App& a = App::get();
    unsigned char natural = config::get("naturalscroll", "on") == "on", tap = config::get("tapclick", "on") == "on";
    float speed = float(std::clamp(atof(config::get("pointerspeed", "0").c_str()), -1.0, 1.0));
    int n = 0;
    XIDeviceInfo* all = XIQueryDevice(a.dpy, XIAllDevices, &n);
    for (int i = 0; all && i < n; i++) if (all[i].use == XISlavePointer || all[i].use == XIFloatingSlave) {
      give(all[i].deviceid, "libinput Natural Scrolling Enabled", 8, &natural);
      give(all[i].deviceid, "libinput Tapping Enabled", 8, &tap);
      give(all[i].deviceid, "libinput Accel Speed", 32, &speed);
    }
    if (all) XIFreeDeviceInfo(all);
    XFlush(a.dpy);
  }
};

// What GTK programs and Firefox follow while they run: pointer size, text size, light or dark (freedesktop.org XSETTINGS)
struct ToolkitSettings {
  XWindow owner = 0;
  string sent;
  unsigned serial = 0;

  void start() {
    App& a = App::get();
    owner = XCreateSimpleWindow(a.dpy, a.root, -10, -10, 1, 1, 0, 0, 0);
    apply();
    Atom sel = a.atom("_XSETTINGS_S0");
    XSetSelectionOwner(a.dpy, sel, owner, CurrentTime);
    XEvent e{};
    e.xclient.type = ClientMessage;
    e.xclient.window = a.root;
    e.xclient.message_type = a.atom("MANAGER");
    e.xclient.format = 32;
    e.xclient.data.l[1] = long(sel);
    e.xclient.data.l[2] = long(owner);
    XSendEvent(a.dpy, a.root, False, StructureNotifyMask, &e);
  }
  void apply() {
    if (!owner) return;
    App& a = App::get();
    string body;
    unsigned count = 0;
    auto put = [&](const void* p, size_t n) { body.append(static_cast<const char*>(p), n); body.append((4 - n % 4) % 4, '\0'); };
    auto head = [&](unsigned char type, const char* name) {
      unsigned char h[2] = {type, 0};
      unsigned short len = (unsigned short)strlen(name);
      unsigned zero = 0;
      body.append((char*)h, 2); body.append((char*)&len, 2);
      put(name, len);
      body.append((char*)&zero, 4);
      count++;
    };
    auto number = [&](const char* name, int v) { head(0, name); put(&v, 4); };
    auto text = [&](const char* name, const string& v) { head(1, name); unsigned n = unsigned(v.size()); put(&n, 4); put(v.data(), n); };
    text("Gtk/CursorThemeName", "Adwaita");
    number("Gtk/CursorThemeSize", int(24 * a.scale));
    text("Gtk/DecorationLayout", "close,minimize,maximize:");
    text("Net/ThemeName", config::get("mode") == "dark" ? "Adwaita-dark" : "Adwaita");
    text("Net/IconThemeName", "Adwaita");
    number("Xft/Antialias", 1);
    number("Xft/DPI", int(96 * 1024 * a.scale));
    number("Xft/Hinting", 1);
    text("Xft/HintStyle", "hintslight");
    text("Xft/RGBA", "none");
    if (body == sent) return;
    sent = body;
    string all;
    unsigned one = 1;
    all.push_back(*(char*)&one ? 0 : 1);  // the byte order that follows
    all.append(3, '\0');
    serial++;
    all.append((char*)&serial, 4); all.append((char*)&count, 4);
    all += body;
    Atom p = a.atom("_XSETTINGS_SETTINGS");
    XChangeProperty(a.dpy, owner, p, p, 8, PropModeReplace, (unsigned char*)all.data(), int(all.size()));
    XFlush(a.dpy);
  }
};

}  // namespace perch
