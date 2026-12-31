// Blends all windows into one picture with OpenGL: shadows, round corners, glass, animations.
#pragma once
#include "perch.h"
#include <X11/extensions/Xdamage.h>

using perch::XWindow;

struct Look {               // how the window manager wants a top-level window drawn
  double radius = 0;        // rounded corners of the whole window
  double shadow = 0;        // 0 none, 1 focused window
  bool border = false;
  XWindow content = 0;      // the client inside a frame, or 0
  int cx = 0, cy = 0;       // where the client sits
};
enum class Leave { Cut, Fade, Minimize, Slide, Unlock };
enum class Arrive { Open, Dock, Slide };

class Compositor {
 public:
  Compositor();
  ~Compositor();
  bool start();                         // false: no usable OpenGL, windows stay unblended
  bool on() const { return active; }
  bool event(XEvent& e);
  void frame();                         // draws if anything changed
  void refresh() { treeDirty = true; }  // stacking or looks may have changed
  void damageAll();
  // spot: the window's icon in the dock. dir: 1 if the workspaces move to the left
  void leaving(XWindow w, Leave how, int dir = 0, perch::Rect spot = {}) { exits[w] = {how, dir, spot}; }
  void arriving(XWindow w, Arrive how, int dir = 0, perch::Rect spot = {}) { arrivals[w] = {how, dir, spot}; }
  void crossfade(bool newWallpaper);     // to what the next frames look like, for a change of colours
  void nudge(int dir) { nudgeDir = dir; nudging = true; nudgeFrom = 0; treeDirty = true; }  // the wallpaper leans along when the workspace changes
  void end(bool on);                     // fades to black before the session goes
  void quiet(XWindow w) { silent[w] = true; }   // next appearance without animation
  void morph(XWindow w);  // its next change of size is shown as a movement
  void preview(bool show, int x = 0, int y = 0, int w = 0, int h = 0);
  std::function<Look(XWindow)> look;
  bool software = false;

 private:
  struct Win;
  struct Box { int x1 = 0, y1 = 0, x2 = 0, y2 = 0; bool empty() const { return x2 <= x1 || y2 <= y1; } };
  static Box join(Box a, Box b);
  static Box meet(Box a, Box b);
  void syncTree();
  void readGlass(Win& w);
  void bind(Win& w);
  void release(Win& w);
  void dropOld(Win& w);
  perch::Rect shownAt(const Win& w) const;
  Box extent(const Win& w) const;
  void draw(Win& w, Box clip);
  void blur(Box area, unsigned source);
  void updateWallpaperBlur(Win& w);
  void scissor(Box b);
  void resize();
  bool active = false, treeDirty = true;
  std::vector<std::unique_ptr<Win>> wins;
  struct Exit { Leave how; int dir; perch::Rect spot; };
  struct Entry { Arrive how; int dir; perch::Rect spot; };
  std::map<XWindow, Exit> exits;
  std::map<XWindow, Entry> arrivals;
  double span(const Win& w) const;       // how long its animation takes
  void tick();
  void captureRoot();
  bool primed = false, waking = false, fading = false, ending = false;
  long long real = 0, now = 0, fadeFrom = 0, holdUntil = 0, endFrom = 0, started = 0;  // now: the clock of the animations
  bool nudging = false;
  int nudgeDir = 0;
  long long nudgeFrom = 0;
  std::map<XWindow, bool> silent;
  std::map<XWindow, long long> morphs;
  Box damage;
  int W = 0, H = 0, damageBase = 0;
  long long lastFrame = 0;
  bool scheduled = false;
  struct { bool on = false; double x = 0, y = 0, w = 0, h = 0, a = 0; int tx = 0, ty = 0, tw = 0, th = 0; } pre;
};
