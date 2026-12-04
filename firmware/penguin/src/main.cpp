// Robot penguin - ESP32-S3 firmware. Everything runs here: no PC, no Wi-Fi.
//
//   core 1, this file   100 Hz servo loop, balance, falls, touch, and the brain
//                       that picks what to do and learns from the reaction
//   core 0, ears.cpp    mic -> speech recognition ("Pingu <command>"), music and
//                       tempo, laughter, taught words
//   core 0, voice_out   speaker: prerecorded lines and generated squawks, with
//                       the beak following the sound
//
// The robot never waits on audio or learning to stay upright: those run on the
// other core and talk to this loop through queues.
//
// Generated tables, do not hand-edit:
//   motions.h  from the simulation (firmware/export_motions.py)
//   intents.h  commands, responses and lines (firmware/intents.py)

#include <Arduino.h>
#include <ESP32Servo.h>
#include <LittleFS.h>
#include <esp_heap_caps.h>
#include <Wire.h>

#include "motions.h"
#include "intents.h"
#include "pins.h"
#include "ears.h"
#include "voice_out.h"
#include "learn.h"
#include "voice.h"

// ----------------------------------------------------------------- hardware
// Pins are in pins.h. This build needs an ESP32-S3 (speech recognition does
// not run on a classic ESP32) with PSRAM: N8R8 works, N16R8 leaves more room
// for the voice bank.

// Joint limits. Hips/ankles/beak come from the CAD; the FLIPPER range is set by
// the servo, not the mechanism - the linkage allows 280 deg but an MG90S only
// turns 180. -45..135 is the window that keeps rest (90), wave (-45) and the
// bow (135). The firmware never commands outside these, whatever the host asks.
static const int16_t LIM_LO[N_JOINTS] = {-35, -35, -30, -30, -45, -45, 0};
static const int16_t LIM_HI[N_JOINTS] = {35, 35, 30, 30, 135, 135, 30};

// Per-joint trim (deg) - set these once on the bench so 0 is really 0.
static int16_t TRIM[N_JOINTS] = {0, 0, 0, 0, 0, 0, 0};
// Some horns end up mirrored; flip here rather than re-cutting the motion tables.
static const int8_t DIR[N_JOINTS] = {1, 1, 1, 1, 1, 1, 1};

static const int16_t REST[N_JOINTS] = {0, 0, 0, 0, 90, 90, 0};

Servo servo[N_JOINTS];
static float cmd[N_JOINTS];      // what we are driving, deg
static float goal[N_JOINTS];     // where the player wants us, deg

// MPU6050
static const uint8_t MPU = 0x68;
static float lean = 0.0f, leanRate = 0.0f;   // side-to-side, deg and deg/s
static float pitchFwd = 0.0f;                // fore-aft, deg (no actuator for it)
static float upAxis = 1.0f;                  // 1 = upright, 0 = on its side
static float accMag = 1.0f;                  // |a| in g, for the pat detector

static void onRobotEvent(const char* ev);       // the brain's reaction, below

// ------------------------------------------------------------- motion player
struct Player {
  int idx = -1;         // index into MOTIONS, -1 = idle
  uint32_t t0 = 0;
  bool loop = false;
  int queued = -1;
} player;

static int findMotion(const char* name) {
  for (uint8_t i = 0; i < N_MOTIONS; i++)
    if (!strcmp(MOTIONS[i].name, name)) return i;
  return -1;
}

static void play(const char* name, bool loop = false) {
  int i = findMotion(name);
  if (i < 0) { Serial.printf("[move] no motion %s\n", name); return; }
  Serial.printf("[move] %s\n", name);
  player.idx = i;
  player.t0 = millis();
  player.loop = loop || MOTIONS[i].loop;
}

static void stopMotion() { if (player.idx >= 0) Serial.println("[move] stop"); player.idx = -1; }

