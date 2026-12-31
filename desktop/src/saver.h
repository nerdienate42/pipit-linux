// The screensaver: hills drifting past while a whole day goes by in a few minutes, and pipits crossing the sky.
#pragma once
#include "perch.h"
#include <algorithm>
#include <cmath>
#include <ctime>
#include <vector>

namespace perch {

class Scenery {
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
  unsigned dice = 7;
  double chance() { dice = dice * 1664525 + 1013904223; return double(dice >> 8) / double(1 << 24); }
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
  void paint(cairo_t* cr, double w, double h, double t) {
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

}  // namespace perch
