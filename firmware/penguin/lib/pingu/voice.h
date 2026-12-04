// The penguin's voice, generated on the robot.
//
//  - Lines: short sentences synthesised once at build time (tools/build_voice.py,
//    Piper TTS) and stored in flash as 4-bit IMA ADPCM, 8 KB per second of
//    speech. AdpcmDecoder streams them out.
//  - Squawks: penguin calls made up on the spot by Squawker, so the robot is
//    never limited to recordings: every call is a little different, and each
//    mood has its own shape (a rising chirp for happy, a slow fall for sad...).
#pragma once
#include <cstdint>
#include "dsp.h"

namespace pingu {

class AdpcmDecoder {
 public:
  void reset(int16_t predictor = 0, int index = 0) { pred_ = predictor; index_ = index; }
  // Decode `n_bytes` of nibbles (low nibble first) into 2 * n_bytes samples.
  void decode(const uint8_t* in, int n_bytes, int16_t* out);
  // Encoder, used by the host tests; tools/build_voice.py has the same in Python.
  void encode(const int16_t* in, int n_samples, uint8_t* out);

 private:
  int step_nibble_(uint8_t nib);
  int32_t pred_ = 0;
  int index_ = 0;
};

enum class Mood : uint8_t {
  Happy, Excited, Curious, Confused, Sad, Sleepy, Scared, Angry, Proud, Giggle, Greet, COUNT
};

class Squawker {
 public:
  // Begin a call. `variant` picks one of a few shapes for the mood so the
  // learner can find out which one this household likes.
  void start(Mood mood, int variant, Rng& rng);
  // Render up to n samples; returns how many were written (0 = finished).
  int render(int16_t* out, int n);
  bool active() const { return syl_ < n_syl_; }
  static constexpr int VARIANTS = 3;

 private:
  struct Syl { float f0, f1, dur, gap, amp, rasp; };
  Syl syl_list_[12];
  int n_syl_ = 0, syl_ = 0;
  int pos_ = 0;               // sample within syllable (+gap)
  float phase_ = 0.0f, rasp_phase_ = 0.0f;
  float r1_[2] = {0, 0}, r2_[2] = {0, 0};   // formant resonator state
};

}  // namespace pingu
