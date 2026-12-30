// Pictures of every common kind as cairo surfaces, turned the way the camera was held.
#pragma once
#include "perch.h"
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <sys/stat.h>

namespace perch {

inline cairo_surface_t* toSurface(GdkPixbuf* p) {
  int w = gdk_pixbuf_get_width(p), h = gdk_pixbuf_get_height(p), n = gdk_pixbuf_get_n_channels(p), from = gdk_pixbuf_get_rowstride(p);
  cairo_surface_t* s = cairo_image_surface_create(n == 4 ? CAIRO_FORMAT_ARGB32 : CAIRO_FORMAT_RGB24, w, h);
  if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); return nullptr; }
  const guchar* in = gdk_pixbuf_read_pixels(p);
  unsigned char* out = cairo_image_surface_get_data(s);
  int to = cairo_image_surface_get_stride(s);
  for (int y = 0; y < h; y++) {
    const guchar* a = in + size_t(y) * from;
    auto* b = reinterpret_cast<unsigned*>(out + size_t(y) * to);
    if (n == 4) for (int x = 0; x < w; x++, a += 4) {
      unsigned k = a[3];
      b[x] = k << 24 | (a[0] * k + 127) / 255 << 16 | (a[1] * k + 127) / 255 << 8 | (a[2] * k + 127) / 255;
    } else for (int x = 0; x < w; x++, a += 3) b[x] = 0xFF000000u | unsigned(a[0]) << 16 | unsigned(a[1]) << 8 | a[2];
  }
  cairo_surface_mark_dirty(s);
  return s;
}

// The picture no larger than most pixels each way (0: as it is). Null, and why, if it cannot be read.
inline cairo_surface_t* loadPicture(const string& path, int most = 0, string* why = nullptr) {
  int w = 0, h = 0;
  if (!gdk_pixbuf_get_file_info(path.c_str(), &w, &h)) { if (why) *why = "This kind of picture is not supported, or the file is damaged."; return nullptr; }
  if (most <= 0) most = 16000;  // cairo ends at 32767, and memory long before
  GError* e = nullptr;
  bool big = w > most || h > most;
  GdkPixbuf* p = big ? gdk_pixbuf_new_from_file_at_scale(path.c_str(), most, most, TRUE, &e) : gdk_pixbuf_new_from_file(path.c_str(), &e);
  if (!p) { if (why) *why = e ? e->message : "The picture cannot be read."; g_clear_error(&e); return nullptr; }
  GdkPixbuf* q = gdk_pixbuf_apply_embedded_orientation(p);
  g_object_unref(p);
  cairo_surface_t* s = q ? toSurface(q) : nullptr;
  if (q) g_object_unref(q);
  if (!s && why) *why = "The picture is too large.";
  return s;
}

inline bool isPicture(const string& name) {
  size_t d = name.rfind('.');
  if (d == string::npos) return false;
  string x = lower(name.substr(d + 1));
  for (auto k : {"png", "jpg", "jpeg", "gif", "webp", "avif", "heic", "heif", "svg", "bmp", "ico", "tif", "tiff"}) if (x == k) return true;
  return false;
}

// The desktop reads PNG files, so anything else is kept as one.
inline bool useAsWallpaper(const string& path) {
  cairo_surface_t* s = loadPicture(path, 5120);
  if (!s) return false;
  string dir = home() + "/.local/share/perch";
  for (string p : {home() + "/.local", home() + "/.local/share", dir}) mkdir(p.c_str(), 0755);
  string out = dir + "/wallpaper-" + std::to_string(time(nullptr)) + ".png", old = config::get("wallpaper");
  bool ok = cairo_surface_write_to_png(s, out.c_str()) == CAIRO_STATUS_SUCCESS;
  cairo_surface_destroy(s);
  if (!ok) { remove(out.c_str()); return false; }
  config::set("wallpaper", out);
  if (old.rfind(dir + "/wallpaper-", 0) == 0) remove(old.c_str());
  return true;
}

}  // namespace perch