// Sample the active motion into goal[]. Linear between frames - the tables are
// already at 50 Hz, so there is nothing to be gained from anything fancier.
static void sampleMotion() {
  for (int j = 0; j < N_JOINTS; j++) goal[j] = REST[j];
  if (player.idx < 0) return;
  const MotionDef& m = MOTIONS[player.idx];
  float t = (millis() - player.t0) / 1000.0f;
  float fpos = t * MOTION_HZ;
  if (fpos >= m.n - 1) {
    if (player.loop) { fpos = fmodf(fpos, (float)(m.n - 1)); }
    else {
      for (int j = 0; j < N_JOINTS; j++) goal[j] = m.frames[m.n - 1][j];
      stopMotion();
      if (player.queued >= 0) { player.idx = player.queued; player.queued = -1; player.t0 = millis(); }
      return;
    }
  }
  int i0 = (int)fpos, i1 = i0 + 1;
  float u = fpos - i0;
  if (i1 > m.n - 1) i1 = m.n - 1;
  for (int j = 0; j < N_JOINTS; j++)
    goal[j] = m.frames[i0][j] + (m.frames[i1][j] - m.frames[i0][j]) * u;
}

// -------------------------------------------------------------------- IMU
static void imuInit() {
  Wire.begin(I2C_SDA, I2C_SCL);                   // see the board note at the top
  Wire.setClock(400000);
  Wire.beginTransmission(MPU); Wire.write(0x6B); Wire.write(0x00); Wire.endTransmission();
  Wire.beginTransmission(MPU); Wire.write(0x1C); Wire.write(0x08); Wire.endTransmission(); // +-4g
  Wire.beginTransmission(MPU); Wire.write(0x1B); Wire.write(0x08); Wire.endTransmission(); // +-500 dps
}

static void imuRead(float dt) {
  Wire.beginTransmission(MPU); Wire.write(0x3B); Wire.endTransmission(false);
  Wire.requestFrom((int)MPU, 14, 1);
  if (Wire.available() < 14) return;
  int16_t raw[7];
  for (int i = 0; i < 7; i++) raw[i] = (Wire.read() << 8) | Wire.read();
  float ax = raw[0] / 8192.0f, ay = raw[1] / 8192.0f, az = raw[2] / 8192.0f;
  float gy = raw[5] / 65.5f;                       // about the robot's Y axis
  // Accelerometer gives the absolute angle; the gyro gives the fast part.
  float accLean = atan2f(ax, az) * 57.2958f;
  leanRate = gy;
  lean = 0.96f * (lean + gy * dt) + 0.04f * accLean;   // complementary filter
  pitchFwd = atan2f(ay, az) * 57.2958f;
  accMag = sqrtf(ax * ax + ay * ay + az * az);
  upAxis = az / (accMag + 1e-6f);
}

// ---------------------------------------------------------------- balance
// PD on side-to-side lean, added to both ankles. Gains came out of the
// simulation sweep (sim/tuned/gait.json) - see BAL_KP / BAL_KD in motions.h.
static float balance(float targetLean) {
  float e = lean - targetLean;
  float c = BAL_KP * e + BAL_KD * leanRate;
  if (c > BAL_CLIP_DEG) c = BAL_CLIP_DEG;
  if (c < -BAL_CLIP_DEG) c = -BAL_CLIP_DEG;
  return c;
}

// ---------------------------------------------------------------- reflexes
enum State { ST_IDLE, ST_BUSY, ST_FALLING, ST_DOWN, ST_RECOVER };
static State state = ST_IDLE;
static uint32_t stateAt = 0;
static uint32_t recoverStart = 0;
static const char* downKind = "back";
static uint8_t recoverTries = 0;
static const uint8_t MAX_RECOVER_TRIES = 1;   // see docs/SELF_RIGHTING.md

static void sendEvent(const char* ev) {
  Serial.printf("[event] %s\n", ev);
  onRobotEvent(ev);
}

// Which way is it lying? Decided from gravity once it has settled.
static const char* fallKind() {
  if (fabsf(pitchFwd) > 55.0f) return pitchFwd > 0 ? "front" : "back";
  return "side";
}

