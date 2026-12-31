// The screensavers. Each is a picture that only depends on the time, painted about 25 times a second.
#pragma once
#include "perch.h"
#include <algorithm>
#include <cmath>
#include <ctime>
#include <vector>

namespace perch {

struct Scene {
  virtual ~Scene() = default;
  virtual void paint(cairo_t* cr, double w, double h, double t) = 0;

 protected:
  unsigned dice = 7;
  double chance() { dice = dice * 1664525 + 1013904223; return double(dice >> 8) / double(1 << 24); }
  static void stop(cairo_pattern_t* g, double o, Color c) { cairo_pattern_add_color_stop_rgba(g, o, c.r, c.g, c.b, c.a); }
  static void flood(cairo_t* cr, cairo_pattern_t* g) { cairo_set_source(cr, g); cairo_pattern_destroy(g); }
  static void sky(cairo_t* cr, double h, std::initializer_list<std::pair<double, unsigned>> colors) {
    cairo_pattern_t* g = cairo_pattern_create_linear(0, 0, 0, h);
    for (auto& [o, c] : colors) stop(g, o, rgb(c));
    flood(cr, g); cairo_paint(cr);
  }
  static void glow(cairo_t* cr, double x, double y, double r, Color c, double alpha) {
    cairo_pattern_t* g = cairo_pattern_create_radial(x, y, 0, x, y, r);
    for (auto [o, k] : {std::pair{0.0, 1.0}, {0.25, 0.42}, {0.6, 0.10}, {1.0, 0.0}}) { c.a = alpha * k; stop(g, o, c); }
    cairo_set_source(cr, g);
    cairo_rectangle(cr, x - r, y - r, 2 * r, 2 * r);
    cairo_fill(cr);
    cairo_pattern_destroy(g);
  }
  static void stars(cairo_t* cr, double w, double h, double t, int n, double part) {
    for (int i = 0; i < n; i++) {
      double x = std::fmod(i * 0.61803, 1.0) * w, y = std::fmod(i * 0.38197 + i * i * 0.0137, 1.0) * h * part;
      cairo_set_source_rgba(cr, 1, 1, 1, (0.40 + 0.35 * std::sin(t * 0.9 + i * 1.7)) * (1 - 0.8 * y / (h * part)));
      cairo_arc(cr, x, y, h * (0.0008 + 0.0011 * ((i * 7) % 5) / 4), 0, 2 * M_PI);
      cairo_fill(cr);
    }
  }
  // Land at the foot of the picture, drifting along by move
  static void ridge(cairo_t* cr, double w, double h, double base, double height, double f, double move, unsigned seed, Color top, Color foot) {
    cairo_new_path(cr);
    cairo_move_to(cr, 0, h);
    for (double x = 0; x <= w + 3; x += 3) cairo_line_to(cr, x, base - height * mountainRidge((x / h + move) * f, seed));
    cairo_line_to(cr, w + 3, h);
    cairo_close_path(cr);
    cairo_pattern_t* g = cairo_pattern_create_linear(0, base - height, 0, base + h * 0.12);
    stop(g, 0, top); stop(g, 1, foot);
    flood(cr, g);
    cairo_fill(cr);
  }
};

// Hills drifting past while a whole day goes by in a few minutes, and pipits crossing the sky
class Scenery : public Scene {
  struct Hour { unsigned top, mid, low, far, near, light; };
  static constexpr int Hours = 5;
  static const Hour& hour(int i) {
    static const Hour h[Hours] = {{0x8FA9D8, 0xF2C4CC, 0xFFE3C4, 0xC9A5BE, 0x3A2C52, 0xFFF1DC},   // morning
                                  {0x6FB2DC, 0xBFE0EA, 0xF3F6EC, 0x9CC6CF, 0x1D4A5E, 0xFFFDF2},   // day
                                  {0x3A2B5E, 0xC05A6E, 0xFFB26B, 0x9A5570, 0x1E1734, 0xFFDFA8},   // evening
                                  {0x060A1C, 0x14224A, 0x37517F, 0x2C4470, 0x060913, 0xF2F4FF},   // night
                                  {0x0B1030, 0x2A2A5E, 0x6E5A8C, 0x453F70, 0x0D0C22, 0xE9EAFF}};  // before dawn
    return h[i % Hours];
  }
  struct Bird { double x, y, z, beat, pace; };
  vector<Bird> birds;
  double next = 4, last = 0;
  void flock(double w) {
    int n = 5 + int(chance() * 9);
    double y = 0.12 + 0.24 * chance(), z = 0.022 + 0.022 * chance(), pace = 0.045 + 0.03 * chance();
    for (int i = 0; i < n; i++) {
      int row = (i + 1) / 2, side = i % 2 ? 1 : -1;
      birds.push_back({-0.05 - row * z * (1.5 + 0.4 * chance()) , y + side * row * z * (0.75 + 0.3 * chance()), z * (0.9 + 0.25 * chance()), chance() * 6, pace});
    }
    next = last + 14 + 22 * chance() + w * 0;
  }

