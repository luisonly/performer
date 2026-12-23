#include "UnitTest.h"

#include "apps/sequencer/model/Project.h"
#include "apps/sequencer/engine/generators/SdRandom.h"

#include <memory>
#include <set>

// SD Random (doc/SD_RANDOM_SPEC.md)

// created on first use (a Project built during static initialization would run before the scale tables)
static Project &projectRef() { static std::unique_ptr<Project> p(new Project()); return *p; }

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

        SdRandom::randomize(project, (1 << 0) | (1 << 4), 12345, SdRandom::DefaultDensity);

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
            SdRandom::randomize(project, 0x11, seed * 7919, 50);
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
        SdRandom::randomize(project, 0x01, 99, 0);
        expectEqual(countGates(), 0);
        SdRandom::randomize(project, 0x01, 99, 100);
        expectEqual(countGates(), 16);
        int total = 0;
        for (uint32_t seed = 1; seed <= 20; ++seed) {
            SdRandom::randomize(project, 0x01, seed, 50);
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

        SdRandom::randomize(project, 0x0f, base1, 50);
        uint32_t run1[4];
        for (int track = 0; track < 4; ++track) {
            run1[track] = gates(track);
        }
        for (int a = 0; a < 4; ++a) {
            for (int b = a + 1; b < 4; ++b) {
                expectTrue(run1[a] != run1[b]);
            }
        }
        SdRandom::randomize(project, 0x0f, base2, 50);
        for (int track = 0; track < 4; ++track) {
            expectTrue(gates(track) != run1[track]);
        }

        // a curve track in slot 2 and a note track in slot 6 are not changed even when selected
        project.setTrackMode(1, Track::TrackMode::Curve);
        project.setTrackMode(5, Track::TrackMode::Note);
        const auto curve2 = project.track(1).curveTrack().sequence(0);
        const auto note6 = project.track(5).noteTrack().sequence(0);
        SdRandom::randomize(project, 0xff, base1 + 1, 50);
        for (int i = 0; i < CONFIG_STEP_COUNT; ++i) {
            expectTrue(project.track(1).curveTrack().sequence(0).step(i) == curve2.step(i));
            expectTrue(project.track(5).noteTrack().sequence(0).step(i) == note6.step(i));
        }
    }
}
