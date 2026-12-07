# Octa Freeze (MIDI CC48 in/out) — Feature Spec

Addendum to the earlier Mux specs (`MUX_SECTION_SPEC.md`, `MUX_MIDI_SYNC_SPEC.md`, `GATE_FREEZE_SPEC.md`, `MANUAL_FREEZE_SPEC.md`, `MUX_CLOCK_OUTPUT_SPEC.md`).
Base: mebitek fork, branch `my-changes`, with those specs implemented.
Target: real PER|FORMER hardware.

## 1. What it is

Freeze control to and from an Elektron Octatrack using **MIDI CC 48** (the Octatrack crossfader):

- **Octa Freeze In**: incoming CC48 above a threshold forces freeze active.
- **Octa Freeze Out**: when the engine goes into freeze, send CC48 with a set value.

## 2. Settings

Add these to the existing **Mux MIDI** settings page, as their own group:

| Setting | Range | Default |
|---|---|---|
| Octa Freeze In | Off / On | Off |
| Octa Freeze In Port | MIDI / USB / Both | MIDI |
| Octa Freeze In Ch | 1–16 | 11 |
| Octa Freeze Threshold | 1–127 | 64 |
| Octa Freeze Out | Off / On | Off |
| Octa Freeze Out Port | MIDI / USB / Both | MIDI |
| Octa Freeze Out Ch | 1–16 | 11 |
| Octa Freeze Out Value | 1–127 | 127 |
| Octa Freeze Out Release | Off / 0–127 | 0 |

The CC number is fixed at **48**. Show it as a label on the page, not as a setting.

Channel 11 is the Octatrack's usual default auto channel, where it sends the crossfader. The user may change it.

**Octa Freeze Out Release** was not in the original request. It's the CC48 value sent when freeze **ends**, so the Octatrack crossfader can return to where it was. `Off` means nothing is sent when freeze ends. Confirm the default with the user if unsure.

Storage: per project, with the other Mux MIDI settings. Project file version bump; older projects load with the defaults above (both Off).

## 3. Octa Freeze In

When **Octa Freeze In = On**:
- Listen for **CC 48** on the selected **In Ch**, on the selected **In Port**.
- CC value **≥ Threshold** → Octa freeze **active**.
- CC value **< Threshold** → Octa freeze **inactive**.
- The state holds between messages: it only changes when a new CC48 arrives.

It's another freeze source, combined with the others by OR, as an override in the same way as the CV route and the encoder button:
- It ignores Freeze probability.
- Freeze is active if the Freeze sequencer, a CV route, the encoder button **or** Octa Freeze In says so.
- It's a normal freeze everywhere else: tracks hold, Gate Freeze per step applies, Freeze Mux Clk holds the Clock Speed sequencer, CLK OUT goes silent, and the Mux MIDI freeze note goes out to slaves.

Release safety: when transport stops, or Octa Freeze In is switched Off, the Octa freeze state is cleared.

MUXSLAVE mode: the local Mux Section is bypassed, so Octa Freeze In does nothing on a slave. The slave follows the master's freeze note. Report if adding it on the slave is easy; don't add it without asking.

These CC48 messages are consumed for this function only. Since MIDI recording is disabled (`GATE_FREEZE_SPEC.md` part 3), nothing should record them. If a MIDI/CV track or another route also listens to CC48 on the same channel, report the overlap.

## 4. Octa Freeze Out

When **Octa Freeze Out = On**:
- When the engine's combined freeze state goes **off → on**, send **CC 48 = Out Value** on the selected **Out Ch** and **Out Port**.
- When it goes **on → off**, send **CC 48 = Out Release** (unless Release is `Off`).
- Send only on changes, not on every tick.
- On transport stop while frozen, send the Release value too (unless `Off`), so the Octatrack isn't left at the freeze value.

"Engine freeze state" means the combined result from all sources: Freeze sequencer, CV route, encoder button and Octa Freeze In. On a MUXSLAVE unit, it's the received freeze note. So a slave can also drive its own Octatrack.

### Feedback loop protection
If In and Out use the same port and channel, and the Octatrack (or a MIDI thru) sends CC48 back, the unit could trigger itself. So:
- If the current freeze was started **only** by Octa Freeze In, don't send Octa Freeze Out for it.
- Ignore incoming CC48 for about 50 ms after sending one.
- If In and Out are both On with the same port and channel, show a short warning on the settings page.

Report what you implement for this.

## 5. Work order for Claude Code
1. Read how the Mux MIDI page, MIDI input dispatch, the combined freeze state and MIDI output work. Report back without editing.
2. Implement the settings and storage, then Octa Freeze In, then Octa Freeze Out. Build the simulator (`cd build/sim/debug && make -j4`) and commit after each.
3. Build the STM32 release and report size.

## 6. Test scenarios
Use a MIDI monitor or the Octatrack itself.
- Octa Freeze In On, ch 11, threshold 64: send CC48 = 100 → freeze on; CC48 = 30 → freeze off; CC48 = 64 → on; CC48 = 63 → off.
- Move the Octatrack crossfader slowly past the middle: freeze switches cleanly at the threshold.
- Octa freeze while the Freeze sequencer is on a frozen step: freeze stays on until both have released.
- Octa Freeze Out On, value 127, release 0: Freeze sequencer step freezes → CC48 127 out; freeze ends → CC48 0 out. Only one message each.
- Release set to Off: nothing is sent when freeze ends.
- CV freeze and encoder freeze also send Octa Freeze Out.
- In and Out both On on the same port/channel, triggered by the Octatrack: no loop, no repeated messages, warning shown.
- Transport stop while frozen: release value sent; Octa freeze state cleared.
- MUXSLAVE unit with Octa Freeze Out On: sends CC48 when the master's freeze note arrives.
- Old project: both Off, defaults as in section 2.
