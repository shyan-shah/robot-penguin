// What the penguin learns, on the robot, from the people around it.
//
// Two kinds of learning, both reinforced by the same reactions:
//
//  1. How to respond. Every command it knows ("Pingu, dance", "Pingu, good
//     morning") has several ways to answer: different lines, gestures, tricks.
//     Learner is a Thompson-sampling bandit per command: it tries options, and
//     the ones that get a laugh or a pat get chosen more. It never stops trying
//     the others now and then, and old evidence fades, so it keeps up when the
//     household's sense of humour changes.
//
//  2. New words. WordBank lets you teach it a word by saying it three times. It
//     stores the sound (MFCCs) and recognises it again by dynamic time warping.
//     A taught word starts out meaning nothing: the penguin tries something
//     from its whole repertoire, and your reaction teaches it what you meant.
//
// ReactionWindow turns what happens after a response into a reward:
//   laughter +0.8, pat on the head +0.4, carrying on talking +0.3,
//   asking for the same thing again straight away -0.6
//   nothing at all 0 (neutral: silence is usually contentment, not rejection,
//   but it still counts as a try, so the options that do get laughs pull ahead)
// (the same scale as brain/learning.py reaction_score).
#pragma once
#include <cstddef>
#include <cstdint>
#include "dsp.h"

namespace pingu {

// --------------------------------------------------------------- the bandit
class Learner {
 public:
  static constexpr int MAX_CTX = 64;        // commands + taught words
  static constexpr int MAX_OPT = 48;        // options per context
  static constexpr float PRIOR_MEAN = 0.15f; // slightly optimistic: try things
  static constexpr float PRIOR_SD = 0.4f;
  static constexpr float N_CAP = 6.0f;     // evidence cap: the average tracks
                                            // the last ~6 tries, so it can change its mind

  struct Arm { float n, mean, m2; };

  // n_opts[c] options for each of n_ctx contexts.
  void configure(int n_ctx, const uint8_t* n_opts, uint32_t vocab_hash);
  void set_options(int ctx, int n_opt);     // e.g. a newly taught word
  int choose(int ctx, Rng& rng);
  void reward(int ctx, int opt, float r);
  void forget(int ctx);
  const Arm& arm(int ctx, int opt) const { return arms_[ctx][opt]; }
  int n_options(int ctx) const { return n_opt_[ctx]; }
  int best(int ctx) const;                  // highest mean with any evidence, -1 if none

  // Persistence. Returns bytes written / false if the blob is for a different
  // vocabulary (then the learner starts fresh rather than misattributing).
  size_t serialize(uint8_t* out, size_t cap) const;
  bool deserialize(const uint8_t* in, size_t len);
  static constexpr size_t MAX_BYTES = 16 + MAX_CTX * (2 + MAX_OPT * 12);

 private:
  Arm arms_[MAX_CTX][MAX_OPT];
  uint8_t n_opt_[MAX_CTX] = {0};
  int8_t last_[MAX_CTX];
  int n_ctx_ = 0;
  uint32_t vocab_ = 0;
};

// ------------------------------------------------------ reaction window
struct Reward {
  bool valid = false;
  int ctx = -1, opt = -1;
  float amount = 0.0f;
  bool laughter = false, touched = false, kept_talking = false, repeated = false;
};

float reaction_score(bool laughter, bool touched, bool kept_talking, bool repeated);

class ReactionWindow {
 public:
  static constexpr float WINDOW_S = 8.0f, KEEP_TALKING_S = 6.0f, REPEAT_S = 10.0f;
  // Call when a response has finished playing.
  void open(int ctx, int opt, float now);
  void laughter() { if (open_) laughter_ = true; }
  void touched() { if (open_) touched_ = true; }
  // A new command arrived: scores the open window (with kept-talking or
  // repeated) and returns it. Call before choosing the response to `ctx`.
  Reward next(int ctx, float now);
  Reward tick(float now);                   // expires the window
  bool is_open() const { return open_; }

 private:
  Reward close_(float now, int next_ctx);
  bool open_ = false, laughter_ = false, touched_ = false;
  int ctx_ = -1, opt_ = -1;
  float t_ = 0.0f;
};

// ----------------------------------------------------------- word learning
class Mfcc {
 public:
  static constexpr int N_MEL = 26, N_CEP = 13;
  Mfcc();
  // Features for one utterance: one row of N_CEP per hop. Returns rows written.
  // CMN is applied (each coefficient minus its mean over the utterance).
  int compute(const float* x, int n_samples, float* out, int max_rows);

 private:
  float fb_lo_[N_MEL], fb_c_[N_MEL], fb_hi_[N_MEL];   // triangle edges, bins
  float dct_[N_CEP][N_MEL];
};

class WordBank {
 public:
  static constexpr int MAX_WORDS = 16, PER_WORD = 3, MAX_FRAMES = 110;  // 1.76 s
  static constexpr float SCALE = 8.0f;     // int8 = round(value * SCALE)
  // A take is compared with each word's two closest templates, relative to how
  // much that word's own three takes differed from each other: a word you say
  // the same way every time gets a tight threshold, a sloppy one a looser one.
  // Swept in test_host/learn_main.cpp on synthetic words: ~81% of taught words
  // recognised, <2% heard as the wrong word, ~6% of untaught words accepted.
  static constexpr float ACCEPT = 1.05f;   // score / own spread, to accept
  static constexpr float MARGIN = 0.88f;   // best / second-best word, to accept
  static constexpr float MIN_SPREAD = 0.6f;
  static constexpr float TAKES_DISAGREE = 2.6f;  // takes further apart = not one word

  struct Template { uint8_t n; int8_t f[MAX_FRAMES][Mfcc::N_CEP]; };
  struct Word { uint8_t n_tpl; float spread; Template tpl[PER_WORD]; };

  int n_words() const { return n_; }
  // Teaching: begin(), add() three takes, then commit() returns the new word
  // index (or -1 if the takes did not agree with each other).
  void begin();
  int add(const float* feats, int rows);    // takes so far
  int commit();
  void abort() { teaching_ = false; }
  bool teaching() const { return teaching_; }
  // Recognition: index of the word, or -1. `cost` gets the best distance.
  int match(const float* feats, int rows, float* cost = nullptr) const;
  void forget_all() { n_ = 0; }

  size_t serialize(uint8_t* out, size_t cap) const;
  bool deserialize(const uint8_t* in, size_t len);
  static constexpr size_t MAX_BYTES = 8 + MAX_WORDS * sizeof(Word);

  static float dtw(const Template& a, const Template& b);
  static float score(const Template& q, const Word& w);

 private:
  static void quantise(const float* feats, int rows, Template& t);
  Word words_[MAX_WORDS];
  Word pending_;
  int n_ = 0;
  bool teaching_ = false;
};

}  // namespace pingu
