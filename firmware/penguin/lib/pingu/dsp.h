// Small DSP helpers shared by everything that listens.
//
// Plain C++17, no Arduino, no ESP-IDF: this whole library compiles on a PC so it
// can be tested against the Python reference (firmware/test_host/). Keep it
// that way - anything that touches hardware lives in src/.
#pragma once
#include <cmath>
#include <cstdint>
#include <cstddef>

namespace pingu {

constexpr int FS = 16000;        // the mic and ESP-SR both run at 16 kHz
constexpr int HOP = 256;         // 16 ms; every analyser steps at this rate
constexpr int FRAME = 512;       // FFT window for onsets and MFCCs
constexpr float PI_F = 3.14159265358979f;

inline float hop_db(const float* x, int n) {
  double acc = 0.0;
  for (int i = 0; i < n; i++) acc += (double)x[i] * x[i];
  return 20.0f * std::log10(std::sqrt((float)(acc / (n > 0 ? n : 1))) + 1e-7f);
}

// In-place radix-2 complex FFT, n a power of two. Fast enough on an S3 for one
// 512-point transform per 16 ms hop with plenty of headroom.
void fft(float* re, float* im, int n);

// |rfft(x * hann)|, n/2+1 bins. `x` has `n` samples; scratch is 2n floats.
void magnitude_spectrum(const float* x, int n, float* mag_out, float* scratch);

// Small deterministic RNG for the learner: the robot has to behave the same way
// in the host tests as it does on the desk.
struct Rng {
  uint32_t s;
  explicit Rng(uint32_t seed = 0x9E3779B9u) : s(seed ? seed : 1u) {}
  uint32_t next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
  float uniform() { return (next() >> 8) * (1.0f / 16777216.0f); }
  float normal() {                 // Box-Muller
    float u1 = uniform() + 1e-7f, u2 = uniform();
    return std::sqrt(-2.0f * std::log(u1)) * std::cos(2.0f * PI_F * u2);
  }
};

}  // namespace pingu
