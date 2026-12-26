# PER|FORMER firmware fork: project status

Snapshot: 2026-12-26. Written so that an AI assistant or a person with no earlier context can pick the project up.

## 1. In short

- **What it is:** custom firmware for the Westlicht PER|FORMER, an 8-track Eurorack sequencer (STM32F405). C++11, with a desktop simulator.
- **Based on:** the mebitek fork (`mebitek/performer`, git remote `upstream`).
- **Our repository:** https://github.com/luisonly/performer, branch **`my-changes`** (git remote `origin`).
- **State:** every feature specified so far is implemented and committed, up to commit `6c9c7d7b` (pattern sync, freeze and reset for all tracks). No pull request is open.
- **Checks:** the simulator test suites pass and the STM32 release builds.
- **Not done:** the newest work (sections 3 and 3b) has **not been tried on hardware**.
- **Biggest constraint:** RAM is almost used up (section 6).

## 2. Main ideas and terms

- **Mux section:** a master sequencer inside the unit, made of two sequences stored per pattern:
  - **Clock Speed:** each step sets how fast the following tracks advance (1 unit = 1/96 note; default 6 = 1/16).
  - **Freeze:** each step can freeze the following tracks, with a probability, a Loop length (1-8) and Repeats.
- **Clock Source (per track):** `Mux` (default), `Track` (own divisor) or `Mux Ext` (Mux notes received over MIDI). Tracks on `Track` ignore the clock speed, but they do freeze, loop and reset (section 3).
- **Mux Div (per track):** the track advances once every N Mux pulses.
- **Freeze / loop:** loop 1 holds the current step and keeps retriggering its gate. Loops of 2-8 replay the last steps. What happens afterwards is set with Freeze Return: Jump Ahead (default) or Resume (section 3).
- **MuxSlave:** a clock mode in which the unit follows another unit's Mux through MIDI notes.
- **VEL / MOD:** modulation curves for note tracks 1-4. VEL drives MIDI velocity, MOD drives a MIDI CC. MOD is shown as `MOD(Pitch)`, or `MOD(P)` where space is short.
- **SD Random:** a page that randomizes the playing patterns of the selected tracks. Tracks 1-4 have to be Note tracks, 5-8 Curve tracks.

### Mux MIDI notes (defaults: channel 15, all editable)

| Note | Meaning |
|---|---|
| 13 | Clock pulse |
| 14 | Reset |
| 15 | Freeze (tracks freeze, CLK OUT stops) |
| 16 | Repeat (tracks freeze, CLK OUT keeps running) |
| 24-31 | Loop length 1-8, sent before Freeze / Repeat |
| 32-47 | Select pattern 1-16 on all tracks |

Octa Freeze uses CC 48, by default on channel 11, to and from an Octatrack crossfader. In and out are both off by default.

## 3. Newest work: pattern sync, reset and freeze for all tracks (spec: `doc/PATTERN_SYNC_SPEC.md`)

| Commit | What | Project version |
|---|---|---|
| `ec2d3b9e` | MOD is shown as MOD(Pitch) / MOD(P) | - |
| `e69f55b5` | Ext Mux In on by default; tests for every clock mode with every Clock Source | - |
| `23f15e0c` | Reset on pattern change; storage and settings for the rest | 59 |
| `0d48326a` | Pattern notes in and out, Hermod+ program change | - |
| `6c9c7d7b` | Freeze and reset for tracks on their own clock, Jump Ahead | - |

New settings:

| Setting | Where | Default |
|---|---|---|
| Pat Chg Reset | Clock Speed page, Page + S16 | On |
| Freeze Return: Jump Ahead / Resume | Freeze page, Page + S15 | Jump Ahead (older projects: Resume) |
| Bus Frz/Reset: Mux Ext / Mux Tracks / All Tracks | Mux MIDI page | All Tracks |
| Pattern In: Off / MIDI / USB | Mux MIDI page | MIDI |
| Pattern In Sync: Immediate / As Pat Page | Mux MIDI page | Immediate |
| Pattern Note (first of 16) | Mux MIDI page | 32 |
| Song Pat Change | Mux MIDI page | On |
| Hermod+ Pat Out: Off / MIDI / USB | Mux MIDI page | Off |
| Hermod+ Channel | Mux MIDI page | 16 |