// The learned recovery is an oscillation, not a keyframe sequence, so it is
// generated here rather than looked up. Constants from getup_search.py.
static void driveRecovery(float t) {
  float freq = GETUP_BACK_FREQ, ampR = GETUP_BACK_AMPR, ampL = GETUP_BACK_AMPL;
  float centre = GETUP_BACK_CENTRE, phase = GETUP_BACK_PHASE;
  float hip = GETUP_BACK_HIP, ank = GETUP_BACK_ANK, ankph = GETUP_BACK_ANKPH;
  float ramp = GETUP_BACK_RAMP;
  if (!strcmp(downKind, "front")) {
    freq = GETUP_FRONT_FREQ; ampR = GETUP_FRONT_AMPR; ampL = GETUP_FRONT_AMPL;
    centre = GETUP_FRONT_CENTRE; phase = GETUP_FRONT_PHASE; hip = GETUP_FRONT_HIP;
    ank = GETUP_FRONT_ANK; ankph = GETUP_FRONT_ANKPH; ramp = GETUP_FRONT_RAMP;
  } else if (!strcmp(downKind, "side")) {
    freq = GETUP_SIDE_FREQ; ampR = GETUP_SIDE_AMPR; ampL = GETUP_SIDE_AMPL;
    centre = GETUP_SIDE_CENTRE; phase = GETUP_SIDE_PHASE; hip = GETUP_SIDE_HIP;
    ank = GETUP_SIDE_ANK; ankph = GETUP_SIDE_ANKPH; ramp = GETUP_SIDE_RAMP;
  }
  float w = 2.0f * PI * freq * t;
  float env = t / ramp; if (env > 1.0f) env = 1.0f;
  goal[0] = env * hip * sinf(w);            // hip_R
  goal[1] = -env * hip * sinf(w);           // hip_L
  goal[2] = env * ank * sinf(w + ankph);    // ankle_R
  goal[3] = goal[2];                        // ankle_L
  goal[4] = centre + env * ampR * sinf(w);          // flipper_R
  goal[5] = centre + env * ampL * sinf(w + phase);  // flipper_L
  goal[6] = 0;
}

// ------------------------------------------------------------ touch sensing
// A pat on the head is a short jolt in |a| while the robot is standing still.
// One to three taps inside TAP_WINDOW_MS is a pat; four or more is a tickle.
// A pat is one of the signals the learner trusts most, so it is only detected
// while nothing is playing: the servos make their own jolts.
//
// Thresholds are first guesses from the MPU6050's noise floor (about 0.02 g at
// +-4 g) and need a few minutes on the bench: tap the head, watch the serial
// log, and move PAT_G until a pat fires and a footstep on the desk does not.
static const float PAT_G = 0.35f;              // high-passed |a| step, g
static const uint32_t TAP_GAP_MS = 120;        // one tap, not its ringing
static const uint32_t TAP_WINDOW_MS = 1500;
static const uint32_t PAT_SETTLE_MS = 600;     // quiet after the last tap

static void senseTouch(uint32_t now) {
  static float aLP = 1.0f;
  static uint32_t firstTap = 0, lastTap = 0, lastEvent = 0;
  static uint8_t taps = 0;
  float hp = accMag - aLP;
  aLP += 0.05f * (accMag - aLP);

  bool still = (state == ST_IDLE && player.idx < 0 && upAxis > 0.9f);
  if (!still) { taps = 0; return; }
  if (now - lastEvent < 1000) return;          // let the reaction play

  if (fabsf(hp) > PAT_G && now - lastTap > TAP_GAP_MS) {
    if (taps == 0) firstTap = now;
    taps++;
    lastTap = now;
    Serial.printf("[touch] tap %u (%.2f g)\n", taps, hp);
  }
  if (taps >= 4 && now - firstTap < TAP_WINDOW_MS) {
    sendEvent("tickled"); play("EM_giggle");
    taps = 0; lastEvent = now;
  } else if (taps > 0 && now - lastTap > PAT_SETTLE_MS) {
    sendEvent("pat"); play("EM_happy");
    taps = 0; lastEvent = now;
  }
}

// ------------------------------------------------------------------ actions
static uint32_t moveUntil = 0;                 // walking stops by itself
static const uint32_t WALK_MS = 6000;