 public:
  void paint(cairo_t* cr, double w, double h, double t) override {
    const double each = 48;  // seconds for a part of the day
    double at = std::fmod(t / each + 0.35, double(Hours)), u = at - std::floor(at);
    u = std::clamp((u - 0.25) / 0.75, 0.0, 1.0);
    u = u * u * (3 - 2 * u);
    const Hour &a = hour(int(at)), &b = hour(int(at) + 1);
    auto blend = [&](unsigned Hour::*c) { return mix(rgb(a.*c), rgb(b.*c), u); };
    Color top = blend(&Hour::top), mid = blend(&Hour::mid), low = blend(&Hour::low), far = blend(&Hour::far), near = blend(&Hour::near), light = blend(&Hour::light);
    auto stop = [](cairo_pattern_t* g, double o, Color c) { cairo_pattern_add_color_stop_rgba(g, o, c.r, c.g, c.b, c.a); };
    auto flood = [&](cairo_pattern_t* g) { cairo_set_source(cr, g); cairo_pattern_destroy(g); };
    cairo_pattern_t* g = cairo_pattern_create_linear(0, 0, 0, h * 0.72);
    stop(g, 0, top); stop(g, 0.55, mid); stop(g, 1, low);
    flood(g); cairo_paint(cr);

    // Stars come out as the sky darkens
    double dark = std::clamp(1 - (top.r + top.g + top.b) / 0.75, 0.0, 1.0);
    if (dark > 0) for (int i = 0; i < 90; i++) {
      double sx = std::fmod(i * 0.61803, 1.0) * w, sy = std::fmod(i * 0.38197 + i * i * 0.0137, 1.0) * h * 0.42, s = h * (0.0009 + 0.0011 * ((i * 7) % 5) / 4);
      double k = dark * (0.45 + 0.35 * std::sin(t * 0.9 + i * 1.7)) * (1 - sy / (h * 0.5));
      cairo_set_source_rgba(cr, 1, 1, 1, std::max(0.0, k));
      cairo_arc(cr, sx, sy, s, 0, 2 * M_PI);
      cairo_fill(cr);
    }
    // Sun by day, moon by night: each crosses in an arc while its part of the day lasts
    auto disc = [&](double from, double length, double size) {
      double p = std::fmod(at - from + Hours, double(Hours)) / length;
      if (p >= 1) return;
      double x = w * (-0.1 + 1.2 * p), y = h * (0.60 - 0.42 * std::sin(p * M_PI)), r = h * size;
      cairo_pattern_t* q = cairo_pattern_create_radial(x, y, r, x, y, r * 6);
      Color c = light;
      c.a = 0.40; stop(q, 0, c); c.a = 0.17; stop(q, 0.3, c); c.a = 0.04; stop(q, 0.65, c); c.a = 0; stop(q, 1, c);
      flood(q); cairo_paint(cr);
      cairo_set_source_rgb(cr, light.r, light.g, light.b);
      cairo_arc(cr, x, y, r, 0, 2 * M_PI);
      cairo_fill(cr);
    };
    disc(0, 2.9, 0.062);
    disc(3.05, 1.9, 0.045);

    // Pipits
    double dt = std::clamp(t - last, 0.0, 0.2);
    last = t;
    if (t > next && birds.empty()) flock(w);
    Color ink = near;
    for (auto& f : birds) {
      f.x += f.pace * dt; f.beat += dt * 7.5;
      double rest = std::sin(f.beat * 0.16 + f.y * 40);  // a few beats, then a glide
      drawFlyingBird(cr, f.x * h, (f.y + 0.008 * std::sin(f.beat * 0.4)) * h, f.z * h, rest > 0.55 ? 0.25 : std::sin(f.beat), -0.05, ink);
    }
    if (!birds.empty() && std::all_of(birds.begin(), birds.end(), [&](const Bird& f) { return f.x * h > w + 40; })) birds.clear();

    const int layers = 6;
    for (int i = 0; i < layers; i++) {
      double k = double(i) / (layers - 1), base = h * (0.53 + 0.085 * i), amp = h * (0.20 - 0.012 * i), f = 3.2 - 0.25 * i, move = t * (0.0035 + 0.0075 * k);
      Color c = mix(far, near, std::pow(k, 0.8)), foot = mix(c, low, 0.32 * (1 - k));
      cairo_new_path(cr);
      cairo_move_to(cr, 0, h);
      for (double x = 0; x <= w + 3; x += 3) cairo_line_to(cr, x, base + amp * 0.5 - amp * mountainRidge((x / h + move) * f * 0.56 + i * 11.3, unsigned(340 + i * 17)));
      cairo_line_to(cr, w + 3, h);
      cairo_close_path(cr);
      g = cairo_pattern_create_linear(0, base - amp * 0.4, 0, base + h * 0.16);
      stop(g, 0, c); stop(g, 1, foot);
      flood(g);
      cairo_fill(cr);
    }
  }
};

// Starlings before they roost: hundreds of birds that move as one, over reeds at dusk
class Murmuration : public Scene {
  struct Bird { double x, y, z, vx, vy, vz, beat, a, b, c; };  // a, b, c: its place in the flock
  vector<Bird> flock;
  double last = -1;