- **Reset on pattern change:** every track restarts at step 1 when the new pattern starts, also when the same pattern is selected again. The unit sends the reset note and pulses RST OUT. While stopped there is no reset note and no pulse.
- **Pattern notes out:** sent at the moment of the change, before the reset note, whenever Mux MIDI Out is on, also while stopped and also when only some tracks change. The value is the pattern of the lowest-numbered track that changes; for a song slot it is track 1's pattern.
- **Pattern notes in:** work in every clock mode, on the In Channel. The unit can still change patterns by hand; the last change wins. Ignored while a snapshot is active.
- **No echo:** received pattern changes and resets are passed on only by the mirror (Mux Out Source), once. The unit doesn't answer them with its own notes.
- **Own freezes** (Freeze sequence, stutter, Beat Repeat, manual, CV, Octa) act on Mux tracks and on tracks on their own clock. `Mux Ext` tracks follow only the received notes.
- **Bus Frz/Reset** decides which tracks a *received* freeze or reset reaches. In MuxSlave the Mux tracks always follow; only All Tracks adds the tracks on their own clock.
- **Jump Ahead:** after a freeze or loop, a track lands on the step it would have reached without it. This includes VEL / MOD(Pitch). With random run modes the track moves on by the same number of steps.

### Hermod+ setup

1. On the PER|FORMER: Mux MIDI page, Hermod+ Pat Out = MIDI or USB, Hermod+ Channel = 16.
2. On the Hermod+: SETTINGS > MIDI input > PROG CHANGE SEQ on the same channel.
3. On the Hermod+, SEQ mode: RUN = **INSTANT** and **RESTART**.
4. Clock the Hermod+ from the PER|FORMER (MIDI clock or CLK OUT).

Pattern 1 sends program 0. If the Hermod+ turns out to be off by one, change `HermodFirstProgram` in `model/MuxSection.h`.

### Where the code differs from the pattern sync spec (the user decided this; the code is right)

- The unit's own freezes also act on tracks on their own clock.
- Pattern notes are always sent, also when only some tracks change.
- Song slot changes count as pattern changes, with an on/off setting.
- Pattern In is on by default.
- The Mux note order stays as it was: clock before loop and freeze.

## 3b. Before that: VEL/MOD shapes, SD Random, mirror (specs: `doc/VEL_MOD_SHAPES_DIV_SPEC.md`, `doc/VEL_MOD_FLAT_SMOOTH_SPEC.md`)

| Commit | What | Project version |
|---|---|---|
| `e7769a02` | VEL/MOD: five shapes (Square, now Flat, Saw Down, Saw Up, Double Saw, Triangle), exact max values | 53 |
| `c90e95ea` | VEL/MOD: own playhead, Mux Div and Length per curve; hold and loop with the track | 54 |
| `13d64e3d` | SD Random: options page, REVERT | 55 |
| `f1b00b7f` | Mux MIDI mirror: Mux Out Source Auto / Internal / Ext Mirror | 56 |
| `ffe26a94` | Freeze CLK OUT Stop / Run, Beat Repeat, Repeat note | 57 |
| `0740dc68` | Screen layout fixes | - |
| `810410d7` | Two spec documents added to git | - |
| `e2422f12` | VEL/MOD: Flat replaces Square | - |
| `1f7acfca` | VEL/MOD: Smooth setting per curve and pattern (Page + S11) | 58 |
| `8cd32a91` | VEL/MOD: Smooth in the engine | - |

Details that matter:

