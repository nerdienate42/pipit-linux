// All artwork is vector data drawn at run time: line icons, application tiles, wallpapers.
#include "perch.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <unistd.h>

namespace perch {

// A subset of SVG path syntax (M L H V C Z, absolute and relative) plus "O cx cy r" for circles.
static void path(cairo_t* cr, const char* p) {
  char cmd = 'M';
  auto num = [&] {
    while (*p == ' ' || *p == ',') p++;
    char* e;
    double v = strtod(p, &e);
    if (e == p) { p++; return 0.0; }
    p = e;
    return v;
  };
  while (true) {
    while (*p == ' ' || *p == ',') p++;
    if (!*p) break;
    if (isalpha((unsigned char)*p)) cmd = *p++;
    double x = 0, y = 0;
    if (cairo_has_current_point(cr)) cairo_get_current_point(cr, &x, &y);
    bool rel = cmd >= 'a';
    double ox = rel ? x : 0, oy = rel ? y : 0;
    switch (cmd & ~32) {
      case 'M': { double a = num() + ox, b = num() + oy; cairo_move_to(cr, a, b); cmd = rel ? 'l' : 'L'; break; }
      case 'L': { double a = num() + ox, b = num() + oy; cairo_line_to(cr, a, b); break; }
      case 'H': cairo_line_to(cr, num() + ox, y); break;
      case 'V': cairo_line_to(cr, x, num() + oy); break;
      case 'C': { double a[6]; for (int i = 0; i < 6; i++) a[i] = num() + (i % 2 ? oy : ox); cairo_curve_to(cr, a[0], a[1], a[2], a[3], a[4], a[5]); break; }
      case 'O': { double a = num(), b = num(), r = num(); cairo_new_sub_path(cr); cairo_arc(cr, a, b, r, 0, 2 * M_PI); cairo_close_path(cr); break; }
      case 'Z': cairo_close_path(cr); break;
      default: return;
    }
  }
}

static const char* Bird = "M22.4 7.2 L19.7 6.2 C19 4.4 17.3 3.4 15.4 3.7 C13.2 4 12.2 5.6 11.2 7.4 C9.6 10.2 6.6 12.4 1.6 17.4 "
                          "L7 16.2 C8.6 17.5 10.6 18 12.6 17.7 C17 17 19.6 13.4 19.8 8.6 Z";

struct LineIcon { const char *name, *stroke, *fill; };
static const LineIcon lineIcons[] = {
  {"folder", "M3 6.5 H9.5 L11.5 9 H21 V19 H3 Z", ""},
  {"file", "M6 3 H14 L18.5 7.5 V21 H6 Z M14 3 V7.5 H18.5", ""},
  {"home", "M3.5 11.5 L12 4 L20.5 11.5 M6 9.5 V20 H18 V9.5 M10 20 V14 H14 V20", ""},
  {"trash", "M4 6.5 H20 M9 6.5 V4 H15 V6.5 M6 6.5 L7 20.5 H17 L18 6.5 M10 10 V17 M14 10 V17", ""},
  {"disk", "M3.5 13 H20.5 V19 H3.5 Z M3.5 13 L6.5 5 H17.5 L20.5 13", "O 17 16 1.1"},
  {"download", "M12 4 V15 M7.5 11 L12 15.5 L16.5 11 M4 19.5 H20", ""},
  {"picture", "M3.5 5 H20.5 V19 H3.5 Z M3.5 16 L9 11 L13 15 L16 12.5 L20.5 16.5", "O 15.5 9 1.4"},
  {"music", "M9 17.5 V5.5 L19 4 V16", "O 6.7 17.5 2.6 O 16.7 16 2.6"},
  {"video", "M3.5 6 H15.5 V18 H3.5 Z M15.5 10.5 L20.5 7.5 V16.5 L15.5 13.5", ""},
  {"code", "M8.5 7 L3.5 12 L8.5 17 M15.5 7 L20.5 12 L15.5 17", ""},
  {"archive", "M4 8 H20 V20 H4 Z M3 4 H21 V8 H3 Z M10 12 H14", ""},
  {"back", "M14.5 5 L7.5 12 L14.5 19", ""},
  {"forward", "M9.5 5 L16.5 12 L9.5 19", ""},
  {"up", "M12 19.5 V5 M5.5 11 L12 4.5 L18.5 11", ""},
  {"down", "M5 9.5 L12 16.5 L19 9.5", ""},
  {"plus", "M12 5 V19 M5 12 H19", ""},
  {"close", "M6 6 L18 18 M18 6 L6 18", ""},
  {"maximize", "M5.5 5.5 H18.5 V18.5 H5.5 Z", ""},
  {"restore", "M5 9 H15 V19 H5 Z M9 9 V5 H19 V15 H15", ""},
  {"minimize", "M5.5 17 H18.5", ""},
  {"check", "M4.5 12.5 L10 18 L20 6.5", ""},
  {"search", "O 10.5 10.5 6 M15 15 L20.5 20.5", ""},
  {"refresh", "M19.5 12 C19.5 16.2 16.2 19.5 12 19.5 C7.8 19.5 4.5 16.2 4.5 12 C4.5 7.8 7.8 4.5 12 4.5 C14.6 4.5 16.8 5.7 18.2 7.6 M18.6 3.5 V8 H14.1", ""},
  {"newfolder", "M3 6.5 H9.5 L11.5 9 H21 V19 H3 Z M12 11.5 V16.5 M9.5 14 H14.5", ""},
  {"eye", "M2.5 12 C5 7.5 8.3 5.5 12 5.5 C15.7 5.5 19 7.5 21.5 12 C19 16.5 15.7 18.5 12 18.5 C8.3 18.5 5 16.5 2.5 12 Z O 12 12 2.8", ""},
  {"power", "M12 3.5 V11 M7.5 6.3 C5.6 7.6 4.5 9.8 4.5 12.2 C4.5 16.3 7.9 19.7 12 19.7 C16.1 19.7 19.5 16.3 19.5 12.2 C19.5 9.8 18.4 7.6 16.5 6.3", ""},
  {"volume", "M4 9.5 H7.5 L12.5 5.5 V18.5 L7.5 14.5 H4 Z M15.5 9 C17 10.7 17 13.3 15.5 15 M18 6.5 C21 9.6 21 14.4 18 17.5", ""},
  {"mute", "M4 9.5 H7.5 L12.5 5.5 V18.5 L7.5 14.5 H4 Z M16 9.5 L21 14.5 M21 9.5 L16 14.5", ""},
  {"wired", "M9 3.5 H15 V8.5 H9 Z M3.5 15.5 H9.5 V20.5 H3.5 Z M14.5 15.5 H20.5 V20.5 H14.5 Z M12 8.5 V12 M6.5 15.5 V12 H17.5 V15.5", ""},
  {"wifi", "M2.5 9.5 C8 4.5 16 4.5 21.5 9.5 M5.7 13 C9.4 9.7 14.6 9.7 18.3 13 M8.9 16.4 C10.8 14.8 13.2 14.8 15.1 16.4", "O 12 19.3 1.3"},
  {"offline", "M2.5 9.5 C8 4.5 16 4.5 21.5 9.5 M5.7 13 C9.4 9.7 14.6 9.7 18.3 13 M4 21 L20 4", ""},
  {"lock", "M5.5 11 H18.5 V20 H5.5 Z M8.5 11 V8 C8.5 6 10 4.5 12 4.5 C14 4.5 15.5 6 15.5 8 V11", ""},
  {"battery", "M3 7.5 H18.5 V16.5 H3 Z M21 10.5 V13.5", ""},
  {"bolt", "", "M13 3 L5.5 13.5 H11 L10 21 L18 10 H12.5 Z"},
  {"paint", "M4 20 C4 16.5 5.5 15 8 15 C9.8 15 11 16.2 11 17.7 C11 20 8 20.5 4 20 Z M9 14.5 L18 4.5 L20 6.5 L11 16", ""},
  {"display", "M3 5 H21 V16.5 H3 Z M12 16.5 V20 M8 20 H16", ""},
  {"mouse", "M12 2.8 C8.4 2.8 6 5.4 6 9 V15 C6 18.6 8.4 21.2 12 21.2 C15.6 21.2 18 18.6 18 15 V9 C18 5.4 15.6 2.8 12 2.8 Z M12 6.8 V10.2", ""},
  {"keyboard", "M2.5 7 H21.5 V17.5 H2.5 Z M6 10.5 H7 M9.5 10.5 H10.5 M13 10.5 H14 M16.8 10.5 H17.8 M8 14 H16", ""},
  {"clock", "O 12 12 8.5 M12 7 V12 L15.5 14", ""},
  {"info", "O 12 12 8.5 M12 11 V16.5", "O 12 8 1.1"},
  {"save", "M4.5 4.5 H16.5 L19.5 7.5 V19.5 H4.5 Z M8 4.5 V9.5 H15 V4.5 M8 19.5 V13.5 H16 V19.5", ""},
  {"eject", "M12 5 L19 13.5 H5 Z M5 18.5 H19", ""},
  {"terminal", "M5 7.5 L9.5 12 L5 16.5 M12 17 H19", ""},
  {"text", "M5 6 H19 M5 10.5 H19 M5 15 H15 M5 19.5 H11", ""},
  {"sliders", "M4 7 H12 M17 7 H20 M4 17 H7 M12 17 H20 O 14.5 7 2.3 O 9.5 17 2.3", ""},
  {"lightclose", "M7 7 L17 17 M17 7 L7 17", ""},
  {"lightmin", "M5.5 12 H18.5", ""},
  {"lightzoom", "", "M6 6 H14.5 L6 14.5 Z M18 18 H9.5 L18 9.5 Z"},
  {"moon", "M19.5 14.2 C18.4 14.7 17.3 14.9 16.1 14.9 C11.9 14.9 8.9 11.9 8.9 7.8 C8.9 6.5 9.2 5.4 9.7 4.4 C6.5 5.4 4.3 8.4 4.3 11.9 C4.3 16.3 7.8 19.7 12.1 19.7 C15.6 19.7 18.5 17.4 19.5 14.2 Z", ""},
  {"sun", "O 12 12 3.8 M12 3 V5 M12 19 V21 M3 12 H5 M19 12 H21 M5.6 5.6 L7 7 M17 17 L18.4 18.4 M5.6 18.4 L7 17 M17 7 L18.4 5.6", ""},
  {"controls", "O 7.5 7.5 3 M14 7.5 H20.5 M10.5 7.5 H14 O 16.5 16.5 3 M3.5 16.5 H13.5", ""},
  {"user", "O 12 8.2 3.9 M4.5 20 C5 15.8 8 14.2 12 14.2 C16 14.2 19 15.8 19.5 20", ""},
  {"users", "O 9 8.6 3.4 M2.8 19.5 C3.2 15.8 5.6 14.2 9 14.2 C12.4 14.2 14.8 15.8 15.2 19.5 M14.8 5.4 C18.6 4.6 19.9 10 16.2 11.6 M17.2 14.6 C19.6 15 21 16.8 21.2 19.5", ""},
  {"microphone", "M12 3.2 C13.9 3.2 15 4.6 15 6.3 V11.4 C15 13.1 13.9 14.5 12 14.5 C10.1 14.5 9 13.1 9 11.4 V6.3 C9 4.6 10.1 3.2 12 3.2 Z M5.8 11 C5.8 14.9 8.4 17.4 12 17.4 C15.6 17.4 18.2 14.9 18.2 11 M12 17.4 V20.8 M8.5 20.8 H15.5", ""},
  {"speaker", "M6 3.5 H18 V20.5 H6 Z O 12 14.2 3.4", "O 12 7.2 1.3"},
  {"key", "O 8 15.5 4.2 M11 12.5 L19.5 4 M15.5 8 L18.5 11", ""},
  {"arrow", "M5 12 H18.5 M12.5 6 L18.5 12 L12.5 18", ""},
  {"window", "M3.5 5 H20.5 V19 H3.5 Z M3.5 9.5 H20.5", ""},
  {"printer", "M7 8.5 V3.5 H17 V8.5 M7 17 H3.5 V8.5 H20.5 V17 H17 M7 13.5 H17 V20.5 H7 Z", "O 17.3 11.2 0.9"},
  {"scanner", "M3.5 13.5 H20.5 V19 H3.5 Z M4.5 13.5 L18.5 5.5 M7 16.3 H12", "O 17 16.3 0.9"},
  {"rotate", "M19 12.5 C19 16.4 15.9 19.5 12 19.5 C8.1 19.5 5 16.4 5 12.5 C5 8.6 8.1 5.5 12 5.5 H17.5 M14.5 2.3 L17.8 5.5 L14.5 8.7", ""},
  {"minus", "M5 12 H19", ""},
  {"sidebar", "M3.5 5 H20.5 V19 H3.5 Z M9.5 5 V19", ""},
  {"bluetooth", "M7 7.5 L17 16.5 L12 20.8 V3.2 L17 7.5 L7 16.5", ""},
  {"shield", "M12 3.2 L19.2 6 V11.5 C19.2 16 16.3 19.3 12 21 C7.7 19.3 4.8 16 4.8 11.5 V6 Z M8.8 12 L11.2 14.4 L15.4 9.8", ""},
  {"play", "", "M7.5 4.8 L19 12 L7.5 19.2 Z"},
  {"pause", "", "M6.5 5 H10 V19 H6.5 Z M14 5 H17.5 V19 H14 Z"},
  {"next", "M18 5.5 V18.5", "M5.5 5.5 L15.5 12 L5.5 18.5 Z"},
  {"previous", "M6 5.5 V18.5", "M18.5 5.5 L8.5 12 L18.5 18.5 Z"},
  {"expand", "M4.5 9 V4.5 H9 M15 4.5 H19.5 V9 M19.5 15 V19.5 H15 M9 19.5 H4.5 V15", ""},
  {"list", "M8.5 6.5 H20 M8.5 12 H20 M8.5 17.5 H20", "O 4.8 6.5 1.2 O 4.8 12 1.2 O 4.8 17.5 1.2"},
  {"captions", "M3.5 5.5 H20.5 V18.5 H3.5 Z M6.5 14.8 H12 M14.5 14.8 H17.5", ""},
  {"headphones", "M4.5 15.5 V12.5 C4.5 8 7.8 4.8 12 4.8 C16.2 4.8 19.5 8 19.5 12.5 V15.5 M4.5 14 H7.5 V19.5 H6 C5.2 19.5 4.5 18.8 4.5 18 Z M19.5 14 H16.5 V19.5 H18 C18.8 19.5 19.5 18.8 19.5 18 Z", ""},
  {"mouse", "M12 3.5 C15.5 3.5 17.5 5.8 17.5 9 V15 C17.5 18.2 15.5 20.5 12 20.5 C8.5 20.5 6.5 18.2 6.5 15 V9 C6.5 5.8 8.5 3.5 12 3.5 Z M12 7 V10", ""},
  {"phone", "M7.5 3 H16.5 V21 H7.5 Z M11 18 H13", ""},
  {"bell", "M12 3.6 C8.6 3.6 6.6 6 6.6 9.2 C6.6 13.6 4.8 15 4.8 16.8 H19.2 C19.2 15 17.4 13.6 17.4 9.2 C17.4 6 15.4 3.6 12 3.6 Z M10 19.8 C10.6 21.2 13.4 21.2 14 19.8", ""},
  {"belloff", "M8.2 5.4 C9.2 4.2 10.5 3.6 12 3.6 C15.4 3.6 17.4 6 17.4 9.2 C17.4 10.9 17.7 12.2 18 13.2 M6.7 8.6 C6.6 13.6 4.8 15 4.8 16.8 H16 M10 19.8 C10.6 21.2 13.4 21.2 14 19.8 M4 3.5 L20.5 20.5", ""},
  {"calendar", "M4 6 H20 V20 H4 Z M4 10.5 H20 M8.5 3.5 V8 M15.5 3.5 V8", "O 8.5 14.5 1.1 O 12.2 14.5 1.1 O 15.9 14.5 1.1"},
  {"alarm", "O 12 13 7.2 M12 9 V13 L14.6 14.8 M4 6.6 L7.2 3.8 M20 6.6 L16.8 3.8", ""},
  {"stopwatch", "O 12 13.6 7 M12 10 V13.6 M10 3.6 H14 M12 3.6 V6.6 M17.4 6.8 L18.8 5.4", ""},
  {"hourglass", "M7 3.8 H17 M7 20.2 H17 M8 3.8 V7.4 C8 9.6 11 10.6 11 12 C11 13.4 8 14.4 8 16.6 V20.2 M16 3.8 V7.4 C16 9.6 13 10.6 13 12 C13 13.4 16 14.4 16 16.6 V20.2", ""},
  {"globe", "O 12 12 8.5 M3.5 12 H20.5 M12 3.5 C7.5 8 7.5 16 12 20.5 C16.5 16 16.5 8 12 3.5", ""},
  {"server", "M4 4.5 H20 V10.5 H4 Z M4 13.5 H20 V19.5 H4 Z M12 7.5 H16.5 M12 16.5 H16.5", "O 7.5 7.5 1.1 O 7.5 16.5 1.1"},
  {"bag", "M5.5 8 H18.5 L19.5 20 H4.5 Z M8.5 10.5 V7 C8.5 5 10 3.6 12 3.6 C14 3.6 15.5 5 15.5 7 V10.5", ""},
  {"star", "M12 3.8 L14.5 9.2 L20.4 9.9 L16 13.9 L17.2 19.8 L12 16.8 L6.8 19.8 L8 13.9 L3.6 9.9 L9.5 9.2 Z", ""},
  {"game", "M7.5 7.5 H16.5 C19.5 7.5 21 10 21.3 15.5 C21.4 18 18.8 18.6 17.4 16.6 L16 14.6 H8 L6.6 16.6 C5.2 18.6 2.6 18 2.7 15.5 C3 10 4.5 7.5 7.5 7.5 Z M8 9.6 V12.4 M6.6 11 H9.4", "O 15.2 10.2 1 O 17 12 1"},
  {"book", "M12 6 C10 4.6 7 4.2 3.8 4.6 V18.4 C7 18 10 18.4 12 19.8 C14 18.4 17 18 20.2 18.4 V4.6 C17 4.2 14 4.6 12 6 Z M12 6 V19.8", ""},
  {"pulse", "M2.5 13 H7 L10 5.5 L14 19 L16.7 11.5 H21.5", ""},
};

static void drawLine(cairo_t* cr, const LineIcon& i, Color ink, double width) {
  cairo_set_source_rgba(cr, ink.r, ink.g, ink.b, ink.a);
  cairo_set_line_width(cr, width);
  cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
  cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
  if (*i.stroke) { cairo_new_path(cr); path(cr, i.stroke); cairo_stroke(cr); }
  if (*i.fill) { cairo_new_path(cr); path(cr, i.fill); cairo_fill(cr); }
}

// ---------------------------------------------------------------- application artwork, on a 24 unit grid

static void tile(Canvas& c, Color top, Color bottom, bool own = false) {  // own: these colours are already meant for the mode in use
  const bool night = theme().dark;
  if (night && !own) { top = mix(top, rgb(0x0B0D16), 0.30); bottom = mix(bottom, rgb(0x0B0D16), 0.36); }
  Rect r{1.4, 1.4, 21.2, 21.2};
  c.fill({r.x + 0.1, r.y + 0.5, r.w - 0.2, r.h}, rgb(0x000000, 0.13), 5.3);
  c.gradient(r, 5.3, top, bottom);
  cairo_pattern_t* p = cairo_pattern_create_linear(0, r.y, 0, r.y + r.h);  // light caught on the rim
  cairo_pattern_add_color_stop_rgba(p, 0, 1, 1, 1, night ? 0.34 : 0.65);
  cairo_pattern_add_color_stop_rgba(p, 0.4, 1, 1, 1, 0.10);
  cairo_pattern_add_color_stop_rgba(p, 1, 1, 1, 1, night ? 0.12 : 0.22);
  c.stroke(r, rgb(0xFFFFFF, 0), 5.3, 0.4);
  cairo_set_source(c.cr, p);
  cairo_set_line_width(c.cr, 0.4);
  Rect q = r.inset(0.2);
  double k = 5.1;
  cairo_new_sub_path(c.cr);
  cairo_arc(c.cr, q.x + q.w - k, q.y + k, k, -M_PI / 2, 0);
  cairo_arc(c.cr, q.x + q.w - k, q.y + q.h - k, k, 0, M_PI / 2);
  cairo_arc(c.cr, q.x + k, q.y + q.h - k, k, M_PI / 2, M_PI);
  cairo_arc(c.cr, q.x + k, q.y + k, k, M_PI, 3 * M_PI / 2);
  cairo_close_path(c.cr);
  cairo_stroke(c.cr);
  cairo_pattern_destroy(p);
}
static void shape(Canvas& c, const char* d, Color top, Color bottom, double y0, double y1) {
  cairo_pattern_t* p = cairo_pattern_create_linear(0, y0, 0, y1);
  cairo_pattern_add_color_stop_rgba(p, 0, top.r, top.g, top.b, top.a);
  cairo_pattern_add_color_stop_rgba(p, 1, bottom.r, bottom.g, bottom.b, bottom.a);
  cairo_new_path(c.cr);
  path(c.cr, d);
  cairo_set_source(c.cr, p);
  cairo_fill(c.cr);
  cairo_pattern_destroy(p);
}
static void penLine(Canvas& c, const char* d, Color ink, double width) {
  c.color(ink);
  cairo_set_line_width(c.cr, width);
  cairo_set_line_cap(c.cr, CAIRO_LINE_CAP_ROUND);
  cairo_set_line_join(c.cr, CAIRO_LINE_JOIN_ROUND);
  cairo_new_path(c.cr);
  path(c.cr, d);
  cairo_stroke(c.cr);
}
static void folder(Canvas& c, double, Color back, Color top, Color bottom) {
  shape(c, "M3.6 4 H8.7 C9.3 4 9.8 4.2 10.2 4.6 L11.6 6 H20.4 C21.5 6 22.2 6.7 22.2 7.8 V12 H1.8 V5.8 C1.8 4.7 2.5 4 3.6 4 Z", back, back, 4, 12);
  shape(c, "M3.4 8.2 H20.6 C21.6 8.2 22.2 8.9 22.2 9.8 V18.2 C22.2 19.3 21.5 20 20.4 20 H3.6 C2.5 20 1.8 19.3 1.8 18.2 V9.8 C1.8 8.9 2.4 8.2 3.4 8.2 Z", top, bottom, 8.2, 20);
  c.fill({3.2, 8.35, 17.6, 0.35}, rgb(0xFFFFFF, 0.55), 0.17);
}
static bool appArt(Canvas& c, const string& n) {
  const bool night = theme().dark;
  cairo_t* cr = c.cr;
  if (n == "perch-files") {
    tile(c, rgb(0x6EC3FF), rgb(0x1E6FE6));
    shape(c, "M6.6 6.6 H10 L11.6 8.2 H17.4 C18.2 8.2 18.8 8.8 18.8 9.6 V13 H5.2 V8 C5.2 7.2 5.8 6.6 6.6 6.6 Z", rgb(0xFFFFFF, 0.62), rgb(0xFFFFFF, 0.62), 6, 13);
    shape(c, "M6.4 10 H17.6 C18.3 10 18.8 10.5 18.8 11.2 V16.2 C18.8 17 18.2 17.6 17.4 17.6 H6.6 C5.8 17.6 5.2 17 5.2 16.2 V11.2 C5.2 10.5 5.7 10 6.4 10 Z", rgb(0xFFFFFF), rgb(0xDCEBFF), 10, 17.6);
  } else if (n == "perch-term") {
    tile(c, rgb(0x4A4A54), rgb(0x141418), true);
    penLine(c, "M6.6 8.4 L10.1 11.9 L6.6 15.4", rgb(0xFFFFFF), 1.55);
    penLine(c, "M12.2 15.6 H17.2", rgb(0x5BE08A), 1.55);
  } else if (n == "perch-edit") {
    tile(c, night ? rgb(0x484A58) : rgb(0xFFFFFF), night ? rgb(0x20212B) : rgb(0xE4E6EE), true);
    penLine(c, "M6.4 7.6 H16.4 M6.4 10.8 H13.6 M6.4 14 H11 M6.4 17.2 H9.4", night ? rgb(0x9296A8) : rgb(0xB4B8C6), 1.05);
    cairo_save(cr);
    cairo_translate(cr, 14.6, 13.6);
    cairo_rotate(cr, M_PI / 4);
    shape(c, "M-1.35 -6.2 H1.35 V3.4 H-1.35 Z", rgb(0xFFB63D), rgb(0xF58A1F), -6, 3.4);
    shape(c, "M-1.35 3.4 H1.35 L0 6.2 Z", rgb(0xF6DDB9), rgb(0xF6DDB9), 3, 6);
    shape(c, "M-0.5 5.15 H0.5 L0 6.2 Z", rgb(0x3A3A44), rgb(0x3A3A44), 5, 6);
    shape(c, "M-1.35 -6.2 H1.35 V-7 C1.35 -7.6 1 -7.9 0.5 -7.9 H-0.5 C-1 -7.9 -1.35 -7.6 -1.35 -7 Z", rgb(0xF2708A), rgb(0xF2708A), -8, -6);
    cairo_restore(cr);
  } else if (n == "perch-settings") {
    tile(c, night ? rgb(0x5A5E6C) : rgb(0xB9BDC9), night ? rgb(0x262932) : rgb(0x666B7A), true);
    cairo_new_path(cr);
    const int teeth = 10;
    for (int i = 0; i < teeth; i++) {
      double a = 2 * M_PI * i / teeth, s = M_PI / teeth;
      auto at = [&](double r, double q) { cairo_line_to(cr, 12 + r * std::cos(q), 12 + r * std::sin(q)); };
      at(5.6, a - s * 0.62); at(7.3, a - s * 0.40); at(7.3, a + s * 0.40); at(5.6, a + s * 0.62);
    }
    cairo_close_path(cr);
    cairo_new_sub_path(cr);
    cairo_arc_negative(cr, 12, 12, 2.5, 2 * M_PI, 0);
    cairo_close_path(cr);
    c.color(night ? rgb(0xD9DCE6) : rgb(0xFFFFFF));
    cairo_fill(cr);
  } else if (n == "perch-monitor") {
    tile(c, rgb(0x2B3350), rgb(0x10131F), true);
    penLine(c, "M4.6 8 H19.4 M4.6 12 H19.4 M4.6 16 H19.4", rgb(0xFFFFFF, 0.09), 0.4);
    penLine(c, "M4.6 13.2 H8 L10 8 L12.8 16.8 L14.8 11.4 H19.4", rgb(0x3FE0C5), 1.35);
  } else if (n == "perch-view") {
    tile(c, rgb(0x8EE0FF), rgb(0x2B7FE8));
    shape(c, "M5.6 6 H18.4 C19 6 19.4 6.4 19.4 7 V17 C19.4 17.6 19 18 18.4 18 H5.6 C5 18 4.6 17.6 4.6 17 V7 C4.6 6.4 5 6 5.6 6 Z", rgb(0xFFFFFF), rgb(0xEAF2FF), 6, 18);
    c.gradient({5.7, 7.1, 12.6, 9.8}, 0.5, rgb(0x9ADCFF), rgb(0xFFE7C2));
    c.fill({14.2, 8.4, 2.4, 2.4}, rgb(0xFFC83D), 1.2);
    shape(c, "M5.7 14.6 L9 10.6 L12 14 L13.8 12.2 L18.3 16 V16.9 H5.7 Z", rgb(0x3FB37A), rgb(0x1F7D5C), 10, 17);
  } else if (n == "perch-play") {
    tile(c, rgb(0xFF8A5C), rgb(0xE0335E));
    c.fill({5.2, 5.2, 13.6, 13.6}, rgb(0xFFFFFF, 0.20), 6.8);
    shape(c, "M9.9 8.1 C9.9 7.5 10.5 7.2 11 7.5 L16.2 11.3 C16.7 11.6 16.7 12.4 16.2 12.7 L11 16.5 C10.5 16.8 9.9 16.5 9.9 15.9 Z", rgb(0xFFFFFF), rgb(0xFFE9E4), 7, 17);
  } else if (n == "perch-scan") {
    tile(c, rgb(0x5FD6B4), rgb(0x12806E));
    shape(c, "M7.4 4.8 H16.6 V13 H7.4 Z", rgb(0xFFFFFF), rgb(0xEFFBF7), 5, 13);
    penLine(c, "M9 7 H15 M9 9 H15 M9 11 H12.6", rgb(0x9CC9BC), 0.7);
    shape(c, "M5.6 13 H18.4 C19 13 19.4 13.4 19.4 14 V17.4 C19.4 18 19 18.4 18.4 18.4 H5.6 C5 18.4 4.6 18 4.6 17.4 V14 C4.6 13.4 5 13 5.6 13 Z", rgb(0xF4F6FA), rgb(0xC9D2DC), 13, 18.4);
    c.fill({5.2, 12.6, 13.6, 0.8}, rgb(0x5BFFB0), 0.4);
    c.fill({16.4, 15.2, 1.3, 1.3}, rgb(0x2FC24A), 0.65);
  } else if (n == "perch-web") {
    tile(c, rgb(0x5CC8FF), rgb(0x2457E6));
    c.stroke({5.6, 5.6, 12.8, 12.8}, rgb(0xFFFFFF), 6.4, 1.2);
    penLine(c, "M5.8 12 H18.2 M12 5.8 C8.4 9 8.4 15 12 18.2 C15.6 15 15.6 9 12 5.8 M7 8.6 H17 M7 15.4 H17", rgb(0xFFFFFF, 0.9), 0.9);
  } else if (n == "perch-clock") {
    tile(c, rgb(0x3A3C48), rgb(0x15161D), true);
    c.fill({4.4, 4.4, 15.2, 15.2}, night ? rgb(0xDDE0EA) : rgb(0xFFFFFF), 7.6);
    for (int i = 0; i < 12; i++) { double a = i * M_PI / 6, q = i % 3 ? 6.4 : 6.0; c.line(12 + q * std::sin(a), 12 - q * std::cos(a), 12 + 6.8 * std::sin(a), 12 - 6.8 * std::cos(a), rgb(0x3A3C48, i % 3 ? 0.55 : 1), 0.5); }
    time_t now = time(nullptr);  // the real time; whoever shows the icon draws it again each minute
    tm t = *localtime(&now);
    auto hand = [&](double turn, double len, double wide) {
      double a = turn * 2 * M_PI;
      cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
      c.line(12, 12, 12 + len * std::sin(a), 12 - len * std::cos(a), rgb(0x1D1E26), wide);
      cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
    };
    hand((t.tm_hour % 12 + t.tm_min / 60.0) / 12, 3.7, 1.15);
    hand(t.tm_min / 60.0, 5.7, 0.85);
    c.fill({11.2, 11.2, 1.6, 1.6}, rgb(0xFF7A2E), 0.8);
  } else if (n == "perch-calendar") {
    tile(c, night ? rgb(0x4A4C5A) : rgb(0xFFFFFF), night ? rgb(0x22232D) : rgb(0xE8EAF1), true);
    cairo_save(cr);
    cairo_rectangle(cr, 0, 0, 24, 8.2); cairo_clip(cr);
    c.gradient({1.4, 1.4, 21.2, 21.2}, 5.3, rgb(0xFF7468), rgb(0xD0243C));
    cairo_restore(cr);
    time_t now = time(nullptr);
    tm t = *localtime(&now);
    static const char* days[] = {"SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};
    c.text(days[t.tm_wday], {2, 2.6, 20, 5}, rgb(0xFFFFFF), {3.9, true, false, false, 0});
    c.text(std::to_string(t.tm_mday), {2, 8.4, 20, 13}, night ? rgb(0xF0F1F6) : rgb(0x23242C), {11.5, true, false, false, 0});
  } else if (n == "perch-store") {
    tile(c, rgb(0x57D7A2), rgb(0x0C8C8C));
    shape(c, "M6.6 9 H17.4 C17.9 9 18.3 9.4 18.3 9.9 L19 17.2 C19.1 18.2 18.5 18.8 17.6 18.8 H6.4 C5.5 18.8 4.9 18.2 5 17.2 L5.7 9.9 C5.7 9.4 6.1 9 6.6 9 Z", rgb(0xFFFFFF), rgb(0xDDF7EE), 9, 19);
    penLine(c, "M9 11 V7.9 C9 6.2 10.3 5 12 5 C13.7 5 15 6.2 15 7.9 V11", rgb(0xFFFFFF), 1.2);
    penLine(c, "M9 11 V9.4 M15 11 V9.4", rgb(0x0C8C8C, 0.55), 1.2);
    c.icon("bird", {8.4, 11.2, 7.2, 7.2}, rgb(0x0C8C8C));
  } else if (n == "perch-install") {
    tile(c, rgb(0x9C7BFF), rgb(0x4B3BD8));
    penLine(c, "M12 5.6 V13.2 M8.8 10.2 L12 13.4 L15.2 10.2", rgb(0xFFFFFF), 1.6);
    shape(c, "M6.2 15.4 H17.8 C18.4 15.4 18.8 15.8 18.8 16.4 V17.4 C18.8 18 18.4 18.4 17.8 18.4 H6.2 C5.6 18.4 5.2 18 5.2 17.4 V16.4 C5.2 15.8 5.6 15.4 6.2 15.4 Z", rgb(0xFFFFFF, 0.95), rgb(0xFFFFFF, 0.8), 15, 18.4);
  } else if (n == "perch-launcher") {
    tile(c, night ? rgb(0x474A5C) : rgb(0xFFFFFF), night ? rgb(0x1C1E2A) : rgb(0xDDE2EE), true);
    static const unsigned k[] = {0xFF6B5E, 0xFFB02E, 0x35C759, 0x2FA8FF, 0x7B61FF, 0xFF5FA2, 0x20C5B5, 0x5E6A82, 0xFF8A3D};
    for (int i = 0; i < 9; i++) c.gradient({5.5 + (i % 3) * 4.7, 5.5 + (i / 3) * 4.7, 3.6, 3.6}, 1.15, mix(rgb(k[i]), rgb(0xFFFFFF), 0.18), rgb(k[i]));
  } else if (n == "perch-trash" || n == "perch-trash-full") {
    shape(c, "M4.6 6.4 H19.4 L18.2 20.4 C18.1 21.5 17.4 22 16.4 22 H7.6 C6.6 22 5.9 21.5 5.8 20.4 Z", night ? rgb(0x8E94A8, 0.62) : rgb(0xFFFFFF, 0.72), night ? rgb(0x4A4F61, 0.85) : rgb(0xD6DBE6, 0.88), 6, 22);
    if (n == "perch-trash-full") shape(c, "M6.2 6.4 L8 3.4 L11 5 L13.4 2.6 L16 4.6 L18 6.4 Z", rgb(0xFFFFFF), rgb(0xE8EAF0), 2.6, 6.4);
    penLine(c, "M8.6 9.4 L9.2 19 M12 9.4 V19 M15.4 9.4 L14.8 19", night ? rgb(0xD3D8E6, 0.45) : rgb(0x7D8496, 0.55), 0.8);
    c.fill({3.6, 5.6, 16.8, 1.5}, night ? rgb(0xA3A9BC) : rgb(0xF4F6FA), 0.75);
    c.stroke({3.6, 5.6, 16.8, 1.5}, rgb(0x7D8496, 0.35), 0.75, 0.25);
  } else if (n == "perch-logo") {
    tile(c, rgb(0x46D0C8), rgb(0x1566D8), true);
    c.icon("bird", {4.6, 4.8, 14.8, 14.8}, rgb(0xFFFFFF));
  } else return false;
  return true;
}

void Canvas::icon(const string& name, Rect r, Color ink) {
  double k = std::min(r.w, r.h) / 24;
  cairo_save(cr);
  cairo_translate(cr, r.x + (r.w - 24 * k) / 2, r.y + (r.h - 24 * k) / 2);
  cairo_scale(cr, k, k);
  if (name == "bird") {
    color(ink);
    cairo_new_path(cr); path(cr, Bird); cairo_fill(cr);
    cairo_set_line_width(cr, 1.3);
    cairo_new_path(cr); path(cr, "M11.6 17 V20.6 M14.4 16.6 V20.6 M5 21 H21"); cairo_stroke(cr);
  } else if (name == "bigfolder") {
    folder(*this, 0, rgb(0x3E8FE8), rgb(0x7DBDFA), rgb(0x4B9BF0));
  } else if (name.rfind("doc:", 0) == 0) {
    cairo_new_path(cr); path(cr, "M6.6 2.2 H14 L19 7.2 V20.2 C19 21.2 18.4 21.8 17.4 21.8 H6.6 C5.6 21.8 5 21.2 5 20.2 V3.8 C5 2.8 5.6 2.2 6.6 2.2 Z");
    color(rgb(0xFFFFFF)); cairo_fill_preserve(cr);
    color(rgb(0x000000, 0.22)); cairo_set_line_width(cr, 0.7); cairo_stroke(cr);
    color(rgb(0x000000, 0.10)); cairo_new_path(cr); path(cr, "M14 2.2 L19 7.2 H15 C14.4 7.2 14 6.8 14 6.2 Z"); cairo_fill(cr);
    cairo_translate(cr, 7.6, 9.4); cairo_scale(cr, 0.37, 0.37);
    for (auto& i : lineIcons) if (name.substr(4) == i.name) drawLine(cr, i, theme().accent, 2.6);
  } else if (!appArt(*this, name)) {
    for (auto& i : lineIcons) if (name == i.name) drawLine(cr, i, ink, 1.75);
  }
  cairo_restore(cr);
}

std::function<cairo_surface_t*(const string&, int)> loadVector;
static std::map<string, cairo_surface_t*> appIcons;
void forgetIcons() { for (auto& [n, s] : appIcons) if (s) cairo_surface_destroy(s); appIcons.clear(); }
void drawAppIcon(Canvas& c, const string& icon, const string& name, Rect r) {
  if (icon.rfind("perch-", 0) == 0) return c.icon(icon, r, {});
  auto it = appIcons.find(icon);
  if (it == appIcons.end()) {
    cairo_surface_t* s = nullptr;
    vector<string> tries;
    if (!icon.empty() && icon[0] == '/') tries.push_back(icon);
    else if (!icon.empty()) {
      const char* bases[] = {"/usr/share/icons/hicolor/", "/usr/local/share/icons/hicolor/"};
      for (const char* sz : {"128x128", "256x256"}) for (const char* base : bases) tries.push_back(string(base) + sz + "/apps/" + icon + ".png");
      if (loadVector) for (const char* base : bases) tries.push_back(string(base) + "scalable/apps/" + icon + ".svg");
      for (const char* sz : {"64x64", "512x512", "48x48", "32x32"}) for (const char* base : bases) tries.push_back(string(base) + sz + "/apps/" + icon + ".png");
      for (const char* e : {".png", ".svg", ""}) tries.push_back("/usr/share/pixmaps/" + icon + e);
    }
    const int want = App::get().px(80);
    for (auto& p : tries)
      if (!access(p.c_str(), R_OK)) {
        bool png = p.size() > 4 && p.substr(p.size() - 4) == ".png";
        if (!png && !loadVector) continue;
        s = png ? cairo_image_surface_create_from_png(p.c_str()) : loadVector(p, want);
        if (s && cairo_surface_status(s) == CAIRO_STATUS_SUCCESS) break;
        if (s) cairo_surface_destroy(s);
        s = nullptr;
      }
    if (s && cairo_image_surface_get_width(s) > want * 5 / 4) {  // made smaller well, once, and then quickly every time
      cairo_surface_t* k = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, want, want);
      cairo_t* cr = cairo_create(k);
      Canvas(cr).image(s, {0, 0, double(want), double(want)});
      cairo_destroy(cr);
      cairo_surface_destroy(s);
      s = k;
    }
    it = appIcons.emplace(icon, s).first;
  }
  if (cairo_surface_t* s = it->second) {
    double iw = cairo_image_surface_get_width(s), ih = cairo_image_surface_get_height(s), k = std::min(r.w / iw, r.h / ih);
    cairo_save(c.cr);
    cairo_translate(c.cr, r.x + (r.w - iw * k) / 2, r.y + (r.h - ih * k) / 2);
    cairo_scale(c.cr, k, k);
    cairo_set_source_surface(c.cr, s, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(c.cr), CAIRO_FILTER_GOOD);
    cairo_paint(c.cr);
    cairo_restore(c.cr);
    return;
  }
  // No bitmap: a tile with the initial, coloured by name
  static const unsigned tints[] = {0x1E6FE6, 0x7B4DE0, 0xD93A74, 0x0B8F87, 0xE07A12, 0x5E6A82};
  unsigned hash = 0;
  for (char ch : name) hash = hash * 31 + (unsigned char)ch;
  double k = r.w / 24;
  Color tint = rgb(tints[hash % 6]);
  c.gradient(r.inset(1.4 * k), 5.3 * k, mix(tint, rgb(0xFFFFFF), 0.28), tint);
  size_t n = nextChar(name, 0);
  c.text(name.substr(0, n), r, rgb(0xFFFFFF), {r.h * 0.5, true, false, false, 0});
}

// ---------------------------------------------------------------- wallpaper

const vector<string>& wallpaperNames() {
  static const vector<string> v{"tide", "bloom", "lagoon", "meadow", "sand", "night", "aurora", "ember", "graphite", "moor", "dawn", "frost", "dusk", "moonlight", "perch", "flock", "chorus"};
  return v;
}

namespace {
struct Rng {  // fixed sequence: the same hills every time
  unsigned long long s;
  double next() { s = s * 6364136223846793005ULL + 1442695040888963407ULL; return double(s >> 33) / double(1ULL << 31); }
};
double noise(double x, unsigned seed) {
  auto at = [&](long i) { Rng r{(unsigned long long)(i * 7919 + 100003) * 2654435761ULL + seed}; r.next(); r.next(); return r.next(); };
  long i = long(std::floor(x));
  double f = x - i, u = f * f * (3 - 2 * f);
  return at(i) * (1 - u) + at(i + 1) * u;
}
double ridge(double x, unsigned seed) {
  return noise(x, seed) * 0.55 + noise(x * 2.1, seed + 1) * 0.27 + noise(x * 4.7, seed + 2) * 0.12 + noise(x * 13, seed + 3) * 0.04 + noise(x * 37, seed + 4) * 0.02;
}
}  // namespace

// Layered silk: each sheet lies below a flowing curve, catches light along its edge and shades the one behind.
struct Silk { unsigned sky[2]; unsigned sheet[6][2]; double shift = 0; bool flip = false; };  // shift and flip fold the same cloth differently
static const std::map<string, Silk> silks{
  {"tide", {{0xBFE6FF, 0xFFE9DC}, {{0x9AD8FF, 0xCFE9FF}, {0x54B4FF, 0x9C8CFF}, {0x2A86F5, 0x5AC8FA}, {0x1B5FE0, 0x7A5CF0}, {0x1140B8, 0x2C8BEF}, {0x0A2A86, 0x1A56C8}}}},
  {"bloom", {{0xFFE3D4, 0xFFD0E2}, {{0xFFC3A8, 0xFFD9C8}, {0xFF9A8B, 0xFF8FB8}, {0xF7658B, 0xFFA07A}, {0xD9468F, 0x9C5CF0}, {0x9A36A8, 0xE0508A}, {0x54207E, 0x9A3AA0}}}},
  {"night", {{0x0B1030, 0x1C1B4A}, {{0x1A1F5C, 0x2A2470}, {0x2B2C8C, 0x4A2F9C}, {0x1D3FA8, 0x5A3CC0}, {0x15307E, 0x2E5CC8}, {0x101F58, 0x25409A}, {0x080E2C, 0x15235E}}}},
  {"sand", {{0xEFF1F4, 0xF8EFE6}, {{0xE9E2DA, 0xF6EBDF}, {0xDCCFC2, 0xF0DCC6}, {0xC9BBB0, 0xE6CDB4}, {0xA9A3A4, 0xD2BCA8}, {0x7E8088, 0xB3A59C}, {0x55596A, 0x8A8488}}}},
  {"lagoon", {{0xD8F6EE, 0xFDF3DC}, {{0xA6EBDD, 0xDDF7E6}, {0x5AD6C8, 0x8FE3B0}, {0x1FB3B4, 0x6BD9C2}, {0x0F8FA6, 0x3FBF9E}, {0x0B6C8E, 0x2AA0A8}, {0x0A466B, 0x1B7A92}}, 1.9, true}},
  {"meadow", {{0xEAF6D8, 0xFFF6D2}, {{0xD3EDA6, 0xF6F2B0}, {0xA5D86C, 0xF2DC6A}, {0x6CBF5B, 0xC3D95A}, {0x3F9F5C, 0x93C757}, {0x23785A, 0x5BA85A}, {0x174F4A, 0x37805A}}, 3.7}},
  {"aurora", {{0x050B1C, 0x0B2233}, {{0x0C2A3E, 0x10494A}, {0x0F5A5E, 0x23A27A}, {0x157A78, 0x5BE0A0}, {0x23508E, 0x3BC4A8}, {0x2A2C70, 0x4A58C0}, {0x0E1234, 0x272F74}}, 4.6, true}},
  {"ember", {{0x1A0B12, 0x3A1420}, {{0x43162A, 0x6E2030}, {0x7E1F38, 0xC2473A}, {0xB3363C, 0xF58A3C}, {0x8C2446, 0xE0603C}, {0x541A40, 0xA23248}, {0x240E22, 0x5A1C38}}, 2.8}},
  {"graphite", {{0x17181C, 0x24262C}, {{0x2B2D34, 0x3A3D46}, {0x3B3E48, 0x565A67}, {0x4A4E5A, 0x6E7382}, {0x363943, 0x5A5F6D}, {0x24262E, 0x40444F}, {0x131419, 0x2A2D35}}, 5.5, true}},
};
static void drawSilk(cairo_t* cr, int W, int H, const Silk& s) {
  cairo_surface_t* img = cairo_image_surface_create(CAIRO_FORMAT_RGB24, W, H);
  unsigned char* data = cairo_image_surface_get_data(img);
  int stride = cairo_image_surface_get_stride(img);
  struct Sheet { vector<float> y, k; Color a, b; };
  vector<Sheet> sheets;
  static const double base[] = {0.40, 0.50, 0.60, 0.71, 0.83, 0.95}, amp[] = {0.16, 0.19, 0.17, 0.17, 0.13, 0.09},
                      freq[] = {2.1, 2.7, 2.3, 3.1, 2.6, 3.4}, phase[] = {0.6, 2.5, 4.4, 0.2, 2.2, 4.3}, tilt[] = {-0.10, 0.13, -0.16, 0.12, -0.10, 0.06};
  for (int i = 0; i < 6; i++) {
    Sheet t{vector<float>(W), vector<float>(W), rgb(s.sheet[i][0]), rgb(s.sheet[i][1])};
    auto f = [&](double u) {
      if (s.flip) u = double(W) / H - u;
      u += s.shift * 0.35;
      return (base[i] + tilt[i] * (u - s.shift * 0.35 - 0.8) + amp[i] * (0.72 * std::sin(freq[i] * u + phase[i]) + 0.28 * std::sin(freq[i] * 2.3 * u + phase[i] * 1.7))) * H; };
    for (int x = 0; x < W; x++) {
      double u = double(x) / H, y = f(u), dy = (f(u + 1.0 / H) - y);
      t.y[x] = float(y);
      t.k[x] = float(1 / std::sqrt(1 + dy * dy));
    }
    sheets.push_back(std::move(t));
  }
  Color s0 = rgb(s.sky[0]), s1 = rgb(s.sky[1]);
  unsigned seed = 12345;
  const float edge = H * 0.010f, soft = H * 0.075f;
  for (int y = 0; y < H; y++) {
    auto* row = reinterpret_cast<unsigned*>(data + y * stride);
    for (int x = 0; x < W; x++) {
      float gx = float(x) / W, gy = float(y) / H, q = std::min(1.f, gy * 1.5f + gx * 0.25f);
      float r = float(s0.r + (s1.r - s0.r) * q), g = float(s0.g + (s1.g - s0.g) * q), b = float(s0.b + (s1.b - s0.b) * q);
      for (auto& t : sheets) {
        float d = (y - t.y[x]) * t.k[x];
        if (d < -soft * 3) continue;
        if (d < 0.5f) {  // shade cast upwards on whatever is behind
          float e = std::max(0.f, -d) / soft, sh = 1 - 0.20f * std::exp(-e * 1.9f);
          r *= sh; g *= sh; b *= sh;
        }
        float m = std::clamp(d + 0.5f, 0.f, 1.f);
        if (m <= 0) continue;
        float p = std::clamp(d / (H * 0.42f) + gx * 0.55f - 0.12f, 0.f, 1.f);
        p = p * p * (3 - 2 * p);
        float glow = 0.34f * std::exp(-d / edge) + 0.13f * std::exp(-d / (soft * 1.2f));
        float cr_ = float(t.a.r + (t.b.r - t.a.r) * p), cg = float(t.a.g + (t.b.g - t.a.g) * p), cb = float(t.a.b + (t.b.b - t.a.b) * p);
        cr_ += (1 - cr_) * glow; cg += (1 - cg) * glow; cb += (1 - cb) * glow;
        r += (cr_ - r) * m; g += (cg - g) * m; b += (cb - b) * m;
      }
      seed = seed * 1664525 + 1013904223;
      float n = float(seed >> 24) / 255.f;  // dither, against banding
      auto to = [n](float v) { return unsigned(std::clamp(v, 0.f, 1.f) * 254.f + n); };
      row[x] = to(r) << 16 | to(g) << 8 | to(b);
    }
  }
  cairo_surface_mark_dirty(img);
  cairo_set_source_surface(cr, img, 0, 0);
  cairo_paint(cr);
  cairo_surface_destroy(img);
}

bool wallpaperDark(const string& name) {
  if (name.empty() || name[0] != '/') return name == "night" || name == "dusk" || name == "aurora" || name == "ember" || name == "graphite" || name == "moonlight" || name == "flock";
  cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 32, 32);
  cairo_t* cr = cairo_create(s);
  drawWallpaper(cr, 32, 32, name);
  cairo_destroy(cr);
  cairo_surface_flush(s);
  long sum = 0;
  auto* d = cairo_image_surface_get_data(s);
  for (int i = 0; i < 32 * 3; i++) sum += d[i * 4] + 2 * d[i * 4 + 1] + d[i * 4 + 2];
  cairo_surface_destroy(s);
  return sum / (32 * 3 * 4) < 135;
}