 public:
  void paint(cairo_t* cr, double w, double h, double t) override {
    sky(cr, h, {{0, 0x27305E}, {0.30, 0x6A4A7E}, {0.55, 0xD0697A}, {0.74, 0xF9A56E}, {0.86, 0xFFD79A}, {1, 0xFFD79A}});
    glow(cr, w * 0.68, h * 0.80, h * 0.55, rgb(0xFFF0C8), 0.75);
    cairo_set_source_rgb(cr, 1, 0.95, 0.82);
    cairo_arc(cr, w * 0.68, h * 0.80, h * 0.045, 0, 2 * M_PI); cairo_fill(cr);
    if (flock.empty()) for (int i = 0; i < 900; i++) {
      double u = chance() * 2 * M_PI, v = chance() * 2 - 1, r = std::pow(chance(), 0.55), q = std::sqrt(1 - v * v);
      flock.push_back({r * q * std::cos(u) * 0.5, r * v * 0.2, r * q * std::sin(u) * 0.5, 0, 0, 0, chance() * 6, r * q * std::cos(u), r * v, r * q * std::sin(u)});
    }
    double dt = last < 0 ? 0.04 : std::clamp(t - last, 0.0, 0.08);
    last = t;
    // Everybody is drawn to a place that wanders; a slow wave through the flock turns it inside out
    double gx = 0.62 * std::sin(t * 0.23) + 0.20 * std::sin(t * 0.51 + 1), gy = 0.13 * std::sin(t * 0.37) + 0.06 * std::sin(t * 0.83), gz = 0.4 * std::cos(t * 0.29);
    double turn = t * 0.35 + 1.2 * std::sin(t * 0.21), ct = std::cos(turn), st = std::sin(turn), roll = 0.55 * std::sin(t * 0.27), cr_ = std::cos(roll), sr = std::sin(roll);
    double longer = 0.46 + 0.20 * std::sin(t * 0.33), taller = 0.17 + 0.08 * std::sin(t * 0.47 + 2), deeper = 0.34;
    size_t n = flock.size();
    for (size_t i = 0; i < n; i++) {
      Bird& b = flock[i];
      double ox = b.a * longer, oy = b.b * taller * (1 - 0.6 * b.a * std::sin(t * 0.29)) + 0.11 * std::sin(b.a * 3.2 - t * 1.1) + 0.05 * std::sin(b.a * 6 + b.c * 4 + t * 1.7), oz = b.c * deeper;
      double px = ox * ct - oz * st, pz = ox * st + oz * ct, dx = gx + px * cr_ - oy * sr - b.x, dy = gy + px * sr + oy * cr_ - b.y, dz = gz + pz - b.z;
      double ax = dx * 3.0 - b.vx * 1.1, ay = dy * 3.0 - b.vy * 1.1, az = dz * 3.0 - b.vz * 1.1;
      for (int k = 1; k <= 5; k++) {  // a few of the others: keep apart, go along
        const Bird& o = flock[(i + size_t(k * k * 37)) % n];
        double ex = b.x - o.x, ey = b.y - o.y, ez = b.z - o.z, d = ex * ex + ey * ey + ez * ez + 0.0004;
        if (d < 0.012) { double f = 0.0022 / d; ax += ex * f; ay += ey * f; az += ez * f; }
      }
      b.vx += ax * dt; b.vy += ay * dt; b.vz += az * dt;
      b.x += b.vx * dt; b.y += b.vy * dt; b.z += b.vz * dt; b.beat += dt * 13;
    }
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    for (auto& b : flock) {
      double k = 1 / (1.7 + b.z), x = w / 2 + b.x * h * 1.35 * k, y = h * 0.36 + b.y * h * 1.35 * k, s = h * 0.0088 * k, flap = std::sin(b.beat);
      double tilt = std::clamp(b.vy * 1.5, -0.7, 0.7) * (b.vx < 0 ? -1 : 1), nx = std::cos(tilt), ny = std::sin(tilt);
      cairo_set_source_rgba(cr, 0.11, 0.07, 0.17, std::clamp(1.35 * k, 0.35, 0.95));
      cairo_set_line_width(cr, s * 0.42);
      cairo_move_to(cr, x + nx * s * 1.3, y + ny * s * 1.3 - flap * s);
      cairo_line_to(cr, x, y);
      cairo_line_to(cr, x - nx * s * 1.3, y - ny * s * 1.3 - flap * s);
      cairo_stroke(cr);
    }
    ridge(cr, w, h, h * 0.93, h * 0.10, 0.9, 3 + t * 0.001, 77, rgb(0x5B3A5C), rgb(0x3A2444));
    // Reeds, bending in the wind
    cairo_set_source_rgb(cr, 0.085, 0.055, 0.125);
    cairo_rectangle(cr, 0, h * 0.965, w, h * 0.04); cairo_fill(cr);
    unsigned d = 99;
    for (double x = 0; x < w; x += h * 0.0085) {
      d = d * 1664525 + 1013904223;
      double q = double(d >> 16) / 65536, len = h * (0.05 + 0.09 * q) * (0.7 + 0.3 * std::sin(x / h * 5)), lean = h * (0.010 * std::sin(t * 0.9 + x / h * 6) + 0.006 * std::sin(t * 2.1 + x * 0.05 + q * 6));
      cairo_set_line_width(cr, h * 0.0016);
      cairo_move_to(cr, x, h);
      cairo_curve_to(cr, x, h - len * 0.4, x + lean * 0.4, h * 0.975 - len * 0.7, x + lean, h * 0.975 - len);
      cairo_stroke(cr);
      if (q > 0.55) { cairo_set_line_width(cr, h * 0.0052); cairo_move_to(cr, x + lean, h * 0.975 - len); cairo_line_to(cr, x + lean * 1.15, h * 0.975 - len - h * 0.022); cairo_stroke(cr); }
    }
  }
};

// Northern lights over a still lake
class Aurora : public Scene {
 public:
  void paint(cairo_t* cr, double w, double h, double t) override {
    const double shore = h * 0.70;
    cairo_save(cr);
    cairo_rectangle(cr, 0, 0, w, shore); cairo_clip(cr);
    above(cr, w, h, t);
    cairo_restore(cr);
    // The lake shows it all upside down, darker and a little restless
    cairo_save(cr);
    cairo_rectangle(cr, 0, shore, w, h - shore); cairo_clip(cr);
    cairo_translate(cr, 0, shore * (1 + 0.62)); cairo_scale(cr, 1, -0.62);
    above(cr, w, h, t);
    cairo_restore(cr);
    cairo_pattern_t* g = cairo_pattern_create_linear(0, shore, 0, h);
    stop(g, 0, rgb(0x050B1C, 0.25)); stop(g, 1, rgb(0x030713, 0.45));
    flood(cr, g);
    cairo_rectangle(cr, 0, shore, w, h - shore); cairo_fill(cr);
    for (int i = 0; i < 26; i++) {
      double u = i / 26.0, y = shore + (h - shore) * u * u, len = w * (0.05 + 0.10 * std::fmod(i * 0.61803, 1.0)), x = std::fmod(i * 0.381 + 0.01 * std::sin(t * 0.3 + i) + t * 0.0016 * (1 + i % 3), 1.0) * (w + 2 * len) - len;
      cairo_set_source_rgba(cr, 0.75, 1, 0.92, 0.05 + 0.05 * std::sin(t * 0.8 + i * 2));
      cairo_rectangle(cr, x, y, len, h * (0.0008 + 0.0018 * u)); cairo_fill(cr);
    }
  }

