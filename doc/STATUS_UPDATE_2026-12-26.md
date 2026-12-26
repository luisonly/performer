# Status update: 2026-12-26

What changed since the last update (2026-12-23). The full picture, with all settings, shortcuts and earlier features, is in `PROJECT_STATUS.md`.

## Where we are

- Everything in `PATTERN_SYNC_SPEC.md` and `FRZ2_NORST_SPEC.md` is implemented and pushed to `my-changes` on https://github.com/luisonly/performer.
- All six simulator test suites pass, and both firmware versions build.
- **Not tried on hardware yet**, and the new menu rows and the NORST label haven't been looked at on a screen.
- Project files are now version 60. Older firmware won't load them properly.

## What's new

| Feature | What it does | Default |
|---|---|---|
| Pattern In | Mux notes 32-47 select patterns 1-16 on all tracks, in every clock mode | On (MIDI) |
| Pattern out | The unit sends its own pattern changes as notes, also while stopped | On while Mux MIDI Out is on |
| Hermod+ Pat Out | Sends a Program Change at every pattern change | Off, channel 16 |
| Pat Chg Reset | A pattern change restarts all tracks at step 1, and sends a reset note and a RST OUT pulse | On |
| Freeze for all tracks | The unit's own freezes, stutter and Beat Repeat also act on tracks on their own clock | Always on |
| Bus Frz/Reset | Sets which tracks a received freeze or reset reaches | All Tracks |
| Freeze Return | Jump Ahead: a track lands where it would be without the freeze. Resume: it continues from where it stopped | Jump Ahead (older projects: Resume) |
| Ext Mux In | Existing setting, new default | On |
| Frz2 (note 16) | A second freeze note, sent together with Freeze or Repeat for freezes made with keys. Receiving tracks can follow it separately | Sent for live stutter and hold encoder while they stop CLK OUT (Frz2 Send: Clk Stop Keys) |
| Repeat note | Moved from note 16 to note 48, also in older projects that use 16 | 48 |
| Int Frz, Manual Frz, Ext Frz, Ext Frz2 | Four switches per track: which freezes hold it | All on |
| NORST | Hold F4 on the Pattern page while selecting a pattern: it changes without a reset | - |
| MOD(Pitch) | New display name for MOD, `MOD(P)` where space is short | - |

New shortcuts: **Page + S16** on the Clock Speed page (Pat Chg Reset), **Page + S15** on the Freeze page (Freeze Return), **F4** held on the Pattern page (NORST). The four freeze switches are on the Track page, the other settings on the Mux MIDI page.

## Behaviour to know about

- `Mux Ext` tracks ignore the unit's own freezes and follow only the received notes.
- The four freeze switches only affect the track's own playback. A freeze still stops CLK OUT and goes out over MIDI.
- With Frz2 Send on All Keys, Beat Repeat sends Repeat and Frz2. CLK OUT keeps running on the receiving units.
- Update every unit in a chain together: older firmware ignores note 48 and reads Frz2 as Repeat.
- If an older project uses note 16 or 48 for loop or pattern notes, Frz2 or Repeat takes that note over. The Conflicts row shows it.
- Received pattern changes and resets are passed on only when the unit is mirroring, so two units connected both ways don't keep triggering each other.
- Pattern notes that arrive while a snapshot is active are ignored.
- Arp and Stochastic tracks hold their note during loops of 2-8 steps instead of replaying them.
- On a track on its own clock, a step with a negative gate offset can sound early once when a freeze starts.

## Memory

| | Left before the build fails |
|---|---|
| Main RAM | 408 bytes (unchanged) |
| CCM RAM | 176 bytes (was 208) |

## Next steps

1. Back up the SD card, then install `build/stm32/release/src/apps/sequencer/UPDATE.DAT`.
2. Test on hardware:
   - pattern changes while playing
   - a chain of two or three units
   - whether pattern 1 selects SE1 on the Hermod+ (if it's off by one, that's a one-line fix)
   - stutter and Beat Repeat with the four freeze switches, on one unit and in a chain
   - NORST, alone and with LATCH or SYNC
   - the new rows on the Mux MIDI and Track pages
3. Free some RAM before the next larger feature.
