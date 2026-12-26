#include "UnitTest.h"

#include "../core/io/MemoryReaderWriter.h"

#include "core/io/VersionedSerializedWriter.h"
#include "core/io/VersionedSerializedReader.h"

#include "apps/sequencer/model/Project.h"
#include "apps/sequencer/model/ProjectVersion.h"
#include "apps/sequencer/ui/model/MuxMidiListModel.h"
#include "apps/sequencer/engine/generators/RangeRandomGenerator.h"
#include "apps/sequencer/model/ClipBoard.h"
#include "apps/sequencer/ui/model/OutputListModel.h"
#include "apps/sequencer/ui/model/MuxTrackListModel.h"
#include "apps/sequencer/ui/model/MuxSequenceListModel.h"
#include "apps/sequencer/ui/model/NoteTrackListModel.h"
#include "apps/sequencer/engine/generators/RandomGenerator.h"
#include "apps/sequencer/engine/generators/EuclideanGenerator.h"
#include "apps/sequencer/engine/generators/SequenceBuilder.h"

#include <cmath>
#include <memory>
#include <set>
#include <string>
#include <vector>

// created on first use: a Project built during static initialization would run before the
// scale tables (other translation units) are initialized
static Project &projectARef() { static std::unique_ptr<Project> p(new Project()); return *p; }
static Project &projectBRef() { static std::unique_ptr<Project> p(new Project()); return *p; }

