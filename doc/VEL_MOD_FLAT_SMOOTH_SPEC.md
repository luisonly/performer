# VEL/MOD: Flat shape instead of Square, and Smooth

Spec for Claude Code. Read `doc/PROJECT_STATUS.md` first. This changes the VEL/MOD curves from `doc/VEL_MOD_SHAPES_DIV_SPEC.md` (commits `e7769a02`, `c90e95ea`).

Work order: **step 1 only** (report, no edits), then wait for my answers.

## 1. Replace Square with Flat

The current VEL/MOD **Square** shape is wrong. I want the shape that is the **first option in the Curve track's shape list**: a straight, flat line that holds the step's value for the whole step.

- Find that shape on the Curve track step page. `Curve::Type` names don't match the function table order, so go by **table position 0** as the Curve page shows it, and confirm which one it is in your report.
- Flat: the output equals the step's value from the start to the end of the step. It doesn't change inside the step.
- It replaces Square in the same place in the shape list, so it stays the first VEL/MOD shape. Name it the way the Curve page names it, or **Flat** if that name is unclear. Draw it with the same icon the Curve page uses.
- Check every place that uses Square: VEL/MOD step pages, SD Random options shape lists, the shape conversion of older projects, tests. All of them become Flat.
- **Older projects** (version 57 and earlier): steps saved as Square load as Flat. Keep the step values as they are.
- The other four shapes (Saw Down, Saw Up, Double Saw, Triangle) don't change.

## 2. Smooth

Add a **Smooth** setting to each VEL and MOD curve, which makes value changes glide instead of jump.

- The Curve track already has a smoothing setting. **Find it and reuse the same code, units, range and display**, so both behave the same. Say in your report what it is, its range and units, and how it works (slew per ms, per tick, relative to step length, etc.).
- If it can't be shared as-is, use the closest thing: range 0 to 100, 0 = off (jumps, like now), higher = slower glide.
- Separate values for VEL and MOD on each of tracks 1-4.
- Place: on the VEL/MOD page next to Length and Mux Div (Page + S10 / S12). Suggest a free step button (Page + S11 or S13?) and check it doesn't clash with section 5 of the status file.
- **Default: 0 (off)** for new projects and for older projects, so nothing sounds different until I turn it on.

### How it behaves

- Smoothing works on the curve output before it becomes a MIDI CC (MOD) or a velocity (VEL).
- **MOD:** the CC glides. Send a new CC only when the smoothed value changes, and no faster than the Curve track updates its output (or about every 1-2 ms at most) so MIDI isn't flooded.
- **VEL:** velocity is read at each note on, so it takes the smoothed value at that moment.
- **Freeze, loops, stutter, Beat Repeat:** smoothing keeps running toward whatever value the curve is holding or looping.
- **Pattern change:** smoothing continues from the current value, no jump to the new pattern's first value (unless Smooth is 0).
- **Mux Ext tracks and MuxSlave:** same behaviour, no special case.
- **Stop:** reset the smoothed value to the curve's current value, so the next Start doesn't glide in from an old value.

## 3. Storage and RAM

RAM is almost full (544 B main, 248 B CCM). In step 1, report the cost of both options before writing anything:

- **A. Per pattern** (like Length and Mux Div): 4 tracks x 2 curves x 17 patterns = about 136 B, plus the runtime state.
- **B. Per track, not per pattern:** 8 B, plus the runtime state.
- **Runtime state:** the current smoothed value for 8 curves. Keep it as small as possible (8 or 16 bit if the Curve track allows).

If neither fits, say what you'd free and how much, and I'll choose. New project version: **58**.

## 4. Work order

1. **Report only, no edits:** which shape is position 0 on the Curve page; where Square is used; how the Curve track smoothing works and whether it can be shared; RAM cost of A and B; suggested button; any conflicts. Wait for my answers.
2. Flat shape replacing Square, including older-project loading and SD Random. Build, tests, commit.
3. Smooth setting, storage (version 58), page and button. Build, tests, commit.
4. Smooth in the engine for VEL and MOD, with the freeze, pattern-change and stop behaviour above. Build, tests, commit.
5. Build the STM32 release, report memory, and update `doc/PROJECT_STATUS.md`.

## 5. Tests

- A Flat step holds one value for its whole length (check several values, including 0 and the maximum).
- A version-57 project with Square steps loads them as Flat with the same values.
- SD Random with only Flat selected makes only Flat steps.
- Smooth 0: output identical to before.
- Smooth on: MOD CC goes from low to high in several steps, not one jump; with Flat steps it settles at the step value.
- VEL with Smooth on: velocities at note on follow the smoothed value.
- Freeze and a loop of 2 with Smooth on: CC keeps gliding toward the held / looped values, no jumps.
- Pattern change with Smooth on: no jump. Stop then Start: no glide from the old value.
- CC rate: with Smooth on, no more CC messages than the limit above.
