# Gate Freeze, Freeze Probability, Freeze Mux Clk, CV Routing for Mux, MIDI Defaults, No MIDI Recording — Feature Spec

Addendum to `MUX_SECTION_SPEC.md` and `MUX_MIDI_SYNC_SPEC.md`.
Base: mebitek fork with the Mux Section and Mux MIDI Sync already implemented, branch `my-changes`.
Target: real PER|FORMER hardware.

This spec has six independent parts. Implement and commit them separately, in this order: 4, 3, 2, 5, 6, 1.

---

## 1. Per-step Gate Freeze

### 1.1 What it is
A new per-step parameter, **Gate Freeze**, on Note tracks. It decides how a step behaves when the track is frozen on it by the Mux Freeze sequencer (or, in MUXSLAVE mode, by the received freeze note).

| Value | Display | Behaviour while frozen on this step |
|---|---|---|
| Default | `D` | Current behaviour: position holds, CV holds, the step's gate retriggers on every Mux pulse. |
| No Freeze | `NF` | The step ignores freeze: the track advances to the next step normally. The next step's own Gate Freeze value then applies. |
| First | `1` | Plays only the first hit, then stays silent (CV still held) until freeze turns off, then advances. |
| Odd | `Od` | Plays hits 1, 3, 5…, silent on 2, 4, 6… |
| Even | `EV` | Plays hits 2, 4, 6…, silent on 1, 3, 5… |

Default for every step: **D**. Existing projects load with every step set to D, so they behave exactly as before.

### 1.2 Hit counting
- A track's hit counter starts at 1 on the Mux pulse on which the track **arrives** on a step, and increases by 1 on every following pulse while it stays on that step because of freeze.
- `1`, `Od` and `EV` filter which hits play, using that counter.
- Hit 1 is the arrival pulse itself. That means:
  - For `EV`, if freeze is already active when the track arrives on the step, the arrival hit is silent.
  - If freeze turns on **after** the track arrived on the step, the arrival hit has already played normally. Counting continues from 2 on the next pulse.
- The counter resets when the track moves to a new step.
- "Plays" means the step's normal gate rules still apply on top: gate on/off, gate length, gate offset, gate probability, retrigger. A hit that Gate Freeze lets through can still be dropped by gate probability.
- When freeze turns off, the track advances on the next Mux pulse, as today, whatever the Gate Freeze value.

### 1.3 Where it applies
- Note tracks: full behaviour.
- Curve tracks: only if they have a per-step gate layer in this fork. Report what you find before adding it there.
- Applies the same way in normal Mux mode and in MUXSLAVE mode.
- Free tracks are not affected by freeze at all, so the value does nothing on them.

### 1.4 UI
- Add **Gate Freeze** to the Gate layer group of the note step editor, after Gate, Gate Offset and Gate Prob, so it's reached the same way those are (cycling the Gate layer).
- Display values as `D`, `NF`, `1`, `Od`, `EV`.
- Encoder steps through the five values. Multi-step editing (holding several steps) should work the same way as for the other gate parameters.
- Include it wherever step parameters are copied, pasted, or randomised/initialised, if the fork has those functions for the other gate parameters.

### 1.5 Storage
- 5 values → 3 bits per step.
- Check whether the note step's packed data has 3 free bits. If not, report the options before restructuring the step layout, since it affects memory and the file format.
- Project file version bump. Older projects load with Gate Freeze = D on every step.

---

## 2. Freeze sequencer: per-step probability

- Each Freeze sequencer step gets a **probability**, copying how gate probability works in this fork: same range, same resolution, same display.
- Default: **100%** on every step. Older projects load at 100%.
- The roll happens **once**, when the Freeze sequencer arrives on a step:
  - Step on and roll succeeds → freeze is active for the whole step.
  - Step on and roll fails → freeze is not active for that step.
  - Step off → never freezes.
- **Only the master rolls.** The freeze note sent over MIDI reflects the result, so a MUXSLAVE unit just follows the note and never rolls itself.

### UI
The Freeze page stays without layers. Edit probability like this:
- Tap a step button → toggle on/off (unchanged).
- **Hold a step button and turn the encoder** → set that step's probability, and show the value on screen while it changes.
- While a step is held, show its probability in the display. Holding several steps edits them together.
- Show steps with probability below 100% differently on the LEDs or screen if the hardware allows. Report what's possible.

---

## 3. Disable MIDI recording into tracks

- Remove the ability to set a step's note by holding the step button and playing a MIDI note.
- Disable every other path where incoming MIDI writes notes or values into a sequence: live record, step record, MIDI learn into sequences, and anything similar in this fork. List each path you find and what you changed.
- **Do not break these**, which still need MIDI input:
  - MIDI/CV tracks (MIDI to CV/gate conversion).
  - MIDI Start/Stop/Continue and clock for sync.
  - The Mux MIDI Sync receive notes in MUXSLAVE mode.
  - Any MIDI controller support (e.g. Launchpad) used for navigation rather than recording. Report whether those devices can write notes into sequences, and disable only the recording part.
