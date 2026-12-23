# VEL / MOD: Five Shapes, Own Mux Div and Length; SD Random Options; Mux MIDI Mirror; Clock-Running Repeats — Feature Spec

Addendum to `NOTE_RANGE_RANDOM_VEL_MOD_SPEC.md` (VEL/MOD on tracks 1–4, as built: per pattern, 17 slots, 64 steps × 2 bytes, split 4+6+6) and the later specs in `docs/`.
Base: mebitek fork, branch `my-changes`.
Target: real PER|FORMER hardware.

## 1. What changes

1. VEL and MOD curves offer only **five shapes**.
2. Each VEL and each MOD curve gets its own **Mux Div** and **Length**, so it can run slower than the notes and loop over a different number of steps.
3. They therefore get their **own playhead**, instead of following the note track's step.
4. They still **freeze and loop with the track** during freeze and stutter loops.

---

## 2. Five shapes

### 2.1 Shapes
In this order on the encoder:

| # | Shape | Over one step |
|---|---|---|
| 0 | **Square** | max for the first half, min for the second half |
| 1 | **Saw Down** | max → min |
| 2 | **Saw Up** | min → max |
| 3 | **Double Saw** | min → max twice within the step |
| 4 | **Triangle** | min → max → min |

If the Curve track already has shapes with these names and behaviours, reuse their code; report any difference in how they're defined.

A flat value is still possible by setting min = max on any shape.

### 2.2 Step format
- 5 shapes need **3 bits**, one fewer than now. Use the freed bit for max: **3 + 6 + 7** = shape 3 bits, min 6 bits (64 levels, steps of about 2), **max 7 bits** (every value 0–127 exactly).
- VEL still never goes below 1. MOD's range is 0–127.
- Show real values on screen, not level numbers.

### 2.3 Converting older projects
- Map each existing shape to the nearest of the five, and **report the mapping table** before implementing. E.g. ramp up → Saw Up, ramp down → Saw Down, any flat shape → Square with min = max at the flat value.
- Old 6-bit max values convert to the matching 7-bit value.

### 2.4 Randomizers
- The VEL/MOD curve randomizer picks only from these five shapes.
- **SD Random** picks from the VEL/MOD shapes enabled in its options (section 5), a subset of these five.
- SD Random does **not** change Mux Div or Length.

---

## 3. Mux Div and Length per curve

### 3.1 Settings
Each of the 8 curves (VEL and MOD for tracks 1–4) gets:

| Setting | Range | Default (new projects) |
|---|---|---|
| **Mux Div** | 1–16 | 1 |
| **Length** | 1–64 steps | 16 |

- Stored **per pattern**, with the curve's steps. About 2 bytes per curve per slot: 4 tracks × 17 slots × 2 curves × 2 B ≈ **272 B**.
- Edit them from the VEL and MOD pages, in the same way sequence settings (first/last step, divisor) are edited on a Curve track page.
- Steps beyond Length are shown dimmed and are not played.

### 3.2 Timing
- Each curve has **its own Mux Div, independent of the note track's Mux Div**. It advances one step every `ClockSpeedValue × 8 × CurveMuxDiv` engine ticks, on the same Mux clock its note track follows: internal Mux, or Mux Ext if the track is set to Mux Ext.
- Rate changes take effect immediately, as for tracks.
- The **Mux Div CV route** affects only the note track's Mux Div, not VEL/MOD. Report if adding VEL/MOD as route targets later would be easy.
- **Free tracks**: VEL/MOD step relative to the track's own divisor, multiplied by the curve's Mux Div. Report how this fits the existing code.
- The curve plays steps 1 … Length forward and wraps.

### 3.3 Playhead and resets
- Each curve keeps its own position, about 64 B in total for all 8 curves.
- Reset to step 1 on: transport start, the track's reset (reset measure, Mux reset, received reset note for Mux Ext tracks), and track init.
- **Pattern changes do not reset VEL/MOD positions** (see the earlier pattern-change fix). Position is kept, wrapped to the new pattern's Length.

### 3.4 Output
Unchanged: VEL is read at each note-on and sent as velocity; MOD sends its CC when the value changes, within the existing rate limit.

---

## 4. Freeze and stutter loops

VEL and MOD follow their note track's freeze and loop state, so the dynamics repeat with the notes:

