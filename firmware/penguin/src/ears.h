// Ears: the I2S microphone, the speech recogniser and everything that listens.
//
// One mic stream feeds two consumers:
//   - ESP-SR (MultiNet), which recognises "Pingu <command>" phrases;
//   - an analysis task running the pingu:: listeners: music and tempo,
//     utterance segmentation, laughter, and taught-word recognition (MFCC+DTW).
// Results come out as Events on a queue the main loop drains. Nothing here
// touches servos or the speaker.
#pragma once
#include <Arduino.h>

enum EventType : uint8_t {
  EV_COMMAND,        // a = intent
  EV_WORD,           // a = taught word index
  EV_LAUGH,
  EV_MUSIC_START,    // f = bpm, a = dance index (DANCE_NAMES)
  EV_MUSIC_STOP,
  EV_TAKE,           // a = takes recorded so far while teaching
  EV_TAUGHT,         // a = new word index, or -1 if the takes did not agree, -2 if full
};

struct Event {
  EventType type;
  int16_t a;
  float f;
};

namespace ears {
bool begin();                         // mic, recogniser, analysis task
bool poll(Event* ev);                 // non-blocking
void mute(bool on);                   // while the penguin itself is talking
void teach_begin();                   // next takes become a new word
void teach_abort();
void forget_words();
int n_words();
float beat_in(float lead_s);          // seconds to the next beat, <0 if none
bool words_dirty();
size_t words_save(uint8_t* out, size_t cap);
bool words_load(const uint8_t* in, size_t len);
}  // namespace ears
