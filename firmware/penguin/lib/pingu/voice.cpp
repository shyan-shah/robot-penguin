#include "voice.h"
#include <algorithm>
#include <cmath>

namespace pingu {

// ===================================================================== ADPCM
static const int16_t STEP[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60,
    66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371,
    408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878,
    2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845,
    8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086,
    29794, 32767};
static const int8_t INDEX_ADJ[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};

int AdpcmDecoder::step_nibble_(uint8_t nib) {
  int step = STEP[index_];
  int diff = step >> 3;
  if (nib & 4) diff += step;
  if (nib & 2) diff += step >> 1;
  if (nib & 1) diff += step >> 2;
  pred_ += (nib & 8) ? -diff : diff;
  pred_ = std::max<int32_t>(-32768, std::min<int32_t>(32767, pred_));
  index_ = std::max(0, std::min(88, index_ + INDEX_ADJ[nib & 15]));
  return pred_;
}

void AdpcmDecoder::decode(const uint8_t* in, int n_bytes, int16_t* out) {
  for (int i = 0; i < n_bytes; i++) {
    out[2 * i] = (int16_t)step_nibble_(in[i] & 15);
    out[2 * i + 1] = (int16_t)step_nibble_(in[i] >> 4);
  }
}

void AdpcmDecoder::encode(const int16_t* in, int n, uint8_t* out) {
  for (int i = 0; i < n; i++) {
    int step = STEP[index_];
    int diff = in[i] - pred_;
    uint8_t nib = 0;
    if (diff < 0) { nib = 8; diff = -diff; }
    if (diff >= step) { nib |= 4; diff -= step; }
    if (diff >= step >> 1) { nib |= 2; diff -= step >> 1; }
    if (diff >= step >> 2) { nib |= 1; }
    step_nibble_(nib);                       // keep the encoder in step with a decoder
    if (i & 1) out[i >> 1] |= (uint8_t)(nib << 4);
    else out[i >> 1] = nib;
  }
}

// =================================================================== Squawks
// A penguin call is a voiced syllable with a pitch glide, nasal and a bit rough.
// Built as a pulse-rich source (sum of harmonics with a falling tilt) through
// two resonators, with a slow "rasp" amplitude wobble. Cheap enough to run per
// sample on the S3 while the servos are moving.
namespace {
struct Shape { float f0a, f0b, f1a, f1b; float dur, gap; int n; float rasp; };
// [mood][variant]: start pitch range, end pitch range, syllable length, gap,
// count, roughness. Ranges are randomised inside, so no two calls are equal.
const Shape SHAPES[(int)Mood::COUNT][Squawker::VARIANTS] = {
  /*Happy*/   {{500,700, 800,1100, .14f,.06f,3,.15f}, {600,800, 700,900, .10f,.05f,4,.1f}, {450,550, 900,1200, .22f,.10f,2,.2f}},
  /*Excited*/ {{700,900, 1100,1400, .08f,.03f,6,.1f}, {800,1000, 900,1300,.07f,.03f,7,.05f}, {600,800, 1200,1500,.10f,.04f,5,.15f}},
  /*Curious*/ {{400,500, 700,900, .18f,.10f,2,.1f}, {450,550, 800,1000,.25f,.0f,1,.1f}, {380,480, 600,800, .12f,.08f,3,.15f}},
  /*Confused*/{{500,600, 380,450, .16f,.08f,2,.25f}, {420,520, 650,750,.14f,.12f,3,.2f}, {550,650, 420,480,.30f,.0f,1,.3f}},
  /*Sad*/     {{420,500, 260,320, .35f,.15f,2,.2f}, {380,440, 240,280,.50f,.0f,1,.25f}, {400,460, 300,340,.25f,.20f,3,.15f}},
  /*Sleepy*/  {{320,380, 200,240, .55f,.0f,1,.35f}, {300,350, 220,260,.40f,.30f,2,.3f}, {350,400, 180,220,.70f,.0f,1,.4f}},
  /*Scared*/  {{900,1100, 1300,1600,.06f,.02f,5,.05f}, {1000,1200, 700,800,.12f,.04f,3,.1f}, {800,950, 1400,1700,.05f,.02f,8,.05f}},
  /*Angry*/   {{260,320, 220,260, .18f,.06f,3,.6f}, {300,360, 250,300,.12f,.05f,4,.7f}, {240,280, 200,240,.28f,.08f,2,.65f}},
  /*Proud*/   {{350,420, 500,600, .20f,.08f,2,.2f}, {380,450, 600,700,.30f,.10f,2,.15f}, {330,380, 450,520,.40f,.0f,1,.25f}},
  /*Giggle*/  {{650,750, 600,700, .06f,.06f,7,.1f}, {700,800, 650,750,.05f,.07f,8,.15f}, {600,700, 550,650,.07f,.05f,6,.1f}},
  /*Greet*/   {{450,550, 750,900, .12f,.05f,2,.15f}, {500,600, 900,1050,.15f,.08f,3,.1f}, {420,500, 800,950,.18f,.06f,2,.2f}},
};
float rnd(Rng& r, float a, float b) { return a + (b - a) * r.uniform(); }
}  // namespace

void Squawker::start(Mood mood, int variant, Rng& rng) {
  const Shape& s = SHAPES[(int)mood][((variant % VARIANTS) + VARIANTS) % VARIANTS];
  n_syl_ = std::min(12, s.n);
  for (int i = 0; i < n_syl_; i++) {
    Syl& y = syl_list_[i];
    y.f0 = rnd(rng, s.f0a, s.f0b);
    y.f1 = rnd(rng, s.f1a, s.f1b);
    y.dur = s.dur * rnd(rng, 0.85f, 1.15f);
    y.gap = s.gap * rnd(rng, 0.8f, 1.2f);
    y.amp = rnd(rng, 0.75f, 1.0f) * (1.0f - 0.04f * i);
    y.rasp = s.rasp;
  }
  syl_ = pos_ = 0;
  phase_ = rasp_phase_ = 0.0f;
  r1_[0] = r1_[1] = r2_[0] = r2_[1] = 0.0f;
}

int Squawker::render(int16_t* out, int n) {
  int w = 0;
  while (w < n && syl_ < n_syl_) {
    const Syl& y = syl_list_[syl_];
    const int voiced = (int)(y.dur * FS), total = voiced + (int)(y.gap * FS);
    if (pos_ >= total) { syl_++; pos_ = 0; continue; }
    float v = 0.0f;
    if (pos_ < voiced) {
      float u = (float)pos_ / voiced;
      float f0 = y.f0 + (y.f1 - y.f0) * u;
      phase_ += f0 / FS;
      if (phase_ >= 1.0f) phase_ -= 1.0f;
      // harmonic source with a -6 dB/octave tilt, band limited below 7 kHz
      float src = 0.0f;
      for (int h = 1; h <= 10 && h * f0 < 7000.0f; h++) src += std::sin(2 * PI_F * h * phase_) / h;
      // two fixed "beak" resonances, ~1.1 kHz and ~2.6 kHz
      auto reson = [](float x, float* st, float fc, float bw) {
        float r = std::exp(-PI_F * bw / FS);
        float c = 2 * r * std::cos(2 * PI_F * fc / FS);
        float yv = (1 - r) * x + c * st[0] - r * r * st[1];
        st[1] = st[0]; st[0] = yv;
        return yv;
      };
      float shaped = 0.6f * src + 2.2f * reson(src, r1_, 1100.0f, 300.0f) + 1.4f * reson(src, r2_, 2600.0f, 500.0f);
      rasp_phase_ += 38.0f / FS;
      float rasp = 1.0f - y.rasp * 0.5f * (1.0f + std::sin(2 * PI_F * rasp_phase_));
      float env = std::sin(PI_F * u);
      env = std::sqrt(env);                   // quick attack, rounded end
      v = 0.22f * y.amp * env * rasp * shaped;
    }
    v = std::max(-1.0f, std::min(1.0f, v));
    out[w++] = (int16_t)(v * 32767.0f);
    pos_++;
  }
  return w;
}

}  // namespace pingu