double mountainRidge(double x, unsigned seed) { return ridge(x, seed); }
void drawFlyingBird(cairo_t* cr, double x, double y, double span, double lift, double lean, Color c) {
  double u = span / 2, t = -0.62 * lift;  // wing tips
  cairo_save(cr);
  cairo_translate(cr, x, y);
  cairo_rotate(cr, lean);
  cairo_scale(cr, u, u);
  cairo_new_path(cr);
  cairo_move_to(cr, -1, t);
  cairo_curve_to(cr, -0.72, t * 0.98 - 0.20, -0.34, t * 0.35 - 0.24, -0.06, -0.07);
  cairo_curve_to(cr, -0.02, -0.11, 0.02, -0.11, 0.06, -0.07);
  cairo_curve_to(cr, 0.34, t * 0.35 - 0.24, 0.72, t * 0.98 - 0.20, 1, t);
  cairo_curve_to(cr, 0.74, t * 0.80 - 0.02, 0.38, t * 0.25 + 0.02, 0.10, 0.10);
  cairo_curve_to(cr, 0.07, 0.20, 0.05, 0.25, 0, 0.27);
  cairo_curve_to(cr, -0.05, 0.25, -0.07, 0.20, -0.10, 0.10);
  cairo_curve_to(cr, -0.38, t * 0.25 + 0.02, -0.74, t * 0.80 - 0.02, -1, t);
  cairo_close_path(cr);
  cairo_restore(cr);
  cairo_set_source_rgba(cr, c.r, c.g, c.b, c.a);
  cairo_fill(cr);
}
// A pipit whose feet are at x, y
static void sitting(cairo_t* cr, double x, double y, double size, Color c, bool left) {
  cairo_save(cr);
  cairo_translate(cr, x, y);
  double k = size / 18;
  cairo_scale(cr, left ? -k : k, k);
  cairo_translate(cr, -13, -20.8);
  cairo_set_source_rgba(cr, c.r, c.g, c.b, c.a);
  cairo_new_path(cr); path(cr, Bird); cairo_fill(cr);
  cairo_set_line_width(cr, 0.7);
  cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
  cairo_new_path(cr); path(cr, "M11.6 17 L12 20.8 M14.4 16.6 L14.2 20.8"); cairo_stroke(cr);
  cairo_restore(cr);
}
static void branch(cairo_t* cr, double w, double h, Color c) {
  cairo_save(cr);
  cairo_translate(cr, w, 0);
  cairo_scale(cr, h, h);  // measured from the right edge, in heights of the screen
  cairo_set_source_rgba(cr, c.r, c.g, c.b, c.a);
  cairo_new_path(cr);
  path(cr, "M0.02 0.50 C-0.16 0.575 -0.34 0.590 -0.52 0.600 C-0.70 0.612 -0.84 0.640 -0.98 0.700 C-0.84 0.655 -0.70 0.632 -0.52 0.624 C-0.32 0.618 -0.14 0.612 0.02 0.560 Z");
  cairo_fill(cr);
  path(cr, "M-0.70 0.636 C-0.79 0.612 -0.86 0.565 -0.90 0.515 C-0.85 0.552 -0.78 0.595 -0.66 0.622 Z M-0.24 0.590 C-0.30 0.640 -0.33 0.700 -0.34 0.770 C-0.31 0.700 -0.27 0.645 -0.19 0.600 Z");
  cairo_fill(cr);
  auto leaf = [&](double x, double y, double size, double turn) {
    cairo_save(cr);
    cairo_translate(cr, x, y); cairo_rotate(cr, turn); cairo_scale(cr, size, size);
    cairo_new_path(cr); path(cr, "M0 0 C0.25 -0.32 0.7 -0.34 1 0 C0.7 0.26 0.25 0.26 0 0 Z");
    cairo_restore(cr);
    cairo_fill(cr);
  };
  leaf(-0.90, 0.517, 0.075, -2.3); leaf(-0.86, 0.555, 0.065, -1.2); leaf(-0.975, 0.697, 0.085, 2.6); leaf(-0.88, 0.663, 0.065, 1.7);
  leaf(-0.34, 0.765, 0.080, 1.9); leaf(-0.33, 0.715, 0.065, 0.5); leaf(-0.315, 0.670, 0.060, 2.7); leaf(-0.13, 0.565, 0.075, -1.1);
  cairo_restore(cr);
}

