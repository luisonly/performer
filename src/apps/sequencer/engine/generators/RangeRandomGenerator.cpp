#include "RangeRandomGenerator.h"

#include "model/NoteSequence.h"
#include "model/Types.h"

#include "core/utils/Random.h"

#include <cmath>
#include <cstdlib>
#include <ctime>

RangeRandomGenerator::RangeRandomGenerator(SequenceBuilder &builder, Params &params, std::bitset<CONFIG_STEP_COUNT> &selected,
                                           const Scale &scale, int rootNote) :
    Generator(builder),
    _params(params),
    _selected(selected),
    _scale(scale),
    _rootNote(rootNote)
{
    update();
}

const char *RangeRandomGenerator::paramName(int index) const {
    switch (Param(index)) {
    case Param::Seed:       return "Seed";
    case Param::Smooth:     return "Smooth";
    case Param::Bias:       return "Bias";
    case Param::BaseNote:   return "Base";
    case Param::Spread:     return "Spread";
    case Param::Last:       break;
    }
    return nullptr;
}

void RangeRandomGenerator::editParam(int index, int value, bool shift) {
    switch (Param(index)) {
    case Param::Seed:       setSeed(seed() + value); break;
    case Param::Smooth:     setSmooth(smooth() + value); break;
    case Param::Bias:       setBias(bias() + value); break;
    case Param::BaseNote:   setBaseNote(baseNote() + value * (shift ? 12 : 1)); break;
    case Param::Spread:     setSpread(spread() + value * (shift ? 12 : 1)); break;
    case Param::Last:       break;
    }
}

void RangeRandomGenerator::printParam(int index, StringBuilder &str) const {
    switch (Param(index)) {
    case Param::Seed:       str("%d", seed()); break;
    case Param::Smooth:     str("%d", smooth()); break;
    case Param::Bias:       str("%d", bias()); break;
    case Param::BaseNote:   Types::printMidiNote(str, baseNote()); break;
    case Param::Spread:     str("%d", spread()); break;
    case Param::Last:       break;
    }
}

void RangeRandomGenerator::init() {
    // keep base note and spread, new seed
    randomizeSeed();
    update();
}

void RangeRandomGenerator::randomizeSeed() {
    srand((unsigned int)time(NULL));
    _params.seed = std::rand() % 1000;
}

float RangeRandomGenerator::midiNote(int note) const {
    return 60.f + _scale.noteToVolts(note) * 12.f + (_scale.isChromatic() ? _rootNote : 0);
}

int RangeRandomGenerator::candidates(int *notes, int maxCount) const {
    const float eps = 0.001f;
    float low = baseNote() - eps;
    float high = baseNote() + spread() - 1 + eps;
    int count = 0;
    for (int note = NoteSequence::Note::Min; note <= NoteSequence::Note::Max && count < maxCount; ++note) {
        float midi = midiNote(note);
        if (midi >= low && midi <= high) {
            notes[count++] = note;
        }
    }
    if (count == 0 && maxCount > 0) {
        // no scale note in the window: the one nearest the base note
        int best = NoteSequence::Note::Min;
        for (int note = NoteSequence::Note::Min; note <= NoteSequence::Note::Max; ++note) {
            if (std::abs(midiNote(note) - baseNote()) < std::abs(midiNote(best) - baseNote())) {
                best = note;
            }
        }
        notes[count++] = best;
    }
    return count;
}

void RangeRandomGenerator::update() {
    // same random values as Random (seed, smooth, bias), without the range squeeze
    Random rng(_params.seed);
    int size = _pattern.size();
    std::array<uint8_t, CONFIG_STEP_COUNT> values;

    for (int i = 0; i < size; ++i) {
        values[i] = _selected[i] ? rng.nextRange(255) : 0;
    }
    for (int iteration = 0; iteration < _params.smooth; ++iteration) {
        for (int i = 0; i < size; ++i) {
            if (_selected[i]) {
                values[i] = (4 * values[i] + values[(i - 1 + size) % size] + values[(i + 1) % size] + 3) / 6;
            }
        }
    }
    int bias = (_params.bias * 255) / 10;

    int notes[NoteSequence::Note::Range];
    int count = candidates(notes, NoteSequence::Note::Range);
    const float range = NoteSequence::Note::Max - NoteSequence::Note::Min;

    for (int i = 0; i < size; ++i) {
        if (!_selected[i]) {
            _pattern[i] = 0;
            continue;
        }
        int value = clamp(int(values[i]) + bias, 0, 255);
        int index = std::min(count - 1, (value * count) / 256);
        _pattern[i] = count > 1 ? (index * 255) / (count - 1) : 128;
        _builder.setValue(i, (notes[index] - NoteSequence::Note::Min) / range);
    }
}