- **Loop 1 (plain freeze)**: VEL and MOD **hold** their current output and position while the track is frozen. They continue from there when freeze ends.
- **Loops of 2–8 steps** (stutter, Freeze sequencer Loop, received loop notes):
  - Keep a short history: for each of the last 8 note steps played, record the VEL and MOD positions and phase at the start of that step. About 2–4 bytes per entry, × 8 entries × 4 tracks. Report the exact RAM cost.
  - Each time the note loop restarts, set VEL and MOD back to the positions recorded at the start of the loop's first note step, then let them run at their own rate. So the movement during the loop repeats exactly as it sounded.
  - When the loop ends, set VEL and MOD to where they were at the end of the looped span, and carry on. This matches how the note track "stays put".
- Repeats that end a loop early (Freeze sequencer Repeats) end it for VEL/MOD at the same moment.
- If the stutter/loop spec (`STUTTER_LOOP_SPEC.md`) isn't implemented yet, implement Loop 1 hold now, and add the loop behaviour as part of that spec.

---

## 5. SD Random options

`SD_RANDOM_SPEC.md` built a page that randomizes selected tracks with fixed rules. This adds an **Options** page, so the user sets up how each track is randomized once. Every later run uses those settings until they're changed.

### 5.1 Opening it
- On the SD Random page (Page + S7), a new F-key **OPTIONS** opens the options list. Back returns to the SD Random page.
- The options page is a scrolling list, edited like other settings lists in the firmware: encoder to move and change, and the existing way of selecting/editing items.
- Track selection (T1–T8) and GO stay on the main SD Random page, as now.

### 5.2 Options for tracks 1–4 (Note tracks), set per track
| Option | Values | Default |
|---|---|---|
| Gates | Off / On | On |
| Gate Density | 0–100% | 50% |
| Notes | Off / Range Random | **Off** |
| Base Note | the track's note range | C2 |
| Note Spread | 1–48 semitones | 12 |
| VEL | Off / On | On |
| VEL Low / VEL High | 1–127 | 1 / 127 |
| MOD | Off / On | On |
| MOD Low / MOD High | 0–127 | 0 / 127 |

- **Notes = Range Random** randomizes that track's notes with the same logic as the Range Random generator (`NOTE_RANGE_RANDOM_VEL_MOD_SPEC.md` part 1, including scale option (b)): every note falls in `Base Note … Base Note + Spread − 1`. Each track has its own Base Note and Spread, so the four tracks can cover different ranges. **Notes = Off** leaves notes untouched, exactly as SD Random does now; this is the default, so nothing changes until the user turns it on.
- **Gate Density**: the chance each step's gate is on. Replaces the existing gate randomizer's default for SD Random. If the existing gate randomizer has other parameters, report them and offer them here.
- **VEL / MOD Low and High**: the randomized min and max of each step stay inside Low…High, with min ≤ max. If the user sets Low above High, treat them as swapped.

### 5.3 Options for tracks 5–8 (Curve tracks), set per track
| Option | Values | Default |
|---|---|---|
| Curves | Off / On | On |
| Curve Low / Curve High | the Curve track's min/max range | the full range |

Randomized min and max per step stay inside Low…High, with min ≤ max.

### 5.4 Shape lists (shared)
- **VEL/MOD Shapes**: a checklist of the five shapes (Square, Saw Down, Saw Up, Double Saw, Triangle). Default: all on. Used for VEL and MOD on tracks 1–4.
- **Curve Shapes**: a checklist of **every** Curve track shape. Default: all on. Used for tracks 5–8.
- Toggle each shape on/off in the list.
- If a list has no shapes enabled, randomization keeps each step's existing shape and still randomizes min/max. Show a short warning on the options page.
- If having a separate shape list per track is cheap, report it as an option, but implement shared lists unless asked.

### 5.5 Running
- GO works as before: only the selected tracks, only the current pattern, only the active step range, a new seed per track, confirmation first, snapshot so REVERT can undo.
- Each selected track is randomized according to its options. A track whose options are all Off is left unchanged.
- The confirmation lists what will change, e.g. *"T1: gates, notes, VEL — T5: curves"*.

