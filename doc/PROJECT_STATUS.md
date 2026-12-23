# PER|FORMER firmware fork: project status

Snapshot: 2026-12-23. Written so that an AI assistant or a person with no earlier context can pick the project up.

## 1. In short

- **What it is:** custom firmware for the Westlicht PER|FORMER, an 8-track Eurorack sequencer (STM32F405). C++11, with a desktop simulator.
- **Based on:** the mebitek fork (`mebitek/performer`, git remote `upstream`).
- **Our repository:** https://github.com/luisonly/performer, branch **`my-changes`** (git remote `origin`).
- **State:** every feature specified so far is implemented and committed, up to commit `8cd32a91` (VEL/MOD Flat and Smooth). No pull request is open.
- **Checks:** the simulator test suites pass and the STM32 release builds.
- **Not done:** the newest work (section 3) has **not been tried on hardware**.
- **Biggest constraint:** RAM is almost used up (section 6).

## 2. Main ideas and terms

- **Mux section:** a master sequencer inside the unit, made of two sequences stored per pattern:
  - **Clock Speed:** each step sets how fast the following tracks advance (1 unit = 1/96 note; default 6 = 1/16).
  - **Freeze:** each step can freeze the following tracks, with a probability, a Loop length (1-8) and Repeats.
- **Clock Source (per track):** `Mux` (default), `Track` (own divisor) or `Mux Ext` (Mux notes received over MIDI).
- **Mux Div (per track):** the track advances once every N Mux pulses.
- **Freeze / loop:** loop 1 holds the current step and keeps retriggering its gate. Loops of 2-8 replay the last steps. Playback then continues from where it was.
- **MuxSlave:** a clock mode in which the unit follows another unit's Mux through MIDI notes.
- **VEL / MOD:** modulation curves for note tracks 1-4. VEL drives MIDI velocity, MOD drives a MIDI CC.
- **SD Random:** a page that randomizes the playing patterns of the selected tracks. Tracks 1-4 have to be Note tracks, 5-8 Curve tracks.

### Mux MIDI notes (defaults: channel 15, all editable)

| Note | Meaning |
|---|---|
| 13 | Clock pulse |
| 14 | Reset |
| 15 | Freeze (tracks freeze, CLK OUT stops) |
| 16 | Repeat (tracks freeze, CLK OUT keeps running) |
| 24-31 | Loop length 1-8, sent before Freeze / Repeat |

Octa Freeze uses CC 48, by default on channel 11, to and from an Octatrack crossfader. In and out are both off by default.

## 3. Newest work (specs: `doc/VEL_MOD_SHAPES_DIV_SPEC.md`, `doc/VEL_MOD_FLAT_SMOOTH_SPEC.md`)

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
| Page + S14 on the Freeze page | Freeze CLK OUT |

Live stutter and Beat Repeat do nothing on a MuxSlave unit; it follows the master's notes.

## 6. Memory (STM32 release)

| | State |
|---|---|
| Flash | 703 KB of 983 KB used |
| Main RAM | 408 bytes left before the build fails |
| CCM RAM | 208 bytes left before the build fails |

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
- Last run on 2026-12-23: all six suites above passed.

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

- **Hardware test pending** for everything in section 3. Check first: pattern changes while playing, a chain of two or three units, CLK OUT during Beat Repeat.
- **Back up the SD card first:** projects saved with version 58 won't load properly in older firmware.
- **Older projects:** VEL/MOD curves are converted as closely as possible, not exactly. Track rotation, stage repeats and run modes other than forward aren't matched.
- **Older projects with loop notes covering note 16:** the Repeat note takes that note. The Conflicts row on the Mux MIDI page shows it.
- **Chains:** every unit needs this firmware to understand the Repeat note.
- **MuxSlave with Clock Tx on:** it forwards Start/Stop but sends MIDI clock at its own tempo.
- **Shift + Page** also opens the INIT menu behind the stutter / repeat display. Accepted.
- **Unfinished, local only:** a git stash, "mux tracks realign on pattern change", is waiting for the user's decision. It is not on GitHub and is lost if the working copy is deleted.

## 9. How we work

1. The user writes a feature spec (usually prepared in Claude chat) and puts it in `doc/`.
2. Claude Code first reads the code and reports back without editing: open questions, conflicts, RAM cost.
3. The user answers. Those decisions override the spec.
4. Claude Code implements step by step, with a build, tests and a commit for each step, then builds the firmware and reports the memory.

For a new spec, please:

- check shortcuts, MIDI notes and CCs against sections 2 and 5
- state defaults for new projects **and** for older projects (each storage change needs a new project version; the next one is 59)
- say what should happen in MuxSlave mode and with Mux Ext tracks
- keep RAM use minimal and ask for a RAM report first
- include test scenarios

## 10. Next steps

1. Test on hardware and note any problems.
2. Decide what to do with the stashed realign change.
3. Optionally correct section 5.6 (and the Mux Out Source default in 6.2) of the latest spec.
4. Free some RAM before the next larger feature.