static void perform(const Opt& o) {
  char key[24];
  if (o.dance && o.dance < 4)  { snprintf(key, sizeof key, "DA_%s", DANCE_NAMES[o.dance]); play(key, true); }
  else if (o.emote < N_EMOTES) { snprintf(key, sizeof key, "EM_%s", EMOTE_NAMES[o.emote]); play(key); }
  if (o.trick < N_TRICKS) {
    snprintf(key, sizeof key, "TR_%s", TRICK_NAMES[o.trick]);
    int i = findMotion(key);
    if (i >= 0) { if (player.idx < 0) play(key); else player.queued = i; }
  }
  const char* mv = o.move < 6 ? MOVE_NAMES[o.move] : "";
  if (!strcmp(mv, "walk"))       { play("GAIT_walk", true);   moveUntil = millis() + WALK_MS; }
  else if (!strcmp(mv, "turn_left"))  { play("GAIT_turn_L", true); moveUntil = millis() + 2500; }
  else if (!strcmp(mv, "turn_right")) { play("GAIT_turn_R", true); moveUntil = millis() + 2500; }
  else if (!strcmp(mv, "stop"))  { stopMotion(); moveUntil = 0; }
  voice::say(o.line == 0xFFFF ? -1 : o.line, o.squawk == 255 ? -1 : o.squawk, o.variant);
  state = ST_BUSY; stateAt = millis();
}

static void sayLine(int line, int mood = -1) { voice::say(line, mood, 0); }

// -------------------------------------------------------------------- brain
// Contexts the learner keeps separate statistics for:
//   0 .. N_INTENTS-1          each command
//   CTX_MUSIC                 which dance to do when music starts
//   CTX_WORD0 + w             each taught word (options: the whole repertoire)
static const int CTX_MUSIC = N_INTENTS;
static const int CTX_WORD0 = N_INTENTS + 1;
static const uint8_t MUSIC_OPTS = 4;           // bob, flap, sway, headbang

static pingu::Learner learner;
static pingu::ReactionWindow window_;
static pingu::Rng rng(0xC0FFEEu);
static bool learnerDirty = false;
static int pendingCtx = -1, pendingOpt = -1;   // opens its window when speech ends
static bool teaching = false, teachArm = false;
static uint32_t quietUntil = 0, lastHeard = 0, nextIdleAt = 240000;
static int danceBeatWait = -1;                 // music: dance to start on the next beat
static uint32_t danceAt = 0;

static float nowS() { return millis() / 1000.0f; }

static void applyReward(const pingu::Reward& r) {
  if (!r.valid) return;
  learner.reward(r.ctx, r.opt, r.amount);
  learnerDirty = true;
  Serial.printf("[learn] ctx %d opt %d %+.2f%s%s%s%s\n", r.ctx, r.opt, r.amount,
                r.laughter ? " laugh" : "", r.touched ? " pat" : "",
                r.kept_talking ? " kept-talking" : "", r.repeated ? " repeated" : "");
}

static void respond(int ctx, const Opt* opts) {
  applyReward(window_.next(ctx, nowS()));
  int o = learner.choose(ctx, rng);
  perform(opts[o]);
  pendingCtx = ctx;
  pendingOpt = o;
  lastHeard = millis();
}

static void onCommand(int intent) {
  if (intent < 0 || intent >= N_INTENTS) return;
  Serial.printf("[heard] %s\n", INTENT_NAMES[intent]);
  lastHeard = millis();
  if (teaching && intent != IN_STOP) return;    // it is listening for your word
  if (state == ST_DOWN || state == ST_RECOVER || state == ST_FALLING) {
    sayLine(LINE_HELP_ME, (int)pingu::Mood::Sad);   // busy lying on the floor
    return;
  }
  if (intent == IN_STOP) {
    stopMotion(); moveUntil = 0; voice::stop(); danceBeatWait = -1;
    if (teaching || teachArm) { ears::teach_abort(); teaching = teachArm = false; }
  }
  if (intent == IN_QUIET) {
    quietUntil = millis() + 10 * 60 * 1000UL;    // ten minutes of gestures only
    voice::set_volume(0.0f);
    play("EM_sad");
    return;
  }
  if (quietUntil && intent != IN_QUIET) { quietUntil = 0; voice::set_volume(1.0f); }
  if (intent == IN_LEARN_WORD) {
    if (ears::n_words() >= pingu::WordBank::MAX_WORDS) { sayLine(LINE_TEACH_FULL, (int)pingu::Mood::Confused); return; }
    perform(OPTS[OPT_START[IN_LEARN_WORD]]);
    teachArm = true;                            // ears start recording when the line ends
    return;
  }
  if (intent == IN_FORGET_WORDS) {
    ears::forget_words();
    for (int w = 0; w < pingu::WordBank::MAX_WORDS; w++) learner.forget(CTX_WORD0 + w);
    learnerDirty = true;
    perform(OPTS[OPT_START[IN_FORGET_WORDS]]);
    return;
  }
  respond(intent, &OPTS[OPT_START[intent]]);
}