- **SD Random options:** per track: gates and density, Range Random notes (base note, spread), VEL and MOD on/off with low/high, curves on/off with low/high. The shape lists are shared by the tracks.
- **SD Random REVERT:** restores the last run. It borrows the unused snapshot pattern slot, so it isn't available while a pattern snapshot is active.
- **Mirror:** a unit can pass the received Mux notes on, so units can be chained (A -> B -> C). Never chain the last unit back to the first.
- **Freeze vs. Repeat:** CLK OUT stops as soon as one active source is a Freeze. It keeps running only if all of them are Repeats.

- **Flat:** holds the step's **MAX** for the whole step; MIN is ignored. Steps saved as Square load as Flat with the same values, so they now play a steady MAX.
- **Smooth:** 0-100 %, default 0 (off), separate for VEL and MOD and stored per pattern. Same glide as the tracks' Slide Time: real time, not tempo. 95 % of the way takes about 0.5 s at 30 %, 1.5 s at 50 %, 6 s at 100 %. 1 % per encoder detent, 5 % with Shift.
- **Smooth, behaviour:** the glide goes on during freeze, loops, pattern changes and Mux Reset. Stop leaves the CC where it is; Start begins at step 1's value without a glide. MOD sends a CC at most every 5 ms, only when the value changes.

### Where the code differs from the spec (the user decided this; the code is right)

