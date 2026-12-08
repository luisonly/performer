# Gate Freeze Ratios and No Monitor Mode — Feature Spec

Addendum to `GATE_FREEZE_SPEC.md` (and the earlier Mux specs).
Base: mebitek fork, branch `my-changes`, with those specs implemented.
Target: real PER|FORMER hardware.

Two independent parts. Implement and commit them separately: part 2 first, then part 1.

---

## 1. New Gate Freeze values: 1:2 to 1:6

### 1.1 What it is
Add five values to the per-step **Gate Freeze** parameter from `GATE_FREEZE_SPEC.md` part 1:

| Value | Display | Plays hits while frozen |
|---|---|---|
| One in 2 | `1:2` | 1, 3, 5, 7… |
| One in 3 | `1:3` | 1, 4, 7, 10… |
| One in 4 | `1:4` | 1, 5, 9, 13… |
| One in 5 | `1:5` | 1, 6, 11, 16… |
| One in 6 | `1:6` | 1, 7, 13, 19… |

Rule: with ratio `1:N`, a hit plays when `(hit − 1) mod N == 0`.

Hit counting is exactly as in `GATE_FREEZE_SPEC.md` section 1.2:
- Hit 1 is the pulse the track arrives on the step.
- The counter increases on each pulse the track stays on the step because of freeze.
- It resets when the track moves to a new step.
- The step's normal gate rules (gate on/off, length, offset, probability, retrigger) still apply to hits that pass.
- If freeze turns on after the arrival hit has already played, counting continues from 2.

`1:2` plays the same hits as `Od`. Keep both; the user asked for both.

### 1.2 Full value list
In this order on the encoder:

`D`, `NF`, `1`, `Od`, `EV`, `1:2`, `1:3`, `1:4`, `1:5`, `1:6`

Append the new values **after** the existing ones, so steps already saved with D/NF/1/Od/EV keep their value. Default stays `D`.

### 1.3 Storage
- 10 values need **4 bits** per step, one more than before.
- Check whether the step data has a spare bit next to the existing 3-bit field. If it doesn't, report the options before changing the step layout.
- Project file version bump. Projects saved earlier load unchanged.

---

## 2. Remove Monitor Mode

### 2.1 What it is
Remove the **Monitor Mode** option from the menu. Note monitoring is **always off**: the unit never plays notes just to let the user hear them.

### 2.2 What to change
- Remove Monitor Mode from the menu where it appears. Report which page it was on.
- Force it off everywhere, regardless of what a saved project says:
  - When loading a project, ignore any saved Monitor Mode value and set it to off.
  - Keep reading and writing the field in the file if the format needs it to stay in place, so older projects load and newer files stay compatible. Just never act on it.
- Disable every path that plays a note purely for monitoring. Look for, and list:
  - notes played when pressing or editing a step (step monitoring)
  - notes played from incoming MIDI (MIDI monitoring / thru to the track outputs)
  - anything similar in this fork, such as monitoring on Launchpad presses
- **Do not affect:**
  - normal sequencer playback
  - MIDI/CV tracks converting incoming MIDI to CV/gate, which is their job rather than monitoring
  - the Mux MIDI control notes (in and out), Octa Freeze CC48, clock and transport
- Use a compile-time switch (e.g. `CONFIG_NOTE_MONITORING 0`) rather than deleting the code, so it can come back later.
- No project file version bump is needed, unless removing the field forces one.

---

## 3. Work order for Claude Code
1. Read the code and report back, without editing:
   - where Monitor Mode lives, and every monitoring path
   - the current Gate Freeze field and whether it can grow to 4 bits
2. Implement part 2, build the simulator (`cd build/sim/debug && make -j4`), commit.
3. Implement part 1, build, commit.
4. Build the STM32 release and report flash/RAM usage.

## 4. Test scenarios
- Monitor Mode no longer appears in the menu.
- Open a project saved with Monitor Mode on: no notes play when editing steps or receiving MIDI.
- Press and edit steps while stopped: no notes come out.
- MIDI/CV track still converts incoming MIDI. MUXSLAVE and Octa Freeze still respond to their messages.
- Freeze held over one step for 13 pulses:
  - `1:2` → gates on hits 1, 3, 5, 7, 9, 11, 13
  - `1:3` → 1, 4, 7, 10, 13
  - `1:4` → 1, 5, 9, 13
  - `1:5` → 1, 6, 11
  - `1:6` → 1, 7, 13
- Freeze turns on after a `1:3` step already played: next gates on hits 4, 7…
- A project saved before this change: every step keeps its Gate Freeze value (D/NF/1/Od/EV).
