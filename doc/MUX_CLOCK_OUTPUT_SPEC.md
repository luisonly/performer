# Mux Clock on CLK OUT / RST OUT — Feature Spec

Addendum to `MUX_SECTION_SPEC.md`, `MUX_MIDI_SYNC_SPEC.md`, `GATE_FREEZE_SPEC.md` and `MANUAL_FREEZE_SPEC.md`.
Base: mebitek fork, branch `my-changes`, with those specs implemented.
Target: real PER|FORMER hardware. These are the physical clock and reset jacks.

## 1. What changes

The physical **CLK OUT** and **RST OUT** jacks follow the Mux Section instead of the master tempo:

- **CLK OUT**: one pulse per **Mux pulse**, so it follows the variable Clock Speed sequencer.
- **RST OUT**: a pulse when the **Mux reset measure** completes a cycle.
- **While freeze is active, CLK OUT outputs nothing.** No pulses at all until freeze ends.

## 2. Setting

- Add **Clock Out Source**: `Mux` / `Master`, in the existing clock setup page where the clock output settings already live.
- Default: **Mux** for new projects.
- **Older projects load with `Master`,** so their CLK OUT and RST OUT behave exactly as before.
- `Master` keeps every existing clock output behaviour and setting untouched.
- Stored where the existing clock output settings are stored; project file version bump.

## 3. CLK OUT in Mux mode

- One pulse on every Mux pulse: every `ClockSpeedValue × 8` engine ticks (Mux Div 1), the same moments the MIDI clock note is sent.
- Follows every source of the Mux rate: the Clock Speed sequencer, Freeze Mux Clk holding it, and a CV route on Mux Clock.
- **Pulse width**: use the existing clock output pulse width setting. Cap it at half the current Mux interval, so pulses never merge into one long high at fast rates.
- The existing clock output divisor/PPQN setting does not apply in Mux mode. Grey it out or hide it, and report what this fork shows there.
- Swing is not applied, matching tracks in Mux mode.

### Freeze
- While freeze is active, from **any** source (Freeze sequencer, CV route, manual encoder freeze), CLK OUT sends **no pulses**.
- If a pulse is already high when freeze starts, let it finish its normal width. Don't cut it short, which could cause a glitch.
- When freeze ends, CLK OUT resumes on the next Mux pulse.
- The **MIDI clock note does not change**: it keeps pulsing during freeze, as `MUX_MIDI_SYNC_SPEC.md` describes, because slaves need those pulses to retrigger frozen gates. Only the physical jack goes silent.

## 4. RST OUT in Mux mode

- One pulse each time the **Mux reset measure** fires, the same moment the MIDI reset note is sent.
- Also one pulse at **transport start**, so gear downstream starts aligned. Report if the existing reset output already does this in `Master` mode, and match that.
- If the Mux reset measure is Off, RST OUT only pulses at transport start.
- Pulse width: same as CLK OUT's.
- Freeze does **not** block RST OUT: if the reset measure fires during a freeze, the pulse is still sent.
- **Ordering**: when a reset and a clock pulse fall on the same tick, RST OUT must go high **no later than** CLK OUT. Many modules need the reset first. If the hardware timing allows, have RST OUT rise slightly before CLK OUT on that tick, and report the options.
- If the existing reset output has a mode where it stays high while running (a "run" mode rather than a pulse), report it. In Mux mode it should send pulses as above.

## 5. MUXSLAVE mode

With Clock Out Source = Mux, on a unit in MUXSLAVE mode:
- CLK OUT pulses on each received **clock note**, and is silent while the received **freeze note** is held.
- RST OUT pulses on each received **reset note**.
- Pulse width is capped at half the time between the last two received clock notes.

This lets a slave drive more modular gear from the same Mux timing.

## 6. Work order for Claude Code
1. Read how CLK OUT and RST OUT are driven now (clock output settings, pulse width, divisor, reset/run modes, where the output is written to the hardware), and where Mux pulses and Mux resets are generated. Report back without editing.
2. Implement, build the simulator (`cd build/sim/debug && make -j4`), commit.
3. Build the STM32 release and report size.

## 7. Test scenarios
Use an oscilloscope, or a clock-input module with an LED, on the hardware.
- New project, Clock Speed steps alternating 6/12: CLK OUT pulses alternate between 1/16 and 1/8 spacing.
- Freeze sequencer on for 2 steps: CLK OUT goes silent for exactly that time, then resumes. The MIDI clock note keeps going throughout.
- Manual encoder freeze and CV freeze: same silence on CLK OUT.
- Fast setting (value 1): pulses are still separate, not one long high.
- Mux reset measure = 2 bars: RST OUT pulses every 2 bars and on transport start, at or just before the clock pulse.
- Reset measure fires during a freeze: RST OUT still pulses.
- Clock Out Source = Master: CLK OUT and RST OUT behave exactly as before this change.
- Old project: opens with Master; outputs unchanged.
- MUXSLAVE unit with Clock Out Source = Mux: CLK OUT follows the master's clock notes and goes silent during freeze; RST OUT follows the reset note.

---

## Addendum A: every track follows the Mux Clock by default

`MUX_SECTION_SPEC.md` already says tracks default to Clock Source = `Mux`. Make sure that default holds on **every** path that creates or resets a track's settings, not only on a brand-new project.

### A.1 Paths to check
Report each of these and fix any that end up with `Free`:
- New project / power-on with no project loaded.
- **Init / clear project.**
- **Init / clear a single track.**
- **Changing a track's type** (e.g. Note → Curve → Stochastic → Logic and back).
- Copying and pasting a track, or a track's settings.
- Any default-constructed track settings: if the Clock Source enum's first value (0) is `Free`, a plain zero-initialised track will come out as Free. Set `Mux` explicitly in the track's clear/init function, or reorder the enum only if that doesn't change how existing saved projects load.
- Mux Div defaults to 1 on all the same paths.

MIDI/CV tracks are not step-based. Their Clock Source can default to `Mux`, but it has no effect on them. Report this, but don't hide the setting.

### A.2 Saved projects
- Projects that already saved a Clock Source value keep it. A track the user set to `Free` stays `Free`.
- Projects saved **before** the Mux Section existed still load with every track `Free`, as `MUX_SECTION_SPEC.md` says, so they sound as before. To switch one over, the user can set the tracks to `Mux` by hand, or init the project.
- Report if there's an easy way to add a one-step "Set all tracks to Mux" action (e.g. in a context menu). Don't add it without asking.

### A.3 Work order
Do this addendum **before** the main part of this spec: read the paths in A.1, report, fix, build, commit. Then continue with section 6.

### A.4 Test scenarios
- Power on with a fresh/empty project: all 8 tracks show Clock Source = Mux, Mux Div = 1.
- Init project: all tracks Mux.
- Set track 3 to Free, then init just that track: it goes back to Mux.
- Change a track from Note to Curve and back: it stays Mux, unless it was set to Free.
- Copy a Free track onto a Mux track: the pasted track is Free (it copies the setting); init it: Mux.
- Open a project saved before the Mux Section: all tracks Free.
- Open a project saved after it with one track set to Free: that track is still Free.
