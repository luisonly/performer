#include "SdRandomOptions.h"

bool SdRandomOptions::anyCurveShape() const {
    for (auto bits : _curveShapes) {
        if (bits) {
            return true;
        }
    }
    return false;
}

void SdRandomOptions::clear() {
    for (auto &track : _noteTracks) {
        track.gates = true;
        track.notes = false;
        track.vel = true;
        track.mod = true;
        track.density = 50;
        track.baseNote = 36;    // C2
        track.spread = 12;
        for (int kind = 0; kind < int(VelModSection::Kind::Last); ++kind) {
            track.low[kind] = VelModSection::lowestValue(VelModSection::Kind(kind));
            track.high[kind] = 127;
        }
    }
    for (auto &track : _curveTracks) {
        track.curves = true;
        track.low = 0;
        track.high = CurveMax;
    }
    for (int shape = 0; shape < VelModSection::ShapeCount; ++shape) {
        setVelModShape(shape, true);
    }
    _velModShapes &= (1 << VelModSection::ShapeCount) - 1;
    for (auto &bits : _curveShapes) {
        bits = 0;
    }
    for (int shape = 0; shape < CurveShapeCount; ++shape) {
        setCurveShape(shape, true);
    }
}

void SdRandomOptions::write(VersionedSerializedWriter &writer) const {
    for (const auto &track : _noteTracks) {
        writer.write(uint8_t((track.gates ? 1 : 0) | (track.notes ? 2 : 0) | (track.vel ? 4 : 0) | (track.mod ? 8 : 0)));
        writer.write(track.density);
        writer.write(track.baseNote);
        writer.write(track.spread);
        for (int kind = 0; kind < int(VelModSection::Kind::Last); ++kind) {
            writer.write(track.low[kind]);
            writer.write(track.high[kind]);
        }
    }
    for (const auto &track : _curveTracks) {
        writer.write(uint8_t(track.curves ? 1 : 0));
        writer.write(track.low);
        writer.write(track.high);
    }
    writer.write(_velModShapes);
    for (auto bits : _curveShapes) {
        writer.write(bits);
    }
}

void SdRandomOptions::read(VersionedSerializedReader &reader) {
    auto readByte = [&reader] () {
        uint8_t value = 0;
        reader.read(value);
        return value;
    };
    for (auto &track : _noteTracks) {
        uint8_t flags = readByte();
        track.gates = flags & 1;
        track.notes = flags & 2;
        track.vel = flags & 4;
        track.mod = flags & 8;
        track.setDensity(readByte());
        track.setBaseNote(readByte());
        track.setSpread(readByte());
        for (int kind = 0; kind < int(VelModSection::Kind::Last); ++kind) {
            track.setLow(VelModSection::Kind(kind), readByte());
            track.setHigh(VelModSection::Kind(kind), readByte());
        }
    }
    for (auto &track : _curveTracks) {
        track.curves = readByte() & 1;
        track.setLow(readByte());
        track.setHigh(readByte());
    }
    _velModShapes = readByte() & ((1 << VelModSection::ShapeCount) - 1);
    for (auto &bits : _curveShapes) {
        bits = readByte();
    }
    _curveShapes[CurveShapeCount / 8] &= (1 << (CurveShapeCount % 8)) - 1;
}
