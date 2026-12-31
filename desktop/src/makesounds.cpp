// Runs at build time: writes the few sounds of the desktop as WAV files into the folder given.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

constexpr double Rate = 48000;
struct Tape {
  std::vector<double> s;
  explicit Tape(double seconds) : s(size_t(seconds * Rate)) {}
  // f(t): from where the sound begins, in seconds
  void add(double at, double length, const std::function<double(double)>& f) {
    for (size_t i = size_t(at * Rate), n = 0; i < s.size() && double(n) < length * Rate; i++, n++) s[i] += f(double(n) / Rate);
  }
  // A struck bar: a tone that dies away, its overtones sooner
  void bell(double at, double hz, double loud, double decay) {
    add(at, decay * 6, [=](double t) {
      double v = 0;
      const double part[][3] = {{1, 1, 1}, {2.0, 0.28, 0.55}, {3.93, 0.16, 0.28}, {6.6, 0.05, 0.14}};
      for (auto& p : part) v += p[1] * std::sin(2 * M_PI * hz * p[0] * t) * std::exp(-t / (decay * p[2]));
      return loud * v * std::min(1.0, t / 0.002);
    });
  }
  // A note of a bird, sliding from one pitch to another
  void chirp(double at, double from, double to, double length, double loud) {
    double phase = 0;
    add(at, length, [=](double t) mutable {
      double u = t / length;
      phase += 2 * M_PI * (from + (to - from) * std::sin(u * M_PI / 2)) / Rate;
      return loud * std::pow(std::sin(M_PI * u), 1.5) * (std::sin(phase) + 0.12 * std::sin(2 * phase));
    });
  }
  void save(const std::string& path, double peak) {
    double top = 1e-9;
    for (double v : s) top = std::max(top, std::abs(v));
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) { perror(path.c_str()); exit(1); }
    uint32_t bytes = uint32_t(s.size() * 2), rate = uint32_t(Rate);
    auto put = [&](uint32_t v, int n) { for (int i = 0; i < n; i++) fputc(int(v >> (8 * i) & 255), f); };
    fputs("RIFF", f); put(36 + bytes, 4); fputs("WAVEfmt ", f); put(16, 4); put(1, 2); put(1, 2); put(rate, 4); put(rate * 2, 4); put(2, 2); put(16, 2); fputs("data", f); put(bytes, 4);
    for (size_t i = 0; i < s.size(); i++) put(uint32_t(int16_t(std::lround(s[i] / top * peak * std::min(1.0, double(s.size() - i) / 400) * 32000))), 2);
    fclose(f);
  }
};

int main(int argc, char** argv) {
  std::string dir = argc > 1 ? std::string(argv[1]) + "/" : "";
  {  // two calls of a pipit, and a soft chord beneath
    Tape t(1.1);
    t.chirp(0, 2350, 3150, 0.075, 0.55); t.chirp(0.105, 2600, 3500, 0.085, 0.55);
    t.bell(0.02, 659.3, 0.50, 0.20); t.bell(0.115, 987.8, 0.55, 0.24);
    t.save(dir + "notify.wav", 0.50);
  }
  {  // two knocks on wood
    Tape t(0.32);
    for (int i = 0; i < 2; i++) for (double hz : {196.0, 311.0, 523.0}) t.add(i * 0.105, 0.2, [=](double x) { return 200 / hz * std::sin(2 * M_PI * hz * (1 + 0.25 * std::exp(-x / 0.012)) * x) * std::exp(-x / 0.026) * std::min(1.0, x / 0.001); });
    t.save(dir + "error.wav", 0.62);
  }
  {  // a small melody; the clock plays it again and again
    Tape t(2.4);
    const double notes[] = {783.99, 987.77, 1174.66, 1567.98};
    for (int r = 0; r < 2; r++) { for (int i = 0; i < 4; i++) t.bell(r * 0.9 + i * 0.15, notes[i], 0.6, 0.26); t.chirp(r * 0.9 + 0.62, 2700, 3600, 0.08, 0.3); }
    t.save(dir + "alarm.wav", 0.80);
  }
  { Tape t(0.08); t.bell(0, 1046.5, 1, 0.016); t.save(dir + "volume.wav", 0.40); }
  {  // the shutter of a camera
    Tape t(0.24);
    unsigned dice = 5;
    auto noise = [dice]() mutable { dice = dice * 1664525 + 1013904223; return double(dice >> 8) / double(1 << 23) - 1; };
    for (double at : {0.0, 0.085}) { double low = 0; t.add(at, 0.09, [=](double x) mutable { low += (noise() - low) * 0.45; return low * std::exp(-x / 0.011) + 0.35 * std::sin(2 * M_PI * 420 * x) * std::exp(-x / 0.008); }); }
    t.save(dir + "camera.wav", 0.38);
  }
}