UNIT_TEST("MuxSection") {

    CASE("clock value names") {
        expectEqual(std::string(MuxClockSequence::valueName(6)), std::string("1/16"));
        expectEqual(std::string(MuxClockSequence::valueName(4)), std::string("1/16T"));
        expectEqual(std::string(MuxClockSequence::valueName(96)), std::string("1/1"));
        expectTrue(MuxClockSequence::valueName(5) == nullptr);
        expectEqual(MuxClockSequence::TicksPerUnit, 8);
    }

    CASE("defaults") {
        MuxSection mux;
        mux.clear();
        for (int p = 0; p < MuxSection::SequenceCount; ++p) {
            for (int s = 0; s < CONFIG_STEP_COUNT; ++s) {
                expectEqual(mux.clockSequence(p).step(s), MuxClockSequence::DefaultValue);
                expectFalse(mux.freezeSequence(p).step(s));
            }
        }
        expectEqual(mux.clockSequence(0).firstStep(), 0);
        expectEqual(mux.clockSequence(0).lastStep(), 15);

        mux.clockSequence(0).setStep(0, 0);
        expectEqual(mux.clockSequence(0).step(0), MuxClockSequence::MinValue);
        mux.clockSequence(0).setStep(0, 200);
        expectEqual(mux.clockSequence(0).step(0), MuxClockSequence::MaxValue);

        mux.freezeSequence(0).setStep(63, true);
        expectTrue(mux.freezeSequence(0).step(63));
        mux.freezeSequence(0).toggleStep(63);
        expectFalse(mux.freezeSequence(0).step(63));
    }

    CASE("freeze probability: default 100%, per step, round trip, version 41 loads 100%") {
        MuxFreezeSequence freeze;
        freeze.clear();
        for (int s = 0; s < CONFIG_STEP_COUNT; ++s) {
            expectEqual(freeze.probability(s), MuxFreezeSequence::Probability::Max);
        }
        expectEqual(MuxFreezeSequence::Probability::Max, NoteSequence::GateProbability::Max);

        // neighbouring steps share a byte but are independent
        freeze.setProbability(10, 7);
        freeze.setProbability(11, 0);
        freeze.setProbability(63, 20);
        expectEqual(freeze.probability(10), 7);
        expectEqual(freeze.probability(11), 0);
        expectEqual(freeze.probability(12), MuxFreezeSequence::Probability::Max);
        expectEqual(freeze.probability(63), MuxFreezeSequence::Probability::Max);
        freeze.editProbability(11, -1);
        expectEqual(freeze.probability(11), 0);
        freeze.editProbability(10, 1);
        expectEqual(freeze.probability(10), 8);

        FixedStringBuilder<16> str;
        MuxFreezeSequence::printProbability(str, 15);
        expectEqual((const char *)str, "100.0%");

        // round trip at the latest version
        freeze.setStep(10, true);
        {
            std::vector<uint8_t> buffer(1024);
            MemoryWriter memoryWriter(buffer.data(), buffer.size());
            VersionedSerializedWriter writer([&] (const void *data, size_t len) { memoryWriter.write(data, len); }, ProjectVersion::Latest);
            freeze.write(writer);
            MemoryReader memoryReader(buffer.data(), buffer.size());
            VersionedSerializedReader reader([&] (void *data, size_t len) { memoryReader.read(data, len); }, ProjectVersion::Latest);
            MuxFreezeSequence b;
            b.clear();
            b.setProbability(10, 1);
            b.read(reader);
            expectTrue(b.step(10));
            expectEqual(b.probability(10), 8);
            expectEqual(b.probability(11), 0);
            expectEqual(b.probability(12), MuxFreezeSequence::Probability::Max);
        }

        // Version41 layout: settings and the step mask only
        {
            std::vector<uint8_t> buffer(1024);
            MemoryWriter memoryWriter(buffer.data(), buffer.size());
            VersionedSerializedWriter writer([&] (const void *data, size_t len) { memoryWriter.write(data, len); }, ProjectVersion::Version41);
            writer.write(uint16_t(12));         // divisor
            writer.write(uint8_t(0));           // reset measure
            writer.write(Types::RunMode::Forward);
            writer.write(uint8_t(0));           // first step
            writer.write(uint8_t(15));          // last step
            writer.write(uint64_t(1) << 5);     // steps
            MemoryReader memoryReader(buffer.data(), buffer.size());
            VersionedSerializedReader reader([&] (void *data, size_t len) { memoryReader.read(data, len); }, ProjectVersion::Version41);
            MuxFreezeSequence b;
            b.clear();
            b.setProbability(5, 3);
            b.read(reader);
            expectTrue(b.step(5));
            for (int s = 0; s < CONFIG_STEP_COUNT; ++s) {
                expectEqual(b.probability(s), MuxFreezeSequence::Probability::Max);
            }
        }

        // clearing the steps (page INIT) resets the probabilities
        freeze.clearSteps();
        expectFalse(freeze.step(10));
        expectEqual(freeze.probability(10), MuxFreezeSequence::Probability::Max);
    }

    CASE("freeze mux clk: default off, round trip, version 42 loads off") {
        MuxClockSequence clock;
        clock.clear();
        expectFalse(clock.freezeMuxClk());
        clock.setFreezeMuxClk(true);
        clock.setStep(3, 24);

        {
            std::vector<uint8_t> buffer(1024);
            MemoryWriter memoryWriter(buffer.data(), buffer.size());
            VersionedSerializedWriter writer([&] (const void *data, size_t len) { memoryWriter.write(data, len); }, ProjectVersion::Latest);
            clock.write(writer);
            MemoryReader memoryReader(buffer.data(), buffer.size());
            VersionedSerializedReader reader([&] (void *data, size_t len) { memoryReader.read(data, len); }, ProjectVersion::Latest);
            MuxClockSequence b;
            b.clear();
            b.read(reader);
            expectTrue(b.freezeMuxClk());
            expectEqual(b.step(3), 24);
        }

        // Version42 layout: settings and steps only
        {
            std::vector<uint8_t> buffer(1024);
            MemoryWriter memoryWriter(buffer.data(), buffer.size());
            VersionedSerializedWriter writer([&] (const void *data, size_t len) { memoryWriter.write(data, len); }, ProjectVersion::Version42);
            writer.write(uint16_t(12));         // divisor
            writer.write(uint8_t(0));           // reset measure
            writer.write(Types::RunMode::Forward);
            writer.write(uint8_t(0));           // first step
            writer.write(uint8_t(15));          // last step
            for (int s = 0; s < CONFIG_STEP_COUNT; ++s) writer.write(uint8_t(12));
            writer.write(uint8_t(0x5a));        // following data must not be read as freeze mux clk
            MemoryReader memoryReader(buffer.data(), buffer.size());
            VersionedSerializedReader reader([&] (void *data, size_t len) { memoryReader.read(data, len); }, ProjectVersion::Version42);
            MuxClockSequence b;
            b.clear();
            b.setFreezeMuxClk(true);
            b.read(reader);
            expectFalse(b.freezeMuxClk());
            expectEqual(b.step(63), 12);
        }
    }

    CASE("mux routing targets: rate based slowest / fastest, threshold, ids, conflicts") {
        Routing::Route route;
        route.setTarget(Routing::Target::MuxClock);
        expectFalse(Routing::isPerTrackTarget(Routing::Target::MuxClock));
        expectEqual(Routing::muxClockValue(route.min()), 24);
        expectEqual(Routing::muxClockValue(route.max()), 3);
        FixedStringBuilder<32> str;
        route.printMin(str);
        expectEqual((const char *)str, "24 1/4");
        str.reset();
        route.printMax(str);
        expectEqual((const char *)str, "3 1/32");

        // every clock value survives the rate conversion
        for (int v = 1; v <= 96; ++v) {
            expectEqual(Routing::muxClockValue(Routing::muxClockNormalized(v)), v);
        }
        // linear in rate: the middle of 24 (rate 4) .. 3 (rate 32) is rate 18 -> 96 / 18 = 5.33 -> 5
        expectEqual(Routing::muxClockValue((route.min() + route.max()) * 0.5f), 5);

        // encoder steps through clock values, right = slower; shift jumps to musical values
        route.editMin(1, false);
        expectEqual(Routing::muxClockValue(route.min()), 25);
        route.editMin(1, true);
        expectEqual(Routing::muxClockValue(route.min()), 32);
        route.editMax(-1, false);
        expectEqual(Routing::muxClockValue(route.max()), 2);
        // fastest slower than slowest pushes slowest along (min <= max in rate)
        route.editMax(40, false);
        expectEqual(Routing::muxClockValue(route.max()), 42);
        expectEqual(Routing::muxClockValue(route.min()), 42);

        route.setTarget(Routing::Target::MuxFreeze);
        str.reset();
        route.printMin(str);
        expectEqual((const char *)str, "1.0V");
        route.editMin(1, false);
        expectTrue(std::abs(Routing::muxFreezeThreshold(route.min()) - 1.1f) < 0.001f);
        route.editMin(10, true);
        expectTrue(std::abs(Routing::muxFreezeThreshold(route.min()) - 5.0f) < 0.001f);
        route.editMin(-100, false);
        expectTrue(std::abs(Routing::muxFreezeThreshold(route.min()) - 0.0f) < 0.001f);
        float max = route.max();
        route.editMax(-5, false);
        expectEqual(route.max(), max);
        str.reset();
        route.printMax(str);
        expectEqual((const char *)str, "n/a");

        // new serialized ids at the end, existing ids unchanged
        expectEqual(int(Routing::targetSerialize(Routing::Target::MuxClock)), 41);
        expectEqual(int(Routing::targetSerialize(Routing::Target::MuxFreeze)), 42);
        expectEqual(int(Routing::targetSerialize(Routing::Target::CurveMax)), 40);

        // round trip
        {
            Routing::Route a;
            a.setTarget(Routing::Target::MuxClock);
            a.setSource(Routing::Source::CvIn3);
            a.cvSource().setRange(Types::VoltageRange::Unipolar5V);
            a.editMin(1, false);
            std::vector<uint8_t> buffer(1024);
            MemoryWriter memoryWriter(buffer.data(), buffer.size());
            VersionedSerializedWriter writer([&] (const void *data, size_t len) { memoryWriter.write(data, len); }, ProjectVersion::Latest);
            a.write(writer);
            MemoryReader memoryReader(buffer.data(), buffer.size());
            VersionedSerializedReader reader([&] (void *data, size_t len) { memoryReader.read(data, len); }, ProjectVersion::Latest);
            Routing::Route b;
            b.read(reader);
            expectTrue(b == a);
            expectTrue(b.target() == Routing::Target::MuxClock);
            expectEqual(Routing::muxClockValue(b.min()), 25);
        }

        // several mux routes are allowed, other global targets still conflict
        auto &project = projectARef();
        project.clear();
        auto &routing = project.routing();
        routing.route(0).setTarget(Routing::Target::MuxClock);
        routing.route(1).setTarget(Routing::Target::MuxFreeze);
        Routing::Route edited;
        edited.setTarget(Routing::Target::MuxClock);
        expectEqual(routing.checkRouteConflict(edited, routing.route(5)), -1);
        edited.setTarget(Routing::Target::MuxFreeze);
        expectEqual(routing.checkRouteConflict(edited, routing.route(5)), -1);
        routing.route(2).setTarget(Routing::Target::Tempo);
        edited.setTarget(Routing::Target::Tempo);
        expectEqual(routing.checkRouteConflict(edited, routing.route(5)), 2);
        project.clear();
    }

    CASE("note step gate freeze: default D, eight values, round trip, version 44 loads D") {
        using Mode = NoteSequence::GateFreezeMode;
        NoteSequence::Step step;
        expectTrue(step.gateFreeze() == Mode::Default);
        expectEqual(NoteSequence::layerRange(NoteSequence::Layer::GateFreeze).min, 0);
        expectEqual(NoteSequence::layerRange(NoteSequence::Layer::GateFreeze).max, 7);
        expectEqual(NoteSequence::layerDefaultValue(NoteSequence::Layer::GateFreeze), 0);
        // the existing values keep their numbers, the ratios are appended
        const char *names[] = { "D", "NF", "1", "Od", "EV", "1:3", "1:4", "1:6" };
        for (int i = 0; i < 8; ++i) {
            expectEqual(std::string(NoteSequence::gateFreezeModeName(Mode(i))), std::string(names[i]));
        }

        // the 3 bits do not touch the other step data
        step.setStageRepeatsMode(Types::StageRepeatMode::Random);
        step.setCondition(Types::Condition(50));
        step.setGateFreeze(Mode::Even);
        expectTrue(step.gateFreeze() == Mode::Even);
        expectTrue(step.stageRepeatMode() == Types::StageRepeatMode::Random);
        expectEqual(int(step.condition()), 50);
        step.setLayerValue(NoteSequence::Layer::GateFreeze, 3);
        expectEqual(step.layerValue(NoteSequence::Layer::GateFreeze), 3);
        step.setGateFreeze(Mode(7));
        expectTrue(step.gateFreeze() == Mode::OneIn6);
        step.setGateFreeze(Mode(9));
        expectTrue(step.gateFreeze() == Mode::OneIn6);
        expectEqual(int(Mode::Even), 4);

        // filter
        expectTrue(NoteSequence::gateFreezePlays(Mode::First, 1));
        expectFalse(NoteSequence::gateFreezePlays(Mode::First, 2));
        expectTrue(NoteSequence::gateFreezePlays(Mode::Odd, 3));
        expectFalse(NoteSequence::gateFreezePlays(Mode::Odd, 4));
        expectFalse(NoteSequence::gateFreezePlays(Mode::Even, 1));
        expectTrue(NoteSequence::gateFreezePlays(Mode::Even, 6));
        for (int hit = 1; hit <= 13; ++hit) {
            expectEqual(NoteSequence::gateFreezePlays(Mode::OneIn3, hit), (hit - 1) % 3 == 0);
            expectEqual(NoteSequence::gateFreezePlays(Mode::OneIn4, hit), (hit - 1) % 4 == 0);
            expectEqual(NoteSequence::gateFreezePlays(Mode::OneIn6, hit), (hit - 1) % 6 == 0);
        }

        for (uint32_t version : { uint32_t(ProjectVersion::Latest), uint32_t(ProjectVersion::Version44) }) {
            NoteSequence::Step a;
            a.setGate(true);
            a.setNote(5);
            a.setGateFreeze(Mode::Odd);
            std::vector<uint8_t> buffer(64);
            MemoryWriter memoryWriter(buffer.data(), buffer.size());
            VersionedSerializedWriter writer([&] (const void *data, size_t len) { memoryWriter.write(data, len); }, version);
            a.write(writer);
            MemoryReader memoryReader(buffer.data(), buffer.size());
            VersionedSerializedReader reader([&] (void *data, size_t len) { memoryReader.read(data, len); }, version);
            NoteSequence::Step b;
            b.read(reader);
            bool latest = version == uint32_t(ProjectVersion::Latest);
            // a version 44 file never had gate freeze: the bits read as D
            expectTrue(b.gateFreeze() == (latest ? Mode::Odd : Mode::Default));
            expectTrue(b.gate());
            expectEqual(b.note(), 5);
        }
    }

    CASE("new project tracks follow the mux") {
        projectARef().clear();
        for (int t = 0; t < CONFIG_TRACK_COUNT; ++t) {
            expectTrue(projectARef().track(t).clockSource() == Track::ClockSource::Mux);
            expectEqual(projectARef().track(t).muxDiv(), 1);
        }
    }

    CASE("track clock source defaults to Mux on every init path (MUX_CLOCK_OUTPUT_SPEC addendum A)") {
        auto &project = projectARef();
        project.clear();
        // init a single track
        project.track(3).setClockSource(Track::ClockSource::Track);
        project.track(3).setMuxDiv(4);
        project.track(3).clear();
        expectTrue(project.track(3).clockSource() == Track::ClockSource::Mux);
        expectEqual(project.track(3).muxDiv(), 1);
        // changing the track type keeps the setting
        project.track(4).setClockSource(Track::ClockSource::Track);
        for (auto mode : { Track::TrackMode::Curve, Track::TrackMode::Stochastic, Track::TrackMode::Logic, Track::TrackMode::Note }) {
            project.setTrackMode(2, mode);
            project.setTrackMode(4, mode);
            expectTrue(project.track(2).clockSource() == Track::ClockSource::Mux);
            expectTrue(project.track(4).clockSource() == Track::ClockSource::Track);
        }
        // paste (same assignment the clipboard does) copies the setting; init brings back Mux
        project.track(5) = project.track(4);
        expectTrue(project.track(5).clockSource() == Track::ClockSource::Track);
        project.track(5).clear();
        expectTrue(project.track(5).clockSource() == Track::ClockSource::Mux);
        // init project
        project.clear();
        for (int t = 0; t < CONFIG_TRACK_COUNT; ++t) {
            expectTrue(project.track(t).clockSource() == Track::ClockSource::Mux);
            expectEqual(project.track(t).muxDiv(), 1);
        }
    }

    CASE("clock output source: default Mux, round trip, version 45 loads Master") {
        ClockSetup a;
        a.clear();
        expectTrue(a.clockOutputSource() == ClockSetup::ClockOutputSource::Mux);
        for (uint32_t version : { uint32_t(ProjectVersion::Latest), uint32_t(ProjectVersion::Version45) }) {
            for (auto source : { ClockSetup::ClockOutputSource::Mux, ClockSetup::ClockOutputSource::Master }) {
                a.setClockOutputSource(source);
                a.setClockOutputPulse(7);
                std::vector<uint8_t> buffer(1024);
                MemoryWriter memoryWriter(buffer.data(), buffer.size());
                VersionedSerializedWriter writer([&] (const void *data, size_t len) { memoryWriter.write(data, len); }, version);
                a.write(writer);
                MemoryReader memoryReader(buffer.data(), buffer.size());
                VersionedSerializedReader reader([&] (void *data, size_t len) { memoryReader.read(data, len); }, version);
                ClockSetup b;
                b.clear();
                b.read(reader);
                // a version 45 reader never reads the source byte
                bool latest = version == uint32_t(ProjectVersion::Latest);
                expectTrue(b.clockOutputSource() == (latest ? source : ClockSetup::ClockOutputSource::Master));
                expectEqual(b.clockOutputPulse(), 7);
            }
        }
    }

    CASE("no note monitoring: new project Monitor Mode Off, a project saved with Always loads Off") {
        projectARef().clear();
        expectTrue(projectARef().monitorMode() == Types::MonitorMode::Off);
        projectARef().setMonitorMode(Types::MonitorMode::Always);

        std::vector<uint8_t> buffer(1024 * 1024);
        MemoryWriter memoryWriter(buffer.data(), buffer.size());
        VersionedSerializedWriter writer([&] (const void *data, size_t len) { memoryWriter.write(data, len); }, ProjectVersion::Latest);
        projectARef().write(writer);
        MemoryReader memoryReader(buffer.data(), buffer.size());
        VersionedSerializedReader reader([&] (void *data, size_t len) { memoryReader.read(data, len); }, ProjectVersion::Latest);
        expectTrue(projectBRef().read(reader));
        expectTrue(projectBRef().monitorMode() == Types::MonitorMode::Off);
        projectARef().clear();
    }

    CASE("project round trip") {
        projectARef().clear();
        projectARef().track(2).setClockSource(Track::ClockSource::Track);
        projectARef().track(3).setMuxDiv(5);
        auto &clock = projectARef().muxSection().clockSequence(5);
        clock.setStep(7, 24);
        clock.setLastStep(31);
        clock.setDivisor(24);
        clock.setRunMode(Types::RunMode::Pendulum);
        clock.setResetMeasure(4);
        auto &freeze = projectARef().muxSection().freezeSequence(5);
        freeze.setStep(3, true);
        freeze.setStep(40, true);
        freeze.setFirstStep(2);

        std::vector<uint8_t> buffer(1024 * 1024);
        MemoryWriter memoryWriter(buffer.data(), buffer.size());
        VersionedSerializedWriter writer([&] (const void *data, size_t len) { memoryWriter.write(data, len); }, ProjectVersion::Latest);
        projectARef().write(writer);

        MemoryReader memoryReader(buffer.data(), buffer.size());
        VersionedSerializedReader reader([&] (void *data, size_t len) { memoryReader.read(data, len); }, ProjectVersion::Latest);
        expectTrue(projectBRef().read(reader));

        expectTrue(projectBRef().track(2).clockSource() == Track::ClockSource::Track);
        expectTrue(projectBRef().track(0).clockSource() == Track::ClockSource::Mux);
        expectEqual(projectBRef().track(3).muxDiv(), 5);

        const auto &clockB = projectBRef().muxSection().clockSequence(5);
        expectEqual(clockB.step(7), 24);
        expectEqual(clockB.step(8), MuxClockSequence::DefaultValue);
        expectEqual(clockB.lastStep(), 31);
        expectEqual(clockB.divisor(), 24);
        expectTrue(clockB.runMode() == Types::RunMode::Pendulum);
        expectEqual(clockB.resetMeasure(), 4);

        const auto &freezeB = projectBRef().muxSection().freezeSequence(5);
        expectTrue(freezeB.step(3));
        expectTrue(freezeB.step(40));
        expectFalse(freezeB.step(4));
        expectEqual(freezeB.firstStep(), 2);
    }

    CASE("mux midi defaults") {
        MuxSection mux;
        mux.clear();
        const auto &midi = mux.midi();
        expectTrue(midi.sendEnabled());
        expectTrue(midi.outPort() == MuxMidiConfig::Port::Midi);
        expectTrue(midi.inPort() == MuxMidiConfig::Port::Midi);
        expectEqual(midi.outChannel(), 14);
        expectEqual(midi.inChannel(), 14);
        expectEqual(midi.outNote(MuxMidiConfig::Clock), 13);
        expectEqual(midi.outNote(MuxMidiConfig::Reset), 14);
        expectEqual(midi.outNote(MuxMidiConfig::Freeze), 15);
        expectEqual(midi.inNote(MuxMidiConfig::Clock), 13);
        expectEqual(midi.inNote(MuxMidiConfig::Reset), 14);
        expectEqual(midi.inNote(MuxMidiConfig::Freeze), 15);
        expectEqual(mux.resetMeasure(), 0);

        FixedStringBuilder<16> str;
        MuxMidiConfig::printNote(str, 13);
        expectEqual((const char *)str, "C#0 (13)");
    }

    CASE("mux midi settings round trip, version 40 loads defaults") {
        MuxSection a;
        a.clear();
        a.setResetMeasure(8);
        a.midi().setSendEnabled(false);
        a.midi().setOutPort(MuxMidiConfig::Port::Both);
        a.midi().setOutChannel(2);
        a.midi().setOutNote(MuxMidiConfig::Freeze, 60);
        a.midi().setInPort(MuxMidiConfig::Port::Usb);
        a.midi().setInChannel(4);
        a.midi().setInNote(MuxMidiConfig::Clock, 36);

        for (uint32_t version : { uint32_t(ProjectVersion::Latest), uint32_t(ProjectVersion::Version40) }) {
            std::vector<uint8_t> buffer(64 * 1024);
            MemoryWriter memoryWriter(buffer.data(), buffer.size());
            VersionedSerializedWriter writer([&] (const void *data, size_t len) { memoryWriter.write(data, len); }, version);
            a.write(writer);

            MemoryReader memoryReader(buffer.data(), buffer.size());
            VersionedSerializedReader reader([&] (void *data, size_t len) { memoryReader.read(data, len); }, ProjectVersion::Latest);
            MuxSection b;
            b.clear();
            b.read(reader);

            bool latest = version == uint32_t(ProjectVersion::Latest);
            expectEqual(b.resetMeasure(), latest ? 8 : 0);
            expectEqual(b.midi().sendEnabled(), !latest);
            expectTrue(b.midi().outPort() == (latest ? MuxMidiConfig::Port::Both : MuxMidiConfig::Port::Midi));
            expectEqual(b.midi().outChannel(), latest ? 2 : 14);
            expectEqual(b.midi().outNote(MuxMidiConfig::Freeze), latest ? 60 : 15);
            expectTrue(b.midi().inPort() == (latest ? MuxMidiConfig::Port::Usb : MuxMidiConfig::Port::Midi));
            expectEqual(b.midi().inChannel(), latest ? 4 : 14);
            expectEqual(b.midi().inNote(MuxMidiConfig::Clock), latest ? 36 : 13);
        }
    }

    CASE("mux midi conflicts: routes, MIDI/CV tracks, MIDI outputs") {
        auto &project = projectARef();
        project.clear();
        expectEqual(MuxMidiListModel::conflicts(project).count, 0);

        // MIDI/CV track, omni on MIDI, full key range -> listens to the control notes
        project.setTrackMode(4, Track::TrackMode::MidiCv);
        auto &source = project.track(4).midiCvTrack().source();
        source.setPort(Types::MidiPort::Midi);
        source.setChannel(-1);
        auto report = MuxMidiListModel::conflicts(project);
        expectEqual(report.count, 1);
        expectEqual((const char *)report.first, "Track 5");

        // same track on channel 1 only, or above the control notes -> no conflict
        source.setChannel(0);
        expectEqual(MuxMidiListModel::conflicts(project).count, 0);
        source.setChannel(14);
        // (the pattern notes 32-47 are listened to while Pattern In is on)
        project.track(4).midiCvTrack().setLowNote(36);
        expectEqual(MuxMidiListModel::conflicts(project).count, 1);
        project.muxSection().midi().setPatternIn(MuxMidiConfig::PatternPort::Usb);
        // (48 is the repeat note)
        expectEqual(MuxMidiListModel::conflicts(project).count, 1);
        project.track(4).midiCvTrack().setLowNote(49);
        expectEqual(MuxMidiListModel::conflicts(project).count, 0);
        project.track(4).midiCvTrack().setLowNote(0);
        // USB only receive -> the MIDI port track does not conflict
        project.muxSection().midi().setInPort(MuxMidiConfig::Port::Usb);
        expectEqual(MuxMidiListModel::conflicts(project).count, 0);
        project.muxSection().midi().setInPort(MuxMidiConfig::Port::Both);
        expectEqual(MuxMidiListModel::conflicts(project).count, 1);

        // MIDI route on note D0 (14) channel 15
        auto &route = project.routing().route(2);
        route.setTarget(Routing::Target::Tempo);
        route.setSource(Routing::Source::Midi);
        route.midiSource().source().setPort(Types::MidiPort::Midi);
        route.midiSource().source().setChannel(14);
        route.midiSource().setEvent(Routing::MidiSource::Event::NoteMomentary);
        route.midiSource().setNote(14);
        report = MuxMidiListModel::conflicts(project);
        expectEqual(report.count, 2);
        expectEqual((const char *)report.first, "Route 3");

        // MIDI output on the send channel only counts when sending is enabled
        auto &output = project.midiOutput().output(0);
        output.setEvent(MidiOutput::Output::Event::Note);
        output.target().setPort(Types::MidiPort::Midi);
        output.target().setChannel(14);
        project.muxSection().midi().setSendEnabled(false);
        expectEqual(MuxMidiListModel::conflicts(project).count, 2);
        project.muxSection().midi().setSendEnabled(true);
        expectEqual(MuxMidiListModel::conflicts(project).count, 3);
    }

    CASE("octa freeze settings: defaults, ranges, round trip, version 46 loads defaults") {
        MuxMidiConfig d;
        d.clear();
        expectFalse(d.octaInEnabled());
        expectTrue(d.octaInPort() == MuxMidiConfig::Port::Midi);
        expectEqual(d.octaInChannel(), 10);
        expectEqual(d.octaThreshold(), 64);
        expectFalse(d.octaOutEnabled());
        expectTrue(d.octaOutPort() == MuxMidiConfig::Port::Midi);
        expectEqual(d.octaOutChannel(), 10);
        expectEqual(d.octaOutValue(), 127);
        expectEqual(d.octaOutRelease(), 0);
        expectFalse(d.octaLoopRisk());

        // ranges: threshold / value 1-127, release Off (-1) / 0-127
        d.setOctaThreshold(0);
        expectEqual(d.octaThreshold(), 1);
        d.setOctaOutValue(200);
        expectEqual(d.octaOutValue(), 127);
        d.setOctaOutRelease(0);
        d.editOctaOutRelease(-1, false);
        expectEqual(d.octaOutRelease(), int(MuxMidiConfig::OctaReleaseOff));
        d.editOctaOutRelease(-1, false);
        expectEqual(d.octaOutRelease(), int(MuxMidiConfig::OctaReleaseOff));
        FixedStringBuilder<16> str;
        d.printOctaOutRelease(str);
        expectEqual((const char *)str, "Off");

        MuxSection a;
        a.clear();
        auto &m = a.midi();
        m.setOctaInEnabled(true);
        m.setOctaInPort(MuxMidiConfig::Port::Usb);
        m.setOctaInChannel(3);
        m.setOctaThreshold(90);
        m.setOctaOutEnabled(true);
        m.setOctaOutPort(MuxMidiConfig::Port::Both);
        m.setOctaOutChannel(5);
        m.setOctaOutValue(100);
        m.setOctaOutRelease(MuxMidiConfig::OctaReleaseOff);

        for (uint32_t version : { uint32_t(ProjectVersion::Latest), uint32_t(ProjectVersion::Version46) }) {
            std::vector<uint8_t> buffer(64 * 1024);
            MemoryWriter memoryWriter(buffer.data(), buffer.size());
            VersionedSerializedWriter writer([&] (const void *data, size_t len) { memoryWriter.write(data, len); }, version);
            a.write(writer);

            MemoryReader memoryReader(buffer.data(), buffer.size());
            VersionedSerializedReader reader([&] (void *data, size_t len) { memoryReader.read(data, len); }, ProjectVersion::Latest);
            MuxSection b;
            b.clear();
            // older files must not keep whatever was set before loading
            b.midi().setOctaInEnabled(true);
            b.midi().setOctaOutRelease(77);
            b.read(reader);

            bool latest = version == uint32_t(ProjectVersion::Latest);
            const auto &r = b.midi();
            expectEqual(r.octaInEnabled(), latest);
            expectTrue(r.octaInPort() == (latest ? MuxMidiConfig::Port::Usb : MuxMidiConfig::Port::Midi));
            expectEqual(r.octaInChannel(), latest ? 3 : 10);
            expectEqual(r.octaThreshold(), latest ? 90 : 64);
            expectEqual(r.octaOutEnabled(), latest);
            expectTrue(r.octaOutPort() == (latest ? MuxMidiConfig::Port::Both : MuxMidiConfig::Port::Midi));
            expectEqual(r.octaOutChannel(), latest ? 5 : 10);
            expectEqual(r.octaOutValue(), latest ? 100 : 127);
            expectEqual(r.octaOutRelease(), latest ? int(MuxMidiConfig::OctaReleaseOff) : 0);
        }
    }

    CASE("octa freeze conflicts: CC48 routes, CC48 MIDI outputs, in/out loop") {
        auto &project = projectARef();
        project.clear();
        auto &midi = project.muxSection().midi();

        // CC 48 route on channel 11, MIDI port: only a conflict while octa in is on
        auto &route = project.routing().route(1);
        route.setTarget(Routing::Target::Tempo);
        route.setSource(Routing::Source::Midi);
        route.midiSource().source().setPort(Types::MidiPort::Midi);
        route.midiSource().source().setChannel(10);
        route.midiSource().setEvent(Routing::MidiSource::Event::ControlAbsolute);
        route.midiSource().setControlNumber(48);
        expectEqual(MuxMidiListModel::conflicts(project).count, 0);
        midi.setOctaInEnabled(true);
        auto report = MuxMidiListModel::conflicts(project);
        expectEqual(report.count, 1);
        expectEqual((const char *)report.first, "Route 2");
        route.midiSource().setControlNumber(49);
        expectEqual(MuxMidiListModel::conflicts(project).count, 0);
        route.clear();

        // MIDI output sending CC 48 on channel 11: only while octa out is on
        auto &output = project.midiOutput().output(3);
        output.setEvent(MidiOutput::Output::Event::ControlChange);
        output.setControlNumber(48);
        output.target().setPort(Types::MidiPort::Midi);
        output.target().setChannel(10);
        midi.setOctaInEnabled(false);
        expectEqual(MuxMidiListModel::conflicts(project).count, 0);
        midi.setOctaOutEnabled(true);
        report = MuxMidiListModel::conflicts(project);
        expectEqual(report.count, 1);
        expectEqual((const char *)report.first, "MidiOut 4");
        output.setEvent(MidiOutput::Output::Event::None);

        // in and out on the same channel, overlapping ports: loop risk
        midi.setOctaInEnabled(true);
        expectTrue(midi.octaLoopRisk());
        report = MuxMidiListModel::conflicts(project);
        expectEqual(report.count, 1);
        expectEqual((const char *)report.first, "OctaLoop");
        midi.setOctaOutPort(MuxMidiConfig::Port::Usb);
        expectFalse(midi.octaLoopRisk());
        midi.setOctaInPort(MuxMidiConfig::Port::Both);
        expectTrue(midi.octaLoopRisk());
        midi.setOctaOutChannel(11);
        expectFalse(midi.octaLoopRisk());
        project.clear();
    }

    // runs Range Random on a note sequence (all steps or the given ones), returns the notes of all 64 steps
    auto rangeRandom = [] (NoteSequence &sequence, int seed, int base, int spread, int scaleIndex, int rootNote,
                           std::bitset<CONFIG_STEP_COUNT> selected) {
        NoteSequenceBuilder builder(sequence, NoteSequence::Layer::Note);
        RangeRandomGenerator::Params params;
        params.seed = seed;
        params.baseNote = base;
        params.spread = spread;
        RangeRandomGenerator generator(builder, params, selected, Scale::get(scaleIndex), rootNote);
        std::vector<int> notes;
        for (int i = 0; i < CONFIG_STEP_COUNT; ++i) notes.push_back(sequence.step(i).note());
        return notes;
    };
    auto allSteps = [] { std::bitset<CONFIG_STEP_COUNT> b; b.set(); return b; };

    CASE("range random: base C0 spread 3 picks only C0 / C#0 / D0, seeds differ, gates untouched") {
        NoteSequence sequence;
        sequence.clear();
        for (int i = 0; i < CONFIG_STEP_COUNT; ++i) sequence.step(i).setGate(i % 3 == 0);
        // semitone scale, root C: stored note n plays MIDI 60 + n, C0 = MIDI 12 -> -48
        std::vector<std::vector<int>> runs;
        std::set<int> seen;
        for (int seed : { 1, 2, 3 }) {
            auto notes = rangeRandom(sequence, seed, 12, 3, 0, 0, allSteps());
            for (int n : notes) {
                expectTrue(n >= -48 && n <= -46);
                seen.insert(n);
            }
            runs.push_back(notes);
        }
        expectEqual(seen.size(), size_t(3));
        expectTrue(runs[0] != runs[1] && runs[1] != runs[2]);
        for (int i = 0; i < CONFIG_STEP_COUNT; ++i) expectEqual(sequence.step(i).gate(), i % 3 == 0);

        // base C2 spread 1: every note C2 (MIDI 36 -> -24)
        for (int n : rangeRandom(sequence, 7, 36, 1, 0, 0, allSteps())) expectEqual(n, -24);

        // root D: the window is absolute pitch, C0 - D0 is stored -50 ... -48
        for (int n : rangeRandom(sequence, 4, 12, 3, 0, 2, allSteps())) expectTrue(n >= -50 && n <= -48);
    }

    CASE("range random: selected steps only, other steps keep their notes") {
        NoteSequence sequence;
        sequence.clear();
        for (int i = 0; i < CONFIG_STEP_COUNT; ++i) sequence.step(i).setNote(5);
        std::bitset<CONFIG_STEP_COUNT> selected;
        selected.set(2);
        selected.set(9);
        auto notes = rangeRandom(sequence, 11, 12, 3, 0, 0, selected);
        for (int i = 0; i < CONFIG_STEP_COUNT; ++i) {
            if (selected[i]) {
                expectTrue(notes[i] >= -48 && notes[i] <= -46);
            } else {
                expectEqual(notes[i], 5);
            }
        }
    }

    CASE("range random: other scales pick only scale notes inside the semitone window (option b)") {
        NoteSequence sequence;
        sequence.clear();
        // major (scale 1): C0 - D0 holds C and D only, degrees -28 (C0) and -27 (D0)
        std::set<int> seen;
        for (int seed : { 1, 2, 3, 4 }) {
            for (int n : rangeRandom(sequence, seed, 12, 3, 1, 0, allSteps())) {
                expectTrue(n == -28 || n == -27);
                seen.insert(n);
            }
        }
        expectEqual(seen.size(), size_t(2));
        // C#0 alone is not in major: the nearest scale note is used (C0 or D0)
        for (int n : rangeRandom(sequence, 5, 13, 1, 1, 0, allSteps())) expectTrue(n == -28 || n == -27);
        // a whole octave of major: 7 notes, all within C0 - B0
        seen.clear();
        for (int seed = 0; seed < 8; ++seed) for (int n : rangeRandom(sequence, seed, 12, 12, 1, 0, allSteps())) seen.insert(n);
        expectEqual(seen.size(), size_t(7));
        expectEqual(*seen.begin(), -28);
        expectEqual(*seen.rbegin(), -22);
    }

    CASE("random generator unchanged: still writes the note layer from its seed") {
        NoteSequence a, b;
        a.clear();
        b.clear();
        auto selected = allSteps();
        RandomGenerator::Params params;
        params.seed = 42;
        NoteSequenceBuilder builderA(a, NoteSequence::Layer::Note);
        RandomGenerator generatorA(builderA, params, selected);
        NoteSequenceBuilder builderB(b, NoteSequence::Layer::Note);
        RandomGenerator generatorB(builderB, params, selected);
        bool changed = false;
        for (int i = 0; i < CONFIG_STEP_COUNT; ++i) {
            expectEqual(a.step(i).note(), b.step(i).note());
            changed |= a.step(i).note() != 0;
        }
        expectTrue(changed);
    }

    CASE("vel/mod: step packing, levels reach both ends, defaults") {
        using VM = VelModSection;
        expectEqual(VM::levelToValue(VM::Kind::Vel, 0), 1);
        expectEqual(VM::levelToValue(VM::Kind::Vel, 63), 127);
        expectEqual(VM::levelToValue(VM::Kind::Vel, 50), 101);
        expectEqual(VM::levelToValue(VM::Kind::Mod, 0), 0);
        expectEqual(VM::levelToValue(VM::Kind::Mod, 63), 127);
        expectEqual(VM::levelToValue(VM::Kind::Mod, 1), 2);
        for (int kind = 0; kind < 2; ++kind) {
            int last = -1;
            for (int level = 0; level < VM::LevelCount; ++level) {
                int v = VM::levelToValue(VM::Kind(kind), level);
                expectTrue(v > last);
                expectEqual(VM::valueToLevel(VM::Kind(kind), v), level);
                last = v;
            }
        }

        VM::Step step;
        step.setShape(4);
        step.setMinLevel(63);
        step.setMaxValue(0);
        expectEqual(step.shape(), 4);
        expectEqual(step.minLevel(), 63);
        expectEqual(step.maxValue(), 0);
        step.setMinLevel(5);
        step.setMaxValue(127);
        expectEqual(step.shape(), 4);
        expectEqual(step.minLevel(), 5);
        // every max value is kept exactly; VEL max 0 plays as 1
        for (int value = 0; value < 128; ++value) {
            step.setMaxValue(value);
            expectEqual(VM::maxValue(VM::Kind::Mod, step), value);
            expectEqual(VM::maxValue(VM::Kind::Vel, step), std::max(1, value));
        }
        expectEqual(step.shape(), 4);
        expectEqual(step.minLevel(), 5);
        // the five shapes evaluate as named (by the curve functions, not the Curve::Type names)
        auto at = [] (int shape, float x) { return Curve::eval(VM::shapeCurve(shape), x); };
        for (float x : { 0.f, 0.25f, 0.5f, 0.75f, 1.f }) expectEqual(at(VM::Flat, x), 1.f);
        expectEqual(at(VM::SawDown, 0.25f), 0.75f);
        expectEqual(at(VM::SawUp, 0.25f), 0.25f);
        expectEqual(at(VM::DoubleSaw, 0.25f), 0.5f);
        expectEqual(at(VM::DoubleSaw, 0.5f), 0.f);
        expectEqual(at(VM::DoubleSaw, 0.75f), 0.5f);
        expectEqual(at(VM::Triangle, 0.25f), 0.5f);
        expectEqual(at(VM::Triangle, 0.5f), 1.f);

        VM section;
        const auto &vel = section.sequence(3, VM::SlotCount - 1, VM::Kind::Vel);
        const auto &mod = section.sequence(0, 0, VM::Kind::Mod);
        expectEqual(VM::midiValue(VM::Kind::Vel, vel[63], 0.5f), 101);
        expectEqual(VM::midiValue(VM::Kind::Mod, mod[0], 0.f), 0);
        expectEqual(section.midiCc(2), 1);
    }

    CASE("vel/mod: curve between min and max at full resolution, VEL never 0") {
        using VM = VelModSection;
        VM::Step ramp;
        ramp.setShape(VM::SawUp);
        ramp.setMinLevel(0);
        ramp.setMaxValue(127);
        std::set<int> vel, mod;
        for (int i = 0; i <= 1000; ++i) {
            vel.insert(VM::midiValue(VM::Kind::Vel, ramp, i / 1000.f));
            mod.insert(VM::midiValue(VM::Kind::Mod, ramp, i / 1000.f));
        }
        expectEqual(vel.size(), size_t(127)); // 1 ... 127, every value
        expectEqual(*vel.begin(), 1);
        expectEqual(mod.size(), size_t(128)); // 0 ... 127, every value
        VM::Step low;
        low.setShape(VM::Flat);
        low.setMinLevel(0);
        low.setMaxValue(0);
        expectEqual(VM::midiValue(VM::Kind::Vel, low, 0.3f), 1);
    }

    CASE("vel/mod: a flat step holds its max value for the whole step, min is ignored") {
        using VM = VelModSection;
        for (int kind = 0; kind < 2; ++kind) {
            for (int value : { 0, 1, 2, 63, 64, 101, 126, 127 }) {
                for (int minLevel : { 0, 20, 63 }) {
                    VM::Step step;
                    step.setShape(VM::Flat);
                    step.setMinLevel(minLevel);
                    step.setMaxValue(value);
                    for (int i = 0; i <= 100; ++i) {
                        expectEqual(VM::midiValue(VM::Kind(kind), step, i / 100.f), std::max(value, VM::lowestValue(VM::Kind(kind))));
                    }
                }
            }
        }
        // a step saved as Square by versions 53-57 (shape 0, min level 20, max 100): Flat, same values
        VM::Step saved;
        saved.setRaw((0 << 13) | (20 << 7) | 100);
        expectEqual(saved.shape(), int(VM::Flat));
        expectEqual(saved.minLevel(), 20);
        expectEqual(saved.maxValue(), 100);
        expectTrue(std::string(VM::shapeName(saved.shape())) == "FLAT");
    }

    CASE("vel/mod: version 57 block loads square steps as flat with the same values, smooth off, next data in place") {
        using VM = VelModSection;
        std::vector<uint8_t> buffer(64 * 1024);
        MemoryWriter memoryWriter(buffer.data(), buffer.size());
        VersionedSerializedWriter writer([&] (const void *data, size_t len) { memoryWriter.write(data, len); }, ProjectVersion::Version57);
        // the layout of versions 54-57: steps, CC numbers, mux div and length
        for (int i = 0; i < VM::TrackCount * VM::SlotCount * 2 * CONFIG_STEP_COUNT; ++i) {
            writer.write(uint16_t((0 << 13) | ((i % 64) << 7) | ((i * 7) % 128)));
        }
        for (int i = 0; i < VM::TrackCount; ++i) writer.write(uint8_t(20 + i));
        for (int i = 0; i < VM::TrackCount * VM::SlotCount * 2; ++i) {
            writer.write(uint8_t(1 + i % 16));
            writer.write(uint8_t(1 + i % 64));
        }
        writer.write(uint8_t(0xa5));

        MemoryReader memoryReader(buffer.data(), buffer.size());
        VersionedSerializedReader reader([&] (void *data, size_t len) { memoryReader.read(data, len); }, ProjectVersion::Latest);
        static VM section;
        for (int kind = 0; kind < 2; ++kind) section.settings(1, 2, VM::Kind(kind)).setSmooth(77);
        section.read(reader);
        int step = 0, curve = 0;
        for (int track = 0; track < VM::TrackCount; ++track) {
            for (int slot = 0; slot < VM::SlotCount; ++slot) {
                for (int kind = 0; kind < 2; ++kind, ++curve) {
                    for (const auto &s : section.sequence(track, slot, VM::Kind(kind))) {
                        expectEqual(s.shape(), int(VM::Flat));
                        expectEqual(s.minLevel(), step % 64);
                        expectEqual(s.maxValue(), (step * 7) % 128);
                        ++step;
                    }
                    const auto &settings = section.settings(track, slot, VM::Kind(kind));
                    expectEqual(settings.muxDiv(), 1 + curve % 16);
                    expectEqual(settings.length(), 1 + curve % 64);
                    expectEqual(settings.smooth(), 0);
                }
            }
        }
        expectEqual(section.midiCc(3), 23);
        uint8_t next = 0;
        reader.read(next);
        expectEqual(int(next), 0xa5);
    }

    CASE("vel/mod: steps before version 53 convert to the nearest of the five shapes") {
        using VM = VelModSection;
        // position of the 16 old shapes in the curve function table
        const int oldCurves[16] = { 0, 1, 4, 5, 10, 11, 16, 17, 22, 23, 28, 30, 2, 3, 31, 32 };
        // shapes that sound exactly as before: low, high, ramps, triangle
        const std::set<int> exact = { 0, 1, 2, 3, 10 };
        for (int kind = 0; kind < 2; ++kind) {
            for (int shape = 0; shape < 16; ++shape) {
                int minLevel = 10, maxLevel = 55;
                auto step = VM::convertStep(VM::Kind(kind), (shape << 12) | (minLevel << 6) | maxLevel);
                float min = VM::levelToValue(VM::Kind(kind), minLevel);
                float max = VM::levelToValue(VM::Kind(kind), maxLevel);
                if (shape == 12 || shape == 13) {
                    // step up / step down: flat at the max value
                    expectEqual(step.shape(), int(VM::Flat));
                    expectEqual(VM::midiValue(VM::Kind(kind), step, 0.1f), int(max));
                    expectEqual(VM::midiValue(VM::Kind(kind), step, 0.9f), int(max));
                    continue;
                }
                float worst = 0.f;
                for (int i = 0; i < 32; ++i) {
                    float x = (i + 0.5f) / 32;
                    float before = min + Curve::eval(Curve::Type(oldCurves[shape]), x) * (max - min);
                    worst = std::max(worst, std::abs(before - VM::value(VM::Kind(kind), step, x)));
                }
                // approximate shapes: same direction, at most a third of the range off
                expectTrue(worst <= (exact.count(shape) ? 0.001f : (max - min) * 0.34f));
            }
        }
    }

    CASE("vel/mod: settings limits; older projects take over the note track's range and mux div") {
        using VM = VelModSection;
        VM section;
        auto &vel = section.settings(1, 4, VM::Kind::Vel);
        expectEqual(vel.muxDiv(), 1);
        expectEqual(vel.length(), 16);
        vel.setMuxDiv(99); vel.setLength(99);
        expectEqual(vel.muxDiv(), 16);
        expectEqual(vel.length(), 64);
        vel.setMuxDiv(0); vel.setLength(0);
        expectEqual(vel.muxDiv(), 1);
        expectEqual(vel.length(), 1);
        vel.setSmooth(101);
        expectEqual(vel.smooth(), 100);
        vel.setSmooth(-1);
        expectEqual(vel.smooth(), 0);

        for (int i = 0; i < CONFIG_STEP_COUNT; ++i) section.sequence(1, 4, VM::Kind::Mod)[i].setMaxValue(i);
        section.convertPattern(1, 4, 5, 12, 3);
        const auto &mod = section.sequence(1, 4, VM::Kind::Mod);
        expectEqual(mod[0].maxValue(), 5);
        expectEqual(mod[11].maxValue(), 16);
        expectEqual(mod[63].maxValue(), 4);
        expectEqual(section.settings(1, 4, VM::Kind::Mod).length(), 12);
        expectEqual(section.settings(1, 4, VM::Kind::Vel).muxDiv(), 3);
        expectEqual(section.settings(1, 5, VM::Kind::Vel).muxDiv(), 1);
    }

    CASE("vel/mod: project round trip, clear pattern, snapshot, duplicate, clipboard pattern copy") {
        using VM = VelModSection;
        auto &a = projectARef();
        a.clear();
        a.velMod().sequence(0, 3, VM::Kind::Vel)[5].setMinLevel(7);
        a.velMod().sequence(3, 15, VM::Kind::Mod)[63].setShape(3);
        a.velMod().sequence(2, VM::SlotCount - 1, VM::Kind::Mod)[0].setMaxValue(40);
        a.velMod().setMidiCc(1, 74);
        a.velMod().settings(2, 7, VM::Kind::Mod).setMuxDiv(5);
        a.velMod().settings(2, 7, VM::Kind::Mod).setLength(37);
        a.velMod().settings(2, 7, VM::Kind::Mod).setSmooth(45);

        std::vector<uint8_t> buffer(1024 * 1024);
        MemoryWriter memoryWriter(buffer.data(), buffer.size());
        VersionedSerializedWriter writer([&] (const void *data, size_t len) { memoryWriter.write(data, len); }, ProjectVersion::Latest);
        a.write(writer);
        MemoryReader memoryReader(buffer.data(), buffer.size());
        VersionedSerializedReader reader([&] (void *data, size_t len) { memoryReader.read(data, len); }, ProjectVersion::Latest);
        auto &b = projectBRef();
        expectTrue(b.read(reader));
        expectEqual(b.velMod().sequence(0, 3, VM::Kind::Vel)[5].minLevel(), 7);
        expectEqual(b.velMod().sequence(0, 3, VM::Kind::Vel)[6].minLevel(), 50);
        expectEqual(b.velMod().sequence(3, 15, VM::Kind::Mod)[63].shape(), 3);
        expectEqual(b.velMod().sequence(2, VM::SlotCount - 1, VM::Kind::Mod)[0].maxValue(), 40);
        expectEqual(b.velMod().midiCc(1), 74);
        expectEqual(b.velMod().midiCc(0), 1);
        expectEqual(b.velMod().settings(2, 7, VM::Kind::Mod).muxDiv(), 5);
        expectEqual(b.velMod().settings(2, 7, VM::Kind::Mod).length(), 37);
        expectEqual(b.velMod().settings(2, 7, VM::Kind::Vel).length(), 16);
        expectEqual(b.velMod().settings(2, 7, VM::Kind::Mod).smooth(), 45);
        expectEqual(b.velMod().settings(2, 7, VM::Kind::Vel).smooth(), 0);

        // clear pattern resets VEL / MOD of that pattern only
        b.clearPattern(3);
        expectEqual(b.velMod().sequence(0, 3, VM::Kind::Vel)[5].minLevel(), 50);
        expectEqual(b.velMod().sequence(3, 15, VM::Kind::Mod)[63].shape(), 3);

        // snapshot: VEL / MOD go into the snapshot slot and back on commit
        a.clear();
        a.velMod().sequence(1, 0, VM::Kind::Vel)[2].setMaxValue(9);
        a.playState().createSnapshot();
        expectEqual(a.velMod().sequence(1, VM::SlotCount - 1, VM::Kind::Vel)[2].maxValue(), 9);
        a.velMod().sequence(1, VM::SlotCount - 1, VM::Kind::Vel)[2].setMaxValue(20);
        a.playState().commitSnapshot();
        expectEqual(a.velMod().sequence(1, 0, VM::Kind::Vel)[2].maxValue(), 20);

        // clipboard: copying a pattern carries VEL / MOD of note tracks 1-4
        static std::unique_ptr<ClipBoard> clipBoard(new ClipBoard(a));
        a.velMod().sequence(3, 0, VM::Kind::Mod)[10].setMinLevel(33);
        a.velMod().settings(3, 0, VM::Kind::Mod).setLength(9);
        a.velMod().settings(3, 0, VM::Kind::Mod).setSmooth(30);
        clipBoard->copyPattern(0);
        clipBoard->pastePattern(6);
        expectEqual(a.velMod().settings(3, 6, VM::Kind::Mod).length(), 9);
        expectEqual(a.velMod().settings(3, 6, VM::Kind::Mod).smooth(), 30);
        expectEqual(a.velMod().sequence(3, 6, VM::Kind::Mod)[10].minLevel(), 33);
        expectEqual(a.velMod().sequence(1, 6, VM::Kind::Vel)[2].maxValue(), 20);
        expectTrue(sizeof(ClipBoard) < sizeof(Track) + 64);
        a.clear();
    }

    CASE("midi output menu: VEL / MOD Track sources, edit order, Midi CC shown and locked, n/a on other tracks") {
        using O = MidiOutput::Output;
        auto &project = projectARef();
        project.clear();
        project.velMod().setMidiCc(1, 74);
        O output;
        output.clear();
        output.setEvent(O::Event::Note);
        OutputListModel list(output, project);
        auto value = [&] (int row) { FixedStringBuilder<32> str; list.cell(row, 1, str); return std::string(str); };
        const int velRow = OutputListModel::VelocitySource;

        // a new note output keeps velocity 100
        expectEqual(value(velRow), std::string("100"));
        // order: Track 1-8, VEL Track 1-4, fixed 0-127
        output.setVelocitySource(O::VelocitySource(7));
        expectEqual(value(velRow), std::string("Track 8"));
        list.edit(velRow, 1, 1, false);
        expectEqual(value(velRow), std::string("VEL Track 1"));
        expectEqual(output.velTrack(), 0);
        list.edit(velRow, 1, 3, false);
        expectEqual(value(velRow), std::string("VEL Track 4"));
        list.edit(velRow, 1, 1, false);
        expectEqual(value(velRow), std::string("0"));
        list.edit(velRow, 1, 1, true);
        expectEqual(value(velRow), std::string("10"));
        list.edit(velRow, 1, 1000, false);
        expectEqual(value(velRow), std::string("127"));
        list.edit(velRow, 1, -1000, false);
        expectEqual(value(velRow), std::string("Track 1"));

        // saved values keep their meaning: the fixed velocities are where they were
        expectEqual(int(O::VelocitySource::FirstVelocity), 8);
        expectEqual(int(O::VelocitySource::FirstVelTrack), 136);

        output.setEvent(O::Event::ControlChange);
        const int numberRow = OutputListModel::ControlNumber;
        const int sourceRow = OutputListModel::ControlSource;
        output.setControlNumber(10);
        output.setControlSource(O::ControlSource(7));
        list.edit(sourceRow, 1, 2, false);
        expectEqual(value(sourceRow), std::string("MOD(P) Track 2"));
        expectEqual(value(numberRow), std::string("74 (Track 2)"));
        list.edit(numberRow, 1, 5, false);
        expectEqual(output.controlNumber(), 10);
        expectEqual(value(numberRow), std::string("74 (Track 2)"));

        // track 2 not a note track: n/a
        project.setTrackMode(1, Track::TrackMode::Curve);
        expectEqual(value(sourceRow), std::string("MOD(P) T2 n/a"));
        output.setEvent(O::Event::Note);
        output.setVelocitySource(O::VelocitySource(int(O::VelocitySource::FirstVelTrack) + 1));
        expectEqual(value(velRow), std::string("VEL T2 n/a"));

        // back to a track source: the output's own CC number again, editable
        output.setEvent(O::Event::ControlChange);
        output.setControlSource(O::ControlSource(0));
        output.setControlNumber(10);
        list.edit(numberRow, 1, 5, false);
        expectEqual(value(numberRow), std::string("15"));
        project.clear();
    }

    CASE("track settings: Midi CC below Mux Div on note tracks 1-4 only") {
        auto &project = projectARef();
        project.clear();
        NoteTrackListModel base;
        MuxTrackListModel list;
        auto name = [&] (int row) { FixedStringBuilder<32> str; list.cell(row, 0, str); return std::string(str); };
        auto value = [&] (int row) { FixedStringBuilder<32> str; list.cell(row, 1, str); return std::string(str); };

        auto &track = project.track(0);
        base.setTrack(track.noteTrack());
        list.set(base, track, project.velMod());
        int muxDivRow = base.rows() + 1;
        expectEqual(list.rows(), base.rows() + 8);
        expectEqual(name(muxDivRow), std::string("Mux Div"));
        expectEqual(name(muxDivRow + 1), std::string("Midi CC"));
        expectEqual(value(muxDivRow + 1), std::string("1"));
        list.edit(muxDivRow + 1, 1, 73, false);
        expectEqual(project.velMod().midiCc(0), 74);
        expectEqual(value(muxDivRow + 1), std::string("74"));
        list.edit(muxDivRow + 1, 1, 100, false);
        expectEqual(project.velMod().midiCc(0), 127);

        // track 5: no Midi CC
        auto &track5 = project.track(4);
        base.setTrack(track5.noteTrack());
        list.set(base, track5, project.velMod());
        expectEqual(list.rows(), base.rows() + 7);

        // freeze sources: four rows, one bit each, on by default; freeze return is the last row
        const char *names[] = { "Int Frz", "Manual Frz", "Ext Frz", "Ext Frz2" };
        for (int t : { 0, 4 }) {
            auto &noteTrack = project.track(t);
            base.setTrack(noteTrack.noteTrack());
            list.set(base, noteTrack, project.velMod());
            for (int i = 0; i < 4; ++i) {
                int row = list.rows() - 5 + i;
                expectEqual(name(row), std::string(names[i]));
                expectEqual(value(row), std::string("On"));
                expectEqual(list.indexedCount(row), 2);
                list.edit(row, 1, -1, false);
                expectEqual(value(row), std::string("Off"));
                expectEqual(int(noteTrack.freezeSources()), 15 & ~(1 << i));
                expectEqual(list.indexed(row), 0);
                list.setIndexed(row, 1);
                expectEqual(int(noteTrack.freezeSources()), 15);
            }
            int row = list.rows() - 1;
            expectEqual(name(row), std::string("Frz Return"));
            expectEqual(value(row), std::string("Jump Ahead"));
            list.edit(row, 1, 1, false);
            expectEqual(value(row), std::string("Resume"));
            expectEqual(list.indexed(row), 1);
            expectEqual(int(noteTrack.freezeSources()), 15);
            list.setIndexed(row, 0);
            expectTrue(noteTrack.freezeJumpAhead());
        }
        expectEqual(name(base.rows() + 1), std::string("Mux Div"));
        project.clear();
    }

    CASE("freeze return: Frz Return All writes every track, shows Mixed (MIDI/CV and linked tracks don't count), round trip") {
        typedef Project::FreezeReturn FreezeReturn;
        auto &project = projectARef();
        project.clear();
        MuxSequenceListModel list;
        list.setSequence(&project.muxSection().freezeSequence(0), &project);
        const int row = MuxSequenceListModel::FreezeReturn;
        auto value = [&] () { FixedStringBuilder<16> str; list.cell(row, 1, str); return std::string(str); };
        FixedStringBuilder<16> name;
        list.cell(row, 0, name);
        expectEqual((const char *)name, "Frz Return All");
        expectEqual(value(), std::string("Jump Ahead"));

        project.track(3).setFreezeJumpAhead(false);
        expectEqual(value(), std::string("Mixed"));
        expectEqual(list.indexed(row), -1);
        list.edit(row, 1, 1, false);
        expectEqual(value(), std::string("Resume"));
        for (const auto &track : project.tracks()) expectFalse(track.freezeJumpAhead());
        project.track(0).setFreezeJumpAhead(true);
        list.edit(row, 1, -1, false);
        for (const auto &track : project.tracks()) expectTrue(track.freezeJumpAhead());
        list.setIndexed(row, 1);
        expectEqual(value(), std::string("Resume"));
        list.setIndexed(row, 0);
        expectEqual(value(), std::string("Jump Ahead"));

        // tracks without a setting of their own; a track linked to a MIDI/CV track runs on its own
        project.track(4).setFreezeJumpAhead(false);
        project.track(4).setLinkTrack(1);
        expectTrue(project.freezeReturnAll() == FreezeReturn::JumpAhead);
        project.setTrackMode(1, Track::TrackMode::MidiCv);
        expectTrue(project.freezeReturnAll() == FreezeReturn::Mixed);
        project.track(4).setLinkTrack(-1);
        project.setTrackMode(4, Track::TrackMode::MidiCv);
        expectTrue(project.freezeReturnAll() == FreezeReturn::JumpAhead);

        project.track(6).setFreezeJumpAhead(false);
        std::vector<uint8_t> buffer(1024 * 1024);
        MemoryWriter memoryWriter(buffer.data(), buffer.size());
        VersionedSerializedWriter writer([&] (const void *data, size_t len) { memoryWriter.write(data, len); }, ProjectVersion::Latest);
        project.write(writer);
        MemoryReader memoryReader(buffer.data(), buffer.size());
        VersionedSerializedReader reader([&] (void *data, size_t len) { memoryReader.read(data, len); }, ProjectVersion::Latest);
        expectTrue(projectBRef().read(reader));
        for (int t = 0; t < CONFIG_TRACK_COUNT; ++t) expectEqual(projectBRef().track(t).freezeJumpAhead(), t != 4 && t != 6);
        projectBRef().clear();
        project.clear();
        expectTrue(project.freezeReturnAll() == FreezeReturn::JumpAhead);
    }

    CASE("frz2 and freeze sources: defaults, round trip, version 59 loads repeat 16 as 48, other repeat notes stay") {
        typedef MuxMidiConfig::Frz2Send Frz2Send;
        auto &project = projectARef();
        project.clear();
        auto &section = project.muxSection();
        auto &midi = section.midi();
        expectTrue(midi.frz2Send() == Frz2Send::ClkStopKeys);
        expectEqual(midi.outNote(MuxMidiConfig::Freeze2), 16);
        expectEqual(midi.inNote(MuxMidiConfig::Freeze2), 16);
        for (auto send : { Frz2Send::Off, Frz2Send::ClkStopKeys, Frz2Send::AllKeys }) {
            for (bool latest : { true, false }) {
                midi.setFrz2Send(send);
                midi.setOutNote(MuxMidiConfig::Freeze2, 70);
                midi.setInNote(MuxMidiConfig::Freeze2, 71);
                midi.setOutNote(MuxMidiConfig::Repeat, 16);
                midi.setInNote(MuxMidiConfig::Repeat, 60);
                midi.setOctaInEnabled(true);
                section.setFreezeClockRun(true);
                auto version = latest ? ProjectVersion::Latest : ProjectVersion::Version59;
                std::vector<uint8_t> buffer(256 * 1024);
                MemoryWriter memoryWriter(buffer.data(), buffer.size());
                VersionedSerializedWriter writer([&] (const void *data, size_t len) { memoryWriter.write(data, len); }, version);
                section.write(writer);
                if (!latest) {
                    // a version 59 file has no frz2 bytes before the two last flags
                    size_t size = memoryWriter.bytesWritten();
                    for (int i = 0; i < 2; ++i) buffer[size - 5 + i] = buffer[size - 2 + i];
                }
                MemoryReader memoryReader(buffer.data(), buffer.size());
                VersionedSerializedReader reader([&] (void *data, size_t len) { memoryReader.read(data, len); }, version);
                static MuxSection b;
                b.clear();
                b.read(reader);
                const auto &m = b.midi();
                expectTrue(m.frz2Send() == (latest ? send : Frz2Send::ClkStopKeys));
                expectEqual(m.outNote(MuxMidiConfig::Freeze2), latest ? 70 : 16);
                expectEqual(m.inNote(MuxMidiConfig::Freeze2), latest ? 71 : 16);
                expectEqual(m.outNote(MuxMidiConfig::Repeat), latest ? 16 : 48);
                expectEqual(m.inNote(MuxMidiConfig::Repeat), 60);
                expectTrue(m.octaInEnabled() && !m.octaOutEnabled());
                expectTrue(b.freezeClockRun() && b.resetOnPatternChange());
            }
        }

        // tracks
        project.clear();
        auto &track = project.track(2);
        expectEqual(int(track.freezeSources()), int(Track::AllFreezeSources));
        track.setFreezeSource(Track::FreezeSource::Manual, false);
        track.setFreezeSource(Track::FreezeSource::Ext2, false);
        track.setFreezeJumpAhead(false);
        track.setMuxDiv(5);
        track.noteTrack().sequence(0).setLastStep(9);
        for (bool latest : { true, false }) {
            auto version = latest ? ProjectVersion::Latest : ProjectVersion::Version59;
            std::vector<uint8_t> buffer(256 * 1024);
            MemoryWriter memoryWriter(buffer.data(), buffer.size());
            VersionedSerializedWriter writer([&] (const void *data, size_t len) { memoryWriter.write(data, len); }, version);
            track.write(writer);
            if (!latest) {
                buffer.erase(buffer.begin() + 8);   // version, mode, link, clock source, mux div, freeze sources
            }
            MemoryReader memoryReader(buffer.data(), buffer.size());
            VersionedSerializedReader reader([&] (void *data, size_t len) { memoryReader.read(data, len); }, version);
            auto &b = project.track(3);
            b.read(reader);
            expectEqual(int(b.freezeSources()), latest ? 5 : 15);
            if (latest) expectFalse(b.freezeJumpAhead());
            expectEqual(b.muxDiv(), 5);
            // (the cut file doesn't match its sequence checksums)
            if (latest) expectEqual(b.noteTrack().sequence(0).lastStep(), 9);
        }

        // conflicts, the older note wins
        project.clear();
        expectEqual(MuxMidiListModel::conflicts(project).count, 0);
        midi.setInNote(MuxMidiConfig::Freeze2, 15);
        expectEqual((const char *)MuxMidiListModel::conflicts(project).first, "SameNote");
        expectTrue(midi.inControl(15) == MuxMidiConfig::Freeze);
        midi.setInNote(MuxMidiConfig::Freeze2, 26);
        expectEqual((const char *)MuxMidiListModel::conflicts(project).first, "LoopNote");
        midi.setInNote(MuxMidiConfig::Freeze2, 40);
        expectEqual((const char *)MuxMidiListModel::conflicts(project).first, "PatNote");
        project.clear();
    }

    CASE("vel/mod randomizer: random shapes only from the five, one layer, selected steps, one curve; euclidean; init; revert") {
        using VM = VelModSection;
        using L = VelModSequenceBuilder::Layer;
        auto &project = projectARef();
        project.clear();
        auto &vel = project.velMod().sequence(0, 0, VM::Kind::Vel);
        auto &mod = project.velMod().sequence(0, 0, VM::Kind::Mod);
        auto all = [] { std::bitset<CONFIG_STEP_COUNT> b; b.set(); return b; };

        // random shapes: always one of the five, all of them show up, min / max untouched
        std::set<int> shapes;
        for (int seed = 1; seed <= 6; ++seed) {
            VelModSequenceBuilder builder(vel, VM::Kind::Vel, L::Shape, 16);
            RandomGenerator::Params params;
            params.seed = seed;
            params.scale = 10; // full range (default 5: the middle half, as on curve tracks)
            auto selected = all();
            RandomGenerator generator(builder, params, selected);
            for (const auto &step : vel) {
                expectTrue(step.shape() >= 0 && step.shape() < VM::ShapeCount);
                expectEqual(step.minLevel(), 50);
                expectEqual(step.maxValue(), 101);
                shapes.insert(step.shape());
            }
        }
        expectTrue(int(shapes.size()) == VM::ShapeCount);
        // MOD untouched
        for (const auto &step : mod) { expectEqual(step.shape(), int(VM::Flat)); expectEqual(step.maxValue(), 0); }

        // random max on steps 3 and 7 only
        project.velMod().clear();
        {
            std::bitset<CONFIG_STEP_COUNT> selected;
            selected.set(3);
            selected.set(7);
            VelModSequenceBuilder builder(mod, VM::Kind::Mod, L::Max, 16);
            RandomGenerator::Params params;
            params.seed = 9;
            RandomGenerator generator(builder, params, selected);
            for (int i = 0; i < CONFIG_STEP_COUNT; ++i) {
                if (i != 3 && i != 7) expectEqual(mod[i].maxValue(), 0);
                expectEqual(mod[i].minLevel(), 0);
                expectEqual(mod[i].shape(), int(VM::Flat));
            }
            expectTrue(mod[3].maxValue() != 0 || mod[7].maxValue() != 0);
        }

        // euclidean 4 of 16 on VEL max: accents (127) on 4 of every 16 steps, others at 1, note loop untouched
        project.velMod().clear();
        auto &noteSequence = project.noteSequence(0, 0);
        noteSequence.setFirstStep(2);
        noteSequence.setLastStep(9);
        {
            VelModSequenceBuilder builder(vel, VM::Kind::Vel, L::Max, 8);
            EuclideanGenerator::Params params;
            params.steps = 16;
            params.beats = 4;
            EuclideanGenerator generator(builder, params);
            int accents = 0;
            for (int i = 0; i < 16; ++i) {
                expectTrue(vel[i].maxValue() == 127 || vel[i].maxValue() == 1);
                accents += vel[i].maxValue() == 127;
            }
            expectEqual(accents, 4);
            expectEqual(noteSequence.firstStep(), 2);
            expectEqual(noteSequence.lastStep(), 9);

            // revert: back as before
            builder.revert();
            for (const auto &step : vel) expectEqual(step.maxValue(), 101);
        }

        // init layer: only that layer back to its default
        for (auto &step : vel) { step.setShape(2); step.setMinLevel(3); step.setMaxValue(4); }
        {
            VelModSequenceBuilder builder(vel, VM::Kind::Vel, L::Min, 16);
            builder.clearLayer();
            for (const auto &step : vel) {
                expectEqual(step.minLevel(), 50);
                expectEqual(step.maxValue(), 4);
                expectEqual(step.shape(), 2);
            }
        }
        project.clear();
    }

    CASE("version 39 track loads on its own clock") {
        // build a track as written before the mux section existed (Version39 layout)
        NoteTrack noteTrack;
        noteTrack.clear();
        noteTrack.setOctave(2);

        std::vector<uint8_t> buffer(256 * 1024);
        MemoryWriter memoryWriter(buffer.data(), buffer.size());
        VersionedSerializedWriter writer([&] (const void *data, size_t len) { memoryWriter.write(data, len); }, ProjectVersion::Version39);
        writer.writeEnum(Track::TrackMode::Note, Track::trackModeSerialize);
        writer.write(int8_t(-1));
        noteTrack.write(writer);
        const uint32_t sentinel = 0xdeadbeef;
        writer.write(sentinel);

        MemoryReader memoryReader(buffer.data(), buffer.size());
        VersionedSerializedReader reader([&] (void *data, size_t len) { memoryReader.read(data, len); }, ProjectVersion::Latest);
        Track track;
        track.clear();
        track.read(reader);

        expectTrue(track.trackMode() == Track::TrackMode::Note);
        expectTrue(track.clockSource() == Track::ClockSource::Track);
        expectEqual(track.muxDiv(), 1);
        expectEqual(track.noteTrack().octave(), 2);

        uint32_t readSentinel = 0;
        reader.read(readSentinel);
        expectEqual(readSentinel, sentinel);
    }

    CASE("freeze loop / repeats: defaults, edit order, round trip, version 48 loads loop 1 / inf") {
        MuxFreezeSequence freeze;
        freeze.clear();
        for (int s = 0; s < CONFIG_STEP_COUNT; ++s) {
            expectEqual(freeze.loop(s), 1);
            expectEqual(freeze.repeats(s), int(MuxFreezeSequence::RepeatsInfinite));
        }
        freeze.editLoop(3, 10);
        expectEqual(freeze.loop(3), 8);
        freeze.editLoop(3, -20);
        expectEqual(freeze.loop(3), 1);
        freeze.setLoop(3, 5);
        // repeats: inf is after 16; turning down from inf gives 16, turning up stops at inf
        freeze.editRepeats(3, -1);
        expectEqual(freeze.repeats(3), 16);
        freeze.editRepeats(3, -20);
        expectEqual(freeze.repeats(3), 1);
        freeze.editRepeats(3, 2);
        expectEqual(freeze.repeats(3), 3);
        freeze.editRepeats(3, 30);
        expectEqual(freeze.repeats(3), int(MuxFreezeSequence::RepeatsInfinite));
        freeze.setRepeats(3, 7);
        expectEqual(freeze.loop(3), 5);
        expectEqual(freeze.repeats(3), 7);
        freeze.setProbability(3, 4);
        FixedStringBuilder<8> str;
        MuxFreezeSequence::printRepeats(str, 0);
        expectEqual((const char *)str, "INF");

        {
            std::vector<uint8_t> buffer(1024);
            MemoryWriter memoryWriter(buffer.data(), buffer.size());
            VersionedSerializedWriter writer([&] (const void *data, size_t len) { memoryWriter.write(data, len); }, ProjectVersion::Latest);
            freeze.write(writer);
            MemoryReader memoryReader(buffer.data(), buffer.size());
            VersionedSerializedReader reader([&] (void *data, size_t len) { memoryReader.read(data, len); }, ProjectVersion::Latest);
            MuxFreezeSequence b;
            b.clear();
            b.read(reader);
            expectEqual(b.loop(3), 5);
            expectEqual(b.repeats(3), 7);
            expectEqual(b.probability(3), 4);
            expectEqual(b.loop(4), 1);
        }
        {
            // Version48: no loop / repeats bytes
            std::vector<uint8_t> buffer(1024);
            MemoryWriter memoryWriter(buffer.data(), buffer.size());
            VersionedSerializedWriter writer([&] (const void *data, size_t len) { memoryWriter.write(data, len); }, ProjectVersion::Version48);
            freeze.write(writer);
            MemoryReader memoryReader(buffer.data(), buffer.size());
            VersionedSerializedReader reader([&] (void *data, size_t len) { memoryReader.read(data, len); }, ProjectVersion::Version48);
            MuxFreezeSequence b;
            b.clear();
            b.setLoop(3, 4);
            b.read(reader);
            expectEqual(b.loop(3), 1);
            expectEqual(b.repeats(3), int(MuxFreezeSequence::RepeatsInfinite));
            expectEqual(b.probability(3), 4);
        }
        freeze.clearSteps();
        expectEqual(freeze.loop(3), 1);
        expectEqual(freeze.repeats(3), int(MuxFreezeSequence::RepeatsInfinite));
    }

    CASE("mux midi loop base notes: default C1, receive mapping, round trip, version 49 loads C1, conflicts") {
        MuxMidiConfig midi;
        midi.clear();
        expectEqual(midi.outLoopBaseNote(), 24);
        expectEqual(midi.inLoopBaseNote(), 24);
        expectEqual(midi.inLoopLength(24), 1);
        expectEqual(midi.inLoopLength(31), 8);
        expectEqual(midi.inLoopLength(32), 0);
        expectEqual(midi.inLoopLength(23), 0);
        // a control note in the range wins, and is reported
        expectFalse(midi.loopNoteOverlap());
        midi.setInNote(MuxMidiConfig::Freeze, 26);
        expectEqual(midi.inLoopLength(26), 0);
        expectTrue(midi.loopNoteOverlap());
        midi.setInNote(MuxMidiConfig::Freeze, 15);
        midi.setOutLoopBaseNote(127);
        expectEqual(midi.outLoopBaseNote(), 120);
        midi.setOutLoopBaseNote(48);
        midi.setInLoopBaseNote(60);

        for (bool latest : { true, false }) {
            std::vector<uint8_t> buffer(1024);
            MemoryWriter memoryWriter(buffer.data(), buffer.size());
            auto version = latest ? ProjectVersion::Latest : ProjectVersion::Version49;
            VersionedSerializedWriter writer([&] (const void *data, size_t len) { memoryWriter.write(data, len); }, version);
            midi.write(writer);
            MemoryReader memoryReader(buffer.data(), buffer.size());
            VersionedSerializedReader reader([&] (void *data, size_t len) { memoryReader.read(data, len); }, version);
            MuxMidiConfig b;
            b.clear();
            b.read(reader);
            expectEqual(b.outLoopBaseNote(), latest ? 48 : 24);
            expectEqual(b.inLoopBaseNote(), latest ? 60 : 24);
        }

        // a MIDI/CV track listening to the loop notes only is a receive conflict
        auto &project = projectARef();
        project.clear();
        project.setTrackMode(4, Track::TrackMode::MidiCv);
        auto &source = project.track(4).midiCvTrack().source();
        source.setPort(Types::MidiPort::Midi);
        source.setChannel(14);
        project.track(4).midiCvTrack().setLowNote(30);
        project.track(4).midiCvTrack().setHighNote(40);
        expectEqual(MuxMidiListModel::conflicts(project).count, 1);
        project.track(4).midiCvTrack().setLowNote(32);
        project.muxSection().midi().setPatternIn(MuxMidiConfig::PatternPort::Off);
        expectEqual(MuxMidiListModel::conflicts(project).count, 0);
        project.muxSection().midi().setOutNote(MuxMidiConfig::Clock, 25);
        auto report = MuxMidiListModel::conflicts(project);
        expectEqual(report.count, 1);
        expectEqual((const char *)report.first, "LoopNote");
        project.clear();
    }

    CASE("repeat note and freeze clk out: defaults, round trip, version 56 loads C3 / Stop; overlaps are reported") {
        auto &project = projectARef();
        project.clear();
        auto &section = project.muxSection();
        auto &midi = section.midi();
        expectEqual(midi.outNote(MuxMidiConfig::Repeat), 48);
        expectEqual(midi.inNote(MuxMidiConfig::Repeat), 48);
        expectEqual(MuxMidiListModel::conflicts(project).count, 0);
        midi.setInNote(MuxMidiConfig::Repeat, 13);
        expectEqual((const char *)MuxMidiListModel::conflicts(project).first, "SameNote");
        midi.setInNote(MuxMidiConfig::Repeat, 25);
        expectEqual((const char *)MuxMidiListModel::conflicts(project).first, "LoopNote");
        midi.setInNote(MuxMidiConfig::Repeat, 50);
        midi.setOutNote(MuxMidiConfig::Repeat, 51);
        midi.setInNote(MuxMidiConfig::Freeze, 52);
        midi.setOutLoopBaseNote(70);
        section.setFreezeClockRun(true);

        for (auto version : { ProjectVersion::Latest, ProjectVersion::Version56 }) {
            bool latest = version == ProjectVersion::Latest;
            std::vector<uint8_t> buffer(256 * 1024);
            MemoryWriter memoryWriter(buffer.data(), buffer.size());
            VersionedSerializedWriter writer([&] (const void *data, size_t len) { memoryWriter.write(data, len); }, version);
            section.write(writer);
            MemoryReader memoryReader(buffer.data(), buffer.size());
            VersionedSerializedReader reader([&] (void *data, size_t len) { memoryReader.read(data, len); }, version);
            static MuxSection b;
            b.clear();
            b.read(reader);
            expectEqual(b.midi().inNote(MuxMidiConfig::Repeat), latest ? 50 : 48);
            expectEqual(b.midi().outNote(MuxMidiConfig::Repeat), latest ? 51 : 48);
            expectEqual(b.midi().inNote(MuxMidiConfig::Freeze), 52);
            expectEqual(b.midi().outNote(MuxMidiConfig::Clock), 13);
            expectEqual(b.midi().outLoopBaseNote(), 70);
            expectEqual(b.freezeClockRun(), latest);
        }
        project.clear();
    }

    CASE("pattern sync settings: defaults, round trip, version 58 loads, pattern notes, conflicts") {
        typedef MuxMidiConfig::PatternPort PatternPort;
        typedef MuxMidiConfig::BusScope BusScope;
        auto &project = projectARef();
        project.clear();
        auto &section = project.muxSection();
        auto &midi = section.midi();
        expectTrue(section.resetOnPatternChange());
        expectTrue(midi.busScope() == BusScope::AllTracks);
        expectTrue(midi.patternIn() == PatternPort::Midi && !midi.patternInAsPage() && midi.songPatternChange());
        expectTrue(midi.hermodOut() == PatternPort::Off);
        expectEqual(midi.hermodChannel(), 15);
        expectEqual(midi.patternNote(), 32);
        expectEqual(midi.inPattern(31), -1);
        expectEqual(midi.inPattern(32), 0);
        expectEqual(midi.inPattern(47), 15);
        expectEqual(midi.inPattern(48), -1);

        section.setResetOnPatternChange(false);
        midi.setBusScope(BusScope::MuxTracks);
        midi.setPatternIn(PatternPort::Usb);
        midi.setPatternInAsPage(true);
        midi.setSongPatternChange(false);
        midi.setPatternNote(60);
        midi.setHermodOut(PatternPort::Usb);
        midi.setHermodChannel(3);
        midi.setOctaOutRelease(5);
        for (bool latest : { true, false }) {
            auto version = latest ? ProjectVersion::Latest : ProjectVersion::Version58;
            std::vector<uint8_t> buffer(256 * 1024);
            MemoryWriter memoryWriter(buffer.data(), buffer.size());
            VersionedSerializedWriter writer([&] (const void *data, size_t len) { memoryWriter.write(data, len); }, version);
            section.write(writer);
            if (!latest) {
                // a version 58 file has neither the pattern sync and frz2 bytes before freeze clk out nor the flag after it
                size_t size = memoryWriter.bytesWritten();
                buffer[size - 11] = buffer[size - 2];
            }
            MemoryReader memoryReader(buffer.data(), buffer.size());
            VersionedSerializedReader reader([&] (void *data, size_t len) { memoryReader.read(data, len); }, version);
            static MuxSection b;
            b.clear();
            b.read(reader);
            const auto &m = b.midi();
            expectEqual(b.resetOnPatternChange(), !latest);
            expectTrue(m.busScope() == BusScope::MuxTracks);    // version 58: ext freeze to mux on
            expectTrue(m.patternIn() == (latest ? PatternPort::Usb : PatternPort::Midi));
            expectEqual(m.patternInAsPage(), latest);
            expectEqual(m.songPatternChange(), !latest);
            expectEqual(m.patternNote(), latest ? 60 : 32);
            expectTrue(m.hermodOut() == (latest ? PatternPort::Usb : PatternPort::Off));
            expectEqual(m.hermodChannel(), latest ? 3 : 15);
            expectEqual(m.octaOutRelease(), 5);
        }

        project.clear();
        expectEqual(MuxMidiListModel::conflicts(project).count, 0);
        midi.setPatternNote(25);
        auto report = MuxMidiListModel::conflicts(project);
        expectEqual(report.count, 1);
        expectEqual((const char *)report.first, "PatNote");
        project.clear();
    }

    CASE("mux out source: default Auto, version 55 loads Internal, USB echo conflict") {
        MuxMidiConfig midi;
        midi.clear();
        expectTrue(midi.outSource() == MuxMidiConfig::OutSource::Auto);
        expectTrue(midi.sendsInternal(false) && !midi.sendsMirror(false));
        expectTrue(!midi.sendsInternal(true) && midi.sendsMirror(true));
        expectTrue(midi.extMuxIn());    // on in new projects
        midi.setExtMuxIn(false);
        midi.setOutSource(MuxMidiConfig::OutSource::ExtMirror);
        expectTrue(!midi.sendsInternal(false) && !midi.sendsMirror(false) && midi.sendsMirror(true));
        midi.setExtMuxIn(true);
        expectTrue(midi.sendsMirror(false));
        midi.setSendEnabled(false);
        expectTrue(!midi.sendsMirror(false) && !midi.sendsMirror(true));
        midi.setSendEnabled(true);

        for (bool latest : { true, false }) {
            std::vector<uint8_t> buffer(1024);
            MemoryWriter memoryWriter(buffer.data(), buffer.size());
            auto version = latest ? ProjectVersion::Latest : ProjectVersion::Version55;
            VersionedSerializedWriter writer([&] (const void *data, size_t len) { memoryWriter.write(data, len); }, version);
            midi.write(writer);
            MemoryReader memoryReader(buffer.data(), buffer.size());
            VersionedSerializedReader reader([&] (void *data, size_t len) { memoryReader.read(data, len); }, version);
            MuxMidiConfig b;
            b.clear();
            b.read(reader);
            expectTrue(b.outSource() == (latest ? MuxMidiConfig::OutSource::ExtMirror : MuxMidiConfig::OutSource::Internal));
            expectTrue(b.extMuxIn());
        }

        // same channel: DIN in and out are separate jacks, USB is not
        auto &project = projectARef();
        project.clear();
        project.clockSetup().setMode(ClockSetup::Mode::MuxSlave);
        expectEqual(MuxMidiListModel::conflicts(project).count, 0);
        project.muxSection().midi().setInPort(MuxMidiConfig::Port::Usb);
        expectEqual(MuxMidiListModel::conflicts(project).count, 0);
        project.muxSection().midi().setOutPort(MuxMidiConfig::Port::Both);
        auto report = MuxMidiListModel::conflicts(project);
        expectEqual(report.count, 1);
        expectEqual((const char *)report.first, "Mirror");
        project.muxSection().midi().setOutChannel(3);
        expectEqual(MuxMidiListModel::conflicts(project).count, 0);
        project.clear();
    }

    CASE("route target Mux Div: per track, defaults 1 / 4, inverted range kept, round trip") {
        Routing::Route route;
        route.setTarget(Routing::Target::MuxDiv);
        expectTrue(Routing::isPerTrackTarget(Routing::Target::MuxDiv));
        expectFalse(Routing::isMuxTarget(Routing::Target::MuxDiv));
        expectEqual(int(std::round(Routing::muxDivValue(route.min()))), 1);
        expectEqual(int(std::round(Routing::muxDivValue(route.max()))), 4);
        route.setTracks(0x5);
        route.setSource(Routing::Source::CvIn3);
        route.setMax(0.f);
        route.setMin(1.f);
        expectEqual(int(std::round(Routing::muxDivValue(route.min()))), 16);
        expectEqual(int(std::round(Routing::muxDivValue(route.max()))), 1);

        std::vector<uint8_t> buffer(256);
        MemoryWriter memoryWriter(buffer.data(), buffer.size());
        VersionedSerializedWriter writer([&] (const void *data, size_t len) { memoryWriter.write(data, len); }, ProjectVersion::Latest);
        route.write(writer);
        MemoryReader memoryReader(buffer.data(), buffer.size());
        VersionedSerializedReader reader([&] (void *data, size_t len) { memoryReader.read(data, len); }, ProjectVersion::Latest);
        Routing::Route b;
        b.read(reader);
        expectTrue(b.target() == Routing::Target::MuxDiv);
        expectEqual(int(b.tracks()), 0x5);
        expectTrue(b.min() > b.max());
    }
}