static void onEvent(const Event& e) {
  switch (e.type) {
    case EV_COMMAND: onCommand(e.a); break;
    case EV_WORD:
      Serial.printf("[heard] taught word %d\n", e.a);
      respond(CTX_WORD0 + e.a, REPERTOIRE);
      break;
    case EV_LAUGH:
      Serial.println("[heard] laughter");
      window_.laughter();
      lastHeard = millis();
      break;
    case EV_MUSIC_START: {
      Serial.printf("[music] %.0f bpm\n", e.f);
      applyReward(window_.next(CTX_MUSIC, nowS()));
      int o = learner.choose(CTX_MUSIC, rng);   // which dance this household likes
      sayLine(-1, (int)pingu::Mood::Excited);
      danceBeatWait = o;
      danceAt = millis() + 600;                 // after the squawk, on a beat
      break;
    }
    case EV_MUSIC_STOP:
      Serial.println("[music] stopped");
      stopMotion();
      danceBeatWait = -1;
      break;
    case EV_TAKE:
      Serial.printf("[teach] take %d\n", e.a);
      if (e.a < pingu::WordBank::PER_WORD) sayLine(LINE_TEACH_AGAIN, (int)pingu::Mood::Curious);
      break;
    case EV_TAUGHT:
      teaching = false;
      if (e.a >= 0) {
        learner.set_options(CTX_WORD0 + e.a, N_REPERTOIRE);
        learnerDirty = true;
        play("EM_proud");
        sayLine(LINE_TEACH_DONE, (int)pingu::Mood::Proud);
      } else {
        play("EM_confused");
        sayLine(e.a == -2 ? LINE_TEACH_FULL : LINE_TEACH_FAIL, (int)pingu::Mood::Confused);
      }
      break;
  }
}

// Robot events from the reflex layer: falls, pats, being picked up.
static void onRobotEvent(const char* ev) {
  if (!strcmp(ev, "pat"))       { window_.touched(); return; }
  if (!strcmp(ev, "tickled"))   { window_.touched(); sayLine(-1, (int)pingu::Mood::Giggle); return; }
  if (!strcmp(ev, "falling"))   { voice::stop(); sayLine(-1, (int)pingu::Mood::Scared); return; }
  if (!strcmp(ev, "stuck"))     { sayLine(LINE_HELP_ME, (int)pingu::Mood::Sad); return; }
  if (!strcmp(ev, "righted"))   { sayLine(LINE_PICKED_UP, (int)pingu::Mood::Happy); return; }
  if (!strcmp(ev, "recovered")) { sayLine(-1, (int)pingu::Mood::Proud); return; }
}

// ----------------------------------------------------------------- storage
static void saveAll() {
  static uint8_t* buf = nullptr;
  const size_t cap = pingu::WordBank::MAX_BYTES > pingu::Learner::MAX_BYTES
                         ? pingu::WordBank::MAX_BYTES : pingu::Learner::MAX_BYTES;
  if (!buf) buf = (uint8_t*)heap_caps_malloc(cap, MALLOC_CAP_SPIRAM);
  if (!buf) return;
  if (learnerDirty) {
    size_t n = learner.serialize(buf, cap);
    File f = LittleFS.open("/learner.bin", "w");
    if (f && n) { f.write(buf, n); learnerDirty = false; }
    f.close();
  }
  if (ears::words_dirty()) {
    size_t n = ears::words_save(buf, cap);
    File f = LittleFS.open("/words.bin", "w");
    if (f && n) f.write(buf, n);
    f.close();
  }
}