### 5.6 Saving the options
- The options are **saved and kept for all later runs**, including after power off, and **independently of the project**, so they don't change when loading another project.
- Preferred: a small settings file on the SD card, e.g. `SDRANDOM.CFG`, loaded at boot and saved when leaving the options page if anything changed. If the firmware's global settings (stored in flash) are a better fit, report the trade-off before choosing.
- If the file is missing or from an older version, use the defaults above.
- The track selection on the main page is **not** saved, so nothing is randomized by accident after a restart.
- RAM: roughly 100 bytes for the settings. Report the exact cost.

---

## 6. Mux MIDI mirror: slaves pass the Mux clock on

### 6.1 What it is
A unit receiving Mux notes can **send them on** from its own MIDI out, so units can be chained: A → B → C, each following A's Mux. Today a MUXSLAVE unit sends nothing (`MUX_MIDI_SYNC_SPEC.md` section 3), and with Ext Mux In a unit only sends its own internal Mux (`STUTTER_LOOP_SPEC.md` 7.4).

### 6.2 Setting
New setting in Mux MIDI → Send: **Mux Out Source**:

| Value | Sends |
|---|---|
| **Auto** (default) | MUXSLAVE mode: mirrors the received Mux notes. Master/Slave mode: the unit's own internal Mux, as now. |
| **Internal** | always the unit's own internal Mux (as now) |
| **Ext Mirror** | always mirrors the received Mux notes (needs Ext Mux In On, or MUXSLAVE mode) |

Mux MIDI Out must also be On for anything to be sent, as now. Stored per project with the other Mux MIDI settings. Project file version bump; older projects get **Auto**.

### 6.3 What's mirrored
- Every received **clock, reset, freeze and loop-length** note (on and off), as soon as it's received, in the **same order**. For example, a loop note stays before its freeze note on.
- Sent with the unit's **own Send settings**: Out port, Out channel and Out note numbers. So the receive and send note numbers and channels can differ, and each link in the chain can be set independently.
- It mirrors the **input stream**, not this unit's local behaviour. The unit's own Mux Div, Mux Div route, Gate Freeze and local freezes don't change what's passed on.
- Nothing is invented or delayed: one received message → one sent message, with no extra latency beyond processing.

### 6.4 Safety
- When the receiver's 2-second no-clock watchdog fires, send note-offs downstream for any clock, loop or freeze note still on. Downstream units then release too and nothing hangs.
- On transport stop, send note-offs for anything still on, as for the internal Mux out.
- If the mirror's Out port and channel match Ext Mux In's port and channel **on the same port type** (e.g. USB in and out), show the existing warning. On DIN, MIDI In and MIDI Out are separate jacks, so that's fine.
- Show a hint on the Mux MIDI page: *"Don't chain the last unit back to the first."* A loop would feed the notes round forever.

### 6.5 Other MIDI
MIDI clock and Start/Stop forwarding are **not** part of this: leave them as the firmware handles them now. Report what a MUXSLAVE unit currently does with MIDI clock and Start/Stop on its output, so the user knows whether the next unit in the chain receives Start/Stop.

---

## 7. Freeze vs. Repeat: choosing whether CLK OUT keeps running

Depends on `STUTTER_LOOP_SPEC.md` (loops, live stutter, loop-length notes) and `MUX_CLOCK_OUTPUT_SPEC.md` (CLK OUT on the Mux clock). If the stutter spec isn't implemented yet, report it and implement this section after it.

### 7.1 The idea
Today every freeze or loop silences the analog **CLK OUT**. From now on there are two kinds of loop:

- **Freeze**: tracks freeze/loop **and CLK OUT stops**, as now.
- **Repeat**: tracks freeze/loop exactly the same way, but **CLK OUT keeps outputting the Mux clock**.

Everything else treats both the same: Gate Freeze per step, loop lengths, VEL/MOD hold and loop, Freeze Mux Clk, Octa Freeze Out, CV outputs.

### 7.2 Setting: Freeze CLK OUT
- New setting on the **Freeze page's settings** (Page + T7): **Freeze CLK OUT**: `Stop` / `Run`. Default **Stop**, as now.
- Stored per project. Version bump; older projects get Stop.
- It decides the kind for every **local** freeze source:
  - Freeze sequencer
  - Mux Freeze CV route
  - encoder freeze button
  - Octa Freeze In
  - the existing live stutter (Shift + Page + T1–T8)
- `Stop` → those are **Freeze**. `Run` → those are **Repeat**.

