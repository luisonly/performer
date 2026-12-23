#pragma once

#include "model/NoteSequence.h"
#include "model/CurveSequence.h"
#include "model/StochasticSequence.h"
#include "model/LogicSequence.h"
#include "model/ArpSequence.h"
#include "model/VelModSection.h"

class SequenceBuilder {
public:
    virtual void revert() = 0;

    // original sequence

    virtual int originalLength() const = 0;
    virtual float originalValue(int index) const = 0;

    // edit sequence

    virtual int length() const = 0;
    virtual void setLength(int length) = 0;

    virtual float value(int index) const = 0;
    virtual void setValue(int index, float value) = 0;

    virtual void clearSteps() = 0;
    virtual void copyStep(int fromIndex, int toIndex) = 0;

    virtual void clearLayer() = 0;
};

template<typename T>
class SequenceBuilderImpl : public SequenceBuilder {
public:
    SequenceBuilderImpl(T &sequence, typename T::Layer layer) :
        _edit(sequence),
        _original(sequence),
        _layer(layer),
        _range(T::layerRange(layer)),
        _default(T::layerDefaultValue(layer))
    {}

    void revert() override {
        _edit = _original;
    }

    int originalLength() const override {
        return _original.lastStep() - _original.firstStep() + 1;
    }

    float originalValue(int index) const override {
        int layerValue = _original.step(_original.firstStep() + index).layerValue(_layer);
        return float(layerValue - _range.min) / (_range.max - _range.min);
    }

    int length() const override {
        return _edit.lastStep() - _edit.firstStep() + 1;
    }

    void setLength(int length) override {
        _edit.setFirstStep(0);
        _edit.setLastStep(length - 1);
    }

    float value(int index) const override {
        int layerValue = _edit.step(_edit.firstStep() + index).layerValue(_layer);
        return float(layerValue - _range.min) / (_range.max - _range.min);
    }

    void setValue(int index, float value) override {
        int layerValue = std::round(value * (_range.max - _range.min) + _range.min);
        _edit.step(_edit.firstStep() + index).setLayerValue(_layer, layerValue);
    }

    void clearSteps() override {
        _edit.clearSteps();
    }

    void copyStep(int fromIndex, int toIndex) override {
        _edit.step(_edit.firstStep() + toIndex) = _original.step(_original.firstStep() + fromIndex);
    }

    void clearLayer() override {
        for (auto &step : _edit.steps()) {
            step.setLayerValue(_layer, _default);
        }
    }

private:
    T &_edit;
    T _original;
    typename T::Layer _layer;
    Types::LayerRange _range;
    int _default;;
};

typedef SequenceBuilderImpl<NoteSequence> NoteSequenceBuilder;
typedef SequenceBuilderImpl<CurveSequence> CurveSequenceBuilder;
typedef SequenceBuilderImpl<StochasticSequence> StochasticSequenceBuilder;
typedef SequenceBuilderImpl<LogicSequence> LogicSequenceBuilder;
typedef SequenceBuilderImpl<ArpSequence> ArpSequenceBuilder;

// VEL / MOD curve of a note track (doc/NOTE_RANGE_RANDOM_VEL_MOD_SPEC.md part 2, step 5).
// Layer: shape (one of the five VEL / MOD shapes, so generators only ever pick those), min level or max value.
// VEL / MOD have no loop of their own (they play on the note track's): setLength is ignored and step indices are
// absolute (0-63), like the step selection.
class VelModSequenceBuilder : public SequenceBuilder {
public:
    enum class Layer : uint8_t { Shape, Min, Max };

    VelModSequenceBuilder(VelModSection::Sequence &sequence, VelModSection::Kind kind, Layer layer, int length) :
        _edit(sequence),
        _original(sequence),
        _kind(kind),
        _layer(layer),
        _length(clamp(length, 1, CONFIG_STEP_COUNT))
    {}

    void revert() override { _edit = _original; }

    int originalLength() const override { return _length; }
    float originalValue(int index) const override { return normalized(_original, index); }

    int length() const override { return _length; }
    void setLength(int length) override {}

    float value(int index) const override { return normalized(_edit, index); }
    void setValue(int index, float value) override {
        if (index < 0 || index >= CONFIG_STEP_COUNT) {
            return;
        }
        auto &step = _edit[index];
        value = clamp(value, 0.f, 1.f);
        switch (_layer) {
        case Layer::Shape:  step.setShape(int(value * VelModSection::ShapeCount)); break;   // every shape equally likely
        case Layer::Min:    step.setMinLevel(int(std::round(value * (VelModSection::LevelCount - 1)))); break;
        case Layer::Max:    step.setMaxValue(int(std::round(lowest() + value * (127 - lowest())))); break;
        }
    }

    void clearSteps() override {
        for (auto &step : _edit) {
            step.clear(_kind);
        }
    }

    void copyStep(int fromIndex, int toIndex) override {
        if (fromIndex >= 0 && fromIndex < CONFIG_STEP_COUNT && toIndex >= 0 && toIndex < CONFIG_STEP_COUNT) {
            _edit[toIndex] = _original[fromIndex];
        }
    }

    // back to the default (VEL flat 101, MOD flat 0) of this layer only
    void clearLayer() override {
        VelModSection::Step def;
        def.clear(_kind);
        for (auto &step : _edit) {
            switch (_layer) {
            case Layer::Shape:  step.setShape(def.shape()); break;
            case Layer::Min:    step.setMinLevel(def.minLevel()); break;
            case Layer::Max:    step.setMaxValue(def.maxValue()); break;
            }
        }
    }

private:
    int lowest() const { return VelModSection::lowestValue(_kind); }

    float normalized(const VelModSection::Sequence &sequence, int index) const {
        if (index < 0 || index >= CONFIG_STEP_COUNT) {
            return 0.f;
        }
        const auto &step = sequence[index];
        switch (_layer) {
        case Layer::Shape:  return (step.shape() + 0.5f) / VelModSection::ShapeCount;
        case Layer::Min:    return float(step.minLevel()) / (VelModSection::LevelCount - 1);
        case Layer::Max:    return float(VelModSection::maxValue(_kind, step) - lowest()) / (127 - lowest());
        }
        return 0.f;
    }

    VelModSection::Sequence &_edit;
    VelModSection::Sequence _original;
    VelModSection::Kind _kind;
    Layer _layer;
    int _length;
};
