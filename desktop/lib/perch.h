// libperch: the small UI toolkit shared by every Perch component.
// Raw Xlib for windows and input, cairo for drawing, pango for text.
#pragma once
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <cairo/cairo.h>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace perch {

using std::string;
using std::vector;
using XWindow = ::Window;

struct Color { double r = 0, g = 0, b = 0, a = 1; };
Color rgb(unsigned hex, double a = 1);
Color mix(Color a, Color b, double t);

struct Rect {
  double x = 0, y = 0, w = 0, h = 0;
  bool has(double px, double py) const { return px >= x && py >= y && px < x + w && py < y + h; }
  Rect inset(double d) const { return {x + d, y + d, w - 2 * d, h - 2 * d}; }
  Rect inset(double dx, double dy) const { return {x + dx, y + dy, w - 2 * dx, h - 2 * dy}; }
  Rect meet(const Rect& o) const;
};

struct Theme {
  Color bg, surface, raised, line, ink, dim;      // window contents
  Color accent, onAccent, wash;                   // selection and emphasis
  Color glassInk, glassDim, glassLift;            // on glass: text, secondary text, hovered or grouped areas
  Color hair;                                     // hairline separators, translucent
  Color warn;
  bool dark = false;
};
const Theme& theme();

// ~/.config/perch/perch.conf, plain key=value. Writing notifies every component.
namespace config {
string get(const string& key, const string& fallback = "");
int getInt(const string& key, int fallback);
void set(const string& key, const string& value);
void reload();
}

struct TextStyle {
  double size = 13;
  bool bold = false, mono = false, wrap = false;
  int align = -1;  // -1 left, 0 centre, 1 right
};

// Glass is drawn by the compositor behind the window; the window only says where it is.
enum class Glass { Bar, Dock, Panel, Sidebar, Body, Scrim };
struct GlassRegion { int x, y, w, h, radius, material, shadow; };

class View;
class Canvas {
 public:
  Canvas(cairo_t* c, View* v = nullptr) : cr(c), view(v) {}
  cairo_t* cr;
  View* view;
  // Marks r as glass. Leave the area unpainted (or paint translucently) to see it.
  void glass(Rect r, double radius, Glass material, bool shadow = false);
  void gradient(Rect r, double radius, Color top, Color bottom);
  void erase(Rect r);
  void color(Color c) { cairo_set_source_rgba(cr, c.r, c.g, c.b, c.a); }
  void fill(Rect r, Color c, double radius = 0);
  void stroke(Rect r, Color c, double radius = 0, double width = 1);
  void line(double x1, double y1, double x2, double y2, Color c, double width = 1);
  // Vertically centred in r unless wrapping; ellipsized to fit. Returns the drawn width.
  double text(const string& s, Rect r, Color c, TextStyle st = {});
  double textWidth(const string& s, TextStyle st = {});
  double textHeight(const string& s, double width, TextStyle st = {});
  int textIndexAt(const string& s, double x, TextStyle st = {});
  void icon(const string& name, Rect r, Color ink);  // see icons.cpp
  void image(cairo_surface_t* s, Rect r);
  void clip(Rect r);
  void beginFade() { cairo_push_group(cr); }
  void endFade(double alpha) { cairo_pop_group_to_source(cr); cairo_paint_with_alpha(cr, alpha); }
  void unclip();
  Rect clipRect() const { return clips.empty() ? Rect{-1e6, -1e6, 2e6, 2e6} : clips.back(); }
 private:
  vector<Rect> clips;
};
void drawWallpaper(cairo_t* cr, double w, double h, const string& name);
void drawFlyingBird(cairo_t* cr, double x, double y, double span, double lift, double lean, Color c);  // lift from -1 to 1: where its wings are
double mountainRidge(double x, unsigned seed);  // 0 to 1, the outline of the hills
bool wallpaperDark(const string& name);  // is the top dark, so that white text suits it
const vector<string>& wallpaperNames();

struct Key {
  KeySym sym = 0;
  string text;
  bool ctrl = false, shift = false, alt = false, super = false;
};
struct Mouse {
  enum Type { Press, Release, Move, Wheel } type = Press;
  double x = 0, y = 0;
  int rootX = 0, rootY = 0;  // pixels
  int button = 0, clicks = 1;
  double wheel = 0;          // +1 is down
  bool ctrl = false, shift = false, drag = false;
};

struct MenuItem {
  string label;
  std::function<void()> action = nullptr;  // empty label: separator
  bool enabled = true, checked = false;
  string keys = "";              // shortcut shown on the right
};
struct AppMenu { string title; vector<MenuItem> items; };  // one title in the menu bar

// Single-line text input. Owned by a window, drawn from its paint().
struct TextField {
  string text, placeholder;
  size_t cursor = 0, anchor = 0;
  bool secret = false;
  double scroll = 0;
  std::function<void()> onEnter, onChange;
  void set(const string& s, bool select = false) { text = s; cursor = s.size(); anchor = select ? 0 : cursor; }
  bool key(const Key& k);
  void insert(const string& s);
};

class View {
 public:
  enum Kind { Normal, Popup, Dock, Desktop };
  View(const string& title, double w, double h, Kind kind = Normal, int px = 0, int py = 0);
  virtual ~View();
  View(const View&) = delete;

  void show();
  void hide();
  void redraw() { dirty = true; }
  void setTitle(const string& t);
  void moveResize(int px, int py, int pw, int ph);  // pixels
  void grabInput();                                 // popups: take pointer and keyboard
  void focusField(TextField* f) { focus = f; dirty = true; }

  XWindow xid = 0;
  int px = 0, py = 0, pw = 0, ph = 0;  // pixels
  double w = 0, h = 0;                 // logical units
  bool visible = false, dirty = true, focused = false;
  bool grabs = true;                   // popups: holds the pointer while it is open
  TextField* focus = nullptr;

  virtual void paint(Canvas& c) = 0;
  virtual bool key(const Key&) { return false; }  // false: it means nothing here. For a shortcut the user hears that
  virtual void mouse(const Mouse&) {}
  virtual void resized() {}
  virtual vector<AppMenu> menus() { return {}; }  // shown in the menu bar while the window has focus
  virtual void closeRequest();          // default: quit the app
  virtual void pasted(const string&);   // default: into the focused field

  // Widgets: called from paint(); they draw and register hit areas.
  using Action = std::function<void(const Mouse&)>;
  void zone(const Canvas& c, Rect r, Action press, Action drag = nullptr);
  void wheelZone(const Canvas& c, Rect r, std::function<void(double)> f);
  bool hovering(Rect r) const { return mouseIn && !captured && r.has(mx, my); }
  bool pressing(Rect r) const { return captured && r.has(pressX, pressY); }
  // Unified title bar: window buttons on the left, empty space drags the window. Call before other widgets.
  static constexpr double BarH = 52, LightX = 17, LightD = 16, LightStep = 25, LightsW = 98;  // buttons: left edge, size, distance; room they take
  void titlebar(Canvas& c, Rect r);
  void lights(Canvas& c, double cy);  // the buttons once more, over something drawn after the title bar
  void tell(const char* message, long a = 0, long b = 0, long d = 0);  // to the window manager
  void animate();  // repaint again on the next frame
  enum Style { Plain, Primary, Danger, Flat };
  void button(Canvas& c, Rect r, const string& label, std::function<void()> f, Style s = Plain, bool enabled = true);
  void iconButton(Canvas& c, Rect r, const string& icon, std::function<void()> f, bool enabled = true, bool on = false);
  void field(Canvas& c, Rect r, TextField& f, const string& icon = "");
  // A rounded row of a list or sidebar. Returns the colour for its text.
  Color row(Canvas& c, Rect r, bool selected, bool strong = true);
  void sidebarItem(Canvas& c, Rect r, const string& icon, const string& label, bool on, std::function<void()> f);
  void slider(Canvas& c, Rect r, double value, std::function<void(double)> f);
  void toggle(Canvas& c, Rect r, bool on, std::function<void()> f);
  void scrollbar(Canvas& c, Rect view, double& offset, double content);

  // internal
  void dispatch(XEvent& e);
  void repaint();
  double mx = -1, my = -1, pressX = 0, pressY = 0;
  bool mouseIn = false, captured = false;
  Kind kind;
  vector<GlassRegion> glassNow;
 private:
  void publish();
  vector<GlassRegion> glassSent;
  string menusSent;
  bool ticking = false, unmapped = false;               // unmapped: to be mapped together with its first picture
  struct Glide { double to = 0, last = 0; bool on = false; };
  std::map<double*, Glide> glides;                      // lists on their way to where the wheel sent them
  std::map<std::pair<int, int>, std::pair<double, long>> switches;  // where each toggle's knob is, and when it was last drawn
  long paints = 0;
  long long lastPaint = 0;
  struct Zone { Rect r; Action press, drag; };
  struct WheelZone { Rect r; std::function<void(double)> f; };
  vector<Zone> zones;
  vector<WheelZone> wheels;
  Action dragging;
  cairo_surface_t* surface = nullptr;
  struct Picture;                                       // what is drawn, and what the screen has already
  std::unique_ptr<Picture> picture;
  XIC ic = nullptr;
  Time lastClick = 0;
  int clicks = 0, lastButton = 0;
  double lastX = 0, lastY = 0;
  friend class App;
};

class App {
 public:
  static App& get();
  bool open(const string& name);  // connects to X
  int run();
  void quit(int code = 0) { running = false; exitCode = code; }

  Display* dpy = nullptr;
  int screen = 0;
  XWindow root = 0;
  Visual* visual = nullptr;       // the screen's own
  Visual* argb = nullptr;         // with transparency, used for all our windows
  Colormap argbMap = 0;
  bool composited = false;        // is a compositor blending windows
  double scale = 1;
  string name;

  int px(double v) const { return int(v * scale + 0.5); }
  double wantedScale() const;     // for the screen as it is now; scale is what the program started with
  struct Screen { int x, y, w, h; bool primary; string name; };
  vector<Screen> screens();
  void watchScreens(std::function<void()> f);  // f runs once the screens rest after a change
  Atom atom(const char* n);

  int timer(int ms, std::function<void()> f, bool repeat = false);
  void cancel(int id);
  void later(std::function<void()> f) { deferred.push_back(std::move(f)); }
  void watch(int fd, std::function<void()> f) { fds[fd] = std::move(f); }
  void unwatch(int fd) { fds.erase(fd); }
  // Runs a program without a shell; done(output, exitStatus) is called from the loop.
  // input, if any, is written to its standard input.
  void exec(vector<string> argv, std::function<void(string, int)> done = nullptr, const string& input = "");

  void copy(const string& text, bool primary = false);
  void requestPaste(View* w, bool primary = false);
  // steer sees the pointer while it is outside the menu; returning true closes the menu.
  void menu(int rootX, int rootY, vector<MenuItem> items, std::function<bool(const Mouse&)> steer = nullptr, std::function<void()> closed = nullptr);
  void closePopups();

  std::function<bool(XEvent&)> filter;     // sees every event first
  std::function<void()> onConfig;          // configuration changed
  std::function<void()> beforeWait;        // after all events, before sleeping

 private:
  friend class View;
  struct Timer { int id; long long due; int every; std::function<void()> f; };
  void handle(XEvent& e);
  void serveSelection(XSelectionRequestEvent& r);
  void receiveSelection(XSelectionEvent& e);
  std::map<XWindow, View*> windows;
  std::function<void()> screensChanged;
  int rrBase = -1000, screenTimer = 0;
  vector<Timer> timers;
  vector<std::function<void()>> deferred;
  std::map<int, std::function<void()>> fds;
  std::map<Atom, string> owned;
  std::map<string, Atom> atoms;
  View* pasteTarget = nullptr;
  XIM im = nullptr;
  XWindow helper = 0;
  bool running = false;
  int exitCode = 0, nextTimer = 1, fixesBase = -1000;
};

// Detached launch, for starting applications.
void launch(vector<string> argv, const string& cwd = "");
void openPath(const string& path);  // with the application that suits the file

struct DesktopApp {
  string id, name, comment, icon, category, file;  // file: the entry itself
  vector<string> argv;  // field codes removed
  bool terminal = false;
  void start(const string& file = "") const;
};
vector<DesktopApp> installedApps();
void drawWindowLights(Canvas& c, double x, double cy, bool active, bool hover, bool canZoom);
void drawAppIcon(Canvas& c, const string& icon, const string& name, Rect r);
extern std::function<cairo_surface_t*(const string& path, int size)> loadVector;  // reads .svg icons, in programs that can
void forgetIcons();  // after programs came or went

// UTF-8 and small helpers
size_t nextChar(const string& s, size_t i);
size_t prevChar(const string& s, size_t i);
void appendUtf8(string& s, unsigned cp);
unsigned decodeUtf8(const string& s, size_t& i);  // advances i
string readFile(const string& path);
bool writeFile(const string& path, const string& data);
string trim(string s);
vector<string> split(const string& s, char sep);
string home();
string humanSize(double bytes);    // decimal, as disks are sold
string humanMemory(double bytes);  // binary, as memory is sold
string lower(string s);
double approach(double now, double target, double rate);  // one animation step, snaps when close
extern double frameStep;  // how long the current step is, in units of 15 ms, so that speed does not depend on the frame rate
bool liveSession();       // running from the USB stick or disc
bool setupPending();      // a ready-made image nobody has set up yet

void chime(const string& sound, bool always = false);  // notify, error, alarm, volume or camera. Not always: nothing if the user turned them off
// Tells the user something through the notification centre. open: what a click opens, a file or "app:" and a command
void notify(const string& title, const string& text, const string& icon, const string& open = "");

struct Sound { double volume = 0; bool muted = false, ok = false; bool operator==(const Sound&) const = default; };
void readSound(std::function<void(Sound)> f);
void applySound(double volume, bool muted);  // sets it and remembers it for the next login
void rememberSound(const Sound& s);          // after the volume keys
void hasPassword(std::function<void(bool)> f);  // whether this user has one, so that a lock can be opened again
void restoreSound();                         // once per session, when a sound device is there

}  // namespace perch
