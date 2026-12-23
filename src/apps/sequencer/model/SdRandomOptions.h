#pragma once

#include "Config.h"
#include "Curve.h"
#include "Serialize.h"
#include "VelModSection.h"

#include "core/math/Math.h"

#include <cstdint>

// How SD Random randomizes each track (doc/VEL_MOD_SHAPES_DIV_SPEC.md, 5). Saved with the
// project. Tracks 1-4: note tracks, tracks 5-8: curve tracks.
class SdRandomOptions {
public:
    static constexpr int NoteTrackCount = 4;
    static constexpr int CurveTrackCount = CONFIG_TRACK_COUNT - NoteTrackCount;
    static constexpr int CurveShapeCount = int(Curve::Last);
    static constexpr int MaxSpread = 48;
    static constexpr int CurveMax = 255;

    struct NoteTrackOptions {
        bool gates : 1;
        bool notes : 1;         // range random
        bool vel : 1;
        bool mod : 1;
        uint8_t density;        // gate density in %
        uint8_t baseNote;       // MIDI note
        uint8_t spread;         // semitones
        uint8_t low[int(VelModSection::Kind::Last)];    // MIDI values, may be above high (swapped then)
        uint8_t high[int(VelModSection::Kind::Last)];

        bool any() const { return gates || notes || vel || mod; }
        bool enabled(VelModSection::Kind kind) const { return kind == VelModSection::Kind::Vel ? vel : mod; }

        void setDensity(int value) { density = clamp(value, 0, 100); }
        void setBaseNote(int note) { baseNote = clamp(note, 0, 127); }
        void setSpread(int value) { spread = clamp(value, 1, MaxSpread); }
        void setLow(VelModSection::Kind kind, int value) { low[int(kind)] = clamp(value, VelModSection::lowestValue(kind), 127); }
        void setHigh(VelModSection::Kind kind, int value) { high[int(kind)] = clamp(value, VelModSection::lowestValue(kind), 127); }
    };

    struct CurveTrackOptions {
        bool curves;
        uint8_t low;            // curve track min / max units (0-255)
        uint8_t high;

        void setLow(int value) { low = clamp(value, 0, CurveMax); }
        void setHigh(int value) { high = clamp(value, 0, CurveMax); }
    };

    SdRandomOptions() { clear(); }

    const NoteTrackOptions &noteTrack(int trackIndex) const { return _noteTracks[trackIndex]; }
          NoteTrackOptions &noteTrack(int trackIndex)       { return _noteTracks[trackIndex]; }

    const CurveTrackOptions &curveTrack(int trackIndex) const { return _curveTracks[trackIndex - NoteTrackCount]; }
          CurveTrackOptions &curveTrack(int trackIndex)       { return _curveTracks[trackIndex - NoteTrackCount]; }

    // something is randomized on this track
    bool trackEnabled(int trackIndex) const {
        return trackIndex < NoteTrackCount ? noteTrack(trackIndex).any() : curveTrack(trackIndex).curves;
    }

    // shapes picked for VEL / MOD (all note tracks) and for the curve tracks (indices into Curve's function table)
    bool velModShape(int shape) const { return _velModShapes & (1 << shape); }
    void setVelModShape(int shape, bool on) { setBit(_velModShapes, shape, on); }
    bool curveShape(int shape) const { return _curveShapes[shape / 8] & (1 << (shape % 8)); }
    void setCurveShape(int shape, bool on) { setBit(_curveShapes[shape / 8], shape % 8, on); }

    bool anyVelModShape() const { return _velModShapes != 0; }
    bool anyCurveShape() const;

    void clear();

    void write(VersionedSerializedWriter &writer) const;
    void read(VersionedSerializedReader &reader);

private:
    static void setBit(uint8_t &bits, int bit, bool on) { bits = on ? (bits | (1 << bit)) : (bits & ~(1 << bit)); }

    NoteTrackOptions _noteTracks[NoteTrackCount];
    CurveTrackOptions _curveTracks[CurveTrackCount];
    uint8_t _velModShapes;
    uint8_t _curveShapes[(CurveShapeCount + 7) / 8];
};
