#include "SdRandom.h"

#include "RandomGenerator.h"
#include "SequenceBuilder.h"

#include "model/Project.h"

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

// Writes one layer of a sequence's active range in place, for the Random generator. Unlike SequenceBuilderImpl it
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

// The same for a VEL / MOD curve, over the curve's own length (shape: one of the five VEL / MOD shapes,
// min: level 0-63, max: value, VEL never below 1).
class VelModWriter : public SequenceBuilder {
public:
    enum class Layer : uint8_t { Shape, Min, Max };

    VelModWriter(VelModSection::Sequence &sequence, VelModSection::Kind kind, Layer layer, int firstStep, int length) :
        _sequence(sequence),
        _kind(kind),
        _layer(layer),
        _firstStep(firstStep),
        _length(length)
    {}

    void revert() override {}
    int originalLength() const override { return _length; }
    float originalValue(int index) const override { return value(index); }

    int length() const override { return _length; }
    void setLength(int length) override {}

    float value(int index) const override {
        if (index < 0 || index >= _length) {
            return 0.f;
        }
        const auto &step = _sequence[_firstStep + index];
        switch (_layer) {
        case Layer::Shape:  return (step.shape() + 0.5f) / VelModSection::ShapeCount;
        case Layer::Min:    return float(step.minLevel()) / (VelModSection::LevelCount - 1);
        case Layer::Max:    return float(VelModSection::maxValue(_kind, step) - lowest()) / (127 - lowest());
        }
        return 0.f;
    }
    void setValue(int index, float value) override {
        if (index < 0 || index >= _length) {
            return;
        }
        auto &step = _sequence[_firstStep + index];
        value = clamp(value, 0.f, 1.f);
        switch (_layer) {
        case Layer::Shape:  step.setShape(int(value * VelModSection::ShapeCount)); break;   // every shape equally likely
        case Layer::Min:    step.setMinLevel(int(std::round(value * (VelModSection::LevelCount - 1)))); break;
        case Layer::Max:    step.setMaxValue(int(std::round(lowest() + value * (127 - lowest())))); break;
        }
    }

    void clearSteps() override {}
    void copyStep(int fromIndex, int toIndex) override {}
    void clearLayer() override {}

private:
    int lowest() const { return VelModSection::lowestValue(_kind); }

    VelModSection::Sequence &_sequence;
    VelModSection::Kind _kind;
    Layer _layer;
    int _firstStep;
    int _length;
};

// density 0-100 % -> Random generator bias: about 50 % + 10 % per bias step; 0 % and 100 % use the extremes so they
// are exact (bias -5 / +5 would give 0.0 % / 99.6 %)
int densityToBias(int density) {
    density = clamp(density, 0, 100);
    if (density == 0) {
        return -10;
    }
    if (density == 100) {
        return 10;
    }
    return (density - 50) / 10;
}

// runs the Random generator once over one layer: full range, no smoothing, its own seed
void randomizeLayer(SequenceBuilder &builder, uint32_t seed, int bias = 0) {
    std::bitset<CONFIG_STEP_COUNT> selected;
    for (int i = 0; i < builder.length() && i < CONFIG_STEP_COUNT; ++i) {
        selected.set(i);
    }
    RandomGenerator::Params params;
    params.seed = seed & 0xffff;
    params.smooth = 0;
    params.bias = bias;
    params.scale = 10;
    RandomGenerator generator(builder, params, selected);   // the constructor writes the values
}

uint32_t layerSeed(uint32_t trackSeed, int layer) {
    return hash(trackSeed + 0x9e3779b9u * uint32_t(layer + 1));
}

void randomizeVelMod(VelModSection::Sequence &sequence, VelModSection::Kind kind, uint32_t seed, int firstStep, int length) {
    VelModWriter shape(sequence, kind, VelModWriter::Layer::Shape, firstStep, length);
    VelModWriter min(sequence, kind, VelModWriter::Layer::Min, firstStep, length);
    VelModWriter max(sequence, kind, VelModWriter::Layer::Max, firstStep, length);
    randomizeLayer(shape, layerSeed(seed, 0));
    randomizeLayer(min, layerSeed(seed, 1));
    randomizeLayer(max, layerSeed(seed, 2));
    for (int i = firstStep; i < firstStep + length; ++i) {
        auto &step = sequence[i];
        int min = VelModSection::minValue(kind, step);
        int max = VelModSection::maxValue(kind, step);
        if (min > max) {
            step.setMinLevel(VelModSection::valueToLevel(kind, max));
            // the min level nearest to max can be one above it
            step.setMaxValue(std::max(min, VelModSection::minValue(kind, step)));
        }
    }
}

void randomizeNoteTrack(Project &project, int trackIndex, uint32_t seed, int density) {
    int pattern = project.playState().trackState(trackIndex).pattern();
    auto &sequence = project.track(trackIndex).noteTrack().sequence(pattern);

    LayerWriter<NoteSequence> gate(sequence, NoteSequence::Layer::Gate);
    randomizeLayer(gate, layerSeed(seed, 0), densityToBias(density));

    // VEL / MOD over their own length (mux div and length stay)
    auto &velMod = project.velMod();
    randomizeVelMod(velMod.sequence(trackIndex, pattern, VelModSection::Kind::Vel), VelModSection::Kind::Vel, layerSeed(seed, 1), 0, velMod.settings(trackIndex, pattern, VelModSection::Kind::Vel).length());
    randomizeVelMod(velMod.sequence(trackIndex, pattern, VelModSection::Kind::Mod), VelModSection::Kind::Mod, layerSeed(seed, 2), 0, velMod.settings(trackIndex, pattern, VelModSection::Kind::Mod).length());
}

void randomizeCurveTrack(Project &project, int trackIndex, uint32_t seed) {
    int pattern = project.playState().trackState(trackIndex).pattern();
    auto &sequence = project.track(trackIndex).curveTrack().sequence(pattern);

    LayerWriter<CurveSequence> shape(sequence, CurveSequence::Layer::Shape);
    LayerWriter<CurveSequence> min(sequence, CurveSequence::Layer::Min);
    LayerWriter<CurveSequence> max(sequence, CurveSequence::Layer::Max);
    randomizeLayer(shape, layerSeed(seed, 0));
    randomizeLayer(min, layerSeed(seed, 1));
    randomizeLayer(max, layerSeed(seed, 2));

    for (int i = sequence.firstStep(); i <= sequence.lastStep(); ++i) {
        auto &step = sequence.step(i);
        if (step.min() > step.max()) {
            int min = step.min();
            step.setMin(step.max());
            step.setMax(min);
        }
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

void randomize(Project &project, uint8_t tracks, uint32_t baseSeed, int density) {
    for (int trackIndex = 0; trackIndex < CONFIG_TRACK_COUNT; ++trackIndex) {
        if (!(tracks & (1 << trackIndex)) || !trackAvailable(project, trackIndex)) {
            continue;
        }
        uint32_t seed = trackSeed(baseSeed, trackIndex);
        if (trackIndex < 4) {
            randomizeNoteTrack(project, trackIndex, seed, density);
        } else {
            randomizeCurveTrack(project, trackIndex, seed);
        }
    }
}

} // namespace SdRandom
