# SD Random — Feature Spec

Addendum to the earlier specs in `docs/`.
Base: mebitek fork, branch `my-changes`, with the earlier specs implemented, including VEL/MOD on tracks 1–4 (`NOTE_RANGE_RANDOM_VEL_MOD_SPEC.md`, as built: 64 steps × 2 bytes, 16 shapes, 64 levels).
Target: real PER|FORMER hardware.

## 1. What it is

A new page, **SD Random**, that randomizes several tracks at once with one action. The user first picks which tracks it affects.

- **Tracks 1–4 (Note tracks):** randomize **gates**, the **VEL** curve and the **MOD** curve. **Notes are never changed.**
- **Tracks 5–8 (Curve tracks):** randomize each step's **shape, min and max**.
- A track that isn't the expected type is skipped: tracks 1–4 must be Note tracks, tracks 5–8 must be Curve tracks.
- Every run uses a new random seed, and every track gets a different result.

## 2. Opening the page

- Open it with **Page + S7**: hold Page and press **step button 7**.
- This is different from the Mux pages, which use **track buttons**: Clock Speed is **Page + T6**, Freeze is **Page + T7**. Those stay as they are.
- Check what Page + S7 does now in this fork. If it already has a function, report it before replacing it.
- If the earlier specs or code describe the Mux page shortcuts as "Page + 6 / Page + 7" without saying track or step buttons, confirm they're bound to the track buttons, and report if anything is bound ambiguously.

## 3. Page layout and track selection

- Show the 8 tracks with their type and whether each is selected, e.g. `1 NOTE [x]`, `5 CURVE [ ]`, `6 NOTE  --` (wrong type, will be skipped).
- **Track buttons T1–T8 toggle selection.** The track LEDs show which are selected.
- Wrong-type tracks can't be selected. Show them as unavailable.
- Default when the page opens: **no tracks selected**, so nothing can be randomized by accident. Remember the last selection while the unit stays on; it doesn't need saving to the project.
- F-keys:
  - **ALL**: select all available tracks
  - **NONE**: clear the selection
  - **GO**: run it

## 4. Running it

- **GO** opens a confirmation, using the firmware's existing confirmation page if there is one: e.g. *"Randomize tracks 1, 3, 5?"*. The encoder press confirms; any other button cancels.
- If no tracks are selected, GO does nothing and shows *"No tracks selected"*.
- On confirm:
  - Pick a new random **base seed**, e.g. from the system tick counter or the hardware random number generator.
  - Give each track its own seed derived from it (e.g. base seed + track number, run through a hash), so no two tracks come out the same.
  - Randomize each selected track (section 5).
  - Show *"Randomized, seed XXXX"* briefly.

### Scope
- Only the **pattern each selected track is currently editing**, not all 16 patterns.
- Only the steps in each track's **active range** (first step to last step).
- Nothing else changes: lengths, divisors, run modes, Gate Freeze values, gate offset, gate probability, retrigger, track settings, Mux settings.

## 5. What gets randomized

### Tracks 1–4, Note tracks
- **Gates**: each step on or off. Use the same logic and defaults as the firmware's existing gate randomizer. If it has a density/probability setting, show it on the SD Random page and use it. Report what it does.
- **VEL curve**: each step's shape (from the 16 VEL/MOD shapes), min and max, using the existing curve randomizer logic. Make sure min ≤ max, and VEL never goes below 1.
- **MOD curve**: the same, range 0–127.
- **Notes: never touched.**

### Tracks 5–8, Curve tracks
- Each step's **shape, min and max**, using the existing curve randomizer logic, with min ≤ max.
- Shape variation, gates and the other curve step parameters are left alone, unless the existing curve randomizer always changes them together. If so, report it.

## 6. Undo

Randomizing is destructive. Before changing anything, check whether the firmware's existing **snapshot** feature (SNAP / REVERT / COMMIT on the Pattern page) can serve as undo:
- If SD Random can take a snapshot automatically just before randomizing, then **REVERT** undoes it. Check that the snapshot covers every affected track, including VEL/MOD on tracks 1–4.
- Report whether this works. If it does, implement it and mention *"REVERT to undo"* in the confirmation message.
- Don't add a separate undo buffer without asking: RAM is tight.

## 7. Storage
- No project file change. The selection, seed and undo state are live only.
- The randomized step data saves normally with the project.

## 8. Work order for Claude Code
1. Read the code and report back, without editing:
   - what Page + S7 does now, and confirm the Mux pages use Page + T6 / Page + T7
   - the existing gate and curve randomizers and their settings
   - the confirmation page
   - whether the snapshot can act as undo
   - where to get a random seed on hardware and in the simulator
2. If Page + S7 already has a function, wait for the user to confirm before replacing it.
3. Implement the page, then the randomizing, then undo. Build the simulator (`cd build/sim/debug && make -j4`) and commit after each.
4. Build the STM32 release and report flash/RAM/CCM from the map file. Check that nothing overflows, given the earlier CCM crash.

## 9. Test scenarios
- Page + S7 opens SD Random; Page + T6 still opens Clock Speed; Page + T7 still opens Freeze.
- Open SD Random: nothing selected; GO shows "No tracks selected".
- Select tracks 1 and 5, GO, confirm: track 1's gates, VEL and MOD change and its notes stay exactly the same; track 5's shapes/min/max change; tracks 2–4 and 6–8 are untouched.
- Select 1–4, GO twice: each run gives different results, and the four tracks differ from each other.
- Cancel at the confirmation: nothing changes.
- A Curve track in slot 2: shown as unavailable, can't be selected.
- A Note track in slot 6: unavailable.
- Steps outside the active range: unchanged.
- Other patterns: unchanged.
- Gate Freeze, gate probability, gate offset: unchanged.
- REVERT after a run (if implemented): everything is back as it was, including VEL/MOD.
- VEL never below 1; min ≤ max on every randomized step.