### 7.3 New combo: Beat Repeat
- A second live combo, working exactly like live stutter (`STUTTER_LOOP_SPEC.md` section 3): loops of 1–8 steps, active while held, switching length when another button is pressed. But it's always a **Repeat**: CLK OUT keeps running, whatever the Freeze CLK OUT setting.
- **Proposed combo: Shift + Page + step buttons S1–S8** (loop of 1–8 steps). Check this doesn't clash with Page + S7 (SD Random) or anything else, and **report before binding**. The user confirms the combo.
- Show **REPEAT n** on screen while active (live stutter shows STUTTER n).
- If live stutter and Beat Repeat are both held, the most recently pressed one sets the loop length.

### 7.4 Combining sources
- A loop is active when any source is active (`STUTTER_LOOP_SPEC.md` 2.6; loop length priority unchanged, with Beat Repeat at the same level as live stutter).
- **CLK OUT stops if at least one active source is a Freeze.** It keeps running only when every active source is a Repeat.

### 7.5 MIDI: a new Repeat note
- New note in Mux MIDI → Send and → Receive: **Repeat Note**, default **16 (E0)**, on the same channels and ports as the other Mux notes. Stored per project; version bump; older projects get 16.
- **Sending** (master, or any unit sending its internal Mux):
  - While the loop is active, hold the **Freeze note** if CLK OUT is stopped, or the **Repeat note** if it's running.
  - The loop-length note is still sent first, then Freeze or Repeat note on.
  - If the kind changes while a loop is active (e.g. Beat Repeat is held, then a Freeze-type source joins), send the **new note on first, then the old note off**, so the receiver never sees a gap.
  - When the loop ends: note off.
- **Receiving** (MUXSLAVE, or Mux Ext tracks):
  - Freeze note **or** Repeat note held → tracks freeze/loop (loop length from the last loop note, as now).
  - CLK OUT (when following the received Mux) stops **only while the Freeze note is held**. With only the Repeat note held, it keeps running.
  - The receiver's own Freeze CLK OUT setting applies only to its own local sources (7.2), not to received notes: the received note says which kind it is.
  - The 2-second watchdog releases both notes' effects.
- **Mirror** (section 6): Repeat notes are mirrored like the others.
- Check the Repeat note doesn't overlap the clock (13), reset (14), freeze (15) or loop (24–31) notes. Report any overlap with the user's settings.

### 7.6 Ext Freeze to Mux Tracks
When **Ext Freeze to Mux Tracks** is On (`STUTTER_LOOP_SPEC.md` 7.2), a received Repeat note also loops the internal Mux tracks, and counts as a Repeat for this unit's CLK OUT.

---

## 8. Storage summary
- Step format change to 3+6+7: same size, no extra RAM.
- Curve settings: ~272 B (per pattern).
- Playheads: ~64 B.
- Loop history: report.
- SD Random options: ~100 B in RAM, saved in their own file (section 5.6), not in the project.
- Mux Out Source: 1 byte per project.
- Freeze CLK OUT setting and Repeat Note in/out: a few bytes per project.
- Project file version bump, with conversion:
  - old shapes are mapped (section 2.3)
  - old projects get **Length = the note track's current sequence length** and **Mux Div = the note track's Mux Div**, so they sound as close as possible to before. New projects use the defaults in 3.1.
- Check RAM/CCM before implementing and report the free amounts after. The build must fail if anything overflows.

---

## 9. Work order for Claude Code
1. Read the code and report back, without editing:
   - how VEL/MOD are stored and played now
   - the Curve track shape code for these five shapes
   - the old-shape → new-shape mapping table
   - RAM/CCM free now and the cost of this spec
   - how SD Random is built now, the existing gate randomizer's parameters, and the best place to save the SD Random options (SD file vs global settings)
   - the Mux MIDI receive and send paths, and what a MUXSLAVE unit currently sends for MIDI clock and Start/Stop (for section 6)
   - whether `STUTTER_LOOP_SPEC.md` is implemented; how CLK OUT is silenced during freeze; whether Shift + Page + S1–S8 is free (for section 7)
2. Implement in this order, building the simulator (`cd build/sim/debug && make -j4`) and committing after each:
   1. Five shapes, the 3+6+7 step format, conversion, randomizers.
   2. Mux Div and Length settings, own playhead, page UI.
   3. Freeze hold; loop behaviour if the stutter spec is already in.
   4. SD Random options page and saving (section 5).
   5. SD Random using the options: gates, Range Random notes, VEL/MOD bounds, curve bounds, shape lists.
   6. Mux MIDI mirror (section 6).
   7. Freeze CLK OUT setting, then the Beat Repeat combo (after the user confirms it), then the Repeat note send/receive/mirror (section 7).
