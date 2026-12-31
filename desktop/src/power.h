// Battery, mains and lid, as the kernel tells about them.
#pragma once
#include "perch.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <dirent.h>

namespace perch {

struct Power {
  int percent = -1;        // -1: no battery
  bool charging = false, plugged = true, full = false;
  int minutes = -1;        // until it is empty or full
  int health = -1;         // what it holds today, in percent of what it held when it was new
  bool operator==(const Power&) const = default;
  bool battery() const { return percent >= 0; }
  string left() const {  // "2 h 10 min"
    if (minutes < 0) return "";
    int m = minutes >= 60 ? (minutes + 5) / 10 * 10 : minutes;
    return m >= 60 ? std::to_string(m / 60) + " h" + (m % 60 ? " " + std::to_string(m % 60) + " min" : "") : std::to_string(std::max(1, m)) + " min";
  }
  string state() const { return full ? "Full" : charging ? "Charging" + (minutes > 0 ? ", full in " + left() : "") : plugged ? "Plugged in, not charging" : minutes > 0 ? "About " + left() + " left" : "On battery"; }

  static string folder() { const char* f = getenv("PERCH_POWER"); return f && *f ? f : "/sys/class/power_supply"; }  // another one for tests
  static Power read() {
    Power p;
    bool online = false, mains = false;
    double now = 0, all = 0, made = 0, rate = 0;  // laptops can have two batteries
    int n = 0, sum = 0;
    if (DIR* d = opendir(folder().c_str())) {
      while (dirent* e = readdir(d)) {
        string at = folder() + "/" + e->d_name + "/";
        if (e->d_name[0] == '.') continue;
        auto num = [&](const char* f) { return std::abs(atof(readFile(at + f).c_str())); };
        string type = trim(readFile(at + "type"));
        if (type == "Mains" || type.rfind("USB", 0) == 0) { mains = true; online |= num("online") > 0; continue; }
        if (type != "Battery" || trim(readFile(at + "scope")) == "Device") continue;  // that of a mouse
        string c = trim(readFile(at + "capacity")), s = trim(readFile(at + "status"));
        if (c.empty()) continue;
        n++; sum += atoi(c.c_str());
        p.charging |= s == "Charging"; p.full |= s == "Full";
        if (s != "Discharging") p.plugged = true; else if (n == 1) p.plugged = false;
        // Either in energy or in charge
        bool energy = !readFile(at + "energy_now").empty();
        now += num(energy ? "energy_now" : "charge_now"); all += num(energy ? "energy_full" : "charge_full"); made += num(energy ? "energy_full_design" : "charge_full_design");
        rate += num(energy ? "power_now" : "current_now");
      }
      closedir(d);
    }
    if (!n) return p;
    p.percent = std::clamp(all > 0 ? int(std::lround(now / all * 100)) : sum / n, 0, 100);
    if (n == 1) p.percent = std::clamp(sum, 0, 100);
    if (mains) p.plugged = online || p.charging;
    if (p.charging || !p.plugged) p.full = false;
    if (rate > 1000 && all > 0 && (p.charging || !p.plugged)) { double h = (p.charging ? all - now : now) / rate; if (h > 0 && h < 48) p.minutes = int(h * 60); }
    if (made > 0 && all > 0) p.health = std::clamp(int(std::lround(all / made * 100)), 1, 100);
    return p;
  }
  static string lidFile() {
    if (const char* f = getenv("PERCH_LID")) return f;
    string found;
    if (DIR* d = opendir("/proc/acpi/button/lid")) { while (dirent* e = readdir(d)) if (e->d_name[0] != '.') found = string("/proc/acpi/button/lid/") + e->d_name + "/state"; closedir(d); }
    return found;
  }
  // QEMU's virtio graphics card, which UTM has too, comes back from sleep without a picture
  static bool virtioCard() {
    bool found = false;
    if (DIR* d = opendir("/sys/bus/virtio/drivers/virtio_gpu")) { while (dirent* e = readdir(d)) found |= string(e->d_name).rfind("virtio", 0) == 0; closedir(d); }
    return found;
  }
  static bool canSleep() { static bool can = readFile("/sys/power/state").find_first_of("mf") != string::npos && !virtioCard(); return can; }

  // What Settings, Power chose. Times in minutes, 0 is never
  static int screenOff(bool plugged) { return std::clamp(config::getInt(plugged ? "screenoff" : "screenoffbattery", plugged ? 15 : 5), 0, 600); }
  static int sleepAfter(bool plugged) { return std::clamp(config::getInt(plugged ? "sleepafter" : "sleepbattery", plugged ? 0 : 15), 0, 600); }
};

}  // namespace perch