 private:
  void above(cairo_t* cr, double w, double h, double t) {
    sky(cr, h * 0.72, {{0, 0x050918}, {0.6, 0x0B1A35}, {1, 0x15324C}});
    stars(cr, w, h, t, 130, 0.62);
    static const unsigned tones[3][2] = {{0x3DF5A5, 0x2A7BE0}, {0x59E8C8, 0x7B4DE0}, {0x8CF58A, 0xC94BB8}};
    const double step = std::max(3.0, w / 260);
    for (int band = 0; band < 3; band++) for (double x = -step; x < w + step; x += step) {
      double u = x / h, p = t * (0.10 + 0.035 * band) + band * 2.1;
      double y = h * (0.44 - 0.09 * band) + h * (0.060 * std::sin(u * 2.1 + p) + 0.035 * std::sin(u * 4.7 - p * 1.4 + band) + 0.014 * std::sin(u * 11 + p * 2.2));
      double rays = 0.55 + 0.30 * std::sin(u * 23 + std::sin(u * 7 + p) * 3 + p * 2.5) * std::sin(u * 9.1 - p * 1.7), length = h * (0.18 + 0.11 * std::sin(u * 3.1 + p * 1.2 + band)) * (0.75 + rays * 0.5);
      double bright = std::max(0.0, 0.62 + 0.38 * std::sin(u * 1.3 - p * 0.9 + band * 1.9)) * rays * (1.0 - 0.18 * band);
      cairo_pattern_t* g = cairo_pattern_create_linear(0, y - length, 0, y + h * 0.035);
      Color low = rgb(tones[band][0]), high = rgb(tones[band][1]);
      high.a = 0; stop(g, 0, high); high.a = bright * 0.38; stop(g, 0.40, high); low.a = bright; stop(g, 0.84, low); low.a = 0; stop(g, 1, low);
      flood(cr, g);
      cairo_rectangle(cr, x, y - length, step + 0.6, length + h * 0.035);
      cairo_fill(cr);
    }
    ridge(cr, w, h, h * 0.70, h * 0.17, 1.1, 1.4, 512, rgb(0x0D1C33), rgb(0x0A1528));
    ridge(cr, w, h, h * 0.705, h * 0.075, 2.0, 5.2, 93, rgb(0x060E1C), rgb(0x040A15));
  }
};

// Snow in a valley of firs, lit by the moon and a cabin window
class Snowfall : public Scene {
  static void fir(cairo_t* cr, double x, double y, double s, Color c) {
    cairo_set_source_rgb(cr, c.r, c.g, c.b);
    for (int i = 0; i < 5; i++) {
      double top = y - s + s * 0.165 * i, wide = s * (0.09 + 0.055 * i);
      cairo_move_to(cr, x, top);
      cairo_curve_to(cr, x + wide * 0.3, top + s * 0.14, x + wide * 0.6, top + s * 0.20, x + wide, top + s * 0.25);
      cairo_curve_to(cr, x + wide * 0.4, top + s * 0.225, x - wide * 0.4, top + s * 0.225, x - wide, top + s * 0.25);
      cairo_curve_to(cr, x - wide * 0.6, top + s * 0.20, x - wide * 0.3, top + s * 0.14, x, top);
    }
    cairo_rectangle(cr, x - s * 0.02, y - s * 0.12, s * 0.04, s * 0.14);
    cairo_fill(cr);
  }

