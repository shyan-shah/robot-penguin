# Robot penguin

**Status: designed and simulated, not built.** Everything below comes from CAD,
a physics simulation or code that runs on a PC. None of it has run on a real
robot.

<p align="center">
  <img src="CAD/renders/studio_white/hero_3q.png" width="420" alt="The penguin, three-quarter view">
</p>

## What it is

A 23 cm 3D-printed desk penguin. In simulation it waddles, plays 27 gestures
and does 3 beat-locked dances. On the host PC it holds a conversation through an
LLM and generates beak timing for each reply. A small learned memory answers
familiar phrases without the internet; it is tested on its own in a simulated
household and is not yet attached to the conversation loop (PLANNED).
You talk to it by typing for now. Listening and speaking aloud, and dancing to
music it hears, are PLANNED (see [Where it stands](#where-it-stands)).

Seven servos, an ESP32-S3, and a 580 g shell that was designed, simulated and
tuned as one thing. The simulation is built from the CAD, and the firmware's
motion tables are generated from the simulation, so what you print is what was
simulated.

<p align="center">
  <img src="CAD/renders/behaviours.gif" width="300" alt="Waving, peekaboo and bowing">
  &nbsp;
  <img src="CAD/renders/turntable360.gif" width="300" alt="360 degree turntable">
</p>

> ### Status: designed and simulated, not yet built
>
> Every number in this repository comes from CAD or from a physics simulation.
> **Nothing here has been tested on physical hardware yet.** The first parts
> went on the printer in October 2026.
>
> That makes this a complete, honest design package: fully parametric CAD,
> watertight and volume-checked STLs, firmware that compiles, and a simulation
> you can run today. It is *not* a proven build. Expect the sim-to-real gap to bite,
> especially on the gait. If you build one, please open an issue and say what
> broke.

**Licence:** [MIT](LICENSE) for the software, [CC BY-SA 4.0](LICENSE-HARDWARE)
for the hardware design and docs.

---

## Read these first

| | |
|---|---|
| **[docs/HOW_IT_WORKS.md](docs/HOW_IT_WORKS.md)** | The robotics and the learning software, explained with this robot's numbers. Start here. |
| **[docs/BUILD_LOG.md](docs/BUILD_LOG.md)** | Everything that happened and everything that went wrong, in order. |
| **[docs/COMPONENTS.md](docs/COMPONENTS.md)** | What every servo and board does, including the two on the back. |
| **[docs/BOM.md](docs/BOM.md)** | What to order, with the dimension the CAD assumes. |
| **[docs/SHOPPING_LIST.md](docs/SHOPPING_LIST.md)** | The same thing as a one-page buying list, in order, with the hard dimensions flagged. |
| **[docs/ASSEMBLY.md](docs/ASSEMBLY.md)** | Build order, because several things become unreachable once something else is in. |
| **[docs/ONDEVICE_AI.md](docs/ONDEVICE_AI.md)** | The three-tier AI, and the honest answer about an LLM on an ESP32. |
| **[docs/SELF_RIGHTING.md](docs/SELF_RIGHTING.md)** | Why it cannot get up off the floor, with the full dataset. |
| **[CAD/REPORT.md](CAD/REPORT.md)** | The CAD model: parts, masses, interference, parameters. |

## To print

`CAD/exports/stl_print/`: 14 parts, already rotated to the recommended print
orientation, sitting on Z=0, centred, and each verified watertight and within
**0.37%** of the CAD volume. Drop them into the slicer as they are. Settings
are in [docs/SHOPPING_LIST.md](docs/SHOPPING_LIST.md).

`CAD/exports/stl_assembled/`: the same parts in their as-designed positions,
for checking fit in a viewer.

`CAD/exports/penguin.stp`: STEP export of the whole assembly, if you would
rather not open Inventor.

Total printed mass is about **160 g** at 20% infill. The largest footprint is
the body shells at 106 × 115 mm, so a 180 mm bed is plenty.

---

## Layout

```
CAD/          Inventor model, parameter spreadsheet, STL/STEP exports, renders
sim/          PyBullet simulation, controllers, and the searches that tuned them
matlab/       Simscape Multibody cross-check and the closed-form stability map
brain/        Host-side: the LLM, the learned memory, beat detection, beak sync
firmware/     ESP32-S3 firmware + the generator that writes its motion tables
docs/         The documents above
tools/        check_parity.py: proves host and firmware agree bit for bit
```

## Why

I wanted a desk robot with some character that keeps working when the Wi-Fi
drops, and a way of designing it where the CAD, the simulation and the firmware
cannot drift apart. The second goal shaped the whole repository.

## The pipeline, and why it is one pipeline

```
   Inventor  --masses, inertias, joint axes-->  mass_properties.json
       |                                               |
       +--STL meshes------------------------------+    |
                                                  v    v
                                            sim/penguin.urdf
                                                  |
                        +-------------------------+------------------+
                        v                         v                  v
                 PyBullet (tuning)        Simscape (check)    behaviours.py
                        |                                            |
                        +----tuned parameters----+    +--keyframes---+
                                                 v    v
                                      firmware/.../motions.h  (generated)
```

Nothing in that chain is retyped by hand, which is the point: a dimension change
in the spreadsheet propagates to the printed part, the simulated robot and the
firmware's motion tables without anyone remembering to update three places.

Every dimension in the CAD comes from a named parameter in
`CAD/penguin_params.xlsx`, and every sketch is fully constrained. Change
`bodyW35` and the whole robot rebuilds.

---

## Running it

**Simulation** (needs `pip install pybullet numpy`)

```bash
cd sim
python penguin_env.py        # stand it up and print what it is doing
python terrain_test.py       # walk it on hard floor and three carpets
python gait_refine.py        # re-tune the gait
```

**The brain** (needs `ANTHROPIC_API_KEY` in your environment)

```bash
cd brain
pip install anthropic websockets numpy
python run.py                # type at it; /startled /tickled /music for events
```

**Firmware** (needs [PlatformIO](https://platformio.org/))

```bash
cd firmware
python export_motions.py     # regenerate motion tables from the simulation
cd penguin && pio run -t upload
```

Set your Wi-Fi credentials in `firmware/penguin/src/main.cpp` first. They are
`CHANGE_ME` placeholders.

**Checks**

```bash
python tools/check_parity.py             # host and firmware fingerprints agree
cd brain && python test_learning.py      # does it actually learn
```

---

## Where it stands

**Works and is measured, in simulation:** stands with even foot loads (CoM
105 mm, 3.6/4.1 N); walks at **9.8 mm/s with 18.6 mm of ground clearance** and
does not fall; **30 behaviours** (11 emotes, 16 tricks, 3 beat-locked dances)
all verified stable, with a median of 3.3% of the time at the servo limit;
survives a **1.4 N shove from 7 of 8 directions**; stands on 4 mm and 8 mm
carpet pile. In the learning test (`brain/test_learning.py`, a simulated
four-week household) it answers **55% of what a regular owner says offline at
95% precision** in 12 KB of flash.

**Verified in CAD:** 29 occurrences, 54 constraints, 579.7 g, zero interference
across every pair; all 14 STLs watertight and within 0.37% of the CAD volume.

**Firmware:** compiles clean for **both** supported boards: ESP32-S3
(RAM 50.9%, Flash 40.2%) and a classic ESP32 DevKitC (RAM 36.2%, Flash 44.0%).
The S3 is what the BOM specifies and the only board that can run the optional
on-device language model, but the firmware needs just seven PWM outputs and an
I²C pair, so a classic ESP32 runs it with a smaller learning store
(224 associations rather than 384). Never flashed to a board.

**Does not work:** it cannot get up off the floor, and **longer flippers do not
fix it**: six controller architectures, five flipper lengths, ~5,500 simulated
attempts, full data in [docs/SELF_RIGHTING.md](docs/SELF_RIGHTING.md). A
dedicated tail prop was designed, simulated and rejected too; the apparent
six-fold improvement turned out to be the prop's resting angle rather than any
righting motion. It instead asks to be picked up, which the firmware does
automatically after one attempt.

**Untested, honestly:** walking on a real floor; the carpet results (the contact
model is not trustworthy enough to believe them).

**Not connected yet (PLANNED):**

- *Listening and speaking aloud.* Today you type to it. `brain/run.py` has the
  hooks, but no speech recogniser or text to speech is wired in, so the beak
  follows syllables estimated from the reply text rather than real audio.
- *Dancing to whatever is playing.* The beat tracker (`brain/music.py`) locks
  on to a synthetic 120 bpm click track, but nothing feeds it microphone audio
  yet. `/music` in the console fakes the event.
- *Learning in conversation.* `brain/run.py` does not yet attach the learned
  memory, so the conversation loop neither teaches nor recalls; the 55% figure
  comes from `brain/test_learning.py` alone. The scoring that rewards a laugh
  or a pat exists on the host and in the firmware, but the laughter and pat
  detectors are not written.
- *The optional on-device language model* is specified but not built.

---

## What I learned

- **An interference check is only as good as the pairs you give it.** Mine only
  compared moving parts with everything else, and missed 7295 mm³ of overlap
  between the two head halves. Every check since has been all-pairs.
- **A joint limit in simulation should be the actuator's, not the linkage's.**
  I took 280° of flipper travel from the CAD; an MG90S turns 180°, so six
  behaviours asked for angles the servo cannot reach and the simulation never
  complained.
- **An optimiser answers the question you ask.** Told to go as far forward as
  possible, it scuffed the feet at 4.4 mm of clearance. Adding clearance to the
  objective, and widening the stance, gave 18.6 mm.
- **Measure lean in the body frame.** Reading it from world angles made the
  balance controller see lean that was not there once the robot turned.
- **A perfect test result is a warning.** The first learning test scored 100%
  precision at every threshold because it had no hard cases in it.
- **Do not publish a number the model cannot support.** Two carpet models gave
  results that were clearly the contact solver, so there is no carpet walking
  figure here.

---

## Where it could go next

Roughly in order of effort, and all gated on the robot walking on a real floor
first:

- **Re-tune the gait on hardware.** The only genuinely load-bearing item.
- **Eyes:** two GC9A01 round LCDs. The biggest character gain per pound in the
  whole project, and the SPI pins are free.
- **A neck yaw servo**, so it can look at you rather than only where its feet
  point.
- **A camera.** The S3 drives an OV2640 fine; face detection would make
  "remembers who you are" real rather than text-matched.
- **On-robot gait learning:** CMA-ES over ~10 gait parameters with an
  IMU-derived reward. This dissolves the carpet problem by definition, because
  the robot tunes itself on whatever surface it is actually standing on.
- **Self-righting, properly.** This needs a different body: wider feet with a
  lower centre of mass, or a flipper strong enough to push. Not a patch.

---

## Licence

| | |
|---|---|
| **Software**: `sim/`, `brain/`, `firmware/`, `tools/`, `matlab/` | [MIT](LICENSE) |
| **Hardware and docs**: `CAD/`, `docs/`, the renders | [CC BY-SA 4.0](LICENSE-HARDWARE) |

Build it, remix it, sell it if you like. If you distribute a modified
*hardware* design, share it back under the same licence and credit the
original.

No warranty of any kind. This involves lithium cells, a 3 A rail and moving
parts, and none of it has been tested on a real robot yet. You are responsible
for the safety of anything you build.
