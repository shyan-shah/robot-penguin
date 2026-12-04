#include "dsp.h"

namespace pingu {

void fft(float* re, float* im, int n) {
  for (int i = 1, j = 0; i < n; i++) {            // bit reversal
    int bit = n >> 1;
    for (; j & bit; bit >>= 1) j ^= bit;
    j ^= bit;
    if (i < j) {
      float t = re[i]; re[i] = re[j]; re[j] = t;
      t = im[i]; im[i] = im[j]; im[j] = t;
    }
  }
  for (int len = 2; len <= n; len <<= 1) {
    float ang = -2.0f * PI_F / len;
    float wr = std::cos(ang), wi = std::sin(ang);
    for (int i = 0; i < n; i += len) {
      float cr = 1.0f, ci = 0.0f;
      for (int k = 0; k < len / 2; k++) {
        int a = i + k, b = i + k + len / 2;
        float xr = re[b] * cr - im[b] * ci;
        float xi = re[b] * ci + im[b] * cr;
        re[b] = re[a] - xr; im[b] = im[a] - xi;
        re[a] += xr;        im[a] += xi;
        float t = cr * wr - ci * wi;
        ci = cr * wi + ci * wr;
        cr = t;
      }
    }
  }
}

void magnitude_spectrum(const float* x, int n, float* mag, float* scratch) {
  float* re = scratch;
  float* im = scratch + n;
  for (int i = 0; i < n; i++) {
    // numpy.hanning: symmetric, 0 at both ends
    float w = 0.5f - 0.5f * std::cos(2.0f * PI_F * i / (n - 1));
    re[i] = x[i] * w;
    im[i] = 0.0f;
  }
  fft(re, im, n);
  for (int k = 0; k <= n / 2; k++) mag[k] = std::sqrt(re[k] * re[k] + im[k] * im[k]);
}

}  // namespace pingu
