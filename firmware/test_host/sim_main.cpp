// Runs the real firmware main.cpp on a PC, with fake hardware around it.
//
// Not a hardware test: the mic, speech recogniser, speaker and flash are fakes
// (the ears and voice modules are replaced by scripted ones). What it does test
// is the robot's own decision-making, exactly as compiled for the S3: that a
// command gets a response, the reaction window opens after the speech and not
// during it, laughs and pats become rewards, asking twice is penalised, word
// teaching walks through its steps, music starts a dance on the beat, walking
// stops by itself, and what it learned is written to flash.
#include <cstdarg>
#include <map>
#include <string>
#include <vector>
#include "Arduino.h"
#include "ESP32Servo.h"
#include "LittleFS.h"
#include "Wire.h"
#include "esp_heap_caps.h"
#include "ears.h"
#include "voice_out.h"

// ------------------------------------------------------------- fake world
static uint32_t now_ms = 0;
uint32_t millis() { return now_ms; }
void delay(uint32_t ms) { now_ms += ms; }
uint32_t esp_random() { static uint32_t s = 12345; s = s * 1664525u + 1013904223u; return s; }
void* heap_caps_malloc(size_t n, uint32_t) { return malloc(n); }
void* heap_caps_calloc(size_t a, size_t b, uint32_t) { return calloc(a, b); }

static std::string log_;
HardwareSerial Serial;
void HardwareSerial::begin(unsigned long) {}
int HardwareSerial::printf(const char* f, ...) {
  char b[512]; va_list ap; va_start(ap, f); int n = vsnprintf(b, sizeof b, f, ap); va_end(ap);
  log_ += b; return n;
}
size_t HardwareSerial::println(const char* s) { log_ += s; log_ += "\n"; return 0; }
size_t HardwareSerial::print(const char* s) { log_ += s; return 0; }

void Servo::setPeriodHertz(int) {}
int Servo::attach(int, int, int) { return 1; }
void Servo::write(float) {}

// IMU: standing upright (az = 1 g), plus an optional jolt for a pat
static float jolt_g = 0.0f;
static int rd_ = 0;
static int16_t raw_[7];
TwoWire Wire;
bool TwoWire::begin(int, int) { return true; }
void TwoWire::setClock(uint32_t) {}
void TwoWire::beginTransmission(uint8_t) {}
size_t TwoWire::write(uint8_t) { return 1; }
uint8_t TwoWire::endTransmission(bool) { return 0; }
uint8_t TwoWire::requestFrom(int, int, int) {
  raw_[0] = 0; raw_[1] = 0; raw_[2] = (int16_t)(8192 * (1.0f + jolt_g));
  raw_[3] = raw_[4] = raw_[5] = raw_[6] = 0;
  rd_ = 0;
  return 14;
}
int TwoWire::available() { return 14 - rd_; }
int TwoWire::read() { int i = rd_++; int16_t v = raw_[i / 2]; return (i & 1) ? (v & 0xFF) : ((v >> 8) & 0xFF); }

// flash
static std::map<std::string, std::vector<uint8_t>> fs_;
LittleFSFS LittleFS;
static std::string open_path_; static bool open_w_ = false; static size_t pos_ = 0;
bool LittleFSFS::begin(bool) { return true; }
File LittleFSFS::open(const char* p, const char* m) { open_path_ = p; open_w_ = m[0] == 'w'; pos_ = 0; if (open_w_) fs_[p].clear(); File f; return f; }
File::operator bool() const { return open_w_ || fs_.count(open_path_); }
size_t File::read(uint8_t* b, size_t n) { auto& v = fs_[open_path_]; size_t k = std::min(n, v.size() - pos_); memcpy(b, v.data() + pos_, k); pos_ += k; return k; }
size_t File::write(const uint8_t* b, size_t n) { auto& v = fs_[open_path_]; v.insert(v.end(), b, b + n); return n; }
void File::close() {}

// ears: scripted events
static std::vector<Event> pending_;
static float beat_ = -1.0f;
static int teach_begins_ = 0, words_ = 0;
namespace ears {
bool begin() { return true; }
bool poll(Event* e) { if (pending_.empty()) return false; *e = pending_.front(); pending_.erase(pending_.begin()); return true; }
void mute(bool) {}
void teach_begin() { teach_begins_++; }
void teach_abort() {}
void forget_words() { words_ = 0; }
int n_words() { return words_; }
float beat_in(float) { return beat_; }
bool words_dirty() { return false; }
size_t words_save(uint8_t*, size_t) { return 0; }
bool words_load(const uint8_t*, size_t) { return false; }
}  // namespace ears

// voice: each request takes 1.5 s
static uint32_t speak_until = 0;
static std::vector<std::pair<int, int>> said_;
namespace voice {
bool begin() { return true; }
void say(int line, int mood, int) { if (line < 0 && mood < 0) return; said_.push_back({line, mood}); speak_until = std::max(speak_until, now_ms) + 1500; }
void stop() { speak_until = now_ms; }
bool busy() { return now_ms < speak_until; }
float beak() { return 12.0f; }
void set_volume(float) {}
}  // namespace voice

// --------------------------------------------------------------- the test
#define setup firmware_setup
#define loop firmware_loop
#include "../penguin/src/main.cpp"
#undef setup
#undef loop

