# The AI, all of it on the robot

Everything Pingu hears, says and learns runs on its ESP32-S3. There is no PC,
no Wi-Fi and no cloud at runtime. A computer is only used to build things once,
the same way it is used to compile and flash the firmware: the voice lines are
synthesised in advance and the speech models are copied into flash.

## What that buys, and what it costs

| | On the robot | Not possible on an ESP32-S3 |
|---|---|---|
| Hearing | "Pingu, <command>" for 83 phrases across 28 commands (ESP-SR MultiNet, up to 200 phrases); words you teach it by voice | Understanding arbitrary sentences |
| Speaking | 53 prerecorded lines, plus generated penguin calls that are different every time | Saying a sentence nobody wrote in advance |
| Learning | Which response each command should get; which dance suits the room; what a taught word means. All from laughs, pats and repeats | Learning new facts or new sentences |
| Music | Hears it, finds the tempo, starts the dance on a beat | |
| Touch | Pats and tickles through the IMU | |

The honest gap is open conversation. A language model good enough to chat is
around a billion parameters; the S3 has 8 MB of PSRAM. The way to get chat
without a PC is a small Linux board inside the body (a Pi 5 runs a 1B model at
around 10 to 12 tokens a second), at the cost of CAD rework, ~45 g and ~5 W. That
is a possible version 2, not this one.

## How it fits together

```
 core 0                                   core 1
 ------                                   ------
 INMP441 mic (I2S, 16 kHz)                main loop, 100 Hz
   |                                        servos, balance, falls, pats
   +--> ESP-SR MultiNet  -- "pingu dance" -->   |
   |                                          brain: pick a response with the
   +--> analysis task                         learner, perform it, open a
         music + tempo   -- start/stop ---->  reaction window when the speech
         utterances                           ends, score what happens next
           laughter      -- laugh --------->    |
           taught words  -- word 3 -------->    |
                                                v
 voice task <-------------------- line / squawk request
   ADPCM lines from flash, squawk synth
   MAX98357A speaker, beak follows the sound
```

The robot never waits on any of it to stay upright: listening and speaking run
on the other core and talk to the control loop through queues.

### The name is the wake word

Every phrase is listened for as "pingu <phrase>", and the recogniser is kept in
command mode permanently. So the robot answers to its name with no separate
wake word model. ESP-SR's free English wake words are things like "Hi ESP" and
"Alexa"; a custom "Hey Pingu" WakeNet is an Espressif paid service, and a
microWakeWord model would need training. "Hi ESP" still works as a backup.

While the penguin is talking, the mic feed is replaced with silence, so it never
hears "Pingu" in its own lines and answers itself.

## The learning

### Responses: a bandit per command

Each command has several genuinely different responses (a line, a squawk, a
trick, a deadpan; see `firmware/intents.py`). The robot does not know which this
household will like. `pingu::Learner` is a Thompson-sampling bandit per command:

- for each response it keeps a running average reward and how much evidence
  there is for it;
- to choose, it draws a plausible value for each from what it knows and plays
  the best draw. Little evidence means wide draws, so untried responses still
  get tried; lots of good evidence means it mostly plays the favourite;
- the count is capped at 6, so the average follows the last ~6 tries and a
  change in taste can overturn an old favourite;
- it will not repeat the same response twice in a row on a near tie.

### Rewards: what happens after it speaks

`pingu::ReactionWindow` opens when the reply has **finished playing** (a laugh at
the punchline counts; a laugh at its own squawk halfway through does not) and
stays open 8 s:

| Signal | Reward | Sensed by |
|---|--:|---|
| Laughter | +0.8 | mic: rhythmic bursts at 4 to 7 per second |
| Pat on the head | +0.4 | IMU jolt while standing still |
| Carrying on talking (another command within 6 s) | +0.3 | recogniser |
| Asking for the same thing again within 10 s | -0.6 | recogniser |
| Nothing | 0 | |

Silence is scored as a neutral 0, not a penalty: it is usually contentment. But
it still counts as a try, which is what lets the responses that do get laughs
pull ahead.

### Words: teach it by voice

Say "Pingu, learn a new word", then the word three times. `pingu::WordBank`
stores the three takes as MFCC sequences (13 coefficients every 16 ms, int8,
about 4 KB per word, 16 words maximum) and later recognises the word by dynamic
time warping against them. The threshold is relative to how much your own three
takes differed, so a word you say consistently gets a tight match.

A taught word starts out meaning nothing. Its options are the robot's whole
repertoire (every trick, dance and turn), and the same reactions teach it which
one you meant. Say "Pingu, forget your words" to clear them.

### What persists

`/learner.bin` (about 1.5 KB) and `/words.bin` (about 4 KB per word) on the
LittleFS partition, written at most once a minute. If `intents.py` changes the
commands or responses, the stored learner no longer matches and the robot
starts that part fresh rather than crediting the wrong responses.

## Measured, and how

All on a PC, in `firmware/test_host/` (`./run_all.sh` runs everything):

- **The robot's code against the Python reference**, on the same synthetic audio:
  music start/stop and tempo, utterance boundaries, laughter scores and beak
  motion match exactly; the voice files decode bit-identically.
- **Learning, simulated household** (20 commands, hidden favourites, 5 households
  averaged): picks the favourite 65% of the time by week 5 against 24% by chance;
  after the household's taste changes, 34% by week 3. With about 5 tries per
  command per week, that recovery is limited by data, not by the algorithm.
- **Word teaching, synthetic words**: 81% of new takes recognised, 0 heard as the
  wrong word, 0 of 60 untaught words accepted.
- **Music** (Python sweep, same algorithm): 33 of 36 tempos from 85 to 172 bpm
  found within 3 bpm in ~4.5 s; no false starts in 14 minutes of synthetic
  speech and laughter. One tempo, 165 bpm, reads as 110 or is missed.
- **The firmware's own `main.cpp`**, compiled on a PC with fake hardware: 18
  scenarios from command to reward to flash, including teaching, music and pats.

What has **not** been tested: any of it on the real board, with a real mic, in
a real room. The firmware type-checks against the Arduino-ESP32 3.x and ESP-SR
signatures but has not been compiled with the ESP32 toolchain. Synthetic speech,
laughter and words have the properties the detectors key on, but real ones will
need the thresholds checking.
