#include "UnitTest.h"

#include "apps/sequencer/model/Project.h"
#include "apps/sequencer/model/ProjectVersion.h"
#include "apps/sequencer/engine/generators/SdRandom.h"

#include "../core/io/MemoryReaderWriter.h"

#include "core/io/VersionedSerializedWriter.h"
#include "core/io/VersionedSerializedReader.h"

#include <memory>
#include <set>
#include <vector>

// SD Random (doc/SD_RANDOM_SPEC.md)

// created on first use (a Project built during static initialization would run before the scale tables)
static Project &projectRef() { static std::unique_ptr<Project> p(new Project()); return *p; }

static SdRandomOptions options(int density = 50) {
    SdRandomOptions o;
    for (int track = 0; track < 4; ++track) o.noteTrack(track).setDensity(density);
    return o;
}

static void setupProject(Project &project) {
    project.clear();
    for (int track = 4; track < 8; ++track) {
        project.setTrackMode(track, Track::TrackMode::Curve);
    }
}

// every layer except the gate of a note step
static bool sameExceptGate(const NoteSequence::Step &a, const NoteSequence::Step &b) {
    for (int layer = 0; layer < int(NoteSequence::Layer::Last); ++layer) {
        if (NoteSequence::Layer(layer) == NoteSequence::Layer::Gate) {
            continue;
        }
        if (a.layerValue(NoteSequence::Layer(layer)) != b.layerValue(NoteSequence::Layer(layer))) {
            return false;
        }
    }
    return true;
}

static bool isCurveLayerRandomized(CurveSequence::Layer layer) {
    return layer == CurveSequence::Layer::Shape || layer == CurveSequence::Layer::Min || layer == CurveSequence::Layer::Max;
}

static bool sameExceptShapeMinMax(const CurveSequence::Step &a, const CurveSequence::Step &b) {
    for (int layer = 0; layer < int(CurveSequence::Layer::Last); ++layer) {
        if (isCurveLayerRandomized(CurveSequence::Layer(layer))) {
            continue;
        }
        if (a.layerValue(CurveSequence::Layer(layer)) != b.layerValue(CurveSequence::Layer(layer))) {
            return false;
        }
    }
    return true;
}

static bool sameVelMod(const VelModSection::Sequence &a, const VelModSection::Sequence &b) {
    for (int i = 0; i < CONFIG_STEP_COUNT; ++i) {
        if (a[i].raw() != b[i].raw()) {
            return false;
        }
    }
    return true;
}

