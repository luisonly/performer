#pragma once

#include "Config.h"
#include "Curve.h"
#include "Serialize.h"

#include "core/math/Math.h"

#include <algorithm>
#include <array>
#include <cstdint>

// VEL and MOD curves of note tracks 1-4 (doc/NOTE_RANGE_RANDOM_VEL_MOD_SPEC.md, part 2).
// - Stored per pattern (16 patterns + the snapshot slot), in a block of their own outside the track slots, so the
//   track slots (and tracks 5-8) are unchanged.
// - VEL sets the MIDI velocity of the track's notes (1-127), MOD sends a MIDI CC (0-127, CC number: midiCc()).
//   They only go out over MIDI, never to CV.
// - A step is 2 bytes (doc/VEL_MOD_SHAPES_DIV_SPEC.md, 2): shape (3 bits, one of the five VEL/MOD shapes), min level
//   (6 bits), max value (7 bits, exact MIDI value). The 64 min levels are spread over the whole value range; the curve
//   between min and max is evaluated at full resolution. Min may be above max, the shape is then upside down (used by
//   converted older projects).
class VelModSection {
public:
    //----------------------------------------
    // Types
    //----------------------------------------

    static constexpr int TrackCount = 4;
    static constexpr int SlotCount = CONFIG_PATTERN_COUNT + CONFIG_SNAPSHOT_COUNT;
    static constexpr int ShapeCount = 5;
    static constexpr int LevelCount = 64;
    static constexpr int DefaultMidiCc = 1;

    enum class Kind : uint8_t {
        Vel,
        Mod,
        Last
    };

    static const char *kindName(Kind kind) {
        return kind == Kind::Vel ? "VEL" : "MOD(Pitch)";
    }

    // the five curve shapes VEL / MOD can use (stored in the steps)
    enum Shape {
        Flat,           // max for the whole step, min is not used (replaced Square, steps saved as Square load as Flat)
        SawDown,        // max -> min
        SawUp,          // min -> max
        DoubleSaw,      // min -> max twice
        Triangle,       // min -> max -> min
    };

    static Curve::Type shapeCurve(int shape);
    static const char *shapeName(int shape);

    // level 0-63 <-> value (VEL 1, 3 ... 127; MOD 0, 2 ... 125, 127)
    static int levelToValue(Kind kind, int level) {
        level = clamp(level, 0, LevelCount - 1);
        return kind == Kind::Vel ? 1 + 2 * level : (level * 127 + 31) / 63;
    }
    // nearest level of a value
    static int valueToLevel(Kind kind, int value) {
        return kind == Kind::Vel ? clamp(value / 2, 0, LevelCount - 1) : clamp((value * 63 + 63) / 127, 0, LevelCount - 1);
    }
    // lowest value of a kind (VEL never goes below 1)
    static int lowestValue(Kind kind) { return kind == Kind::Vel ? 1 : 0; }
    // default: VEL flat 101 (level 50; 100 is not a level), MOD flat 0
    static int defaultLevel(Kind kind) {
        return kind == Kind::Vel ? 50 : 0;
    }

    class Step {
    public:
        int shape() const { return std::min(_raw >> 13, ShapeCount - 1); }
        void setShape(int shape) { _raw = (_raw & 0x1fff) | (clamp(shape, 0, ShapeCount - 1) << 13); }

        int minLevel() const { return (_raw >> 7) & 0x3f; }
        void setMinLevel(int level) { _raw = (_raw & ~(0x3f << 7)) | (clamp(level, 0, LevelCount - 1) << 7); }

        // MIDI value (VEL: 0 plays as 1)
        int maxValue() const { return _raw & 0x7f; }
        void setMaxValue(int value) { _raw = (_raw & ~0x7f) | clamp(value, 0, 127); }

        uint16_t raw() const { return _raw; }
        void setRaw(uint16_t raw) { _raw = raw; }

        void clear(Kind kind) {
            int level = defaultLevel(kind);
            _raw = (Flat << 13) | (level << 7) | levelToValue(kind, level);
        }

        bool operator==(const Step &other) const { return _raw == other._raw; }
        bool operator!=(const Step &other) const { return _raw != other._raw; }

    private:
        uint16_t _raw = 0;
    };

    typedef std::array<Step, CONFIG_STEP_COUNT> Sequence;

    // per curve and pattern (doc/VEL_MOD_SHAPES_DIV_SPEC.md, 3): the curve has its own playhead, it plays steps
    // 1 ... length forward, one step every mux div mux steps (track on its own clock: every mux div track steps)
    static constexpr int MaxMuxDiv = 16;

    class Settings {
    public:
        int muxDiv() const { return _muxDiv; }
        void setMuxDiv(int muxDiv) { _muxDiv = clamp(muxDiv, 1, MaxMuxDiv); }

        int length() const { return _length; }
        void setLength(int length) { _length = clamp(length, 1, CONFIG_STEP_COUNT); }

        // glide of the curve's value towards the shape (doc/VEL_MOD_FLAT_SMOOTH_SPEC.md, 2): 0 = off, 1-100 % like the
        // tracks' Slide Time
        int smooth() const { return _smooth; }
        void setSmooth(int smooth) { _smooth = clamp(smooth, 0, 100); }

        void clear() { *this = Settings(); }

    private:
        uint8_t _muxDiv = 1;
        uint8_t _length = 16;
        uint8_t _smooth = 0;
    };

    static int minValue(Kind kind, const Step &step) { return levelToValue(kind, step.minLevel()); }
    static int maxValue(Kind kind, const Step &step) { return std::max(step.maxValue(), lowestValue(kind)); }

    // step of a project before Version53 (shape 4 bits of 16 shapes, min and max level 6 bits each)
    static Step convertStep(Kind kind, uint16_t raw);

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

    const Settings &settings(int trackIndex, int slot, Kind kind) const { return _settings[trackIndex][slot][int(kind)]; }
          Settings &settings(int trackIndex, int slot, Kind kind)       { return _settings[trackIndex][slot][int(kind)]; }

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

    // projects before Version54: the curves played on the note track's steps. Moves the note sequence's first step to
    // step 1 of the curves and takes over its length and mux div
    void convertPattern(int trackIndex, int slot, int firstStep, int length, int muxDiv);

    void write(VersionedSerializedWriter &writer) const;
    void read(VersionedSerializedReader &reader);

private:
    std::array<std::array<std::array<Sequence, int(Kind::Last)>, SlotCount>, TrackCount> _sequences;
    std::array<std::array<std::array<Settings, int(Kind::Last)>, SlotCount>, TrackCount> _settings;
    std::array<uint8_t, TrackCount> _midiCc;
};
