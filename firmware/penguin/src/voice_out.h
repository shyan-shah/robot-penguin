// The speaker: plays prerecorded lines and generated squawks, and drives the
// beak from the actual sound as it goes out.
#pragma once
#include <Arduino.h>

namespace voice {
bool begin();
// Queue something to say. line: index into the voice bank, or -1.
// mood: squawk mood (pingu::Mood), or -1. Both may be given: squawk first.
void say(int line, int mood, int variant);
void stop();
bool busy();                  // still playing (or about to)
float beak();                 // current beak angle, degrees
void set_volume(float v);     // 0..1
}  // namespace voice
