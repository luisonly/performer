# Freeze Return per track

Spec for Claude Code. Read `doc/PROJECT_STATUS.md` first. Decisions I make after your report override this spec.

Work order: **step 1 only** (report, no edits), then wait for my answers.

## 1. What changes

**Freeze Return** (Jump Ahead / Resume) is today one setting for the whole project, on the Freeze page (Page + S15). Make it a setting **per track**.

- New setting on the **Track page**, next to Int Frz / Manual Frz / Ext Frz / Ext Frz2: **Frz Return: Jump Ahead / Resume**.
- Applies to every freeze that reaches the track: Freeze sequence, CV, key combos (stutter, Beat Repeat, hold encoder), received Freeze / Repeat / Frz2, Octa Freeze.
- Applies to every Clock Source: Mux, Mux Ext, Track.
- The track's **VEL / MOD(Pitch)** playheads follow their track's setting.
- **Linked tracks** use the setting of the track they link to, like the freeze switches. MIDI/CV tracks have no setting.
- MuxSlave: same, per track.

## 2. The old global setting

- Remove the stored global Freeze Return.
- **Page + S15 on the Freeze page** becomes **Frz Return All**: it shows the value and sets **all tracks** at once (handy for live use). If the tracks differ, show `Mixed`. It isn't stored itself; it only writes the per-track values.
- Update section 5 of the status file.

## 3. Defaults

- **New projects:** every track Jump Ahead.
- **Older projects (version 60 and earlier):** every track gets the project's old global value (versions 59-60: whatever was saved; before 59: Resume, as now). So older projects sound exactly as before.

## 4. Storage and RAM

- One bit per track; pack it with the four freeze switches if there's room (likely 0-1 byte in total, and the global byte goes away).
- Report the real RAM cost before editing. RAM left: 408 B main, 176 B CCM.
- New project version: **61**.

## 5. Work order

1. **Report only, no edits:** where Freeze Return is read today, the RAM cost, how linked tracks are handled, anything unclear. Wait for my answers.
2. Storage (version 61), Track page row, Frz Return All on Page + S15, engine reading the per-track value. Build, tests, commit.
3. Build the STM32 release, report memory, update `doc/PROJECT_STATUS.md`, push `my-changes`.

## 6. Tests

- Track 1 Jump Ahead, track 2 Resume, both on Clock Source Track: a 3-step freeze; track 1 lands 3 steps on, track 2 continues from where it froze.
- Same with one Mux track and one Mux Ext track (Freeze Mux Clk off).
- A received Frz2 on a Track-clocked track with Jump Ahead lands where it would have been.
- VEL / MOD(Pitch) follow their track's setting.
- Frz Return All set to Resume: all tracks Resume. Tracks set differently: shows Mixed.
- Linked track follows the track it links to.
- A version-60 project saved with Jump Ahead loads with all tracks Jump Ahead; a version-58 project loads with all tracks Resume.
