// Mux Section engine scenarios (doc/mux section spec.md, section 10).
// Runs the complete sequencer in the headless simulator and observes the track engines' outputs per engine tick.

#include "UnitTest.h"

#include "apps/sequencer/SequencerApp.h"
#include "apps/sequencer/ui/Key.h"

#include "sim/Simulator.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <vector>

namespace {

// 1/16 at 192 PPQN
constexpr uint32_t Sixteenth = 48;

// records MIDI output of the sequencer, with the engine tick it was sent on
struct MidiRecorder : public sim::TargetOutputHandler {
    struct Event {
        uint32_t tick;
        int port; // 0 = MIDI, 1 = USB
        MidiMessage message;
    };

    std::function<uint32_t()> currentTick;
    std::vector<Event> events;

    void writeMidiOutput(sim::MidiEvent event) override {
        if (event.kind == sim::MidiEvent::Message) {
            events.push_back({ currentTick(), event.port, event.message });
        }
    }

    // ticks of note on / off of a note on a channel and port
    std::vector<uint32_t> ticks(bool on, int note, int channel = 14, int port = 0) const {
        std::vector<uint32_t> result;
        for (const auto &e : events) {
            if (e.port == port && e.message.channel() == channel && e.message.note() == note &&
                (on ? (e.message.isNoteOn() && e.message.velocity() > 0) : (e.message.isNoteOff() || (e.message.isNoteOn() && e.message.velocity() == 0)))) {
                result.push_back(e.tick);
            }
        }
        return result;
    }

    size_t noteMessages() const {
        size_t count = 0;
        for (const auto &e : events) {
            if (e.message.isNoteOn() || e.message.isNoteOff()) ++count;
        }
        return count;
    }
};

// records CLK OUT (pin 0) / RST OUT (pin 1) edges with the engine tick they were written on, in write order
struct DioRecorder : public sim::TargetOutputHandler {
    struct Edge {
        uint32_t tick;
        int pin;
        bool value;
    };

    std::function<uint32_t()> currentTick;
    std::vector<Edge> edges;
    bool last[2] = { false, false };

    void writeDigitalOutput(int pin, bool value) override {
        if (pin >= 0 && pin < 2 && value != last[pin]) {
            last[pin] = value;
            edges.push_back({ currentTick(), pin, value });
        }
    }

    std::vector<uint32_t> ticks(int pin, bool value) const {
        std::vector<uint32_t> result;
        for (const auto &e : edges) {
            if (e.pin == pin && e.value == value) {
                result.push_back(e.tick);
            }
        }
        return result;
    }

    // index of the first edge of a pin / value on a tick, -1 if none
    int index(int pin, bool value, uint32_t tick) const {
        for (size_t i = 0; i < edges.size(); ++i) {
            if (edges[i].pin == pin && edges[i].value == value && edges[i].tick == tick) {
                return int(i);
            }
        }
        return -1;
    }
};

struct Harness {
    std::unique_ptr<SequencerApp> app;
    std::unique_ptr<sim::Simulator> simulator;
    MidiRecorder midi;
    DioRecorder dio;

    Harness() {
        simulator.reset(new sim::Simulator({
            .create = [this] () { app.reset(new SequencerApp()); },
            .destroy = [this] () { app.reset(); },
            .update = [this] () { app->update(); }
        }));
        // let the startup sequence (which loads/initializes the project) finish,
        // then do a warm-up run (the very first clock start after boot can be one tick late)
        simulator->wait(5000);
        run(10, [] (uint32_t) {});

        midi.currentTick = [this] () { return engine().tick(); };
        simulator->registerTargetOutputObserver(&midi);
        dio.currentTick = [this] () { return engine().tick(); };
        simulator->registerTargetOutputObserver(&dio);
    }

    Project &project() { return app->model.project(); }
    Engine &engine() { return app->engine; }
    TrackEngine &trackEngine(int track) { return app->engine.trackEngine(track); }

    // the cases written before Freeze Return existed expect tracks to resume where the freeze started
    void clearProject() {
        project().clear();
        project().setFreezeReturnAll(false);
    }

    // every track: note track, 16 steps, all gates on, quarter length (a gate never touches the next step), note = step index
    void setupNoteTracks(int pattern = 0) {
        for (int t = 0; t < CONFIG_TRACK_COUNT; ++t) {
            auto &sequence = project().noteSequence(t, pattern);
            sequence.clear();
            sequence.setLastStep(15);
            for (int s = 0; s < CONFIG_STEP_COUNT; ++s) {
                auto &step = sequence.step(s);
                step.setGate(true);
                step.setLength(NoteSequence::Length::Range / 4);
                step.setNote(s);
            }
        }
    }

    // restart the clock and run until the given engine tick, calling observer once for every engine tick
    void run(uint32_t untilTick, std::function<void(uint32_t)> observer) {
        engine().clockStop();
        simulator->wait(10);
        engine().clockStart();

        // the engine reports the previous run's last tick until the start has been processed,
        // so only start observing once tick 0 of the new run is seen
        bool started = false;
        uint32_t lastTick = 0;
        for (int ms = 0; ms < 60000; ++ms) {
            simulator->wait(1);
            if (!engine().state().running()) {
                continue;
            }
            uint32_t tick = engine().tick();
            if (!started) {
                if (tick != 0) {
                    continue;
                }
                started = true;
            } else if (tick == lastTick) {
                continue;
            }
            lastTick = tick;
            observer(tick);
            if (tick >= untilTick) {
                break;
            }
        }

        engine().clockStop();
        simulator->wait(10);
    }

    // MuxSlave run: transport started by a MIDI start, the recorded master MIDI output (its notes) is fed to the
    // MIDI input as soon as the local tick reaches the tick it was sent on. Real-time messages are not fed:
    // they are sent from the clock interrupt and recorded with a stale tick (MIDI clock being ignored is tested
    // separately).
    // feedUntil limits feeding (e.g. to simulate an unplugged cable), stopAtEnd sends a MIDI stop at the end.
    void runSlave(const std::vector<MidiRecorder::Event> &feed, uint32_t untilTick, std::function<void(uint32_t)> observer,
                  uint32_t feedUntil = 0xffffffff, bool stopAtEnd = true, int maxMs = 60000) {
        simulator->sendMidi(0, MidiMessage(MidiMessage::Stop));
        simulator->wait(10);
        simulator->sendMidi(0, MidiMessage(MidiMessage::Start));

        std::vector<MidiRecorder::Event> notes;
        for (const auto &e : feed) {
            if (!e.message.isRealTimeMessage()) {
                notes.push_back(e);
            }
        }

        size_t next = 0;
        bool started = false;
        uint32_t lastTick = 0;
        for (int ms = 0; ms < maxMs; ++ms) {
            simulator->wait(1);
            if (!engine().state().running()) {
                continue;
            }
            uint32_t tick = engine().tick();
            if (!started) {
                if (tick != 0) {
                    continue;
                }
                started = true;
            }
            while (next < notes.size() && notes[next].tick <= tick && notes[next].tick <= feedUntil) {
                const auto &e = notes[next++];
                simulator->sendMidi(e.port, e.message);
            }
            if (tick == lastTick && tick != 0) {
                continue;
            }
            lastTick = tick;
            observer(tick);
            if (tick >= untilTick) {
                break;
            }
        }

        if (stopAtEnd) {
            simulator->sendMidi(0, MidiMessage(MidiMessage::Stop));
            simulator->wait(10);
        }
    }
};

// the firmware supports a single app instance per process (e.g. one file system volume),
// so all cases share one simulator; each case clears the project and each run restarts the clock at tick 0
Harness &harness() {
    static Harness h;
    return h;
}

// records the ticks of gate rising edges of a track
struct GateRecorder {
    GateRecorder(int track) : track(track) {}

    int track;
    bool last = false;
    std::vector<uint32_t> rises;

    void observe(Harness &h, uint32_t tick) {
        bool gate = h.trackEngine(track).gateOutput(0);
        if (gate && !last) {
            rises.push_back(tick);
        }
        last = gate;
    }
};

std::vector<uint32_t> intervals(const std::vector<uint32_t> &ticks) {
    std::vector<uint32_t> result;
    for (size_t i = 1; i < ticks.size(); ++i) {
        result.push_back(ticks[i] - ticks[i - 1]);
    }
    return result;
}

} // namespace

// records the sequence of steps a note track plays (a new entry when its current step changes, or is retriggered
// by a new step event): (tick, step)
struct StepTrace {
    StepTrace(int track) : track(track) {}

    int track;
    int last = -2;
    std::vector<uint32_t> ticks;
    std::vector<int> steps;

    void observe(Harness &h, uint32_t tick) {
        int step = h.trackEngine(track).as<NoteTrackEngine>().currentStep();
        if (step >= 0 && step != last) {
            ticks.push_back(tick);
            steps.push_back(step);
        }
        last = step;
    }
};

// MIDI notes of the default mux control notes: C#0, D0, D#0
constexpr int ClockNote = 13;
constexpr int ResetNote = 14;
constexpr int FreezeNote = 15;

// clear project, all tracks note tracks, mux midi out enabled, recorder cleared
Harness &midiHarness() {
    Harness &h = harness();
    h.clearProject();
    h.setupNoteTracks();
    h.project().muxSection().midi().setSendEnabled(true);
    h.simulator->wait(10);
    h.midi.events.clear();
    return h;
}

