#include "VelModSection.h"

#include "ProjectVersion.h"

// Positions in Curve's function table (what Curve::eval and the Curve track's shape icons use). The Curve::Type
// names do not follow that table (e.g. Curve::RampUp evaluates the step up shape), so the positions are listed.
static const Curve::Type shapeCurves[VelModSection::ShapeCount] = {
    Curve::Type(1),     // flat (high)
    Curve::Type(5),     // saw down (ramp down)
    Curve::Type(4),     // saw up (ramp up)
    Curve::Type(8),     // double saw (double ramp up half)
    Curve::Type(28),    // triangle
};

static const char *shapeNames[VelModSection::ShapeCount] = { "FLAT", "SAW DOWN", "SAW UP", "DOUBLE SAW", "TRIANGLE" };

// the 16 shapes before Version53: nearest of the five, with min and max swapped where the shape is upside down
enum class Level : uint8_t { MinMax, Min, Max };
static const struct {
    uint8_t shape;
    bool swap;
    Level level;
} oldShapes[16] = {
    { VelModSection::Flat,      false,  Level::Min },     // low
    { VelModSection::Flat,      false,  Level::Max },     // high
    { VelModSection::SawUp,     false,  Level::MinMax },  // ramp up
    { VelModSection::SawDown,   false,  Level::MinMax },  // ramp down
    { VelModSection::SawUp,     false,  Level::MinMax },  // exp up
    { VelModSection::SawDown,   false,  Level::MinMax },  // exp down
    { VelModSection::SawUp,     false,  Level::MinMax },  // log up
    { VelModSection::SawDown,   false,  Level::MinMax },  // log down
    { VelModSection::SawUp,     false,  Level::MinMax },  // smooth up
    { VelModSection::SawDown,   false,  Level::MinMax },  // smooth down
    { VelModSection::Triangle,  false,  Level::MinMax },  // triangle
    { VelModSection::Triangle,  false,  Level::MinMax },  // bell
    { VelModSection::Flat,      false,  Level::MinMax },  // step up (plays its max for the whole step)
    { VelModSection::Flat,      false,  Level::MinMax },  // step down (the same)
    { VelModSection::Triangle,  true,   Level::MinMax },  // rev bell
    { VelModSection::DoubleSaw, true,   Level::MinMax },  // exp down 2x
};

VelModSection::Step VelModSection::convertStep(Kind kind, uint16_t raw) {
    const auto &old = oldShapes[raw >> 12];
    int min = (raw >> 6) & 0x3f;
    int max = raw & 0x3f;
    if (old.level == Level::Min) {
        max = min;
    } else if (old.level == Level::Max) {
        min = max;
    } else if (old.swap) {
        std::swap(min, max);
    }
    Step step;
    step.setShape(old.shape);
    step.setMinLevel(min);
    step.setMaxValue(levelToValue(kind, max));
    return step;
}

const char *VelModSection::shapeName(int shape) {
    return shapeNames[clamp(shape, 0, ShapeCount - 1)];
}

Curve::Type VelModSection::shapeCurve(int shape) {
    return shapeCurves[clamp(shape, 0, ShapeCount - 1)];
}

float VelModSection::value(Kind kind, const Step &step, float fraction) {
    float min = minValue(kind, step);
    float max = maxValue(kind, step);
    float shape = Curve::eval(shapeCurve(step.shape()), clamp(fraction, 0.f, 1.f));
    return min + shape * (max - min);
}

void VelModSection::clear() {
    for (int slot = 0; slot < SlotCount; ++slot) {
        clearPattern(slot);
    }
    _midiCc.fill(DefaultMidiCc);
}

void VelModSection::clearSequence(Sequence &sequence, Kind kind) {
    for (auto &step : sequence) {
        step.clear(kind);
    }
}

void VelModSection::clearPattern(int slot) {
    for (int trackIndex = 0; trackIndex < TrackCount; ++trackIndex) {
        clearPattern(trackIndex, slot);
    }
}

void VelModSection::clearPattern(int trackIndex, int slot) {
    for (int kind = 0; kind < int(Kind::Last); ++kind) {
        clearSequence(_sequences[trackIndex][slot][kind], Kind(kind));
        _settings[trackIndex][slot][kind].clear();
    }
}

void VelModSection::convertPattern(int trackIndex, int slot, int firstStep, int length, int muxDiv) {
    for (int kind = 0; kind < int(Kind::Last); ++kind) {
        auto &sequence = _sequences[trackIndex][slot][kind];
        std::rotate(sequence.begin(), sequence.begin() + clamp(firstStep, 0, CONFIG_STEP_COUNT - 1), sequence.end());
        auto &settings = _settings[trackIndex][slot][kind];
        settings.setLength(length);
        settings.setMuxDiv(muxDiv);
    }
}

void VelModSection::copyPattern(int trackIndex, int src, int dst) {
    if (hasTrack(trackIndex) && src != dst) {
        _sequences[trackIndex][dst] = _sequences[trackIndex][src];
        _settings[trackIndex][dst] = _settings[trackIndex][src];
    }
}

void VelModSection::write(VersionedSerializedWriter &writer) const {
    for (const auto &track : _sequences) {
        for (const auto &slot : track) {
            for (const auto &sequence : slot) {
                for (const auto &step : sequence) {
                    writer.write(step.raw());
                }
            }
        }
    }
    for (auto cc : _midiCc) {
        writer.write(cc);
    }
    for (const auto &track : _settings) {
        for (const auto &slot : track) {
            for (const auto &settings : slot) {
                writer.write(uint8_t(settings.muxDiv()));
                writer.write(uint8_t(settings.length()));
                writer.write(uint8_t(settings.smooth()));
            }
        }
    }
}

void VelModSection::read(VersionedSerializedReader &reader) {
    for (auto &track : _sequences) {
        for (auto &slot : track) {
            for (int kind = 0; kind < int(Kind::Last); ++kind) {
                for (auto &step : slot[kind]) {
                    uint16_t raw = 0;
                    reader.read(raw);
                    // five shapes, exact max value added in Version53
                    if (reader.dataVersion() >= ProjectVersion::Version53) {
                        step.setRaw(raw);
                    } else {
                        step = convertStep(Kind(kind), raw);
                    }
                }
            }
        }
    }
    for (int trackIndex = 0; trackIndex < TrackCount; ++trackIndex) {
        uint8_t cc = DefaultMidiCc;
        reader.read(cc);
        setMidiCc(trackIndex, cc);
    }
    for (auto &track : _settings) {
        for (auto &slot : track) {
            for (auto &settings : slot) {
                settings.clear();
            }
        }
    }
    // added in Version54, older projects: Project::read converts them from the note tracks (convertPattern)
    if (reader.dataVersion() >= ProjectVersion::Version54) {
        for (auto &track : _settings) {
            for (auto &slot : track) {
                for (auto &settings : slot) {
                    uint8_t muxDiv = 1, length = 16, smooth = 0;
                    reader.read(muxDiv);
                    reader.read(length);
                    reader.read(smooth, ProjectVersion::Version58);
                    settings.setMuxDiv(muxDiv);
                    settings.setLength(length);
                    settings.setSmooth(smooth);
                }
            }
        }
    }
}
