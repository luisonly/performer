# FRZ2, per-track freeze enables, NORST pattern change

Spec for Claude Code. Read `doc/PROJECT_STATUS.md` first. Decisions I make after your report override this spec.

Work order: **step 1 only** (report, no edits), then wait for my answers.

All new settings are saved in the **project file**. New project version: **60**.

---

## 1. FRZ2 (Freeze 2) on the Mux bus

A second freeze message, so receiving units can tell the stutter-key freezes apart from the other freezes.

### Note
- **Frz2 note: 16**, shown as **E-1** on the unit, just above the regular Freeze note (15, shown as D#-1), on the Mux channel. Editable on the Mux MIDI page like the other Mux notes.
- **Note 16 is the Repeat note today.** Move the **Repeat** default to the next free note after the pattern notes (32-47): **48**. This applies to new projects **and** older projects (an older project whose Repeat note is 16 loads with Repeat = 48 and Frz2 = 16). Every unit in a chain needs this firmware anyway. If you see a problem with moving Repeat, say so in the report.
- Loop length works as for Freeze / Repeat: the loop note (24-31) is sent first, then the notes on; the note off ends it.
- Add Frz2 to the **Conflicts** row (clashes with clock, reset, freeze, repeat, loop and pattern notes).

### When the unit sends FRZ2
New Mux MIDI setting **Frz2 Send:**

| Value | Meaning |
|---|---|
| `Off` | FRZ2 is never sent. Every freeze goes out as Freeze / Repeat, as now. |
| `Clk Stop Keys` (**default**) | A freeze made **by key combo that also stops CLK OUT** sends **Freeze and FRZ2 together**. Every other freeze is sent as now (Freeze or Repeat only). |
| `All Keys` | Every key-combo freeze (live stutter, Beat Repeat, hold encoder) also sends FRZ2, together with its Freeze or Repeat note. |

"Key combo that stops CLK OUT" means: live stutter **Shift + Page + T1-T8** and the **hold-encoder** manual freeze, when **Freeze CLK OUT = Stop** (so CLK OUT really stops). **Beat Repeat (Shift + Page + S1-S8) never counts**, because it never stops CLK OUT. Confirm this reading in your report, and say if the hold-encoder freeze follows Freeze CLK OUT.

**FRZ and FRZ2 are always sent together**, never FRZ2 alone: one loop note, then Freeze (15) on and Frz2 (16) on in the same tick, and both note offs together when the freeze ends. A receiving track then chooses (section 2):
- Ext Frz on: freezes on every received freeze, including these.
- Ext Frz off, Ext Frz2 on: freezes **only** on the CLK-stopping key-combo freezes.
- Both on: freezes once (not twice); the freeze lasts while either note is held.

Default **Clk Stop Keys** for new **and** older projects. With all track enables on (their default), receiving units behave exactly as before.

### Receiving and mirroring
- A received Frz2 freezes the tracks that have **Ext Frz2** on (section 2), with the received loop length, until the note off.
- CLK OUT on the receiving unit: treat Frz2 like Freeze (it stops CLK OUT, under the existing Freeze / Repeat rules).
- Mirroring (Mux Out Source Ext Mirror, or Auto in MuxSlave) passes Frz2 on exactly like the other Mux notes, once, no echo.
- MuxSlave: live stutter does nothing there, so a MuxSlave only mirrors FRZ2, it doesn't create it.

## 2. Per-track freeze enables

Every track (1-8) gets four on/off settings, on the track's settings page (Track page). Default **On** for all, for new and older projects.

| Setting | Freezes it lets through |
|---|---|
| **Int Frz** | The Mux Freeze sequence (including its probability, loops, Repeats) and the CV route Mux Freeze |
| **Manual Frz** | Key combos: live stutter, Beat Repeat, hold-encoder freeze |
| **Ext Frz** | Received Mux Freeze and Repeat notes, and Octa Freeze CC 48 in |
| **Ext Frz2** | Received Frz2 notes |

- A track with a source switched off **keeps playing normally** while other tracks freeze from that source.
- Where to place CV and Octa freezes is my proposal; say if the code makes another grouping more natural.
- Per-step **Gate Freeze** settings aren't affected.
- **Existing setting Bus Frz/Reset** (Mux Ext / Mux Tracks / All Tracks): the freeze part now overlaps with Ext Frz. Propose how to combine them, for example: Bus Frz/Reset keeps deciding which tracks a received freeze *can* reach, and Ext Frz / Ext Frz2 switch it off per track; or Bus Frz/Reset becomes reset only. Report before changing it.
- **Freeze Mux Clk:** if the Mux clock itself stops during a freeze, a Mux track with that freeze source off would stop too. Report how the code handles this and propose how such a track keeps advancing (e.g. it uses the background count that Jump Ahead already keeps).
- With Jump Ahead: tracks that didn't freeze simply keep their position; nothing to jump.
- Mux Ext tracks: the enables apply the same way.
- Show the four settings compactly, e.g. one row each, or one row with four toggles: `Frz: I M E E2`.

## 3. NORST on the Pattern page

At the bottom of the Pattern page the function keys show **LATCH**, **SYNC** and **SNAP**. Add **NORST** on a free function key.

- Works like LATCH and SYNC: **hold NORST while selecting a pattern**, and that change happens **without a Mux reset**: no internal reset (tracks keep their positions), no reset note on the Mux out, no RST OUT pulse.
- It combines with LATCH and SYNC (e.g. hold LATCH + NORST, select patterns, release: the latched change happens without reset).
- The pattern note and the Hermod+ program change are still sent. (A Hermod+ set to RESTART will still restart its sequence; that's on the Hermod+ side.)
- Receiving units get the pattern note but no reset note, so they also change without reset. They don't add their own reset (no-echo rule).
- When Pat Chg Reset is Off, NORST changes nothing.
- Song slot changes: not affected.
- Report which function key is free and whether the Pattern page has room for a fourth label. Not stored (it's a held key).

## 4. RAM and storage

RAM left: **408 B** main, **176 B** CCM. Expected cost: Frz2 note + Frz2 Send (2 B) and 4 bits per track (4 B). Report the real cost, including any runtime state for FRZ2 receive (it may need its own held-note and loop-length state, like Freeze and Repeat). If it doesn't fit, say what you'd free.

Project version 60. Older projects: Frz2 Send = Clk Stop Keys, Frz2 note = 16, Repeat note = 48 (if it was 16), all track enables On.

## 5. Work order

1. **Report only, no edits:** the readings and proposals asked for in sections 1-3, RAM, conflicts with shortcuts, notes and CCs, anything unclear. Wait for my answers.
2. Storage (version 60) and the settings pages: Frz2 note, Frz2 Send, the four track enables. Build, tests, commit.
3. FRZ2 send, receive, mirror. Build, tests, commit.
4. Per-track enables in the engine. Build, tests, commit.
5. NORST. Build, tests, commit.
6. Build the STM32 release, report memory, update `doc/PROJECT_STATUS.md` (notes table, shortcuts, settings), push `my-changes`.

## 6. Tests

- Frz2 Send = Clk Stop Keys, Freeze CLK OUT = Stop: Shift + Page + T3 sends loop note 26, then Freeze (15) on and Frz2 (16) on in the same tick, and both offs on release.
- Same with Freeze CLK OUT = Run: sends Freeze (15) as now, no Frz2.
- Beat Repeat (Shift + Page + S2): sends Repeat (48) only, never Frz2, in every Frz2 Send mode except All Keys (then Repeat + Frz2).
- Receiving track with Ext Frz on and Ext Frz2 on: one freeze, ends when both notes are off. Ext Frz off, Ext Frz2 on: freezes only on the stutter-key freezes.
- A version-59 project with Repeat = 16 loads with Repeat = 48 and Frz2 = 16; the Conflicts row is clear.
- Frz2 Send = Off: no Frz2 is ever sent.
- Receiving unit, track 1 Ext Frz2 on, track 2 Ext Frz2 off: Frz2 freezes track 1 only; track 2 keeps playing.
- Track with Int Frz off: ignores the Freeze sequence, still follows key combos. Same for each of the four enables.
- Freeze Mux Clk on, Mux track with Int Frz off: keeps advancing during a Freeze-sequence freeze.
- Chain A -> B -> C: Frz2 from A reaches C through B's mirror, once.
- NORST held while selecting a pattern: pattern changes, tracks keep position, no reset note, no RST OUT pulse; pattern note and Hermod+ program change still sent. Without NORST: reset as now.
- LATCH + NORST: latched change without reset.
- A version-59 project loads with all enables on, Frz2 Send = Clk Stop Keys, Frz2 note 16, Repeat note 48.
