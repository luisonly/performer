# Mux MIDI Sync — Feature Spec (addendum to MUX_SECTION_SPEC.md)

Base: mebitek fork with the Mux Section already implemented, branch `my-changes`.
Target: real PER|FORMER hardware.

## 1. Goal

A master PER|FORMER broadcasts its Mux Section as three MIDI control notes, so a second PER|FORMER (and any other device that can respond to notes) follows the same clock speed, freeze and reset.

| Control | Default note | Behaviour |
|---|---|---|
| Clock | C#0 | Short note on/off on every Mux clock pulse |
| Reset | D0 | Short note on/off when the Mux reset measure fires |
| Freeze | D#0 | Note on when freeze turns on, held until note off when freeze turns off |

Default MIDI channel: **14**, shared by all three notes.

Note numbering: store MIDI note numbers and display them with the octave convention the firmware already uses for note names. Report which note numbers C#0, D0 and D#0 map to. Both units run the same firmware, so they will agree, but an external synth may label octaves differently.

## 2. New Mux reset measure

- Add a **Reset Measure** setting to the Mux Section itself, separate from the per-sequence reset measures of the Clock Speed and Freeze sequencers.
- Range: Off, 1–128 bars, counted in bars of the master tempo, the same way track reset measures work. Default: Off.
- When it fires, every track that follows the Mux goes back to its first step. Free tracks are unaffected.
- Also reset the Clock Speed and Freeze sequencers to their first steps at the same moment, so the pattern lines up again.

## 3. Sending (master side)

- **Mux MIDI Out**: On/Off, default **Off**, so channel 14 isn't flooded unless wanted.
- **Out Port**: MIDI / USB / Both, default MIDI.
- **Clock pulse**: one pulse per Mux clock interval with Mux Div = 1, i.e. every `ClockSpeedValue × 8` engine ticks (section 5.2 of the main spec). Each pulse is a note on at velocity 127, then a note off halfway through the interval. That keeps every note off before the next note on, even at value 1 (1/96).
- **Reset**: note on at velocity 127 when the reset measure fires, sent **before** the clock pulse on the same tick. Note off after the same half-interval.
- **Freeze**: note on (velocity 127) when the freeze state goes off→on, note off when it goes on→off.
- **Transport stop**: if Freeze is held, send its note off. Also send note off for any clock or reset note still sounding.
- Sending works in any sync mode where this unit runs the Mux Section itself (Master and normal Slave). It does not echo in MUXSLAVE mode.

## 4. New sync mode: MUXSLAVE (receiving side)

Add **MUXSLAVE** to the existing clock/sync source options. It starts as a copy of Slave mode, with these changes:

- **MIDI Clock (0xF8) is ignored.**
- **MIDI Start/Stop/Continue are still honoured** for transport, as in Slave mode.
- **The local Mux Section is bypassed.** Its Clock Speed and Freeze sequencers don't run and don't affect the tracks.
- **Mux-following tracks are driven by the received notes**, on the configured input channel and note numbers:
  - **Clock note on** = one Mux pulse. A track advances every `Mux Div` pulses, so the per-track multiplier still works.
  - **Reset note on**: every Mux-following track goes back to its first step. The next clock pulse plays step 1.
  - **Freeze note on** → freeze active. **Freeze note off** → freeze released. While active, tracks behave exactly as in section 5.4 of the main spec: position holds, CV holds, and the held step's gate retriggers on every received clock pulse, honouring its length, probability and retrigger.
- **Gate length** in this mode is measured against the time between the last two received clock pulses, since the slave can't know the next interval in advance.
- **Free tracks** keep running from the local tempo, between received Start and Stop.
- **Safety**: on transport stop, or if no clock note arrives for 2 seconds, release freeze and send note off on all gates, so nothing hangs.

## 5. Settings menu

Add a **Mux MIDI** page, with the same Page + number shortcut style as the Mux pages; **Page + 8** if it's free, otherwise report what is free. It has two groups.

**Send**
- Mux MIDI Out: Off/On
- Out Port: MIDI / USB / Both
- Out Channel: 1–16 (default 14)
- Clock Note (default C#0)
- Reset Note (default D0)
- Freeze Note (default D#0)

**Receive**
- In Port: MIDI / USB / Both (default MIDI)
- In Channel: 1–16 (default 14)
- Clock Note (default C#0)
- Reset Note (default D0)
- Freeze Note (default D#0)

The Mux Reset Measure from section 2 lives on the Clock Speed sequencer's settings or this page, whichever fits the existing UI better.

Storage: these settings are stored **per project**, not per pattern. The MUXSLAVE option goes wherever the existing sync mode is stored. The project file version bumps again, and older projects load with Mux MIDI Out Off and the defaults above.

Conflict check: if a received control note's channel overlaps a track's MIDI input routing (MIDI/CV tracks, MIDI learn), report it. Don't silently swallow notes the user wants elsewhere.

## 6. Work order for Claude Code
1. Read how the existing sync modes (Master/Slave) and MIDI input/output routing work, and check which Page + number shortcuts are free. Report a plan. **Do not edit yet.**
2. Model: settings, sync mode option, project version bump.
3. Sending side.
4. MUXSLAVE receiving side.
5. UI page.
6. Build and test in the simulator, then build STM32 release and report the size.
7. Small commits on `my-changes`.

## 7. Test scenarios
- Master with Mux MIDI Out On, MIDI monitor on channel 14: C#0 pulses follow Clock Speed changes; D#0 holds exactly while freeze is on; D0 fires on the reset measure.
- Second unit in MUXSLAVE wired to the first: its Mux tracks step in time with the master; freeze holds CV while gates keep retriggering; reset puts both units on step 1 together.
- Mux Div 2 on a slave track → half speed relative to the received pulses.
- Unplug the cable while a freeze note is held → after 2 s, the slave releases freeze and no gate stays stuck.
- Stop transport on the master while freeze is on → the slave gets the freeze note off.
- Change the channel and notes in the menu on both units → still in sync.
- Load an older project → Mux MIDI Out Off, sync mode unchanged.
