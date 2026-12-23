# Stutter / Beat Repeat, Freeze Loops, Mux Div Routing, and Mixed Clock Sources — Feature Spec

Addendum to the earlier specs in `docs/` (Mux Section, Mux MIDI Sync, Gate Freeze, Manual Freeze, Mux Clock Output, Octa Freeze, Gate Freeze Ratios, VEL/MOD, SD Random).
Base: mebitek fork, branch `my-changes`, with those implemented.
Target: real PER|FORMER hardware.

## 1. The idea

Today, freeze holds a track on **one** step. This spec generalises freeze into a **loop of the last N steps**:

- **Loop 1** = exactly today's freeze. It stays the default, so nothing changes unless the user asks for longer loops.
- **Loop 2–8** = the track repeats the last 2–8 steps it played, like a beat repeat.

Three ways to trigger it:
1. **Live stutter**: Shift + Page + T1–T8.
2. **Freeze sequencer per step**: new **Loop** and **Repeats** layers.
3. **MIDI**: a loop-length note sent alongside the freeze note, so slaves loop the same way.

## 2. Loop behaviour (core engine)

### 2.1 Which steps are looped
- Each Mux-following track keeps a **history of the last 8 steps it actually played** (step indices, in playing order). This handles every run mode (forward, reverse, pendulum, random) correctly. Cost: about 8 bytes per track.
- When a loop of length N starts while the track is on step P, the loop is **the last N steps played, ending with P**. Example, forward: on step 7 with N = 3 → loops 5, 6, 7, 5, 6, 7…
- If fewer than N steps have been played since transport start, loop the ones available.

### 2.2 Timing
- Loop steps play at the normal Mux rate (Clock Speed × Mux Div), like any step.
- The loop restarts its first step exactly on the pulse after its last step, with no gap.

### 2.3 When the loop ends
- The track **continues from the step after P**, as if the loop had been one long freeze. This matches how freeze already "stays put".
- Loop 1 behaves exactly as today's freeze.

### 2.4 Per-step Gate Freeze inside loops
- Loop 1: unchanged.
- Loop 2+: each step's Gate Freeze value filters that step's own hits. The hit counter **for a step** counts how many times that step has played since the loop started, with the first play being hit 1. So in a 3-step loop, a step set to `Od` plays on passes 1, 3, 5…; `1:3` plays on passes 1, 4, 7…
- `NF` steps: when a loop of any length is about to start on an `NF` step, the track keeps advancing (as today) until it lands on a non-`NF` step, which becomes P. Inside a loop of 2+, an `NF` step plays every pass, like `D`.
- Report anything in the existing Gate Freeze code that makes this awkward.

### 2.5 Other effects of looping (same as freeze today)
- **CV**: Note tracks output each looped step's note. Curve tracks play the looped steps' curves (not held flat, except in Loop 1, which holds as today). VEL/MOD follow the note track's looped steps.
- **CLK OUT**: silent while a loop is active, as for freeze.
- **Freeze Mux Clk**: holds the Clock Speed sequencer while a loop is active.
- **Octa Freeze Out**: sent when a loop starts and released when it ends.
- **Free tracks**: unaffected.

### 2.6 Sources and priority
A loop is active when any freeze source is active. Its length comes from the highest-priority active source:
1. **Live stutter** (section 3): its T1–T8 length.
2. **Freeze sequencer** (section 4): the current step's Loop value.
3. **Any other freeze source** (CV route, encoder button, Octa Freeze In, received MIDI on a slave without a loop note): Loop 1.

If the length changes while a loop is running (e.g. a different T button), start a new loop of the new length from the current position.

---

## 3. Live stutter: Shift + Page + T1–T8

- Hold **Shift + Page**, then press a **track button T1–T8** → a loop of **1–8 steps** starts, on every Mux-following track.
- **It stays active while that track button is held.** Shift and Page can be released once it has started. Releasing the track button ends it.
- Pressing a different track button while one is held switches to that length immediately.
- No repeat limit: it loops for as long as the button is held.
- Show **STUTTER n** on screen while active.
- Works on any page.
- Check whether **Shift + Page** or **Shift + Page + T** already has a function in this fork. If it does, report it before binding anything.
- On a MUXSLAVE unit, the local Mux Section is bypassed, so live stutter does nothing there; slaves follow the master's notes. Report if making it work on slaves too is easy, but don't implement that without asking.

---

## 4. Freeze sequencer: Loop and Repeats layers

The Freeze page (Page + T7) gets **layers**, cycled the same way Note track pages cycle Gate / Retrig / Length / Note / Cond:

| Layer | Per-step value | Default |
|---|---|---|
| **Freeze** | On / Off (as now) | Off |
| **Loop** | 1, 2, 3, 4, 5 steps | 1 |
| **Repeats** | 1–16, or ∞ (until freeze ends) | ∞ |
| **Prob** | probability, as now | 100% |

- On the Freeze layer, step buttons toggle on/off as now. On the other layers, select steps and turn the encoder, like Note track layers. Holding a step and turning the encoder edits the current layer for that step.
- Probability is now a normal layer as well. Keep hold-step + encoder working on whichever layer is shown.
- The user asked for Loop 1–5 here. Live stutter and MIDI go up to 8. Report if 1–8 here costs nothing extra (both need 3 bits), so the user can choose.

### 4.1 Repeats
- **Repeats = N**: the loop plays N full times, then the loop ends and the track continues from the step after P (section 2.3), **even if the Freeze step is still on**. That freeze is then "spent" until the Freeze sequencer reaches a step that turns it on again.
- **Repeats = ∞**: the loop runs until the freeze ends, exactly like today.
- When a loop ends because its repeats are used up, everything treats freeze as ended: CLK OUT resumes, the freeze MIDI note is released, Octa Freeze Out sends its release.

### 4.2 Consecutive Freeze steps
- If the next Freeze step is also on with the **same** Loop and Repeats, the loop continues uninterrupted, and the repeat count carries on. This keeps the earlier behaviour where 5 lit steps freeze for as long as all 5 are lit.
- If the next Freeze step is on with a **different** Loop or Repeats, start a new loop from the current position with the new values.
- A Freeze step that's off, or that lost its probability roll, ends the loop.

### 4.3 Storage
- Loop (3 bits) + Repeats (5 bits) = 1 byte per Freeze step, stored per pattern like the other Freeze data: 17 slots × 64 steps ≈ 1.1 KB.
- **Check RAM before implementing** and report the real free RAM and CCM after this and the history buffer. Since the CCM crash, the build must fail if anything overflows.
- Project file version bump. Older projects load with Loop 1, Repeats ∞, so they behave exactly as now.

---

## 5. MIDI: loop length notes

### 5.1 Sending (master)
- New setting in Mux MIDI → Send: **Loop Base Note**, default **24 (C1)**, on the same Out channel and port as the other Mux notes.
- Notes Base … Base + 7 mean loop lengths 1 … 8: C1 = 1 step, C#1 = 2, D1 = 3, D#1 = 4, E1 = 5, F1 = 6, F#1 = 7, G1 = 8.
- When a loop starts, send the **loop note first**, then the **freeze note on**, on the same tick. The loop note is a short on/off, like the clock note.
- When the length changes mid-loop, send the new loop note. The freeze note stays on.
- When the loop ends (freeze ends or repeats used up), send the freeze note off as now.
- **Loop 1 sends C1** too, so slaves always know the length.
- Repeats are not sent. The master ends the loop with the freeze note off, so slaves stop at the right time without knowing the count.

### 5.2 Receiving (MUXSLAVE)
- New setting in Mux MIDI → Receive: **Loop Base Note**, default 24.
- On receiving a loop note, store the length (1–8). On the next freeze note on, start a loop of that length. If the freeze note is already on, start a new loop of the new length from the current position.
- If no loop note has been received since transport start, use Loop 1, exactly as now.
- Freeze note off ends the loop as now. The 2-second no-clock watchdog still applies.

### 5.3 Settings and storage
- Both Loop Base Note settings sit with the other Mux MIDI notes and are stored per project.
- Version bump; older projects get the default 24.
- Report if the loop notes overlap the clock/reset/freeze notes or anything else on the same channel.

---

## 6. Mux Div as a routing target

### 6.1 What it is
A new target on the existing **Routing** page, **Mux Div**, so a CV input (e.g. an LFO or envelope from the modular) speeds individual tracks up and down against the Mux clock.

### 6.2 Route settings
- **Source**: CV In 1–4, with the existing source voltage ranges, as for the other routes. Other existing sources may also be offered if the routing code allows it; report which.
- **Tracks**: use the routing page's existing track selection, so one route can drive one or several tracks.
- **Min** / **Max**: Mux Div values 1–16, used at the bottom and top of the CV range. Defaults: Min 1, Max 4. Min may be larger than Max, to invert the response.

