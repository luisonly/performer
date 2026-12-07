# Manual Freeze Button — Feature Spec

Addendum to `MUX_SECTION_SPEC.md`, `MUX_MIDI_SYNC_SPEC.md` and `GATE_FREEZE_SPEC.md`.
Base: mebitek fork, branch `my-changes`, with those specs implemented.
Target: real PER|FORMER hardware.

## 1. What it is

A momentary performance freeze. While the **Clock Speed** page (Page + 6) or the **Freeze** page (Page + 7) is on screen, **pressing and holding the encoder button** forces freeze active. Releasing the button ends it.

"The encoder button" means pushing down the main encoder, the one used to select/confirm. If the code shows that button is called something else, use that one and report the name.

## 2. Behaviour

- **Press**: freeze becomes active immediately, on the next engine tick.
- **Hold**: freeze stays active the whole time, whatever the Freeze sequencer, its probabilities or any CV route say.
- **Release**: control returns to the normal freeze sources (Freeze sequencer + CV route from `GATE_FREEZE_SPEC.md` part 6). If one of those is active at that moment, freeze simply stays on.

It's an override in the same way as a CV-forced freeze:
- It ignores Freeze probability.
- It combines with the other sources with OR: freeze is active if the Freeze sequencer says so, **or** a CV route is above threshold, **or** the button is held.
- It's a normal freeze everywhere else:
  - Tracks following the Mux hold, with their per-step **Gate Freeze** values applying.
  - **Freeze Mux Clk** holds the Clock Speed sequencer, if that setting is on.
  - The master sends the **freeze note** on and off over MIDI, so slaves follow it.
- In **MUXSLAVE** mode the local Mux Section is bypassed, so the button does nothing on a slave. Report if it's easy to make it work there too (forcing freeze on top of the received note); don't implement that without asking.

## 3. When the button does this, and when it doesn't

- Only on the Clock Speed and Freeze **step pages**, with no step button held.
- **Not** while a step button is held. That combination keeps its existing use (e.g. holding a Freeze step and turning the encoder sets probability).
- **Not** inside a settings menu, context menu or list on those pages, where the encoder press already selects or confirms. Those keep working as they do now.
- Check what an encoder press currently does on these two pages. If it already has a function in the step view, report it before replacing it.
- If the user switches page while holding the button, the freeze ends at that moment, so it can't get stuck on.
- Transport stop also ends it.

## 4. Feedback

- While the button is held, show a clear indication on screen, e.g. **"FREEZE"** in the header, or invert it. Use whatever fits the existing UI.
- The Freeze page's playing-step indication should show freeze as active, so it's clear the button is overriding the sequence.

## 5. Storage

Nothing is saved. It's a live control only, so no project file change.

## 6. Work order for Claude Code
1. Read how the encoder press is handled on the Clock Speed and Freeze pages, and where the combined freeze state is computed. Report back without editing.
2. Implement, build the simulator (`cd build/sim/debug && make -j4`), commit.
3. Build the STM32 release and report size.

## 7. Test scenarios
- Freeze sequencer all off, on the Freeze page: hold the encoder → tracks freeze, gates keep retriggering, freeze note goes out on MIDI. Release → tracks continue.
- Same on the Clock Speed page.
- On any other page: encoder press behaves as before.
- Hold a Freeze step button and press/turn the encoder: probability editing works as before, no manual freeze.
- In a settings menu on these pages: encoder press confirms as before.
- Hold the encoder, then switch page while still holding: freeze ends.
- Hold the encoder while the Freeze sequencer is also on a frozen step, then release: freeze stays on until that step ends.
- Freeze Mux Clk on: holding the encoder also holds the Clock Speed sequencer.
- MUXSLAVE unit: the encoder press does nothing new.
