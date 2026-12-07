# Mux Section — Feature Spec

Base: mebitek fork of PER|FORMER, branch `my-changes`.
Target: must run on real PER|FORMER hardware (STM32), not only the simulator.
Origin: recreates a Nord Modular G2 patch where a "Clock Division" mux sequence picks a clock divider per step and a "FREEZE" switch stops the sequence.

## 1. Overview

Add a **Mux Section** holding a **master sequencer** made of two independent sequencers:

- **Clock Speed sequencer** — each step holds a clock value that sets how fast the 8 tracks advance.
- **Freeze sequencer** — each step is on/off. When on, tracks stop advancing (CV holds) but gates keep firing.

Every track follows the Mux Section by default and can be set to **Free** to keep original behaviour.

## 2. Timing units

- Mux base unit = 1/96 of a whole note = 24 PPQN.
- Engine runs at 192 PPQN, so **1 Mux unit = 8 engine ticks**. Every value divides exactly.
- Clock Speed step value range: **1–96** (1/96 up to a whole note).
  - Reference values: 4 = 1/16T, 6 = 1/16, 8 = 1/8T, 12 = 1/8, 24 = 1/4, 48 = 1/2, 96 = 1/1.
  - Display both the number and the musical name where one exists.
- Default step value: **6** (1/16).

## 3. Clock Speed sequencer

- Steps: 1–64, with first step / last step, like a normal track sequence.
- Has its **own** settings, like a normal track: divisor (relative to master tempo), run mode, reset measure. These control how fast the Clock Speed sequencer itself steps, not the value it outputs.
- Runs continuously while transport runs; resets on transport start like a track.
- Output: the current step's value N (1–96).

## 4. Freeze sequencer

- Steps: 1–64, own first/last step, divisor, run mode, reset measure (independent from Clock Speed).
- Each step: on/off. Default all off.
- Output: current freeze state.

## 5. Track behaviour

### 5.1 New per-track parameters
- **Clock Source**: `Mux` (default) / `Free`.
- **Mux Div**: integer multiplier, range 1–16, default 1. Only used when Clock Source = Mux. Leave the existing track divisor untouched; Free mode keeps using it.

### 5.2 Step length in Mux mode
`track step interval (engine ticks) = ClockSpeedValue × 8 × MuxDiv`

Example: Clock Speed = 6 (1/16), Mux Div = 2 → track advances every 1/8.

### 5.3 Rate changes take effect immediately
- Each following track keeps a tick counter since its last step.
- On every engine tick, recompute the current interval from the current Clock Speed value. When counter ≥ interval, the track steps and the counter resets.
- No waiting for step or master boundaries.
- Gate length, retrigger and similar timings are computed from the current interval.

### 5.4 Freeze
While the Freeze sequencer's current step is on, for every following track:
- Track **position stays put** (does not advance, does not advance in the background). When freeze ends, it continues from the same step.
- **CV output holds** — applies to **Note and Curve tracks** (curve phase stops, output holds its current value).
- On every interval tick (per 5.2), **retrigger the held step's gate**, respecting that step's gate on/off, length, probability and retrigger settings.

### 5.5 Track types
- All 8 tracks follow by default.
- Note and Curve: full behaviour above.
- MIDI/CV tracks: not step-based. Leave unchanged and report back.
- mebitek Stochastic and Logic tracks: apply the same behaviour if they are step-based. Report how they fit before implementing.
- Free tracks ignore both Mux sequencers entirely.

## 6. Data model and storage

- The Clock Speed and Freeze sequences are stored **per pattern**, like normal sequences.
- Pattern switching: unless the existing architecture suggests something better, the Mux Section follows **track 1's current pattern**. Flag this choice if it causes problems.
- Memory estimate: Clock Speed = 1 byte/step, Freeze = 1 bit/step, plus a few setting bytes per sequence. Roughly 16 patterns × (64 + 8 + settings) bytes ≈ 1.5 KB. Check against the STM32's available RAM.
- **Project file format version bump.** Old projects must load with every track set to `Free`, so they sound identical. New projects default to `Mux`.

## 7. UI

- **Page + 6** opens the Clock Speed sequencer edit page.
- **Page + 7** opens the Freeze sequencer edit page.
- **Before binding these, check whether mebitek already uses Page+6 or Page+7, and report any conflict.**
- No layering.

### Clock Speed edit page
- Step buttons select steps; encoder edits the value 1–96. Show the musical name when it matches one.
- 64 steps spread over sections of 16, the same way note sequences do it.
- Context menu or settings for: first step, last step, divisor, run mode, reset measure.
- Show the playing step.

### Freeze edit page
- Step buttons toggle on/off; LED shows state; show the playing step.
- 64 steps in sections of 16.
- Same settings as above, independent from Clock Speed.

### Track page
- Add **Clock Source** (Mux/Free) and **Mux Div** (1–16) to the track settings.

## 8. Not in scope for v1
- Swing in Mux mode (ignore swing for following tracks; note it).
- MIDI learn or CV routing targets for Mux parameters (possible later).

## 9. Work order for Claude Code
1. Read the code and report a plan. Cover how the engine ticks tracks, where sequences and patterns live, how serialization and versioning work, the existing Page+N bindings, and how Stochastic and Logic tracks step. **Do not edit yet.**
2. Model: Mux sequences, track parameters, serialization with a version bump.
3. Engine: Mux sequencers, the interval logic in 5.2–5.3, freeze in 5.4.
4. UI: the two edit pages, the shortcuts, the track settings.
5. Build the simulator (`cd build/sim/debug && make -j4`) and test the scenarios below.
6. Build the STM32 release (`make tools_install`, `make setup_stm32`, then `cd build/stm32/release && make -j4 sequencer`) and report flash/RAM usage from the `.size` file.
7. Commit on `my-changes` in small, separate commits.

## 10. Test scenarios
- All tracks Mux, Clock Speed all 6, Mux Div 1 → tracks step every 1/16.
- Clock Speed alternating 6/12 → visible speed changes.
- Mux Div 2 on one track → that track runs at half speed.
- Freeze on for 2 steps → note CV holds, gate retriggers, the step resumes afterwards.
- Curve track under freeze → output holds flat.
- One track set to Free → unaffected by speed or freeze.
- Load a project saved before this change → sounds the same as before (all tracks Free).
- Change pattern → the Mux sequences change with it.
