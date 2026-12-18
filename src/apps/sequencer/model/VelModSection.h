#pragma once

#include "Config.h"
#include "Curve.h"
#include "Serialize.h"

#include "core/math/Math.h"

#include <array>
#include <cstdint>

// VEL and MOD curves of note tracks 1-4 (doc/NOTE_RANGE_RANDOM_VEL_MOD_SPEC.md, part 2).
// - Stored per pattern (16 patterns + the snapshot slot), in a block of their own outside the track slots, so the
//   track slots (and tracks 5-8) are unchanged.
// - VEL sets the MIDI velocity of the track's notes (1-127), MOD sends a MIDI CC (0-127, CC number: midiCc()).
//   They only go out over MIDI, never to CV.
// - A step is 2 bytes: shape (4 bits, one of the 16 VEL/MOD shapes), min level (6 bits), max level (6 bits). The 64
//   levels are spread over the whole value range; the curve between min and max is evaluated at full resolution.
class VelModSection {
public:
    //----------------------------------------
    // Types
    //----------------------------------------

    static constexpr int TrackCount = 4;
    static constexpr int SlotCount = CONFIG_PATTERN_COUNT + CONFIG_SNAPSHOT_COUNT;
    static constexpr int ShapeCount = 16;
    static constexpr int LevelCount = 64;
    static constexpr int DefaultMidiCc = 1;

    enum class Kind : uint8_t {
        Vel,
        Mod,
        Last
    };

    static const char *kindName(Kind kind) {
        return kind == Kind::Vel ? "VEL" : "MOD";
    }

    // the 16 curve shapes VEL / MOD can use (indices into this list are stored in the steps)
    static Curve::Type shapeCurve(int shape);
    static constexpr int HighShape = 1;

    // level 0-63 <-> value (VEL 1, 3 ... 127; MOD 0, 2 ... 125, 127)
    static int levelToValue(Kind kind, int level) {
        level = clamp(level, 0, LevelCount - 1);
        return kind == Kind::Vel ? 1 + 2 * level : (level * 127 + 31) / 63;
    }
    // nearest level of a value
    static int valueToLevel(Kind kind, int value) {
        return kind == Kind::Vel ? clamp(value / 2, 0, LevelCount - 1) : clamp((value * 63 + 63) / 127, 0, LevelCount - 1);
    }
    // default: VEL flat 101 (level 50; 100 is not a level), MOD flat 0
    static int defaultLevel(Kind kind) {
        return kind == Kind::Vel ? 50 : 0;
    }

    class Step {
    public:
        int shape() const { return _raw >> 12; }
        void setShape(int shape) { _raw = (_raw & 0x0fff) | (clamp(shape, 0, ShapeCount - 1) << 12); }

        int minLevel() const { return (_raw >> 6) & 0x3f; }
        void setMinLevel(int level) { _raw = (_raw & ~(0x3f << 6)) | (clamp(level, 0, LevelCount - 1) << 6); }

        int maxLevel() const { return _raw & 0x3f; }
        void setMaxLevel(int level) { _raw = (_raw & ~0x3f) | clamp(level, 0, LevelCount - 1); }

        uint16_t raw() const { return _raw; }
        void setRaw(uint16_t raw) { _raw = raw; }

        void clear(Kind kind) {
            int level = defaultLevel(kind);
            _raw = (HighShape << 12) | (level << 6) | level;
        }

        bool operator==(const Step &other) const { return _raw == other._raw; }
        bool operator!=(const Step &other) const { return _raw != other._raw; }

    private:
        uint16_t _raw = 0;
    };

    typedef std::array<Step, CONFIG_STEP_COUNT> Sequence;

    // value of a step at a position (0..1) in the step, at full resolution, as MIDI value
    // (VEL: 1-127, MOD: 0-127)
    static float value(Kind kind, const Step &step, float fraction);
    static int midiValue(Kind kind, const Step &step, float fraction) {
        int v = int(value(kind, step, fraction) + 0.5f);
        return clamp(v, kind == Kind::Vel ? 1 : 0, 127);
    }

    //----------------------------------------
    // Properties
    //----------------------------------------

    static bool hasTrack(int trackIndex) { return trackIndex >= 0 && trackIndex < TrackCount; }

    const Sequence &sequence(int trackIndex, int slot, Kind kind) const { return _sequences[trackIndex][slot][int(kind)]; }
          Sequence &sequence(int trackIndex, int slot, Kind kind)       { return _sequences[trackIndex][slot][int(kind)]; }

    // MIDI CC number of a track's MOD curve
    int midiCc(int trackIndex) const { return _midiCc[trackIndex]; }
    void setMidiCc(int trackIndex, int cc) { _midiCc[trackIndex] = clamp(cc, 0, 127); }
    void editMidiCc(int trackIndex, int value, bool shift) { setMidiCc(trackIndex, midiCc(trackIndex) + value * (shift ? 10 : 1)); }

    //----------------------------------------
    // Methods
    //----------------------------------------

    VelModSection() { clear(); }

    void clear();
    void clearSequence(Sequence &sequence, Kind kind);
    void clearPattern(int slot);
    void clearPattern(int trackIndex, int slot);
    void copyPattern(int trackIndex, int src, int dst);

    void write(VersionedSerializedWriter &writer) const;
    void read(VersionedSerializedReader &reader);

private:
    std::array<std::array<std::array<Sequence, int(Kind::Last)>, SlotCount>, TrackCount> _sequences;
    std::array<uint8_t, TrackCount> _midiCc;
};