3. Build the STM32 release and report flash/RAM/CCM from the map file.

## 10. Test scenarios
- VEL/MOD pages offer only Square, Saw Down, Saw Up, Double Saw, Triangle.
- Old project: curves sound as before as far as possible; shapes mapped as reported.
- Max can be set to any value 0–127; min in steps of about 2; VEL never below 1.
- VEL Length 4, Mux Div 4, note track Mux Div 1: VEL changes every 4 notes and repeats every 16 notes.
- MOD Length 7 against a 16-step note track: the MOD pattern drifts against the notes (polymeter).
- Clock Speed changes: VEL/MOD speed up and slow down with the Mux clock.
- Mux Div CV route on the note track: notes change speed; VEL/MOD don't.
- Pattern change: VEL/MOD positions continue, no reset, no crash.
- Freeze (Loop 1): VEL/MOD output holds; resumes from the same place after release.
- Stutter loop of 3 steps (when available): the VEL/MOD movement repeats identically on each pass; after release it continues from where the span ended.
- Transport start and reset measure: VEL/MOD go back to step 1.
- SD Random: uses only the five shapes; doesn't change Mux Div or Length.
- SD Random options, defaults: a run behaves as before (notes untouched).
- Track 1 Notes = Range Random, base C2, spread 5; track 2 base C4, spread 12: after GO, track 1's notes are all C2–E2 and track 2's are C4–B4.
- Power off and on, load another project: the options are unchanged; GO uses them again.
- Gate Density 25% on track 3: roughly a quarter of its steps end up with gates on.
- VEL Low 60, High 100: every randomized VEL step's min and max lie within 60–100.
- VEL/MOD Shapes with only Saw Up and Triangle enabled: randomized VEL/MOD steps only use those two.
- Curve Shapes with a few shapes enabled: tracks 5–8 only use those.
- A shape list with nothing enabled: warning shown; shapes unchanged, min/max still randomized.
- Track with every option Off: unchanged after GO.
- Confirmation lists what will change per track.
- REVERT restores everything, notes included.
- Missing SDRANDOM.CFG: defaults used, no error.
- Chain A (master) → B (MUXSLAVE, Mux Out Source Auto) → C (MUXSLAVE): C follows A's clock, freezes, loops and resets in time with B.
- B with a different Out channel/notes from its In settings: C receives on B's Out settings.
- B's own Mux Div changes or Gate Freeze: what B sends to C doesn't change.
- Unplug A from B: after 2 s, B releases and sends note-offs; C releases too; nothing hangs.
- Transport stop: B sends note-offs for anything still on.
- B in Slave mode with Ext Mux In On, Mux Out Source Auto: B sends its own internal Mux (as before). Set to Ext Mirror: B passes A's notes on instead.
- MIDI monitor on B's out: one message per received message, same order, no extras.
- Old project: Mux Out Source = Auto.
- Freeze CLK OUT = Stop (default): any freeze silences CLK OUT, as before; the Freeze note is sent.
- Freeze CLK OUT = Run: Freeze sequencer freezes loop the tracks while CLK OUT keeps pulsing; the Repeat note is sent instead of the Freeze note.
- Beat Repeat combo held: tracks loop 1–8 steps; CLK OUT keeps running; REPEAT n on screen; Repeat note sent.
- Beat Repeat held, then a Freeze sequencer step (Freeze CLK OUT = Stop) joins: CLK OUT stops; the Freeze note goes on before the Repeat note goes off.
- Live stutter and Beat Repeat both held: the last pressed sets the loop length.
- Slave receiving only the Repeat note: loops; its CLK OUT (on received Mux) keeps running. Receiving the Freeze note: loops; CLK OUT stops.
- Slave's own Freeze CLK OUT setting doesn't change how it reacts to received notes.
- Chain A → B → C: Repeat notes are mirrored; C's CLK OUT behaves like A's.
- Watchdog after unplugging: both Freeze and Repeat effects release.
- Old project: Freeze CLK OUT = Stop; Repeat Note = 16.