UNIT_TEST("MuxEngine") {

    CASE("all tracks mux, clock 6, mux div 1 -> 1/16") {
        Harness &h = harness();
        h.clearProject();
        h.setupNoteTracks();

        std::vector<GateRecorder> recorders;
        for (int t = 0; t < CONFIG_TRACK_COUNT; ++t) {
            recorders.emplace_back(t);
        }
        h.run(Sixteenth * 10, [&] (uint32_t tick) {
            for (auto &r : recorders) r.observe(h, tick);
        });

        for (auto &r : recorders) {
            expectTrue(r.rises.size() >= 10);
            expectEqual(r.rises[0], 0u);
            for (auto i : intervals(r.rises)) {
                expectEqual(i, Sixteenth);
            }
        }
    }

    CASE("clock speed alternating 6/12 changes rate immediately") {
        Harness &h = harness();
        h.clearProject();
        h.setupNoteTracks();

        // clock speed sequencer steps every 1/4 (48 = 1/4 at 48 PPQN): 6, 12, 6, 12, ...
        auto &clock = h.project().muxSection().clockSequence(0);
        clock.setDivisor(48);
        clock.setLastStep(1);
        clock.setStep(0, 6);
        clock.setStep(1, 12);

        GateRecorder r { 0 };
        h.run(700, [&] (uint32_t tick) { r.observe(h, tick); });

        // value changes at 192 (-> 12) and 384 (-> 6) and 576 (-> 12); the running counter is compared
        // against the new interval at once, so a step is never delayed to a master boundary
        std::vector<uint32_t> expected = { 0, 48, 96, 144, 240, 336, 384, 432, 480, 528, 624 };
        expectTrue(r.rises.size() >= expected.size());
        for (size_t i = 0; i < expected.size() && i < r.rises.size(); ++i) {
            expectEqual(r.rises[i], expected[i]);
        }
    }

    CASE("mux div 2 runs at half speed") {
        Harness &h = harness();
        h.clearProject();
        h.setupNoteTracks();
        h.project().track(1).setMuxDiv(2);

        GateRecorder r0 { 0 }, r1 { 1 };
        h.run(Sixteenth * 12, [&] (uint32_t tick) { r0.observe(h, tick); r1.observe(h, tick); });

        expectTrue(r1.rises.size() >= 5);
        for (auto i : intervals(r0.rises)) expectEqual(i, Sixteenth);
        for (auto i : intervals(r1.rises)) expectEqual(i, 2 * Sixteenth);
    }

    CASE("freeze holds note position and cv, retriggers gate, then resumes") {
        Harness &h = harness();
        h.clearProject();
        h.setupNoteTracks();
        // freeze sequencer steps every 1/16 (default): steps 2 and 3 frozen -> ticks 96..191
        auto &freeze = h.project().muxSection().freezeSequence(0);
        freeze.setStep(2, true);
        freeze.setStep(3, true);

        GateRecorder r { 0 };
        std::vector<int> steps;
        std::vector<float> cvs;
        h.run(Sixteenth * 7, [&] (uint32_t tick) {
            size_t before = r.rises.size();
            r.observe(h, tick);
            if (r.rises.size() != before) {
                const auto &e = h.trackEngine(0).as<NoteTrackEngine>();
                steps.push_back(e.currentStep());
                cvs.push_back(e.cvOutput(0));
            }
        });

        // gate keeps firing every interval during the freeze
        std::vector<uint32_t> expectedRises = { 0, 48, 96, 144, 192, 240 };
        std::vector<int> expectedSteps = { 0, 1, 1, 1, 2, 3 };
        expectTrue(r.rises.size() >= expectedRises.size());
        for (size_t i = 0; i < expectedRises.size() && i < r.rises.size(); ++i) {
            expectEqual(r.rises[i], expectedRises[i]);
            expectEqual(steps[i], expectedSteps[i]);
        }
        // cv holds during the freeze and changes once it continues
        expectTrue(cvs.size() >= 5);
        expectEqual(cvs[2], cvs[1]);
        expectEqual(cvs[3], cvs[1]);
        expectTrue(cvs[4] != cvs[1]);
    }

    CASE("curve track output holds flat during freeze") {
        Harness &h = harness();
        h.clearProject();
        h.project().setTrackMode(2, Track::TrackMode::Curve);
        h.simulator->wait(10);
        auto &sequence = h.project().curveSequence(2, 0);
        sequence.setLastStep(15);
        for (int s = 0; s < CONFIG_STEP_COUNT; ++s) {
            sequence.step(s).setShape(Curve::RampUp);
        }
        auto &freeze = h.project().muxSection().freezeSequence(0);
        freeze.setStep(2, true);
        freeze.setStep(3, true);

        std::vector<float> before, during;
        h.run(Sixteenth * 5, [&] (uint32_t tick) {
            float cv = h.trackEngine(2).cvOutput(0);
            if (tick >= 50 && tick < 90) before.push_back(cv);
            if (tick >= 97 && tick < 190) during.push_back(cv);
        });

        expectTrue(!before.empty() && !during.empty());
        // ramping before the freeze
        expectTrue(before.back() > before.front());
        // flat during the freeze
        for (float cv : during) {
            expectEqual(cv, during.front());
        }
    }

    CASE("track on its own clock ignores the clock speed but freezes too (resume)") {
        Harness &h = harness();
        h.clearProject();
        h.setupNoteTracks();
        h.project().track(3).setClockSource(Track::ClockSource::Track);
        auto &clock = h.project().muxSection().clockSequence(0);
        for (int s = 0; s < CONFIG_STEP_COUNT; ++s) {
            clock.setStep(s, 12);
        }
        auto &freeze = h.project().muxSection().freezeSequence(0);
        freeze.setStep(2, true);
        freeze.setStep(3, true);

        GateRecorder r0 { 0 }, r3 { 3 };
        std::vector<int> steps3;
        h.run(Sixteenth * 8, [&] (uint32_t tick) {
            size_t before = r3.rises.size();
            r0.observe(h, tick);
            r3.observe(h, tick);
            if (r3.rises.size() != before) {
                steps3.push_back(h.trackEngine(3).as<NoteTrackEngine>().currentStep());
            }
        });

        // own divisor (1/16): one step every 48 ticks, the gate is retriggered during the freeze on steps 3 and 4
        expectTrue(r3.rises.size() >= 6);
        for (auto i : intervals(r3.rises)) expectEqual(i, Sixteenth);
        std::vector<int> expected3 = { 0, 1, 1, 1, 2, 3 };
        for (size_t i = 0; i < expected3.size(); ++i) expectEqual(steps3[i], expected3[i]);
        // the mux following track runs at 1/8
        for (auto i : intervals(r0.rises)) expectEqual(i, 2 * Sixteenth);
    }

    CASE("mux section follows track 1's pattern") {
        Harness &h = harness();
        h.clearProject();
        h.setupNoteTracks(0);
        h.setupNoteTracks(1);
        auto &clock1 = h.project().muxSection().clockSequence(1);
        for (int s = 0; s < CONFIG_STEP_COUNT; ++s) {
            clock1.setStep(s, 12);
        }
        // only track 1 changes pattern; track 2 stays on pattern 0 but follows the mux
        h.project().playState().selectTrackPattern(0, 1);
        h.simulator->wait(10);
        expectEqual(h.engine().muxEngine().pattern(), 1);
        expectEqual(h.engine().muxEngine().clockValue(), 12);

        GateRecorder r1 { 1 };
        h.run(Sixteenth * 8, [&] (uint32_t tick) { r1.observe(h, tick); });
        expectTrue(r1.rises.size() >= 3);
        for (auto i : intervals(r1.rises)) expectEqual(i, 2 * Sixteenth);
    }

    CASE("freeze stays on for the whole run while every freeze step is on") {
        for (int lastStep : { 15, 63 }) {
            Harness &h = harness();
            h.clearProject();
            h.setupNoteTracks();
            auto &freeze = h.project().muxSection().freezeSequence(0);
            freeze.setLastStep(lastStep);
            for (int s = 0; s < CONFIG_STEP_COUNT; ++s) freeze.setStep(s, true);
            h.simulator->wait(10);

            // more than one full pass of the freeze sequence (default divisor 1/16)
            uint32_t until = (lastStep + 1) * Sixteenth + 4 * Sixteenth;
            std::vector<uint32_t> released;
            std::vector<int> releasedStep;
            h.run(until, [&] (uint32_t tick) {
                if (!h.engine().muxEngine().frozen()) {
                    released.push_back(tick);
                    releasedStep.push_back(h.engine().muxEngine().freezeStep());
                }
            });
            if (!released.empty()) {
                printf("lastStep %d: freeze off at tick %u (step %d), %zu ticks off in total\n",
                    lastStep, released[0], releasedStep[0], released.size());
            }
            expectEqual(released.size(), size_t(0));
        }
    }

    //----------------------------------------
    // Freeze probability (doc/GATE_FREEZE_SPEC.md, 2)
    //----------------------------------------

    // single freeze step looping at 1/16: returns, per freeze step, whether it froze. Fails if the freeze
    // state changes inside a step (the roll must hold for the whole step).
    auto freezeRolls = [] (Harness &h, int probability, int steps, bool stepOn = true) {
        h.clearProject();
        h.setupNoteTracks();
        auto &freeze = h.project().muxSection().freezeSequence(0);
        freeze.setLastStep(0);
        freeze.setStep(0, stepOn);
        freeze.setProbability(0, probability);
        h.simulator->wait(10);

        std::vector<bool> rolls;
        bool stable = true;
        h.run(uint32_t(steps) * Sixteenth - 1, [&] (uint32_t tick) {
            bool frozen = h.engine().muxEngine().frozen();
            if (tick % Sixteenth == 0) {
                rolls.push_back(frozen);
            } else if (!rolls.empty() && frozen != rolls.back()) {
                stable = false;
            }
        });
        expectTrue(stable);
        return rolls;
    };

    CASE("freeze probability 100% always freezes, step off never freezes") {
        Harness &h = harness();
        auto rolls = freezeRolls(h, MuxFreezeSequence::Probability::Max, 64);
        expectEqual(rolls.size(), size_t(64));
        for (bool r : rolls) expectTrue(r);

        rolls = freezeRolls(h, MuxFreezeSequence::Probability::Max, 64, false);
        for (bool r : rolls) expectFalse(r);
    }

    CASE("freeze probability 50%: about half the passes freeze, the roll holds for the whole step") {
        Harness &h = harness();
        // 7 = 8 of 16 rolls, shown as 46.7% (same scale as gate probability)
        auto rolls = freezeRolls(h, 7, 400);
        size_t frozen = std::count(rolls.begin(), rolls.end(), true);
        printf("freeze probability 7: %zu of %zu steps frozen\n", frozen, rolls.size());
        expectTrue(frozen > rolls.size() * 35 / 100 && frozen < rolls.size() * 65 / 100);
    }

    CASE("freeze probability 0 still freezes about 1 in 16 (copies gate probability)") {
        Harness &h = harness();
        auto rolls = freezeRolls(h, 0, 400);
        size_t frozen = std::count(rolls.begin(), rolls.end(), true);
        printf("freeze probability 0: %zu of %zu steps frozen\n", frozen, rolls.size());
        expectTrue(frozen > 0 && frozen < rolls.size() * 15 / 100);
    }

    //----------------------------------------
    // Freeze Mux Clk (doc/GATE_FREEZE_SPEC.md, 5)
    //----------------------------------------

    // (tick, clock speed step) whenever the clock speed sequence's step changes or is restarted
    struct ClockTrace {
        int last = -2;
        std::vector<std::pair<uint32_t, int>> changes;
        void observe(Harness &h, uint32_t tick) {
            int step = h.engine().muxEngine().clockStep();
            if (step != last) {
                changes.push_back({ tick, step });
            }
            last = step;
        }
    };

    CASE("freeze mux clk: off keeps stepping during freeze, on holds the step and resumes at its next boundary") {
        for (bool on : { false, true }) {
            Harness &h = harness();
            h.clearProject();
            h.setupNoteTracks();
            // clock speed: 1/4 steps alternating 6 / 12
            auto &clock = h.project().muxSection().clockSequence(0);
            clock.setDivisor(48);
            clock.setLastStep(1);
            clock.setStep(0, 6);
            clock.setStep(1, 12);
            clock.setFreezeMuxClk(on);
            // freeze: 1/4 steps, frozen on steps 1 and 2 (ticks 192 - 575)
            auto &freeze = h.project().muxSection().freezeSequence(0);
            freeze.setDivisor(48);
            freeze.setLastStep(3);
            freeze.setStep(1, true);
            freeze.setStep(2, true);
            h.simulator->wait(10);

            ClockTrace trace;
            std::vector<int> values;
            h.run(1000, [&] (uint32_t tick) {
                trace.observe(h, tick);
                if (tick == 200 || tick == 400 || tick == 580) values.push_back(h.engine().muxEngine().clockValue());
            });

            std::vector<std::pair<uint32_t, int>> expected = on ?
                std::vector<std::pair<uint32_t, int>> { { 0, 0 }, { 576, 1 }, { 768, 0 } } : // frozen again from 960 (freeze pattern repeats every 768)
                std::vector<std::pair<uint32_t, int>> { { 0, 0 }, { 192, 1 }, { 384, 0 }, { 576, 1 }, { 768, 0 }, { 960, 1 } };
            expectEqual(trace.changes.size(), expected.size());
            for (size_t i = 0; i < expected.size() && i < trace.changes.size(); ++i) {
                expectEqual(trace.changes[i].first, expected[i].first);
                expectEqual(trace.changes[i].second, expected[i].second);
            }
            // mux pulse rate: held at 6 while frozen (on), alternating (off)
            expectEqual(values.size(), size_t(3));
            if (values.size() == 3) {
                expectEqual(values[0], on ? 6 : 12);
                expectEqual(values[1], 6);
                expectEqual(values[2], 12);
            }
        }
    }

    CASE("freeze mux clk: a freeze step that lost its probability roll does not hold the clock speed sequence") {
        Harness &h = harness();
        h.clearProject();
        h.setupNoteTracks();
        auto &clock = h.project().muxSection().clockSequence(0);
        clock.setDivisor(12);
        clock.setLastStep(63);
        clock.setFreezeMuxClk(true);
        auto &freeze = h.project().muxSection().freezeSequence(0);
        freeze.setDivisor(12);
        freeze.setLastStep(0);
        freeze.setStep(0, true);
        freeze.setProbability(0, 7);
        h.simulator->wait(10);

        int lastStep = -1;
        int advanced = 0, held = 0, wrong = 0;
        h.run(Sixteenth * 200, [&] (uint32_t tick) {
            int step = h.engine().muxEngine().clockStep();
            if (tick > 0 && tick % Sixteenth == 0) {
                bool frozen = h.engine().muxEngine().frozen();
                bool moved = step != lastStep;
                if (moved == frozen) ++wrong;
                if (moved) ++advanced; else ++held;
            }
            lastStep = step;
        });
        printf("freeze mux clk with 50%% freeze: %d advanced, %d held\n", advanced, held);
        expectEqual(wrong, 0);
        expectTrue(advanced > 40 && held > 40);
    }

    CASE("freeze mux clk: the mux reset measure resets the clock speed sequence while frozen") {
        for (bool on : { false, true }) {
            Harness &h = harness();
            h.clearProject();
            h.setupNoteTracks();
            h.project().muxSection().setResetMeasure(1);
            auto &clock = h.project().muxSection().clockSequence(0);
            clock.setDivisor(48);
            clock.setLastStep(15);
            clock.setFreezeMuxClk(on);
            // freeze 1/4 steps: on, off, on, on -> frozen at the mux reset (tick 768, freeze restarts on step 0)
            auto &freeze = h.project().muxSection().freezeSequence(0);
            freeze.setDivisor(48);
            freeze.setLastStep(3);
            freeze.setStep(0, true);
            freeze.setStep(2, true);
            freeze.setStep(3, true);
            h.simulator->wait(10);

            ClockTrace trace;
            bool frozenAtReset = false;
            h.run(1000, [&] (uint32_t tick) {
                trace.observe(h, tick);
                if (tick == 768) frozenAtReset = h.engine().muxEngine().frozen();
            });
            expectTrue(frozenAtReset);

            std::vector<std::pair<uint32_t, int>> expected = on ?
                std::vector<std::pair<uint32_t, int>> { { 0, 0 }, { 192, 1 }, { 768, 0 }, { 960, 1 } } :
                std::vector<std::pair<uint32_t, int>> { { 0, 0 }, { 192, 1 }, { 384, 2 }, { 576, 3 }, { 768, 0 }, { 960, 1 } };
            expectEqual(trace.changes.size(), expected.size());
            for (size_t i = 0; i < expected.size() && i < trace.changes.size(); ++i) {
                expectEqual(trace.changes[i].first, expected[i].first);
                expectEqual(trace.changes[i].second, expected[i].second);
            }
        }
    }

    //----------------------------------------
    // CV routing targets (doc/GATE_FREEZE_SPEC.md, 6)
    //----------------------------------------

    // route from CV In (cvIn 0-3) 0..5 V to a mux target
    auto muxRoute = [] (Harness &h, int routeIndex, Routing::Target target, int cvIn) -> Routing::Route & {
        auto &route = h.project().routing().route(routeIndex);
        route.clear();
        route.setTarget(target);
        route.setSource(Routing::Source(int(Routing::Source::CvIn1) + cvIn));
        route.cvSource().setRange(Types::VoltageRange::Unipolar5V);
        return route;
    };
    auto setCv = [] (Harness &h, int cvIn, float volts) {
        h.simulator->setAdc(cvIn, volts);
        h.simulator->wait(20);
    };
    auto resetCv = [] (Harness &h) {
        for (int i = 0; i < 4; ++i) h.simulator->setAdc(i, 0.f);
        h.clearProject();
        h.simulator->wait(20);
    };

    CASE("CV -> Mux Clock: sweep speeds up from 1/4 to 1/32, linear in rate") {
        Harness &h = harness();
        h.clearProject();
        h.setupNoteTracks();
        muxRoute(h, 0, Routing::Target::MuxClock, 0);

        setCv(h, 0, 0.f);
        expectEqual(h.engine().muxEngine().clockValue(), 24);
        setCv(h, 0, 5.f);
        expectEqual(h.engine().muxEngine().clockValue(), 3);
        setCv(h, 0, 2.5f);
        printf("cv in 1 at 2.5 V reads %.3f V, clock value %d\n", h.engine().cvInput().channel(0), h.engine().muxEngine().clockValue());
        expectEqual(h.engine().muxEngine().clockValue(), 5);

        int last = 1000;
        bool monotonic = true;
        for (int i = 0; i <= 50; ++i) {
            setCv(h, 0, i * 0.1f);
            int value = h.engine().muxEngine().clockValue();
            if (value > last) monotonic = false;
            last = value;
        }
        expectTrue(monotonic);
        expectEqual(last, 3);

        // the tracks follow the cv rate: 1/32 = 24 ticks
        GateRecorder r { 0 };
        h.run(400, [&] (uint32_t tick) { r.observe(h, tick); });
        expectTrue(r.rises.size() >= 10);
        for (auto i : intervals(r.rises)) expectEqual(i, 24u);

        resetCv(h);
    }

    CASE("CV -> Mux Clock: a steady CV on the edge between two values does not flicker") {
        Harness &h = harness();
        h.clearProject();
        h.setupNoteTracks();
        muxRoute(h, 0, Routing::Target::MuxClock, 0);

        // rate 17.45 = clock value 5.5, the rounding edge between 5 and 6 (+-3 mV noise)
        float edge = 5.f * (96.f / 5.5f - 4.f) / 28.f;
        setCv(h, 0, edge);
        int first = h.engine().muxEngine().clockValue();
        expectTrue(first == 5 || first == 6);
        int changes = 0;
        for (int i = 0; i < 200; ++i) {
            h.simulator->setAdc(0, edge + ((i % 2) ? 0.003f : -0.003f));
            h.simulator->wait(2);
            if (h.engine().muxEngine().clockValue() != first) ++changes;
        }
        expectEqual(changes, 0);
        // a real move gets through
        setCv(h, 0, edge + 0.3f);
        expectEqual(h.engine().muxEngine().clockValue(), 5);
        setCv(h, 0, edge - 0.3f);
        expectEqual(h.engine().muxEngine().clockValue(), 6);

        resetCv(h);
    }

    CASE("CV -> Mux Clock: deleting the route returns to the clock speed sequence, in phase") {
        Harness &h = harness();
        h.clearProject();
        h.setupNoteTracks();
        auto &clock = h.project().muxSection().clockSequence(0);
        clock.setDivisor(48);
        clock.setLastStep(1);
        clock.setStep(0, 6);
        clock.setStep(1, 12);
        muxRoute(h, 0, Routing::Target::MuxClock, 0);
        setCv(h, 0, 5.f);

        std::vector<std::pair<uint32_t, int>> samples;
        h.run(1000, [&] (uint32_t tick) {
            if (tick == 300 || tick == 650 || tick == 800) {
                samples.push_back({ tick, h.engine().muxEngine().clockValue() });
            }
            if (tick == 500) {
                h.project().routing().route(0).clear();
            }
        });
        expectEqual(samples.size(), size_t(3));
        if (samples.size() == 3) {
            expectEqual(samples[0].second, 3);     // routed
            expectEqual(samples[1].second, 12);    // tick 650: clock speed step 1 (576 - 767)
            expectEqual(samples[2].second, 6);     // tick 800: step 0 again
        }

        resetCv(h);
    }

    CASE("CV -> Mux Clock: the lowest numbered route wins") {
        Harness &h = harness();
        h.clearProject();
        h.setupNoteTracks();
        muxRoute(h, 3, Routing::Target::MuxClock, 0);
        muxRoute(h, 5, Routing::Target::MuxClock, 1);
        setCv(h, 0, 0.f);
        setCv(h, 1, 5.f);
        expectEqual(h.engine().muxEngine().clockValue(), 24);
        h.project().routing().route(3).clear();
        h.simulator->wait(20);
        expectEqual(h.engine().muxEngine().clockValue(), 3);

        resetCv(h);
    }

    CASE("CV -> Mux Freeze: freezes exactly while high, freeze note goes out, tracks hold, freeze mux clk holds") {
        Harness &h = midiHarness();
        auto &clock = h.project().muxSection().clockSequence(0);
        clock.setDivisor(12);
        clock.setLastStep(15);
        clock.setFreezeMuxClk(true);
        muxRoute(h, 0, Routing::Target::MuxFreeze, 1);
        setCv(h, 1, 0.f);
        h.midi.events.clear();

        std::vector<uint32_t> rises, falls;
        bool last = false;
        int trackStepAt250 = -1, trackStepAt390 = -1, clockStepAt250 = -1, clockStepAt390 = -1;
        h.run(600, [&] (uint32_t tick) {
            if (tick == 200) h.simulator->setAdc(1, 3.f);
            if (tick == 400) h.simulator->setAdc(1, 0.f);
            bool frozen = h.engine().muxEngine().frozen();
            if (frozen && !last) rises.push_back(tick);
            if (!frozen && last) falls.push_back(tick);
            last = frozen;
            if (tick == 250) {
                trackStepAt250 = h.trackEngine(0).as<NoteTrackEngine>().currentStep();
                clockStepAt250 = h.engine().muxEngine().clockStep();
            }
            if (tick == 390) {
                trackStepAt390 = h.trackEngine(0).as<NoteTrackEngine>().currentStep();
                clockStepAt390 = h.engine().muxEngine().clockStep();
            }
        });

        expectEqual(rises.size(), size_t(1));
        expectEqual(falls.size(), size_t(1));
        if (rises.size() == 1 && falls.size() == 1) {
            expectTrue(rises[0] >= 200 && rises[0] <= 203);
            expectTrue(falls[0] >= 400 && falls[0] <= 403);
            auto ons = h.midi.ticks(true, FreezeNote);
            auto offs = h.midi.ticks(false, FreezeNote);
            expectEqual(ons.size(), size_t(1));
            expectEqual(offs.size(), size_t(1));
            if (ons.size() == 1 && offs.size() == 1) {
                expectEqual(ons[0], rises[0]);
                expectEqual(offs[0], falls[0]);
            }
        }
        expectTrue(trackStepAt250 >= 0);
        expectEqual(trackStepAt390, trackStepAt250);
        expectEqual(clockStepAt390, clockStepAt250);

        resetCv(h);
    }

    CASE("CV -> Mux Freeze: adds to the freeze sequence, ignores a lost probability roll, threshold hysteresis") {
        Harness &h = harness();
        h.clearProject();
        h.setupNoteTracks();
        auto &freeze = h.project().muxSection().freezeSequence(0);
        freeze.setStep(2, true); // 1/16 steps: frozen 96 - 143
        auto &route = muxRoute(h, 0, Routing::Target::MuxFreeze, 1);
        setCv(h, 1, 0.f);

        std::vector<bool> samples;
        h.run(400, [&] (uint32_t tick) {
            if (tick == 300) h.simulator->setAdc(1, 2.f);
            if (tick == 100 || tick == 200 || tick == 350) samples.push_back(h.engine().muxEngine().frozen());
        });
        expectEqual(samples.size(), size_t(3));
        if (samples.size() == 3) {
            expectTrue(samples[0]);   // freeze sequence
            expectFalse(samples[1]);  // neither
            expectTrue(samples[2]);   // cv
        }

        // a freeze step that loses its roll most of the time: the cv still freezes on every tick
        for (int s = 0; s < CONFIG_STEP_COUNT; ++s) {
            freeze.setStep(s, true);
            freeze.setProbability(s, 0);
        }
        setCv(h, 1, 2.f);
        int notFrozen = 0;
        h.run(800, [&] (uint32_t) { if (!h.engine().muxEngine().frozen()) ++notFrozen; });
        expectEqual(notFrozen, 0);
        freeze.clearSteps();

        // threshold 1.0 V, off again below 0.9 V
        expectTrue(std::abs(Routing::muxFreezeThreshold(route.min()) - 1.f) < 0.001f);
        setCv(h, 1, 0.8f);
        expectFalse(h.engine().muxEngine().routeFreeze());
        setCv(h, 1, 1.1f);
        expectTrue(h.engine().muxEngine().routeFreeze());
        setCv(h, 1, 0.95f);
        expectTrue(h.engine().muxEngine().routeFreeze());
        setCv(h, 1, 0.8f);
        expectFalse(h.engine().muxEngine().routeFreeze());

        // several freeze routes: frozen while any is above its threshold
        muxRoute(h, 4, Routing::Target::MuxFreeze, 2);
        setCv(h, 2, 3.f);
        expectTrue(h.engine().muxEngine().frozen());
        setCv(h, 2, 0.f);
        expectFalse(h.engine().muxEngine().frozen());

        resetCv(h);
    }

    CASE("CV mux routes do nothing in MuxSlave") {
        Harness &h = harness();
        h.clearProject();
        h.setupNoteTracks();
        muxRoute(h, 0, Routing::Target::MuxFreeze, 1);
        muxRoute(h, 1, Routing::Target::MuxClock, 0);
        h.project().clockSetup().setMode(ClockSetup::Mode::MuxSlave);
        setCv(h, 1, 3.f);
        setCv(h, 0, 5.f);
        expectFalse(h.engine().muxEngine().frozen());
        expectTrue(h.engine().muxEngine().interval(1) != 3u * 8u);
        h.project().clockSetup().setMode(ClockSetup::Mode::Auto);
        resetCv(h);
    }

    //----------------------------------------
    // Gate Freeze (doc/GATE_FREEZE_SPEC.md, 1)
    //----------------------------------------

    // clock 6 (1/16, a pulse every 48 ticks), freeze sequence 1/16 steps.
    // freezeFrom..freezeTo: freeze steps that are on. Records track 0's gate rises, steps and cv.
    struct GateFreezeRun {
        std::vector<uint32_t> gates;
        std::vector<std::pair<uint32_t, int>> steps;
        std::vector<std::pair<uint32_t, float>> cvs;
        int stepAt(uint32_t tick) const {
            int step = -1;
            for (const auto &s : steps) if (s.first <= tick) step = s.second;
            return step;
        }
        float cvAt(uint32_t tick) const {
            float cv = 0.f;
            for (const auto &c : cvs) if (c.first <= tick) cv = c.second;
            return cv;
        }
    };
    auto gateFreezeRun = [] (Harness &h, int freezeFrom, int freezeTo, uint32_t until,
                             std::function<void(NoteSequence &)> setup) {
        h.clearProject();
        h.setupNoteTracks();
        auto &freeze = h.project().muxSection().freezeSequence(0);
        freeze.setLastStep(63);
        for (int s = freezeFrom; s <= freezeTo; ++s) freeze.setStep(s, true);
        setup(h.project().noteSequence(0, 0));
        h.simulator->wait(10);

        GateFreezeRun result;
        GateRecorder r { 0 };
        int lastStep = -2;
        float lastCv = -100.f;
        h.run(until, [&] (uint32_t tick) {
            r.observe(h, tick);
            auto &e = h.trackEngine(0).as<NoteTrackEngine>();
            if (e.currentStep() != lastStep) result.steps.push_back({ tick, e.currentStep() });
            lastStep = e.currentStep();
            if (e.cvOutput(0) != lastCv) result.cvs.push_back({ tick, e.cvOutput(0) });
            lastCv = e.cvOutput(0);
        });
        result.gates = r.rises;
        return result;
    };
    auto gatesBetween = [] (const GateFreezeRun &run, uint32_t from, uint32_t to) {
        std::vector<uint32_t> result;
        for (auto g : run.gates) if (g >= from && g < to) result.push_back(g);
        return result;
    };

    CASE("gate freeze: 6 pulses frozen on a step, D / 1 / Od / EV, cv holds, advances after release") {
        using Mode = NoteSequence::GateFreezeMode;
        // track arrives on step 2 at tick 96 (not frozen yet), freeze steps 3 - 7 (ticks 144 - 383):
        // hits 1 - 6 on step 2 at 96 144 192 240 288 336, released at 384 -> step 3
        struct Expect { Mode mode; std::vector<uint32_t> gates; };
        std::vector<Expect> expects = {
            { Mode::Default, { 96, 144, 192, 240, 288, 336 } },
            { Mode::First,   { 96 } },
            { Mode::Odd,     { 96, 192, 288 } },
            // freeze turned on after the track arrived: the arrival hit played, then hits 2, 4, 6
            { Mode::Even,    { 96, 144, 240, 336 } },
        };
        for (const auto &expect : expects) {
            Harness &h = harness();
            auto run = gateFreezeRun(h, 3, 7, 500, [&] (NoteSequence &s) { s.step(2).setGateFreeze(expect.mode); });
            auto gates = gatesBetween(run, 96, 384);
            printf("gate freeze %s:", NoteSequence::gateFreezeModeName(expect.mode));
            for (auto g : gates) printf(" %u", g);
            printf("\n");
            expectEqual(gates.size(), expect.gates.size());
            for (size_t i = 0; i < gates.size() && i < expect.gates.size(); ++i) expectEqual(gates[i], expect.gates[i]);
            // position and cv hold on step 2, the next step plays on the first pulse after release
            expectEqual(run.stepAt(383), 2);
            expectEqual(run.cvAt(380), run.cvAt(100));
            expectEqual(run.stepAt(384), 3);
            expectEqual(gatesBetween(run, 384, 385).size(), size_t(1));
        }
    }

    CASE("gate freeze ratios 1:3 / 1:4 / 1:6: 13 hits held on a step") {
        using Mode = NoteSequence::GateFreezeMode;
        // track arrives on step 2 at tick 96, freeze steps 3 - 14 (ticks 144 - 719): hits 1 - 13 every 48 ticks
        // (96 ... 672), released at 720. Freeze turns on after the arrival hit played, so counting goes on from 2.
        auto hitTick = [] (int hit) { return uint32_t(96 + 48 * (hit - 1)); };
        struct Expect { Mode mode; std::vector<int> hits; };
        std::vector<Expect> expects = {
            { Mode::OneIn3, { 1, 4, 7, 10, 13 } },
            { Mode::OneIn4, { 1, 5, 9, 13 } },
            { Mode::OneIn6, { 1, 7, 13 } },
            { Mode::Odd,    { 1, 3, 5, 7, 9, 11, 13 } }, // what 1:2 would play
        };
        for (const auto &expect : expects) {
            Harness &h = harness();
            auto run = gateFreezeRun(h, 3, 14, 800, [&] (NoteSequence &s) { s.step(2).setGateFreeze(expect.mode); });
            auto gates = gatesBetween(run, 96, 720);
            printf("gate freeze %s:", NoteSequence::gateFreezeModeName(expect.mode));
            for (auto g : gates) printf(" %d", int(g - 96) / 48 + 1);
            printf("\n");
            expectEqual(gates.size(), expect.hits.size());
            for (size_t i = 0; i < gates.size() && i < expect.hits.size(); ++i) expectEqual(gates[i], hitTick(expect.hits[i]));
            expectEqual(run.stepAt(719), 2);
            expectEqual(run.stepAt(720), 3);
        }
    }

    CASE("gate freeze NF: the track keeps advancing as if not frozen, the next step's value applies") {
        using Mode = NoteSequence::GateFreezeMode;
        Harness &h = harness();
        // every step NF: frozen 144 - 383 makes no difference
        auto run = gateFreezeRun(h, 3, 7, 500, [] (NoteSequence &s) {
            for (int i = 0; i < CONFIG_STEP_COUNT; ++i) s.step(i).setGateFreeze(Mode::NoFreeze);
        });
        for (uint32_t t = 0; t <= 480; t += 48) {
            expectEqual(run.stepAt(t), int(t / 48));
        }
        expectEqual(gatesBetween(run, 0, 481).size(), size_t(11));

        // only step 2 NF: the track moves on to step 3 (D) and holds there
        run = gateFreezeRun(h, 3, 7, 500, [] (NoteSequence &s) { s.step(2).setGateFreeze(Mode::NoFreeze); });
        expectEqual(run.stepAt(143), 2);
        expectEqual(run.stepAt(144), 3);
        expectEqual(run.stepAt(383), 3);
        expectEqual(run.stepAt(384), 4);
    }

    CASE("gate freeze EV: arriving while freeze is active, the arrival hit is silent but the cv moves") {
        using Mode = NoteSequence::GateFreezeMode;
        Harness &h = harness();
        // freeze steps 1 - 7 (ticks 48 - 383); steps 0 and 1 NF carry the track to step 2 while frozen (tick 96)
        auto run = gateFreezeRun(h, 1, 7, 500, [] (NoteSequence &s) {
            s.step(0).setGateFreeze(Mode::NoFreeze);
            s.step(1).setGateFreeze(Mode::NoFreeze);
            s.step(2).setGateFreeze(Mode::Even);
        });
        std::vector<uint32_t> expected = { 0, 48, 144, 240, 336, 384 };
        auto gates = gatesBetween(run, 0, 385);
        expectEqual(gates.size(), expected.size());
        for (size_t i = 0; i < gates.size() && i < expected.size(); ++i) expectEqual(gates[i], expected[i]);
        expectEqual(run.stepAt(100), 2);
        expectTrue(run.cvAt(100) != run.cvAt(90));
        expectEqual(run.cvAt(380), run.cvAt(100));
    }

    CASE("gate freeze D with gate probability 50%: about half the retriggers play") {
        Harness &h = harness();
        // track arrives on step 2 at 96, frozen from 144 for the rest of the run
        auto run = gateFreezeRun(h, 3, 63, 48 * 60, [] (NoteSequence &s) { s.step(2).setGateProbability(7); });
        auto gates = gatesBetween(run, 144, 48 * 60);
        size_t pulses = (48 * 60 - 144) / 48;
        printf("gate probability 7 under freeze: %zu of %zu retriggers\n", gates.size(), pulses);
        expectTrue(gates.size() > pulses * 25 / 100 && gates.size() < pulses * 75 / 100);
        expectEqual(run.stepAt(48 * 60 - 1), 2);
    }

    CASE("gate freeze in MuxSlave: same gates as the master") {
        using Mode = NoteSequence::GateFreezeMode;
        Harness &h = midiHarness();
        auto &freeze = h.project().muxSection().freezeSequence(0);
        freeze.setLastStep(63);
        for (int s = 3; s <= 7; ++s) freeze.setStep(s, true);
        h.project().noteSequence(0, 0).step(2).setGateFreeze(Mode::Odd);
        h.project().noteSequence(0, 0).step(5).setGateFreeze(Mode::NoFreeze);

        GateRecorder m { 0 };
        h.run(600, [&] (uint32_t tick) { m.observe(h, tick); });
        auto feed = h.midi.events;

        h.project().clockSetup().setMode(ClockSetup::Mode::MuxSlave);
        h.simulator->wait(10);
        GateRecorder s { 0 };
        h.runSlave(feed, 600, [&] (uint32_t tick) { s.observe(h, tick); });

        expectEqual(s.rises.size(), m.rises.size());
        for (size_t i = 0; i < s.rises.size() && i < m.rises.size(); ++i) {
            expectTrue(s.rises[i] >= m.rises[i] && s.rises[i] <= m.rises[i] + 3);
        }
        h.project().clockSetup().setMode(ClockSetup::Mode::Auto);
        h.simulator->wait(10);
    }

    //----------------------------------------
    // Manual freeze (doc/MANUAL_FREEZE_SPEC.md): driven through the simulated front panel
    //----------------------------------------

    auto button = [] (Harness &h, int key, bool pressed) {
        h.simulator->setButton(key, pressed);
        h.simulator->wait(5);
    };
    auto showPage = [&button] (Harness &h, int pageKey) {
        // two page presses within 300 ms are a double press (opens a context menu)
        h.simulator->wait(400);
        button(h, Key::Page, true);
        button(h, pageKey, true);
        button(h, pageKey, false);
        button(h, Key::Page, false);
        h.simulator->wait(20);
    };
    auto encoderButton = [] (Harness &h, bool pressed) {
        h.simulator->setEncoder(pressed);
        h.simulator->wait(5);
    };

    // run with the encoder held from tick `from` to tick `to` on the current page, record freeze edges and track 0 steps
    struct ManualRun {
        std::vector<uint32_t> rises, falls;
        std::vector<std::pair<uint32_t, int>> steps;
        std::vector<uint32_t> gates;
        int stepAt(uint32_t tick) const {
            int step = -1;
            for (const auto &s : steps) if (s.first <= tick) step = s.second;
            return step;
        }
    };
    auto manualRun = [] (Harness &h, uint32_t from, uint32_t to, uint32_t until, std::function<void(uint32_t)> extra = nullptr) {
        ManualRun result;
        bool last = false;
        int lastStep = -2;
        GateRecorder g { 0 };
        h.run(until, [&] (uint32_t tick) {
            if (tick == from) h.simulator->setEncoder(true);
            if (tick == to) h.simulator->setEncoder(false);
            if (extra) extra(tick);
            bool frozen = h.engine().muxEngine().frozen();
            if (frozen && !last) result.rises.push_back(tick);
            if (!frozen && last) result.falls.push_back(tick);
            last = frozen;
            int step = h.trackEngine(0).as<NoteTrackEngine>().currentStep();
            if (step != lastStep) result.steps.push_back({ tick, step });
            lastStep = step;
            g.observe(h, tick);
        });
        result.gates = g.rises;
        return result;
    };

    //----------------------------------------
    // VEL / MOD pages (doc/NOTE_RANGE_RANDOM_VEL_MOD_SPEC.md part 2, step 4)
    //----------------------------------------

    auto pressKey = [&button] (Harness &h, int key) {
        // keep presses apart (a second press within 300 ms is a double press)
        h.simulator->wait(350);
        button(h, key, true);
        button(h, key, false);
        h.simulator->wait(10);
    };
    // 0: note step page, 1: VEL, 2: MOD, -1: other page
    auto view = [] (Harness &h) {
        auto &pages = h.app->ui.pages();
        const Page *top = h.app->ui.topPage();
        if (top == &pages.noteSequenceEdit) return 0;
        if (top == &pages.velModEdit) return pages.velModEdit.kind() == VelModSection::Kind::Vel ? 1 : 2;
        return -1;
    };

    CASE("vel/mod pages: selected track's button cycles notes -> VEL -> MOD -> notes; other track, track 5, leaving: notes") {
        Harness &h = harness();
        h.clearProject();
        h.setupNoteTracks();
        h.simulator->wait(20);
        h.project().setSelectedTrackIndex(0);
        showPage(h, PageKeyMap::SequenceEdit);
        expectEqual(view(h), 0);
        pressKey(h, Key::Track0);
        expectEqual(view(h), 1);
        pressKey(h, Key::Track0);
        expectEqual(view(h), 2);
        pressKey(h, Key::Track0);
        expectEqual(view(h), 0);
        expectEqual(h.project().selectedTrackIndex(), 0);

        // another track: selects it, notes; its own button then cycles it
        pressKey(h, Key::Track0);
        expectEqual(view(h), 1);
        pressKey(h, Key::Track1);
        expectEqual(h.project().selectedTrackIndex(), 1);
        expectEqual(view(h), 0);
        pressKey(h, Key::Track1);
        expectEqual(view(h), 1);
        // back to track 1: notes
        pressKey(h, Key::Track0);
        expectEqual(view(h), 0);

        // track 5: no VEL / MOD, stays on notes
        pressKey(h, Key::Track4);
        pressKey(h, Key::Track4);
        expectEqual(h.project().selectedTrackIndex(), 4);
        expectEqual(view(h), 0);

        // leaving the step page and coming back: notes
        pressKey(h, Key::Track0);
        pressKey(h, Key::Track0);
        pressKey(h, Key::Track0);
        expectEqual(view(h), 2);
        showPage(h, PageKeyMap::Track);
        expectEqual(view(h), -1);
        showPage(h, PageKeyMap::SequenceEdit);
        expectEqual(view(h), 0);

        // a curve track: no VEL / MOD (track modes change from the track page, as on the hardware)
        showPage(h, PageKeyMap::Track);
        h.project().setTrackMode(2, Track::TrackMode::Curve);
        h.simulator->wait(20);
        showPage(h, PageKeyMap::SequenceEdit);
        pressKey(h, Key::Track2);
        pressKey(h, Key::Track2);
        expectEqual(h.project().selectedTrackIndex(), 2);
        expectTrue(h.app->ui.topPage() == &h.app->ui.pages().curveSequenceEdit);
        showPage(h, PageKeyMap::Track);
        pressKey(h, Key::Track0);
        h.project().setTrackMode(2, Track::TrackMode::Note);
        h.simulator->wait(20);
    }

    CASE("vel/mod pages: VEL page edits VEL of the selected pattern only, MOD page MOD, in levels") {
        Harness &h = harness();
        h.clearProject();
        h.setupNoteTracks();
        h.simulator->wait(20);
        h.project().setSelectedTrackIndex(0);
        showPage(h, PageKeyMap::SequenceEdit);
        pressKey(h, Key::Track0);
        expectEqual(view(h), 1);

        auto &vel = h.project().velMod().sequence(0, 0, VelModSection::Kind::Vel);
        auto &mod = h.project().velMod().sequence(0, 0, VelModSection::Kind::Mod);
        // F2 (MIN), hold step 3, turn right twice
        pressKey(h, Key::F1);
        button(h, Key::Step2, true);
        h.simulator->rotateEncoder(1);
        h.simulator->wait(5);
        h.simulator->rotateEncoder(1);
        h.simulator->wait(5);
        button(h, Key::Step2, false);
        expectEqual(vel[2].minLevel(), 52);
        expectEqual(vel[2].maxValue(), 101);
        expectEqual(vel[1].minLevel(), 50);
        expectEqual(mod[2].minLevel(), 0);
        expectEqual(h.project().velMod().sequence(0, 1, VelModSection::Kind::Vel)[2].minLevel(), 50);

        // page + S10: length, page + S12: mux div, page + S11: smooth (step buttons set the value while the quick edit is held)
        auto quick = [&] (int key, int turns) {
            h.simulator->wait(400);     // not a double press of page
            button(h, Key::Page, true);
            button(h, key, true);
            for (int i = 0; i < turns; ++i) { h.simulator->rotateEncoder(1); h.simulator->wait(5); }
            button(h, key, false);
            button(h, Key::Page, false);
        };
        quick(Key::Step9, 2);
        quick(Key::Step11, 3);
        quick(Key::Step10, 3);      // smooth: 1 % per detent, 5 % with shift
        expectEqual(h.project().velMod().settings(0, 0, VelModSection::Kind::Vel).length(), 18);
        expectEqual(h.project().velMod().settings(0, 0, VelModSection::Kind::Vel).muxDiv(), 4);
        expectEqual(h.project().velMod().settings(0, 0, VelModSection::Kind::Mod).muxDiv(), 1);
        expectEqual(h.project().velMod().settings(0, 0, VelModSection::Kind::Vel).smooth(), 3);
        expectEqual(h.project().velMod().settings(0, 0, VelModSection::Kind::Mod).smooth(), 0);
        expectEqual(view(h), 1);

        // MOD page, F1 (SHAPE): shape of step 1 from flat (0) to saw down (1)
        pressKey(h, Key::Track0);
        expectEqual(view(h), 2);
        pressKey(h, Key::F0);
        button(h, Key::Step0, true);
        h.simulator->rotateEncoder(1);
        h.simulator->wait(5);
        button(h, Key::Step0, false);
        expectEqual(mod[0].shape(), int(VelModSection::SawDown));
        expectEqual(vel[0].shape(), int(VelModSection::Flat));

        pressKey(h, Key::Track0);
        expectEqual(view(h), 0);
        showPage(h, PageKeyMap::Track);
    }

    CASE("manual freeze: holding the encoder on the Freeze / Clock Speed page freezes, freeze note goes out") {
        for (int pageKey : { int(Key::Track6), int(Key::Track5) }) {
            Harness &h = midiHarness();
            showPage(h, pageKey);
            h.midi.events.clear();

            auto run = manualRun(h, 100, 300, 500);
            expectEqual(run.rises.size(), size_t(1));
            expectEqual(run.falls.size(), size_t(1));
            if (run.rises.size() == 1 && run.falls.size() == 1) {
                printf("manual freeze on page key %d: on at %u, off at %u\n", pageKey, run.rises[0], run.falls[0]);
                expectTrue(run.rises[0] >= 100 && run.rises[0] <= 104);
                expectTrue(run.falls[0] >= 300 && run.falls[0] <= 304);
                auto ons = h.midi.ticks(true, FreezeNote);
                auto offs = h.midi.ticks(false, FreezeNote);
                expectEqual(ons.size(), size_t(1));
                expectEqual(offs.size(), size_t(1));
                if (ons.size() == 1 && offs.size() == 1) {
                    expectEqual(ons[0], run.rises[0]);
                    expectEqual(offs[0], run.falls[0]);
                }
            }
            // track holds while frozen (gates keep retriggering), continues after release
            expectEqual(run.stepAt(290), run.stepAt(150));
            size_t retriggers = 0;
            for (auto t : run.gates) if (t > 150 && t < 290) ++retriggers;
            expectTrue(retriggers >= 2);
            expectTrue(run.stepAt(400) != run.stepAt(290));
            expectFalse(h.engine().muxEngine().manualFreeze());
        }
        showPage(harness(), PageKeyMap::Track);
    }

    CASE("manual freeze: not on other pages, not with a step held (probability editing as before), not in menus") {
        Harness &h = harness();
        h.clearProject();
        h.setupNoteTracks();

        // other page (routing page, where the encoder press toggles list editing as before): no manual freeze
        showPage(h, PageKeyMap::Routing);
        auto run = manualRun(h, 100, 300, 400);
        expectEqual(run.rises.size(), size_t(0));

        // freeze page, step 5 held: encoder press does not freeze, turning sets its probability, no toggle on release
        showPage(h, Key::Track6);
        auto &freeze = h.project().muxSection().freezeSequence(0);
        bool steps5 = freeze.step(5);
        bool frozenSeen = false;
        h.run(300, [&] (uint32_t tick) {
            if (tick == 50) h.simulator->setButton(Key::Step5, true);
            if (tick == 60) h.simulator->setEncoder(true);
            if (tick == 70) h.simulator->rotateEncoder(-1);
            if (tick == 80) h.simulator->setEncoder(false);
            if (tick == 90) h.simulator->setButton(Key::Step5, false);
            if (h.engine().muxEngine().manualFreeze()) frozenSeen = true;
        });
        expectFalse(frozenSeen);
        expectEqual(freeze.probability(5), MuxFreezeSequence::Probability::Max - 1);
        expectEqual(freeze.step(5), steps5);
        freeze.setProbability(5, MuxFreezeSequence::Probability::Max);

        // context menu open (page + shift held): the encoder goes to the menu
        frozenSeen = false;
        h.run(300, [&] (uint32_t tick) {
            if (tick == 50) { h.simulator->setButton(Key::Page, true); }
            if (tick == 55) { h.simulator->setButton(Key::Shift, true); }
            if (tick == 70) h.simulator->setEncoder(true);
            if (tick == 120) h.simulator->setEncoder(false);
            if (tick == 140) { h.simulator->setButton(Key::Shift, false); h.simulator->setButton(Key::Page, false); }
            if (h.engine().muxEngine().manualFreeze()) frozenSeen = true;
        });
        expectFalse(frozenSeen);

        // quick edit open (page + S9 held): the encoder goes to the settings
        frozenSeen = false;
        h.run(300, [&] (uint32_t tick) {
            if (tick == 50) h.simulator->setButton(Key::Page, true);
            if (tick == 55) h.simulator->setButton(Key::Step8, true);
            if (tick == 70) h.simulator->setEncoder(true);
            if (tick == 120) h.simulator->setEncoder(false);
            if (tick == 140) { h.simulator->setButton(Key::Step8, false); h.simulator->setButton(Key::Page, false); }
            if (h.engine().muxEngine().manualFreeze()) frozenSeen = true;
        });
        expectFalse(frozenSeen);
        h.simulator->wait(50);
        showPage(h, PageKeyMap::Track);
    }

    CASE("manual freeze: switching page or stopping the transport while holding ends it; stopped: ignored") {
        Harness &h = harness();
        h.clearProject();
        h.setupNoteTracks();
        showPage(h, Key::Track6);

        // switch page while holding the encoder
        std::vector<bool> samples;
        h.run(400, [&] (uint32_t tick) {
            if (tick == 100) h.simulator->setEncoder(true);
            if (tick == 150) samples.push_back(h.engine().muxEngine().frozen());
            if (tick == 200) { h.simulator->setButton(Key::Page, true); h.simulator->setButton(PageKeyMap::Track, true); }
            if (tick == 210) { h.simulator->setButton(PageKeyMap::Track, false); h.simulator->setButton(Key::Page, false); }
            if (tick == 250) samples.push_back(h.engine().muxEngine().frozen());
            if (tick == 300) h.simulator->setEncoder(false);
        });
        expectEqual(samples.size(), size_t(2));
        if (samples.size() == 2) {
            expectTrue(samples[0]);
            expectFalse(samples[1]);
        }

        // transport stop while holding: ends, stays off after a restart while still held
        showPage(h, Key::Track6);
        h.run(200, [&] (uint32_t tick) { if (tick == 100) h.simulator->setEncoder(true); });
        // run() stops the transport at its end
        expectFalse(h.engine().muxEngine().manualFreeze());
        bool frozenSeen = false;
        h.run(200, [&] (uint32_t) { if (h.engine().muxEngine().frozen()) frozenSeen = true; });
        expectFalse(frozenSeen);
        encoderButton(h, false);

        // pressed while stopped: ignored
        encoderButton(h, true);
        expectFalse(h.engine().muxEngine().manualFreeze());
        encoderButton(h, false);
        showPage(h, PageKeyMap::Track);
    }

    CASE("manual freeze: released while the freeze sequence is frozen, freeze stays on until that step ends") {
        Harness &h = harness();
        h.clearProject();
        h.setupNoteTracks();
        auto &freeze = h.project().muxSection().freezeSequence(0);
        freeze.setDivisor(48);  // 1/4 steps
        freeze.setLastStep(3);
        freeze.setStep(1, true); // frozen 192 - 383
        showPage(h, Key::Track6);

        auto run = manualRun(h, 100, 250, 500);
        expectEqual(run.rises.size(), size_t(1));
        expectEqual(run.falls.size(), size_t(1));
        if (run.rises.size() == 1 && run.falls.size() == 1) {
            expectTrue(run.rises[0] >= 100 && run.rises[0] <= 104);
            expectEqual(run.falls[0], 384u);
        }
        showPage(h, PageKeyMap::Track);
    }

    CASE("manual freeze: freeze mux clk holds the clock speed sequence") {
        Harness &h = harness();
        h.clearProject();
        h.setupNoteTracks();
        auto &clock = h.project().muxSection().clockSequence(0);
        clock.setDivisor(12);
        clock.setLastStep(15);
        clock.setFreezeMuxClk(true);
        showPage(h, Key::Track5);

        int clockAt150 = -1, clockAt290 = -1, clockAt400 = -1;
        manualRun(h, 100, 300, 450, [&] (uint32_t tick) {
            if (tick == 150) clockAt150 = h.engine().muxEngine().clockStep();
            if (tick == 290) clockAt290 = h.engine().muxEngine().clockStep();
            if (tick == 400) clockAt400 = h.engine().muxEngine().clockStep();
        });
        expectEqual(clockAt290, clockAt150);
        expectTrue(clockAt400 != clockAt290);
        showPage(h, PageKeyMap::Track);
    }

    CASE("manual freeze in MuxSlave: forces freeze on top of the received notes, the slave sends nothing") {
        Harness &h = midiHarness();
        // master: no freeze
        h.run(600, [] (uint32_t) {});
        auto feed = h.midi.events;

        h.project().clockSetup().setMode(ClockSetup::Mode::MuxSlave);
        h.simulator->wait(10);
        showPage(h, Key::Track6);
        h.midi.events.clear();

        std::vector<uint32_t> rises, falls;
        bool last = false;
        int stepAt200 = -1, stepAt390 = -1, stepAt550 = -1;
        h.runSlave(feed, 600, [&] (uint32_t tick) {
            if (tick == 150) h.simulator->setEncoder(true);
            if (tick == 400) h.simulator->setEncoder(false);
            bool frozen = h.engine().muxEngine().frozen();
            if (frozen && !last) rises.push_back(tick);
            if (!frozen && last) falls.push_back(tick);
            last = frozen;
            int step = h.trackEngine(0).as<NoteTrackEngine>().currentStep();
            if (tick == 200) stepAt200 = step;
            if (tick == 390) stepAt390 = step;
            if (tick == 550) stepAt550 = step;
        });
        expectEqual(rises.size(), size_t(1));
        expectEqual(falls.size(), size_t(1));
        expectEqual(stepAt390, stepAt200);
        expectTrue(stepAt550 != stepAt390);
        expectEqual(h.midi.ticks(true, FreezeNote).size(), size_t(0));

        h.project().clockSetup().setMode(ClockSetup::Mode::Auto);
        h.simulator->wait(10);
        showPage(h, PageKeyMap::Track);
    }

    //----------------------------------------
    // Mux clock on CLK OUT / RST OUT (doc/MUX_CLOCK_OUTPUT_SPEC.md)
    //----------------------------------------

    constexpr int ClkOut = 0;
    constexpr int RstOut = 1;

    auto constantClock = [] (Harness &h, int value) {
        auto &clock = h.project().muxSection().clockSequence(0);
        for (int s = 0; s < CONFIG_STEP_COUNT; ++s) clock.setStep(s, value);
    };
    auto inRange = [] (const std::vector<uint32_t> &ticks, uint32_t from, uint32_t to) {
        size_t n = 0;
        for (auto t : ticks) if (t >= from && t < to) ++n;
        return n;
    };

    // ---- VEL / MOD (doc/NOTE_RANGE_RANDOM_VEL_MOD_SPEC.md part 2)

    // output: notes of track 0 on a channel, velocity from a source
    auto noteOutput = [] (Harness &h, int index, int channel, MidiOutput::Output::VelocitySource velocitySource) {
        auto &output = h.project().midiOutput().output(index);
        output.setEvent(MidiOutput::Output::Event::Note);
        output.target().setPort(Types::MidiPort::Midi);
        output.target().setChannel(channel);
        output.setGateSource(MidiOutput::Output::GateSource::FirstTrack);
        output.setNoteSource(MidiOutput::Output::NoteSource::FirstTrack);
        output.setVelocitySource(velocitySource);
    };
    auto velTrack = [] (int track) { return MidiOutput::Output::VelocitySource(int(MidiOutput::Output::VelocitySource::FirstVelTrack) + track); };
    auto modOutput = [] (Harness &h, int index, int channel, int track) {
        auto &output = h.project().midiOutput().output(index);
        output.setEvent(MidiOutput::Output::Event::ControlChange);
        output.target().setPort(Types::MidiPort::Midi);
        output.target().setChannel(channel);
        output.setControlNumber(10); // not used by MOD sources
        output.setControlSource(MidiOutput::Output::ControlSource(int(MidiOutput::Output::ControlSource::FirstModTrack) + track));
    };
    auto noteOnVelocities = [] (Harness &h, int channel) {
        std::vector<int> result;
        for (const auto &e : h.midi.events) {
            if (e.port == 0 && e.message.isNoteOn() && e.message.channel() == channel) result.push_back(e.message.velocity());
        }
        return result;
    };
    auto ccEvents = [] (Harness &h, int channel) {
        std::vector<MidiRecorder::Event> result;
        for (const auto &e : h.midi.events) {
            if (e.port == 0 && e.message.isControlChange() && e.message.channel() == channel) result.push_back(e);
        }
        return result;
    };
    using VM = VelModSection;

    CASE("vel/mod: VEL ramp 1 -> 127 over 16 steps, source VEL Track 1: velocities climb, never 0") {
        Harness &h = harness();
        h.clearProject();
        h.setupNoteTracks();
        auto &vel = h.project().velMod().sequence(0, 0, VM::Kind::Vel);
        for (int i = 0; i < 16; ++i) {
            vel[i].setShape(VM::Flat);
            vel[i].setMinLevel((i * 63 + 7) / 15);
            vel[i].setMaxValue(VM::levelToValue(VM::Kind::Vel, (i * 63 + 7) / 15));
        }
        noteOutput(h, 0, 2, velTrack(0));
        h.simulator->wait(10);
        h.midi.events.clear();
        h.run(Sixteenth * 16 - 1, [] (uint32_t) {});

        auto v = noteOnVelocities(h, 2);
        expectEqual(v.size(), size_t(16));
        if (v.size() == 16) {
            expectEqual(v.front(), 1);
            expectEqual(v.back(), 127);
            for (size_t i = 1; i < v.size(); ++i) expectTrue(v[i] > v[i - 1]);
        }
    }

    CASE("vel/mod: default VEL 101; VEL Track of a non-note track: 100; fixed velocity unchanged; ramp within a step") {
        Harness &h = harness();
        h.clearProject();
        h.setupNoteTracks();
        h.project().setTrackMode(1, Track::TrackMode::Curve);
        noteOutput(h, 0, 2, velTrack(0));
        noteOutput(h, 1, 3, velTrack(1));
        noteOutput(h, 2, 4, MidiOutput::Output::VelocitySource(int(MidiOutput::Output::VelocitySource::FirstVelocity) + 100));
        h.simulator->wait(20);
        h.midi.events.clear();
        h.run(Sixteenth * 4 - 1, [] (uint32_t) {});
        for (int channel : { 2, 3, 4 }) {
            auto v = noteOnVelocities(h, channel);
            expectEqual(v.size(), size_t(4));
            for (int x : v) expectEqual(x, channel == 2 ? 101 : 100);
        }
        h.project().setTrackMode(1, Track::TrackMode::Note);
    }

    CASE("vel/mod: MOD triangle, Midi CC 74, source MOD Track 1: CC 74 moves, no repeats, not flooding, never on CV") {
        Harness &h = harness();
        h.clearProject();
        h.setupNoteTracks();
        h.project().velMod().setMidiCc(0, 74);
        auto &mod = h.project().velMod().sequence(0, 0, VM::Kind::Mod);
        for (int i = 0; i < 16; ++i) {
            mod[i].setShape(VM::Triangle);
            mod[i].setMinLevel(0);
            mod[i].setMaxValue(127);
        }
        modOutput(h, 0, 3, 0);
        h.simulator->wait(10);
        h.midi.events.clear();
        std::vector<float> cvs;
        h.run(Sixteenth * 4, [&] (uint32_t) { cvs.push_back(h.trackEngine(0).cvOutput(0)); });

        auto cc = ccEvents(h, 3);
        expectTrue(cc.size() > 20);
        int minValue = 127, maxValue = 0;
        for (size_t i = 0; i < cc.size(); ++i) {
            expectEqual(int(cc[i].message.controlNumber()), 74);
            minValue = std::min(minValue, int(cc[i].message.controlValue()));
            maxValue = std::max(maxValue, int(cc[i].message.controlValue()));
            if (i > 0) expectTrue(cc[i].message.controlValue() != cc[i - 1].message.controlValue());
        }
        expectTrue(minValue <= 5);
        expectTrue(maxValue >= 120);
        // at most one CC per 5 ms: 4 sixteenths at 120 BPM are 500 ms
        expectTrue(cc.size() <= 500 / 5 + 2);
        // two CCs never on the same engine tick (a tick is 2.6 ms)
        for (size_t i = 1; i < cc.size(); ++i) expectTrue(cc[i].tick != cc[i - 1].tick);

        // CV of the track: the note CV only (note = step index: 0 / 1 / 2 / 3 semitones)
        for (float cv : cvs) {
            float semis = cv * 12.f;
            expectTrue(std::abs(semis - std::round(semis)) < 0.01f);
        }
    }

    CASE("vel/mod: freeze holds VEL and MOD; MOD sends its first value when the source is chosen") {
        Harness &h = harness();
        h.clearProject();
        h.setupNoteTracks();
        // freeze steps 2 and 3: track 1 holds note step 1 on ticks 96 ... 191
        auto &freeze = h.project().muxSection().freezeSequence(0);
        freeze.setStep(2, true);
        freeze.setStep(3, true);
        for (int kind = 0; kind < 2; ++kind) {
            auto &sequence = h.project().velMod().sequence(0, 0, VM::Kind(kind));
            for (int i = 0; i < 16; ++i) {
                sequence[i].setShape(VM::SawUp);
                sequence[i].setMinLevel(0);
                sequence[i].setMaxValue(127);
            }
        }
        noteOutput(h, 0, 2, velTrack(0));
        modOutput(h, 1, 3, 0);
        h.simulator->wait(10);
        h.midi.events.clear();
        h.run(Sixteenth * 6 - 1, [] (uint32_t) {});

        auto cc = ccEvents(h, 3);
        int during = 0, after = 0;
        for (const auto &e : cc) {
            // the held value can still go out on the first ticks of the freeze (5 ms limit), then nothing changes
            if (e.tick >= 100 && e.tick < 192) ++during;
            if (e.tick >= 192) ++after;
        }
        expectEqual(during, 0);
        expectTrue(after > 10);
        expectTrue(cc.size() > 0 && cc[0].tick <= 2);

        // notes: steps 0, 1 start at velocity 1; the freeze retriggers (96, 144) repeat the held value
        std::vector<std::pair<uint32_t, int>> notes;
        for (const auto &e : h.midi.events) {
            if (e.port == 0 && e.message.isNoteOn() && e.message.channel() == 2) notes.emplace_back(e.tick, e.message.velocity());
        }
        expectTrue(notes.size() >= 6);
        if (notes.size() >= 6) {
            expectEqual(notes[0].second, 1);
            expectEqual(notes[1].second, 1);
            expectTrue(notes[2].second > 100);
            expectEqual(notes[3].second, notes[2].second);
            expectEqual(notes[4].second, 1);
        }
    }

    CASE("clock out: new project uses Mux, CLK OUT on every mux pulse, RST OUT on start before the clock") {
        Harness &h = harness();
        h.clearProject();
        h.setupNoteTracks();
        expectTrue(h.project().clockSetup().clockOutputFromMux());
        constantClock(h, 12);
        h.simulator->wait(10);
        h.dio.edges.clear();

        h.run(500, [] (uint32_t) {});
        auto rises = h.dio.ticks(ClkOut, true);
        auto falls = h.dio.ticks(ClkOut, false);
        std::vector<uint32_t> expected = { 0, 96, 192, 288, 384, 480 };
        expectEqual(rises.size(), expected.size());
        for (size_t i = 0; i < expected.size() && i < rises.size(); ++i) expectEqual(rises[i], expected[i]);
        // 1 ms pulse at 120 BPM: one tick
        for (size_t i = 0; i < rises.size() && i < falls.size(); ++i) expectEqual(falls[i] - rises[i], 1u);

        // reset measure off: RST OUT only on transport start, written before CLK OUT on the same tick
        auto resets = h.dio.ticks(RstOut, true);
        expectEqual(resets.size(), size_t(1));
        if (resets.size() == 1) expectEqual(resets[0], 0u);
        expectTrue(h.dio.index(RstOut, true, 0) >= 0);
        expectTrue(h.dio.index(RstOut, true, 0) < h.dio.index(ClkOut, true, 0));
        // stopped: both low
        expectFalse(h.dio.last[ClkOut]);
        expectFalse(h.dio.last[RstOut]);
    }

    CASE("clock out: Clock Speed alternating 6/12 alternates 1/16 and 1/8 spacing") {
        Harness &h = harness();
        h.clearProject();
        h.setupNoteTracks();
        auto &clock = h.project().muxSection().clockSequence(0);
        clock.setDivisor(48);
        clock.setLastStep(1);
        clock.setStep(0, 6);
        clock.setStep(1, 12);
        h.simulator->wait(10);
        h.dio.edges.clear();

        h.run(700, [] (uint32_t) {});
        // same moments as the mux following tracks' steps
        std::vector<uint32_t> expected = { 0, 48, 96, 144, 240, 336, 384, 432, 480, 528, 624 };
        auto rises = h.dio.ticks(ClkOut, true);
        expectTrue(rises.size() >= expected.size());
        for (size_t i = 0; i < expected.size() && i < rises.size(); ++i) expectEqual(rises[i], expected[i]);
    }

    CASE("clock out: silent while frozen (sequencer, manual, cv), MIDI clock note keeps going") {
        Harness &h = midiHarness();
        constantClock(h, 12);
        auto &freeze = h.project().muxSection().freezeSequence(0);
        freeze.setDivisor(48);   // 1/4 steps
        freeze.setLastStep(7);
        freeze.setStep(2, true); // frozen 384 - 767
        freeze.setStep(3, true);
        h.simulator->wait(10);
        h.dio.edges.clear();
        h.midi.events.clear();

        // manual freeze 1000 - 1200
        h.run(1300, [&] (uint32_t tick) {
            if (tick >= 1000 && tick < 1200) h.engine().muxEngine().setManualFreeze(true);
            if (tick >= 1200) h.engine().muxEngine().setManualFreeze(false);
        });
        auto rises = h.dio.ticks(ClkOut, true);
        auto notes = h.midi.ticks(true, ClockNote);
        expectEqual(inRange(rises, 0, 384), size_t(4));
        expectEqual(inRange(rises, 384, 768), size_t(0));
        expectEqual(inRange(notes, 384, 768), size_t(4));
        expectTrue(inRange(rises, 768, 769) == 1); // resumes on the next pulse
        expectEqual(inRange(rises, 1010, 1200), size_t(0));
        expectTrue(inRange(notes, 1010, 1200) >= 1);
        expectTrue(inRange(rises, 1200, 1301) >= 1);

        // cv freeze (Mux Freeze route on CV In 1 above its threshold)
        auto &route = h.project().routing().route(0);
        route.setTarget(Routing::Target::MuxFreeze);
        route.setSource(Routing::Source::CvIn1);
        h.simulator->setAdc(0, 5.f);
        h.simulator->wait(20);
        h.dio.edges.clear();
        h.run(400, [] (uint32_t) {});
        expectEqual(h.dio.ticks(ClkOut, true).size(), size_t(0));
        h.simulator->setAdc(0, 0.f);
        route.clear();
        h.simulator->wait(20);
    }

    CASE("clock out: a pulse high when freeze starts keeps its width; fast rate pulses stay separate") {
        Harness &h = harness();
        h.clearProject();
        h.setupNoteTracks();
        h.project().clockSetup().setClockOutputPulse(20); // ~7.7 ticks at 120 BPM
        constantClock(h, 12);
        auto &freeze = h.project().muxSection().freezeSequence(0);
        freeze.setDivisor(1);  // freeze starts 4 ticks after the pulse at 96
        freeze.setLastStep(127);
        h.simulator->wait(10);
        h.dio.edges.clear();
        h.run(300, [&] (uint32_t tick) {
            if (tick >= 100) h.engine().muxEngine().setManualFreeze(true);
        });
        auto rises = h.dio.ticks(ClkOut, true);
        auto falls = h.dio.ticks(ClkOut, false);
        expectEqual(rises.size(), size_t(2));
        if (rises.size() == 2 && falls.size() >= 2) {
            expectEqual(rises[1], 96u);
            expectEqual(falls[1], 96u + 7);
        }

        // value 1: interval 8 ticks, a 20 ms pulse is capped at 4 ticks
        h.engine().muxEngine().setManualFreeze(false);
        constantClock(h, 1);
        h.simulator->wait(10);
        h.dio.edges.clear();
        h.run(200, [] (uint32_t) {});
        rises = h.dio.ticks(ClkOut, true);
        falls = h.dio.ticks(ClkOut, false);
        expectTrue(rises.size() >= 24);
        for (size_t i = 0; i + 1 < rises.size() && i < falls.size(); ++i) {
            expectEqual(rises[i + 1] - rises[i], 8u);
            expectEqual(falls[i] - rises[i], 4u);
        }
        h.project().clockSetup().setClockOutputPulse(1);
    }

    CASE("clock out: RST OUT every 2 bars and on start, at the clock pulse, also during freeze") {
        Harness &h = harness();
        h.clearProject();
        h.setupNoteTracks();
        constantClock(h, 12);
        h.project().muxSection().setResetMeasure(2);
        auto &freeze = h.project().muxSection().freezeSequence(0);
        freeze.setDivisor(48);
        freeze.setStep(0, true); // frozen for the first quarter after every mux reset
        h.simulator->wait(10);
        h.dio.edges.clear();

        h.run(3200, [] (uint32_t) {});
        auto resets = h.dio.ticks(RstOut, true);
        std::vector<uint32_t> expected = { 0, 1536, 3072 };
        expectEqual(resets.size(), expected.size());
        for (size_t i = 0; i < expected.size() && i < resets.size(); ++i) expectEqual(resets[i], expected[i]);
        // frozen at every reset: no clock pulse there, the reset still goes out
        auto rises = h.dio.ticks(ClkOut, true);
        expectEqual(inRange(rises, 1536, 1536 + 192), size_t(0));
        expectEqual(inRange(rises, 1536 + 192, 1536 + 193), size_t(1));

        // unfrozen: reset written before the clock pulse of the same tick
        freeze.setStep(0, false);
        h.simulator->wait(10);
        h.dio.edges.clear();
        h.run(1600, [] (uint32_t) {});
        int r = h.dio.index(RstOut, true, 1536);
        int c = h.dio.index(ClkOut, true, 1536);
        expectTrue(r >= 0 && c >= 0 && r < c);
    }

    CASE("clock out: Master keeps the master clock output; switching back to Mux") {
        Harness &h = harness();
        h.clearProject();
        h.setupNoteTracks();
        constantClock(h, 12);
        h.project().clockSetup().setClockOutputSource(ClockSetup::ClockOutputSource::Master);
        h.simulator->wait(10);
        h.dio.edges.clear();
        h.run(500, [] (uint32_t) {});
        // output divisor 12 (1/16): 48 ticks, from the clock interrupt (ticks recorded loosely)
        // the first pulse is written by the interrupt before the engine reports tick 0 (logged with the old tick)
        auto rises = h.dio.ticks(ClkOut, true);
        expectTrue(rises.size() >= 9);
        for (size_t i = 2; i < rises.size(); ++i) {
            uint32_t d = rises[i] - rises[i - 1];
            expectTrue(d >= 46 && d <= 50);
        }

        h.project().clockSetup().setClockOutputSource(ClockSetup::ClockOutputSource::Mux);
        h.simulator->wait(10);
        h.dio.edges.clear();
        h.run(300, [] (uint32_t) {});
        expectEqual(h.dio.ticks(ClkOut, true).size(), size_t(4));
    }

    CASE("clock out in MuxSlave: follows the received clock notes, silent during the received freeze, reset note") {
        Harness &h = midiHarness();
        constantClock(h, 12);
        h.project().muxSection().setResetMeasure(1);
        auto &freeze = h.project().muxSection().freezeSequence(0);
        freeze.setDivisor(48);
        freeze.setLastStep(3);
        freeze.setStep(2, true); // frozen 384 - 575 (and 1152 - 1343)
        h.simulator->wait(10);
        h.midi.events.clear();
        h.run(1000, [] (uint32_t) {});
        auto feed = h.midi.events;
        auto masterClocks = h.midi.ticks(true, ClockNote);

        h.project().clockSetup().setMode(ClockSetup::Mode::MuxSlave);
        h.simulator->wait(10);
        h.dio.edges.clear();
        h.runSlave(feed, 1000, [] (uint32_t) {});
        auto rises = h.dio.ticks(ClkOut, true);
        auto falls = h.dio.ticks(ClkOut, false);
        auto resets = h.dio.ticks(RstOut, true);
        printf("slave clk out: %zu rises (master %zu clock notes), resets:", rises.size(), masterClocks.size());
        for (auto t : resets) printf(" %u", t);
        printf("\n");
        // master pulses every 96, frozen 384 - 575: two missing
        expectEqual(inRange(rises, 0, 380), size_t(4));
        expectEqual(inRange(rises, 380, 570), size_t(0));
        expectTrue(inRange(rises, 570, 1000) >= 4);
        for (size_t i = 1; i < rises.size(); ++i) expectTrue(rises[i] - rises[i - 1] >= 94 && rises[i] - rises[i - 1] <= 98 * 3);
        for (size_t i = 0; i < rises.size() && i < falls.size(); ++i) expectTrue(falls[i] - rises[i] <= 48);
        // start + reset note at 768
        expectTrue(resets.size() >= 2);
        if (!resets.empty()) expectTrue(resets[0] <= 2);
        expectEqual(inRange(resets, 760, 780), size_t(1));

        h.project().clockSetup().setMode(ClockSetup::Mode::Auto);
        h.simulator->wait(10);
    }

    //----------------------------------------
    // No note monitoring (doc/GATE_FREEZE_RATIOS_SPEC.md, 2)
    //----------------------------------------

    CASE("no note monitoring: incoming MIDI notes and held steps play nothing, even with Monitor Mode Always") {
        Harness &h = harness();
        h.clearProject();
        h.setupNoteTracks();
        h.project().setSelectedTrackIndex(0);
        // as if a project saved with Always had not been forced off
        h.project().setMonitorMode(Types::MonitorMode::Always);
        h.simulator->wait(20);

        // stopped: incoming MIDI note on the selected note track
        bool gate = false;
        h.simulator->sendMidi(0, MidiMessage::makeNoteOn(0, 60, 100));
        for (int i = 0; i < 50; ++i) { h.simulator->wait(1); gate |= h.trackEngine(0).gateOutput(0); }
        h.simulator->sendMidi(0, MidiMessage::makeNoteOff(0, 60));
        h.simulator->wait(10);
        expectFalse(gate);

        // stopped: a held step (step monitoring)
        h.trackEngine(0).as<NoteTrackEngine>().setMonitorStep(3);
        for (int i = 0; i < 50; ++i) { h.simulator->wait(1); gate |= h.trackEngine(0).gateOutput(0); }
        h.trackEngine(0).as<NoteTrackEngine>().setMonitorStep(-1);
        expectFalse(gate);

        h.project().setMonitorMode(Types::MonitorMode::Off);
    }

    CASE("no note monitoring: a MIDI/CV track still converts incoming MIDI") {
        Harness &h = harness();
        h.clearProject();
        h.setupNoteTracks();
        h.project().setTrackMode(1, Track::TrackMode::MidiCv);
        auto &source = h.project().track(1).midiCvTrack().source();
        source.setPort(Types::MidiPort::Midi);
        source.setChannel(-1);
        h.simulator->wait(20);

        bool gate = false;
        h.simulator->sendMidi(0, MidiMessage::makeNoteOn(0, 60, 100));
        for (int i = 0; i < 50; ++i) { h.simulator->wait(1); gate |= h.trackEngine(1).gateOutput(0); }
        h.simulator->sendMidi(0, MidiMessage::makeNoteOff(0, 60));
        h.simulator->wait(10);
        expectTrue(gate);
        expectFalse(h.trackEngine(1).gateOutput(0));
        h.clearProject();
        h.simulator->wait(20);
    }

    //----------------------------------------
    // Octa freeze (doc/OCTA_FREEZE_SPEC.md): CC 48 in / out
    //----------------------------------------

    constexpr int OctaChannel = 10; // channel 11
    auto octaCC = [] (Harness &h, int value, int channel = 10, int port = 0) {
        h.simulator->sendMidi(port, MidiMessage::makeControlChange(channel, 48, value));
    };

    CASE("octa freeze in: threshold 64 on ch 11, 100 on / 30 off / 64 on / 63 off, freeze note out") {
        Harness &h = midiHarness();
        h.project().muxSection().midi().setOctaInEnabled(true);
        h.simulator->wait(10);
        h.midi.events.clear();

        std::vector<std::pair<uint32_t, bool>> samples;
        int stepAt120 = -1, stepAt190 = -1;
        h.run(500, [&] (uint32_t tick) {
            if (tick == 100) octaCC(h, 100);
            if (tick == 200) octaCC(h, 30);
            if (tick == 300) octaCC(h, 64);
            if (tick == 400) octaCC(h, 63);
            for (uint32_t t : { 150u, 250u, 350u, 450u }) if (tick == t) samples.push_back({ t, h.engine().muxEngine().frozen() });
            if (tick == 120) stepAt120 = h.trackEngine(0).as<NoteTrackEngine>().currentStep();
            if (tick == 190) stepAt190 = h.trackEngine(0).as<NoteTrackEngine>().currentStep();
        });
        expectEqual(samples.size(), size_t(4));
        if (samples.size() == 4) {
            expectTrue(samples[0].second);
            expectFalse(samples[1].second);
            expectTrue(samples[2].second);
            expectFalse(samples[3].second);
        }
        // tracks hold, freeze note goes out on each edge
        expectEqual(stepAt190, stepAt120);
        expectEqual(h.midi.ticks(true, FreezeNote).size(), size_t(2));
        expectEqual(h.midi.ticks(false, FreezeNote).size(), size_t(2));
    }

    CASE("octa freeze in: other channel / port, Octa In off, stopped: no freeze; stop and off clear it") {
        Harness &h = harness();
        h.clearProject();
        h.setupNoteTracks();
        auto &midi = h.project().muxSection().midi();

        // Octa In off
        bool frozenSeen = false;
        h.run(200, [&] (uint32_t tick) {
            if (tick == 50) octaCC(h, 127);
            if (tick > 60 && h.engine().muxEngine().frozen()) frozenSeen = true;
        });
        expectFalse(frozenSeen);

        midi.setOctaInEnabled(true);
        // wrong channel, USB port while listening on MIDI
        h.run(200, [&] (uint32_t tick) {
            if (tick == 50) octaCC(h, 127, OctaChannel + 1);
            if (tick == 60) octaCC(h, 127, OctaChannel, 1);
            if (tick > 70 && h.engine().muxEngine().frozen()) frozenSeen = true;
        });
        expectFalse(frozenSeen);

        // stopped: ignored, the next start is not frozen
        octaCC(h, 127);
        h.simulator->wait(20);
        h.run(100, [&] (uint32_t) { if (h.engine().muxEngine().frozen()) frozenSeen = true; });
        expectFalse(frozenSeen);

        // stop clears it (run() stops at its end), the next start is not frozen
        bool frozenBeforeStop = false;
        h.run(100, [&] (uint32_t tick) {
            if (tick == 20) octaCC(h, 127);
            if (tick == 90) frozenBeforeStop = h.engine().muxEngine().frozen();
        });
        expectTrue(frozenBeforeStop);
        expectFalse(h.engine().muxEngine().octaFreezeIn());
        h.run(100, [&] (uint32_t) { if (h.engine().muxEngine().frozen()) frozenSeen = true; });
        expectFalse(frozenSeen);

        // switching Octa In off clears it; on again does not bring it back
        bool frozenAfterOff = true;
        h.run(200, [&] (uint32_t tick) {
            if (tick == 20) octaCC(h, 127);
            if (tick == 80) midi.setOctaInEnabled(false);
            if (tick == 120) midi.setOctaInEnabled(true);
            if (tick == 150) frozenAfterOff = h.engine().muxEngine().frozen();
        });
        expectFalse(frozenAfterOff);
        midi.setOctaInEnabled(false);
    }

    CASE("octa freeze in on a frozen freeze sequencer step: stays on until both released") {
        Harness &h = harness();
        h.clearProject();
        h.setupNoteTracks();
        h.project().muxSection().midi().setOctaInEnabled(true);
        auto &freeze = h.project().muxSection().freezeSequence(0);
        freeze.setDivisor(48);
        freeze.setLastStep(3);
        freeze.setStep(1, true); // frozen 192 - 383
        h.simulator->wait(10);

        std::vector<uint32_t> rises, falls;
        bool last = false;
        h.run(600, [&] (uint32_t tick) {
            if (tick == 100) octaCC(h, 127);
            if (tick == 250) octaCC(h, 0);    // released inside the frozen step: still frozen until 384
            if (tick == 450) octaCC(h, 127);
            if (tick == 500) octaCC(h, 0);
            bool frozen = h.engine().muxEngine().frozen();
            if (frozen && !last) rises.push_back(tick);
            if (!frozen && last) falls.push_back(tick);
            last = frozen;
        });
        expectEqual(rises.size(), size_t(2));
        expectEqual(falls.size(), size_t(2));
        if (falls.size() == 2) {
            expectEqual(falls[0], 384u);
            expectTrue(falls[1] >= 500 && falls[1] <= 503);
        }
        h.project().muxSection().midi().setOctaInEnabled(false);
    }

    CASE("octa freeze in on a MuxSlave unit forces freeze on top of the received notes") {
        Harness &h = midiHarness();
        h.run(600, [] (uint32_t) {});
        auto feed = h.midi.events;

        h.project().clockSetup().setMode(ClockSetup::Mode::MuxSlave);
        h.project().muxSection().midi().setOctaInEnabled(true);
        h.simulator->wait(10);
        std::vector<uint32_t> rises, falls;
        bool last = false;
        int stepAt250 = -1, stepAt390 = -1;
        h.runSlave(feed, 600, [&] (uint32_t tick) {
            if (tick == 200) octaCC(h, 100);
            if (tick == 400) octaCC(h, 10);
            bool frozen = h.engine().muxEngine().frozen();
            if (frozen && !last) rises.push_back(tick);
            if (!frozen && last) falls.push_back(tick);
            last = frozen;
            int step = h.trackEngine(0).as<NoteTrackEngine>().currentStep();
            if (tick == 250) stepAt250 = step;
            if (tick == 390) stepAt390 = step;
        });
        expectEqual(rises.size(), size_t(1));
        expectEqual(falls.size(), size_t(1));
        expectEqual(stepAt390, stepAt250);

        h.project().muxSection().midi().setOctaInEnabled(false);
        h.project().clockSetup().setMode(ClockSetup::Mode::Auto);
        h.simulator->wait(10);
    }

    // CC 48 messages sent: (tick, value), on a channel and port
    struct OctaSent { uint32_t tick; int value; };
    auto octaSent = [] (Harness &h, int channel = 10, int port = 0) {
        std::vector<OctaSent> result;
        for (const auto &e : h.midi.events) {
            if (e.port == port && e.message.isControlChange() && e.message.controlNumber() == 48 && e.message.channel() == channel) {
                result.push_back({ e.tick, e.message.controlValue() });
            }
        }
        return result;
    };

    CASE("octa freeze out: freeze sequencer step sends 127 once, 0 once when it ends; release Off sends nothing") {
        Harness &h = midiHarness();
        auto &midi = h.project().muxSection().midi();
        midi.setOctaOutEnabled(true);
        auto &freeze = h.project().muxSection().freezeSequence(0);
        freeze.setDivisor(48);
        freeze.setLastStep(3);
        freeze.setStep(1, true); // frozen 192 - 383
        freeze.setStep(2, true); // still frozen until 575: no message in between
        h.simulator->wait(10);
        h.midi.events.clear();

        h.run(700, [] (uint32_t) {});
        auto sent = octaSent(h);
        expectEqual(sent.size(), size_t(2));
        if (sent.size() == 2) {
            expectEqual(sent[0].tick, 192u);
            expectEqual(sent[0].value, 127);
            expectEqual(sent[1].tick, 576u);
            expectEqual(sent[1].value, 0);
        }

        // release Off: only the freeze value
        midi.setOctaOutRelease(MuxMidiConfig::OctaReleaseOff);
        h.simulator->wait(10);
        h.midi.events.clear();
        h.run(700, [] (uint32_t) {});
        sent = octaSent(h);
        expectEqual(sent.size(), size_t(1));
        if (!sent.empty()) expectEqual(sent[0].value, 127);

        // out port USB, channel 3, value 100, release 20
        midi.setOctaOutPort(MuxMidiConfig::Port::Usb);
        midi.setOctaOutChannel(2);
        midi.setOctaOutValue(100);
        midi.setOctaOutRelease(20);
        h.simulator->wait(10);
        h.midi.events.clear();
        h.run(700, [] (uint32_t) {});
        expectEqual(octaSent(h).size(), size_t(0));
        sent = octaSent(h, 2, 1);
        expectEqual(sent.size(), size_t(2));
        if (sent.size() == 2) {
            expectEqual(sent[0].value, 100);
            expectEqual(sent[1].value, 20);
        }
        midi.clear();
    }

    CASE("octa freeze out: cv and encoder freeze send it too; transport stop while frozen sends the release") {
        Harness &h = midiHarness();
        h.project().muxSection().midi().setOctaOutEnabled(true);
        h.simulator->wait(10);
        h.midi.events.clear();

        // manual (encoder) freeze 100 - 200
        h.run(300, [&] (uint32_t tick) {
            h.engine().muxEngine().setManualFreeze(tick >= 100 && tick < 200);
        });
        auto sent = octaSent(h);
        expectEqual(sent.size(), size_t(2));
        if (sent.size() == 2) {
            expectTrue(sent[0].tick >= 100 && sent[0].tick <= 102 && sent[0].value == 127);
            expectTrue(sent[1].tick >= 200 && sent[1].tick <= 202 && sent[1].value == 0);
        }

        // cv freeze, held until the transport stops: release on stop
        auto &route = h.project().routing().route(0);
        route.setTarget(Routing::Target::MuxFreeze);
        route.setSource(Routing::Source::CvIn1);
        h.simulator->wait(10);
        h.midi.events.clear();
        h.run(300, [&] (uint32_t tick) {
            if (tick == 100) h.simulator->setAdc(0, 5.f);
        });
        sent = octaSent(h);
        expectEqual(sent.size(), size_t(2));
        if (sent.size() == 2) {
            expectEqual(sent[0].value, 127);
            expectEqual(sent[1].value, 0);
        }
        h.simulator->setAdc(0, 0.f);
        route.clear();
        h.project().muxSection().midi().clear();
        h.simulator->wait(20);
    }

    CASE("octa freeze in + out on the same port and channel: no echo, no loop, sent CC coming back is ignored") {
        Harness &h = midiHarness();
        auto &midi = h.project().muxSection().midi();
        midi.setOctaInEnabled(true);
        midi.setOctaOutEnabled(true);
        expectTrue(midi.octaLoopRisk());
        h.simulator->wait(10);
        h.midi.events.clear();

        // freeze started by the octatrack alone: nothing is sent back
        h.run(300, [&] (uint32_t tick) {
            if (tick == 100) octaCC(h, 127);
            if (tick == 200) octaCC(h, 0);
        });
        expectEqual(octaSent(h).size(), size_t(0));

        // freeze sequencer: the sent CC comes straight back (MIDI thru): ignored, one message per edge
        auto &freeze = h.project().muxSection().freezeSequence(0);
        freeze.setDivisor(48);
        freeze.setLastStep(3);
        freeze.setStep(1, true); // frozen 192 - 383
        h.simulator->wait(10);
        h.midi.events.clear();
        size_t echoed = 0;
        std::vector<uint32_t> rises, falls;
        bool last = false;
        h.run(700, [&] (uint32_t tick) {
            auto sent = octaSent(h);
            while (echoed < sent.size()) octaCC(h, sent[echoed++].value);
            bool frozen = h.engine().muxEngine().frozen();
            if (frozen && !last) rises.push_back(tick);
            if (!frozen && last) falls.push_back(tick);
            last = frozen;
        });
        auto sent = octaSent(h);
        expectEqual(sent.size(), size_t(2));
        expectEqual(echoed, size_t(2));
        expectEqual(rises.size(), size_t(1));
        expectEqual(falls.size(), size_t(1));
        if (falls.size() == 1) expectEqual(falls[0], 384u);
        expectFalse(h.engine().muxEngine().octaFreezeIn());
        midi.clear();
        freeze.clear();
    }

    CASE("octa freeze out on a MuxSlave unit: sent when the master's freeze note arrives") {
        Harness &h = midiHarness();
        auto &freeze = h.project().muxSection().freezeSequence(0);
        freeze.setDivisor(48);
        freeze.setLastStep(3);
        freeze.setStep(1, true); // frozen 192 - 383
        h.simulator->wait(10);
        h.midi.events.clear();
        h.run(600, [] (uint32_t) {});
        auto feed = h.midi.events;
        expectEqual(octaSent(h).size(), size_t(0)); // master: octa out off

        freeze.clear();
        h.project().clockSetup().setMode(ClockSetup::Mode::MuxSlave);
        h.project().muxSection().midi().setOctaOutEnabled(true);
        h.simulator->wait(10);
        h.midi.events.clear();
        h.runSlave(feed, 600, [] (uint32_t) {});
        auto sent = octaSent(h);
        expectEqual(sent.size(), size_t(2));
        if (sent.size() == 2) {
            expectTrue(sent[0].tick >= 192 && sent[0].tick <= 195 && sent[0].value == 127);
            expectTrue(sent[1].tick >= 384 && sent[1].tick <= 387 && sent[1].value == 0);
        }

        h.project().muxSection().midi().clear();
        h.project().clockSetup().setMode(ClockSetup::Mode::Auto);
        h.simulator->wait(10);
    }

    //----------------------------------------
    // Mux MIDI sync: sending (doc/MUX_MIDI_SYNC_SPEC.md, 2 and 3)
    //----------------------------------------

    CASE("mux midi out is on by default (channel 15), silent when turned off") {
        // default on (doc/GATE_FREEZE_SPEC.md, 4): clock notes on channel 15
        {
            Harness &h = harness();
            h.clearProject();
            h.setupNoteTracks();
            h.simulator->wait(10);
            h.midi.events.clear();
            h.run(Sixteenth * 4, [] (uint32_t) {});
            expectTrue(h.midi.ticks(true, ClockNote, 14).size() >= 4);
        }
        // turned off: nothing is sent
        {
            Harness &h = harness();
            h.clearProject();
            h.setupNoteTracks();
            h.project().muxSection().midi().setSendEnabled(false);
            h.simulator->wait(10);
            h.midi.events.clear();
            h.run(Sixteenth * 4, [] (uint32_t) {});
            expectEqual(h.midi.ticks(true, ClockNote).size(), size_t(0));
            expectEqual(h.midi.noteMessages(), size_t(0));
        }
    }

    CASE("clock note pulses every clock value * 8 ticks, off halfway") {
        for (int value : { 6, 24, 1 }) {
            Harness &h = midiHarness();
            auto &clock = h.project().muxSection().clockSequence(0);
            for (int s = 0; s < CONFIG_STEP_COUNT; ++s) clock.setStep(s, value);
            uint32_t interval = value * 8;

            h.run(interval * 6, [] (uint32_t) {});

            auto ons = h.midi.ticks(true, ClockNote);
            auto offs = h.midi.ticks(false, ClockNote);
            expectTrue(ons.size() >= 6);
            expectEqual(ons[0], 0u);
            for (auto i : intervals(ons)) expectEqual(i, interval);
            // every note off comes halfway, before the next note on
            for (size_t i = 0; i + 1 < ons.size() && i < offs.size(); ++i) {
                expectEqual(offs[i], ons[i] + interval / 2);
                expectTrue(offs[i] < ons[i + 1]);
            }
            // velocity 127, channel 15, MIDI port
            for (const auto &e : h.midi.events) {
                if (e.message.isNoteOn() && e.message.velocity() > 0) {
                    expectEqual(int(e.message.velocity()), 127);
                    expectEqual(int(e.message.channel()), 14);
                    expectEqual(e.port, 0);
                }
            }
            // no note left sounding after stop
            expectEqual(h.midi.ticks(true, ClockNote).size(), h.midi.ticks(false, ClockNote).size());
        }
    }

    CASE("clock note follows clock speed changes") {
        Harness &h = midiHarness();
        auto &clock = h.project().muxSection().clockSequence(0);
        clock.setDivisor(48);
        clock.setLastStep(1);
        clock.setStep(0, 6);
        clock.setStep(1, 12);

        h.run(700, [] (uint32_t) {});

        // same timing as the mux following tracks (see "clock speed alternating 6/12")
        std::vector<uint32_t> expected = { 0, 48, 96, 144, 240, 336, 384, 432, 480, 528, 624 };
        auto ons = h.midi.ticks(true, ClockNote);
        expectTrue(ons.size() >= expected.size());
        for (size_t i = 0; i < expected.size() && i < ons.size(); ++i) {
            expectEqual(ons[i], expected[i]);
        }
    }

    CASE("freeze note held exactly while frozen") {
        Harness &h = midiHarness();
        auto &freeze = h.project().muxSection().freezeSequence(0);
        freeze.setStep(2, true);
        freeze.setStep(3, true);
        freeze.setStep(6, true);

        h.run(Sixteenth * 8, [] (uint32_t) {});

        auto ons = h.midi.ticks(true, FreezeNote);
        auto offs = h.midi.ticks(false, FreezeNote);
        std::vector<uint32_t> expectedOns = { 96, 288 };
        std::vector<uint32_t> expectedOffs = { 192, 336 };
        expectEqual(ons.size(), expectedOns.size());
        expectEqual(offs.size(), expectedOffs.size());
        for (size_t i = 0; i < ons.size() && i < expectedOns.size(); ++i) expectEqual(ons[i], expectedOns[i]);
        for (size_t i = 0; i < offs.size() && i < expectedOffs.size(); ++i) expectEqual(offs[i], expectedOffs[i]);
    }

    CASE("transport stop releases held freeze") {
        Harness &h = midiHarness();
        auto &freeze = h.project().muxSection().freezeSequence(0);
        for (int s = 0; s < CONFIG_STEP_COUNT; ++s) freeze.setStep(s, true);

        h.run(Sixteenth * 3, [] (uint32_t) {});

        auto ons = h.midi.ticks(true, FreezeNote);
        auto offs = h.midi.ticks(false, FreezeNote);
        expectEqual(ons.size(), size_t(1));
        expectEqual(offs.size(), size_t(1));
        // released by the stop at the end of the run, after the last tick
        expectTrue(!offs.empty() && offs[0] >= Sixteenth * 3);
        // clock note not left sounding either
        expectEqual(h.midi.ticks(true, ClockNote).size(), h.midi.ticks(false, ClockNote).size());
    }

    CASE("mux reset measure: reset note before clock, tracks and mux sequences restart") {
        Harness &h = midiHarness();
        const uint32_t bar = h.engine().measureDivisor();
        expectEqual(bar, 768u);
        h.project().muxSection().setResetMeasure(1);
        // clock value 5 = 40 ticks, does not divide a bar: without reset, steps would fall on 760 and 800,
        // with the reset: 760, 768, 808
        auto &clock = h.project().muxSection().clockSequence(0);
        clock.setLastStep(63);
        for (int s = 0; s < CONFIG_STEP_COUNT; ++s) clock.setStep(s, 5);

        GateRecorder r { 0 };
        int stepBefore = -1, stepAtReset = -1;
        bool gateAtReset = false;
        int clockStepAtReset = -1;
        h.run(bar + 100, [&] (uint32_t tick) {
            r.observe(h, tick);
            const auto &e = h.trackEngine(0).as<NoteTrackEngine>();
            if (tick == bar - 1) {
                stepBefore = e.currentStep();
            }
            if (tick == bar) {
                stepAtReset = e.currentStep();
                gateAtReset = e.gateOutput(0);
                clockStepAtReset = h.engine().muxEngine().clockStep();
            }
        });

        // reset note at the start of every bar
        auto resets = h.midi.ticks(true, ResetNote);
        expectTrue(resets.size() >= 2);
        expectEqual(resets[0], 0u);
        expectEqual(resets[1], bar);
        expectEqual(h.midi.ticks(false, ResetNote).size(), resets.size());

        // reset goes out before the clock pulse of the same tick
        size_t resetIndex = 0, clockIndex = 0;
        for (size_t i = 0; i < h.midi.events.size(); ++i) {
            const auto &e = h.midi.events[i];
            if (e.tick != bar || !e.message.isNoteOn() || e.message.velocity() == 0) continue;
            if (e.message.note() == ResetNote) resetIndex = i;
            if (e.message.note() == ClockNote) clockIndex = i;
        }
        expectTrue(resetIndex > 0 && clockIndex > resetIndex);

        // clock pulses restart at the bar: ..., 760, 768, 808, ... (never 800)
        auto ons = h.midi.ticks(true, ClockNote);
        bool at760 = false, at768 = false, at808 = false, at800 = false;
        for (auto t : ons) {
            at760 |= t == 760; at768 |= t == bar; at808 |= t == bar + 40; at800 |= t == 800;
        }
        expectTrue(at760 && at768 && at808 && !at800);

        // the mux following track plays step 1 on the reset tick (its gate joins the still open gate of the
        // step at 760), the clock speed sequence is back to its first step
        expectEqual(stepBefore, 19 % 16);
        expectEqual(stepAtReset, 0);
        expectTrue(gateAtReset);
        bool rise = false;
        for (auto t : r.rises) rise |= t == bar + 40;
        expectTrue(rise);
        expectEqual(clockStepAtReset, 0);
    }

    CASE("free track ignores the mux reset measure") {
        Harness &h = midiHarness();
        h.project().muxSection().setResetMeasure(1);
        h.project().track(3).setClockSource(Track::ClockSource::Track);
        auto &sequence = h.project().noteSequence(3, 0);
        sequence.setLastStep(63);

        std::vector<int> steps;
        h.run(h.engine().measureDivisor() + Sixteenth, [&] (uint32_t tick) {
            if (tick == h.engine().measureDivisor()) {
                steps.push_back(h.trackEngine(3).as<NoteTrackEngine>().currentStep());
            }
        });
        // 16 sixteenths into a 64 step sequence: step 17 (index 16), not back to 0
        expectEqual(steps.size(), size_t(1));
        expectTrue(!steps.empty() && steps[0] == 16);
    }

    CASE("out port, channel and notes follow the settings") {
        Harness &h = midiHarness();
        auto &midi = h.project().muxSection().midi();
        midi.setOutPort(MuxMidiConfig::Port::Both);
        midi.setOutChannel(2);
        midi.setOutNote(MuxMidiConfig::Clock, 60);

        h.run(Sixteenth * 2, [] (uint32_t) {});

        for (int port : { 0, 1 }) {
            auto ons = h.midi.ticks(true, 60, 2, port);
            expectTrue(ons.size() >= 2);
            expectEqual(h.midi.ticks(false, 60, 2, port).size(), ons.size());
        }
        expectEqual(h.midi.ticks(true, ClockNote).size(), size_t(0));
    }

    //----------------------------------------
    // Mux MIDI sync: MuxSlave (doc/MUX_MIDI_SYNC_SPEC.md, 4)
    //----------------------------------------

    CASE("MuxSlave: play blocked, MIDI start runs local clock, no mux midi out") {
        Harness &h = midiHarness();
        h.project().clockSetup().setMode(ClockSetup::Mode::MuxSlave);
        h.simulator->wait(10);

        h.engine().clockStart();
        h.simulator->wait(50);
        expectFalse(h.engine().state().running());

        // MIDI clock alone does not start or drive it
        for (int i = 0; i < 24; ++i) {
            h.simulator->sendMidi(0, MidiMessage(MidiMessage::Tick));
            h.simulator->wait(2);
        }
        expectFalse(h.engine().state().running());

        h.midi.events.clear();
        uint32_t last = 0;
        h.runSlave({}, Sixteenth * 4, [&] (uint32_t tick) { last = tick; });
        // local tempo drives the ticks, mux midi out (enabled) is not echoed
        expectTrue(last >= Sixteenth * 4);
        expectEqual(h.midi.noteMessages(), size_t(0));
        expectFalse(h.engine().state().running());

        h.project().clockSetup().setMode(ClockSetup::Mode::Auto);
        h.simulator->wait(10);
    }

    CASE("MuxSlave follows the master: steps, clock speed changes, mux div 2, free track on local tempo") {
        Harness &h = midiHarness();
        auto &clock = h.project().muxSection().clockSequence(0);
        clock.setDivisor(48);
        clock.setLastStep(1);
        clock.setStep(0, 6);
        clock.setStep(1, 12);
        h.project().track(1).setMuxDiv(2);
        h.project().track(3).setClockSource(Track::ClockSource::Track);

        // master
        StepTrace m0 { 0 }, m1 { 1 };
        h.run(800, [&] (uint32_t tick) { m0.observe(h, tick); m1.observe(h, tick); });
        auto feed = h.midi.events;
        expectTrue(feed.size() > 20);

        // slave: same tracks, local mux section set to something else (bypassed)
        for (int s = 0; s < CONFIG_STEP_COUNT; ++s) clock.setStep(s, 24);
        h.project().muxSection().freezeSequence(0).setStep(1, true);
        h.project().clockSetup().setMode(ClockSetup::Mode::MuxSlave);
        h.simulator->wait(10);

        StepTrace s0 { 0 }, s1 { 1 };
        GateRecorder free3 { 3 };
        h.runSlave(feed, 800, [&] (uint32_t tick) { s0.observe(h, tick); s1.observe(h, tick); free3.observe(h, tick); });

        // mux div 1: same steps, a received pulse applies on one of the next local ticks
        expectTrue(s0.steps.size() + 1 >= m0.steps.size());
        for (size_t i = 0; i < m0.steps.size() && i < s0.steps.size(); ++i) {
            expectEqual(s0.steps[i], m0.steps[i]);
            expectTrue(s0.ticks[i] >= m0.ticks[i] && s0.ticks[i] <= m0.ticks[i] + 3);
        }
        // mux div 2: a step on every second received pulse (= every second step of the mux div 1 track).
        // Note: the master times mux div > 1 steps as clockValue * 8 * muxDiv ticks, so a speed change inside
        // such a step makes the two units differ until the next common pulse (master m1: 0 96 288 384 ...,
        // slave s1: 1 97 241 385 ...)
        expectTrue(s1.steps.size() >= 6);
        for (size_t i = 0; i < s1.steps.size() && 2 * i < s0.ticks.size(); ++i) {
            expectEqual(s1.steps[i], int(i));
            expectEqual(s1.ticks[i], s0.ticks[2 * i]);
        }
        (void)m1;
        // free track runs from the local tempo at its own 1/16
        expectTrue(free3.rises.size() >= 10);
        for (auto i : intervals(free3.rises)) expectEqual(i, Sixteenth);

        h.project().clockSetup().setMode(ClockSetup::Mode::Auto);
        h.simulator->wait(10);
    }

    CASE("MuxSlave freeze: position and cv hold, gate retriggers per pulse, then resumes") {
        Harness &h = midiHarness();
        auto &freeze = h.project().muxSection().freezeSequence(0);
        freeze.setStep(2, true);
        freeze.setStep(3, true);

        h.run(Sixteenth * 7, [] (uint32_t) {});
        auto feed = h.midi.events;

        freeze.clear();
        h.project().clockSetup().setMode(ClockSetup::Mode::MuxSlave);
        h.simulator->wait(10);

        GateRecorder r { 0 };
        std::vector<int> steps;
        std::vector<float> cvs;
        h.runSlave(feed, Sixteenth * 7, [&] (uint32_t tick) {
            size_t before = r.rises.size();
            r.observe(h, tick);
            if (r.rises.size() != before) {
                const auto &e = h.trackEngine(0).as<NoteTrackEngine>();
                steps.push_back(e.currentStep());
                cvs.push_back(e.cvOutput(0));
            }
        });

        std::vector<int> expectedSteps = { 0, 1, 1, 1, 2, 3 };
        expectTrue(steps.size() >= expectedSteps.size());
        for (size_t i = 0; i < expectedSteps.size() && i < steps.size(); ++i) {
            expectEqual(steps[i], expectedSteps[i]);
        }
        for (auto i : intervals(r.rises)) {
            expectTrue(i >= Sixteenth - 3 && i <= Sixteenth + 3);
        }
        expectTrue(cvs.size() >= 5);
        expectEqual(cvs[2], cvs[1]);
        expectEqual(cvs[3], cvs[1]);
        expectTrue(cvs[4] != cvs[1]);

        h.project().clockSetup().setMode(ClockSetup::Mode::Auto);
        h.simulator->wait(10);
    }

    CASE("MuxSlave reset: master and slave both on step 1 after the reset") {
        Harness &h = midiHarness();
        h.project().muxSection().setResetMeasure(1);
        auto &clock = h.project().muxSection().clockSequence(0);
        for (int s = 0; s < CONFIG_STEP_COUNT; ++s) clock.setStep(s, 5);
        const uint32_t bar = h.engine().measureDivisor();

        StepTrace m { 0 };
        h.run(bar + 200, [&] (uint32_t tick) { m.observe(h, tick); });
        auto feed = h.midi.events;

        // slave does not use its own reset measure
        h.project().muxSection().setResetMeasure(0);
        h.project().clockSetup().setMode(ClockSetup::Mode::MuxSlave);
        h.simulator->wait(10);

        StepTrace sl { 0 };
        h.runSlave(feed, bar + 200, [&] (uint32_t tick) { sl.observe(h, tick); });

        // the step played around the reset tick is step 1 (index 0) on both
        auto stepAfter = [] (const StepTrace &r, uint32_t from) {
            for (size_t i = 0; i < r.ticks.size(); ++i) {
                if (r.ticks[i] >= from) return r.steps[i];
            }
            return -1;
        };
        expectEqual(stepAfter(m, bar), 0);
        expectEqual(stepAfter(sl, bar), 0);
        // without the received reset, the slave would be on step 20 % 16 = 4 there
        size_t n = std::min(m.steps.size(), sl.steps.size());
        expectTrue(n > 20);
        for (size_t i = 0; i < n; ++i) expectEqual(sl.steps[i], m.steps[i]);

        h.project().clockSetup().setMode(ClockSetup::Mode::Auto);
        h.simulator->wait(10);
    }

    CASE("MuxSlave timeout: no clock note for 2 s releases freeze and gates") {
        Harness &h = midiHarness();
        auto &freeze = h.project().muxSection().freezeSequence(0);
        for (int s = 0; s < CONFIG_STEP_COUNT; ++s) freeze.setStep(s, true);
        // long gates, so a gate is open when the feed stops
        for (int s = 0; s < CONFIG_STEP_COUNT; ++s) h.project().noteSequence(0, 0).step(s).setLength(NoteSequence::Length::Max);

        h.run(Sixteenth * 4, [] (uint32_t) {});
        auto feed = h.midi.events;

        freeze.clear();
        h.project().clockSetup().setMode(ClockSetup::Mode::MuxSlave);
        h.simulator->wait(10);

        // feed only the first 3 sixteenths (the cable is unplugged after that, no freeze note off arrives)
        bool frozenWhileFed = false;
        uint32_t lastFedTick = Sixteenth * 3;
        h.runSlave(feed, Sixteenth * 3 + 20, [&] (uint32_t tick) {
            if (tick > Sixteenth * 2 && tick <= lastFedTick) frozenWhileFed |= h.engine().muxEngine().frozen();
        }, lastFedTick, false);
        expectTrue(frozenWhileFed);

        // 1.5 s later still frozen (gate held until the timeout), after 2 s released
        h.simulator->wait(1500);
        expectTrue(h.engine().muxEngine().frozen());
        h.simulator->wait(700);
        expectFalse(h.engine().muxEngine().frozen());
        expectFalse(h.trackEngine(0).gateOutput(0));
        // the local transport keeps running, only the mux tracks were silenced
        expectTrue(h.engine().state().running());

        h.simulator->sendMidi(0, MidiMessage(MidiMessage::Stop));
        h.simulator->wait(10);
        h.project().clockSetup().setMode(ClockSetup::Mode::Auto);
        h.simulator->wait(10);
    }

    CASE("MuxSlave slow clock (1/1 at 120 BPM, clock notes 2 s apart): freeze stays on") {
        Harness &h = midiHarness();
        auto &clock = h.project().muxSection().clockSequence(0);
        auto &freeze = h.project().muxSection().freezeSequence(0);
        for (int s = 0; s < CONFIG_STEP_COUNT; ++s) {
            clock.setStep(s, 96);
            freeze.setStep(s, true);
        }

        // 10 s on the master: clock notes every 768 ticks (2 s), one freeze note on at the start
        const uint32_t until = 3840;
        h.run(until, [] (uint32_t) {});
        auto feed = h.midi.events;

        clock.clearSteps();
        freeze.clear();
        h.project().clockSetup().setMode(ClockSetup::Mode::MuxSlave);
        h.simulator->wait(10);

        uint32_t firstFrozen = 0, offTicks = 0;
        bool seen = false;
        h.runSlave(feed, until, [&] (uint32_t tick) {
            bool frozen = h.engine().muxEngine().frozen();
            if (frozen && !seen) { seen = true; firstFrozen = tick; }
            if (seen && !frozen) ++offTicks;
        });
        expectTrue(seen);
        expectTrue(firstFrozen <= 2);
        if (offTicks) printf("slow clock: freeze off for %u ticks\n", offTicks);
        expectEqual(offTicks, 0u);

        h.project().clockSetup().setMode(ClockSetup::Mode::Auto);
        h.simulator->wait(10);
    }

    CASE("MuxSlave stop releases freeze and gates") {
        Harness &h = midiHarness();
        auto &freeze = h.project().muxSection().freezeSequence(0);
        for (int s = 0; s < CONFIG_STEP_COUNT; ++s) freeze.setStep(s, true);
        for (int s = 0; s < CONFIG_STEP_COUNT; ++s) h.project().noteSequence(0, 0).step(s).setLength(NoteSequence::Length::Max);

        h.run(Sixteenth * 3, [] (uint32_t) {});
        auto feed = h.midi.events;
        // keep only what was sent while running (the master's stop releases the freeze note itself)
        std::vector<MidiRecorder::Event> running;
        for (const auto &e : feed) if (e.tick < Sixteenth * 3) running.push_back(e);

        freeze.clear();
        h.project().clockSetup().setMode(ClockSetup::Mode::MuxSlave);
        h.simulator->wait(10);

        bool frozen = false, gate = false;
        h.runSlave(running, Sixteenth * 3 - 10, [&] (uint32_t) {
            frozen = h.engine().muxEngine().frozen();
            gate |= h.trackEngine(0).gateOutput(0);
        }, 0xffffffff, false);
        expectTrue(frozen);
        expectTrue(gate);

        h.simulator->sendMidi(0, MidiMessage(MidiMessage::Stop));
        h.simulator->wait(10);
        expectFalse(h.engine().state().running());
        expectFalse(h.engine().muxEngine().frozen());
        expectFalse(h.trackEngine(0).gateOutput(0));

        h.project().clockSetup().setMode(ClockSetup::Mode::Auto);
        h.simulator->wait(10);
    }

    CASE("MuxSlave follows the master's freeze probability rolls, never rolls itself") {
        Harness &h = midiHarness();
        auto &freeze = h.project().muxSection().freezeSequence(0);
        freeze.setLastStep(0);
        freeze.setStep(0, true);
        freeze.setProbability(0, 7);

        // master
        std::vector<uint32_t> masterRises, masterFalls;
        bool last = false;
        h.run(Sixteenth * 64, [&] (uint32_t tick) {
            bool frozen = h.engine().muxEngine().frozen();
            if (frozen && !last) masterRises.push_back(tick);
            if (!frozen && last) masterFalls.push_back(tick);
            last = frozen;
        });
        auto feed = h.midi.events;
        expectTrue(masterRises.size() >= 4);
        expectEqual(h.midi.ticks(true, FreezeNote).size(), masterRises.size());

        // slave: its own freeze step at 100% would always freeze if it rolled or ran locally
        freeze.setProbability(0, MuxFreezeSequence::Probability::Max);
        h.project().clockSetup().setMode(ClockSetup::Mode::MuxSlave);
        h.simulator->wait(10);

        std::vector<uint32_t> slaveRises, slaveFalls;
        last = false;
        h.runSlave(feed, Sixteenth * 64, [&] (uint32_t tick) {
            bool frozen = h.engine().muxEngine().frozen();
            if (frozen && !last) slaveRises.push_back(tick);
            if (!frozen && last) slaveFalls.push_back(tick);
            last = frozen;
        }, 0xffffffff, false);

        // a master freeze on the last ticks of the run reaches the slave after its run ended: not compared
        while (!masterRises.empty() && masterRises.back() + 3 >= Sixteenth * 64) {
            masterRises.pop_back();
        }
        while (!slaveRises.empty() && !masterRises.empty() && slaveRises.back() > masterRises.back() + 3) {
            slaveRises.pop_back();
        }
        expectEqual(slaveRises.size(), masterRises.size());
        for (size_t i = 0; i < slaveRises.size() && i < masterRises.size(); ++i) {
            expectTrue(slaveRises[i] >= masterRises[i] && slaveRises[i] <= masterRises[i] + 3);
        }
        for (size_t i = 0; i < slaveFalls.size() && i < masterFalls.size(); ++i) {
            expectTrue(slaveFalls[i] >= masterFalls[i] && slaveFalls[i] <= masterFalls[i] + 3);
        }

        h.simulator->sendMidi(0, MidiMessage(MidiMessage::Stop));
        h.simulator->wait(10);
        h.project().clockSetup().setMode(ClockSetup::Mode::Auto);
        h.simulator->wait(10);
    }

    CASE("MuxSlave: changed channel and notes on both units stay in sync, mismatch is ignored") {
        Harness &h = midiHarness();
        auto &midi = h.project().muxSection().midi();
        midi.setOutChannel(2);
        midi.setOutNote(MuxMidiConfig::Clock, 60);

        StepTrace m { 0 };
        h.run(Sixteenth * 6, [&] (uint32_t tick) { m.observe(h, tick); });
        auto feed = h.midi.events;

        h.project().clockSetup().setMode(ClockSetup::Mode::MuxSlave);
        // receive settings still on the defaults: nothing steps
        h.simulator->wait(10);
        StepTrace none { 0 };
        h.runSlave(feed, Sixteenth * 6, [&] (uint32_t tick) { none.observe(h, tick); });
        expectEqual(none.steps.size(), size_t(0));

        midi.setInChannel(2);
        midi.setInNote(MuxMidiConfig::Clock, 60);
        h.simulator->wait(10);
        StepTrace sl { 0 };
        h.runSlave(feed, Sixteenth * 6, [&] (uint32_t tick) { sl.observe(h, tick); });
        size_t n = std::min(m.steps.size(), sl.steps.size());
        expectTrue(n >= 6);
        for (size_t i = 0; i < n; ++i) expectEqual(sl.steps[i], m.steps[i]);

        h.project().clockSetup().setMode(ClockSetup::Mode::Auto);
        h.simulator->wait(10);
    }

    //----------------------------------------
    // SD Random page (doc/SD_RANDOM_SPEC.md): driven through the simulated front panel
    //----------------------------------------

    CASE("sd random page: page + S7 / T6 / T7, selection, GO, cancel, encoder confirm; note page keeps its page + S7 undo") {
        Harness &h = harness();
        auto &pages = h.app->ui.pages();
        auto &project = h.project();
        project.clear();
        for (int track = 4; track < 8; ++track) {
            project.setTrackMode(track, Track::TrackMode::Curve);
        }
        project.setTrackMode(1, Track::TrackMode::Curve);   // wrong type in slot 2
        h.simulator->wait(20);
        auto &note = project.track(0).noteTrack().sequence(0);
        for (int i = 0; i < CONFIG_STEP_COUNT; ++i) {
            note.step(i).setNote(i % 7);
        }
        const auto noteBefore = note;
        const auto velBefore = project.velMod().sequence(0, 0, VelModSection::Kind::Vel);
        const auto curve5Before = project.track(4).curveTrack().sequence(0);
        const auto curve6Before = project.track(5).curveTrack().sequence(0);
        auto noteChanged = [&] {
            for (int i = 0; i < CONFIG_STEP_COUNT; ++i) {
                if (!(note.step(i) == noteBefore.step(i))) return true;
            }
            return false;
        };
        auto velChanged = [&] {
            const auto &vel = project.velMod().sequence(0, 0, VelModSection::Kind::Vel);
            for (int i = 0; i < CONFIG_STEP_COUNT; ++i) {
                if (vel[i].raw() != velBefore[i].raw()) return true;
            }
            return false;
        };
        auto curveChanged = [&] (int track, const CurveSequence &before) {
            for (int i = 0; i < CONFIG_STEP_COUNT; ++i) {
                if (!(project.track(track).curveTrack().sequence(0).step(i) == before.step(i))) return true;
            }
            return false;
        };

        // shortcuts: S7 opens SD Random, T6 / T7 still the mux pages
        showPage(h, PageKeyMap::SdRandom);
        expectTrue(h.app->ui.topPage() == &pages.sdRandom);
        showPage(h, PageKeyMap::MuxClock);
        expectTrue(h.app->ui.topPage() == &pages.muxClock);
        showPage(h, PageKeyMap::MuxFreeze);
        expectTrue(h.app->ui.topPage() == &pages.muxFreeze);
        showPage(h, PageKeyMap::SdRandom);
        expectTrue(h.app->ui.topPage() == &pages.sdRandom);

        // nothing selected: GO asks nothing
        pressKey(h, Key::F4);
        expectTrue(h.app->ui.topPage() == &pages.sdRandom);

        // track 1 and 5 selected, track 2 (curve in slot 2) can't be; GO, then cancel with another button
        pressKey(h, Key::Track0);
        pressKey(h, Key::Track4);
        pressKey(h, Key::Track1);
        pressKey(h, Key::F4);
        expectTrue(h.app->ui.topPage() == &pages.confirmation);
        pressKey(h, Key::Track2);
        expectTrue(h.app->ui.topPage() == &pages.sdRandom);
        expectFalse(noteChanged());
        expectFalse(velChanged());
        expectFalse(curveChanged(4, curve5Before));

        // GO, encoder press confirms: tracks 1 and 5 change (track 1's notes don't), track 6 doesn't
        pressKey(h, Key::F4);
        expectTrue(h.app->ui.topPage() == &pages.confirmation);
        h.simulator->wait(350);
        encoderButton(h, true);
        encoderButton(h, false);
        h.simulator->wait(10);
        expectTrue(h.app->ui.topPage() == &pages.sdRandom);
        for (int i = 0; i < CONFIG_STEP_COUNT; ++i) {
            expectEqual(note.step(i).note(), noteBefore.step(i).note());
        }
        expectTrue(noteChanged());      // gates
        expectTrue(velChanged());
        expectTrue(curveChanged(4, curve5Before));
        expectFalse(curveChanged(5, curve6Before));

        // F4 REVERT: everything back
        pressKey(h, Key::F3);
        expectFalse(noteChanged());
        expectFalse(velChanged());
        expectFalse(curveChanged(4, curve5Before));

        // F3 OPTIONS: track 3, second row (gate density) + 1, back
        pressKey(h, Key::F2);
        expectTrue(h.app->ui.topPage() == &pages.sdRandomOptions);
        pressKey(h, Key::Track2);
        h.simulator->rotateEncoder(1);
        h.simulator->wait(5);
        encoderButton(h, true);
        encoderButton(h, false);
        h.simulator->rotateEncoder(1);
        h.simulator->wait(5);
        expectEqual(int(project.sdRandomOptions().noteTrack(2).density), 51);
        expectEqual(int(project.sdRandomOptions().noteTrack(0).density), 50);
        // the shape lists draw without trouble, from the first to the last row
        for (int f : { Key::F1, Key::F2 }) {
            pressKey(h, f);
            for (int i = 0; i < 45; ++i) { h.simulator->rotateEncoder(1); h.simulator->wait(5); }
        }
        pressKey(h, Key::F4);
        expectTrue(h.app->ui.topPage() == &pages.sdRandom);

        // choosing another page from the options leaves both
        pressKey(h, Key::F2);
        expectTrue(h.app->ui.topPage() == &pages.sdRandomOptions);
        showPage(h, PageKeyMap::Project);
        expectTrue(h.app->ui.topPage() == &pages.project);

        // the note step page keeps page + S7 (undo)
        project.setSelectedTrackIndex(0);
        showPage(h, PageKeyMap::SequenceEdit);
        expectTrue(h.app->ui.topPage() == &pages.noteSequenceEdit);
        showPage(h, PageKeyMap::SdRandom);
        expectTrue(h.app->ui.topPage() == &pages.noteSequenceEdit);
        project.clear();
        h.simulator->wait(10);
    }

    //----------------------------------------
    // MuxSlave stress (slave stops reacting after a while): a generated master feed with varied play.
    // MUX_STRESS_MINUTES sets the simulated length (default 3 minutes).
    //----------------------------------------

    CASE("MuxSlave stress: varied clock / reset / freeze / gaps / real-time bytes, the slave never stays stuck") {
        Harness &h = midiHarness();
        auto &project = h.project();
        auto &cfg = project.muxSection().midi();
        auto &mux = h.engine().muxEngine();
        project.clockSetup().setMode(ClockSetup::Mode::MuxSlave);
        // mux div: track 1 = 1 (stuck detector), the others vary
        const int divs[CONFIG_TRACK_COUNT] = { 1, 2, 3, 4, 5, 8, 13, 16 };
        for (int t = 0; t < CONFIG_TRACK_COUNT; ++t) project.track(t).setMuxDiv(divs[t]);
        h.simulator->wait(10);

        int minutes = 3;
        if (const char *env = getenv("MUX_STRESS_MINUTES")) minutes = std::max(1, atoi(env));
        const uint64_t totalMs = uint64_t(minutes) * 60000;

        const int channel = cfg.inChannel();
        const int clockNote = cfg.inNote(MuxMidiConfig::Clock);
        const int resetNote = cfg.inNote(MuxMidiConfig::Reset);
        const int freezeNote = cfg.inNote(MuxMidiConfig::Freeze);
        auto send = [&] (const MidiMessage &m) { h.simulator->sendMidi(0, m); };

        Random rng(1234);
        auto chance = [&] (int perMillion) { return int(rng.nextRange(1000000)) < perMillion; };
        const int values[] = { 1, 2, 3, 4, 6, 8, 12, 16, 24, 32, 48, 64, 96 };

        // master model (times in ms)
        float masterBpm = 120.f;
        auto tickMs = [&] { return 60000.0 / (double(masterBpm) * 192.0); };
        int clockValue = 6;
        double nextPulse = 50, clockOffAt = -1, nextRealTime = 0;
        bool frozen = false;
        double gapUntil = -1;

        send(MidiMessage(MidiMessage::Stop));
        h.simulator->wait(10);
        mux.clearStats();
        send(MidiMessage(MidiMessage::Start));
        h.simulator->wait(10);

        uint32_t sentOns = 0;
        uint32_t lastSteps = h.trackEngine(0).muxSteps();
        uint32_t onsSinceStep = 0;
        double lastStepMs = 0;
        uint32_t stuckEvents = 0, gaps = 0, rateChanges = 0, resets = 0, freezes = 0, lostOffs = 0, strayStops = 0;
        uint32_t trackStepsAtStart[CONFIG_TRACK_COUNT];
        for (int t = 0; t < CONFIG_TRACK_COUNT; ++t) trackStepsAtStart[t] = h.trackEngine(t).muxSteps();

        for (uint64_t ms = 0; ms < totalMs; ++ms) {
            double now = double(ms);
            bool inGap = now < gapUntil;

            // occasional long silence: no clock, no notes (timeout must fire and recover)
            if (!inGap && chance(20)) {             // about every 50 s
                gapUntil = now + 2100 + rng.nextRange(6000);
                ++gaps;
                inGap = true;
            }
            // rate changes at any moment (mid-pulse), tempo changes now and then
            if (chance(400)) { clockValue = values[rng.nextRange(13)]; ++rateChanges; }
            if (chance(30)) masterBpm = 40.f + rng.nextRange(160);

            if (!inGap) {
                // clock note-off half a pulse after the note-on, sometimes lost
                if (clockOffAt >= 0 && now >= clockOffAt) {
                    if (chance(10000)) ++lostOffs; else send(MidiMessage::makeNoteOff(channel, clockNote));
                    clockOffAt = -1;
                }
                if (now >= nextPulse) {
                    // reset on the same tick as the clock note, before it
                    if (chance(30000)) {
                        send(MidiMessage::makeNoteOn(channel, resetNote, 127));
                        send(MidiMessage::makeNoteOff(channel, resetNote));
                        ++resets;
                    }
                    // the previous clock note is released first (as the master does)
                    if (clockOffAt >= 0) send(MidiMessage::makeNoteOff(channel, clockNote));
                    send(MidiMessage::makeNoteOn(channel, clockNote, 127));
                    ++sentOns;
                    ++onsSinceStep;
                    double interval = clockValue * 8 * tickMs();
                    clockOffAt = now + std::max(1.0, interval / 2);
                    nextPulse = now + std::max(1.0, interval);
                    // freeze edges on pulses
                    if (chance(frozen ? 150000 : 30000)) {
                        frozen = !frozen;
                        send(frozen ? MidiMessage::makeNoteOn(channel, freezeNote, 127) : MidiMessage::makeNoteOff(channel, freezeNote));
                        ++freezes;
                    }
                }
                // MIDI clock bytes (24 ppqn) and active sensing between the notes
                if (now >= nextRealTime) {
                    send(MidiMessage(MidiMessage::Tick));
                    if (chance(50000)) send(MidiMessage(MidiMessage::ActiveSensing));
                    // a stray (damaged) stop byte now and then: the slave must continue on its own
                    if (chance(800)) { send(MidiMessage(MidiMessage::Stop)); ++strayStops; }
                    nextRealTime = now + 8 * tickMs();
                }
            } else {
                // the master's own pulses keep going during the silence (only the cable is quiet)
                if (now >= nextPulse) nextPulse = now + std::max(1.0, clockValue * 8 * tickMs());
                clockOffAt = -1;
                onsSinceStep = 0;
            }

            h.simulator->wait(1);

            uint32_t steps = h.trackEngine(0).muxSteps();
            if (steps != lastSteps) {
                lastSteps = steps;
                onsSinceStep = 0;
                lastStepMs = now;
            }
            // stuck: several clock notes over more than a second and track 1 (mux div 1) did not step
            if (onsSinceStep >= 8 && now - lastStepMs > 1000) {
                ++stuckEvents;
                const auto &st = mux.stats();
                const auto &cs = h.engine().clock().muxSlaveStats();
                printf("STUCK at %.1f s: running %d timedOut %d frozen %d pending %d silence %.2f period %u | "
                       "sent %u ons %u offs %u stopped %u dropped %u pulses %u resets %u timeouts %u | "
                       "start %u stop %u cont %u | trk1 cnt %d steps %u\n",
                       now / 1000, int(h.engine().state().running()), int(mux.remoteTimedOut()), int(mux.frozen()),
                       mux.remotePendingPulses(), mux.remoteSilence(), unsigned(mux.remotePeriod()),
                       sentOns, st.clockOns, st.clockOffs, st.clockOnsStopped, st.clockOnsDropped, st.pulses, st.resets,
                       st.timeouts, cs.starts, cs.stops, cs.continues, h.trackEngine(0).muxPulseCount(), steps);
                onsSinceStep = 0;
                lastStepMs = now;
                if (stuckEvents > 5) break;
            }
        }

        const auto &st = mux.stats();
        printf("stress %d min: sent %u clock ons, received %u, pulses %u, timeouts %u, gaps %u, rate changes %u, "
               "resets %u, freeze edges %u, lost offs %u, dropped %u, stray stops %u, resumes %u, ignored %u, stuck %u\n",
               minutes, sentOns, st.clockOns, st.pulses, st.timeouts, gaps, rateChanges, resets, freezes, lostOffs,
               st.clockOnsDropped, strayStops, st.resumes, st.clockOnsStopped, stuckEvents);
        for (int t = 0; t < CONFIG_TRACK_COUNT; ++t) {
            printf("  track %d div %d: %u steps\n", t + 1, divs[t], h.trackEngine(t).muxSteps() - trackStepsAtStart[t]);
        }

        expectEqual(stuckEvents, 0u);
        expectEqual(st.clockOns, sentOns);
        expectTrue(st.pulses + st.clockOnsDropped + st.clockOnsStopped >= sentOns - 2);
        expectTrue(strayStops == 0 || st.resumes > 0);

        send(MidiMessage(MidiMessage::Stop));
        h.simulator->wait(10);
        project.clockSetup().setMode(ClockSetup::Mode::Auto);
        h.simulator->wait(10);
    }

    CASE("MuxSlave stress with the real master: master edits for minutes, its MIDI feeds the slave, nothing stays stuck") {
        Harness &h = midiHarness();
        auto &project = h.project();
        auto &mux = h.engine().muxEngine();
        int minutes = 3;
        if (const char *env = getenv("MUX_STRESS_MINUTES")) minutes = std::max(1, atoi(env));
        const uint32_t totalMs = uint32_t(minutes) * 60000;
        Random rng(777);
        auto chance = [&] (int perMillion) { return int(rng.nextRange(1000000)) < perMillion; };
        const int values[] = { 1, 2, 3, 4, 6, 8, 12, 16, 24, 32, 48, 64, 96 };

        // master: varied clock speed / freeze sequences in every pattern, mux reset measure
        for (int p = 0; p < CONFIG_PATTERN_COUNT; ++p) {
            auto &clock = project.muxSection().clockSequence(p);
            auto &freeze = project.muxSection().freezeSequence(p);
            for (int st = 0; st < CONFIG_STEP_COUNT; ++st) {
                clock.setStep(st, values[rng.nextRange(13)]);
                freeze.setStep(st, rng.nextRange(5) == 0);
            }
            clock.setLastStep(rng.nextRange(16));
            freeze.setLastStep(rng.nextRange(16));
            clock.setFreezeMuxClk(rng.nextRange(2));
        }
        project.muxSection().setResetMeasure(2);
        h.simulator->wait(10);

        // record the master's notes with the time in ms
        uint32_t msNow = 0;
        h.midi.currentTick = [&] () { return msNow; };
        h.midi.events.clear();
        mux.clearStats();
        h.engine().clockStart();
        for (msNow = 0; msNow < totalMs; ++msNow) {
            if (chance(500)) {
                auto &clock = project.muxSection().clockSequence(project.muxPatternIndex());
                clock.setStep(rng.nextRange(16), values[rng.nextRange(13)]);
            }
            if (chance(300)) {
                auto &freeze = project.muxSection().freezeSequence(project.muxPatternIndex());
                int st = rng.nextRange(16);
                freeze.setStep(st, !freeze.step(st));
            }
            if (chance(50)) project.muxSection().clockSequence(project.muxPatternIndex()).setFreezeMuxClk(rng.nextRange(2));
            if (chance(30)) project.setTempo(40 + rng.nextRange(160));
            if (chance(60)) project.playState().selectPattern(rng.nextRange(CONFIG_PATTERN_COUNT));
            h.simulator->wait(1);
        }
        h.engine().clockStop();
        h.simulator->wait(10);
        const auto master = mux.stats();
        printf("master %d min: clock ons %u offs %u on-while-on %u\n", minutes, master.sentClockOns, master.sentClockOffs, master.sentOnWhileOn);
        expectTrue(master.sentClockOns - master.sentClockOffs <= 1);

        std::vector<MidiRecorder::Event> feed;
        for (const auto &e : h.midi.events) {
            if (e.port == 0 && !e.message.isRealTimeMessage()) feed.push_back(e);
        }
        // on the cable every clock note-on follows a note-off (a note still on is released first)
        {
            int clockOut = project.muxSection().midi().outNote(MuxMidiConfig::Clock);
            bool on = false;
            uint32_t doubleOns = 0;
            for (const auto &e : feed) {
                if (e.message.note() != clockOut || !(e.message.isNoteOn() || e.message.isNoteOff())) continue;
                bool isOn = e.message.isNoteOn() && e.message.velocity() > 0;
                if (isOn && on) ++doubleOns;
                on = isOn;
            }
            expectEqual(doubleOns, 0u);
        }
        h.midi.currentTick = [&h] () { return h.engine().tick(); };

        // slave: same project, MuxSlave, tempo 120; the feed is replayed in real time with MIDI clock bytes in between
        project.setTempo(120);
        project.clockSetup().setMode(ClockSetup::Mode::MuxSlave);
        h.simulator->wait(10);
        h.simulator->sendMidi(0, MidiMessage(MidiMessage::Stop));
        h.simulator->wait(10);
        mux.clearStats();
        h.simulator->sendMidi(0, MidiMessage(MidiMessage::Start));
        h.simulator->wait(10);

        size_t next = 0;
        uint32_t sentOns = 0, onsSinceStep = 0, stuck = 0, lastSteps = h.trackEngine(0).muxSteps(), lastStepMs = 0;
        int clockNote = project.muxSection().midi().inNote(MuxMidiConfig::Clock);
        for (uint32_t ms = 0; ms < totalMs + 100; ++ms) {
            while (next < feed.size() && feed[next].tick <= ms) {
                const auto &m = feed[next++].message;
                h.simulator->sendMidi(0, m);
                if (m.isNoteOn() && m.velocity() > 0 && m.note() == clockNote) { ++sentOns; ++onsSinceStep; }
            }
            if (ms % 5 == 0) h.simulator->sendMidi(0, MidiMessage(MidiMessage::Tick));
            h.simulator->wait(1);
            uint32_t steps = h.trackEngine(0).muxSteps();
            if (steps != lastSteps) { lastSteps = steps; onsSinceStep = 0; lastStepMs = ms; }
            if (onsSinceStep >= 8 && ms - lastStepMs > 1000) {
                ++stuck;
                printf("STUCK at %.1f s: running %d timedOut %d pending %d\n", ms / 1000.f, int(h.engine().state().running()),
                       int(mux.remoteTimedOut()), mux.remotePendingPulses());
                onsSinceStep = 0;
                lastStepMs = ms;
                if (stuck > 5) break;
            }
        }
        const auto &st = mux.stats();
        printf("slave: fed %u clock ons, received %u, pulses %u, resets %u, timeouts %u, dropped %u, stuck %u\n",
               sentOns, st.clockOns, st.pulses, st.resets, st.timeouts, st.clockOnsDropped, stuck);
        expectEqual(stuck, 0u);
        expectEqual(st.clockOns, sentOns);

        h.simulator->sendMidi(0, MidiMessage(MidiMessage::Stop));
        h.simulator->wait(10);
        project.clockSetup().setMode(ClockSetup::Mode::Auto);
        project.setTempo(120);
        h.simulator->wait(10);
    }

    CASE("MuxSlave resume: a stray stop is continued by the next clock note (positions kept), a real stop stays stopped, stop + start order") {
        Harness &h = midiHarness();
        auto &project = h.project();
        auto &mux = h.engine().muxEngine();
        auto &cfg = project.muxSection().midi();
        project.clockSetup().setMode(ClockSetup::Mode::MuxSlave);
        h.simulator->wait(10);
        const int channel = cfg.inChannel();
        const int clockNote = cfg.inNote(MuxMidiConfig::Clock);
        auto send = [&] (const MidiMessage &m) { h.simulator->sendMidi(0, m); };
        auto pulse = [&] {
            send(MidiMessage::makeNoteOn(channel, clockNote, 127));
            h.simulator->wait(50);
            send(MidiMessage::makeNoteOff(channel, clockNote));
            h.simulator->wait(75);
        };
        auto step = [&] { return h.trackEngine(0).as<NoteTrackEngine>().currentStep(); };

        send(MidiMessage(MidiMessage::Stop));
        h.simulator->wait(200);
        send(MidiMessage(MidiMessage::Start));
        h.simulator->wait(10);
        mux.clearStats();
        const uint32_t clockResumesBefore = h.engine().clock().muxSlaveStats().resumes;
        for (int i = 0; i < 5; ++i) pulse();
        expectEqual(step(), 4);

        // stray stop: the clock note right after it (under 100 ms) is ignored, the next one continues from step 6
        send(MidiMessage(MidiMessage::Stop));
        h.simulator->wait(20);
        expectFalse(h.engine().state().running());
        send(MidiMessage::makeNoteOn(channel, clockNote, 127));
        h.simulator->wait(50);
        send(MidiMessage::makeNoteOff(channel, clockNote));
        h.simulator->wait(75);
        expectFalse(h.engine().state().running());
        expectEqual(mux.stats().clockOnsStopped, 1u);
        pulse();
        expectTrue(h.engine().state().running());
        expectEqual(mux.stats().resumes, 1u);
        expectEqual(h.engine().clock().muxSlaveStats().resumes - clockResumesBefore, 1u);
        expectEqual(step(), 5);     // continued (step 1 would mean a restart)
        pulse();
        expectEqual(step(), 6);

        // a real stop: the master sends no clock note-ons afterwards, the slave stays stopped
        send(MidiMessage(MidiMessage::Stop));
        send(MidiMessage::makeNoteOff(channel, clockNote));
        h.simulator->wait(2000);
        expectFalse(h.engine().state().running());

        // stop and start handled in the same engine update: the last one wins
        send(MidiMessage(MidiMessage::Start));
        h.simulator->wait(10);
        expectTrue(h.engine().state().running());
        send(MidiMessage(MidiMessage::Stop));
        send(MidiMessage(MidiMessage::Start));
        h.simulator->wait(10);
        expectTrue(h.engine().state().running());
        send(MidiMessage(MidiMessage::Start));
        send(MidiMessage(MidiMessage::Stop));
        h.simulator->wait(10);
        expectFalse(h.engine().state().running());

        project.clockSetup().setMode(ClockSetup::Mode::Auto);
        h.simulator->wait(10);
    }

    // doc/STUTTER_LOOP_SPEC.md, 2: loops of the last N steps
    struct LoopRun {
        std::vector<std::pair<uint32_t, int>> gateSteps;    // gate rise tick, step playing
        std::vector<std::pair<uint32_t, float>> cvs;
        std::vector<uint32_t> clockOut;
    };
    // track 1 note track (16 steps, step 2 at tick 96, one step every 48 ticks), stutter set / released at given ticks
    auto loopRun = [] (Harness &h, std::vector<std::pair<uint32_t, int>> stutterAt, uint32_t until,
                       std::function<void(NoteSequence &)> setup = nullptr) {
        h.clearProject();
        h.setupNoteTracks();
        if (setup) setup(h.project().noteSequence(0, 0));
        h.simulator->wait(10);
        LoopRun result;
        GateRecorder r { 0 };
        size_t next = 0;
        h.run(until, [&] (uint32_t tick) {
            while (next < stutterAt.size() && stutterAt[next].first <= tick) {
                h.engine().muxEngine().setStutter(stutterAt[next].second);
                ++next;
            }
            size_t before = r.rises.size();
            r.observe(h, tick);
            if (r.rises.size() != before) {
                result.gateSteps.push_back({ tick, h.trackEngine(0).as<NoteTrackEngine>().currentStep() });
            }
        });
        h.engine().muxEngine().setStutter(0);
        return result;
    };
    auto stepsBetween = [] (const LoopRun &run, uint32_t from, uint32_t to) {
        std::vector<int> result;
        for (auto &g : run.gateSteps) if (g.first >= from && g.first < to) result.push_back(g.second);
        return result;
    };
    auto printSteps = [] (const char *name, const std::vector<int> &steps) {
        printf("%s:", name);
        for (int s : steps) printf(" %d", s);
        printf("\n");
    };

    CASE("loop: stutter 3 replays the last 3 steps, then continues after the step it started on") {
        Harness &h = harness();
        // steps 0..5 at 0..240, stutter 3 from tick 250: loop of 3, 4, 5 from 288, released at 500
        auto run = loopRun(h, { { 250, 3 }, { 500, 0 } }, 48 * 14);
        auto steps = stepsBetween(run, 0, 48 * 14);
        printSteps("stutter 3", steps);
        std::vector<int> expected = { 0, 1, 2, 3, 4, 5, 3, 4, 5, 3, 4, 6, 7, 8 };
        expectEqual(steps.size(), expected.size());
        for (size_t i = 0; i < steps.size() && i < expected.size(); ++i) expectEqual(steps[i], expected[i]);
    }

    CASE("loop: stutter 1 is the classic freeze, a length change starts a new loop at the step playing") {
        Harness &h = harness();
        auto run = loopRun(h, { { 250, 1 }, { 400, 0 } }, 48 * 12);
        auto steps = stepsBetween(run, 0, 48 * 12);
        printSteps("stutter 1", steps);
        std::vector<int> expected1 = { 0, 1, 2, 3, 4, 5, 5, 5, 5, 6, 7, 8 };
        expectEqual(steps.size(), expected1.size());
        for (size_t i = 0; i < steps.size() && i < expected1.size(); ++i) expectEqual(steps[i], expected1[i]);

        // loop of 4 (2, 3, 4, 5) from 288; at 400 (step 4 playing, entered at 384) length 2: 3, 4, 3, 4 ...
        run = loopRun(h, { { 250, 4 }, { 400, 2 }, { 600, 0 } }, 48 * 16);
        steps = stepsBetween(run, 0, 48 * 16);
        printSteps("stutter 4 -> 2", steps);
        std::vector<int> expected2 = { 0, 1, 2, 3, 4, 5, 2, 3, 4, 3, 4, 3, 4, 6, 7, 8 };
        expectEqual(steps.size(), expected2.size());
        for (size_t i = 0; i < steps.size() && i < expected2.size(); ++i) expectEqual(steps[i], expected2[i]);
    }

    // ---- VEL / MOD playheads (doc/VEL_MOD_SHAPES_DIV_SPEC.md, 3 and 4)

    // position (step + fraction) of a curve of track 1 at every tick, and the note step
    struct VelModRun {
        std::vector<int> vel, mod, note;
        std::vector<float> velFraction, modFraction;
    };
    auto velModRun = [] (Harness &h, uint32_t until, std::function<void(uint32_t)> observer = nullptr) {
        VelModRun r;
        h.simulator->wait(10);
        h.run(until, [&] (uint32_t tick) {
            const auto &track = h.trackEngine(0).as<NoteTrackEngine>();
            r.note.push_back(track.currentStep());
            r.vel.push_back(track.velModStep(VelModSection::Kind::Vel));
            r.mod.push_back(track.velModStep(VelModSection::Kind::Mod));
            r.velFraction.push_back(track.velModFraction(VelModSection::Kind::Vel));
            r.modFraction.push_back(track.velModFraction(VelModSection::Kind::Mod));
            if (observer) observer(tick);
        });
        h.engine().muxEngine().setStutter(0);
        return r;
    };
    auto velModSetup = [] (Harness &h, int velDiv, int velLength, int modDiv, int modLength) {
        h.clearProject();
        h.setupNoteTracks();
        auto &vel = h.project().velMod().settings(0, 0, VelModSection::Kind::Vel);
        auto &mod = h.project().velMod().settings(0, 0, VelModSection::Kind::Mod);
        vel.setMuxDiv(velDiv); vel.setLength(velLength);
        mod.setMuxDiv(modDiv); mod.setLength(modLength);
    };

    CASE("vel/mod playhead: VEL div 4 length 4 repeats every 16 notes, MOD length 7 drifts; note mux div has no effect") {
        Harness &h = harness();
        for (int noteDiv : { 1, 3 }) {
            velModSetup(h, 4, 4, 1, 7);
            h.project().track(0).setMuxDiv(noteDiv);
            auto r = velModRun(h, 48 * 40);
            expectTrue(r.vel.size() >= 48 * 40);
            for (size_t t = 0; t < r.vel.size(); ++t) {
                expectEqual(r.vel[t], int((t / 192) % 4));
                expectEqual(r.mod[t], int((t / 48) % 7));
                expectTrue(std::abs(r.modFraction[t] - (t % 48) / 48.f) < 1e-4f);
                expectEqual(r.note[t], int((t / (48 * noteDiv)) % 16));
            }
        }
    }

    CASE("vel/mod playhead: track on its own clock: relative to its divisor; mux reset measure restarts the curves") {
        Harness &h = harness();
        velModSetup(h, 2, 5, 1, 3);
        h.project().track(0).setClockSource(Track::ClockSource::Track);
        h.project().noteSequence(0, 0).setDivisor(24);   // 1/8: 96 ticks
        auto r = velModRun(h, 96 * 14);
        for (size_t t = 0; t < r.vel.size(); ++t) {
            expectEqual(r.vel[t], int((t / 192) % 5));
            expectEqual(r.mod[t], int((t / 96) % 3));
        }

        velModSetup(h, 3, 5, 1, 7);
        h.project().muxSection().setResetMeasure(1);     // 768 ticks
        r = velModRun(h, 768 * 2 + 100);
        for (size_t t = 0; t < r.vel.size(); ++t) {
            expectEqual(r.vel[t], int(((t % 768) / 144) % 5));
            expectEqual(r.mod[t], int(((t % 768) / 48) % 7));
        }
    }

    // ---- VEL / MOD Smooth (doc/VEL_MOD_FLAT_SMOOTH_SPEC.md, 2)

    // flat steps, value(step), on both curves of track 1; VEL out on channel 2, MOD on channel 3
    auto smoothSetup = [&] (Harness &h, int smooth, std::function<int(int)> value, int pattern = 0) {
        for (int kind = 0; kind < 2; ++kind) {
            auto &sequence = h.project().velMod().sequence(0, pattern, VM::Kind(kind));
            for (int i = 0; i < CONFIG_STEP_COUNT; ++i) {
                sequence[i].setShape(VM::Flat);
                sequence[i].setMaxValue(value(i));
            }
            h.project().velMod().settings(0, pattern, VM::Kind(kind)).setSmooth(smooth);
        }
        noteOutput(h, 0, 2, velTrack(0));
        modOutput(h, 1, 3, 0);
        h.simulator->wait(30);
        h.midi.events.clear();
    };
    // largest step between two CCs in a tick range
    auto largestStep = [] (const std::vector<MidiRecorder::Event> &cc, uint32_t from, uint32_t to) {
        int largest = 0;
        for (size_t i = 1; i < cc.size(); ++i) {
            if (cc[i].tick >= from && cc[i].tick < to) {
                largest = std::max(largest, std::abs(int(cc[i].message.controlValue()) - int(cc[i - 1].message.controlValue())));
            }
        }
        return largest;
    };

    CASE("vel/mod smooth 0: flat steps jump, one CC per change, velocities are the step values") {
        Harness &h = harness();
        h.clearProject();
        h.setupNoteTracks();
        smoothSetup(h, 0, [] (int i) { return i % 2 ? 120 : 10; });
        h.run(Sixteenth * 8 - 1, [] (uint32_t) {});
        auto cc = ccEvents(h, 3);
        expectEqual(cc.size(), size_t(8));
        for (size_t i = 0; i < cc.size(); ++i) expectEqual(int(cc[i].message.controlValue()), i % 2 ? 120 : 10);
        auto v = noteOnVelocities(h, 2);
        expectEqual(v.size(), size_t(8));
        for (size_t i = 0; i < v.size(); ++i) expectEqual(v[i], i % 2 ? 120 : 10);
    }

    CASE("vel/mod smooth: MOD glides in small steps, settles at the flat value, at most one CC per 5 ms; VEL follows") {
        Harness &h = harness();
        h.clearProject();
        h.setupNoteTracks();
        // steps 0-3 at 10, 4-15 at 110; 20 %: time constant 80 ms, a sixteenth is 125 ms
        smoothSetup(h, 20, [] (int i) { return i < 4 ? 10 : 110; });
        h.run(Sixteenth * 12 - 1, [] (uint32_t) {});
        auto cc = ccEvents(h, 3);
        expectTrue(cc.size() > 25);
        expectTrue(cc.size() <= 1500 / 5 + 2);
        expectEqual(int(cc.front().message.controlValue()), 10);
        expectEqual(int(cc.back().message.controlValue()), 110);
        expectTrue(largestStep(cc, 0, 10000) <= 12);
        uint32_t half = 0;
        for (size_t i = 1; i < cc.size(); ++i) {
            expectTrue(cc[i].tick >= 192);
            expectTrue(cc[i].message.controlValue() > cc[i - 1].message.controlValue());
            expectTrue(cc[i].tick - cc[i - 1].tick >= 1);
            if (!half && cc[i].message.controlValue() >= 73) half = cc[i].tick;
        }
        // 63 % after one time constant: 80 ms = 31 ticks
        expectTrue(half >= 192 + 27 && half <= 192 + 37);

        // the note on step 4 is still at the old value, the next ones follow the glide
        auto v = noteOnVelocities(h, 2);
        expectEqual(v.size(), size_t(12));
        for (int i = 0; i < 4; ++i) expectEqual(v[i], 10);
        expectTrue(v[4] <= 14);
        expectTrue(v[5] > 75 && v[5] < 105);
        expectTrue(v[6] > v[5]);
        expectEqual(v[11], 110);
    }

    CASE("vel/mod smooth: freeze glides on to the held value, a loop of 2 glides between the looped values") {
        Harness &h = harness();
        h.clearProject();
        h.setupNoteTracks();
        smoothSetup(h, 30, [] (int i) { return i < 4 ? 10 : i == 4 ? 110 : 20; });
        // frozen on step 4 just after it started
        h.run(Sixteenth * 16, [&] (uint32_t tick) {
            if (tick == 200) h.engine().muxEngine().setStutter(1);
        });
        h.engine().muxEngine().setStutter(0);
        auto cc = ccEvents(h, 3);
        expectTrue(cc.size() > 20);
        expectTrue(largestStep(cc, 0, 10000) <= 8);
        // still far away when the hold starts, there at the end
        int atHold = 0;
        for (const auto &e : cc) if (e.tick < 240) atHold = e.message.controlValue();
        expectTrue(atHold < 90);
        expectTrue(cc.back().message.controlValue() >= 109);

        // loop of steps 4 and 5
        smoothSetup(h, 30, [] (int i) { return i < 4 ? 10 : i == 4 ? 110 : 20; });
        h.run(Sixteenth * 16, [&] (uint32_t tick) {
            if (tick == 250) h.engine().muxEngine().setStutter(2);
        });
        h.engine().muxEngine().setStutter(0);
        cc = ccEvents(h, 3);
        expectTrue(largestStep(cc, 0, 10000) <= 8);
        int turns = 0, direction = 0;
        for (size_t i = 1; i < cc.size(); ++i) {
            if (cc[i].tick < 288) continue;
            int d = cc[i].message.controlValue() > cc[i - 1].message.controlValue() ? 1 : -1;
            if (direction && d != direction) ++turns;
            direction = d;
        }
        expectTrue(turns >= 6);
    }

    CASE("vel/mod smooth: no jump on a pattern change or mux reset; stop holds the CC, start begins at step 1's value") {
        Harness &h = harness();
        h.clearProject();
        h.setupNoteTracks(0);
        h.setupNoteTracks(1);
        smoothSetup(h, 30, [] (int) { return 120; }, 1);
        smoothSetup(h, 30, [] (int) { return 10; }, 0);
        h.run(Sixteenth * 10, [&] (uint32_t tick) {
            if (tick == 100) h.project().playState().selectPattern(1);
        });
        auto cc = ccEvents(h, 3);
        expectTrue(cc.size() > 20);
        expectEqual(int(cc.front().message.controlValue()), 10);
        expectTrue(cc.back().message.controlValue() > 80);
        expectTrue(largestStep(cc, 0, 10000) <= 8);
        h.project().playState().selectPattern(0);

        // mux reset measure: back to step 1 (10) while gliding to 120
        h.project().muxSection().setResetMeasure(1);
        smoothSetup(h, 30, [] (int i) { return i < 8 ? 10 : 120; });
        h.run(768 + 200, [] (uint32_t) {});
        cc = ccEvents(h, 3);
        expectTrue(largestStep(cc, 0, 10000) <= 8);
        expectTrue(largestStep(cc, 768, 10000) > 0);
        h.project().muxSection().setResetMeasure(0);

        // stop in the middle of a glide: no further CC; the next start sends step 1's value first, no glide to it
        smoothSetup(h, 60, [] (int i) { return i < 4 ? 10 : 120; });
        h.run(260, [] (uint32_t) {});
        cc = ccEvents(h, 3);
        int stoppedAt = cc.back().message.controlValue();
        expectTrue(stoppedAt > 12 && stoppedAt < 100);
        h.midi.events.clear();
        h.simulator->wait(500);
        expectEqual(ccEvents(h, 3).size(), size_t(0));
        h.run(180, [] (uint32_t) {});
        cc = ccEvents(h, 3);
        expectEqual(cc.size(), size_t(1));
        expectEqual(int(cc[0].message.controlValue()), 10);
        for (int v : noteOnVelocities(h, 2)) expectEqual(v, 10);
    }

    CASE("vel/mod playhead: a pattern change keeps the position, wrapped to the new length") {
        Harness &h = harness();
        velModSetup(h, 1, 16, 1, 16);
        h.setupNoteTracks(1);
        h.project().velMod().settings(0, 1, VelModSection::Kind::Mod).setLength(4);
        h.project().muxSection().setResetOnPatternChange(false);
        auto r = velModRun(h, 48 * 12, [&] (uint32_t tick) {
            if (tick == 300) h.project().playState().selectPattern(1);
        });
        for (size_t t = 0; t < r.vel.size(); ++t) {
            expectEqual(r.vel[t], int(t / 48));
            if (t > 320) expectEqual(r.mod[t], int((t / 48 - 4) % 4));   // step 6 -> 2, then on
        }
        h.project().playState().selectPattern(0);
    }

    CASE("vel/mod freeze: held from the first held step to the next new step, still aligned with the notes, clock change included") {
        Harness &h = harness();
        for (bool clockChange : { false, true }) {
            velModSetup(h, 1, 16, 4, 16);
            // frozen from the middle of step 2 to the middle of a later pulse
            auto r = velModRun(h, 48 * 20, [&] (uint32_t tick) {
                if (tick == 110) h.engine().muxEngine().setStutter(1);
                if (tick == 400) h.engine().muxEngine().setStutter(0);
                if (clockChange && tick == 200) h.project().muxSection().clockSequence(0).setStep(0, 12);
            });
            float held = -1.f;
            int maxNote = 0;
            for (size_t t = 0; t < r.vel.size(); ++t) {
                // VEL (div 1) always plays the note's step
                expectEqual(r.vel[t], r.note[t]);
                maxNote = std::max(maxNote, r.note[t]);
                // steps 0-2 end at 144, the hold starts there
                if (t >= 144 && t < 400 && !clockChange) {
                    if (held < 0.f) held = r.modFraction[t];
                    expectEqual(r.modFraction[t], held);
                }
            }
            expectTrue(maxNote > 4);
        }
    }

    CASE("vel/mod loop: every pass of a stutter of 3 repeats the same movement, then continues from the end of the span") {
        Harness &h = harness();
        // MOD div 5: its steps don't line up with the loop
        velModSetup(h, 1, 16, 5, 16);
        // steps 0-5 at 0-240, loop 3, 4, 5 from 288 (played first at 144-287)
        auto r = velModRun(h, 48 * 16, [&] (uint32_t tick) {
            if (tick == 250) h.engine().muxEngine().setStutter(3);
            if (tick == 600) h.engine().muxEngine().setStutter(0);
        });
        for (size_t t = 288; t < 610; ++t) {
            size_t original = 144 + (t - 288) % 144;
            if (t >= 624) break;
            expectEqual(r.vel[t], r.vel[original]);
            expectEqual(r.mod[t], r.mod[original]);
            expectEqual(r.modFraction[t], r.modFraction[original]);
        }
        // released at 600: the next pulse (624) continues as if the loop had not happened (288 was the next step)
        for (size_t t = 624; t < r.vel.size() && t < 48 * 16; ++t) {
            size_t position = 288 + t - 624;
            expectEqual(r.vel[t], int(position / 48));
            expectEqual(r.mod[t], int(position / 240));
            expectTrue(std::abs(r.modFraction[t] - (position % 240) / 240.f) < 1e-4f);
        }
    }

    CASE("vel/mod loop: the freeze sequence's repeats end the loop for VEL / MOD too; a linked track follows") {
        Harness &h = harness();
        velModSetup(h, 1, 16, 1, 16);
        h.project().track(1).setLinkTrack(0);
        auto &freeze = h.project().muxSection().freezeSequence(0);
        for (int i = 6; i < 14; ++i) {
            freeze.setStep(i, true);
            freeze.setLoop(i, 2);
            freeze.setRepeats(i, 2);
        }
        std::vector<int> linked;
        auto r = velModRun(h, 48 * 15, [&] (uint32_t) {
            linked.push_back(h.trackEngine(1).as<NoteTrackEngine>().velModStep(VelModSection::Kind::Vel));
        });
        for (size_t t = 0; t < r.vel.size(); ++t) {
            expectEqual(r.vel[t], r.note[t]);
            expectEqual(linked[t], r.vel[t]);
        }
        // 4, 5, 4, 5, then 6
        expectEqual(r.vel[48 * 6 + 5], 4);
        expectEqual(r.vel[48 * 9 + 5], 5);
        expectEqual(r.vel[48 * 10 + 5], 6);
        h.project().track(1).setLinkTrack(-1);
    }

    CASE("loop: right after start, the loop holds the steps played so far") {
        Harness &h = harness();
        // stutter 8 before the first step: step 0 holds (nothing to loop yet)... then a loop of 2 once step 1 played
        auto run = loopRun(h, { { 60, 8 }, { 300, 0 } }, 48 * 9);
        auto steps = stepsBetween(run, 0, 48 * 9);
        printSteps("stutter 8 early", steps);
        std::vector<int> expected = { 0, 1, 0, 1, 0, 1, 0, 2, 3 };
        expectEqual(steps.size(), expected.size());
        for (size_t i = 0; i < steps.size() && i < expected.size(); ++i) expectEqual(steps[i], expected[i]);
    }

    CASE("loop: gate freeze counts passes (Od: every looped step plays on odd passes), NF plays like D") {
        Harness &h = harness();
        using Mode = NoteSequence::GateFreezeMode;
        // loop of 3, 4, 5 from 288 (3 passes), step 4 Od, step 3 NF
        auto run = loopRun(h, { { 250, 3 }, { 700, 0 } }, 48 * 17, [] (NoteSequence &s) {
            s.step(4).setGateFreeze(Mode::Odd);
            s.step(3).setGateFreeze(Mode::NoFreeze);
        });
        auto steps = stepsBetween(run, 288, 720);
        printSteps("loop od / nf", steps);
        // pass 1: 3 4 5, pass 2: 3 - 5, pass 3: 3 4 5
        std::vector<int> expected = { 3, 4, 5, 3, 5, 3, 4, 5 };
        expectEqual(steps.size(), expected.size());
        for (size_t i = 0; i < steps.size() && i < expected.size(); ++i) expectEqual(steps[i], expected[i]);
    }

    CASE("loop: an NF step when the loop would start: the track advances until a step that freezes") {
        Harness &h = harness();
        using Mode = NoteSequence::GateFreezeMode;
        // step 5 (playing at 250) NF: frozen from 250, step 6 plays at 288, the loop starts on step 6: 4 5 6
        auto run = loopRun(h, { { 250, 3 }, { 600, 0 } }, 48 * 15, [] (NoteSequence &s) {
            s.step(5).setGateFreeze(Mode::NoFreeze);
        });
        auto steps = stepsBetween(run, 0, 48 * 15);
        printSteps("loop nf start", steps);
        std::vector<int> expected = { 0, 1, 2, 3, 4, 5, 6, 4, 5, 6, 4, 5, 6, 7, 8 };
        expectEqual(steps.size(), expected.size());
        for (size_t i = 0; i < steps.size() && i < expected.size(); ++i) expectEqual(steps[i], expected[i]);
    }

    CASE("loop: a curve track loops too, the looped curves play (not flat)") {
        Harness &h = harness();
        h.clearProject();
        h.setupNoteTracks();
        h.project().setTrackMode(2, Track::TrackMode::Curve);
        h.simulator->wait(10);
        auto &curve = h.project().curveSequence(2, 0);
        curve.setLastStep(15);
        for (int s = 0; s < CONFIG_STEP_COUNT; ++s) {
            curve.step(s).setShape(Curve::RampUp);
            curve.step(s).setMin(s * 8);
            curve.step(s).setMax(s * 8 + 8);
        }
        h.simulator->wait(10);
        std::vector<std::pair<uint32_t, int>> curveSteps;
        std::vector<float> during;
        int lastStep = -2;
        h.run(48 * 13, [&] (uint32_t tick) {
            if (tick == 250) h.engine().muxEngine().setStutter(2);
            if (tick == 500) h.engine().muxEngine().setStutter(0);
            int step = h.trackEngine(2).as<CurveTrackEngine>().currentStep();
            if (step != lastStep) curveSteps.push_back({ tick, step });
            lastStep = step;
            if (tick >= 300 && tick < 330) during.push_back(h.trackEngine(2).cvOutput(0));
        });
        h.engine().muxEngine().setStutter(0);
        printf("curve steps:");
        for (auto &c : curveSteps) printf(" %u:%d", c.first, c.second);
        printf("\n");
        // loop 4, 5 from 288 until released at 500 -> step 6 at 528
        std::vector<int> expected = { 0, 1, 2, 3, 4, 5, 4, 5, 4, 5, 4, 6 };
        std::vector<int> steps;
        for (auto &c : curveSteps) if (c.second >= 0) steps.push_back(c.second);
        expectTrue(steps.size() >= expected.size());
        for (size_t i = 0; i < steps.size() && i < expected.size(); ++i) expectEqual(steps[i], expected[i]);
        // the looped curve ramps
        expectTrue(!during.empty() && during.back() > during.front());
    }

    // doc/STUTTER_LOOP_SPEC.md, 3: live stutter on the front panel
    CASE("stutter: shift + page + T3 loops 3 steps while T3 is held, T5 switches, the page stays") {
        Harness &h = harness();
        h.clearProject();
        h.setupNoteTracks();
        h.simulator->wait(400);
        const Page *top = h.app->ui.topPage();
        GateRecorder r { 0 };
        std::vector<int> steps;
        std::vector<int> stutterSeen;
        h.run(48 * 19, [&] (uint32_t tick) {
            auto set = [&] (int key, bool pressed) { h.simulator->setButton(key, pressed); };
            // step 5 plays from 240: pressed after it, the loop starts on the next pulse (288)
            if (tick == 245) set(Key::Page, true);
            if (tick == 247) set(Key::Shift, true);
            if (tick == 250) set(Key::Track2, true);
            // shift and page may be released, the stutter stays while T3 is held
            if (tick == 300) { set(Key::Shift, false); set(Key::Page, false); }
            // T5 while looping: length 5 at once (only steps 0 - 3 lie before the step playing: a loop of 4)
            if (tick == 440) set(Key::Track4, true);
            // T5 released, T3 still held: length 3 again
            if (tick == 650) set(Key::Track4, false);
            if (tick == 780) set(Key::Track2, false);
            if (stutterSeen.empty() || stutterSeen.back() != h.engine().muxEngine().stutter()) {
                stutterSeen.push_back(h.engine().muxEngine().stutter());
            }
            size_t before = r.rises.size();
            r.observe(h, tick);
            if (r.rises.size() != before) steps.push_back(h.trackEngine(0).as<NoteTrackEngine>().currentStep());
        });
        printf("stutter keys:");
        for (int s : steps) printf(" %d", s);
        printf("\n");
        std::vector<int> expected = { 0, 1, 2, 3, 4, 5, 3, 4, 5, 3, 0, 1, 2, 3, 1, 2, 3, 6, 7, 8 };
        expectEqual(steps.size(), expected.size());
        for (size_t i = 0; i < steps.size() && i < expected.size(); ++i) expectEqual(steps[i], expected[i]);
        std::vector<int> expectedStutter = { 0, 3, 5, 3, 0 };
        expectEqual(stutterSeen.size(), expectedStutter.size());
        for (size_t i = 0; i < stutterSeen.size() && i < expectedStutter.size(); ++i) expectEqual(stutterSeen[i], expectedStutter[i]);
        // no page change (page + T3 / T5 would select a page)
        expectTrue(h.app->ui.topPage() == top);
    }

    CASE("stutter: does nothing in MuxSlave") {
        Harness &h = harness();
        h.clearProject();
        h.project().clockSetup().setMode(ClockSetup::Mode::MuxSlave);
        h.simulator->wait(400);
        const Page *top = h.app->ui.topPage();
        h.simulator->setButton(Key::Page, true);
        h.simulator->setButton(Key::Shift, true);
        h.simulator->wait(5);
        h.simulator->setButton(Key::Track2, true);
        h.simulator->wait(20);
        expectEqual(h.engine().muxEngine().liveLoopLength(), 0);
        expectFalse(h.engine().muxEngine().frozen());
        h.simulator->setButton(Key::Track2, false);
        h.simulator->setButton(Key::Shift, false);
        h.simulator->setButton(Key::Page, false);
        h.simulator->wait(20);
        expectEqual(h.engine().muxEngine().stutter(), 0);
        expectTrue(h.app->ui.topPage() == top);
        h.project().clockSetup().setMode(ClockSetup::Mode::Auto);
        h.simulator->wait(10);
    }

    // doc/STUTTER_LOOP_SPEC.md, 4: loop / repeats of the freeze sequence steps
    struct FreezeStep { int step; int loop; int repeats; };
    auto freezeLoopRun = [] (Harness &h, std::vector<FreezeStep> freezeSteps, uint32_t until) {
        h.clearProject();
        h.setupNoteTracks();
        auto &freeze = h.project().muxSection().freezeSequence(0);
        freeze.setLastStep(63);
        for (auto &f : freezeSteps) {
            freeze.setStep(f.step, true);
            freeze.setLoop(f.step, f.loop);
            freeze.setRepeats(f.step, f.repeats);
        }
        h.simulator->wait(10);
        std::vector<int> steps;
        GateRecorder r { 0 };
        h.run(until, [&] (uint32_t tick) {
            size_t before = r.rises.size();
            r.observe(h, tick);
            if (r.rises.size() != before) steps.push_back(h.trackEngine(0).as<NoteTrackEngine>().currentStep());
        });
        return steps;
    };
    auto expectSteps = [] (const char *name, const std::vector<int> &steps, const std::vector<int> &expected) {
        printf("%s:", name);
        for (int s : steps) printf(" %d", s);
        printf("\n");
        expectEqual(steps.size(), expected.size());
        for (size_t i = 0; i < steps.size() && i < expected.size(); ++i) expectEqual(steps[i], expected[i]);
    };

    CASE("freeze loop: lit steps with loop 3 loop the last 3 steps, then continue") {
        Harness &h = harness();
        // freeze steps 6 - 9 (288 - 479)
        auto steps = freezeLoopRun(h, { { 6, 3, 0 }, { 7, 3, 0 }, { 8, 3, 0 }, { 9, 3, 0 } }, 48 * 12 - 1);
        expectSteps("freeze loop 3", steps, { 0, 1, 2, 3, 4, 5, 3, 4, 5, 3, 6, 7 });
    }

    CASE("freeze loop: repeats 2 ends the loop after 2 passes although the steps are still lit (spent)") {
        Harness &h = harness();
        std::vector<FreezeStep> f;
        for (int s = 6; s <= 13; ++s) f.push_back({ s, 2, 2 });
        auto steps = freezeLoopRun(h, f, 48 * 16 - 1);
        expectSteps("freeze loop 2 x 2", steps, { 0, 1, 2, 3, 4, 5, 4, 5, 4, 5, 6, 7, 8, 9, 10, 11 });
    }

    CASE("freeze loop: consecutive steps with other values start a new loop at the step playing") {
        Harness &h = harness();
        // 6, 7: loop 2 (4 5 4 5 ...); 8, 9: loop 3, starts at 384 on the step playing (5): 3 4 then released at 480
        auto steps = freezeLoopRun(h, { { 6, 2, 0 }, { 7, 2, 0 }, { 8, 3, 0 }, { 9, 3, 0 } }, 48 * 12 - 1);
        expectSteps("freeze loop 2 -> 3", steps, { 0, 1, 2, 3, 4, 5, 4, 5, 3, 4, 6, 7 });
    }

    CASE("freeze loop: a spent run stays spent on a step with the same values; an unlit step ends it") {
        Harness &h = harness();
        // 6: loop 2 x 1 (4 5), 7: same values = same run, spent: 6; 8 unlit ends the run; 9: loop 2 inf, a new run
        // on the step playing (6): 5 6 until released at 528
        auto steps = freezeLoopRun(h, { { 6, 2, 1 }, { 7, 2, 1 }, { 9, 2, 0 }, { 10, 2, 0 } }, 48 * 13 - 1);
        expectSteps("freeze loop 2x1, 2", steps, { 0, 1, 2, 3, 4, 5, 4, 5, 6, 5, 6, 7, 8 });
    }

    // doc/STUTTER_LOOP_SPEC.md, 5: loop length notes
    CASE("loop notes: the master sends the loop note before the freeze note, a new one on a length change") {
        Harness &h = midiHarness();
        std::vector<std::pair<uint32_t, int>> order;   // tick, note of every note on (channel 15)
        h.run(48 * 13, [&] (uint32_t tick) {
            if (tick == 250) h.engine().muxEngine().setStutter(3);
            if (tick == 400) h.engine().muxEngine().setStutter(5);
            if (tick == 500) h.engine().muxEngine().setStutter(0);
        });
        h.engine().muxEngine().setStutter(0);
        for (const auto &e : h.midi.events) {
            if (e.port == 0 && e.message.isNoteOn() && e.message.velocity() > 0 && e.message.note() != 13 && e.message.note() != 16) {
                order.push_back({ e.tick, e.message.note() });
            }
        }
        printf("loop notes:");
        for (auto &o : order) printf(" %u:%d", o.first, o.second);
        printf("\n");
        // D1 (26, loop 3) then the freeze note (15) on the tick stutter starts, E1 (28, loop 5) on the length change
        // (set from the observer after the engine tick: they take effect on the next tick)
        expectEqual(order.size(), size_t(3));
        if (order.size() == 3) {
            expectEqual(order[0].first, 251u);
            expectEqual(order[0].second, 26);
            expectEqual(order[1].first, 251u);
            expectEqual(order[1].second, 15);
            expectEqual(order[2].first, 401u);
            expectEqual(order[2].second, 28);
        }
        // loop notes are short, the freeze note is held until the stutter ends
        auto offs = h.midi.ticks(false, 26);
        expectEqual(offs.size(), size_t(1));
        expectTrue(offs.size() == 1 && offs[0] > 251 && offs[0] < 300);
        auto freezeOffs = h.midi.ticks(false, 15);
        expectEqual(freezeOffs.size(), size_t(1));
        expectTrue(freezeOffs.size() == 1 && freezeOffs[0] == 501);

        // a plain freeze step (loop 1) sends C1
        h.project().muxSection().freezeSequence(0).setLastStep(63);
        h.project().muxSection().freezeSequence(0).setStep(3, true);
        h.midi.events.clear();
        h.run(48 * 6, [] (uint32_t) {});
        auto c1 = h.midi.ticks(true, 24);
        expectEqual(c1.size(), size_t(1));
        expectTrue(c1.size() == 1 && c1[0] == 144);
    }

    CASE("loop notes: a MuxSlave loops like the master; no loop note since start: loop 1") {
        Harness &h = midiHarness();
        auto &freeze = h.project().muxSection().freezeSequence(0);
        freeze.setLastStep(63);
        // steps 6 - 9 loop 3, 12 - 13 loop 2 x 1 (spent after 2 pulses), 16 - 17 loop 1
        for (int s : { 6, 7, 8, 9 }) { freeze.setStep(s, true); freeze.setLoop(s, 3); }
        for (int s : { 12, 13 }) { freeze.setStep(s, true); freeze.setLoop(s, 2); freeze.setRepeats(s, 1); }
        for (int s : { 16, 17 }) freeze.setStep(s, true);
        std::vector<int> masterSteps, slaveSteps;
        GateRecorder m { 0 };
        h.run(48 * 20, [&] (uint32_t tick) {
            size_t before = m.rises.size();
            m.observe(h, tick);
            if (m.rises.size() != before) masterSteps.push_back(h.trackEngine(0).as<NoteTrackEngine>().currentStep());
        });
        auto feed = h.midi.events;

        h.project().clockSetup().setMode(ClockSetup::Mode::MuxSlave);
        h.simulator->wait(10);
        GateRecorder s { 0 };
        h.runSlave(feed, 48 * 20, [&] (uint32_t tick) {
            size_t before = s.rises.size();
            s.observe(h, tick);
            if (s.rises.size() != before) slaveSteps.push_back(h.trackEngine(0).as<NoteTrackEngine>().currentStep());
        });
        printf("master:");
        for (int x : masterSteps) printf(" %d", x);
        printf("\nslave: ");
        for (int x : slaveSteps) printf(" %d", x);
        printf("\n");
        std::vector<int> expected = { 0, 1, 2, 3, 4, 5, 3, 4, 5, 3, 6, 7, 6, 7, 8, 9, 9, 9, 10, 11, 12 };
        expectEqual(masterSteps.size(), expected.size());
        for (size_t i = 0; i < masterSteps.size() && i < expected.size(); ++i) expectEqual(masterSteps[i], expected[i]);
        // the slave runs a few ticks behind: it may miss the master's last pulse
        expectTrue(slaveSteps.size() + 1 >= masterSteps.size());
        for (size_t i = 0; i < slaveSteps.size() && i < masterSteps.size(); ++i) expectEqual(slaveSteps[i], masterSteps[i]);

        // the same feed without loop notes: the slave holds (loop 1) as before
        std::vector<MidiRecorder::Event> noLoopNotes;
        for (auto &e : feed) {
            if (!((e.message.isNoteOn() || e.message.isNoteOff()) && e.message.note() >= 24 && e.message.note() < 32)) {
                noLoopNotes.push_back(e);
            }
        }
        slaveSteps.clear();
        GateRecorder s2 { 0 };
        h.runSlave(noLoopNotes, 48 * 12, [&] (uint32_t tick) {
            size_t before = s2.rises.size();
            s2.observe(h, tick);
            if (s2.rises.size() != before) slaveSteps.push_back(h.trackEngine(0).as<NoteTrackEngine>().currentStep());
        });
        printf("slave without loop notes:");
        for (int x : slaveSteps) printf(" %d", x);
        printf("\n");
        expectTrue(slaveSteps.size() >= 10);
        for (size_t i = 6; i < 10 && i < slaveSteps.size(); ++i) expectEqual(slaveSteps[i], 5);

        h.project().clockSetup().setMode(ClockSetup::Mode::Auto);
        h.simulator->wait(10);
    }

    // doc/STUTTER_LOOP_SPEC.md, 6: Mux Div routing target
    CASE("CV -> Mux Div: overrides the selected tracks' mux div, linear min..max, hysteresis, inverted, removed") {
        Harness &h = harness();
        h.clearProject();
        h.setupNoteTracks();
        for (int t = 0; t < 3; ++t) h.project().track(t).setMuxDiv(2);
        auto &route = muxRoute(h, 0, Routing::Target::MuxDiv, 0);
        route.setTracks(0x3);
        // volts for a mux div value with the default range 1 - 4 over 0 - 5 V
        auto volts = [] (float muxDiv) { return (muxDiv - 1.f) * 5.f / 3.f; };

        setCv(h, 0, 0.f);
        expectEqual(h.project().track(0).muxDiv(), 1);
        expectEqual(h.project().track(1).muxDiv(), 1);
        expectEqual(h.project().track(2).muxDiv(), 2);
        setCv(h, 0, 5.f);
        expectEqual(h.project().track(0).muxDiv(), 4);
        setCv(h, 0, volts(2.f));
        expectEqual(h.project().track(0).muxDiv(), 2);
        // a value just past the middle keeps 2, past the band 3
        setCv(h, 0, volts(2.6f));
        expectEqual(h.project().track(0).muxDiv(), 2);
        setCv(h, 0, volts(2.75f));
        expectEqual(h.project().track(0).muxDiv(), 3);
        setCv(h, 0, volts(2.45f));
        expectEqual(h.project().track(0).muxDiv(), 3);
        setCv(h, 0, volts(2.3f));
        expectEqual(h.project().track(0).muxDiv(), 2);

        // the track steps at the routed rate at once: mux div 4 = 192 ticks
        setCv(h, 0, 5.f);
        GateRecorder r { 0 };
        h.run(48 * 17, [&] (uint32_t tick) { r.observe(h, tick); });
        expectTrue(r.rises.size() >= 4);
        for (auto i : intervals(r.rises)) expectEqual(i, 192u);

        // editing a routed mux div does nothing, the routed value shows with the routed marker
        h.project().track(0).editMuxDiv(1, false);
        expectEqual(h.project().track(0).muxDiv(), 4);
        FixedStringBuilder<8> str;
        h.project().track(0).printMuxDiv(str);
        expectEqual((const char *)str, "\x1a" "4");

        // inverted: min 4, max 1
        route.setMin((4.f - 1.f) / 15.f);
        route.setMax(0.f);
        expectTrue(route.min() > route.max());
        setCv(h, 0, 0.f);
        expectEqual(h.project().track(0).muxDiv(), 4);
        setCv(h, 0, 5.f);
        expectEqual(h.project().track(0).muxDiv(), 1);

        // a second Mux Div route on an overlapping track is rejected by the routing page
        Routing::Route other;
        other.setTarget(Routing::Target::MuxDiv);
        other.setSource(Routing::Source::CvIn2);
        other.setTracks(0x2);
        expectEqual(h.project().routing().checkRouteConflict(other, h.project().routing().route(1)), 0);
        other.setTracks(0x4);
        expectEqual(h.project().routing().checkRouteConflict(other, h.project().routing().route(1)), -1);

        // route removed: the stored mux div again, saved value untouched
        route.clear();
        h.simulator->wait(20);
        expectEqual(h.project().track(0).muxDiv(), 2);
        expectEqual(h.project().track(1).muxDiv(), 2);
        resetCv(h);
    }

    CASE("CV -> Mux Div: works in MuxSlave on the received pulses") {
        Harness &h = midiHarness();
        h.run(48 * 16, [] (uint32_t) {});
        auto feed = h.midi.events;

        h.project().clockSetup().setMode(ClockSetup::Mode::MuxSlave);
        auto &route = muxRoute(h, 0, Routing::Target::MuxDiv, 0);
        route.setTracks(0x1);
        setCv(h, 0, 5.f);
        expectEqual(h.project().track(0).muxDiv(), 4);
        std::vector<int> steps;
        int last = -2;
        h.runSlave(feed, 48 * 16, [&] (uint32_t) {
            int step = h.trackEngine(0).as<NoteTrackEngine>().currentStep();
            if (step != last) steps.push_back(step);
            last = step;
        });
        printf("slave mux div 4 steps:");
        for (int x : steps) printf(" %d", x);
        printf("\n");
        // 16 pulses, a step every 4
        std::vector<int> played;
        for (int x : steps) if (x >= 0) played.push_back(x);
        expectTrue(played.size() >= 4 && played.size() <= 5);
        for (size_t i = 0; i < played.size(); ++i) expectEqual(played[i], int(i));
        h.project().clockSetup().setMode(ClockSetup::Mode::Auto);
        resetCv(h);
    }

    // doc/STUTTER_LOOP_SPEC.md, 7: mixed clock sources (Mux Ext tracks with Ext Mux In, in Master mode)
    struct ExtRun {
        std::vector<int> steps[3];      // steps played by tracks 1, 2 (internal mux) and 3 (mux ext)
    };
    // received notes: a clock note every 96 ticks (on, off 24 ticks later) from tick 20, extra notes at given ticks
    auto extRun = [] (Harness &h, uint32_t until, std::vector<std::pair<uint32_t, MidiMessage>> extra,
                      std::function<void(uint32_t)> observer = nullptr) {
        ExtRun result;
        int last[3] = { -2, -2, -2 };
        size_t next = 0;
        h.run(until, [&] (uint32_t tick) {
            if (tick >= 20 && (tick - 20) % 96 == 0) h.simulator->sendMidi(0, MidiMessage::makeNoteOn(14, 13, 127));
            if (tick >= 44 && (tick - 44) % 96 == 0) h.simulator->sendMidi(0, MidiMessage::makeNoteOff(14, 13));
            while (next < extra.size() && extra[next].first <= tick) {
                h.simulator->sendMidi(0, extra[next].second);
                ++next;
            }
            for (int t = 0; t < 3; ++t) {
                int step = h.trackEngine(t).as<NoteTrackEngine>().currentStep();
                if (step != last[t] && step >= 0) result.steps[t].push_back(step);
                last[t] = step;
            }
            if (observer) observer(tick);
        });
        return result;
    };
    auto extSetup = [] (Harness &h, bool extIn, bool extFreezeToMux) {
        h.clearProject();
        h.setupNoteTracks();
        auto &midi = h.project().muxSection().midi();
        midi.setSendEnabled(true);
        midi.setExtMuxIn(extIn);
        midi.setBusScope(extFreezeToMux ? MuxMidiConfig::BusScope::MuxTracks : MuxMidiConfig::BusScope::MuxExt);
        // the received notes come in on MIDI channel 15 (the defaults), the unit sends on USB, channel 16
        midi.setOutPort(MuxMidiConfig::Port::Usb);
        midi.setOutChannel(15);
        h.project().track(2).setClockSource(Track::ClockSource::MuxExt);
        h.simulator->wait(10);
        h.midi.events.clear();
    };
    auto printExt = [] (const char *name, const ExtRun &run) {
        for (int t = 0; t < 3; ++t) {
            printf("%s track %d:", name, t + 1);
            for (int x : run.steps[t]) printf(" %d", x);
            printf("\n");
        }
    };
    auto expectPrefix = [] (const std::vector<int> &steps, const std::vector<int> &expected) {
        expectTrue(steps.size() >= expected.size());
        for (size_t i = 0; i < steps.size() && i < expected.size(); ++i) expectEqual(steps[i], expected[i]);
    };

    CASE("mux ext: ext tracks step on the received clock notes, internal tracks on the unit's own mux; ext in off") {
        Harness &h = harness();
        extSetup(h, true, false);
        auto run = extRun(h, 96 * 8, {});
        printExt("ext in", run);
        // internal: every 48 ticks (16 steps in 768 ticks), ext: one step per received clock note (8)
        expectTrue(run.steps[0].size() >= 16);
        expectPrefix(run.steps[0], { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 });
        expectEqual(run.steps[2].size(), size_t(8));
        expectPrefix(run.steps[2], { 0, 1, 2, 3, 4, 5, 6, 7 });
        expectFalse(h.engine().muxEngine().remote());

        // ext mux in off: the mux ext track does not step, the notes are not consumed by the mux section
        extSetup(h, false, false);
        run = extRun(h, 96 * 4, {});
        expectTrue(run.steps[2].empty());
        expectTrue(run.steps[0].size() >= 8);
    }

    CASE("mux ext: VEL / MOD of an ext track count the received pulses") {
        Harness &h = harness();
        extSetup(h, true, false);
        h.project().velMod().settings(2, 0, VelModSection::Kind::Vel).setMuxDiv(1);
        h.project().velMod().settings(2, 0, VelModSection::Kind::Mod).setMuxDiv(3);
        bool ok = true;
        extRun(h, 96 * 14, {}, [&] (uint32_t) {
            const auto &track = h.trackEngine(2).as<NoteTrackEngine>();
            int step = track.currentStep();
            ok = ok && track.velModStep(VelModSection::Kind::Vel) == step;
            ok = ok && track.velModStep(VelModSection::Kind::Mod) == (step < 0 ? -1 : step / 3);
        });
        expectTrue(ok);
    }

    CASE("mux ext: the received freeze and loop note hold / loop ext tracks only; ext freeze to mux tracks: all") {
        Harness &h = harness();
        // freeze from tick 300 (ext track on its step 3 since 308? no: step 3 at 308), loop 2 note first; off at 650
        std::vector<std::pair<uint32_t, MidiMessage>> freeze = {
            { 250, MidiMessage::makeNoteOn(14, 25, 127) },
            { 251, MidiMessage::makeNoteOff(14, 25) },
            { 252, MidiMessage::makeNoteOn(14, 15, 127) },
            { 650, MidiMessage::makeNoteOff(14, 15) },
        };
        extSetup(h, true, false);
        auto run = extRun(h, 96 * 10, freeze);
        printExt("ext freeze", run);
        // ext: 0 1 2 (20, 116, 212), loop of 2 (1 2) on 308 404 500 596, released: 3 4 5
        expectPrefix(run.steps[2], { 0, 1, 2, 1, 2, 1, 2, 3, 4, 5 });
        // internal tracks keep running: 20 steps in 960 ticks
        expectTrue(run.steps[0].size() >= 20);
        for (size_t i = 0; i < run.steps[0].size(); ++i) expectEqual(run.steps[0][i], int(i % 16));
        // the received freeze is never sent back
        expectEqual(h.midi.ticks(true, 15, 15, 1).size(), size_t(0));

        // ext freeze to mux tracks: the internal tracks hold / loop too (loop 2 from the received note)
        extSetup(h, true, true);
        run = extRun(h, 96 * 10, freeze);
        printExt("ext freeze to mux", run);
        expectPrefix(run.steps[2], { 0, 1, 2, 1, 2, 1, 2, 3, 4, 5 });
        // internal steps 0-5 until 252, then a loop of 2 (4 5) until the release, then 6 ...
        std::vector<int> internal = run.steps[0];
        expectTrue(internal.size() > 12);
        expectPrefix(internal, { 0, 1, 2, 3, 4, 5, 4, 5, 4, 5 });
        expectEqual(internal.back() < 16 ? 1 : 0, 1);
        // still not sent back
        expectEqual(h.midi.ticks(true, 15, 15, 1).size(), size_t(0));
    }

    CASE("mux ext: the received reset restarts ext tracks only, the mux reset measure internal tracks only") {
        Harness &h = harness();
        extSetup(h, true, false);
        h.project().muxSection().setResetMeasure(1);    // internal: back to step 1 every bar (768 ticks)
        h.project().noteSequence(0, 0).setLastStep(11); // 12 steps, so the reset shows (not a wrap)
        h.simulator->wait(10);
        auto run = extRun(h, 96 * 10, { { 400, MidiMessage::makeNoteOn(14, 14, 127) }, { 410, MidiMessage::makeNoteOff(14, 14) } });
        printExt("resets", run);
        // ext: 0 1 2 3 4 (20 .. 404), the reset at 400 lands before the pulse at 404: 0 1 2 ...
        expectPrefix(run.steps[2], { 0, 1, 2, 3, 0, 1, 2, 3, 4, 5 });
        // internal: 0 - 11, 0 - 3, reset at the bar (768): 0 1 2 3 4; the received reset at 400 does nothing
        expectPrefix(run.steps[0], { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 0, 1, 2, 3, 0, 1, 2, 3, 4 });
    }

    CASE("mux ext: live stutter loops internal tracks only; clock out source mux ext follows the received notes") {
        Harness &h = harness();
        extSetup(h, true, false);
        h.project().clockSetup().setClockOutputSource(ClockSetup::ClockOutputSource::MuxExt);
        h.simulator->wait(10);
        h.dio.edges.clear();
        auto run = extRun(h, 96 * 8, {}, [&] (uint32_t tick) {
            if (tick == 250) h.engine().muxEngine().setStutter(2);
            if (tick == 500) h.engine().muxEngine().setStutter(0);
        });
        h.engine().muxEngine().setStutter(0);
        printExt("stutter", run);
        expectPrefix(run.steps[0], { 0, 1, 2, 3, 4, 5, 4, 5, 4, 5, 4, 6 });
        expectPrefix(run.steps[2], { 0, 1, 2, 3, 4, 5, 6, 7 });
        // CLK OUT: one pulse per received clock note (8), RST OUT once at start
        auto clockRises = h.dio.ticks(0, true);
        printf("clk out rises:");
        for (auto t : clockRises) printf(" %u", t);
        printf("\n");
        expectEqual(clockRises.size(), size_t(8));
        h.project().clockSetup().setClockOutputSource(ClockSetup::ClockOutputSource::Mux);
    }

    // note messages sent on a port: (on, channel, note), in order
    auto sentNotes = [] (const Harness &h, int port) {
        std::vector<std::vector<int>> result;
        for (const auto &e : h.midi.events) {
            if (e.port == port && (e.message.isNoteOn() || e.message.isNoteOff())) {
                bool on = e.message.isNoteOn() && e.message.velocity() > 0;
                result.push_back({ on ? 1 : 0, e.message.channel(), e.message.note() });
            }
        }
        return result;
    };

    CASE("mux mirror: a MuxSlave passes every received note on, in order, with its own port, channel and notes") {
        Harness &h = midiHarness();
        auto &freeze = h.project().muxSection().freezeSequence(0);
        freeze.setLastStep(63);
        for (int s : { 4, 5 }) { freeze.setStep(s, true); freeze.setLoop(s, 3); }
        for (int s : { 8, 9 }) freeze.setStep(s, true);
        h.project().muxSection().setResetMeasure(1);
        h.run(48 * 20, [] (uint32_t) {});
        auto feed = h.midi.events;
        std::vector<std::vector<int>> expected;
        for (const auto &e : feed) {
            if (!e.message.isNoteOn() && !e.message.isNoteOff()) continue;
            int note = e.message.note();
            expected.push_back({ e.message.isNoteOn() && e.message.velocity() > 0 ? 1 : 0, 2, note >= 24 ? note - 24 + 60 : note - 13 + 40 });
        }

        auto &midi = h.project().muxSection().midi();
        midi.setOutPort(MuxMidiConfig::Port::Usb);
        midi.setOutChannel(2);
        midi.setOutNote(MuxMidiConfig::Clock, 40);
        midi.setOutNote(MuxMidiConfig::Reset, 41);
        midi.setOutNote(MuxMidiConfig::Freeze, 42);
        midi.setOutLoopBaseNote(60);
        h.project().clockSetup().setMode(ClockSetup::Mode::MuxSlave);
        // the local mux div and a manual freeze don't change what is passed on
        h.project().track(0).setMuxDiv(4);
        h.simulator->wait(10);
        h.midi.events.clear();
        h.runSlave(feed, 48 * 20 + 10, [&] (uint32_t tick) {
            if (tick == 60) h.engine().muxEngine().setManualFreeze(true);
            if (tick == 90) h.engine().muxEngine().setManualFreeze(false);
        });
        auto sent = sentNotes(h, 1);
        printf("fed %d, passed on %d\n", int(expected.size()), int(sent.size()));
        expectTrue(expected.size() > 40);
        expectEqual(sent.size(), expected.size());
        for (size_t i = 0; i < sent.size() && i < expected.size(); ++i) expectTrue(sent[i] == expected[i]);
        expectEqual(sentNotes(h, 0).size(), size_t(0));

        // Internal: nothing is sent, as before
        midi.setOutSource(MuxMidiConfig::OutSource::Internal);
        h.simulator->wait(10);
        h.midi.events.clear();
        h.runSlave(feed, 48 * 8, [] (uint32_t) {});
        expectEqual(h.midi.noteMessages(), size_t(0));
        h.project().clockSetup().setMode(ClockSetup::Mode::Auto);
        h.simulator->wait(10);
    }

    CASE("mux mirror: held notes are released on stop and without clock notes; the freeze is sent again when they return") {
        Harness &h = midiHarness();
        auto &midi = h.project().muxSection().midi();
        midi.setOutPort(MuxMidiConfig::Port::Usb);
        h.project().clockSetup().setMode(ClockSetup::Mode::MuxSlave);
        h.simulator->wait(10);
        h.simulator->sendMidi(0, MidiMessage(MidiMessage::Start));
        h.simulator->wait(10);
        auto on = [&] (int note) { h.simulator->sendMidi(0, MidiMessage::makeNoteOn(14, note, 127)); h.simulator->wait(5); };
        auto off = [&] (int note) { h.simulator->sendMidi(0, MidiMessage::makeNoteOff(14, note)); h.simulator->wait(5); };
        typedef std::vector<std::vector<int>> Notes;
        on(13); off(13); h.simulator->wait(100); on(13); off(13);
        on(26); off(26); on(15);
        h.simulator->wait(100);
        on(13);     // the clock note's off never arrives
        h.midi.events.clear();
        h.simulator->wait(1500);
        expectEqual(sentNotes(h, 1).size(), size_t(0));
        h.simulator->wait(1000);
        expectTrue(sentNotes(h, 1) == Notes({ { 0, 14, 13 }, { 0, 14, 15 } }));
        // clock notes return: loop note, freeze, clock
        h.midi.events.clear();
        on(13); off(13);
        expectTrue(sentNotes(h, 1) == Notes({ { 1, 14, 26 }, { 0, 14, 26 }, { 1, 14, 15 }, { 1, 14, 13 }, { 0, 14, 13 } }));
        // switched off and on again while frozen
        h.midi.events.clear();
        midi.setSendEnabled(false);
        h.simulator->wait(20);
        expectTrue(sentNotes(h, 1) == Notes({ { 0, 14, 15 } }));
        midi.setSendEnabled(true);
        h.simulator->wait(20);
        expectTrue(sentNotes(h, 1) == Notes({ { 0, 14, 15 }, { 1, 14, 26 }, { 0, 14, 26 }, { 1, 14, 15 } }));
        // stop
        h.midi.events.clear();
        h.simulator->sendMidi(0, MidiMessage(MidiMessage::Stop));
        h.simulator->wait(20);
        expectTrue(sentNotes(h, 1) == Notes({ { 0, 14, 15 } }));
        h.project().clockSetup().setMode(ClockSetup::Mode::Auto);
        h.simulator->wait(10);
    }

    CASE("mux mirror: Ext Mirror in Master mode sends the received notes only; Auto the own mux section only") {
        Harness &h = harness();
        std::vector<std::pair<uint32_t, MidiMessage>> freeze = {
            { 200, MidiMessage::makeNoteOn(14, 25, 127) }, { 201, MidiMessage::makeNoteOn(14, 15, 127) },
            { 210, MidiMessage::makeNoteOff(14, 25) }, { 500, MidiMessage::makeNoteOff(14, 15) },
        };
        extSetup(h, true, false);
        auto &midi = h.project().muxSection().midi();
        midi.setOutSource(MuxMidiConfig::OutSource::ExtMirror);
        h.simulator->wait(10);
        h.midi.events.clear();
        auto run = extRun(h, 96 * 8, freeze);
        // 8 received clock notes (16 internal pulses are not sent), tracks play as without the mirror
        expectEqual(h.midi.ticks(true, 13, 15, 1).size(), size_t(8));
        expectEqual(h.midi.ticks(true, 25, 15, 1).size(), size_t(1));
        expectEqual(h.midi.ticks(true, 15, 15, 1).size(), size_t(1));
        expectEqual(h.midi.ticks(false, 15, 15, 1).size(), size_t(1));
        expectTrue(run.steps[0].size() >= 16);

        // without ext mux in there is nothing to pass on
        midi.setExtMuxIn(false);
        h.simulator->wait(10);
        h.midi.events.clear();
        extRun(h, 96 * 4, {});
        expectEqual(h.midi.noteMessages(), size_t(0));

        midi.setExtMuxIn(true);
        midi.setOutSource(MuxMidiConfig::OutSource::Auto);
        h.simulator->wait(10);
        h.midi.events.clear();
        extRun(h, 96 * 8, freeze);
        expectTrue(h.midi.ticks(true, 13, 15, 1).size() >= 16);
        expectEqual(h.midi.ticks(true, 15, 15, 1).size(), size_t(0));
    }

    // doc/VEL_MOD_SHAPES_DIV_SPEC.md, 7: freeze (CLK OUT stops) and repeat (CLK OUT keeps running)
    constexpr int RepeatNote = 48;
    constexpr int Frz2Note = 16;
    // note ons / offs other than clock notes on a port: note, negative for an off
    auto heldNotes = [&] (const Harness &h, int port) {
        std::vector<int> result;
        for (const auto &n : sentNotes(h, port)) {
            if (n[2] != ClockNote) result.push_back(n[0] ? n[2] : -n[2]);
        }
        return result;
    };
    auto printInts = [] (const char *name, const std::vector<int> &values) {
        printf("%s:", name);
        for (int v : values) printf(" %d", v);
        printf("\n");
    };
    auto clockRises = [] (const Harness &h, uint32_t from, uint32_t to) {
        size_t count = 0;
        for (auto t : h.dio.ticks(0, true)) count += t >= from && t < to ? 1 : 0;
        return count;
    };

    CASE("beat repeat: shift + page + S3 loops 3 steps, CLK OUT keeps running, repeat note; a stutter joining is a freeze") {
        Harness &h = midiHarness();
        h.simulator->wait(400);
        const Page *top = h.app->ui.topPage();
        h.midi.events.clear();
        h.dio.edges.clear();
        GateRecorder r { 0 };
        std::vector<int> steps, lengths;
        h.run(48 * 19, [&] (uint32_t tick) {
            auto set = [&] (int key, bool pressed) { h.simulator->setButton(key, pressed); };
            if (tick == 245) set(Key::Page, true);
            if (tick == 247) set(Key::Shift, true);
            if (tick == 250) set(Key::Step2, true);
            // T5 pressed last: stutter 5 leads; T5 released: back to repeat 3
            if (tick == 440) set(Key::Track4, true);
            if (tick == 650) set(Key::Track4, false);
            if (tick == 700) { set(Key::Shift, false); set(Key::Page, false); }
            if (tick == 780) set(Key::Step2, false);
            int length = h.engine().muxEngine().liveLoopLength();
            if (lengths.empty() || lengths.back() != length) lengths.push_back(length);
            size_t before = r.rises.size();
            r.observe(h, tick);
            if (r.rises.size() != before) steps.push_back(h.trackEngine(0).as<NoteTrackEngine>().currentStep());
        });
        printInts("beat repeat steps", steps);
        // the same steps as the stutter test
        expectTrue(steps == std::vector<int>({ 0, 1, 2, 3, 4, 5, 3, 4, 5, 3, 0, 1, 2, 3, 1, 2, 3, 6, 7, 8 }));
        expectTrue(lengths == std::vector<int>({ 0, 3, 5, 3, 0 }));
        expectTrue(h.app->ui.topPage() == top);
        // CLK OUT: a pulse every 48 ticks except while the stutter is held (480, 528, 576, 624)
        expectEqual(clockRises(h, 0, 440), size_t(10));
        expectEqual(clockRises(h, 445, 650), size_t(0));
        expectEqual(clockRises(h, 655, 912), size_t(5));
        // loop note first, new kind on before the old one goes off
        auto notes = heldNotes(h, 0);
        printInts("beat repeat notes", notes);
        std::vector<int> held;
        for (int n : notes) if (std::abs(n) == FreezeNote || std::abs(n) == RepeatNote || n > 0) held.push_back(n);
        expectTrue(held == std::vector<int>({ 26, RepeatNote, 28, FreezeNote, Frz2Note, -RepeatNote, 26, RepeatNote, -FreezeNote, -RepeatNote }));
    }

    CASE("freeze clk out: Stop (default) / Run for the freeze sequence, manual, octa and stutter; octa out unchanged") {
        Harness &h = midiHarness();
        auto &section = h.project().muxSection();
        expectFalse(section.freezeClockRun());
        section.freezeSequence(0).setLastStep(63);
        section.freezeSequence(0).setStep(3, true);     // frozen 144 - 191
        section.midi().setOctaOutEnabled(true);
        for (bool run : { false, true }) {
            section.setFreezeClockRun(run);
            h.simulator->wait(10);
            h.midi.events.clear();
            h.dio.edges.clear();
            h.run(48 * 14, [&] (uint32_t tick) {
                auto &mux = h.engine().muxEngine();
                if (tick == 250) mux.setManualFreeze(true);
                if (tick == 350) mux.setManualFreeze(false);
                if (tick == 450) mux.setStutter(2);
                if (tick == 550) mux.setStutter(0);
            });
            auto notes = heldNotes(h, 0);
            printInts(run ? "run" : "stop", notes);
            int note = run ? RepeatNote : FreezeNote;
            expectEqual(h.midi.ticks(true, note).size(), size_t(3));
            expectEqual(h.midi.ticks(false, note).size(), size_t(3));
            expectEqual(h.midi.ticks(true, run ? FreezeNote : RepeatNote).size(), size_t(0));
            expectEqual(clockRises(h, 0, 672), size_t(run ? 14 : 9));
            size_t octa = 0;
            for (const auto &e : h.midi.events) octa += e.message.isControlChange() && e.message.controlNumber() == 48 ? 1 : 0;
            expectEqual(octa, size_t(6));
        }
        h.clearProject();
        h.simulator->wait(10);
    }

    CASE("repeat note in MuxSlave: freezes and loops, only the freeze note stops CLK OUT; own setting for own sources only") {
        Harness &h = midiHarness();
        auto &midi = h.project().muxSection().midi();
        midi.setOutPort(MuxMidiConfig::Port::Usb);
        h.project().clockSetup().setMode(ClockSetup::Mode::MuxSlave);
        h.simulator->wait(10);
        auto &mux = h.engine().muxEngine();
        for (bool run : { false, true }) {
            h.project().muxSection().setFreezeClockRun(run);
            h.simulator->sendMidi(0, MidiMessage(MidiMessage::Start));
            h.simulator->wait(10);
            h.midi.events.clear();
            auto note = [&] (int note, bool on) {
                h.simulator->sendMidi(0, on ? MidiMessage::makeNoteOn(14, note, 127) : MidiMessage::makeNoteOff(14, note));
                h.simulator->wait(5);
            };
            // 4 received clock notes, 100 ms apart: how many of them reach CLK OUT
            auto pulses = [&] () {
                h.dio.edges.clear();
                for (int i = 0; i < 4; ++i) {
                    note(ClockNote, true);
                    h.simulator->wait(40);
                    note(ClockNote, false);
                    h.simulator->wait(50);
                }
                return int(h.dio.ticks(0, true).size());
            };
            auto step = [&] () { return h.trackEngine(0).as<NoteTrackEngine>().currentStep(); };
            expectEqual(pulses(), 4);
            note(24, true); note(24, false); note(RepeatNote, true);
            int held = step();
            expectTrue(mux.frozen());
            expectEqual(pulses(), 4);
            expectEqual(step(), held);
            note(FreezeNote, true);
            expectEqual(pulses(), 0);
            note(RepeatNote, false);
            expectTrue(mux.frozen());
            expectEqual(pulses(), 0);
            note(RepeatNote, true);
            note(FreezeNote, false);
            expectTrue(mux.frozen());
            expectEqual(pulses(), 4);
            expectEqual(step(), held);
            // own source on top: its kind is this unit's setting
            mux.setManualFreeze(true);
            expectEqual(pulses(), run ? 4 : 0);
            mux.setManualFreeze(false);
            // passed on like the others
            expectTrue(heldNotes(h, 1) == std::vector<int>({ 24, -24, RepeatNote, FreezeNote, -RepeatNote, RepeatNote, -FreezeNote }));
            // watchdog: released, here and downstream
            h.midi.events.clear();
            h.simulator->wait(2500);
            expectFalse(mux.frozen());
            expectTrue(heldNotes(h, 1) == std::vector<int>({ -RepeatNote }));
            note(ClockNote, true); note(ClockNote, false);
            expectTrue(mux.frozen());
            expectTrue(heldNotes(h, 1) == std::vector<int>({ -RepeatNote, 24, -24, RepeatNote }));
            h.simulator->sendMidi(0, MidiMessage(MidiMessage::Stop));
            h.simulator->wait(200);
            expectFalse(mux.frozen());
        }
        h.clearProject();
        h.simulator->wait(10);
    }

    CASE("mux ext: a received repeat note loops ext tracks; ext freeze to mux: internal tracks too, CLK OUT keeps running") {
        Harness &h = harness();
        for (int note : { RepeatNote, FreezeNote }) {
            for (bool toMux : { false, true }) {
                extSetup(h, true, toMux);
                h.dio.edges.clear();
                auto run = extRun(h, 96 * 8, {
                    { 250, MidiMessage::makeNoteOn(14, 24, 127) }, { 251, MidiMessage::makeNoteOn(14, note, 127) },
                    { 252, MidiMessage::makeNoteOff(14, 24) }, { 600, MidiMessage::makeNoteOff(14, note) },
                });
                printExt("ext repeat / freeze", run);
                // held on step 2 (212) for the clock notes at 308 - 596, then 3 at 692
                expectTrue(run.steps[2] == std::vector<int>({ 0, 1, 2, 3 }));
                expectEqual(run.steps[0].size() < 12, toMux);
                // CLK OUT follows the own mux section: silent only if the received freeze applies to it
                expectEqual(clockRises(h, 260, 600), size_t(note == FreezeNote && toMux ? 0 : 7));
            }
        }
        h.clearProject();
        h.simulator->wait(10);
    }

    CASE("freeze clk out: page + S14 on the Freeze page") {
        Harness &h = harness();
        h.clearProject();
        h.simulator->wait(400);
        showPage(h, Key::Track6);
        h.simulator->wait(400);
        h.simulator->setButton(Key::Page, true);
        h.simulator->wait(5);
        h.simulator->setButton(Key::Step13, true);
        h.simulator->wait(5);
        h.simulator->rotateEncoder(1);
        h.simulator->wait(5);
        expectTrue(h.project().muxSection().freezeClockRun());
        h.simulator->rotateEncoder(-1);
        h.simulator->wait(5);
        expectFalse(h.project().muxSection().freezeClockRun());
        expectEqual(h.project().muxSection().resetMeasure(), 0);
        h.simulator->setButton(Key::Step13, false);
        h.simulator->setButton(Key::Page, false);
        h.simulator->wait(400);
        showPage(h, PageKeyMap::Track);
    }

    CASE("mux ext: settings, conflict when in and out share port and channel, version 51 loads off") {
        MuxMidiConfig midi;
        midi.clear();
        expectTrue(midi.extMuxIn());
        expectTrue(midi.busScope() == MuxMidiConfig::BusScope::AllTracks);
        expectFalse(midi.extEchoRisk(false));    // defaults: both MIDI (separate jacks), channel 15
        midi.setInPort(MuxMidiConfig::Port::Usb);
        midi.setOutPort(MuxMidiConfig::Port::Both);
        expectTrue(midi.extEchoRisk(false));
        midi.setOutChannel(3);
        expectFalse(midi.extEchoRisk(false));
        Track track;
        track.clear();
        expectTrue(track.clockSource() == Track::ClockSource::Mux);
        track.editClockSource(1, false);
        track.editClockSource(1, false);
        expectTrue(track.clockSource() == Track::ClockSource::MuxExt);
        FixedStringBuilder<16> str;
        track.printClockSource(str);
        expectEqual((const char *)str, "Mux Ext");
    }

    // doc/PATTERN_SYNC_SPEC.md, 7: every clock mode x every clock source, alone and mixed. Three clocks at different rates
    // for 3 s: the unit's tempo (160 BPM, 1/16 = 93.75 ms), MIDI clock (125 BPM, 1/16 = 120 ms), received clock notes (150 ms).
    // Track sources run at 1/8.
    typedef Track::ClockSource Source;
    auto clockCase = [] (ClockSetup::Mode mode, std::vector<Source> sources) {
        Harness &h = harness();
        h.project().clear();
        h.setupNoteTracks();
        h.project().setTempo(160.f);
        h.project().clockSetup().setMode(mode);
        for (size_t t = 0; t < sources.size(); ++t) {
            h.project().track(t).setClockSource(sources[t]);
            h.project().noteSequence(t, 0).setDivisor(24);
        }
        h.engine().clockStop();
        h.simulator->wait(20);
        if (mode == ClockSetup::Mode::Master) {
            h.engine().clockStart();
        } else {
            h.simulator->sendMidi(0, MidiMessage(MidiMessage::Start));
        }
        std::vector<int> count(sources.size(), 0), last(sources.size(), -1);
        for (int ms = 0; ms < 3000; ++ms) {
            // MIDI clock is sent in every mode, only Slave uses it
            if (ms % 20 == 0) h.simulator->sendMidi(0, MidiMessage(MidiMessage::Tick));
            if (ms % 150 == 10) h.simulator->sendMidi(0, MidiMessage::makeNoteOn(14, 13, 127));
            if (ms % 150 == 60) h.simulator->sendMidi(0, MidiMessage::makeNoteOff(14, 13));
            h.simulator->wait(1);
            for (size_t t = 0; t < sources.size(); ++t) {
                int step = h.trackEngine(t).as<NoteTrackEngine>().currentStep();
                if (step >= 0 && step != last[t]) ++count[t];
                last[t] = step;
            }
        }
        if (mode == ClockSetup::Mode::Master) {
            h.engine().clockStop();
        } else {
            h.simulator->sendMidi(0, MidiMessage(MidiMessage::Stop));
        }
        h.simulator->wait(20);
        h.project().clear();
        h.simulator->wait(20);
        return count;
    };
    auto expectClockCase = [&] (ClockSetup::Mode mode, int mux, int ext, int track) {
        auto near = [] (int a, int b) { return std::abs(a - b) <= 1; };
        int alone[] = { clockCase(mode, { Source::Mux })[0], clockCase(mode, { Source::MuxExt })[0], clockCase(mode, { Source::Track })[0] };
        auto mixed = clockCase(mode, { Source::Mux, Source::MuxExt, Source::Track });
        printf("alone %d %d %d, mixed %d %d %d\n", alone[0], alone[1], alone[2], mixed[0], mixed[1], mixed[2]);
        int expected[] = { mux, ext, track };
        for (int i = 0; i < 3; ++i) {
            expectTrue(near(alone[i], expected[i]));
            expectTrue(near(mixed[i], expected[i]));
        }
    };

    CASE("clock sources in Master: Mux and Track follow the tempo, Mux Ext the received notes, alone and mixed") {
        expectClockCase(ClockSetup::Mode::Master, 32, 20, 16);
    }

    CASE("clock sources in Slave: Mux and Track follow the MIDI clock, Mux Ext the received notes, alone and mixed") {
        expectClockCase(ClockSetup::Mode::Slave, 25, 20, 13);
    }

    CASE("clock sources in MuxSlave: Mux and Mux Ext follow the received notes, Track the unit's own tempo") {
        expectClockCase(ClockSetup::Mode::MuxSlave, 20, 20, 16);
    }

    // doc/PATTERN_SYNC_SPEC.md, 4: reset on pattern change
    // track 1 Mux, track 2 own clock (aligned), track 3 own clock (free), track 4 own clock curve, track 5 own clock arp
    auto resetSetup = [] () -> Harness & {
        Harness &h = midiHarness();
        h.setupNoteTracks(1);
        h.project().setTrackMode(3, Track::TrackMode::Curve);
        for (int t : { 1, 2, 3 }) h.project().track(t).setClockSource(Track::ClockSource::Track);
        h.project().track(2).noteTrack().setPlayMode(Types::PlayMode::Free);
        for (int p : { 0, 1 }) h.project().curveSequence(3, p).setDivisor(12);
        h.simulator->wait(20);
        h.midi.events.clear();
        h.dio.edges.clear();
        return h;
    };
    auto stepsOf = [] (Harness &h) {
        std::vector<int> steps;
        for (int t : { 0, 1, 2 }) steps.push_back(h.trackEngine(t).as<NoteTrackEngine>().currentStep());
        steps.push_back(h.trackEngine(3).as<CurveTrackEngine>().currentStep());
        return steps;
    };
    typedef std::vector<int> Steps;

    CASE("pattern reset: every track, both mux sequences and VEL / MOD restart, reset note and RST OUT; again on reselect") {
        Harness &h = resetSetup();
        h.run(48 * 16, [&] (uint32_t tick) {
            const auto &mux = h.engine().muxEngine();
            const auto &track1 = h.trackEngine(0).as<NoteTrackEngine>();
            if (tick == 220) {
                expectTrue(stepsOf(h) == Steps({ 4, 4, 4, 4 }));
                expectEqual(track1.velModStep(VelModSection::Kind::Vel), 4);
                h.project().playState().selectPattern(1);
            }
            // from the change on (tick 221) everything counts from step 1
            if (tick == 224 || tick == 604) {
                expectTrue(stepsOf(h) == Steps({ 0, 0, 0, 0 }));
                expectEqual(track1.velModStep(VelModSection::Kind::Vel), 0);
                expectEqual(mux.clockStep(), 0);
                expectEqual(mux.freezeStep(), 0);
            }
            if (tick == 221 + 48 * 3 + 4) {
                expectTrue(stepsOf(h) == Steps({ 3, 3, 3, 3 }));
                expectEqual(mux.clockStep(), 3);
            }
            if (tick == 600) h.project().playState().selectPattern(1);     // the playing pattern again
        });
        expectTrue(h.midi.ticks(true, ResetNote) == std::vector<uint32_t>({ 221, 601 }));
        expectEqual(h.midi.ticks(false, ResetNote).size(), size_t(2));
        expectTrue(h.dio.ticks(1, true) == std::vector<uint32_t>({ 0, 221, 601 }));
        // the reset note goes out before the clock note of the same tick
        int reset = -1, clock = -1;
        for (size_t i = 0; i < h.midi.events.size(); ++i) {
            const auto &e = h.midi.events[i];
            if (e.tick != 221 || !e.message.isNoteOn()) continue;
            if (e.message.note() == ResetNote) reset = int(i);
            if (e.message.note() == ClockNote) clock = int(i);
        }
        expectTrue(reset >= 0 && reset < clock);
    }

    CASE("pattern reset: off, stopped and snapshots: nothing happens") {
        Harness &h = resetSetup();
        h.project().muxSection().setResetOnPatternChange(false);
        h.run(48 * 8, [&] (uint32_t tick) {
            if (tick == 220) h.project().playState().selectPattern(1);
            if (tick == 250) expectTrue(stepsOf(h) == Steps({ 5, 5, 5, 5 }));
        });
        expectTrue(h.midi.ticks(true, ResetNote).empty());
        h.project().muxSection().setResetOnPatternChange(true);
        h.simulator->wait(20);
        h.midi.events.clear();
        h.dio.edges.clear();
        h.project().playState().selectPattern(0);
        h.simulator->wait(50);
        expectEqual(h.trackEngine(0).pattern(), 0);
        expectTrue(h.midi.ticks(true, ResetNote).empty());
        expectTrue(h.dio.ticks(1, true).empty());
        h.run(48 * 12, [&] (uint32_t tick) {
            if (tick == 100) h.project().playState().createSnapshot();
            if (tick == 200) h.project().playState().commitSnapshot(3);
            if (tick == 300) h.project().playState().createSnapshot();
            if (tick == 400) h.project().playState().revertSnapshot();
            if (tick == 490) expectTrue(stepsOf(h) == Steps({ 10, 10, 10, 10 }));
        });
        expectEqual(h.trackEngine(0).pattern(), 3);
        expectTrue(h.midi.ticks(true, ResetNote).empty());
    }

    CASE("pattern reset: also when only one track changes; reset measures count from it; the arp starts at its first note") {
        Harness &h = resetSetup();
        h.project().setTrackMode(4, Track::TrackMode::Arp);
        auto &arp = h.project().arpSequence(4, 0);
        for (int i = 0; i < 12; ++i) arp.step(i).setGate(i < 5);
        h.project().muxSection().setResetMeasure(1);
        h.project().noteSequence(1, 0).setResetMeasure(1);
        h.simulator->wait(20);
        std::vector<int> arpSteps;
        h.run(48 * 24, [&] (uint32_t tick) {
            if (tick == 300) h.project().playState().selectTrackPattern(7, 1);
            if (tick == 304) expectTrue(stepsOf(h) == Steps({ 0, 0, 0, 0 }));
            if (tick == 304 || tick == 304 + 48) arpSteps.push_back(h.trackEngine(4).as<ArpTrackEngine>().currentStep());
            // one bar after the reset, not at the transport's bar (768)
            if (tick == 780) expectTrue(stepsOf(h) == Steps({ 9, 9, 9, 9 }));
            if (tick == 301 + 768 + 4) expectTrue(stepsOf(h)[0] == 0 && stepsOf(h)[1] == 0);
        });
        expectTrue(h.midi.ticks(true, ResetNote) == std::vector<uint32_t>({ 0, 301, 1069 }));
        for (int x : arpSteps) printf("arp step %d\n", x);
        expectEqual(arpSteps[0], 0);
        expectEqual(arpSteps[1], 1);
        h.project().playState().selectPattern(0);
    }

    CASE("pattern reset: a new song slot resets (option), a repeated slot doesn't") {
        for (bool option : { true, false }) {
            Harness &h = resetSetup();
            h.project().muxSection().midi().setSongPatternChange(option);
            auto &song = h.project().song();
            song.chainPattern(0);
            song.chainPattern(1);
            song.editRepeats(0, 1);
            h.simulator->wait(20);
            h.run(768 * 3 + 20, [&] (uint32_t tick) {
                if (tick == 5) h.project().playState().playSong(0);
            });
            auto resets = h.midi.ticks(true, ResetNote);
            for (auto t : resets) printf("option %d: reset at %u\n", option, t);
            // slot 1 plays bars 1 and 2 (start: a new slot), slot 2 from bar 3
            if (option) {
                expectTrue(resets == std::vector<uint32_t>({ 6, 1536, 2304 }));
            } else {
                expectTrue(resets.empty());
            }
            h.project().playState().stopSong();
            h.simulator->wait(20);
        }
    }

    CASE("pattern reset: on a MuxSlave that mirrors: its tracks restart, the reset note goes on with the received ones") {
        Harness &h = midiHarness();
        h.setupNoteTracks(1);
        h.project().clockSetup().setMode(ClockSetup::Mode::MuxSlave);
        h.simulator->wait(20);
        h.midi.events.clear();
        std::vector<MidiRecorder::Event> feed;
        for (uint32_t t = 10; t < 700; t += 48) {
            feed.push_back({ t, 0, MidiMessage::makeNoteOn(14, 13, 127) });
            feed.push_back({ t + 24, 0, MidiMessage::makeNoteOff(14, 13) });
        }
        std::vector<int> steps;
        h.runSlave(feed, 500, [&] (uint32_t tick) {
            if (tick == 230) h.project().playState().selectPattern(1);  // step 5 plays since 202
            if (tick == 225 || tick == 270 || tick == 320) steps.push_back(h.trackEngine(0).as<NoteTrackEngine>().currentStep());
        });
        for (int x : steps) printf("step %d\n", x);
        expectTrue(steps == Steps({ 4, 0, 1 }));
        expectEqual(h.midi.ticks(true, ResetNote).size(), size_t(1));
        expectEqual(h.midi.ticks(false, ResetNote).size(), size_t(1));
        h.project().clockSetup().setMode(ClockSetup::Mode::Auto);
        h.project().playState().selectPattern(0);
        h.simulator->wait(20);
    }

    // doc/PATTERN_SYNC_SPEC.md, 1 - 3: pattern notes and the hermod+ program change
    typedef std::vector<std::vector<int>> Notes;
    auto patternNote = [] (Harness &h, int port, int note, bool on = true) {
        h.simulator->sendMidi(port, on ? MidiMessage::makeNoteOn(14, note, 127) : MidiMessage::makeNoteOff(14, note));
    };
    auto patterns = [] (Harness &h) {
        std::vector<int> result;
        for (int t = 0; t < CONFIG_TRACK_COUNT; ++t) result.push_back(h.trackEngine(t).pattern());
        return result;
    };
    auto all = [] (int pattern) { return std::vector<int>(CONFIG_TRACK_COUNT, pattern); };
    // program changes sent on a port: channel, program
    auto programChanges = [] (const Harness &h, int port) {
        std::vector<std::vector<int>> result;
        for (const auto &e : h.midi.events) {
            if (e.port == port && e.message.isProgramChange()) result.push_back({ e.message.channel(), e.message.programNumber() });
        }
        return result;
    };

    CASE("pattern in: notes 32 - 47 select pattern 1 - 16 in every clock mode, port setting, by hand still works, nothing sent back") {
        for (auto mode : { ClockSetup::Mode::Master, ClockSetup::Mode::Slave, ClockSetup::Mode::MuxSlave }) {
            Harness &h = midiHarness();
            h.project().clockSetup().setMode(mode);
            h.project().muxSection().midi().setOutSource(MuxMidiConfig::OutSource::Internal);
            h.simulator->wait(20);
            h.midi.events.clear();
            patternNote(h, 0, 47);
            patternNote(h, 0, 47, false);
            h.simulator->wait(5);
            expectTrue(patterns(h) == all(15));
            expectEqual(h.project().selectedPatternIndex(), 15);
            patternNote(h, 0, 32);
            h.simulator->wait(5);
            expectTrue(patterns(h) == all(0));
            expectEqual(h.midi.noteMessages(), size_t(0));
            // not locked: by hand, then by note
            h.project().playState().selectPattern(6);
            h.simulator->wait(5);
            expectTrue(patterns(h) == all(6));
            patternNote(h, 0, 34);
            h.simulator->wait(5);
            expectTrue(patterns(h) == all(2));
            // USB only / off / another channel
            patternNote(h, 1, 40);
            h.simulator->wait(5);
            expectTrue(patterns(h) == all(2));
            h.project().muxSection().midi().setPatternIn(MuxMidiConfig::PatternPort::Usb);
            patternNote(h, 0, 41);
            h.simulator->wait(5);
            expectTrue(patterns(h) == all(2));
            patternNote(h, 1, 40);
            h.simulator->wait(5);
            expectTrue(patterns(h) == all(8));
            h.project().muxSection().midi().setPatternIn(MuxMidiConfig::PatternPort::Off);
            patternNote(h, 0, 41);
            patternNote(h, 1, 41);
            h.simulator->wait(5);
            expectTrue(patterns(h) == all(8));
            h.project().muxSection().midi().setPatternIn(MuxMidiConfig::PatternPort::Midi);
            h.simulator->sendMidi(0, MidiMessage::makeNoteOn(3, 41, 127));
            h.simulator->wait(5);
            expectTrue(patterns(h) == all(8));
            // ignored during a snapshot, like the pattern page
            h.project().playState().createSnapshot();
            h.simulator->wait(5);
            patternNote(h, 0, 41);
            h.simulator->wait(5);
            h.project().playState().revertSnapshot();
            h.simulator->wait(5);
            expectTrue(patterns(h) == all(8));
            h.project().clear();
            h.simulator->wait(20);
        }
    }

    CASE("pattern in: immediate switches on the next tick, as pattern page follows its sync setting; no reset without a reset note") {
        Harness &h = resetSetup();
        auto *setting = h.app->model.settings().userSettings().get<PatternChange>(SettingPatternChange);
        int before = setting->getValue();
        setting->setValue(1);   // sync
        auto &midi = h.project().muxSection().midi();
        h.run(768 + 60, [&] (uint32_t tick) {
            if (tick == 220) patternNote(h, 0, 33);
            if (tick == 223) {
                expectTrue(patterns(h) == all(1));
                expectTrue(stepsOf(h) == Steps({ 4, 4, 4, 4 }));
                midi.setPatternInAsPage(true);
            }
            if (tick == 300) patternNote(h, 0, 34);
            if (tick == 760) expectTrue(patterns(h) == all(1));
            if (tick == 772) expectTrue(patterns(h) == all(2));     // on the bar
        });
        setting->setValue(before);
        expectTrue(h.midi.ticks(true, ResetNote).empty());
        expectTrue(h.midi.ticks(true, 33).empty() && h.midi.ticks(true, 34).empty());
    }

    CASE("pattern out: pattern note, then reset note, at the change; hermod+ program change; also stopped, one track, reselect") {
        Harness &h = resetSetup();
        auto &midi = h.project().muxSection().midi();
        midi.setHermodOut(MuxMidiConfig::PatternPort::Midi);
        h.run(700, [&] (uint32_t tick) {
            if (tick == 220) h.project().playState().selectPattern(4);
            if (tick == 400) h.project().playState().selectPattern(4);
            if (tick == 600) h.project().playState().selectTrackPattern(5, 9);
        });
        // order around the first change: program change and pattern note, reset, clock of the first step
        std::vector<int> order;
        for (const auto &e : h.midi.events) {
            if (e.tick < 219 || e.tick > 222 || e.port != 0) continue;
            if (e.message.isProgramChange()) order.push_back(1000 + e.message.programNumber());
            else if (e.message.isNoteOn()) order.push_back(e.message.note());
        }
        for (int x : order) printf("sent %d\n", x);
        expectTrue(order == Steps({ 36, 1004, 14, 13 }));
        expectEqual(h.midi.ticks(true, 36).size(), size_t(2));
        expectEqual(h.midi.ticks(false, 36).size(), size_t(2));
        expectEqual(h.midi.ticks(true, 41).size(), size_t(1));
        expectTrue(programChanges(h, 0) == Notes({ { 15, 4 }, { 15, 4 }, { 15, 9 } }));
        expectTrue(programChanges(h, 1).empty());

        // stopped: pattern note (with its note off) and program change, no reset
        h.midi.events.clear();
        midi.setHermodOut(MuxMidiConfig::PatternPort::Usb);
        midi.setHermodChannel(2);
        h.project().playState().selectPattern(7);
        h.simulator->wait(60);
        expectEqual(h.midi.ticks(true, 39).size(), size_t(1));
        expectEqual(h.midi.ticks(false, 39).size(), size_t(1));
        expectEqual(h.midi.noteMessages(), size_t(2));
        expectTrue(programChanges(h, 1) == Notes({ { 2, 7 } }));

        // a received change sends the program change only
        h.midi.events.clear();
        patternNote(h, 0, 35);
        h.simulator->wait(60);
        expectEqual(h.midi.noteMessages(), size_t(0));
        expectTrue(programChanges(h, 1) == Notes({ { 2, 3 } }));

        // reset on pattern change off: reselecting sends nothing, a change does
        h.project().muxSection().setResetOnPatternChange(false);
        h.midi.events.clear();
        h.project().playState().selectPattern(3);
        h.simulator->wait(60);
        expectTrue(h.midi.events.empty());
        h.project().playState().selectPattern(5);
        h.simulator->wait(60);
        expectEqual(h.midi.noteMessages(), size_t(2));
        // mux midi out off: no pattern note
        midi.setSendEnabled(false);
        h.simulator->wait(5);
        h.midi.events.clear();
        h.project().playState().selectPattern(6);
        h.simulator->wait(60);
        expectEqual(h.midi.noteMessages(), size_t(0));
        h.project().clear();
        h.simulator->wait(20);
    }

    CASE("pattern sync chain A -> B -> C: B passes pattern and reset on once, no second reset; a change by hand on B goes to C") {
        // A: a master changes to pattern 2 at tick 220
        Harness &h = midiHarness();
        h.setupNoteTracks(1);
        h.run(500, [&] (uint32_t tick) {
            if (tick == 220) h.project().playState().selectPattern(1);
        });
        auto feed = h.midi.events;
        // B, then C: MuxSlaves, each fed with what the unit before sent
        for (const char *unit : { "B", "C" }) {
            h.project().clear();
            h.setupNoteTracks();
            h.setupNoteTracks(1);
            h.project().clockSetup().setMode(ClockSetup::Mode::MuxSlave);
            h.simulator->wait(20);
            expectTrue(patterns(h) == all(0));
            h.midi.events.clear();
            std::vector<int> steps;
            h.runSlave(feed, 450, [&] (uint32_t tick) {
                if (tick == 232) steps.push_back(h.trackEngine(0).as<NoteTrackEngine>().currentStep());
            });
            printf("%s step %d\n", unit, steps[0]);
            expectEqual(steps[0], 0);
            expectTrue(patterns(h) == all(1));
            expectEqual(h.midi.ticks(true, 33).size(), size_t(1));
            expectEqual(h.midi.ticks(false, 33).size(), size_t(1));
            expectEqual(h.midi.ticks(true, ResetNote).size(), size_t(1));
            feed = h.midi.events;
        }
        // by hand on a mirroring unit: its own pattern and reset note
        h.midi.events.clear();
        h.runSlave(feed, 450, [&] (uint32_t tick) {
            if (tick == 400) h.project().playState().selectPattern(8);
        });
        expectEqual(h.midi.ticks(true, 40).size(), size_t(1));
        expectEqual(h.midi.ticks(false, 40).size(), size_t(1));
        expectEqual(h.midi.ticks(true, ResetNote).size(), size_t(2));
        h.project().clear();
        h.simulator->wait(20);
    }

    // doc/PATTERN_SYNC_SPEC.md, 5: freeze and reset for every track, freeze return
    // tracks 1-4 on the mux clock (note, curve, logic, arp), 5-8 the same on their own clock
    auto freezeSetup = [] (Types::PlayMode playMode, Types::RunMode runMode, bool stageRepeats) -> Harness & {
        Harness &h = midiHarness();
        for (int t = 0; t < CONFIG_TRACK_COUNT; ++t) {
            auto &track = h.project().track(t);
            switch (t % 4) {
            case 1: h.project().setTrackMode(t, Track::TrackMode::Curve); break;
            case 2: h.project().setTrackMode(t, Track::TrackMode::Logic); break;
            case 3: h.project().setTrackMode(t, Track::TrackMode::Arp); break;
            }
            track.setClockSource(t < 4 ? Track::ClockSource::Mux : Track::ClockSource::Track);
            switch (t % 4) {
            case 0: {
                auto &sequence = h.project().noteSequence(t, 0);
                sequence.setLastStep(10);
                sequence.setRunMode(runMode);
                if (stageRepeats) sequence.step(5).setStageRepeats(2);
                track.noteTrack().setPlayMode(playMode);
                break;
            }
            case 1: {
                auto &sequence = h.project().curveSequence(t, 0);
                sequence.setDivisor(12);
                sequence.setLastStep(6);
                sequence.setRunMode(runMode);
                track.curveTrack().setPlayMode(playMode);
                break;
            }
            case 2: {
                auto &sequence = h.project().logicSequence(t, 0);
                sequence.setLastStep(12);
                sequence.setRunMode(runMode);
                if (stageRepeats) sequence.step(4).setStageRepeats(1);
                track.logicTrack().setPlayMode(playMode);
                break;
            }
            case 3:
                for (int i = 0; i < 12; ++i) h.project().arpSequence(t, 0).step(i).setGate(i < 7);
                break;
            }
        }
        h.project().setFreezeReturnAll(true);
        // VEL / MOD of track 1: lengths and divs of their own
        h.project().velMod().settings(0, 0, VelModSection::Kind::Vel).setLength(5);
        h.project().velMod().settings(0, 0, VelModSection::Kind::Mod).setMuxDiv(3);
        h.simulator->wait(20);
        return h;
    };
    auto freezeSteps = [] (Harness &h) {
        std::vector<int> steps;
        for (int t = 0; t < CONFIG_TRACK_COUNT; ++t) {
            const auto &engine = h.trackEngine(t);
            switch (t % 4) {
            case 0: steps.push_back(engine.as<NoteTrackEngine>().currentStep()); break;
            case 1: steps.push_back(engine.as<CurveTrackEngine>().currentStep()); break;
            case 2: steps.push_back(engine.as<LogicTrackEngine>().currentStep()); break;
            case 3: steps.push_back(engine.as<ArpTrackEngine>().currentStep()); break;
            }
        }
        const auto &track1 = h.trackEngine(0).as<NoteTrackEngine>();
        steps.push_back(track1.velModStep(VelModSection::Kind::Vel));
        steps.push_back(track1.velModStep(VelModSection::Kind::Mod));
        return steps;
    };
    // steps in the middle of every 1/16, with a stutter of the given length held for the 1/16s 5 to 5 + count - 1
    auto freezeRun = [&] (Harness &h, int length, int count, int sixteenths) {
        std::vector<std::vector<int>> result;
        h.run(48 * sixteenths, [&] (uint32_t tick) {
            if (length > 0 && tick == 48 * 5 - 20) h.engine().muxEngine().setStutter(length);
            if (length > 0 && tick == 48 * (5 + uint32_t(count)) - 20) h.engine().muxEngine().setStutter(0);
            if (tick % 48 == 24) result.push_back(freezeSteps(h));
        });
        h.engine().muxEngine().setStutter(0);
        return result;
    };
    auto expectSame = [] (const std::vector<int> &a, const std::vector<int> &b, const char *what, int at) {
        if (a != b) {
            printf("%s at %d:", what, at);
            for (int x : a) printf(" %d", x);
            printf("  expected:");
            for (int x : b) printf(" %d", x);
            printf("\n");
        }
        expectTrue(a == b);
    };

    CASE("jump ahead: after a freeze or loop every track is where it would be without it, on both clocks") {
        for (auto runMode : { Types::RunMode::Forward, Types::RunMode::Pendulum }) {
            for (auto playMode : { Types::PlayMode::Aligned, Types::PlayMode::Free }) {
                Harness &h = freezeSetup(playMode, runMode, playMode == Types::PlayMode::Free);
                expectTrue(h.project().freezeReturnAll() == Project::FreezeReturn::JumpAhead);
                auto plain = freezeRun(h, 0, 0, 16);
                for (int length : { 1, 3 }) {
                    auto frozen = freezeRun(h, length, 4, 16);
                    expectEqual(frozen.size(), plain.size());
                    for (int i = 0; i < int(plain.size()); ++i) {
                        if (i < 5 || i >= 9) {
                            expectSame(frozen[i], plain[i], "jump ahead", i);
                        } else if (length == 1) {
                            // held on the 5th step, own clock and mux clock alike
                            expectSame(frozen[i], plain[4], "held", i);
                        } else {
                            // loop of 3 (the arp holds): steps 3 4 5, 3
                            for (int t : { 0, 1, 2, 4, 5, 6 }) expectEqual(frozen[i][t], plain[2 + (i - 5) % 3][t]);
                            expectEqual(frozen[i][7], plain[4][7]);
                        }
                    }
                }
            }
        }
    }

    CASE("resume: after a freeze every track continues with the step after the held one, on both clocks") {
        for (auto playMode : { Types::PlayMode::Aligned, Types::PlayMode::Free }) {
            Harness &h = freezeSetup(playMode, Types::RunMode::Forward, false);
            h.project().setFreezeReturnAll(false);
            auto plain = freezeRun(h, 0, 0, 16);
            for (int length : { 1, 3 }) {
                auto frozen = freezeRun(h, length, 4, 16);
                for (int i = 9; i < 15; ++i) expectSame(frozen[i], plain[i - 4], "resume", i);
            }
        }
    }

    CASE("jump ahead: a long freeze (more steps than a counter holds), a freeze over the reset measure, stochastic tracks") {
        Harness &h = freezeSetup(Types::PlayMode::Aligned, Types::RunMode::Forward, false);
        for (int t : { 3, 7 }) h.project().setTrackMode(t, Track::TrackMode::Stochastic);
        h.project().noteSequence(4, 0).setResetMeasure(1);
        h.project().muxSection().clockSequence(0).setLastStep(0);
        h.project().muxSection().clockSequence(0).setStep(0, 1);    // 1/96: 8 ticks per mux step
        h.simulator->wait(20);
        std::vector<std::vector<int>> runs[2];
        for (int r = 0; r < 2; ++r) {
            h.run(48 * 60, [&] (uint32_t tick) {
                if (r == 1 && tick == 100) h.engine().muxEngine().setStutter(2);
                if (r == 1 && tick == 48 * 55 - 20) h.engine().muxEngine().setStutter(0);
                const auto &track1 = h.trackEngine(0).as<NoteTrackEngine>();
                if (tick > 48 * 55 + 10 && tick % 8 == 4) {
                    runs[r].push_back({ track1.currentStep(), h.trackEngine(4).as<NoteTrackEngine>().currentStep(),
                        h.trackEngine(5).as<CurveTrackEngine>().currentStep(), track1.velModStep(VelModSection::Kind::Vel),
                        track1.velModStep(VelModSection::Kind::Mod) });
                }
            });
            h.engine().muxEngine().setStutter(0);
        }
        expectTrue(runs[0].size() > 20 && runs[0].size() == runs[1].size());
        for (size_t i = 0; i < runs[0].size(); ++i) expectSame(runs[1][i], runs[0][i], "long", int(i));
    }

    CASE("bus freeze and reset: All Tracks reaches tracks on their own clock, Mux Tracks and Mux Ext don't; nothing sent back") {
        typedef MuxMidiConfig::BusScope BusScope;
        for (auto scope : { BusScope::AllTracks, BusScope::MuxTracks, BusScope::MuxExt }) {
            Harness &h = harness();
            extSetup(h, true, false);
            h.project().muxSection().midi().setBusScope(scope);
            h.project().setFreezeReturnAll(true);
            h.project().track(1).setClockSource(Track::ClockSource::Track);
            h.simulator->wait(10);
            std::vector<int> own, mux;
            extRun(h, 48 * 20, {
                { 250, MidiMessage::makeNoteOn(14, 25, 127) }, { 251, MidiMessage::makeNoteOff(14, 25) },
                { 252, MidiMessage::makeNoteOn(14, 15, 127) }, { 430, MidiMessage::makeNoteOff(14, 15) },
                { 620, MidiMessage::makeNoteOn(14, 14, 127) }, { 630, MidiMessage::makeNoteOff(14, 14) },
            }, [&] (uint32_t tick) {
                if (tick % 48 == 40 && tick < 48 * 12) {
                    mux.push_back(h.trackEngine(0).as<NoteTrackEngine>().currentStep());
                    own.push_back(h.trackEngine(1).as<NoteTrackEngine>().currentStep());
                }
                if (tick == 626) {
                    int step = h.trackEngine(1).as<NoteTrackEngine>().currentStep();
                    int step1 = h.trackEngine(0).as<NoteTrackEngine>().currentStep();
                    expectEqual(step, scope == BusScope::AllTracks ? 0 : 13);
                    expectEqual(step1, scope == BusScope::MuxExt ? 13 : 0);
                }
            });
            Steps plain = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 }, looped = { 0, 1, 2, 3, 4, 5, 4, 5, 4, 9, 10, 11 };
            expectSame(own, scope == BusScope::AllTracks ? looped : plain, "own clock", 0);
            expectSame(mux, scope == BusScope::MuxExt ? plain : looped, "mux", 0);
            expectTrue(h.midi.ticks(true, 15, 15, 1).empty());
            expectTrue(h.midi.ticks(true, 14, 15, 1).empty());
        }
    }

    CASE("bus freeze and reset in MuxSlave: All Tracks reaches a track on its own clock, Mux Tracks doesn't") {
        typedef MuxMidiConfig::BusScope BusScope;
        for (auto scope : { BusScope::AllTracks, BusScope::MuxTracks }) {
            Harness &h = midiHarness();
            h.project().clockSetup().setMode(ClockSetup::Mode::MuxSlave);
            h.project().muxSection().midi().setBusScope(scope);
            h.project().setFreezeReturnAll(true);
            h.project().track(1).setClockSource(Track::ClockSource::Track);
            h.simulator->wait(20);
            std::vector<MidiRecorder::Event> feed;
            for (uint32_t t = 10; t < 700; t += 48) {
                feed.push_back({ t, 0, MidiMessage::makeNoteOn(14, 13, 127) });
                if (t == 250) feed.push_back({ t, 0, MidiMessage::makeNoteOn(14, 15, 127) });
                if (t == 394) feed.push_back({ t, 0, MidiMessage::makeNoteOff(14, 15) });
                if (t == 538) feed.push_back({ t, 0, MidiMessage::makeNoteOn(14, 14, 127) });
                feed.push_back({ t + 24, 0, MidiMessage::makeNoteOff(14, 13) });
            }
            int frozen = -1, after = -1, reset = -1;
            h.runSlave(feed, 560, [&] (uint32_t tick) {
                int step = h.trackEngine(1).as<NoteTrackEngine>().currentStep();
                if (tick == 370) frozen = step;
                if (tick == 440) after = step;
                if (tick == 548) reset = step;
            });
            printf("slave own clock: %d %d %d\n", frozen, after, reset);
            expectEqual(frozen, scope == BusScope::AllTracks ? 5 : 7);
            expectEqual(after, 9);
            expectEqual(reset, scope == BusScope::AllTracks ? 0 : 11);
            h.project().clear();
            h.simulator->wait(20);
        }
    }

    CASE("linked tracks follow a freeze, a loop and the freeze return of a track on its own clock") {
        Harness &h = freezeSetup(Types::PlayMode::Aligned, Types::RunMode::Forward, false);
        h.project().setTrackMode(5, Track::TrackMode::Note);
        h.project().track(5).setLinkTrack(4);
        for (int i = 0; i < CONFIG_STEP_COUNT; ++i) h.project().noteSequence(5, 0).step(i).setGate(true);
        h.project().track(6).setLinkTrack(4);   // logic
        h.simulator->wait(20);
        for (bool ahead : { true, false }) {
            h.project().setFreezeReturnAll(ahead);
            for (int length : { 1, 3 }) {
                std::vector<int> steps[3];
                GateRecorder gate { 5 };
                h.run(48 * 13, [&] (uint32_t tick) {
                    if (tick == 48 * 5 - 20) h.engine().muxEngine().setStutter(length);
                    if (tick == 48 * 9 - 20) h.engine().muxEngine().setStutter(0);
                    gate.observe(h, tick);
                    if (tick % 48 == 24) {
                        steps[0].push_back(h.trackEngine(4).as<NoteTrackEngine>().currentStep());
                        steps[1].push_back(h.trackEngine(5).as<NoteTrackEngine>().currentStep());
                        steps[2].push_back(h.trackEngine(6).as<LogicTrackEngine>().currentStep());
                    }
                });
                h.engine().muxEngine().setStutter(0);
                Steps expected = length == 1 ? Steps({ 0, 1, 2, 3, 4, 4, 4, 4, 4 }) : Steps({ 0, 1, 2, 3, 4, 2, 3, 4, 2 });
                for (int i = 0; i < 4; ++i) expected.push_back(ahead ? (9 + i) % 11 : 5 + i);
                for (int t = 0; t < 3; ++t) expectSame(steps[t], expected, "linked", t);
                // held steps are retriggered
                expectTrue(gate.rises.size() >= 12);
            }
        }
        h.project().clear();
        h.simulator->wait(20);
    }

    // doc/FRZ2_NORST_SPEC.md
    typedef MuxMidiConfig::Frz2Send Frz2Send;
    typedef Track::FreezeSource FrzSource;
    enum Keys { StutterKey, RepeatKey, EncoderKey };

    CASE("frz2 send: which freezes also send note 16, with freeze or repeat, one loop note, same tick on and off") {
        for (auto send : { Frz2Send::Off, Frz2Send::ClkStopKeys, Frz2Send::AllKeys }) {
            for (bool run : { false, true }) {
                for (int key : { StutterKey, RepeatKey, EncoderKey }) {
                    Harness &h = midiHarness();
                    auto &section = h.project().muxSection();
                    section.midi().setFrz2Send(send);
                    section.setFreezeClockRun(run);
                    h.simulator->wait(5);
                    h.midi.events.clear();
                    auto set = [&] (bool on) {
                        auto &mux = h.engine().muxEngine();
                        if (key == StutterKey) mux.setStutter(on ? 3 : 0);
                        if (key == RepeatKey) mux.setBeatRepeat(on ? 3 : 0);
                        if (key == EncoderKey) mux.setManualFreeze(on);
                    };
                    h.run(48 * 9, [&] (uint32_t tick) {
                        if (tick == 200) set(true);
                        if (tick == 330) set(false);
                    });
                    set(false);
                    bool stops = key != RepeatKey && !run;
                    bool frz2 = send == Frz2Send::AllKeys || (send == Frz2Send::ClkStopKeys && stops);
                    int held = stops ? FreezeNote : RepeatNote;
                    int loop = key == EncoderKey ? 24 : 26;
                    auto expected = frz2 ? Steps({ loop, held, Frz2Note, -loop, -Frz2Note, -held }) : Steps({ loop, held, -loop, -held });
                    expectSame(heldNotes(h, 0), expected, "frz2 notes", int(send) * 100 + run * 10 + key);
                    if (frz2) {
                        expectTrue(h.midi.ticks(true, Frz2Note) == h.midi.ticks(true, held));
                        expectTrue(h.midi.ticks(false, Frz2Note) == h.midi.ticks(false, held));
                    }
                }
            }
        }
    }

    CASE("frz2 send: the freeze sequence and octa freeze never send it; a stutter on top of the sequence adds it only while held") {
        Harness &h = midiHarness();
        h.project().muxSection().midi().setFrz2Send(Frz2Send::AllKeys);
        h.project().muxSection().midi().setOctaInEnabled(true);
        auto &freeze = h.project().muxSection().freezeSequence(0);
        for (int i = 4; i < 10; ++i) { freeze.setStep(i, true); freeze.setLoop(i, 2); }
        h.run(48 * 15, [&] (uint32_t tick) {
            if (tick == 250) h.engine().muxEngine().setStutter(4);
            if (tick == 350) h.engine().muxEngine().setStutter(0);
            if (tick == 560) h.simulator->sendMidi(0, MidiMessage::makeControlChange(10, 48, 127));
            if (tick == 640) h.simulator->sendMidi(0, MidiMessage::makeControlChange(10, 48, 0));
        });
        std::vector<int> held;
        for (int n : heldNotes(h, 0)) if (std::abs(n) == FreezeNote || std::abs(n) == Frz2Note || n > 0) held.push_back(n);
        expectSame(held, Steps({ 25, FreezeNote, 27, Frz2Note, -Frz2Note, 25, -FreezeNote, 24, FreezeNote, -FreezeNote }), "sequence", 0);
    }

    CASE("frz2 received: per track Ext Frz / Ext Frz2, both notes are one freeze, clk out, not sent back") {
        auto note = [] (int n, bool on) { return on ? MidiMessage::makeNoteOn(14, n, 127) : MidiMessage::makeNoteOff(14, n); };
        Harness &h = harness();
        // tracks 1 - 4: both, only frz2, only frz, none; 1 and 2 on their own clock too
        for (auto clock : { Track::ClockSource::Mux, Track::ClockSource::Track }) {
            for (int kind = 0; kind < 3; ++kind) {      // frz2 + freeze, freeze only, freeze then frz2 released later
                extSetup(h, true, true);
                h.project().muxSection().midi().setBusScope(MuxMidiConfig::BusScope::AllTracks);
                h.project().setFreezeReturnAll(true);
                for (int t = 0; t < 4; ++t) {
                    auto &track = h.project().track(t);
                    track.setClockSource(clock);
                    track.setFreezeSource(FrzSource::Ext, t == 0 || t == 2);
                    track.setFreezeSource(FrzSource::Ext2, t == 0 || t == 1);
                }
                h.simulator->wait(10);
                h.midi.events.clear();
                std::vector<std::pair<uint32_t, MidiMessage>> feed = {
                    { 250, note(25, true) }, { 251, note(25, false) }, { 252, note(FreezeNote, true) } };
                if (kind != 1) feed.push_back({ 252, note(Frz2Note, true) });
                feed.push_back({ 425, note(FreezeNote, false) });
                if (kind != 1) feed.push_back({ kind == 0 ? 425u : 520u, note(Frz2Note, false) });
                std::vector<int> steps[4];
                extRun(h, 48 * 14, feed, [&] (uint32_t tick) {
                    if (tick % 48 == 40) for (int t = 0; t < 4; ++t) steps[t].push_back(h.trackEngine(t).as<NoteTrackEngine>().currentStep());
                });
                const Steps plain = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13 };
                const Steps looped = { 0, 1, 2, 3, 4, 5, 4, 5, 4, 9, 10, 11, 12, 13 };
                const Steps longer = { 0, 1, 2, 3, 4, 5, 4, 5, 4, 5, 4, 11, 12, 13 };
                int at = int(clock) * 10 + kind;
                expectSame(steps[0], kind == 2 ? longer : looped, "both", at);
                expectSame(steps[1], kind == 0 ? looped : kind == 1 ? plain : longer, "only frz2", at);
                expectSame(steps[2], looped, "only frz", at);
                expectSame(steps[3], plain, "none", at);
                expectTrue(h.midi.ticks(true, FreezeNote, 15, 1).empty() && h.midi.ticks(true, Frz2Note, 15, 1).empty());
            }
        }

        // clk out: frz2 stops it like freeze, unless a repeat note is held with it
        for (int held : { FreezeNote, RepeatNote, 0 }) {
            extSetup(h, true, true);
            h.dio.edges.clear();
            std::vector<std::pair<uint32_t, MidiMessage>> feed;
            if (held) feed.push_back({ 250, note(held, true) });
            feed.push_back({ 250, note(Frz2Note, true) });
            feed.push_back({ 595, note(Frz2Note, false) });
            if (held) feed.push_back({ 595, note(held, false) });
            extRun(h, 48 * 15, feed);
            expectEqual(clockRises(h, 260, 590), size_t(held == RepeatNote ? 7 : 0));
        }
        h.project().clear();
        h.simulator->wait(20);
    }

    CASE("freeze sources: each switch lets its own freezes through, on the mux clock and the track's own; clk out, notes unchanged") {
        enum What { Sequence, Route, Stutter, Repeat, Manual, Octa };
        for (int what : { Sequence, Route, Stutter, Repeat, Manual, Octa }) {
            Harness &h = midiHarness();
            auto &section = h.project().muxSection();
            h.project().setFreezeReturnAll(true);
            section.midi().setOctaInEnabled(true);
            auto source = what <= Route ? FrzSource::Int : what <= Manual ? FrzSource::Manual : FrzSource::Ext;
            // odd tracks: this source off, even tracks: only this source on. 5 - 8 on their own clock
            for (int t = 0; t < CONFIG_TRACK_COUNT; ++t) {
                auto &track = h.project().track(t);
                track.setClockSource(t < 4 ? Track::ClockSource::Mux : Track::ClockSource::Track);
                for (int i = 0; i < int(FrzSource::Last); ++i) track.setFreezeSource(FrzSource(i), (FrzSource(i) == source) == (t % 2 == 1));
            }
            if (what == Sequence) for (int i = 5; i < 9; ++i) section.freezeSequence(0).setStep(i, true);
            if (what == Route) {
                auto &route = h.project().routing().route(0);
                route.setTarget(Routing::Target::MuxFreeze);
                route.setTracks(1);
                route.setSource(Routing::Source::CvIn1);
                h.simulator->setAdc(0, 0.f);
            }
            // clock speed held by every freeze, whatever the tracks do
            section.clockSequence(0).setFreezeMuxClk(true);
            h.simulator->wait(20);
            h.midi.events.clear();
            std::vector<int> steps[CONFIG_TRACK_COUNT];
            h.run(48 * 13, [&] (uint32_t tick) {
                bool on = tick == 48 * 5 - 20, off = tick == 48 * 9 - 20;
                if (on || off) {
                    auto &mux = h.engine().muxEngine();
                    if (what == Route) h.simulator->setAdc(0, on ? 5.f : 0.f);
                    if (what == Stutter) mux.setStutter(on ? 1 : 0);
                    if (what == Repeat) mux.setBeatRepeat(on ? 1 : 0);
                    if (what == Manual) mux.setManualFreeze(on);
                    if (what == Octa) h.simulator->sendMidi(0, MidiMessage::makeControlChange(10, 48, on ? 127 : 0));
                }
                if (tick % 48 == 24) for (int t = 0; t < CONFIG_TRACK_COUNT; ++t) steps[t].push_back(h.trackEngine(t).as<NoteTrackEngine>().currentStep());
            });
            const Steps plain = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12 };
            const Steps held = { 0, 1, 2, 3, 4, 4, 4, 4, 4, 9, 10, 11, 12 };
            for (int t = 0; t < CONFIG_TRACK_COUNT; ++t) expectSame(steps[t], t % 2 ? held : plain, "source", what * 10 + t);
            expectEqual(h.midi.ticks(true, what == Repeat ? RepeatNote : FreezeNote).size(), size_t(1));
        }
        harness().project().clear();
        harness().simulator->wait(20);
    }

    CASE("freeze sources: a track that ignores a stutter keeps the sequence's loop; linked tracks use the settings of their source") {
        Harness &h = midiHarness();
        h.project().setFreezeReturnAll(true);
        auto &freeze = h.project().muxSection().freezeSequence(0);
        for (int i = 5; i < 11; ++i) { freeze.setStep(i, true); freeze.setLoop(i, 3); }
        h.project().track(1).setFreezeSource(FrzSource::Manual, false);
        h.project().track(2).setLinkTrack(1);
        h.project().track(3).setFreezeSource(FrzSource::Int, false);
        h.project().track(4).setLinkTrack(0);
        for (auto s : { FrzSource::Int, FrzSource::Manual }) h.project().track(4).setFreezeSource(s, false);
        h.simulator->wait(20);
        std::vector<int> steps[5];
        h.run(48 * 13, [&] (uint32_t tick) {
            if (tick == 48 * 7 - 20) h.engine().muxEngine().setStutter(1);
            if (tick == 48 * 9 - 20) h.engine().muxEngine().setStutter(0);
            if (tick % 48 == 24) for (int t = 0; t < 5; ++t) steps[t].push_back(h.trackEngine(t).as<NoteTrackEngine>().currentStep());
        });
        const Steps loop = { 0, 1, 2, 3, 4, 2, 3, 4, 2, 3, 4, 11, 12 };
        expectSame(steps[1], loop, "manual off", 0);
        expectSame(steps[2], loop, "linked to it", 0);
        expectSame(steps[3], Steps({ 0, 1, 2, 3, 4, 5, 6, 6, 6, 9, 10, 11, 12 }), "sequence off", 0);
        expectTrue(steps[0] != loop);
        expectSame(steps[4], steps[0], "linked to track 1", 0);
        h.project().clear();
        h.simulator->wait(20);
    }

    CASE("frz2 chain A -> B -> C: a stutter on A reaches C through B's mirror once; Ext Frz off, Ext Frz2 on follows it") {
        Harness &h = midiHarness();
        h.run(48 * 14, [&] (uint32_t tick) {
            if (tick == 250) h.engine().muxEngine().setStutter(2);
            if (tick == 440) h.engine().muxEngine().setStutter(0);
        });
        auto feed = h.midi.events;
        for (int unit = 0; unit < 2; ++unit) {
            h.project().clear();
            h.setupNoteTracks();
            h.project().clockSetup().setMode(ClockSetup::Mode::MuxSlave);
            h.project().track(1).setFreezeSource(FrzSource::Ext, false);
            h.project().track(2).setFreezeSource(FrzSource::Ext2, false);
            h.project().track(3).setFreezeSource(FrzSource::Ext, false);
            h.project().track(3).setFreezeSource(FrzSource::Ext2, false);
            h.simulator->wait(20);
            h.midi.events.clear();
            std::vector<int> steps[4];
            h.runSlave(feed, 48 * 13, [&] (uint32_t tick) {
                if (tick % 48 == 40) for (int t = 0; t < 4; ++t) steps[t].push_back(h.trackEngine(t).as<NoteTrackEngine>().currentStep());
            });
            for (int t = 0; t < 3; ++t) expectSame(Steps(steps[t].begin(), steps[t].begin() + 12), Steps({ 0, 1, 2, 3, 4, 5, 4, 5, 4, 5, 10, 11 }), "chain", unit * 10 + t);
            expectSame(Steps(steps[3].begin(), steps[3].begin() + 12), Steps({ 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 }), "chain", unit * 10 + 3);
            expectEqual(h.midi.ticks(true, Frz2Note).size(), size_t(1));
            expectEqual(h.midi.ticks(false, Frz2Note).size(), size_t(1));
            feed = h.midi.events;
        }
        h.project().clear();
        h.simulator->wait(20);
    }

    CASE("norst: the pattern changes without reset, reset note and rst out; pattern note and hermod+ still go out") {
        for (int type : { PlayState::Immediate, PlayState::Latched, PlayState::Synced }) {
            for (bool noReset : { true, false }) {
                Harness &h = resetSetup();
                auto &playState = h.project().playState();
                h.project().muxSection().midi().setHermodOut(MuxMidiConfig::PatternPort::Midi);
                h.project().curveSequence(3, 4).setDivisor(12);
                // 11 steps: on the bar an unreset track is on step 6
                for (int t : { 0, 1, 2 }) for (int p : { 0, 4 }) h.project().noteSequence(t, p).setLastStep(10);
                h.simulator->wait(5);
                h.dio.edges.clear();
                uint32_t change = type == PlayState::Synced ? 768 : 400;
                Steps before, after;
                h.run(850, [&] (uint32_t tick) {
                    if (tick == 220) playState.selectPattern(4, PlayState::ExecuteType(type), noReset);
                    if (tick == 400 && type == PlayState::Latched) playState.commitLatchedRequests();
                    if (type == PlayState::Immediate) change = 220;
                    if (tick == change - 5) before = stepsOf(h);
                    if (tick == change + 4) after = stepsOf(h);
                });
                expectTrue(patterns(h) == all(4));
                int at = type * 10 + noReset;
                bool moved = change == 768;     // the synced change is on a step
                if (noReset && !moved) expectSame(after, before, "norst", at);
                if (noReset && moved) expectSame(Steps(after.begin(), after.begin() + 3), Steps({ 5, 5, 5 }), "norst synced", at);
                if (!noReset) expectSame(after, Steps({ 0, 0, 0, 0 }), "reset", at);
                expectEqual(h.midi.ticks(true, ResetNote).size(), size_t(noReset ? 0 : 1));
                expectEqual(h.midi.ticks(true, 36).size(), size_t(1));
                expectEqual(programChanges(h, 0).size(), size_t(1));
                size_t resets = 0;
                for (auto t : h.dio.ticks(1, true)) resets += t > 10 ? 1 : 0;
                expectEqual(resets, size_t(noReset ? 0 : 1));
            }
        }

        // the same pattern again: nothing; mixed with a change that resets: a reset; the flag doesn't stick
        Harness &h = resetSetup();
        auto &playState = h.project().playState();
        h.run(700, [&] (uint32_t tick) {
            if (tick == 220) playState.selectPattern(0, PlayState::Immediate, true);
            if (tick == 300) { playState.selectTrackPattern(0, 2, PlayState::Immediate, true); playState.selectTrackPattern(1, 2); }
            if (tick == 400) playState.selectPattern(5, PlayState::Immediate, true);
            if (tick == 500) playState.selectPattern(6);
        });
        expectEqual(h.midi.ticks(true, 32).size(), size_t(0));
        expectTrue(h.midi.ticks(true, ResetNote) == std::vector<uint32_t>({ 301, 501 }));
        h.project().clear();
        h.simulator->wait(20);
    }

    CASE("norst key: held F4 on the pattern page, alone and with latch; commit during a snapshot") {
        Harness &h = resetSetup();
        auto set = [&] (int key, bool pressed) { h.simulator->setButton(key, pressed); };
        const Page *top = h.app->ui.topPage();
        h.run(1000, [&] (uint32_t tick) {
            if (tick == 200) set(Key::Pattern, true);
            if (tick == 210) set(Key::F3, true);
            if (tick == 220) set(Key::Step3, true);
            if (tick == 230) set(Key::Step3, false);
            // latch + norst: changes when latch is released, norst was released before
            if (tick == 300) set(Key::F0, true);
            if (tick == 310) set(Key::Step5, true);
            if (tick == 320) set(Key::Step5, false);
            if (tick == 330) set(Key::F3, false);
            if (tick == 380) expectTrue(patterns(h) == all(3));
            if (tick == 390) set(Key::F0, false);
            if (tick == 420) { expectTrue(patterns(h) == all(5)); expectTrue(h.midi.ticks(true, ResetNote).empty()); }
            // without the key: reset
            if (tick == 500) set(Key::Step6, true);
            if (tick == 510) set(Key::Step6, false);
            if (tick == 540) { expectTrue(patterns(h) == all(6)); expectEqual(h.midi.ticks(true, ResetNote).size(), size_t(1)); }
            // snapshot: the key commits
            if (tick == 600) h.project().playState().createSnapshot();
            if (tick == 650) set(Key::F3, true);
            if (tick == 660) { expectFalse(h.project().playState().snapshotActive()); set(Key::F3, false); }
            if (tick == 700) set(Key::Pattern, false);
        });
        for (int key : { int(Key::Pattern), int(Key::F3), int(Key::F0) }) set(key, false);
        h.simulator->wait(20);
        expectTrue(h.app->ui.topPage() == top);
        expectEqual(h.midi.ticks(true, 35).size(), size_t(1));
        expectEqual(h.midi.ticks(true, 37).size(), size_t(1));
        h.project().clear();
        h.simulator->wait(20);
    }

    // doc/FREEZE_RETURN_PER_TRACK_SPEC.md
    CASE("freeze return per track: jump ahead and resume side by side, every clock source, key, received and octa freezes") {
        enum What { Stutter, Loop, Frz2, Received, Octa };
        for (int what : { Stutter, Loop, Frz2, Received, Octa }) {
            Harness &h = harness();
            extSetup(h, true, true);
            auto &midi = h.project().muxSection().midi();
            midi.setBusScope(MuxMidiConfig::BusScope::AllTracks);
            midi.setOctaInEnabled(true);
            // mux, own clock, own clock in free play mode, mux ext: jump ahead on tracks 1, 3, 5, 7
            for (int t = 0; t < CONFIG_TRACK_COUNT; ++t) {
                auto &track = h.project().track(t);
                track.setClockSource(t < 2 ? Track::ClockSource::Mux : t < 6 ? Track::ClockSource::Track : Track::ClockSource::MuxExt);
                if (t == 4 || t == 5) track.noteTrack().setPlayMode(Types::PlayMode::Free);
                track.setFreezeJumpAhead(t % 2 == 0);
            }
            expectTrue(h.project().freezeReturnAll() == Project::FreezeReturn::Mixed);
            h.simulator->wait(10);
            auto note = [] (int n, bool on) { return on ? MidiMessage::makeNoteOn(14, n, 127) : MidiMessage::makeNoteOff(14, n); };
            // the received clock: one pulse per 1/16. Frozen for the three 1/16s 5 - 7
            std::vector<int> steps[CONFIG_TRACK_COUNT];
            h.run(48 * 13, [&] (uint32_t tick) {
                if (tick % 48 == 10) h.simulator->sendMidi(0, note(ClockNote, true));
                if (tick % 48 == 30) h.simulator->sendMidi(0, note(ClockNote, false));
                bool on = tick == 48 * 5 - 14, off = tick == 48 * 8 - 14;
                if (on || off) {
                    if (what == Stutter) h.engine().muxEngine().setStutter(on ? 1 : 0);
                    if (what == Loop) h.engine().muxEngine().setStutter(on ? 2 : 0);
                    if (what == Frz2) h.simulator->sendMidi(0, note(Frz2Note, on));
                    if (what == Received) h.simulator->sendMidi(0, note(FreezeNote, on));
                    if (what == Octa) h.simulator->sendMidi(0, MidiMessage::makeControlChange(10, 48, on ? 127 : 0));
                }
                if (tick % 48 == 28) for (int t = 0; t < CONFIG_TRACK_COUNT; ++t) steps[t].push_back(h.trackEngine(t).as<NoteTrackEngine>().currentStep());
            });
            h.engine().muxEngine().setStutter(0);
            bool own = what != Frz2 && what != Received;
            for (int t = 0; t < CONFIG_TRACK_COUNT; ++t) {
                Steps expected = { 0, 1, 2, 3, 4 };
                bool frozen = t < 6 || !own;    // mux ext tracks only follow the received freezes
                for (int i = 0; i < 3; ++i) expected.push_back(!frozen ? 5 + i : what == Loop ? 3 + i % 2 : 4);
                for (int i = 0; i < 5; ++i) expected.push_back(t % 2 == 0 || !frozen ? 8 + i : 5 + i);
                expectSame(steps[t], expected, "return per track", what * 10 + t);
            }
        }
        harness().project().clear();
        harness().simulator->wait(20);
    }

    CASE("freeze return per track: VEL / MOD follow their track, linked tracks the track they link to") {
        for (auto playMode : { Types::PlayMode::Aligned, Types::PlayMode::Free }) {
            Harness &h = midiHarness();
            using Kind = VelModSection::Kind;
            for (int t : { 0, 1, 2, 3 }) {
                h.project().track(t).noteTrack().setPlayMode(playMode);
                h.project().velMod().settings(t, 0, Kind::Vel).setLength(16);
                h.project().velMod().settings(t, 0, Kind::Mod).setLength(16);
            }
            h.project().setFreezeReturnAll(true);
            h.project().track(1).setFreezeJumpAhead(false);     // mux clock
            h.project().track(2).setClockSource(Track::ClockSource::Track);
            h.project().track(3).setClockSource(Track::ClockSource::Track);
            h.project().track(3).setFreezeJumpAhead(false);
            // linked with the other setting
            h.project().track(4).setLinkTrack(0);
            h.project().track(4).setFreezeJumpAhead(false);
            h.project().track(5).setLinkTrack(3);
            h.simulator->wait(20);
            Steps last;
            h.run(48 * 11, [&] (uint32_t tick) {
                if (tick == 48 * 5 - 14) h.engine().muxEngine().setStutter(1);
                if (tick == 48 * 8 - 14) h.engine().muxEngine().setStutter(0);
                if (tick == 48 * 9 + 24) {
                    for (int t = 0; t < 6; ++t) last.push_back(h.trackEngine(t).as<NoteTrackEngine>().currentStep());
                    for (int t = 0; t < 4; ++t) {
                        const auto &engine = h.trackEngine(t).as<NoteTrackEngine>();
                        last.push_back(engine.velModStep(Kind::Vel));
                        last.push_back(engine.velModStep(Kind::Mod));
                    }
                }
            });
            expectSame(last, Steps({ 9, 6, 9, 6, 9, 6, 9, 9, 6, 6, 9, 9, 6, 6 }), "vel/mod return", int(playMode));
        }
        harness().project().clear();
        harness().simulator->wait(20);
    }
}
