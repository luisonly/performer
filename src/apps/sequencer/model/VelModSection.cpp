#include "VelModSection.h"

// Positions in Curve's function table (what Curve::eval and the Curve track's shape icons use). The Curve::Type
// names do not follow that table (e.g. Curve::RampUp evaluates the step up shape), so the positions are listed.
static const Curve::Type shapeCurves[VelModSection::ShapeCount] = {
    Curve::Type(0),     // low (flat at min)
    Curve::Type(1),     // high (flat at max)
    Curve::Type(4),     // ramp up
    Curve::Type(5),     // ramp down
    Curve::Type(10),    // exp up
    Curve::Type(11),    // exp down
    Curve::Type(16),    // log up
    Curve::Type(17),    // log down
    Curve::Type(22),    // smooth up
    Curve::Type(23),    // smooth down
    Curve::Type(28),    // triangle
    Curve::Type(30),    // bell (also the sine shape: one cosine cycle per step)
    Curve::Type(2),     // step up
    Curve::Type(3),     // step down
    Curve::Type(31),    // rev bell
    Curve::Type(32),    // exp down 2x
};

Curve::Type VelModSection::shapeCurve(int shape) {
    return shapeCurves[clamp(shape, 0, ShapeCount - 1)];
}

float VelModSection::value(Kind kind, const Step &step, float fraction) {
    float min = levelToValue(kind, step.minLevel());
    float max = levelToValue(kind, step.maxLevel());
    float shape = Curve::eval(shapeCurve(step.shape()), clamp(fraction, 0.f, 1.f));
    return min + shape * (max - min);
}

void VelModSection::clear() {
    for (auto &track : _sequences) {
        for (auto &slot : track) {
            for (int kind = 0; kind < int(Kind::Last); ++kind) {
                clearSequence(slot[kind], Kind(kind));
            }
        }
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
    }
}

void VelModSection::copyPattern(int trackIndex, int src, int dst) {
    if (hasTrack(trackIndex) && src != dst) {
        _sequences[trackIndex][dst] = _sequences[trackIndex][src];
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
}

void VelModSection::read(VersionedSerializedReader &reader) {
    for (auto &track : _sequences) {
        for (auto &slot : track) {
            for (auto &sequence : slot) {
                for (auto &step : sequence) {
                    uint16_t raw = 0;
                    reader.read(raw);
                    step.setRaw(raw);
                }
            }
        }
    }
    for (int trackIndex = 0; trackIndex < TrackCount; ++trackIndex) {
        uint8_t cc = DefaultMidiCc;
        reader.read(cc);
        setMidiCc(trackIndex, cc);
    }
}