UNIT_TEST("SdRandom") {

    CASE("available tracks: 1-4 note, 5-8 curve, wrong type skipped") {
        auto &project = projectRef();
        project.clear();
        expectEqual(int(SdRandom::availableTracks(project)), 0x0f);    // all note tracks after clear
        setupProject(project);
        expectEqual(int(SdRandom::availableTracks(project)), 0xff);
        project.setTrackMode(1, Track::TrackMode::Curve);
        project.setTrackMode(5, Track::TrackMode::Note);
        expectEqual(int(SdRandom::availableTracks(project)), 0xff & ~(1 << 1) & ~(1 << 5));
        expectFalse(SdRandom::trackAvailable(project, -1));
        expectFalse(SdRandom::trackAvailable(project, 8));
    }

    CASE("tracks 1 and 5: gates / VEL / MOD and shape / min / max change, everything else stays") {
        auto &project = projectRef();
        setupProject(project);

        // a track 1 with notes, an active range 5-12 and other layers set
        auto &note = project.track(0).noteTrack().sequence(0);
        note.setFirstStep(4);
        note.setLastStep(11);
        for (int i = 0; i < CONFIG_STEP_COUNT; ++i) {
            auto &step = note.step(i);
            step.setNote(i % 12 - 3);
            step.setGateProbability(i % 8);
            step.setGateOffset(i % 5);
            step.setRetrigger(i % 4);
            step.setLength(i % 8);
        }
        auto &curve = project.track(4).curveTrack().sequence(0);
        curve.setFirstStep(2);
        curve.setLastStep(17);
        for (int i = 0; i < CONFIG_STEP_COUNT; ++i) {
            auto &step = curve.step(i);
            step.setShapeVariation(i % 7);
            step.setGate(i % 16);
        }

        auto &velSettings = project.velMod().settings(0, 0, VelModSection::Kind::Vel);
        velSettings.setLength(12);
        velSettings.setMuxDiv(3);
        project.velMod().settings(0, 0, VelModSection::Kind::Mod).setLength(7);

        // copies of everything before
        const auto noteBefore = note;
        const auto curveBefore = curve;
        const auto velBefore = project.velMod().sequence(0, 0, VelModSection::Kind::Vel);
        const auto modBefore = project.velMod().sequence(0, 0, VelModSection::Kind::Mod);
        const auto note1Pattern1 = project.track(0).noteTrack().sequence(1);
        const auto vel0Pattern1 = project.velMod().sequence(0, 1, VelModSection::Kind::Vel);
        const auto note2 = project.track(1).noteTrack().sequence(0);
        const auto vel2 = project.velMod().sequence(1, 0, VelModSection::Kind::Vel);
        const auto curve6 = project.track(5).curveTrack().sequence(0);
        const auto curve5Pattern1 = project.track(4).curveTrack().sequence(1);

        SdRandom::randomize(project, (1 << 0) | (1 << 4), 12345, options());

        // track 1: notes and every other layer identical, gates only change inside the active range
        bool gatesChanged = false;
        for (int i = 0; i < CONFIG_STEP_COUNT; ++i) {
            expectTrue(sameExceptGate(note.step(i), noteBefore.step(i)));
            if (i < 4 || i > 11) {
                expectTrue(note.step(i) == noteBefore.step(i));
            } else if (note.step(i).gate() != noteBefore.step(i).gate()) {
                gatesChanged = true;
            }
        }
        expectTrue(gatesChanged);
        expectEqual(note.firstStep(), 4);
        expectEqual(note.lastStep(), 11);

        expectEqual(velSettings.length(), 12);
        expectEqual(velSettings.muxDiv(), 3);

        // VEL / MOD: changed inside their length only, min <= max, VEL >= 1
        const auto &vel = project.velMod().sequence(0, 0, VelModSection::Kind::Vel);
        const auto &mod = project.velMod().sequence(0, 0, VelModSection::Kind::Mod);
        expectFalse(sameVelMod(vel, velBefore));
        expectFalse(sameVelMod(mod, modBefore));
        for (int i = 0; i < CONFIG_STEP_COUNT; ++i) {
            // VEL / MOD: over their own length
            if (i >= 12) {
                expectEqual(vel[i].raw(), velBefore[i].raw());
            }
            if (i >= 7) {
                expectEqual(mod[i].raw(), modBefore[i].raw());
            }
            expectTrue(VelModSection::minValue(VelModSection::Kind::Vel, vel[i]) <= VelModSection::maxValue(VelModSection::Kind::Vel, vel[i]));
            expectTrue(VelModSection::minValue(VelModSection::Kind::Mod, mod[i]) <= VelModSection::maxValue(VelModSection::Kind::Mod, mod[i]));
            expectTrue(VelModSection::levelToValue(VelModSection::Kind::Vel, vel[i].minLevel()) >= 1);
        }

        // track 5: shape / min / max inside the active range, min <= max, other layers untouched
        bool curveChanged = false;
        for (int i = 0; i < CONFIG_STEP_COUNT; ++i) {
            const auto &step = curve.step(i);
            expectTrue(sameExceptShapeMinMax(step, curveBefore.step(i)));
            expectTrue(step.min() <= step.max());
            if (i < 2 || i > 17) {
                expectTrue(step == curveBefore.step(i));
            } else if (!(step == curveBefore.step(i))) {
                curveChanged = true;
            }
        }
        expectTrue(curveChanged);

        // other patterns and unselected tracks untouched
        expectTrue(project.track(0).noteTrack().sequence(1).step(5) == note1Pattern1.step(5));
        for (int i = 0; i < CONFIG_STEP_COUNT; ++i) {
            expectTrue(project.track(0).noteTrack().sequence(1).step(i) == note1Pattern1.step(i));
            expectTrue(project.track(1).noteTrack().sequence(0).step(i) == note2.step(i));
            expectTrue(project.track(5).curveTrack().sequence(0).step(i) == curve6.step(i));
            expectTrue(project.track(4).curveTrack().sequence(1).step(i) == curve5Pattern1.step(i));
        }
        expectTrue(sameVelMod(project.velMod().sequence(0, 1, VelModSection::Kind::Vel), vel0Pattern1));
        expectTrue(sameVelMod(project.velMod().sequence(1, 0, VelModSection::Kind::Vel), vel2));
    }

    CASE("full range: all five VEL / MOD shapes, low and high levels, many curve shapes") {
        auto &project = projectRef();
        setupProject(project);
        std::set<int> velShapes, curveShapes;
        int lowest = 63, highest = 0;
        for (uint32_t seed = 1; seed <= 20; ++seed) {
            SdRandom::randomize(project, 0x11, seed * 7919, options(50));
            const auto &vel = project.velMod().sequence(0, 0, VelModSection::Kind::Vel);
            for (int i = 0; i < 16; ++i) {
                velShapes.insert(vel[i].shape());
                lowest = std::min(lowest, vel[i].minLevel());
                highest = std::max(highest, vel[i].maxValue());
                curveShapes.insert(project.track(4).curveTrack().sequence(0).step(i).shape());
            }
        }
        expectEqual(int(velShapes.size()), VelModSection::ShapeCount);
        expectTrue(lowest <= 2);
        expectTrue(highest >= 123);
        expectTrue(int(curveShapes.size()) >= 30);
    }

    CASE("density: 0 % no gates, 100 % all gates, 50 % some") {
        auto &project = projectRef();
        setupProject(project);
        auto &note = project.track(0).noteTrack().sequence(0);
        auto countGates = [&] {
            int count = 0;
            for (int i = note.firstStep(); i <= note.lastStep(); ++i) {
                count += note.step(i).gate() ? 1 : 0;
            }
            return count;
        };
        SdRandom::randomize(project, 0x01, 99, options(0));
        expectEqual(countGates(), 0);
        SdRandom::randomize(project, 0x01, 99, options(100));
        expectEqual(countGates(), 16);
        int total = 0;
        for (uint32_t seed = 1; seed <= 20; ++seed) {
            SdRandom::randomize(project, 0x01, seed, options(50));
            total += countGates();
        }
        expectTrue(total > 20 * 16 * 3 / 10 && total < 20 * 16 * 7 / 10);
    }

    CASE("every run and every track differ; wrong-type tracks are skipped") {
        auto &project = projectRef();
        setupProject(project);
        for (int track = 0; track < 4; ++track) {
            project.track(track).noteTrack().sequence(0).setLastStep(31);
        }
        auto gates = [&](int track) {
            uint32_t bits = 0;
            for (int i = 0; i < 32; ++i) {
                bits |= (project.track(track).noteTrack().sequence(0).step(i).gate() ? 1u : 0u) << i;
            }
            return bits;
        };
        uint32_t base1 = SdRandom::newBaseSeed(1000);
        uint32_t base2 = SdRandom::newBaseSeed(1000);    // same time: the run counter still makes it differ
        expectTrue(base1 != base2);

        SdRandom::randomize(project, 0x0f, base1, options(50));
        uint32_t run1[4];
        for (int track = 0; track < 4; ++track) {
            run1[track] = gates(track);
        }
        for (int a = 0; a < 4; ++a) {
            for (int b = a + 1; b < 4; ++b) {
                expectTrue(run1[a] != run1[b]);
            }
        }
        SdRandom::randomize(project, 0x0f, base2, options(50));
        for (int track = 0; track < 4; ++track) {
            expectTrue(gates(track) != run1[track]);
        }

        // a curve track in slot 2 and a note track in slot 6 are not changed even when selected
        project.setTrackMode(1, Track::TrackMode::Curve);
        project.setTrackMode(5, Track::TrackMode::Note);
        const auto curve2 = project.track(1).curveTrack().sequence(0);
        const auto note6 = project.track(5).noteTrack().sequence(0);
        SdRandom::randomize(project, 0xff, base1 + 1, options(50));
        for (int i = 0; i < CONFIG_STEP_COUNT; ++i) {
            expectTrue(project.track(1).curveTrack().sequence(0).step(i) == curve2.step(i));
            expectTrue(project.track(5).noteTrack().sequence(0).step(i) == note6.step(i));
        }
    }

    CASE("options: notes in each track's range, density, VEL / curve limits, shape lists, tracks with everything off") {
        auto &project = projectRef();
        setupProject(project);
        for (int track = 0; track < 4; ++track) project.track(track).noteTrack().sequence(0).setLastStep(63);
        for (int track = 4; track < 8; ++track) project.track(track).curveTrack().sequence(0).setLastStep(63);
        project.velMod().settings(0, 0, VelModSection::Kind::Vel).setLength(64);

        auto o = options();
        auto &t1 = o.noteTrack(0);
        t1.notes = true; t1.setBaseNote(36); t1.setSpread(5);
        t1.setLow(VelModSection::Kind::Vel, 100); t1.setHigh(VelModSection::Kind::Vel, 60);     // swapped
        auto &t2 = o.noteTrack(1);
        t2.notes = true; t2.setBaseNote(60); t2.setSpread(12);
        o.noteTrack(2).setDensity(25);
        auto &t4 = o.noteTrack(3);
        t4.gates = t4.notes = t4.vel = t4.mod = false;
        for (int shape = 0; shape < VelModSection::ShapeCount; ++shape) {
            o.setVelModShape(shape, shape == VelModSection::SawUp || shape == VelModSection::Triangle);
        }
        for (int shape = 0; shape < SdRandomOptions::CurveShapeCount; ++shape) o.setCurveShape(shape, shape == 3 || shape == 38);
        o.curveTrack(4).setLow(200); o.curveTrack(4).setHigh(210);
        o.curveTrack(5).curves = false;

        const auto note4 = project.track(3).noteTrack().sequence(0);
        const auto vel4 = project.velMod().sequence(3, 0, VelModSection::Kind::Vel);
        const auto curve6 = project.track(5).curveTrack().sequence(0);
        std::set<int> notes1, notes2, velShapes, curveShapes;
        int gates3 = 0;
        for (uint32_t seed = 1; seed <= 20; ++seed) {
            SdRandom::randomize(project, 0xff, seed, o);
            for (int i = 0; i < 64; ++i) {
                notes1.insert(60 + project.track(0).noteTrack().sequence(0).step(i).note());
                notes2.insert(60 + project.track(1).noteTrack().sequence(0).step(i).note());
                gates3 += project.track(2).noteTrack().sequence(0).step(i).gate() ? 1 : 0;
                const auto &vel = project.velMod().sequence(0, 0, VelModSection::Kind::Vel)[i];
                int min = VelModSection::minValue(VelModSection::Kind::Vel, vel);
                int max = VelModSection::maxValue(VelModSection::Kind::Vel, vel);
                expectTrue(min >= 60 && min <= max && max <= 100);
                velShapes.insert(vel.shape());
                const auto &curve = project.track(4).curveTrack().sequence(0).step(i);
                expectTrue(curve.min() >= 200 && curve.min() <= curve.max() && curve.max() <= 210);
                curveShapes.insert(curve.shape());
                expectTrue(project.track(3).noteTrack().sequence(0).step(i) == note4.step(i));
                expectTrue(project.track(5).curveTrack().sequence(0).step(i) == curve6.step(i));
            }
            expectTrue(sameVelMod(project.velMod().sequence(3, 0, VelModSection::Kind::Vel), vel4));
        }
        expectEqual(*notes1.begin(), 36);
        expectEqual(*notes1.rbegin(), 40);
        expectEqual(*notes2.begin(), 60);
        expectEqual(*notes2.rbegin(), 71);
        expectTrue(gates3 > 1280 * 21 / 100 && gates3 < 1280 * 29 / 100);
        expectTrue(velShapes == std::set<int>({ VelModSection::SawUp, VelModSection::Triangle }));
        expectTrue(curveShapes == std::set<int>({ 3, 38 }));

        // only flat enabled: only flat steps
        for (int shape = 0; shape < VelModSection::ShapeCount; ++shape) o.setVelModShape(shape, shape == VelModSection::Flat);
        SdRandom::randomize(project, 0x07, 5, o);
        for (int track = 0; track < 3; ++track) {
            for (int kind = 0; kind < 2; ++kind) {
                int length = project.velMod().settings(track, 0, VelModSection::Kind(kind)).length();
                for (int i = 0; i < length; ++i) {
                    expectEqual(project.velMod().sequence(track, 0, VelModSection::Kind(kind))[i].shape(), int(VelModSection::Flat));
                }
            }
        }
        for (int shape = 0; shape < VelModSection::ShapeCount; ++shape) {
            o.setVelModShape(shape, shape == VelModSection::SawUp || shape == VelModSection::Triangle);
        }
        SdRandom::randomize(project, 0x01, 6, o);

        // no shape enabled: shapes stay, min / max still change
        for (int shape = 0; shape < VelModSection::ShapeCount; ++shape) o.setVelModShape(shape, false);
        expectFalse(o.anyVelModShape());
        const auto before = project.velMod().sequence(0, 0, VelModSection::Kind::Vel);
        SdRandom::randomize(project, 0x01, 77, o);
        const auto &after = project.velMod().sequence(0, 0, VelModSection::Kind::Vel);
        expectFalse(sameVelMod(before, after));
        for (int i = 0; i < 64; ++i) expectEqual(after[i].shape(), before[i].shape());
    }

    CASE("options are saved with the project, cleared with it; backup and restore") {
        auto &project = projectRef();
        setupProject(project);
        auto &o = project.sdRandomOptions();
        o.noteTrack(2).setDensity(25);
        o.noteTrack(2).notes = true;
        o.noteTrack(1).setHigh(VelModSection::Kind::Mod, 99);
        o.curveTrack(7).setLow(12);
        o.setVelModShape(1, false);
        o.setCurveShape(38, false);
        std::vector<uint8_t> buffer(1024 * 1024);
        MemoryWriter memoryWriter(buffer.data(), buffer.size());
        VersionedSerializedWriter writer([&] (const void *data, size_t len) { memoryWriter.write(data, len); }, ProjectVersion::Latest);
        project.write(writer);
        project.clear();
        expectEqual(int(project.sdRandomOptions().noteTrack(2).density), 50);
        expectTrue(project.sdRandomOptions().curveShape(38));
        MemoryReader memoryReader(buffer.data(), buffer.size());
        VersionedSerializedReader reader([&] (void *data, size_t len) { memoryReader.read(data, len); }, ProjectVersion::Latest);
        expectTrue(project.read(reader));
        expectEqual(int(o.noteTrack(2).density), 25);
        expectTrue(o.noteTrack(2).notes);
        expectFalse(o.noteTrack(1).notes);
        expectEqual(int(o.noteTrack(1).high[1]), 99);
        expectEqual(int(o.curveTrack(7).low), 12);
        expectFalse(o.velModShape(1));
        expectTrue(o.velModShape(2));
        expectFalse(o.curveShape(38));
        expectTrue(o.curveShape(37));

        // undo: both tracks back as before, notes and VEL included, also after a pattern change
        setupProject(project);
        o.noteTrack(0).notes = true;
        const auto note = project.track(0).noteTrack().sequence(0);
        const auto curve = project.track(4).curveTrack().sequence(0);
        const auto vel = project.velMod().sequence(0, 0, VelModSection::Kind::Vel);
        expectTrue(project.playState().createBackup(0x11));
        SdRandom::randomize(project, 0x11, 5, o);
        expectFalse(sameVelMod(project.velMod().sequence(0, 0, VelModSection::Kind::Vel), vel));
        project.playState().selectPattern(3);
        project.playState().restoreBackup();
        expectEqual(int(project.playState().backupTracks()), 0);
        for (int i = 0; i < CONFIG_STEP_COUNT; ++i) {
            expectTrue(project.track(0).noteTrack().sequence(0).step(i) == note.step(i));
            expectTrue(project.track(4).curveTrack().sequence(0).step(i) == curve.step(i));
        }
        expectTrue(sameVelMod(project.velMod().sequence(0, 0, VelModSection::Kind::Vel), vel));
        // a snapshot takes the slot over
        project.playState().createBackup(0x01);
        project.playState().createSnapshot();
        expectFalse(project.playState().createBackup(0x01));
        project.playState().revertSnapshot();
        expectEqual(int(project.playState().backupTracks()), 0);
        project.clear();
    }
}
