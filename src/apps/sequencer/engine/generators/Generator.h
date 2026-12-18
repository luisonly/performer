#pragma once

#include "Config.h"

#include "SequenceBuilder.h"

#include "core/utils/StringBuilder.h"

#include <array>

class Scale;

typedef std::array<uint8_t, CONFIG_STEP_COUNT> GeneratorPattern;

class Generator {
public:
    enum class Mode {
        InitLayer,
        Euclidean,
        Random,
        RangeRandom,    // note tracks only (doc/NOTE_RANGE_RANDOM_VEL_MOD_SPEC.md, 1)
        Last
    };

    static const char *modeName(Mode mode) {
        switch (mode) {
        case Mode::InitLayer:   return "Init Layer";
        case Mode::Euclidean:   return "Euclidean";
        case Mode::Random:      return "Random";
        case Mode::RangeRandom: return "Range Random";
        case Mode::Last:        break;
        }
        return nullptr;
    }

    Generator(SequenceBuilder &builder) :
        _builder(builder)
    {}

    virtual Mode mode() const = 0;
    const char *name() const { return modeName(mode()); }

    // parameters

    virtual int paramCount() const = 0;
    virtual const char *paramName(int index) const = 0;
    virtual void editParam(int index, int value, bool shift) = 0;
    virtual void printParam(int index, StringBuilder &str) const = 0;

    virtual void init() {}

    virtual void revert() {
        _builder.revert();
    }

    virtual void update() = 0;

    // scale / rootNote: the note track's, needed by RangeRandom (nullptr: RangeRandom is not available)
    static Generator *execute(Generator::Mode mode, SequenceBuilder &builder, std::bitset<CONFIG_STEP_COUNT> &selected,
                              const Scale *scale = nullptr, int rootNote = 0);

protected:
    SequenceBuilder &_builder;
};