 public:
  void paint(cairo_t* cr, double w, double h, double t) override {
    sky(cr, h, {{0, 0x101A3C}, {0.5, 0x33497C}, {0.8, 0x7E92BE}, {1, 0xB9C4DE}});
    stars(cr, w, h, t, 60, 0.4);
    double mx = w * (0.22 + 0.03 * std::sin(t * 0.01)), my = h * 0.22;
    glow(cr, mx, my, h * 0.42, rgb(0xEAF0FF), 0.55);
    cairo_set_source_rgb(cr, 0.96, 0.97, 1); cairo_arc(cr, mx, my, h * 0.042, 0, 2 * M_PI); cairo_fill(cr);
    ridge(cr, w, h, h * 0.68, h * 0.24, 0.8, 2.2, 61, rgb(0x8796C2), rgb(0xA9B5D6));
    ridge(cr, w, h, h * 0.76, h * 0.15, 1.2, 4.1, 28, rgb(0x6C7DAE), rgb(0x93A2CB));
    auto row = [&](double base, double size, double gap, unsigned seed, Color c) {
      unsigned d = seed;
      for (double x = -gap; x < w + gap; x += gap) { d = d * 1664525 + 1013904223; double q = double(d >> 16) / 65536; fir(cr, x + gap * 0.6 * q, base + size * 0.12 * q, size * (0.65 + 0.55 * q), c); }
    };
    row(h * 0.80, h * 0.10, h * 0.046, 5, rgb(0x46588A));
    row(h * 0.86, h * 0.17, h * 0.085, 11, rgb(0x2C3A66));
    ridge(cr, w, h, h * 0.885, h * 0.045, 1.0, 0.7, 7, rgb(0xDCE4F5), rgb(0xB7C3E2));
    // The cabin
    double cx = w * 0.64, cy = h * 0.875, s = h * 0.055, flick = 0.9 + 0.06 * std::sin(t * 5.1) + 0.04 * std::sin(t * 8.7);
    glow(cr, cx, cy - s * 0.4, h * 0.22, rgb(0xFFC46B), 0.45 * flick);
    cairo_set_source_rgb(cr, 0.16, 0.13, 0.20); cairo_rectangle(cr, cx - s, cy - s * 0.85, 2 * s, s * 0.95); cairo_fill(cr);
    cairo_set_source_rgb(cr, 0.95, 0.97, 1);
    cairo_move_to(cr, cx - s * 1.28, cy - s * 0.78); cairo_line_to(cr, cx, cy - s * 1.62); cairo_line_to(cr, cx + s * 1.28, cy - s * 0.78); cairo_line_to(cr, cx + s * 1.1, cy - s * 0.70);
    cairo_line_to(cr, cx, cy - s * 1.38); cairo_line_to(cr, cx - s * 1.1, cy - s * 0.70); cairo_close_path(cr); cairo_fill(cr);
    cairo_set_source_rgb(cr, 0.16, 0.13, 0.20); cairo_move_to(cr, cx - s, cy - s * 0.76); cairo_line_to(cr, cx, cy - s * 1.40); cairo_line_to(cr, cx + s, cy - s * 0.76); cairo_close_path(cr); cairo_fill(cr);
    cairo_set_source_rgba(cr, 1, 0.80, 0.42, flick);
    for (double o : {-0.55, 0.22}) { cairo_rectangle(cr, cx + o * s, cy - s * 0.60, s * 0.34, s * 0.36); cairo_fill(cr); }
    for (int i = 0; i < 9; i++) {  // smoke
      double a = std::fmod(t * 0.055 + i / 9.0, 1.0);
      cairo_set_source_rgba(cr, 0.90, 0.92, 1, 0.16 * (1 - a) * std::min(1.0, a * 8));
      cairo_arc(cr, cx + s * 0.6 + s * (0.5 * a + 0.35 * std::sin(a * 5 + t * 0.3)), cy - s * 1.5 - a * h * 0.17, s * (0.10 + 0.5 * a), 0, 2 * M_PI); cairo_fill(cr);
    }
    row(h * 1.02, h * 0.36, h * 0.38, 23, rgb(0x141C3A));
    // Flakes in four depths, the near ones large and soft
    for (int layer = 0; layer < 4; layer++) {
      int n = 150 - layer * 32;
      double size = h * (0.0013 + 0.0014 * layer), fall = 0.035 + 0.024 * layer, wind = 0.012 + 0.010 * layer;
      cairo_set_source_rgba(cr, 1, 1, 1, layer == 3 ? 0.50 : 0.80);
      for (int i = 0; i < n; i++) {
        double q = std::fmod(i * 0.7548 + layer * 0.31, 1.0), p = std::fmod(i * 0.5698 + layer * 0.17, 1.0);
        double y = std::fmod(p + t * fall * (0.8 + 0.4 * q), 1.0), x = std::fmod(q + t * wind + 0.012 * std::sin(t * 0.8 + i) + 1, 1.0);
        cairo_new_sub_path(cr);
        cairo_arc(cr, x * (w + 20) - 10, y * (h + 20) - 10, size * (0.7 + 0.6 * p), 0, 2 * M_PI);
      }
      cairo_fill(cr);
    }
  }
};

// A summer meadow after dark, full of fireflies
class Fireflies : public Scene {
 public:
  void paint(cairo_t* cr, double w, double h, double t) override {
    sky(cr, h, {{0, 0x071326}, {0.45, 0x12304A}, {0.70, 0x2C5F63}, {0.82, 0x6E9A78}, {1, 0x6E9A78}});
    stars(cr, w, h, t, 90, 0.5);
    ridge(cr, w, h, h * 0.80, h * 0.17, 0.9, 8.2 + t * 0.0008, 140, rgb(0x1E4650), rgb(0x2B5C5A));
    ridge(cr, w, h, h * 0.86, h * 0.12, 1.5, 1.7 + t * 0.0014, 44, rgb(0x11303A), rgb(0x183F40));
    auto swarm = [&](int from, int to, double size) {
      for (int i = from; i < to; i++) {
        double q = std::fmod(i * 0.61803, 1.0), p = std::fmod(i * 0.75488, 1.0), r = std::fmod(i * 0.56984, 1.0);
        double x = q + 0.05 * std::sin(t * (0.13 + 0.1 * r) + i) + 0.02 * std::sin(t * 0.47 + i * 3), y = 0.55 + 0.42 * p + 0.04 * std::sin(t * (0.19 + 0.1 * q) + i * 2) + 0.012 * std::sin(t * 0.71 + i);
        double beat = std::sin(t * (0.55 + 0.5 * p) + i * 2.4), light = std::pow(std::max(0.0, beat), 2.2);
        if (light < 0.02) continue;
        double s = h * size * (0.7 + 0.6 * r);
        glow(cr, x * w, y * h, s * 9, rgb(0xD8FF7A), 0.60 * light);
        cairo_set_source_rgba(cr, 0.97, 1, 0.80, light);
        cairo_arc(cr, x * w, y * h, s * 0.75, 0, 2 * M_PI); cairo_fill(cr);
      }
    };
    swarm(0, 46, 0.0024);
    grass(cr, w, h, t, 0.115, 0.0105, 0x0B2027, 3);
    swarm(46, 74, 0.0040);
    grass(cr, w, h, t, 0.20, 0.019, 0x050F16, 17);
  }

