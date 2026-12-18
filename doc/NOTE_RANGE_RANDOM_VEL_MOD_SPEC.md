# Range Note Randomizer, and VEL / MOD Curves on Note Tracks — Feature Spec

Addendum to the earlier specs in `docs/`.
Base: mebitek fork, branch `my-changes`, with the earlier specs implemented.
Target: real PER|FORMER hardware.

Two independent parts. Implement and commit them separately: part 1 first, then part 2.

---

## 1. Range note randomizer

### 1.1 What it is
A new note randomizer for Note tracks, built as a copy of the existing note randomizer (the Random generator, or whatever this fork calls it), with two extra settings:

| Setting | Range | Default |
|---|---|---|
| Base Note | the track's full note range | C0 (MIDI note 12 in the naming where note 13 is C#0) |
| Note Spread | 1 to 48 | 12 |

- **Base Note** is the lowest note it can pick.
- **Note Spread** is how many semitones it includes, counting the base note. Base C0 with spread 3 picks only C0, C#0 and D0.
- Every chosen note is in `Base Note` … `Base Note + Spread − 1`.

Keep the existing randomizer's other options (seed, smoothing, bias, etc.) if they exist, and keep the original randomizer unchanged next to the new one. Name the new one **Range Random**, or whatever fits the generator list's naming.

### 1.2 Rules
- It changes only step notes. Gates, gate parameters, Gate Freeze and other step layers are untouched.
- It applies to the selected steps, or all steps if none are selected, the same way the existing randomizer does.
- **Scales**: the spread counts **semitones**. If the track's scale is chromatic, that's direct. If the track uses another scale, check how step notes are stored (scale degrees vs semitones) and report it before implementing. Options to report:
  - (a) pick chromatic semitones and store them as the nearest note the scale allows
  - (b) pick only notes that are in the scale, within the semitone window

### 1.3 Storage
The generator's settings behave like the existing randomizer's settings. If those are saved, save these too, with a version bump. If they're not saved, these aren't either.

---

## 2. VEL and MOD curves on Note tracks

### 2.1 What it is
Each **Note track** gets two extra curve sequences, **VEL** and **MOD**. Copy them from the Curve track mode: same per-step shapes, min/max, edit pages and curve randomizer/generator options.

- They output **only via MIDI**. They never drive CV outputs.
- **VEL** sets the MIDI velocity of the notes this track plays.
- **MOD** sends a MIDI CC, with its number set per track.

### 2.2 Navigating
- On a Note track's step edit page, **pressing the selected track's button again** cycles through:
  1. the normal note step page
  2. **VEL** curve page
  3. **MOD** curve page
  4. back to the note step page
- If "pressing on the channel number" means a different control, use that and report the name. Check that this press doesn't already have a function on the note page; if it does, report before replacing it.
- Show **VEL** or **MOD** clearly in the page header.
- Leaving the track and coming back returns to the normal note step page.

### 2.3 Timing
- VEL and MOD use the **note track's own playhead**: step N of VEL and MOD is evaluated while note step N plays. They have no separate length, divisor or run mode; they follow the note track's, including Mux clock, Mux Div and freeze. When the note track is frozen, VEL and MOD hold too, like a Curve track under freeze.
- If copying the Curve track logic makes a separate playhead much simpler, report it before doing that.

### 2.4 VEL
- The curve's output maps to MIDI velocity **1–127**. Never 0, since note-on velocity 0 means note-off in MIDI.
- The velocity sent with each note-on is the VEL curve's value at that moment.
- Default for every step: a flat value of 100.

### 2.5 MOD
- The curve's output maps to CC value **0–127**.
- The CC number comes from a new track setting, **Midi CC**, placed **directly below Mux Div** in the track settings. Range 0–127, default **1** (mod wheel).
- Send the CC only when its value changes, and at most about every 5 ms, so MIDI isn't flooded.
- Default for every step: a flat value of 0.

### 2.6 MIDI Output menu
In the existing MIDI Output page:
- **Velocity source**: add options **VEL Track 1 … VEL Track 8**. When selected, note velocities on that output come from that Note track's VEL curve.
- **CC source**: add options **MOD Track 1 … MOD Track 8**. When selected, that output sends that track's MOD curve, using the **CC number from that track's Midi CC setting**. The output entry's own CC number field is hidden or ignored for these sources.
- Only Note tracks have VEL and MOD. If a non-Note track is selected as a source, show it as unavailable or send nothing; report which.
- The user wrote "1–7". This spec uses all 8 tracks. If there's a reason track 8 must be excluded, report it.

### 2.7 Randomizing
The same curve randomizer/generator options the Curve track mode has are available on the VEL and MOD pages, acting on those curves only.

### 2.8 Storage and memory — check first
- VEL and MOD steps are stored **per pattern**, like the note sequence they belong to.
- This could take a lot of memory: 8 tracks × 16 patterns × 2 curves × 64 steps × the size of a curve step. Before implementing, **calculate the extra RAM this needs on the STM32, and the project file size, and report it**, with what's free now.
- If it doesn't fit comfortably, report options before choosing, e.g.:
  - (a) a smaller step format for VEL/MOD (only shape + min + max)
  - (b) fewer VEL/MOD steps than note steps
  - (c) VEL/MOD stored per track instead of per pattern
- New track setting **Midi CC**: stored with the track settings.
- Project file version bump. Older projects load with VEL flat at 100, MOD flat at 0, Midi CC = 1, and MIDI Output sources unchanged.

---

## 3. Work order for Claude Code
1. Read the code and report back, without editing:
   - how the note randomizer works and how step notes relate to scales (part 1)
   - how Curve tracks store and play curves; how the MIDI Output page picks velocity and CC sources (part 2)
   - what the selected-track button does on the note page now (part 2)
   - the memory calculation from section 2.8
2. Implement part 1, build the simulator (`cd build/sim/debug && make -j4`), commit.
3. Wait for approval of the memory plan, then implement part 2 in steps, building and committing after each:
   storage → playback/MIDI → MIDI Output menu → pages and navigation → randomizer.
4. Build the STM32 release and report flash/RAM usage.

## 4. Test scenarios
- Range Random, base C0, spread 3, all steps: every note is C0, C#0 or D0; several runs give different patterns; gates unchanged.
- Base C2, spread 1: every note is C2.
- Range Random on selected steps only: other steps keep their notes.
- Original randomizer still works as before.
- Note track: press its track button again → VEL page; again → MOD page; again → note page.
- VEL curve ramp from 1 to 127 over 16 steps, MIDI output velocity source = VEL Track 1: the MIDI monitor shows velocities climbing, never 0.
- MOD curve sine, track Midi CC = 74, output CC source = MOD Track 1: the monitor shows CC 74 moving, no repeated identical values, not flooding.
- Track under freeze: VEL and MOD hold.
- VEL and MOD never appear on CV outputs.
- Curve randomizer on the VEL page changes only VEL.
- Old project: notes play at velocity 100, no MOD CC sent unless an output is set to MOD.