- Flat is the **second** shape of the Curve page (High, the step's MAX), not the first (Low), as the Flat/Smooth spec says.
- SD Random options are saved **in the project**, not in `SDRANDOM.CFG` (section 5.6 of the spec is out of date).
- Older projects load Mux Out Source as **Internal**, not Auto. New projects use Auto.

## 4. Earlier features on this branch

All implemented. Each has its own spec in `doc/`:

| Spec | Feature |
|---|---|
| `mux section spec.md` | Mux section, Clock Source, Mux Div |
| `MUX_MIDI_SYNC_SPEC.md` | Mux over MIDI, MuxSlave, Mux Reset Measure |
| `GATE_FREEZE_SPEC.md`, `GATE_FREEZE_RATIOS_SPEC.md` | Freeze probability, per-step Gate Freeze, Freeze Mux Clk, CV routes, note monitoring removed |
| `MANUAL_FREEZE_SPEC.md` | Hold the encoder on a Mux page to freeze |
| `MUX_CLOCK_OUTPUT_SPEC.md` | CLK OUT / RST OUT follow the Mux |
| `OCTA_FREEZE_SPEC.md` | Freeze in and out over CC 48 |
| `NOTE_RANGE_RANDOM_VEL_MOD_SPEC.md` | Range Random generator, first version of VEL/MOD |
| `SD_RANDOM_SPEC.md` | First version of SD Random |
| `STUTTER_LOOP_SPEC.md` | Loops, live stutter, loop notes, CV -> Mux Div, Mux Ext tracks |

Later specs and decisions replace parts of the earlier ones.

## 5. Shortcuts added by this fork

T = track button, S = step button.

| Keys | Action |
|---|---|
| Page + T6 | Clock Speed page |
| Page + T7 | Freeze page |
| Page + S6 | Mux MIDI page (not on the Stochastic step page) |
| Page + S7 | SD Random (not on the Note, Logic and Stochastic step pages, which keep their own action) |
| Shift + Page + T1-T8 | Live stutter, loop of 1-8 steps while held |
| Shift + Page + S1-S8 | Beat Repeat: the same, but CLK OUT always keeps running |
| Hold encoder (Clock Speed or Freeze page) | Manual freeze |
| Selected track's button again, on the step page | Notes -> VEL -> MOD (tracks 1-4) |
| Page + S10 / S11 / S12 on a VEL or MOD page | Length / Smooth / Mux Div |
| Page + S14 / S15 on the Clock Speed page | Mux Reset / Freeze Mux Clk |
| Page + S16 on the Clock Speed page | Reset on pattern change |
| Page + S14 / S15 on the Freeze page | Freeze CLK OUT / Freeze Return |

Live stutter and Beat Repeat do nothing on a MuxSlave unit; it follows the master's notes.

## 6. Memory (STM32 release)

| | State |
|---|---|
| Flash | 710 KB of 983 KB used |
| Main RAM | 408 bytes left before the build fails |
| CCM RAM | 176 bytes left before the build fails |

- The linker enforces a heap of at least 13 KB (in CCM) and at least 3 KB for the interrupt stack. **Don't lower these limits:** a heap that was too small caused a crash on pattern changes (fixed in `7da4d95c`).
- Work out the RAM cost of a new feature before writing it. The next one probably needs memory freed first.
- The linker scripts in use are `src/apps/sequencer/sequencer.ld` and `sequencer_standalone.ld`. After editing one, delete the built `sequencer` file, because CMake doesn't notice the change.

## 7. Building and testing

```
# simulator and tests
cd build/sim/debug && make -j4
cd src/tests/unit/sequencer && ./TestMuxEngine    # also TestMuxSection, TestSdRandom, TestCurve, TestScale, TestMidiParser

# firmware
cd build/stm32/release && make -j4 sequencer
```

- The firmware file for the SD card is `build/stm32/release/src/apps/sequencer/UPDATE.DAT`. It is a build output and not in git.
- Last run on 2026-12-26: all six suites above passed.

Main places in the code (`src/apps/sequencer/`):

| Path | Contents |
|---|---|
| `engine/MuxEngine.*` | Mux clock, freeze sources, loops, Mux MIDI in/out, mirror, CLK OUT |
| `engine/NoteTrackEngine.*`, `engine/TrackEngine.*` | Track playback, loops, VEL/MOD playheads |
| `engine/generators/SdRandom.*` | SD Random |
| `model/MuxSection.*`, `model/VelModSection.*`, `model/SdRandomOptions.*` | Stored settings |
| `model/ProjectVersion.h` | Project file versions |
| `ui/Ui.cpp` | Global live stutter / Beat Repeat keys |
| `ui/pages/`, `ui/model/` | Pages and their setting lists |

`Curve::Type` enum names don't match the order of the curve function table. Use table positions.

## 8. Known limits and open points

- **Hardware test pending** for everything in sections 3 and 3b. Check first: pattern changes while playing, a chain of two or three units, the Hermod+ program numbers, the new rows on the Mux MIDI page, CLK OUT during Beat Repeat.
- **Back up the SD card first:** projects saved with version 59 won't load properly in older firmware.
- **Older projects:** VEL/MOD curves are converted as closely as possible, not exactly. Track rotation, stage repeats and run modes other than forward aren't matched.
- **Older projects with loop notes covering note 16:** the Repeat note takes that note. The Conflicts row on the Mux MIDI page shows it.
- **Chains:** every unit needs this firmware to understand the Repeat note.
- **MuxSlave with Clock Tx on:** it forwards Start/Stop but sends MIDI clock at its own tempo.
- **Shift + Page** also opens the INIT menu behind the stutter / repeat display. Accepted.
- **Negative gate offset:** on a track on its own clock, a step with a negative gate offset can sound early once when a freeze starts.
- **Mux Reset Measure** still doesn't act on tracks on their own clock; they have their own reset measure.

## 9. How we work

1. The user writes a feature spec (usually prepared in Claude chat) and puts it in `doc/`.
2. Claude Code first reads the code and reports back without editing: open questions, conflicts, RAM cost.
3. The user answers. Those decisions override the spec.
4. Claude Code implements step by step, with a build, tests and a commit for each step, then builds the firmware and reports the memory.

For a new spec, please:

- check shortcuts, MIDI notes and CCs against sections 2 and 5
- state defaults for new projects **and** for older projects (each storage change needs a new project version; the next one is 60)
- say what should happen in MuxSlave mode and with Mux Ext tracks
- keep RAM use minimal and ask for a RAM report first
- include test scenarios

## 10. Next steps

1. Test on hardware and note any problems.
2. Optionally correct section 5.6 (and the Mux Out Source default in 6.2) of `VEL_MOD_SHAPES_DIV_SPEC.md`.
3. Free some RAM before the next larger feature.
