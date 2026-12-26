# Pattern sync, Hermod+ pattern out, Mux bus for all tracks, Reset on pattern change

Spec for Claude Code. Read `doc/PROJECT_STATUS.md` first; it describes what exists. Decisions I make after your report override this spec.

Work order: **step 1 only** (report, no edits), then wait for my answers.

Terms: **Mux bus** = the Mux MIDI notes (channel 15 by default) received and sent by the Mux MIDI settings, including mirroring. **Pattern** = the PER|FORMER pattern 1-16 selected for all tracks.

---

## 1. Pattern change over MIDI notes ("Pattern In")

- The unit changes pattern when it receives a **pattern note** on the Mux channel.
- Pattern notes are the **next 16 free notes** after the ones already in use (13-16 control, 24-31 loop notes): **32-47** (G#1-B2). Note 32 = pattern 1 ... note 47 = pattern 16.
- New setting on the Mux MIDI page (Page + S6):
  - **Pattern In:** `Off` / `MIDI` (TRS) / `USB`. Default **MIDI** for new projects.
  - **Pattern Note:** first note, default **32**. The 16 notes follow it.
  - Add pattern notes to the **Conflicts** row (clashes with clock, reset, freeze, repeat, loop notes, or Octa CC channel use).
- A received pattern note does exactly what **selecting that pattern on the Pattern page** does for all tracks, including the existing latched / synced change rules and the snapshot rules. Report how the Pattern page does this and reuse that code path.
- **Pattern In Sync:** `Immediate` / `As Pattern Page`. Default **Immediate**, because a chained master sends the note at the moment its own change happens (section 2). Report whether Immediate can switch on the next engine tick or only on a step boundary.
- **Not locked:** unlike a pattern routing target in the Routing menu, manual pattern changes keep working on every unit. The last change wins, manual or MIDI. Don't use the routing mechanism.
- Works in every clock mode (Master, Slave, MuxSlave).

## 2. Pattern sync on the Mux bus (chaining)

- When a unit's pattern **actually changes** (manual or MIDI, at the moment it takes effect, not when it is queued), it sends the pattern note on the Mux out, using the existing Mux Out port and channel settings.
- When it **receives** a pattern note and Mux Out Source is `Ext Mirror` (or `Auto` in MuxSlave), it mirrors that note, as it already does with the other Mux notes. It doesn't send a second copy for its own resulting change.
- Order within the same tick: pattern note first, then the reset note (section 4).
- Note length: same as the other Mux notes (note on, then note off).
- Chain A -> B -> C: changing pattern on A changes B and C. Changing pattern by hand on B changes B and C, not A.

## 3. Hermod+ Pattern Out

The Squarp Hermod+ selects its playing sequence (SE1-SE16) from an incoming **MIDI Program Change** on a chosen channel (Hermod+ setting: SETTINGS > MIDI input > PROG CHANGE SEQ, CH01-CH16).

- New settings on the Mux MIDI page:
  - **Hermod+ Pat Out:** `Off` / `MIDI` / `USB`. Default **Off**.
  - **Hermod+ Channel:** 1-16. Default **16** (not used by Mux 15 or Octa 11).
- When the pattern actually changes (same moment as section 2), send **Program Change, value = pattern number - 1** (pattern 1 -> 0 ... pattern 16 -> 15) on that channel and port.
- Also send it when the **same** pattern is reselected and Reset on Pattern Change is on (section 4), so the Hermod+ restarts too.
- Send it before the clock tick where the new pattern starts, so the Hermod+ has it in time.
- Received pattern changes (section 1) also send it, so every unit in a chain can drive its own Hermod+.
- The Squarp manual doesn't say whether program 0 or 1 is SE1. Assume 0 = SE1. If the hardware test shows it's off by one, it's a one-line change; keep it in one constant.

Hermod+ setup to put in the status file (not code): PROG CHANGE SEQ on the same channel; in SEQ mode set RUN to **INSTANT** and **RESTART** so it switches immediately and from the start; clock it from the PER|FORMER (MIDI clock out or CLK OUT) so both run at the same tempo.

## 4. Reset on pattern change

- New setting on the Clock Speed page settings (next to Mux Reset): **Reset on Pat Change:** `On` / `Off`. Default **On** for new and older projects.
- When on, at the moment a pattern change takes effect:
  - Mux reset inside the unit: all tracks, the Clock Speed and Freeze sequences and the VEL/MOD playheads go to step 1.
  - Send the **Mux reset note** on the Mux out.
  - Send a pulse on **RST OUT** (the analog reset jack), the same pulse Mux Reset already uses.
- Selecting the pattern that is **already playing** also does this (and sends the pattern note and Hermod+ program change again).
- A change caused by a **received** pattern note doesn't create a new reset: the reset comes from the received reset note, which is mirrored. This avoids double resets down a chain.
- While stopped: change the pattern, but don't send reset notes or pulses.
- **Check the stash "mux tracks realign on pattern change".** It may already do part of this. Say in your report whether to reuse it, replace it, or drop it.

## 5. Mux bus reset and freeze for every track, whatever its clock source

Today, received Mux freeze / loop / repeat / reset notes may only affect some tracks. Change it so they reach **every track**: Clock Source `Mux`, `Mux Ext` or `Track`.

- **Reset note received:** every track's playhead goes to step 1, including Track-clocked tracks and the VEL/MOD playheads.
- **Freeze / Repeat received:** every track freezes, using the received loop length (loop notes 24-31, before the Freeze or Repeat note). It lasts as long as the note is held; the master ends it with the note off (check that the master sends the note off when its Repeats count runs out).
- Loops on a Track-clocked track count in that track's own steps.
- **When the freeze ends, each track jumps to where its playhead would be if it had never frozen** (it keeps counting in the background). Not "continue from where it stopped".
  - Report what the code does now. If today's freeze resumes from where it stopped, make the jump-ahead behaviour apply to every freeze (internal Freeze sequence, live stutter, Beat Repeat, received), with a setting **Freeze Return:** `Jump Ahead` / `Resume`, default **Jump Ahead** for new projects and the current behaviour for older projects.
- New Mux MIDI setting **Bus Freeze/Reset:** `All Tracks` / `Mux Tracks`. Default **All Tracks**. (If the existing "Ext Freeze to Mux Tracks" setting does this, extend it instead of adding a new one.)
- CLK OUT during received freezes follows the existing Freeze / Repeat rules.

## 6. Rename MOD to MOD(Pitch)

- Tracks 1-4: wherever MOD is shown, show **MOD(Pitch)**: the VEL/MOD page title, the track-button cycle Notes -> VEL -> MOD(Pitch), MIDI output source names, SD Random options. VEL stays VEL.
- Display only, no storage change. If it doesn't fit somewhere, tell me where and suggest a short form (e.g. `MOD(P)`).

## 7. Check: every track can use every clock source in every clock mode

Clock modes: **Master**, **Slave** (MIDI clock), **MuxSlave**. Clock sources per track: **Mux** (internal Mux), **Mux Ext** (Mux notes received), **Track** (the main clock: internal tempo or MIDI clock).

- Make a 3 x 3 table: for each clock mode and each clock source, what the track follows today and whether it works.
- Expected:
  - **Mux:** the unit's own Clock Speed / Freeze sequences, driven by the main clock (internal tempo in Master, MIDI clock in Slave, and in MuxSlave whatever the unit uses as its tempo; report which).
  - **Mux Ext:** the received Mux clock notes, in every mode.
  - **Track:** the main clock with the track's own divisor, in every mode.
- Mixed tracks must work at the same time (e.g. T1 Mux, T2 Mux Ext, T3 Track) in each mode.
- Fix what doesn't work and add a test for each of the 9 cases.

---

## 8. Storage and RAM

RAM left: **408 B** main, **208 B** CCM. Before editing, report:

- where the Mux MIDI settings are stored (project or settings file) and put the new settings in the same place
- the cost of the new settings (pack them into bits where possible: about 6-8 bytes)
- the cost of the background playhead for Jump Ahead, if it doesn't exist yet
- if it doesn't fit, what you'd free

New project version: **59**. Older projects: defaults as stated in each section.

## 9. Work order

1. **Report only, no edits:** the questions in sections 1, 4, 5, 7 and 8; the clock table; conflicts with shortcuts, notes and CCs; the stash; anything unclear. Wait for my answers.
2. Rename MOD to MOD(Pitch). Build, commit.
3. Clock source check (section 7): tests and fixes. Build, tests, commit.
4. Reset on pattern change (section 4). Build, tests, commit.
5. Pattern In and Mux bus pattern sync (sections 1-2). Build, tests, commit.
6. Hermod+ Pattern Out (section 3). Build, tests, commit.
7. Mux bus freeze and reset for all tracks, Jump Ahead (section 5). Build, tests, commit.
8. Build the STM32 release, report memory, update `doc/PROJECT_STATUS.md` (including the Hermod+ setup), push `my-changes`.

## 10. Tests

- Note 32 on channel 15 via TRS selects pattern 1, note 47 pattern 16; with Pattern In = USB, TRS notes are ignored; with Off, both are ignored.
- After a MIDI pattern change, selecting a pattern by hand still works.
- Manual change on unit A: A sends the pattern note, then the reset note, at the moment the change happens; B (Ext Mirror) switches and mirrors both; C switches. B doesn't send a second reset.
- Hermod+ Pat Out = MIDI, channel 16: pattern 5 sends Program Change 4 on channel 16, before the first tick of pattern 5. Reselecting pattern 5 sends it again.
- Reset on Pat Change on: changing pattern resets all tracks to step 1, sends the reset note and pulses RST OUT. Off: none of that. While stopped: no notes, no pulse.
- A Track-clocked track freezes on a received Freeze with loop 2, and resets on a received reset note.
- Freeze for 3 steps then release: each track lands on the step it would have reached without the freeze (Jump Ahead). Resume setting: continues from where it stopped.
- Bus Freeze/Reset = Mux Tracks: Track-clocked tracks ignore received freeze and reset.
- The 9 clock-mode / clock-source cases, and a mixed case in each mode.
- MOD(Pitch) shows everywhere MOD did; VEL unchanged.