static void loadAll() {
  uint8_t opts[pingu::Learner::MAX_CTX];
  for (int i = 0; i < N_INTENTS; i++) opts[i] = OPT_COUNT[i];
  opts[CTX_MUSIC] = MUSIC_OPTS;
  learner.configure(N_INTENTS + 1, opts, VOCAB_HASH);
  const size_t cap = pingu::WordBank::MAX_BYTES;
  uint8_t* buf = (uint8_t*)heap_caps_malloc(cap, MALLOC_CAP_SPIRAM);
  if (!buf) return;
  File f = LittleFS.open("/learner.bin", "r");
  if (f) {
    size_t n = f.read(buf, cap);
    Serial.printf("learner: %s\n", learner.deserialize(buf, n) ? "restored" : "vocabulary changed, starting fresh");
    f.close();
  }
  f = LittleFS.open("/words.bin", "r");
  if (f) {
    size_t n = f.read(buf, cap);
    if (ears::words_load(buf, n)) {
      // make sure every stored word has its learner context
      for (int w = 0; w < ears::n_words(); w++)
        if (learner.n_options(CTX_WORD0 + w) != N_REPERTOIRE) learner.set_options(CTX_WORD0 + w, N_REPERTOIRE);
      Serial.printf("words: %d taught\n", ears::n_words());
    }
    f.close();
  }
  free(buf);
}

// Everything the brain does each control tick that is not reacting to an event.
static void brainTick(uint32_t now) {
  Event e;
  while (ears::poll(&e)) onEvent(e);

  // The reaction window opens when the reply has finished playing: a laugh at
  // the punchline counts, a laugh at its own squawk halfway through does not.
  if (pendingCtx >= 0 && !voice::busy()) {
    window_.open(pendingCtx, pendingOpt, nowS());
    pendingCtx = -1;
  }
  // teaching starts recording only once "say it three times" has finished
  if (teachArm && !voice::busy()) {
    ears::teach_begin();
    teachArm = false;
    teaching = true;
  }
  applyReward(window_.tick(nowS()));

  // music: start the chosen dance on a beat
  if (danceBeatWait >= 0 && now >= danceAt && !voice::busy()) {
    float wait = ears::beat_in(0.12f);
    if (wait >= 0 && wait < 0.02f) {
      static const char* const DANCES[MUSIC_OPTS] = {"DA_bob", "DA_flap", "DA_sway", "TR_headbang"};
      play(DANCES[danceBeatWait], true);
      state = ST_BUSY; stateAt = now;
      window_.open(CTX_MUSIC, danceBeatWait, nowS());
      danceBeatWait = -1;
    } else if (wait < 0 && now > danceAt + 3000) {
      danceBeatWait = -1;                       // lost the beat; skip it
    }
  }

  if (moveUntil && now > moveUntil) { stopMotion(); moveUntil = 0; }
  if (quietUntil && now > quietUntil) { quietUntil = 0; voice::set_volume(1.0f); }

  // Something to do when nobody has said anything for a while. Long and
  // jittered on purpose: a penguin that pipes up every thirty seconds stops
  // being charming very quickly.
  if (state == ST_IDLE && !voice::busy() && !teaching && now - lastHeard > 240000 && now > nextIdleAt) {
    nextIdleAt = now + 240000 + (esp_random() % 300000);
    static const char* const IDLE[] = {"TR_stretch", "TR_bigyawn", "EM_curious", "TR_shiver", "EM_happy"};
    int k = esp_random() % 5;
    play(IDLE[k]);
    if (!quietUntil) sayLine(-1, (int)(esp_random() % (int)pingu::Mood::COUNT));
  }
}

