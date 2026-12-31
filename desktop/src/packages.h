// Looks into the package database, for the launcher and the store. Nothing here needs root or changes anything.
#pragma once
#include "perch.h"
#include <set>

namespace perch {

// What goes when a package is removed; why: it cannot go
inline void whatGoes(const string& package, std::function<void(vector<string> others, string why)> f) {
  App::get().exec({"env", "LC_ALL=C", "apt-get", "-s", "remove", package}, [package, f](string o, int st) {
    vector<string> others;
    string why = st ? "The package manager could not work out how to remove it." : "";
    if (package == "perch-desktop" || package == "pipit-base") why = "It is a part of Pipit.";
    for (auto& s : split(o, '\n')) if (s.rfind("Remv ", 0) == 0) {
      string p = split(s, ' ')[1];
      if (p == "perch-desktop" || p == "pipit-base") why = "Pipit needs it."; else if (p != package) others.push_back(p);
    }
    f(others, why);
  });
}
inline string goingToo(const vector<string>& others) {
  if (others.empty()) return "Your documents and settings stay.";
  return "This also removes " + (others.size() > 2 ? std::to_string(others.size()) + " packages that need it" : others[0] + (others.size() > 1 ? " and " + others[1] : "")) + ".";
}
inline std::set<string> installedPackages() {
  std::set<string> v;
  string name;
  for (auto& l : split(readFile("/var/lib/dpkg/status"), '\n')) {
    if (l.rfind("Package: ", 0) == 0) name = l.substr(9);
    else if (l.rfind("Status: ", 0) == 0 && l.find(" installed") != string::npos) v.insert(name);
  }
  return v;
}
inline vector<string> appTask(const string& reason, const string& task, const string& package) {
  return {"env", "PERCH_REASON=" + reason, "SUDO_ASKPASS=/usr/bin/perch-askpass", "sudo", "-A", "/usr/lib/perch/admin", task, package};
}
// Why such a task did not work, empty if the user just did not want to
inline string taskTrouble(const string& o) {
  if (o.find("sudoers") != string::npos || o.find("may not run") != string::npos) return "Only an administrator can do this.";
  if (o.find("askpass") != string::npos || o.find("password") != string::npos) return "";
  return "Details are in /run/perch-app/log.";
}

}  // namespace perch