### 6.3 Behaviour
- While the route exists, the CV **overrides** each selected track's own Mux Div setting. The stored Mux Div is untouched, and applies again when the route is removed.
- Mapping: map the CV linearly across the Min…Max range, rounded to the nearest whole Mux Div value, with a small hysteresis so a steady CV doesn't flicker between two values. If mapping by rate (as the Mux Clock route does) feels more even here, report it before choosing.
- Changes apply **immediately**, the same as Clock Speed changes (`MUX_SECTION_SPEC.md` 5.3).
- Only affects tracks set to Clock Source = Mux. Free tracks ignore it.
- Inside a freeze or loop, it changes only the timing of the looped steps, not which steps loop.
- If two routes target Mux Div on the same track, the lowest-numbered route wins.

### 6.4 MUXSLAVE
Unlike the other Mux routes, this one **also works on a MUXSLAVE unit**: slave tracks still use Mux Div on the received clock pulses. So each unit can modulate its own tracks' speed locally, while staying locked to the master's clock.

### 6.5 Storage
- Uses the existing route data: target, source, tracks, Min/Max. **No extra RAM.**
- Add the new target value at the **end** of the target list, so saved routes keep their targets.
- Project file version bump; older projects load with no Mux Div routes.

---

## 7. Mixed clock sources: internal Mux, external Mux and MIDI clock on one unit

### 7.1 What it is
Today a unit is either a **Slave**, where its own Mux runs on the master's MIDI clock and the master's Mux notes are ignored, or a **MUXSLAVE**, where everything follows the master's Mux notes and its own Mux is off. This section lets one unit mix all three, **per track**:

| Track Clock Source | Steps on | Freeze / loop / reset from |
|---|---|---|
| **Free** | the unit's tempo (MIDI clock in Slave mode) | none, as now |
| **Mux** (internal) | the unit's own Mux Section | the unit's own freeze sources |
| **Mux Ext** (new) | the clock notes received from another unit's Mux | the received freeze, loop and reset notes |

So, in Slave mode, tracks 1–3 could follow this unit's own Mux, tracks 4–6 the other unit's Mux, and tracks 7–8 plain MIDI clock.

### 7.2 New settings
- **Track Clock Source**: add **Mux Ext** as a third option, after Free and Mux. Add the new value at the end of the list so saved projects keep their values. Default stays **Mux**.
- **Mux MIDI → Receive → Ext Mux In**: Off / On, default **Off**. When On, the unit listens for the Mux control notes (clock, reset, freeze, loop length) on the Receive channel, port and notes **in Slave and Master mode**, not only in MUXSLAVE. It drives the Mux Ext tracks.
- **Mux MIDI → Receive → Ext Freeze to Mux Tracks**: Off / On, default **Off**. When On, the received freeze (and its loop length) also freezes this unit's **internal Mux** tracks, as one more freeze source alongside the unit's own (section 2.6, priority 3 unless a received loop note gives a length). This lets a unit react to the other unit's freeze while keeping its own clock.
- Mux Ext tracks with Ext Mux In Off: they don't step, and the track settings page shows "Ext Mux In off" as a hint.

### 7.3 Behaviour
- **Mux Ext tracks** behave exactly as tracks on a MUXSLAVE unit do (`MUX_MIDI_SYNC_SPEC.md` section 4, plus the loop notes from section 5 here):
  - one step every Mux Div received clock pulses (Mux Div and the Mux Div route still apply)
  - received freeze and loop notes freeze and loop them, with Gate Freeze applying per step
  - the received reset note resets them to step 1
  - gate length is measured from the received pulses
  - the 2-second no-clock watchdog releases their freeze and gates
- **Internal Mux tracks** behave as now: the unit's own Clock Speed and Freeze sequencers, live stutter, encoder freeze, CV routes and Octa Freeze In. They also take the received freeze if **Ext Freeze to Mux Tracks** is On.
- **Free tracks**: unchanged; they follow the unit's tempo (the MIDI clock in Slave mode).
- **Live stutter** and the **encoder freeze** affect internal Mux tracks only.
- **The local Mux reset measure** resets internal Mux tracks only. **The received reset note** resets Mux Ext tracks only.
- **MUXSLAVE mode** stays as it is, for compatibility: in MUXSLAVE, both Mux and Mux Ext tracks follow the received notes. Report if MUXSLAVE could now simply be "Slave with every track on Mux Ext", but don't remove it without asking.

### 7.4 Outputs
- **Mux MIDI Out** keeps sending only the unit's **own internal** Mux: clock, reset, freeze and loop notes. It never re-sends received notes.
- If Ext Mux In and Mux MIDI Out use the **same port and channel**, show a warning: the unit would hear its own notes.
- **Clock Out Source**: add a third option, **Mux Ext**, so CLK OUT / RST OUT can follow the received Mux notes instead of the internal Mux. Existing options and defaults unchanged.
- **Octa Freeze Out** follows the internal Mux freeze state, including the received freeze if Ext Freeze to Mux Tracks is On. Report if a choice of internal/external would be easy.