// ------------------------------------------------------------------- setup
void setup() {
  Serial.begin(115200);
  for (int j = 0; j < N_JOINTS; j++) {
    servo[j].setPeriodHertz(50);
    servo[j].attach(SERVO_PIN[j], 500, 2500);
    cmd[j] = goal[j] = REST[j];
  }
  imuInit();
  if (!LittleFS.begin(true)) Serial.println("storage: could not mount");
  if (!voice::begin()) Serial.println("speaker: I2S failed");
  if (!ears::begin()) Serial.println("ears: mic or speech recogniser failed (models flashed?)");
  loadAll();
  sayLine(LINE_BOOT, (int)pingu::Mood::Greet);
  Serial.printf("penguin up: %d motions in flash\n", N_MOTIONS);
}

// -------------------------------------------------------------------- loop
void loop() {
  static uint32_t last = 0;
  uint32_t now = millis();
  if (now - last < 10) return;                  // 100 Hz control loop
  float dt = (now - last) / 1000.0f;
  last = now;

  imuRead(dt);
  senseTouch(now);
  brainTick(now);

  // --- state machine: falling and getting up take priority over everything
  if (upAxis > 0.9f && state != ST_RECOVER) {
    recoverTries = 0;                           // back on its feet
    if (state == ST_DOWN) {                     // somebody picked him up
      state = ST_IDLE; stateAt = now;
      sendEvent("righted"); play("EM_happy");
    }
  }
  if (state != ST_DOWN && state != ST_RECOVER && upAxis < 0.55f) {
    state = ST_FALLING; stateAt = now;
    stopMotion();
    sendEvent("falling");
  }
  if (state == ST_FALLING && now - stateAt > 900) {
    state = ST_DOWN; stateAt = now;
    downKind = fallKind();
    sendEvent(downKind[0] == 'b' ? "down_back" : downKind[0] == 'f' ? "down_front" : "down_side");
  }
  if (state == ST_DOWN && now - stateAt > 600 && recoverTries < MAX_RECOVER_TRIES) {
    state = ST_RECOVER; recoverStart = now; recoverTries++;
  }

  if (state == ST_RECOVER) {
    float t = (now - recoverStart) / 1000.0f;
    driveRecovery(t);
    if (upAxis > 0.88f) {
      state = ST_IDLE; recoverTries = 0;
      sendEvent("recovered"); play("EM_proud");
    } else if (t > 8.0f) {
      // Recovery does not work on this body - see docs/SELF_RIGHTING.md. After
      // one honest attempt it stops heaving and asks to be picked up, which is
      // the designed behaviour rather than a failure state. recoverTries gates
      // the retry so it does not thrash on the floor forever.
      state = ST_DOWN; stateAt = now; sendEvent("stuck");
      play("TR_helpme", true);
    }
  } else if (state == ST_FALLING) {
    for (int j = 0; j < N_JOINTS; j++) goal[j] = REST[j];
    goal[4] = goal[5] = 130;                   // flippers back, inside the -45..135 window
  } else {
    sampleMotion();
    // balance rides on top of whatever is playing, except while recovering
    float targetLean = LEAN_SCALE * 0.5f * (goal[2] + goal[3]);
    float c = balance(targetLean);
    goal[2] += c;
    goal[3] += c;
    if (state == ST_BUSY && player.idx < 0) state = ST_IDLE;
  }

  // --- persist what it has learned, at most once a minute so flash lasts
  static uint32_t last_save = 0;
  if ((learnerDirty || ears::words_dirty()) && now - last_save > 60000) {
    saveAll();
    last_save = now;
  }

  // --- the beak belongs to the voice while it is speaking
  if (voice::busy()) goal[6] = voice::beak();

  // --- drive servos, rate limited so nothing snaps
  const float MAX_DPS = 420.0f;
  float step = MAX_DPS * dt;
  for (int j = 0; j < N_JOINTS; j++) {
    float g = constrain(goal[j], (float)LIM_LO[j], (float)LIM_HI[j]);
    float d = g - cmd[j];
    cmd[j] += constrain(d, -step, step);
    float out = DIR[j] * cmd[j] + TRIM[j] + 90.0f;
    servo[j].write(constrain(out, 0.0f, 180.0f));
  }
}
