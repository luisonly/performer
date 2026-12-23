#include "SdRandom.h"

#include "RangeRandomGenerator.h"
#include "SequenceBuilder.h"

#include "model/Project.h"

#include "core/utils/Random.h"

#include <algorithm>
#include <bitset>
#include <cmath>

namespace {

// 32 bit integer hash (murmur3 finalizer): nearby inputs give unrelated outputs
uint32_t hash(uint32_t x) {
    x ^= x >> 16;
    x *= 0x85ebca6bu;
    x ^= x >> 13;
    x *= 0xc2b2ae35u;
    x ^= x >> 16;
    return x;
}

// Writes one layer of a sequence's active range in place, for the Range Random generator. Unlike SequenceBuilderImpl it
// keeps no copy of the sequence (no revert: SD Random keeps its result), which keeps the UI task stack small.
template<typename T>
class LayerWriter : public SequenceBuilder {
public:
    LayerWriter(T &sequence, typename T::Layer layer) :
        _sequence(sequence),
        _layer(layer),
        _range(T::layerRange(layer))
    {}

    void revert() override {}
    int originalLength() const override { return length(); }
    float originalValue(int index) const override { return value(index); }

    int length() const override { return _sequence.lastStep() - _sequence.firstStep() + 1; }
    void setLength(int length) override {}

    float value(int index) const override {
        int layerValue = _sequence.step(_sequence.firstStep() + index).layerValue(_layer);
        return float(layerValue - _range.min) / (_range.max - _range.min);
    }
    void setValue(int index, float value) override {
        if (index < 0 || index >= length()) {
            return;
        }
        int layerValue = std::round(value * (_range.max - _range.min) + _range.min);
        _sequence.step(_sequence.firstStep() + index).setLayerValue(_layer, layerValue);
    }

