// Blends all windows into one picture with OpenGL: shadows, round corners, glass, animations.
#pragma once
#include "perch.h"
#include <X11/extensions/Xdamage.h>

using perch::XWindow;
using std::vector;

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
  // A few boxes that never overlap
  struct Region {
    vector<Box> boxes;
    void add(Box b);
    void add(const Region& r) { for (auto& b : r.boxes) add(b); }
    bool touches(Box b) const { for (auto& r : boxes) if (!meet(r, b).empty()) return true; return false; }
    bool empty() const { return boxes.empty(); }
    void clear() { boxes.clear(); }
  };
  void syncTree();
  void readGlass(Win& w);
  void bind(Win& w);
  void release(Win& w);
  void dropOld(Win& w);
  perch::Rect shownAt(const Win& w) const;
  Box extent(const Win& w) const;
  void draw(Win& w, Box clip);
  void blur(Box area, unsigned source);
  Box glassNeed(const Win& w) const;     // what the live glass of a window looks at, empty without any
  void keepBlur(Win& w, Box area);
  void hurt(Win& w);                     // the window looks different everywhere it reaches
  void judge(bool moving, double took);  // whether the graphics chip keeps up
  bool plainGlass() const;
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
  double now = 0;                        // the clock of the animations
  long long real = 0, fadeFrom = 0, holdUntil = 0, endFrom = 0, started = 0;
  bool nudging = false;
  int nudgeDir = 0;
  long long nudgeFrom = 0;
  std::map<XWindow, bool> silent;
  std::map<XWindow, long long> morphs;
  Region damage, changed;                // damage: to be drawn anew. changed: at the very bottom, for everybody
  Region past[4];                        // what the last frames drew, for the older buffers of the screen
  int W = 0, H = 0, damageBase = 0;
  long long lastFrame = 0;
  bool scheduled = false;
  // Frames keep to the beat of the screen: the next one is drawn once the last one is seen
  bool paced = false, awaiting = false;
  int swapEvent = 0, missed = 0, slowRun = 0, frameRun = 0;
  long long swapped = 0, lastUst = 0;
  double period = 0, tookSum = 0;
  bool lean = false;                     // too slow for live glass
  struct { bool on = false; double x = 0, y = 0, w = 0, h = 0, a = 0; int tx = 0, ty = 0, tw = 0, th = 0; } pre;
};
