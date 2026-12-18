#pragma once

#include "Config.h"

#include "Generator.h"

#include "model/Scale.h"

#include "core/math/Math.h"

#include <bitset>

// Range Random (doc/NOTE_RANGE_RANDOM_VEL_MOD_SPEC.md, 1): like Random, but writes step notes picked inside a
// semitone window: Base Note ... Base Note + Spread - 1 (MIDI notes, track root note included, before the track's
// octave and transpose). Only notes the scale has are picked (option b); if the scale has none in the window, the
// scale note nearest the base note is used. Writes the note layer only. Settings are not saved, like Random's.
// Random's "Scale" (range squeeze) is left out, the spread sets the range and the page has five parameter keys.
class RangeRandomGenerator : public Generator {
public:
    enum class Param {
        Seed,
        Smooth,
        Bias,
        BaseNote,
        Spread,
        Last
    };

    struct Params {
        uint16_t seed = 0;
        uint8_t smooth = 0;
        int8_t bias = 0;
        uint8_t baseNote = 12;  // C0 (C#0 = 13)
        uint8_t spread = 12;
    };

    RangeRandomGenerator(SequenceBuilder &builder, Params &params, std::bitset<CONFIG_STEP_COUNT> &selected,
                         const Scale &scale, int rootNote);

    Mode mode() const override { return Mode::RangeRandom; }

    int paramCount() const override { return int(Param::Last); }
    const char *paramName(int index) const override;
    void editParam(int index, int value, bool shift) override;
    void printParam(int index, StringBuilder &str) const override;

    void init() override;
    void update() override;

    void randomizeSeed();

    int seed() const { return _params.seed; }
    void setSeed(int seed) { _params.seed = clamp(seed, 0, 1000); }

    int smooth() const { return _params.smooth; }
    void setSmooth(int smooth) { _params.smooth = clamp(smooth, 0, 10); }

    int bias() const { return _params.bias; }
    void setBias(int bias) { _params.bias = clamp(bias, -10, 10); }

    int baseNote() const { return _params.baseNote; }
    void setBaseNote(int note) { _params.baseNote = clamp(note, 0, 127); }

    int spread() const { return _params.spread; }
    void setSpread(int spread) { _params.spread = clamp(spread, 1, 48); }

    // stored step notes (scale degrees) inside the window, lowest first; nearest to the base if none
    int candidates(int *notes, int maxCount) const;

    // MIDI note (fractional for non 12-tet scales) of a stored step note, root note included
    float midiNote(int note) const;

    // position of each step's note in the window (0 - 255), for drawing
    const GeneratorPattern &pattern() const { return _pattern; }

private:
    Params &_params;
    GeneratorPattern _pattern;
    std::bitset<CONFIG_STEP_COUNT> &_selected;
    const Scale &_scale;
    int _rootNote;
};