static int fails = 0;
static void check(const char* name, bool ok, const std::string& detail = "") {
  printf("  %s %s %s\n", ok ? "ok  " : "FAIL", name, detail.c_str());
  if (!ok) fails++;
}
static void run_ms(uint32_t ms) { uint32_t end = now_ms + ms; while (now_ms < end) { now_ms += 10; firmware_loop(); } }
static void hear(EventType t, int a = 0, float f = 0) { pending_.push_back({t, (int16_t)a, f}); }
static bool logged(const char* s) { return log_.find(s) != std::string::npos; }
static std::string take_log() { std::string l = log_; log_.clear(); return l; }

int main() {
  printf("\nfirmware main.cpp with fake hardware\n");
  firmware_setup();
  run_ms(200);
  check("boots and says hello", !said_.empty() && said_[0].first == LINE_BOOT);
  run_ms(2000);
  take_log();

  hear(EV_COMMAND, IN_GREET);
  run_ms(100);
  check("a command gets a response", logged("[heard] greet") && (logged("[move] EM_") || logged("[move] TR_")));
  hear(EV_LAUGH);                                   // laughing while it is still talking
  run_ms(10500);                                    // 1.5 s speech + 8 s window
  check("a laugh during its own speech is not counted", !logged("laugh\n") && logged("[learn] ctx 0") && logged("+0.00"),
        "window opened after speech, scored neutral");
  take_log();

  hear(EV_COMMAND, IN_JOKE);
  run_ms(1700);                                     // speech done, window open
  hear(EV_LAUGH);
  run_ms(9000);
  check("a laugh after the punchline is rewarded +0.8", logged("[learn] ctx 4") && logged("+0.80 laugh"));
  take_log();

  hear(EV_COMMAND, IN_DANCE);
  run_ms(2000);
  hear(EV_COMMAND, IN_DANCE);                       // asked again straight away
  run_ms(100);
  check("asking for the same thing again is marked down", logged("[learn] ctx 3") && logged("-0.60 repeated"));
  run_ms(10000);
  take_log();

  // pat: a jolt while it stands still
  hear(EV_COMMAND, IN_PRAISE);
  run_ms(4000);
  jolt_g = 0.6f; run_ms(20); jolt_g = 0.0f;
  run_ms(1500);
  check("a pat on the head is felt", logged("[event] pat"));
  run_ms(9000);
  check("and rewards the last response", logged("[learn] ctx 11") && logged("pat"));
  take_log();

  // walking stops by itself
  hear(EV_COMMAND, IN_COME_HERE);
  run_ms(100);
  bool walked = logged("[move] GAIT_walk");
  run_ms(7000);
  check("walking stops by itself", walked && logged("[move] stop"));
  run_ms(9000);
  take_log();

  // teaching a word
  size_t s0 = said_.size();
  hear(EV_COMMAND, IN_LEARN_WORD);
  run_ms(500);
  check("teaching waits for its prompt to finish", teach_begins_ == 0);
  run_ms(1500);
  check("then starts recording", teach_begins_ == 1);
  hear(EV_COMMAND, IN_DANCE);                       // the recogniser fires mid-teaching
  hear(EV_TAKE, 1); run_ms(1700); hear(EV_TAKE, 2); run_ms(1700);
  check("commands are ignored while it listens for your word", !logged("[move] DA_"));
  hear(EV_TAKE, 3); hear(EV_TAUGHT, 0); words_ = 1;
  run_ms(2000);
  bool again = false;
  for (size_t i = s0; i < said_.size(); i++) again |= said_[i].first == LINE_TEACH_AGAIN;
  check("it asks for the word again, then confirms", again && said_.back().first == LINE_TEACH_DONE);
  take_log();
  hear(EV_WORD, 0);
  run_ms(100);
  check("a taught word gets a response from the whole repertoire", logged("[heard] taught word 0") && logged("[move]"));
  run_ms(1700);
  hear(EV_LAUGH);
  run_ms(9000);
  char ctx[32]; snprintf(ctx, sizeof ctx, "[learn] ctx %d", N_INTENTS + 1);
  check("and your reaction teaches it what the word means", logged(ctx) && logged("laugh"));
  take_log();

  // music
  hear(EV_MUSIC_START, 2, 118.0f);
  run_ms(1000);
  check("music: it reacts, but does not dance before the beat", logged("[music] 118 bpm") && !logged("[move] DA_") && !logged("TR_headbang"));
  beat_ = 0.01f;
  run_ms(800);
  check("then starts dancing on the beat", logged("[move] DA_") || logged("[move] TR_headbang"));
  beat_ = -1.0f;
  hear(EV_MUSIC_STOP);
  run_ms(100);
  check("and stops when the music does", logged("[music] stopped") && logged("[move] stop"));
  take_log();

  // persistence
  run_ms(61000);
  check("what it learned is written to flash", fs_.count("/learner.bin") && fs_["/learner.bin"].size() > 10,
        std::to_string(fs_["/learner.bin"].size()) + " bytes");

  printf("\n%s (%d failed)\n", fails ? "FAILED" : "all passed", fails);
  return fails ? 1 : 0;
}