    void clearSteps() override {}
    void copyStep(int fromIndex, int toIndex) override {}
    void clearLayer() override {}

private:
    T &_sequence;
    typename T::Layer _layer;
    Types::LayerRange _range;
};

// random value low ... high
int randomValue(Random &rng, int low, int high) {
    return std::min(high, low + int(rng.nextRange(high - low + 1)));
}

void randomRange(Random &rng, int low, int high, int &min, int &max) {
    if (low > high) {
        std::swap(low, high);
    }
    min = randomValue(rng, low, high);
    max = randomValue(rng, low, high);
    if (min > max) {
        std::swap(min, max);
    }
}

// random enabled shape, each equally often, -1 if none is enabled
template<typename Enabled>
int randomShape(Random &rng, int shapeCount, Enabled enabled) {
    int count = 0;
    for (int shape = 0; shape < shapeCount; ++shape) {
        count += enabled(shape) ? 1 : 0;
    }
    int index = count > 0 ? randomValue(rng, 0, count - 1) : 0;
    for (int shape = 0; shape < shapeCount; ++shape) {
        if (enabled(shape) && index-- == 0) {
            return shape;
        }
    }
    return -1;
}

uint32_t layerSeed(uint32_t trackSeed, int layer) {
    return hash(trackSeed + 0x9e3779b9u * uint32_t(layer + 1));
}

void randomizeVelMod(Project &project, int trackIndex, int pattern, VelModSection::Kind kind, uint32_t seed, const SdRandomOptions &options) {
    auto &sequence = project.velMod().sequence(trackIndex, pattern, kind);
    // over the curve's own length (mux div and length stay)
    int length = project.velMod().settings(trackIndex, pattern, kind).length();
    const auto &trackOptions = options.noteTrack(trackIndex);
    int low = trackOptions.low[int(kind)];
    int high = trackOptions.high[int(kind)];
    if (low > high) {
        std::swap(low, high);
    }

    Random rng(seed);
    for (int i = 0; i < length; ++i) {
        auto &step = sequence[i];
        int shape = randomShape(rng, VelModSection::ShapeCount, [&] (int shape) { return options.velModShape(shape); });
        if (shape >= 0) {
            step.setShape(shape);
        }
        int min, max;
        randomRange(rng, low, high, min, max);
        // min has levels in steps of about 2: the next one down, or up if that is below low (and not above max)
        int level = VelModSection::valueToLevel(kind, min);
        if (level > 0 && VelModSection::levelToValue(kind, level) > min) {
            --level;
        }
        if (VelModSection::levelToValue(kind, level) < low && VelModSection::levelToValue(kind, level + 1) <= high) {
            ++level;
            max = std::max(max, VelModSection::levelToValue(kind, level));
        }
        step.setMinLevel(level);
        step.setMaxValue(max);
    }
}

void randomizeNotes(Project &project, NoteSequence &sequence, uint32_t seed, const SdRandomOptions::NoteTrackOptions &options) {
    LayerWriter<NoteSequence> writer(sequence, NoteSequence::Layer::Note);
    std::bitset<CONFIG_STEP_COUNT> selected;
    for (int i = 0; i < writer.length() && i < CONFIG_STEP_COUNT; ++i) {
        selected.set(i);
    }
    RangeRandomGenerator::Params params;
    params.seed = seed & 0xffff;
    params.baseNote = options.baseNote;
    params.spread = options.spread;
    // the constructor writes the notes
    RangeRandomGenerator generator(writer, params, selected, sequence.selectedScale(project.scale()), sequence.selectedRootNote(project.rootNote()));
}

void randomizeNoteTrack(Project &project, int trackIndex, uint32_t seed, const SdRandomOptions &options) {
    int pattern = project.playState().trackState(trackIndex).pattern();
    auto &sequence = project.track(trackIndex).noteTrack().sequence(pattern);
    const auto &trackOptions = options.noteTrack(trackIndex);

    if (trackOptions.gates) {
        Random rng(layerSeed(seed, 0));
        for (int i = sequence.firstStep(); i <= sequence.lastStep(); ++i) {
            sequence.step(i).setGate(randomValue(rng, 0, 99) < trackOptions.density);
        }
    }
    if (trackOptions.notes) {
        randomizeNotes(project, sequence, layerSeed(seed, 3), trackOptions);
    }
    for (int kind = 0; kind < int(VelModSection::Kind::Last); ++kind) {
        if (trackOptions.enabled(VelModSection::Kind(kind))) {
            randomizeVelMod(project, trackIndex, pattern, VelModSection::Kind(kind), layerSeed(seed, 1 + kind), options);
        }
    }
}

void randomizeCurveTrack(Project &project, int trackIndex, uint32_t seed, const SdRandomOptions &options) {
    const auto &trackOptions = options.curveTrack(trackIndex);
    if (!trackOptions.curves) {
        return;
    }
    int pattern = project.playState().trackState(trackIndex).pattern();
    auto &sequence = project.track(trackIndex).curveTrack().sequence(pattern);

    Random rng(layerSeed(seed, 0));
    for (int i = sequence.firstStep(); i <= sequence.lastStep(); ++i) {
        auto &step = sequence.step(i);
        int shape = randomShape(rng, SdRandomOptions::CurveShapeCount, [&] (int shape) { return options.curveShape(shape); });
        if (shape >= 0) {
            step.setShape(shape);
        }
        int min, max;
        randomRange(rng, trackOptions.low, trackOptions.high, min, max);
        step.setMin(min);
        step.setMax(max);
    }
}

} // namespace

namespace SdRandom {

bool trackAvailable(const Project &project, int trackIndex) {
    if (trackIndex < 0 || trackIndex >= CONFIG_TRACK_COUNT) {
        return false;
    }
    auto mode = project.track(trackIndex).trackMode();
    return trackIndex < 4 ? mode == Track::TrackMode::Note : mode == Track::TrackMode::Curve;
}

uint8_t availableTracks(const Project &project) {
    uint8_t tracks = 0;
    for (int trackIndex = 0; trackIndex < CONFIG_TRACK_COUNT; ++trackIndex) {
        if (trackAvailable(project, trackIndex)) {
            tracks |= 1 << trackIndex;
        }
    }
    return tracks;
}

uint32_t newBaseSeed(uint32_t ticks) {
    static uint32_t runCount = 0;
    return hash(ticks ^ hash(++runCount));
}

uint32_t trackSeed(uint32_t baseSeed, int trackIndex) {
    return hash(baseSeed + 0x632be5abu * uint32_t(trackIndex + 1));
}

void randomize(Project &project, uint8_t tracks, uint32_t baseSeed, const SdRandomOptions &options) {
    for (int trackIndex = 0; trackIndex < CONFIG_TRACK_COUNT; ++trackIndex) {
        if (!(tracks & (1 << trackIndex)) || !trackAvailable(project, trackIndex)) {
            continue;
        }
        uint32_t seed = trackSeed(baseSeed, trackIndex);
        if (trackIndex < 4) {
            randomizeNoteTrack(project, trackIndex, seed, options);
        } else {
            randomizeCurveTrack(project, trackIndex, seed, options);
        }
    }
}

} // namespace SdRandom