void drawWallpaper(cairo_t* cr, double w, double h, const string& name) {
  if (!name.empty() && name[0] == '/') {  // a picture chosen by the user, scaled to cover
    cairo_surface_t* s = cairo_image_surface_create_from_png(name.c_str());
    if (cairo_surface_status(s) == CAIRO_STATUS_SUCCESS) {
      double iw = cairo_image_surface_get_width(s), ih = cairo_image_surface_get_height(s), k = std::max(w / iw, h / ih);
      cairo_save(cr);
      cairo_translate(cr, (w - iw * k) / 2, (h - ih * k) / 2);
      cairo_scale(cr, k, k);
      cairo_set_source_surface(cr, s, 0, 0);
      cairo_paint(cr);
      cairo_restore(cr);
      cairo_surface_destroy(s);
      return;
    }
    cairo_surface_destroy(s);
  }
  auto silk = silks.find(name);
  struct Scheme { unsigned top, mid, low, far, near, sun; double sunY, sunX = 0.70; int seed = 0; double size = 1; };
  static const std::map<string, Scheme> lands{
    {"moor", {0x7FA8A6, 0xC9D6C3, 0xF0E2BE, 0x8FB0A4, 0x12322A, 0xFFF4D6, 0.36}},
    {"dusk", {0x26304F, 0x7A5570, 0xE39A72, 0x7E5F78, 0x191C2E, 0xFFD9A8, 0.50}},
    {"dawn", {0x8FA9D8, 0xF2C4CC, 0xFFE3C4, 0xC9A5BE, 0x3A2C52, 0xFFF1DC, 0.42, 0.30, 5}},
    {"frost", {0x6F9FCB, 0xBFD9EA, 0xEEF5F8, 0xA9C6DA, 0x1D3E5E, 0xFFFFFF, 0.28, 0.62, 9}},
    {"moonlight", {0x060A1C, 0x14224A, 0x37517F, 0x2C4470, 0x060913, 0xF2F4FF, 0.24, 0.34, 13}},
    {"perch", {0x9CC7DF, 0xF3DCD2, 0xFFE9CF, 0xB9C6D2, 0x33506A, 0xFFF6E4, 0.38, 0.28, 21, 1.5}},
    {"flock", {0x3A2B5E, 0xC05A6E, 0xFFB26B, 0x9A5570, 0x1E1734, 0xFFE2B0, 0.44, 0.62, 27, 3.0}},
    {"chorus", {0x8CCFC4, 0xDDEFD8, 0xFFF3D0, 0xA9CFC0, 0x1F5560, 0xFFFFFF, 0.30, 0.78, 33, 1.2}}};
  auto land = lands.find(name);
  if (land == lands.end()) return drawSilk(cr, int(w), int(h), silk != silks.end() ? silk->second : silks.at("tide"));
  const Scheme& s = land->second;
  cairo_pattern_t* g = cairo_pattern_create_linear(0, 0, 0, h * 0.72);
  auto stop = [&](double o, Color c) { cairo_pattern_add_color_stop_rgba(g, o, c.r, c.g, c.b, c.a); };
  stop(0, rgb(s.top)); stop(0.55, rgb(s.mid)); stop(1, rgb(s.low));
  cairo_set_source(cr, g);
  cairo_paint(cr);
  cairo_pattern_destroy(g);
  double sx = w * s.sunX, sy = h * s.sunY, sr = h * 0.055 * s.size;
  g = cairo_pattern_create_radial(sx, sy, sr, sx, sy, sr * (s.size > 2 ? 3.6 : 7));
  stop(0, rgb(s.sun, 0.42)); stop(0.3, rgb(s.sun, 0.20)); stop(0.65, rgb(s.sun, 0.05)); stop(1, rgb(s.sun, 0));
  cairo_set_source(cr, g);
  cairo_paint(cr);
  cairo_pattern_destroy(g);
  Color sun = rgb(s.sun);
  cairo_set_source_rgb(cr, sun.r, sun.g, sun.b);
  cairo_arc(cr, sx, sy, sr, 0, 2 * M_PI);
  cairo_fill(cr);
  const int layers = 6;
  for (int i = 0; i < layers; i++) {
    double t = double(i) / (layers - 1), base = h * (0.50 + 0.09 * i), amp = h * (0.20 - 0.012 * i), f = 3.2 - 0.25 * i;
    Color c = mix(rgb(s.far), rgb(s.near), std::pow(t, 0.8)), foot = mix(c, rgb(s.low), 0.30 * (1 - t));
    cairo_move_to(cr, 0, h);
    for (double x = 0; x <= w + 2; x += 2) cairo_line_to(cr, x, base + amp * 0.5 - amp * ridge(x / h * f * 0.56 + i * 11.3, unsigned(40 + i * 17 + s.seed * 101)));
    cairo_line_to(cr, w + 2, h);
    cairo_close_path(cr);
    g = cairo_pattern_create_linear(0, base - amp * 0.4, 0, base + h * 0.16);
    stop(0, c); stop(1, foot);
    cairo_set_source(cr, g);
    cairo_fill(cr);
    cairo_pattern_destroy(g);
  }
  if (name == "perch") {  // one pipit, close by, on a branch
    Color ink = rgb(0x22314A);
    branch(cr, w, h, ink);
    sitting(cr, w * 0.665, h * 0.602, h * 0.34, ink, false);
  } else if (name == "flock") {
    Rng r{77};
    for (int i = 0; i < 17; i++) {
      double row = (i + 1) / 2, side = i % 2 ? 1 : -1, k = h * 0.047 * (1 + 0.25 * r.next());
      drawFlyingBird(cr, sx - sr * 0.55 + (row * 0.075 + 0.012 * r.next()) * h * (side > 0 ? -1.0 : 1.05), sy - sr * 0.35 + (row * 0.034 + 0.014 * r.next()) * h * (side > 0 ? 1.0 : 0.62), k, r.next() * 1.7 - 0.7, 0.10, rgb(0x1E1734));
    }
  } else if (name == "chorus") {  // a row of them on two wires
    Color ink = rgb(0x1C4450);
    Rng r{5};
    for (int i = 0; i < 2; i++) {
      auto wire = [&](double u) { return h * (0.40 + 0.105 * i + 0.05 * (1 - std::pow(2 * u - 0.75 - 0.2 * i, 2)) - 0.03 * u); };
      cairo_new_path(cr);
      for (double u = 0; u <= 1.001; u += 0.01) cairo_line_to(cr, u * w, wire(u));
      cairo_set_source_rgb(cr, ink.r, ink.g, ink.b);
      cairo_set_line_width(cr, h * 0.0026);
      cairo_stroke(cr);
      double u = i ? 0.33 : 0.12;
      for (int n = i ? 5 : 6; n > 0; n--) {
        double k = h * (0.066 + 0.014 * r.next());
        sitting(cr, u * w, wire(u) + h * 0.001, k, ink, r.next() < 0.4);
        u += 0.052 + 0.075 * r.next();
      }
    }
  }
}

}  // namespace perch