### 7.5 Storage
- Ext Mux In and Ext Freeze to Mux Tracks are stored per project with the other Mux MIDI settings.
- Project file version bump. Older projects load with both Off, and no tracks on Mux Ext, so nothing changes.
- Report the RAM cost: it should be small (a second set of receive state).

---

## 8. Work order for Claude Code
1. Read the code and report back, without editing:
   - how freeze holds a track now, and where to add the loop and step history
   - the Gate Freeze hit counter
   - Shift + Page + T bindings
   - how Note track layers are cycled, for the Freeze page
   - free RAM/CCM and the cost of this spec
   - how routing targets with track selection and Min/Max work (for section 6)
   - how MUXSLAVE receiving is structured, and what it takes to run it alongside Slave/Master mode for some tracks only (for section 7)
2. Implement in this order, building the simulator (`cd build/sim/debug && make -j4`) and committing after each:
   1. Core loop engine (section 2), with Loop 1 identical to today.
   2. Live stutter (section 3).
   3. Freeze page layers, Loop and Repeats (section 4).
   4. MIDI send and receive (section 5).
   5. Mux Div routing target (section 6).
   6. Mixed clock sources (section 7).
3. Build the STM32 release and report flash/RAM/CCM from the map file.

## 9. Test scenarios
- Old project: freeze behaves exactly as before (Loop 1, Repeats ∞).
- Live stutter, forward run mode, on step 7: hold Shift + Page + T3 → tracks play 5, 6, 7, 5, 6, 7…; release → continues with 8.
- While holding T3, press T5 → switches to a 5-step loop from the current position.
- Live stutter with a random-run-mode track: loops the last steps actually played.
- Freeze step: Loop 4, Repeats 2 → the last 4 steps play twice, then the tracks continue even though the step is still lit; CLK OUT resumes; freeze note off sent.
- Freeze step: Loop 2, Repeats ∞ → loops until the Freeze step turns off.
- Two consecutive lit steps, same Loop/Repeats → one continuous loop; different values → a new loop starts.
- Gate Freeze `Od` on one step of a 3-step loop → that step plays every other pass.
- MIDI monitor: loop note (C1–G1) just before the freeze note on; a new loop note when the length changes; freeze note off when repeats are used up.
- Slave: follows loop lengths 1–8 in time with the master, and stops when the master's freeze note goes off.
- Slave without any loop note: Loop 1, as before.
- CV freeze / encoder freeze / Octa Freeze In: Loop 1, unless the Freeze sequencer's current step or live stutter sets a length.
- Route CV In 3 → Mux Div, tracks 2 and 4, Min 1, Max 4: sweeping the CV slows those two tracks from full speed to a quarter; other tracks are unaffected. Deleting the route restores each track's own Mux Div.
- Min 4, Max 1: the response is inverted.
- Steady CV: no flickering between values.
- Track set to Free: the route has no effect on it.
- MUXSLAVE unit with a Mux Div route: its tracks change speed locally while staying locked to the master's clock notes.
- Two routes on the same track: the lower-numbered one wins.
- Old project: no Mux Div routes.
- Mixed setup, unit B in Slave mode receiving MIDI clock and Mux notes from unit A, Ext Mux In On:
  - tracks 1–3 on Mux follow B's own Clock Speed sequencer
  - tracks 4–6 on Mux Ext step in time with A's Mux and freeze/loop with A
  - tracks 7–8 on Free follow the MIDI clock tempo
- Same, Ext Freeze to Mux Tracks Off: A's freeze only affects tracks 4–6. On: it also freezes tracks 1–3.
- Live stutter on B: affects tracks 1–3 only.
- A's reset note: resets tracks 4–6 only. B's own reset measure: resets tracks 1–3 only.
- B's Mux MIDI Out sends only B's own Mux notes, never A's.
- Ext Mux In and Mux MIDI Out on the same port and channel: warning shown.
- Clock Out Source = Mux Ext on B: CLK OUT follows A's clock notes.
- Ext Mux In Off: Mux Ext tracks don't step; the hint is shown.
- Unplug A's MIDI: after 2 s, tracks 4–6 release freeze and gates; tracks 1–3 and 7–8 carry on.
- MUXSLAVE mode: behaves exactly as before.
- Old project: Ext Mux In Off, no Mux Ext tracks.