 private:
  void grass(cairo_t* cr, double w, double h, double t, double tall, double gap, unsigned tone, unsigned seed) {
    Color c = rgb(tone);
    cairo_set_source_rgb(cr, c.r, c.g, c.b);
    unsigned d = seed;
    for (double x = -0.05 * h; x < w + 0.05 * h; x += h * gap * 0.55) {
      d = d * 1664525 + 1013904223;
      double q = double(d >> 16) / 65536; d = d * 1664525 + 1013904223;
      double r = double(d >> 16) / 65536, len = h * tall * (0.35 + 0.65 * q), wind = 0.5 * std::sin(t * 0.55 + x / h * 2.2) + 0.25 * std::sin(t * 1.3 + x / h * 7), lean = len * ((r - 0.5) * 0.7 + 0.16 * wind), wide = h * gap * 0.17;
      cairo_move_to(cr, x - wide, h + 1);
      cairo_curve_to(cr, x - wide * 0.8, h - len * 0.5, x + lean * 0.5, h - len * 0.8, x + lean, h - len);
      cairo_curve_to(cr, x + lean * 0.5 + wide, h - len * 0.75, x + wide, h - len * 0.45, x + wide, h + 1);
      cairo_close_path(cr);
    }
    cairo_fill(cr);
  }
};

// Broad bands of colour, rolling through each other like the wallpapers come alive
class Tides : public Scene {
 public:
  void paint(cairo_t* cr, double w, double h, double t) override {
    static const unsigned sets[][4] = {{0x0B1B4D, 0x1668E3, 0x35C4D8, 0xBFF3EA}, {0x2A0F4F, 0x7B4DE0, 0xE0609B, 0xFFD0A8}, {0x062F33, 0x0B8F87, 0x66CF8E, 0xF3F3B5}, {0x40102E, 0xD93A74, 0xFF8A5B, 0xFFE2A6}};
    const double each = 40;
    double at = t / each, u = std::clamp((at - std::floor(at) - 0.6) / 0.4, 0.0, 1.0);
    u = u * u * (3 - 2 * u);
    auto tone = [&](double k) {  // 0 to 1 through the four colours, on their way to the next set
      auto of = [&](int s) { const unsigned* c = sets[s % 4]; double p = std::clamp(k, 0.0, 1.0) * 3; int i = std::min(2, int(p)); return mix(rgb(c[i]), rgb(c[i + 1]), p - i); };
      return mix(of(int(at)), of(int(at) + 1), u);
    };
    cairo_pattern_t* g = cairo_pattern_create_linear(0, 0, w * 0.4, h);
    stop(g, 0, tone(1)); stop(g, 1, tone(0.72));
    flood(cr, g); cairo_paint(cr);
    const int bands = 7;
    for (int i = 0; i < bands; i++) {
      double k = double(i) / (bands - 1), base = h * (0.16 + 0.125 * i), p = t * (0.11 + 0.022 * i) * (i % 2 ? 1 : -0.8) + i * 1.9;
      cairo_new_path(cr);
      for (double x = 0; x <= w + 6; x += 6) {
        double v = x / h;
        cairo_line_to(cr, x, base + h * (0.085 * std::sin(v * (1.5 + 0.13 * i) + p) + 0.040 * std::sin(v * (3.1 - 0.2 * i) - p * 1.35 + i) + 0.030 * std::sin(t * 0.23 + i)));
      }
      cairo_line_to(cr, w + 6, std::min(h, base + h * 0.36));  // the next bands hide the rest
      cairo_line_to(cr, 0, std::min(h, base + h * 0.36));
      cairo_close_path(cr);
      Color a = mix(tone(0.86 - 0.80 * k), rgb(0xFFFFFF), 0.10), b = tone(0.66 - 0.66 * k);
      g = cairo_pattern_create_linear(w * (0.5 + 0.5 * std::sin(p * 0.4)), base - h * 0.1, w * 0.5, base + h * 0.42);
      stop(g, 0, a); stop(g, 1, b);
      flood(cr, g);
      cairo_fill(cr);
    }
  }
};

inline const vector<std::pair<string, string>>& sceneNames() {
  static const vector<std::pair<string, string>> v{{"hills", "A Day in the Hills"}, {"murmuration", "Murmuration"}, {"aurora", "Northern Lights"}, {"snow", "Snowfall"}, {"fireflies", "Fireflies"}, {"tides", "Tides"}};
  return v;
}
inline std::unique_ptr<Scene> makeScene(string name) {
  if (name == "random") name = sceneNames()[size_t(time(nullptr)) / 7 % sceneNames().size()].first;
  if (name == "murmuration") return std::make_unique<Murmuration>();
  if (name == "aurora") return std::make_unique<Aurora>();
  if (name == "snow") return std::make_unique<Snowfall>();
  if (name == "fireflies") return std::make_unique<Fireflies>();
  if (name == "tides") return std::make_unique<Tides>();
  return std::make_unique<Scenery>();
}

}  // namespace perch