- Implement it as a compile-time switch (e.g. `CONFIG_MIDI_RECORDING 0`), so it's easy to bring back later, rather than deleting the code.

---

## 4. New Mux MIDI defaults

Change the defaults from `MUX_MIDI_SYNC_SPEC.md` to:

**Send**
- Mux MIDI Out: **On**
- Out Channel: **15**
- Clock Note: **13** (C#0)
- Reset Note: **14** (D0)
- Freeze Note: **15** (D#0)
- Out Port: unchanged (MIDI)

**Receive**
- In Channel: **15**
- Clock Note: **13**
- Reset Note: **14**
- Freeze Note: **15**
- In Port: unchanged (MIDI)

Rules:
- Store and compare raw MIDI note numbers (13/14/15). Make sure the on-screen name for 13 is shown as C#0 in this firmware's octave naming. If the firmware's naming shows 13 as a different octave, keep the numbers, and report what it displays.
- These defaults apply to **new projects** and to projects saved before the Mux MIDI settings existed. Projects that already saved their own Mux MIDI settings keep them.
- If any MIDI/CV track's default input channel is 15, report the conflict.

---

## 5. Freeze Mux Clk option

### 5.1 What it is
A new setting on the **Clock Speed sequencer**: **Freeze Mux Clk**, Off/On. Default: **Off**, so existing behaviour is unchanged.

When On:
- While freeze is active, the Clock Speed sequencer **stays on its current step**. It keeps outputting that step's value, so the Mux pulse rate stays at the held value.
- When freeze turns off, the Clock Speed sequencer resumes advancing at its next own step boundary, using its own divisor. Its timing keeps running during the freeze; only its position is held.

### 5.2 Rules
- "Freeze is active" means the **result** of the Freeze sequencer: a step that's on **and** whose probability roll (part 2) succeeded. A step that's on but lost its roll does not freeze the Clock Speed sequencer.
- The Freeze sequencer itself is never frozen by this.
- The Mux reset measure still resets the Clock Speed sequencer to its first step, even while frozen.
- Tracks are unaffected by this setting. They keep following freeze and their per-step Gate Freeze values (part 1) as before.
- In MUXSLAVE mode the local Mux Section is bypassed, so this setting does nothing there. The slave already receives clock notes at the master's held rate.

### 5.3 UI and storage
- Add **Freeze Mux Clk** (Off/On) to the Clock Speed sequencer's settings (Page + 6 page), next to first step, last step, divisor, run mode and reset measure.
- Stored with the Clock Speed sequencer's other settings, so per pattern.
- Project file version bump. Older projects load with Off.

---

## 6. CV routing targets for the Mux Section

Add two new targets to the existing **Routing** page: **Mux Clock** and **Mux Freeze**. They work like the other routes in this fork: same page, same editing, same source options and source ranges. Both are global targets, so they have no track selection.

### 6.1 Sources
- Source: **CV In 1, 2, 3 or 4**. Copy the existing CV input source handling, including its voltage range options (e.g. 0–5V, -5–5V, whatever this fork offers).
- If the routing code makes it easy to also offer the other existing sources (MIDI CC etc.) for these targets, report it, but CV In 1–4 is what's required.

### 6.2 Mux Clock target
- While a route targeting Mux Clock exists, the CV **overrides** the Clock Speed sequencer's output. The Mux pulse rate comes from the CV instead.
- The Clock Speed sequencer keeps running in the background so it stays in phase, but its values are ignored until the route is removed.
- Route settings:
  - **Slowest**: Clock Speed value 1–96 used at the bottom of the CV range. Default 24 (1/4).
  - **Fastest**: Clock Speed value 1–96 used at the top of the CV range. Default 3 (1/32).
  - Display them with musical names where one exists, as on the Clock Speed page.
- Mapping: map the CV linearly to **rate** (pulses per bar) between Slowest and Fastest, then round to the nearest whole Clock Speed value. This gives a more even feel across the knob than mapping step length linearly. If that turns out awkward to implement, report before choosing something else.
- Add a small hysteresis so a CV sitting on the edge between two values doesn't flicker between them.
- Rate changes apply immediately, the same as section 5.3 of `MUX_SECTION_SPEC.md`.
- Freeze Mux Clk (part 5) holds the Clock Speed sequencer's position, but has no effect on a CV-driven rate.

### 6.3 Mux Freeze target
- The Freeze sequencer keeps working normally.
- When the routed CV is **above the threshold**, freeze is forced **active**, whatever the Freeze sequencer says.
- When the CV drops back **below the threshold**, control returns to the Freeze sequencer's current state.
- A CV-forced freeze ignores Freeze probability (part 2). It's an override.
- Route setting **Threshold**: the voltage above which the CV counts as positive. Range 0.0–5.0 V in 0.1 V steps, default **1.0 V**. Use a small hysteresis (e.g. 0.1 V) so a noisy CV near the threshold doesn't flutter on and off.
- The Threshold setting only appears for the Mux Freeze target.
- A CV-forced freeze is a normal freeze everywhere else:
  - Tracks follow it, including per-step Gate Freeze (part 1).
  - Freeze Mux Clk (part 5) holds the Clock Speed sequencer.
  - The master sends the freeze note on and off over MIDI, so slaves follow it.

### 6.4 Rules
- If more than one route targets Mux Clock, the lowest-numbered route wins. Report this in the UI if possible.
- If more than one route targets Mux Freeze, freeze is active when **any** of them is above its threshold.
- In MUXSLAVE mode the local Mux Section is bypassed, so these routes do nothing on the slave. The slave follows the master's MIDI notes, which already include the CV's effect.

### 6.5 Storage
- Routes are stored the way this fork already stores routes (normally per project).
- Add the new target values at the **end** of the target list, so existing saved routes keep pointing at the same targets.
- Store Slowest, Fastest and Threshold with the route. If the existing route data uses Min/Max fields, reuse them for Slowest/Fastest. Report if Threshold needs a new field.
- Project file version bump; older projects load with no Mux routes.

---

## 7. Work order for Claude Code
1. Read the relevant code and report back, without editing:
   - the note step data layout and free bits (for 1.5)
   - how gate probability is stored and rolled (for part 2)
   - every MIDI recording path (for part 3)
   - where the Mux MIDI defaults live (for part 4)
   - how the Clock Speed sequencer advances and where its settings are stored (for part 5)
   - how routes, targets, sources, source ranges and Min/Max are stored and applied (for part 6)
2. Implement part 4, build, commit.
3. Implement part 3, build, commit.
4. Implement part 2, build, commit.
5. Implement part 5, build, commit.
6. Implement part 6, build, commit.
7. Implement part 1, build, commit.
8. Build the simulator (`cd build/sim/debug && make -j4`) after each part. At the end, build the STM32 release and report flash/RAM usage.
9. If several parts need a project file version bump, use one version per part in commit order, and make sure a project saved at any earlier version still loads.

## 8. Test scenarios
- New project: Mux MIDI Out On, channel 15, MIDI monitor shows notes 13/14/15.
- Old project: still opens; Gate Freeze = D everywhere; Freeze probabilities = 100%.
- Hold a step and play a MIDI note: the step's note does not change.
- MIDI/CV track still converts MIDI to CV/gate. MUXSLAVE still follows the control notes.
- Freeze sequencer step at 50%: over many passes, freeze happens about half the time on that step, and the slave follows exactly what the master sent.
- Freeze held over a step for 6 pulses:
  - `D` → 6 gates
  - `NF` → the track keeps advancing as if not frozen
  - `1` → 1 gate, then silence until release
  - `Od` → gates on hits 1, 3, 5
  - `EV` → gates on hits 2, 4, 6
  - In every case except `NF`, CV holds and the track advances on the first pulse after release.
- Freeze turns on after the track already arrived on an `EV` step: the arrival gate already played; then gates on hits 2, 4, 6.
- Gate probability 50% on a `D` step under freeze: roughly half the retriggers play.
- Freeze Mux Clk **Off**, Clock Speed steps alternating 6/12, freeze held: the Mux pulse rate keeps alternating during freeze (as today).
- Freeze Mux Clk **On**, same setup: the pulse rate stays at whichever value was playing when freeze started; after freeze ends, the Clock Speed sequencer advances at its next step boundary.
- Freeze Mux Clk On, Freeze step on with a failed probability roll: the Clock Speed sequencer keeps advancing.
- Freeze Mux Clk On, Mux reset measure fires during freeze: the Clock Speed sequencer goes back to step 1.
- Old project: Freeze Mux Clk = Off.
- Route CV In 1 → Mux Clock, Slowest 24, Fastest 3: sweeping the CV from bottom to top speeds the Mux pulses up from 1/4 to 1/32. A steady CV gives a steady rate with no flicker. Deleting the route returns control to the Clock Speed sequencer, in phase.
- Route CV In 2 → Mux Freeze, threshold 1.0 V, Freeze sequencer all off: a gate above 1 V freezes the tracks for exactly as long as it's high. The freeze note goes out on MIDI and a slave follows.
- Same route with Freeze sequencer steps on: the sequencer still freezes on its own steps; the CV adds extra freeze on top.
- CV freeze while a Freeze step lost its probability roll: still freezes.
- Two routes to Mux Clock: the lower-numbered one wins.
- Old project: no Mux routes, routing otherwise unchanged.
- In the simulator, use whatever CV input simulation the sim offers. Report if it can't simulate CV inputs, so this part is tested on hardware.
